#define _GNU_SOURCE 1

#include "transport.h"

#include "插件宿主/process_ipc.h"
#include "插件宿主/process_plugin.h"
#include "插件宿主/process_protocol.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define 默认调用超时毫秒 120000
#define 宿主标识高位 0x4000000000000000ull
#define 单次泵上限 256
#define 宿主出站上限数量 256u
#define 宿主出站上限字节 (8u * 1024u * 1024u)

typedef struct 待响应 {
    uint64_t 标识;
    int 类型; /* 0 = 依赖边，1 = 宿主 */
    uint32_t 边索引;
    int32_t 状态;
    bool 完成;
    ag_buf 响应;
    struct 待响应 *下一个;
} 待响应;

typedef struct 接口处理 {
    char 标识[进程调用_接口最大];
    传输方法_fn 处理;
    void *用户;
    struct 接口处理 *下一个;
} 接口处理;

typedef struct 边条目 {
    uint32_t 索引;
    char 对端[进程调用_标识最大];
    插件SDK边 边;
    pthread_mutex_t 发送锁;
} 边条目;

/* 依赖名到边的别名。插件按“需求 ID”（workspace/agent.domain/...）调用，
 * 宿主预建的边却以实际提供者（agent.core）为对端；首次按需建边后把需求
 * 名记下来，后续调用不再触发一次宿主往返。 */
typedef struct 边别名 {
    char 目标[进程调用_标识最大];
    size_t 边序号;
    struct 边别名 *下一个;
} 边别名;

/* 非 SDK 主线程请求按需建边：工作线程不能并发操作同一个 SDK 的事件环，
 * 必须把请求交给主线程的泵处理。 */
typedef struct 边请求 {
    char 目标[进程调用_标识最大];
    bool 完成;
    int 状态;
    ag_error 错误;
    struct 边请求 *下一个;
} 边请求;

/* 延迟回复：处理器（工具执行）把结果交给工作线程后立即返回，由工作线程
 * 通过 传输_回复调用 发送方法结果，SDK 分发线程不再被慢工具占住。 */
typedef struct 延迟调用 {
    uint64_t 标识;
    uint32_t 边索引;
    struct 延迟调用 *下一个;
} 延迟调用;

/* 工作线程不能直接写 SDK 的宿主发送队列：SDK 是单线程模型，主线程
 * 回复宿主调用时也在写同一个 SPSC 环。工作线程产生的通知先入这里，
 * 由 SDK 主线程的泵统一发送。 */
typedef struct 宿主出站 {
    struct 宿主出站 *下一个;
    uint64_t 标识;
    size_t 长度;
    unsigned char 数据[];
} 宿主出站;

struct 插件传输 {
    插件SDK *sdk;
    char 标识[进程调用_标识最大];
    pthread_t 主线程;
    边条目 *边;
    size_t 边数量;
    size_t 边容量;
    pthread_mutex_t 边锁;
    边别名 *别名表;
    边请求 *边请求表;
    pthread_mutex_t 接口锁;
    接口处理 *接口表;
    pthread_mutex_t 等待锁;
    pthread_cond_t 等待条件;
    待响应 *待响应表;
    uint64_t 下一标识;
    pthread_mutex_t 宿主锁;
    pthread_mutex_t 宿主发送锁;
    pthread_mutex_t 延迟锁;
    延迟调用 *延迟表;
    pthread_mutex_t 出站锁;
    宿主出站 *出站头;
    宿主出站 *出站尾;
    size_t 出站字节;
    size_t 出站数量;
    atomic_bool 已启用;
    atomic_bool 正在停止;
    传输事件_fn 事件处理;
    void *事件用户;
};

static _Thread_local uint64_t 入站调用标识;
static _Thread_local uint32_t 入站边索引;
static _Thread_local bool 入站已延迟;


static void 时间加毫秒(struct timespec *时间, int 毫秒)
{
    if (!时间 || 毫秒 <= 0) {
        return;
    }
    时间->tv_sec += 毫秒 / 1000;
    时间->tv_nsec += (long)(毫秒 % 1000) * 1000000L;
    if (时间->tv_nsec >= 1000000000L) {
        时间->tv_sec++;
        时间->tv_nsec -= 1000000000L;
    }
}

static bool 时间已到(const struct timespec *截止)
{
    struct timespec 现在;
    clock_gettime(CLOCK_MONOTONIC, &现在);
    return 现在.tv_sec > 截止->tv_sec ||
           (现在.tv_sec == 截止->tv_sec &&
            现在.tv_nsec >= 截止->tv_nsec);
}

static bool 在主流(插件传输 *传输)
{
    return 传输 && pthread_equal(pthread_self(), 传输->主线程);
}

static bool 边已失败(const 边条目 *边)
{
    if (!边 || !边->边.共享区 || !边->边.共享区->控制) {
        return false;
    }
    uint32_t 状态 = atomic_load_explicit(&边->边.共享区->控制->状态,
                                          memory_order_acquire);
    /* 正常停用和崩溃都必须让等待方立即失败；只认“失败”会把停用场景
     * 拖成 120 秒超时。 */
    return 状态 == 进程状态_失败 || 状态 == 进程状态_停止;
}

static void 失败边等待(插件传输 *传输, uint32_t 边索引)
{
    pthread_mutex_lock(&传输->等待锁);
    for (待响应 *项 = 传输->待响应表; 项; 项 = 项->下一个) {
        if (项->类型 == 0 && 项->边索引 == 边索引 && !项->完成) {
            项->状态 = AG_ERR_IO;
            项->完成 = true;
        }
    }
    pthread_cond_broadcast(&传输->等待条件);
    pthread_mutex_unlock(&传输->等待锁);
}

/* 调用方必须持有 边锁。 */
static 边条目 *查找边锁定(插件传输 *传输, const char *目标)
{
    for (size_t 索引 = 0; 索引 < 传输->边数量; 索引++) {
        if (strcmp(传输->边[索引].对端, 目标) == 0) {
            return &传输->边[索引];
        }
    }
    for (边别名 *别名 = 传输->别名表; 别名; 别名 = 别名->下一个) {
        if (strcmp(别名->目标, 目标) == 0 &&
            别名->边序号 < 传输->边数量) {
            return &传输->边[别名->边序号];
        }
    }
    return NULL;
}

static 边条目 *查找边(插件传输 *传输, const char *目标)
{
    if (!传输 || !目标) {
        return NULL;
    }
    pthread_mutex_lock(&传输->边锁);
    边条目 *结果 = 查找边锁定(传输, 目标);
    pthread_mutex_unlock(&传输->边锁);
    return 结果;
}

/* 记录“需求名 -> 已建边”的别名；调用方必须持有 边锁。 */
static void 记录别名锁定(插件传输 *传输, const char *目标,
                         size_t 边序号)
{
    if (!传输 || !目标 ||
        边序号 >= 传输->边数量 ||
        strcmp(传输->边[边序号].对端, 目标) == 0) {
        return;
    }
    for (边别名 *别名 = 传输->别名表; 别名; 别名 = 别名->下一个) {
        if (strcmp(别名->目标, 目标) == 0) {
            别名->边序号 = 边序号;
            return;
        }
    }
    边别名 *别名 = calloc(1, sizeof(*别名));
    if (!别名) {
        return;
    }
    复制字符串(别名->目标, 目标, sizeof(别名->目标));
    别名->边序号 = 边序号;
    别名->下一个 = 传输->别名表;
    传输->别名表 = 别名;
}

/* 把 SDK 新拿到的边追加到本地表；同对端已存在时复用。只在主线程调用。 */
static 边条目 *追加边(插件传输 *传输, const char *目标,
                     const 插件SDK边 *边)
{
    if (!传输 || !目标 || !边 || !边->对端 || !*边->对端) {
        return NULL;
    }
    边条目 *结果 = NULL;
    pthread_mutex_lock(&传输->边锁);
    for (size_t 索引 = 0; 索引 < 传输->边数量; 索引++) {
        if (strcmp(传输->边[索引].对端, 边->对端) == 0) {
            结果 = &传输->边[索引];
            break;
        }
    }
    if (!结果 && 传输->边数量 < 传输->边容量) {
        结果 = &传输->边[传输->边数量];
        memset(结果, 0, sizeof(*结果));
        结果->索引 = 边->索引;
        结果->边 = *边;
        复制字符串(结果->对端, 边->对端, sizeof(结果->对端));
        pthread_mutex_init(&结果->发送锁, NULL);
        传输->边数量++;
    }
    if (结果) {
        记录别名锁定(传输, 目标, (size_t)(结果 - 传输->边));
    }
    pthread_mutex_unlock(&传输->边锁);
    return 结果;
}

static 边条目 *回退边(插件传输 *传输)
{
    边条目 *结果 = NULL;
    pthread_mutex_lock(&传输->边锁);
    /* agent.domain/agent.config/workspace/session-runtime 等虚拟 ID 由
     * agent.core 聚合提供；没有精确对端时回退到它。 */
    for (size_t 索引 = 0; 索引 < 传输->边数量; 索引++) {
        if (strcmp(传输->边[索引].对端, "agent.core") == 0) {
            结果 = &传输->边[索引];
            break;
        }
    }
    if (!结果 && 传输->边数量 == 1) {
        结果 = &传输->边[0];
    }
    pthread_mutex_unlock(&传输->边锁);
    return 结果;
}

/* 主线程：SDK 事件环只能由主线程接收，所以按需建边必须在这里同步完成。 */
static 边条目 *直接建边(插件传输 *传输, const char *目标, ag_error *错误)
{
    插件SDK边 边;
    ag_error 取边错误;
    清空错误(&取边错误);
    if (!插件SDK_按对端取边(传输->sdk, 目标, &边, &取边错误)) {
        if (错误) {
            *错误 = 取边错误;
        }
        return NULL;
    }
    边条目 *结果 = 追加边(传输, 目标, &边);
    if (!结果) {
        设置错误(错误, AG_ERR_LIMIT,
                 "no room to cache dependency edge to %s", 目标);
    }
    return 结果;
}

/* 工作线程：把建边请求挂到主线程泵上，超时/停止就放弃。 */
static 边条目 *委派建边(插件传输 *传输, const char *目标, ag_error *错误)
{
    边请求 请求;
    memset(&请求, 0, sizeof(请求));
    复制字符串(请求.目标, 目标, sizeof(请求.目标));
    pthread_mutex_lock(&传输->等待锁);
    请求.下一个 = 传输->边请求表;
    传输->边请求表 = &请求;
    pthread_cond_broadcast(&传输->等待条件);
    struct timespec 截止;
    clock_gettime(CLOCK_MONOTONIC, &截止);
    时间加毫秒(&截止, 3000);
    bool 停止 = false;
    while (!请求.完成) {
        if (atomic_load_explicit(&传输->正在停止, memory_order_acquire)) {
            停止 = true;
            break;
        }
        if (pthread_cond_timedwait(&传输->等待条件, &传输->等待锁,
                                   &截止) != 0) {
            break;
        }
    }
    边请求 **游标 = &传输->边请求表;
    while (*游标 && *游标 != &请求) {
        游标 = &(*游标)->下一个;
    }
    if (*游标 == &请求) {
        *游标 = 请求.下一个;
    }
    pthread_mutex_unlock(&传输->等待锁);
    if (请求.完成 && 请求.状态 == AG_OK) {
        return 查找边(传输, 目标);
    }
    if (错误) {
        if (请求.完成 && 请求.错误.消息[0]) {
            *错误 = 请求.错误;
        } else {
            设置错误(错误, 停止 ? AG_ERR_CANCELLED : AG_ERR_IO,
                     "%s", 停止 ? "plugin transport is stopping"
                                : "dependency edge request timed out");
        }
    }
    return NULL;
}

/* 先查已缓存边，再按需向宿主申请可选依赖边，最后才回退 agent.core。
 * 可选边只在首次使用时建立，之后走别名命中。 */
static 边条目 *确保边(插件传输 *传输, const char *目标, ag_error *错误)
{
    if (!传输 || !目标 || !*目标) {
        设置错误(错误, AG_ERR_INVALID, "invalid dependency target");
        return NULL;
    }
    边条目 *边 = 查找边(传输, 目标);
    if (边) {
        return 边;
    }
    /* 宿主在 apply 期间不接受任何宿主方法（包括 edge.open），此时不能
     * 向它申请可选边；先走已预建的 agent.core/单边回退。应用完成后
     * （本进程已应用）再按需建边。 */
    if (传输->sdk && 传输_已启用(传输)) {
        if (在主流(传输)) {
            ag_error 取边错误;
            清空错误(&取边错误);
            边 = 直接建边(传输, 目标, &取边错误);
            if (边) {
                return 边;
            }
        } else {
            ag_error 取边错误;
            清空错误(&取边错误);
            边 = 委派建边(传输, 目标, &取边错误);
            if (边) {
                return 边;
            }
        }
    }
    边 = 回退边(传输);
    if (!边) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "no dependency edge to %s",
                目标);
    }
    return 边;
}

/* 宿主给对端追加可选边时只通知 runner 的 SDK；Agent 传输缓存了自己的
 * 边视图，必须在泵里把 SDK 新增的边同步进来，否则对端永远收不到入站
 * 调用。只在 SDK 主线程调用。 */
static void 同步新边(插件传输 *传输)
{
    if (!传输 || !传输->sdk) {
        return;
    }
    uint32_t SDK边数量 = 插件SDK_边数量(传输->sdk);
    for (uint32_t 索引 = 0;
         索引 < SDK边数量 && 索引 < 传输->边容量; 索引++) {
        pthread_mutex_lock(&传输->边锁);
        bool 已存在 = false;
        for (size_t 本地 = 0; 本地 < 传输->边数量; 本地++) {
            if (传输->边[本地].索引 == 索引) {
                已存在 = true;
                break;
            }
        }
        pthread_mutex_unlock(&传输->边锁);
        if (已存在) {
            continue;
        }
        插件SDK边 边;
        ag_error 错误;
        清空错误(&错误);
        if (!插件SDK_取边(传输->sdk, 索引, &边, &错误)) {
            continue;
        }
        pthread_mutex_lock(&传输->边锁);
        if (传输->边数量 < 传输->边容量) {
            边条目 *项 = &传输->边[传输->边数量];
            memset(项, 0, sizeof(*项));
            项->索引 = 索引;
            项->边 = 边;
            复制字符串(项->对端, 边.对端, sizeof(项->对端));
            pthread_mutex_init(&项->发送锁, NULL);
            传输->边数量++;
        }
        pthread_mutex_unlock(&传输->边锁);
    }
}

/* 主线程泵：先补完工作线程挂起的建边请求，再收边数据。 */
static void 处理边请求(插件传输 *传输)
{
    if (!传输 || !传输->sdk) {
        return;
    }
    for (;;) {
        边请求 *请求 = NULL;
        pthread_mutex_lock(&传输->等待锁);
        请求 = 传输->边请求表;
        if (请求) {
            传输->边请求表 = 请求->下一个;
            请求->下一个 = NULL;
        }
        pthread_mutex_unlock(&传输->等待锁);
        if (!请求) {
            break;
        }
        ag_error 错误;
        清空错误(&错误);
        bool 成功 = 直接建边(传输, 请求->目标, &错误) != NULL;
        pthread_mutex_lock(&传输->等待锁);
        请求->状态 = 成功 ? AG_OK : (错误.代码 ? 错误.代码 : AG_ERR_IO);
        请求->错误 = 错误;
        请求->完成 = true;
        pthread_cond_broadcast(&传输->等待条件);
        pthread_mutex_unlock(&传输->等待锁);
    }
}

static bool 发送边数据(插件传输 *传输, 边条目 *边, const 进程项 *项,
                     const void *数据, size_t 长度)
{
    if (!传输 || !边 || !项 || 长度 > UINT32_MAX ||
        (长度 && !数据)) {
        return false;
    }
    pthread_mutex_lock(&边->发送锁);
    bool 成功 = 插件SDK_边发送(传输->sdk, &边->边, 项, 数据,
                                (uint32_t)长度);
    pthread_mutex_unlock(&边->发送锁);
    return 成功;
}

static bool 发送边结果(插件传输 *传输, 边条目 *边, uint64_t 标识,
                     int32_t 状态, const void *数据, size_t 长度)
{
    进程项 项;
    memset(&项, 0, sizeof(项));
    项.类型 = 进程消息_方法结果;
    项.调用标识 = 标识;
    项.状态 = 状态;
    return 发送边数据(传输, 边, &项, 数据, 长度);
}

/* 大结果发不出去时用一个小错误结果兜底。否则对端既收不到数据，也收不到
 * 错误，只能等满默认调用超时（120 秒）。 */
static void 发送边错误结果(插件传输 *传输, 边条目 *边, uint64_t 标识,
                         int32_t 状态, const char *消息)
{
    char 文本[256];
    文本[0] = '\0';
    if (消息 && *消息) {
        snprintf(文本, sizeof(文本), "%s", 消息);
    }
    if (发送边结果(传输, 边, 标识, 状态, 文本, strlen(文本))) {
        return;
    }
    (void)发送边结果(传输, 边, 标识, 状态, NULL, 0);
    fprintf(stderr, "plugin transport: cannot deliver result for call %llu\n",
            (unsigned long long)标识);
}

uint64_t 传输_当前入站标识(插件传输 *传输)
{
    (void)传输;
    return 入站调用标识;
}

/* 处理器把结果交给工作线程后调用：登记延迟回复，入站分发线程不再自动
 * 发送方法结果，由工作线程稍后 传输_回复调用。 */
bool 传输_延迟回复(插件传输 *传输)
{
    if (!传输) {
        return false;
    }
    延迟调用 *项 = calloc(1, sizeof(*项));
    if (!项) {
        return false;
    }
    项->标识 = 入站调用标识;
    项->边索引 = 入站边索引;
    pthread_mutex_lock(&传输->延迟锁);
    项->下一个 = 传输->延迟表;
    传输->延迟表 = 项;
    pthread_mutex_unlock(&传输->延迟锁);
    入站已延迟 = true;
    return true;
}

void 传输_取消延迟(插件传输 *传输, uint64_t 标识)
{
    if (!传输) {
        return;
    }
    延迟调用 *前 = NULL;
    pthread_mutex_lock(&传输->延迟锁);
    延迟调用 *项 = 传输->延迟表;
    while (项 && 项->标识 != 标识) {
        前 = 项;
        项 = 项->下一个;
    }
    if (项) {
        if (前) {
            前->下一个 = 项->下一个;
        } else {
            传输->延迟表 = 项->下一个;
        }
        free(项);
    }
    pthread_mutex_unlock(&传输->延迟锁);
    入站已延迟 = false;
}

bool 传输_回复调用(插件传输 *传输, uint64_t 标识, int32_t 状态,
                   const void *数据, size_t 长度)
{
    if (!传输) {
        return false;
    }
    延迟调用 *前 = NULL;
    pthread_mutex_lock(&传输->延迟锁);
    延迟调用 *项 = 传输->延迟表;
    while (项 && 项->标识 != 标识) {
        前 = 项;
        项 = 项->下一个;
    }
    if (项) {
        if (前) {
            前->下一个 = 项->下一个;
        } else {
            传输->延迟表 = 项->下一个;
        }
    }
    pthread_mutex_unlock(&传输->延迟锁);
    if (!项) {
        return false;
    }
    bool 成功 = 项->边索引 < 传输->边数量 &&
                发送边结果(传输, &传输->边[项->边索引], 标识, 状态,
                           数据, 长度);
    if (!成功 && 项->边索引 < 传输->边数量) {
        发送边错误结果(传输, &传输->边[项->边索引], 标识,
                   状态 == AG_OK ? AG_ERR_LIMIT : 状态,
                   状态 == AG_OK
                        ? "response exceeds plugin IPC limit"
                        : "delayed reply could not be delivered");
    }
    free(项);
    return 成功;
}

static uint64_t 取标识(插件传输 *传输)
{
    pthread_mutex_lock(&传输->等待锁);
    uint64_t 标识 = ++传输->下一标识;
    if (标识 == 0) {
        标识 = ++传输->下一标识;
    }
    pthread_mutex_unlock(&传输->等待锁);
    return 标识;
}

static 待响应 *登记等待(插件传输 *传输, uint64_t 标识, int 类型,
                      uint32_t 边索引)
{
    if (!传输) {
        return NULL;
    }
    待响应 *项 = calloc(1, sizeof(*项));
    if (!项) {
        return NULL;
    }
    项->标识 = 标识;
    项->类型 = 类型;
    项->边索引 = 边索引;
    pthread_mutex_lock(&传输->等待锁);
    项->下一个 = 传输->待响应表;
    传输->待响应表 = 项;
    pthread_mutex_unlock(&传输->等待锁);
    return 项;
}

static void 摘除等待(插件传输 *传输, 待响应 *项)
{
    if (!传输 || !项) {
        return;
    }
    pthread_mutex_lock(&传输->等待锁);
    待响应 **游标 = &传输->待响应表;
    while (*游标 && *游标 != 项) {
        游标 = &(*游标)->下一个;
    }
    if (*游标 == 项) {
        *游标 = 项->下一个;
    }
    pthread_mutex_unlock(&传输->等待锁);
}

static void 完成等待(插件传输 *传输, uint64_t 标识, int 类型,
                   uint32_t 边索引, int32_t 状态, const void *数据,
                   size_t 长度)
{
    if (!传输) {
        return;
    }
    pthread_mutex_lock(&传输->等待锁);
    for (待响应 *项 = 传输->待响应表; 项; 项 = 项->下一个) {
        if (项->标识 == 标识 && 项->类型 == 类型 &&
            项->边索引 == 边索引 && !项->完成) {
            项->状态 = 状态;
            if (长度 && 数据) {
                缓冲追加(&项->响应, 数据, 长度);
            }
            项->完成 = true;
            pthread_cond_broadcast(&传输->等待条件);
            break;
        }
    }
    pthread_mutex_unlock(&传输->等待锁);
}

static bool 等待完成(插件传输 *传输, 待响应 *项, int 超时毫秒,
                   ag_buf *响应, ag_error *错误)
{
    struct timespec 截止;
    clock_gettime(CLOCK_MONOTONIC, &截止);
    时间加毫秒(&截止, 超时毫秒 > 0 ? 超时毫秒 : 默认调用超时毫秒);
    bool 在SDK线程 = 在主流(传输);
    for (;;) {
        if (项->类型 == 0 && 项->边索引 < 传输->边数量 &&
            边已失败(&传输->边[项->边索引])) {
            失败边等待(传输, 项->边索引);
        }
        pthread_mutex_lock(&传输->等待锁);
        bool 完成 = 项->完成;
        int32_t 状态 = 项->状态;
        bool 复制成功 = true;
        if (完成 && 响应 && 项->响应.数据 && 项->响应.长度) {
            复制成功 = 缓冲追加(响应, 项->响应.数据, 项->响应.长度);
        }
        if (完成) {
            待响应 **游标 = &传输->待响应表;
            while (*游标 && *游标 != 项) {
                游标 = &(*游标)->下一个;
            }
            if (*游标 == 项) {
                *游标 = 项->下一个;
            }
        }
        bool 停止 = atomic_load_explicit(&传输->正在停止,
                                          memory_order_acquire);
        pthread_mutex_unlock(&传输->等待锁);
        if (完成) {
            释放缓冲(&项->响应);
            free(项);
            if (!复制成功) {
                设置错误(错误, AG_ERR_NOMEM, "out of memory copying reply");
                return false;
            }
            if (状态 != AG_OK) {
                if (响应 && 响应->数据 && 响应->长度) {
                    设置错误(错误, (ag_status)状态, "%.*s",
                            (int)响应->长度, 响应->数据);
                } else {
                    设置错误(错误, (ag_status)状态,
                            "remote call failed");
                }
                return false;
            }
            return true;
        }
        if (停止 || 时间已到(&截止)) {
            摘除等待(传输, 项);
            释放缓冲(&项->响应);
            free(项);
            设置错误(错误, AG_ERR_IO,
                     停止 ? "plugin transport is closing"
                          : "remote call timed out");
            return false;
        }
        if (!在SDK线程) {
            pthread_mutex_lock(&传输->等待锁);
            (void)pthread_cond_timedwait(&传输->等待条件,
                                         &传输->等待锁, &截止);
            pthread_mutex_unlock(&传输->等待锁);
            continue;
        }
        /* SDK 主线程上的同步调用必须自己泵边，否则嵌套调用会等不到
         * 同一队列里的结果。 */
        if (!传输_泵边(传输, 单次泵上限)) {
            struct timespec 小睡 = {.tv_sec = 0, .tv_nsec = 1000000L};
            nanosleep(&小睡, NULL);
        }
    }
}

static bool 解析入站(插件传输 *传输, 边条目 *边, const 进程项 *项,
                   ag_buf *载荷, ag_buf *响应, bool *已回复,
                   ag_error *错误)
{
    if (项->类型 == 进程消息_方法结果) {
        完成等待(传输, 项->调用标识, 0, 边->索引, 项->状态,
                 载荷 ? 载荷->数据 : NULL, 载荷 ? 载荷->长度 : 0);
        return true;
    }
    if (项->类型 != 进程消息_方法调用) {
        return true;
    }
    进程调用头 头;
    const void *主体 = NULL;
    size_t 主体长度 = 0;
    ag_error 解码错误;
    清空错误(&解码错误);
    if (!载荷 || !进程调用_解码(载荷->数据, 载荷->长度, &头, &主体,
                                  &主体长度, &解码错误)) {
        发送边错误结果(传输, 边, 项->调用标识, AG_ERR_INVALID,
                    "invalid process call payload");
        return true;
    }
    if (头.调用者[0] == '\0' || strcmp(头.调用者, 边->对端) != 0 ||
        strcmp(头.目标, 传输->标识) != 0) {
        发送边错误结果(传输, 边, 项->调用标识, AG_ERR_PERMISSION,
                    "process call identity mismatch");
        return true;
    }
    {
        ag_buf 回复;
        初始化缓冲(&回复);
        bool 是事件 = false;
        入站调用标识 = 项->调用标识;
        入站边索引 = 边->索引;
        入站已延迟 = false;
        int 状态 = 传输_处理调用(传输, 头.调用者, 头.接口, 头.方法,
                                  主体, 主体长度, &回复, &是事件, 错误);
        if (!是事件 && !入站已延迟) {
            if (状态 != AG_OK && 回复.长度 == 0 && 错误 &&
                错误->消息[0]) {
                缓冲追加(&回复, 错误->消息, strlen(错误->消息));
            }
            if (!发送边结果(传输, 边, 项->调用标识, 状态, 回复.数据,
                          回复.长度)) {
                /* 响应超过 arena/队列容量时不能静默丢弃：对端会一直等
                 * 到 120 秒超时。回一个小错误，让调用方立即失败。 */
                发送边错误结果(
                    传输, 边, 项->调用标识,
                    状态 == AG_OK ? AG_ERR_LIMIT : 状态,
                    状态 == AG_OK
                         ? "response exceeds plugin IPC limit"
                         : (错误 && 错误->消息[0] ? 错误->消息
                                                  : "remote call failed"));
            }
            if (已回复) {
                *已回复 = true;
            }
        }
        释放缓冲(&回复);
    }
    return true;
}

static void 传输跟踪回调(void *用户, const ag_trace_event *事件);

int 传输_创建(插件SDK *sdk, const char *插件标识, 插件传输 **输出,
              ag_error *错误)
{
    if (!sdk || !插件标识 || !*插件标识 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid plugin transport");
        return AG_ERR_INVALID;
    }
    插件传输 *传输 = calloc(1, sizeof(*传输));
    if (!传输) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    传输->sdk = sdk;
    复制字符串(传输->标识, 插件标识, sizeof(传输->标识));
    传输->主线程 = pthread_self();
    atomic_init(&传输->已启用, false);
    atomic_init(&传输->正在停止, false);
    pthread_mutex_init(&传输->接口锁, NULL);
    pthread_mutex_init(&传输->等待锁, NULL);
    pthread_mutex_init(&传输->边锁, NULL);
    pthread_mutex_init(&传输->宿主锁, NULL);
    pthread_mutex_init(&传输->宿主发送锁, NULL);
    pthread_mutex_init(&传输->延迟锁, NULL);
    pthread_mutex_init(&传输->出站锁, NULL);
    设置跟踪接收器(传输跟踪回调, 传输);
    pthread_condattr_t 属性;
    if (pthread_condattr_init(&属性) == 0) {
        (void)pthread_condattr_setclock(&属性, CLOCK_MONOTONIC);
        pthread_cond_init(&传输->等待条件, &属性);
        pthread_condattr_destroy(&属性);
    } else {
        pthread_cond_init(&传输->等待条件, NULL);
    }
    /* 边表按宿主的单进程上限预留，运行期追加可选依赖边时地址不移动，
     * 工作线程可以安全持有已找到的 边条目 指针。 */
    传输->边容量 = AG_PROCESS_PLUGIN_MAX_EDGES;
    传输->边 = calloc(传输->边容量, sizeof(*传输->边));
    if (!传输->边) {
        传输_销毁(传输);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    size_t 初始边数量 = 插件SDK_边数量(sdk);
    if (初始边数量 > 传输->边容量) {
        传输_销毁(传输);
        设置错误(错误, AG_ERR_LIMIT, "too many dependency edges");
        return AG_ERR_LIMIT;
    }
    for (size_t 索引 = 0; 索引 < 初始边数量; 索引++) {
        边条目 *边 = &传输->边[索引];
        边->索引 = (uint32_t)索引;
        pthread_mutex_init(&边->发送锁, NULL);
        if (!插件SDK_取边(sdk, (uint32_t)索引, &边->边, 错误)) {
            传输_销毁(传输);
            return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
        }
        复制字符串(边->对端, 边->边.对端, sizeof(边->对端));
        传输->边数量++;
    }
    *输出 = 传输;
    return AG_OK;
}

void 传输_销毁(插件传输 *传输)
{
    if (!传输) {
        return;
    }
    atomic_store_explicit(&传输->正在停止, true, memory_order_release);
    设置跟踪接收器(NULL, NULL);
    pthread_mutex_lock(&传输->等待锁);
    pthread_cond_broadcast(&传输->等待条件);
    待响应 *等待 = 传输->待响应表;
    传输->待响应表 = NULL;
    pthread_mutex_unlock(&传输->等待锁);
    while (等待) {
        待响应 *下一个 = 等待->下一个;
        释放缓冲(&等待->响应);
        free(等待);
        等待 = 下一个;
    }
    pthread_mutex_lock(&传输->接口锁);
    接口处理 *接口 = 传输->接口表;
    传输->接口表 = NULL;
    pthread_mutex_unlock(&传输->接口锁);
    while (接口) {
        接口处理 *下一个 = 接口->下一个;
        free(接口);
        接口 = 下一个;
    }
    if (传输->边) {
        for (size_t 索引 = 0; 索引 < 传输->边数量; 索引++) {
            pthread_mutex_destroy(&传输->边[索引].发送锁);
        }
        free(传输->边);
    }
    while (传输->别名表) {
        边别名 *别名 = 传输->别名表;
        传输->别名表 = 别名->下一个;
        free(别名);
    }
    pthread_cond_destroy(&传输->等待条件);
    pthread_mutex_destroy(&传输->宿主发送锁);
    pthread_mutex_destroy(&传输->宿主锁);
    pthread_mutex_destroy(&传输->等待锁);
    pthread_mutex_destroy(&传输->接口锁);
    pthread_mutex_destroy(&传输->边锁);
    while (传输->延迟表) {
        延迟调用 *项 = 传输->延迟表;
        传输->延迟表 = 项->下一个;
        free(项);
    }
    pthread_mutex_destroy(&传输->延迟锁);
    pthread_mutex_lock(&传输->出站锁);
    while (传输->出站头) {
        宿主出站 *项 = 传输->出站头;
        传输->出站头 = 项->下一个;
        free(项);
    }
    传输->出站尾 = NULL;
    传输->出站字节 = 0;
    传输->出站数量 = 0;
    pthread_mutex_unlock(&传输->出站锁);
    pthread_mutex_destroy(&传输->出站锁);
    free(传输);
}

bool 传输_注册接口(插件传输 *传输, const char *接口标识,
                  传输方法_fn 处理, void *用户)
{
    if (!传输 || !接口标识 || !*接口标识 || !处理) {
        return false;
    }
    接口处理 *条目 = calloc(1, sizeof(*条目));
    if (!条目) {
        return false;
    }
    复制字符串(条目->标识, 接口标识, sizeof(条目->标识));
    条目->处理 = 处理;
    条目->用户 = 用户;
    pthread_mutex_lock(&传输->接口锁);
    条目->下一个 = 传输->接口表;
    传输->接口表 = 条目;
    pthread_mutex_unlock(&传输->接口锁);
    return true;
}

void 传输_设置事件处理(插件传输 *传输, 传输事件_fn 处理, void *用户)
{
    if (!传输) {
        return;
    }
    传输->事件处理 = 处理;
    传输->事件用户 = 用户;
}

void 传输_设置已启用(插件传输 *传输, bool 已启用)
{
    if (!传输) {
        return;
    }
    atomic_store_explicit(&传输->已启用, 已启用, memory_order_release);
}

bool 传输_已启用(const 插件传输 *传输)
{
    return 传输 && atomic_load_explicit(&传输->已启用,
                                          memory_order_acquire);
}

static bool 入队宿主出站(插件传输 *传输, uint64_t 标识, const void *数据,
                        size_t 长度, ag_error *错误)
{
    if (!传输 || (长度 && !数据)) {
        设置错误(错误, AG_ERR_INVALID, "invalid host outbound payload");
        return false;
    }
    if (长度 > 宿主出站上限字节) {
        设置错误(错误, AG_ERR_LIMIT, "host outbound payload too large");
        return false;
    }
    宿主出站 *项 = malloc(sizeof(*项) + 长度);
    if (!项) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    项->下一个 = NULL;
    项->标识 = 标识;
    项->长度 = 长度;
    if (长度) {
        memcpy(项->数据, 数据, 长度);
    }
    pthread_mutex_lock(&传输->出站锁);
    if (传输->出站数量 >= 宿主出站上限数量 ||
        传输->出站字节 + 长度 > 宿主出站上限字节) {
        pthread_mutex_unlock(&传输->出站锁);
        free(项);
        设置错误(错误, AG_ERR_LIMIT, "host outbound queue full");
        return false;
    }
    项->下一个 = NULL;
    传输->出站字节 += 长度;
    传输->出站数量++;
    if (传输->出站尾) {
        传输->出站尾->下一个 = 项;
    } else {
        传输->出站头 = 项;
    }
    传输->出站尾 = 项;
    pthread_mutex_unlock(&传输->出站锁);
    return true;
}

/* 只在 SDK 主线程调用：把工作线程排队的宿主通知按序发出。 */
static void 排空宿主出站(插件传输 *传输)
{
    if (!传输 || !在主流(传输)) {
        return;
    }
    for (;;) {
        pthread_mutex_lock(&传输->出站锁);
        宿主出站 *项 = 传输->出站头;
        if (项) {
            传输->出站头 = 项->下一个;
            if (!传输->出站头) {
                传输->出站尾 = NULL;
            }
            传输->出站字节 -= 项->长度;
            传输->出站数量--;
        }
        pthread_mutex_unlock(&传输->出站锁);
        if (!项) {
            break;
        }
        bool 成功 = 插件SDK_发送(传输->sdk, 进程消息_方法调用, 项->标识,
                                 0, 项->数据, (uint32_t)项->长度);
        if (!成功) {
            fprintf(stderr,
                    "plugin transport: drop host outbound call %llu\n",
                    (unsigned long long)项->标识);
            完成等待(传输, 项->标识, 1, 0, AG_ERR_IO, NULL, 0);
        }
        free(项);
    }
}

static bool 发送宿主请求可直发(插件传输 *传输, const char *接口,
                            const char *方法, const void *主体, size_t 长度,
                            uint64_t 标识, bool 允许直发, ag_error *错误)
{
    进程调用头 头;
    进程调用头_初始化(&头, 传输->标识, 进程目标_宿主, 接口, 方法);
    ag_buf 编码;
    初始化缓冲(&编码);
    bool 成功 = 进程调用_编码(&头, 主体, 长度, &编码, 错误);
    if (!成功) {
        释放缓冲(&编码);
        return false;
    }
    /* 没有依赖边的插件不会收到 SDK 的空闲回调，排队的通知永远发不出去；
     * 这种插件退化为原来的直接发送（仍受宿主发送锁保护）。 */
    if (!在主流(传输) && !(允许直发 && 传输->边数量 == 0)) {
        成功 = 入队宿主出站(传输, 标识, 编码.数据, 编码.长度, 错误);
        释放缓冲(&编码);
        return 成功;
    }
    pthread_mutex_lock(&传输->宿主发送锁);
    成功 = 插件SDK_发送(传输->sdk, 进程消息_方法调用, 标识, 0,
                        编码.数据, (uint32_t)编码.长度);
    pthread_mutex_unlock(&传输->宿主发送锁);
    if (!成功) {
        设置错误(错误, AG_ERR_IO, "send host call failed");
    }
    释放缓冲(&编码);
    return 成功;
}

static bool 发送宿主请求(插件传输 *传输, const char *接口,
                      const char *方法, const void *主体, size_t 长度,
                      uint64_t 标识, ag_error *错误)
{
    return 发送宿主请求可直发(传输, 接口, 方法, 主体, 长度, 标识,
                              false, 错误);
}

/* 官方 SDK 只负责解码宿主转发来的跟踪事件，不安装本进程的 trace sink。
 * 插件内产生的 trace 仍要按共享控制块的转发开关发给宿主；没有观察者时
 * 宿主会丢弃。 */
static void 传输跟踪回调(void *用户, const ag_trace_event *事件)
{
    插件传输 *传输 = (插件传输 *)用户;
    if (!传输 || !事件 ||
        atomic_load_explicit(&传输->正在停止, memory_order_acquire)) {
        return;
    }
    进程共享区 *区 = 插件SDK_共享区(传输->sdk);
    if (区 && 区->控制 &&
        !atomic_load_explicit(&区->控制->跟踪转发,
                              memory_order_acquire)) {
        return;
    }
    ag_buf 编码;
    初始化缓冲(&编码);
    ag_error 错误;
    清空错误(&错误);
    if (进程跟踪_编码(事件, &编码, &错误)) {
        (void)传输_通知宿主(传输, 进程接口_跟踪, 进程方法_跟踪,
                            编码.数据, 编码.长度, &错误);
    }
    释放缓冲(&编码);
}

bool 传输_通知宿主(插件传输 *传输, const char *接口, const char *方法,
                   const void *主体, size_t 长度, ag_error *错误)
{
    if (!传输 || !接口 || !方法) {
        设置错误(错误, AG_ERR_INVALID, "invalid host notification");
        return false;
    }
    return 发送宿主请求可直发(传输, 接口, 方法, 主体, 长度,
                             取标识(传输), true, 错误);
}

bool 传输_订阅钩子(插件传输 *传输, const char *事件, ag_error *错误)
{
    if (!传输 || !事件 || !*事件) {
        设置错误(错误, AG_ERR_INVALID, "invalid hook name");
        return false;
    }
    /* 必须走 SDK 内部标识：宿主随订阅结果用 SCM_RIGHTS 发事件环 fd，
     * 只有内部调用结果路径会调用 SDK事件环_接收。用普通调用 ID 会导致
     * hook.add 成功但事件环 fd 永远不被登记，插件收不到任何钩子事件。 */
    return 插件SDK_订阅钩子(传输->sdk, 事件, 错误);
}

bool 传输_订阅观察器(插件传输 *传输, ag_error *错误)
{
    if (!传输) {
        设置错误(错误, AG_ERR_INVALID, "invalid plugin transport");
        return false;
    }
    return 插件SDK_订阅观察者(传输->sdk, 错误);
}

static bool 构造调用(插件传输 *传输, 边条目 *边, const char *接口,
                    const char *方法, const void *请求, size_t 长度,
                    uint64_t 标识, ag_buf *编码, ag_error *错误)
{
    进程调用头 头;
    进程调用头_初始化(&头, 传输->标识, 边->对端, 接口, 方法);
    初始化缓冲(编码);
    if (!进程调用_编码(&头, 请求, 长度, 编码, 错误)) {
        /* 保留 进程调用_编码 给出的 AG_ERR_LIMIT，不要一律改写成 NOMEM；
         * 调用方需要区分“请求过大”和“内存不足”。 */
        if (错误 && 错误->代码 == 0) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory encoding call");
        } else if (!错误) {
            fprintf(stderr, "plugin transport: cannot encode call to %s\n",
                    边 ? 边->对端 : "?");
        }
        释放缓冲(编码);
        return false;
    }
    return true;
}

bool 传输_调用(插件传输 *传输, const char *目标, const char *接口,
               const char *方法, const void *请求, size_t 长度,
               ag_buf *响应, int 超时毫秒, ag_error *错误)
{
    if (!传输 || !目标 || !接口 || !方法) {
        设置错误(错误, AG_ERR_INVALID, "invalid process call");
        return false;
    }
    边条目 *边 = 确保边(传输, 目标, 错误);
    if (!边) {
        return false;
    }
    uint64_t 标识 = 取标识(传输);
    ag_buf 编码;
    if (!构造调用(传输, 边, 接口, 方法, 请求, 长度, 标识, &编码,
                  错误)) {
        return false;
    }
    待响应 *等待 = 登记等待(传输, 标识, 0, 边->索引);
    if (!等待) {
        释放缓冲(&编码);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    进程项 项;
    memset(&项, 0, sizeof(项));
    项.类型 = 进程消息_方法调用;
    项.调用标识 = 标识;
    bool 发送成功 = 发送边数据(传输, 边, &项, 编码.数据, 编码.长度);
    释放缓冲(&编码);
    if (!发送成功) {
        摘除等待(传输, 等待);
        释放缓冲(&等待->响应);
        free(等待);
        设置错误(错误, AG_ERR_LIMIT, "process edge queue full");
        return false;
    }
    return 等待完成(传输, 等待, 超时毫秒, 响应, 错误);
}

bool 传输_通知(插件传输 *传输, const char *目标, const char *接口,
               const char *方法, const void *主体, size_t 长度,
               ag_error *错误)
{
    if (!传输 || !目标 || !接口 || !方法) {
        设置错误(错误, AG_ERR_INVALID, "invalid process notification");
        return false;
    }
    边条目 *边 = 确保边(传输, 目标, 错误);
    if (!边) {
        return false;
    }
    uint64_t 标识 = 取标识(传输);
    ag_buf 编码;
    if (!构造调用(传输, 边, 接口, 方法, 主体, 长度, 标识, &编码,
                  错误)) {
        return false;
    }
    进程项 项;
    memset(&项, 0, sizeof(项));
    项.类型 = 进程消息_方法调用;
    项.调用标识 = 标识;
    bool 成功 = 发送边数据(传输, 边, &项, 编码.数据, 编码.长度);
    释放缓冲(&编码);
    if (!成功) {
        设置错误(错误, AG_ERR_LIMIT, "process edge queue full");
    }
    return 成功;
}

bool 传输_管理调用(插件传输 *传输, const char *方法, const char *参数JSON,
                   ag_buf *输出, ag_error *错误)
{
    if (!传输 || !方法 || !*方法) {
        设置错误(错误, AG_ERR_INVALID, "invalid management call");
        return false;
    }
    if (在主流(传输) || !传输_已启用(传输)) {
        设置错误(错误, AG_ERR_BUSY,
                 "management calls require an enabled worker thread");
        return false;
    }
    const char *参数 = 参数JSON && *参数JSON ? 参数JSON : "{}";
    pthread_mutex_lock(&传输->宿主锁);
    uint64_t 标识 = 宿主标识高位 | 取标识(传输);
    待响应 *等待 = 登记等待(传输, 标识, 1, 0);
    if (!等待) {
        pthread_mutex_unlock(&传输->宿主锁);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    bool 成功 = 发送宿主请求(传输, 进程接口_管理, 方法, 参数,
                             strlen(参数), 标识, 错误);
    if (成功) {
        成功 = 等待完成(传输, 等待, 默认调用超时毫秒, 输出, 错误);
    } else {
        摘除等待(传输, 等待);
        释放缓冲(&等待->响应);
        free(等待);
    }
    pthread_mutex_unlock(&传输->宿主锁);
    return 成功;
}

void 传输_完成宿主结果(插件传输 *传输, uint64_t 标识, int32_t 状态,
                     const void *主体, size_t 长度)
{
    if (!传输 || (标识 & 宿主标识高位) == 0) {
        return;
    }
    完成等待(传输, 标识, 1, 0, 状态, 主体, 长度);
}

bool 传输_泵边(插件传输 *传输, int 条目上限)
{
    if (!传输) {
        return false;
    }
    排空宿主出站(传输);
    if (条目上限 <= 0) {
        条目上限 = 单次泵上限;
    }
    处理边请求(传输);
    同步新边(传输);
    bool 有数据 = false;
    int 已处理 = 0;
    for (size_t 索引 = 0; 索引 < 传输->边数量; 索引++) {
        边条目 *边 = &传输->边[索引];
        if (边已失败(边)) {
            失败边等待(传输, 边->索引);
        }
        for (;;) {
            进程项 项;
            ag_buf 载荷;
            初始化缓冲(&载荷);
            ag_error 错误;
            清空错误(&错误);
            if (!插件SDK_边接收(&边->边, 0, &项, &载荷, &错误)) {
                释放缓冲(&载荷);
                break;
            }
            有数据 = true;
            (void)解析入站(传输, 边, &项, &载荷, NULL, NULL, &错误);
            释放缓冲(&载荷);
            if (++已处理 >= 条目上限) {
                return 有数据;
            }
        }
    }
    return 有数据;
}

int 传输_处理调用(插件传输 *传输, const char *调用者, const char *接口,
                  const char *方法, const void *主体, size_t 长度,
                  ag_buf *响应, bool *是事件, ag_error *错误)
{
    if (是事件) {
        *是事件 = false;
    }
    if (!传输 || !接口 || !方法) {
        设置错误(错误, AG_ERR_INVALID, "invalid inbound call");
        return AG_ERR_INVALID;
    }
    排空宿主出站(传输);
    if (strcmp(接口, 进程接口_钩子) == 0 ||
        strcmp(接口, 进程接口_跟踪) == 0) {
        if (是事件) {
            *是事件 = true;
        }
        if (传输->事件处理) {
            (void)传输->事件处理(传输->事件用户, 调用者, 方法, 主体,
                                 长度, 错误);
        }
        return AG_OK;
    }
    if (!传输_已启用(传输)) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "plugin is not enabled");
        return AG_ERR_UNSUPPORTED;
    }
    接口处理 *处理 = NULL;
    pthread_mutex_lock(&传输->接口锁);
    for (接口处理 *项 = 传输->接口表; 项; 项 = 项->下一个) {
        if (strcmp(项->标识, 接口) == 0) {
            处理 = 项;
            break;
        }
    }
    pthread_mutex_unlock(&传输->接口锁);
    if (!处理) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "unknown interface %s", 接口);
        return AG_ERR_UNSUPPORTED;
    }
    bool 成功 = 处理->处理(处理->用户, 调用者, 接口, 方法, 主体, 长度,
                            响应, 错误);
    return 成功 ? AG_OK
                : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

void 传输_分发钩子(插件传输 *传输, const char *事件, const void *载荷,
                   size_t 长度)
{
    if (!传输 || !事件) {
        return;
    }
    ag_error 错误;
    清空错误(&错误);
    (void)传输_处理调用(传输, NULL, 进程接口_钩子, 事件, 载荷, 长度,
                         NULL, NULL, &错误);
}

void 传输_分发生命周期(插件传输 *传输, uint32_t 状态, const char *标识)
{
    if (!传输) {
        return;
    }
    if (标识 && strcmp(标识, 传输->标识) == 0) {
        if (状态 == 插件SDK_生命周期_启用) {
            传输_设置已启用(传输, true);
        } else if (状态 == 插件SDK_生命周期_停用 ||
                   状态 == 插件SDK_生命周期_卸载) {
            传输_设置已启用(传输, false);
        }
    }
    进程生命周期事件 事件;
    memset(&事件, 0, sizeof(事件));
    事件.状态 = 状态;
    复制字符串(事件.标识, 标识 ? 标识 : "", sizeof(事件.标识));
    ag_buf 编码;
    初始化缓冲(&编码);
    ag_error 错误;
    清空错误(&错误);
    if (进程生命周期_编码(&事件, &编码, &错误)) {
        传输_分发钩子(传输, AG_EVENT_PLUGIN_LIFECYCLE, 编码.数据,
                      编码.长度);
    }
    释放缓冲(&编码);
}
