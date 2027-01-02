/*
 * MCP (Model Context Protocol) client plugin.
 * 支持 stdio 与 Streamable HTTP/SSE、分页、timeout/env/cwd。
 *
 * Configuration lives in <workspace>/.agent/mcp.json:
 *   {"servers":[
 *     {"name":"local","command":"/path/server","args":["..."],
 *      "timeout_ms":5000,"env":{"KEY":"VALUE"},"cwd":"subdir"},
 *     {"name":"remote","transport":"http","url":"https://host/mcp",
 *      "headers":{"Authorization":"Bearer ..."},"timeout_ms":10000}
 *   ]}
 *
 * stdio servers are started with fork/exec and spoken to with
 * newline-delimited JSON-RPC 2.0 over stdin/stdout. HTTP servers use the MCP
 * Streamable HTTP transport (POST with JSON or SSE responses, optional
 * Mcp-Session-Id). Every remote tool is exposed as a local proxy tool named
 * mcp_<server>_<tool>.
 *
 * Requests to one server are serialized with a per-server mutex; different
 * servers run independently. Timeouts are configured per server.
 */

#include "agent/http.h"
#include "agent/kernel.h"
#include "插件宿主/util.h"
#include "agent/path_safety.h"
#include "agent/runtime.h"
#include "agent/runtime_tools.h"
#include "agent/session_runtime.h"
#include "agent/workspace.h"
#include "tool_common.h"
#include "ptrvec.h"
#include "yyjson.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define 默认请求超时毫秒 5000
#define 最大请求超时毫秒 600000
#define 配置文件最大字节 (1024u * 1024u)
#define 工具名最大长度 64
#define 进程结束等待毫秒 500
#define 响应正文最大字节 (8u * 1024u * 1024u)
#define 最大列表分页 512
#define 会话标识最大长度 256
#define 协议版本最大长度 64
#define HTTP等待轮询毫秒 20

typedef enum 传输类型 {
    传输_stdio = 0,
    传输_http,
} 传输类型;

typedef struct 键值条目 {
    char *名称;
    char *值;
} 键值条目;

typedef struct 服务器状态 {
    char *名称;
    char *工具前缀;
    传输类型 传输;

    int 超时毫秒;
    char *工作目录;
    ag_ptrvec 环境变量;
    ag_ptrvec 请求头;

    char *地址;
    char 会话标识[会话标识最大长度];
    char 协议版本[协议版本最大长度];

    pid_t 进程;
    int 写入描述符;
    int 读取描述符;
    bool 传输断开;
    ag_buf 读取缓冲;

    pthread_mutex_t 互斥锁;
    bool 互斥锁已初始化;
    atomic_bool 损坏;
    atomic_int 引用计数;

    ag_context 归属上下文;
    char *归属工作区;
    char *归属会话;
    bool 已登记进程;

    _Atomic int64_t 下一个请求标识;
} 服务器状态;

typedef struct 服务器进程归属 {
    服务器状态 *服务器;
    int 进程;
} 服务器进程归属;

static int 注册服务器进程回调(const ag_session_runtime_ops *操作,
                              void *状态, void *用户, ag_error *错误)
{
    服务器进程归属 *归属 = (服务器进程归属 *)用户;
    if (!操作 || !操作->注册进程 || !归属 || !归属->服务器) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session runtime unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 操作->注册进程(状态, 归属->服务器->归属工作区,
                          归属->服务器->归属会话, 归属->进程);
}

static int 注销服务器进程回调(const ag_session_runtime_ops *操作,
                              void *状态, void *用户, ag_error *错误)
{
    服务器进程归属 *归属 = (服务器进程归属 *)用户;
    (void)错误;
    if (操作 && 操作->注销进程 && 归属 && 归属->服务器) {
        操作->注销进程(状态, 归属->服务器->归属工作区, 归属->进程);
    }
    return AG_OK;
}

static bool 注册服务器进程(服务器状态 *服务器)
{
    if (!服务器 || !服务器->归属上下文 || !服务器->归属工作区 ||
        !服务器->归属会话 || !服务器->归属会话[0]) {
        return false;
    }
    服务器进程归属 归属 = {
        .服务器 = 服务器,
        .进程 = (int)服务器->进程,
    };
    ag_error 错误;
    清空错误(&错误);
    return 调用会话运行时(服务器->归属上下文, 注册服务器进程回调,
                           &归属, &错误) == AG_OK;
}

static void 注销服务器进程(服务器状态 *服务器)
{
    if (!服务器 || !服务器->归属上下文 || !服务器->归属工作区) {
        return;
    }
    服务器进程归属 归属 = {
        .服务器 = 服务器,
        .进程 = (int)服务器->进程,
    };
    ag_error 错误;
    清空错误(&错误);
    调用会话运行时(服务器->归属上下文, 注销服务器进程回调, &归属,
                    &错误);
}

static void 保留服务器(服务器状态 *服务器);
static void 释放服务器引用(服务器状态 *服务器);
static void 关闭服务器(服务器状态 *服务器);

typedef struct 代理工具状态 {
    ag_tool_spec 规格;
    服务器状态 *服务器;
    char *远程名称;
    char *名称副本;
    char *描述副本;
    char *模式副本;
    char *工作区;
    char *会话标识;
} 代理工具状态;

typedef struct MCP会话状态 MCP会话状态;

typedef struct 插件状态 {
    ag_context 上下文;
    pthread_mutex_t 锁;
    MCP会话状态 *会话列表;
    ag_runtime_tools_binding 接口;
    /* 工作区里的 .agent/mcp.json 可以指定任意命令。默认不自动执行，
     * 只信任宿主配置里显式写入的当前工作区路径。 */
    char *允许工作区;
} 插件状态;

struct MCP会话状态 {
    插件状态 *插件;
    char *工作区;
    char *会话标识;
    ag_ptrvec 服务器列表;
    ag_ptrvec 工具列表;
    bool 已加载;
    bool 加载中;
    pthread_cond_t 加载条件;
    bool 加载条件已初始化;
    MCP会话状态 *下一个;
};

/*
 * Mirror of ag_http_sink. Keep the field order identical to the core struct;
 * MCP only needs the trailing response-header callback and leaves the
 * transmit-completion hook unset.
 */
typedef struct MCP_HTTP接收器 {
    void *用户;
    void (*状态回调)(void *用户, int 状态);
    bool (*正文回调)(void *用户, const char *数据, size_t 长度);
    void (*发送完成回调)(void *用户);
    bool (*取消检查)(void *用户);
    void (*头回调)(void *用户, const char *名称, const char *值);
} MCP_HTTP接收器;

_Static_assert(offsetof(ag_http_sink, 用户) ==
                   offsetof(MCP_HTTP接收器, 用户),
               "ag_http_sink layout changed");
_Static_assert(offsetof(ag_http_sink, 状态回调) ==
                   offsetof(MCP_HTTP接收器, 状态回调),
               "ag_http_sink layout changed");
_Static_assert(offsetof(ag_http_sink, 正文回调) ==
                   offsetof(MCP_HTTP接收器, 正文回调),
               "ag_http_sink layout changed");
_Static_assert(offsetof(ag_http_sink, 取消检查) ==
                   offsetof(MCP_HTTP接收器, 取消检查),
               "ag_http_sink layout changed");

typedef struct 事件解析器 {
    bool 模式已定;
    bool 是SSE;
    ag_buf 行;
    ag_buf 事件数据;
    ag_buf 原文;
    yyjson_doc *响应;
    int64_t 期望标识;
    bool 期望响应;
    bool 正文过大;
} 事件解析器;

typedef struct MCP_HTTP工作 {
    pthread_mutex_t 锁;
    pthread_cond_t 条件;
    pthread_t 线程;
    bool 完成;
    bool 放弃;

    服务器状态 *服务器;
    char *地址;
    char *正文;
    size_t 正文长度;
    char **头名称;
    char **头值;
    size_t 头数量;
    int 超时毫秒;
    int64_t 截止时间;
    atomic_bool 取消;

    MCP_HTTP接收器 接收器;
    ag_http_request 请求;
    事件解析器 解析器;

    int 状态;
    bool 收集原文;
    int 结果码;
    ag_error 错误;
    char 会话标识[会话标识最大长度];
    bool 有会话标识;
} MCP_HTTP工作;

static int64_t 单调毫秒(void)
{
    struct timespec 时间;
    clock_gettime(CLOCK_MONOTONIC, &时间);
    return (int64_t)时间.tv_sec * 1000 + 时间.tv_nsec / 1000000;
}

static void 计算等待时刻(struct timespec *输出, int64_t 毫秒)
{
    clock_gettime(CLOCK_REALTIME, 输出);
    输出->tv_sec += (time_t)(毫秒 / 1000);
    输出->tv_nsec += (long)((毫秒 % 1000) * 1000000);
    if (输出->tv_nsec >= 1000000000L) {
        输出->tv_sec++;
        输出->tv_nsec -= 1000000000L;
    }
}

static uint32_t 工具名哈希(const char *名称)
{
    uint32_t 值 = 2166136261u;
    for (const unsigned char *游标 = (const unsigned char *)名称;
         游标 && *游标; 游标++) {
        值 ^= *游标;
        值 *= 16777619u;
    }
    return 值;
}

/* Keep tool names within the character set accepted by model providers.
 * Provider function names are capped at 64 bytes；超长名称用短哈希收尾，
 * 既保持可读前缀，又避免截断后同服务器工具重名。 */
static void 规范化工具名(char *名称)
{
    if (!名称) {
        return;
    }
    size_t 长度 = strlen(名称);
    for (size_t 索引 = 0; 索引 < 长度; 索引++) {
        unsigned char 字符 = (unsigned char)名称[索引];
        bool 合法 = (字符 >= 'a' && 字符 <= 'z') ||
                    (字符 >= 'A' && 字符 <= 'Z') ||
                    (字符 >= '0' && 字符 <= '9') ||
                    字符 == '_' || 字符 == '-';
        if (!合法) {
            名称[索引] = '_';
        }
    }
    if (长度 > 工具名最大长度) {
        uint32_t 哈希 = 工具名哈希(名称);
        char 后缀[16];
        snprintf(后缀, sizeof(后缀), "_%08x", (unsigned)哈希);
        size_t 前缀 = 工具名最大长度 - strlen(后缀);
        名称[前缀] = '\0';
        复制字符串(名称 + 前缀, 后缀,
                  工具名最大长度 - 前缀 + 1);
    }
}

static char *生成服务器前缀(const char *名称)
{
    char *前缀 = 格式化输出("mcp_%s", 名称);
    if (前缀) {
        规范化工具名(前缀);
    }
    return 前缀;
}

static bool 是空白字符(char 字符)
{
    return 字符 == ' ' || 字符 == '\t' || 字符 == '\r' || 字符 == '\n';
}

static bool 创建管道(int 管道[2])
{
    if (pipe(管道) != 0) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < 2; 索引++) {
        int 标志 = fcntl(管道[索引], F_GETFD);
        if (标志 >= 0) {
            (void)fcntl(管道[索引], F_SETFD, 标志 | FD_CLOEXEC);
        }
    }
    return true;
}

static bool 是否已取消(const ag_tool_exec *执行);

/*
 * Write everything to a pipe without letting SIGPIPE terminate the agent.
 * The signal is blocked only for the duration of the write, and a SIGPIPE
 * generated by this write is consumed again before the old mask is restored.
 */
static bool 写入全部(int 描述符, const void *数据, size_t 长度,
                    int64_t 截止时间, const ag_tool_exec *执行,
                    ag_error *错误)
{
    if (描述符 < 0 || (!数据 && 长度)) {
        return false;
    }
    sigset_t 屏蔽集合;
    sigset_t 旧集合;
    sigemptyset(&屏蔽集合);
    sigaddset(&屏蔽集合, SIGPIPE);
    bool 已屏蔽 = pthread_sigmask(SIG_BLOCK, &屏蔽集合, &旧集合) == 0;
    sigset_t 待处理集合;
    bool 原本有待处理 = false;
    if (已屏蔽 && sigpending(&待处理集合) == 0) {
        原本有待处理 = sigismember(&待处理集合, SIGPIPE) == 1;
    }

    const char *指针 = (const char *)数据;
    size_t 剩余 = 长度;
    bool 成功 = true;
    while (剩余 > 0) {
        if (是否已取消(执行)) {
            设置错误(错误, AG_ERR_CANCELLED, "MCP request cancelled");
            成功 = false;
            break;
        }
        if (单调毫秒() >= 截止时间) {
            设置错误(错误, AG_ERR_IO,
                     "timed out writing to MCP server");
            成功 = false;
            break;
        }
        ssize_t 数量 = write(描述符, 指针, 剩余);
        if (数量 > 0) {
            指针 += (size_t)数量;
            剩余 -= (size_t)数量;
            continue;
        }
        if (数量 < 0 && errno == EINTR) {
            continue;
        }
        if (数量 < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd 描述 = {.fd = 描述符, .events = POLLOUT};
            int 轮询结果 = poll(&描述, 1, 100);
            if (轮询结果 >= 0 || errno == EINTR) {
                continue;
            }
            设置错误(错误, AG_ERR_IO, "poll MCP stdin: %s",
                     strerror(errno));
            成功 = false;
            break;
        }
        设置错误(错误, AG_ERR_IO, "write MCP stdin: %s",
                 errno ? strerror(errno) : "closed pipe");
        成功 = false;
        break;
    }

    if (已屏蔽) {
        if (!成功 && !原本有待处理) {
            struct timespec 零 = {.tv_sec = 0, .tv_nsec = 0};
            while (sigtimedwait(&屏蔽集合, NULL, &零) < 0 && errno == EINTR) {
            }
        }
        (void)pthread_sigmask(SIG_SETMASK, &旧集合, NULL);
    }
    return 成功;
}

static void 移除已消费(ag_buf *缓冲, size_t 数量)
{
    if (数量 >= 缓冲->长度) {
        重置缓冲(缓冲);
        return;
    }
    memmove(缓冲->数据, 缓冲->数据 + 数量, 缓冲->长度 - 数量);
    缓冲->长度 -= 数量;
    缓冲->数据[缓冲->长度] = '\0';
}

/* Caller must have verified that a newline is present. */
static char *取出一行(服务器状态 *服务器, size_t *行长度, size_t *消耗长度)
{
    char *起点 = 服务器->读取缓冲.数据;
    char *换行位置 = memchr(起点, '\n', 服务器->读取缓冲.长度);
    size_t 长度 = (size_t)(换行位置 - 起点);
    *消耗长度 = 长度 + 1;
    if (长度 > 0 && 起点[长度 - 1] == '\r') {
        长度--;
    }
    *行长度 = 长度;
    return 起点;
}

static bool 是否已取消(const ag_tool_exec *执行)
{
    return 执行 && 执行->取消检查 && 执行->取消检查(执行->取消用户);
}

static void 提取错误文本(yyjson_val *根, char *输出, size_t 容量)
{
    if (!输出 || 容量 == 0) {
        return;
    }
    yyjson_val *错误对象 = yyjson_obj_get(根, "error");
    const char *消息 = 错误对象
                           ? yyjson_get_str(yyjson_obj_get(错误对象, "message"))
                           : NULL;
    yyjson_val *代码值 = 错误对象 ? yyjson_obj_get(错误对象, "code") : NULL;
    if (消息 && 代码值 && yyjson_is_int(代码值)) {
        snprintf(输出, 容量, "MCP error %lld: %s",
                 (long long)yyjson_get_sint(代码值), 消息);
    } else if (消息) {
        snprintf(输出, 容量, "MCP error: %s", 消息);
    } else {
        snprintf(输出, 容量, "MCP server returned an error");
    }
}

static bool 标识匹配(yyjson_val *值, int64_t 期望)
{
    if (!值) {
        return false;
    }
    if (yyjson_is_sint(值)) {
        return yyjson_get_sint(值) == 期望;
    }
    if (yyjson_is_uint(值)) {
        uint64_t 无符号 = yyjson_get_uint(值);
        return 无符号 <= (uint64_t)INT64_MAX && (int64_t)无符号 == 期望;
    }
    if (yyjson_is_str(值)) {
        const char *文本 = yyjson_get_str(值);
        if (!文本 || !*文本) {
            return false;
        }
        char *结束 = NULL;
        errno = 0;
        long long 解析值 = strtoll(文本, &结束, 10);
        return errno == 0 && 结束 && *结束 == '\0' && 解析值 == 期望;
    }
    return false;
}

/* Finds the JSON-RPC response object with the expected id. */
static yyjson_val *查找响应项(yyjson_val *根, int64_t 标识)
{
    if (yyjson_is_arr(根)) {
        yyjson_arr_iter 迭代;
        yyjson_arr_iter_init(根, &迭代);
        yyjson_val *项;
        while ((项 = yyjson_arr_iter_next(&迭代)) != NULL) {
            yyjson_val *匹配 = 查找响应项(项, 标识);
            if (匹配) {
                return 匹配;
            }
        }
        return NULL;
    }
    if (!yyjson_is_obj(根)) {
        return NULL;
    }
    if (yyjson_obj_get(根, "method")) {
        /* A server-initiated request or notification. */
        return NULL;
    }
    if (!yyjson_obj_get(根, "result") && !yyjson_obj_get(根, "error")) {
        return NULL;
    }
    return 标识匹配(yyjson_obj_get(根, "id"), 标识) ? 根 : NULL;
}

static void 初始化事件解析器(事件解析器 *解析器, int64_t 期望标识,
                              bool 期望响应)
{
    memset(解析器, 0, sizeof(*解析器));
    初始化缓冲(&解析器->行);
    初始化缓冲(&解析器->事件数据);
    初始化缓冲(&解析器->原文);
    解析器->期望标识 = 期望标识;
    解析器->期望响应 = 期望响应;
}

static void 释放事件解析器(事件解析器 *解析器)
{
    释放缓冲(&解析器->行);
    释放缓冲(&解析器->事件数据);
    释放缓冲(&解析器->原文);
    if (解析器->响应) {
        yyjson_doc_free(解析器->响应);
        解析器->响应 = NULL;
    }
}

static bool 派发SSE事件(事件解析器 *解析器)
{
    if (解析器->事件数据.长度 == 0) {
        return false;
    }
    while (解析器->事件数据.长度 &&
           解析器->事件数据.数据[解析器->事件数据.长度 - 1] == '\n') {
        解析器->事件数据.长度--;
    }
    if (解析器->事件数据.长度 == 0) {
        重置缓冲(&解析器->事件数据);
        return false;
    }
    yyjson_doc *文档 = yyjson_read(解析器->事件数据.数据,
                                   解析器->事件数据.长度, 0);
    重置缓冲(&解析器->事件数据);
    if (!文档) {
        return false;
    }
    yyjson_val *匹配 = 查找响应项(yyjson_doc_get_root(文档),
                                  解析器->期望标识);
    if (匹配) {
        解析器->响应 = 文档;
        return true;
    }
    yyjson_doc_free(文档);
    return false;
}

static bool 处理SSE行(事件解析器 *解析器, const char *行, size_t 长度)
{
    if (长度 == 0) {
        return 派发SSE事件(解析器);
    }
    if (行[0] == ':') {
        return false;
    }
    const char *冒号 = memchr(行, ':', 长度);
    size_t 字段长度 = 冒号 ? (size_t)(冒号 - 行) : 长度;
    if (字段长度 != 4 || memcmp(行, "data", 4) != 0) {
        return false;
    }
    const char *值 = 冒号 ? 冒号 + 1 : 行 + 长度;
    size_t 值长度 = 冒号 ? 长度 - 字段长度 - 1 : 0;
    if (值长度 && *值 == ' ') {
        值++;
        值长度--;
    }
    if (!缓冲追加(&解析器->事件数据, 值, 值长度) ||
        !缓冲追加字符(&解析器->事件数据, '\n')) {
        解析器->正文过大 = true;
        return false;
    }
    if (解析器->事件数据.长度 > 响应正文最大字节) {
        解析器->正文过大 = true;
        return false;
    }
    return false;
}

static bool 输入SSE(事件解析器 *解析器, const char *数据, size_t 长度)
{
    if (!缓冲追加(&解析器->行, 数据, 长度)) {
        解析器->正文过大 = true;
        return false;
    }
    for (;;) {
        char *换行位置 = memchr(解析器->行.数据, '\n', 解析器->行.长度);
        if (!换行位置) {
            break;
        }
        size_t 行长 = (size_t)(换行位置 - 解析器->行.数据);
        if (行长 && 解析器->行.数据[行长 - 1] == '\r') {
            行长--;
        }
        size_t 消耗长度 = (size_t)(换行位置 - 解析器->行.数据) + 1;
        解析器->行.数据[行长] = '\0';
        bool 找到 = 处理SSE行(解析器, 解析器->行.数据, 行长);
        移除已消费(&解析器->行, 消耗长度);
        if (找到) {
            return true;
        }
    }
    if (解析器->行.长度 > 响应正文最大字节) {
        解析器->正文过大 = true;
        return false;
    }
    return false;
}

static bool 结束SSE(事件解析器 *解析器)
{
    if (解析器->响应) {
        return true;
    }
    if (解析器->行.长度) {
        size_t 行长 = 解析器->行.长度;
        if (行长 && 解析器->行.数据[行长 - 1] == '\r') {
            行长--;
        }
        解析器->行.数据[行长] = '\0';
        bool 找到 = 处理SSE行(解析器, 解析器->行.数据, 行长);
        重置缓冲(&解析器->行);
        if (找到) {
            return true;
        }
    }
    return 派发SSE事件(解析器);
}

static bool 完成响应解析(事件解析器 *解析器)
{
    if (解析器->响应) {
        return true;
    }
    if (!解析器->期望响应) {
        return true;
    }
    if (解析器->模式已定 && 解析器->是SSE) {
        return 结束SSE(解析器);
    }
    if (解析器->原文.长度 == 0) {
        return false;
    }
    yyjson_doc *文档 = yyjson_read(解析器->原文.数据, 解析器->原文.长度, 0);
    if (!文档) {
        return false;
    }
    yyjson_val *匹配 = 查找响应项(yyjson_doc_get_root(文档),
                                  解析器->期望标识);
    if (匹配) {
        解析器->响应 = 文档;
        return true;
    }
    yyjson_doc_free(文档);
    return false;
}

static void HTTP状态回调(void *用户, int 状态)
{
    MCP_HTTP工作 *工作 = (MCP_HTTP工作 *)用户;
    工作->状态 = 状态;
    if (状态 < 200 || 状态 >= 300) {
        工作->收集原文 = true;
    }
}

static bool HTTP正文回调(void *用户, const char *数据, size_t 长度)
{
    MCP_HTTP工作 *工作 = (MCP_HTTP工作 *)用户;
    事件解析器 *解析器 = &工作->解析器;
    if (工作->收集原文) {
        if (!缓冲追加(&解析器->原文, 数据, 长度) ||
            解析器->原文.长度 > 响应正文最大字节) {
            解析器->正文过大 = true;
            return false;
        }
        return true;
    }
    if (!解析器->模式已定) {
        for (size_t 索引 = 0; 索引 < 长度; 索引++) {
            if (是空白字符(数据[索引])) {
                continue;
            }
            解析器->模式已定 = true;
            解析器->是SSE = 数据[索引] != '{' && 数据[索引] != '[';
            break;
        }
    }
    if (!解析器->模式已定 || !解析器->是SSE) {
        if (!缓冲追加(&解析器->原文, 数据, 长度) ||
            解析器->原文.长度 > 响应正文最大字节) {
            解析器->正文过大 = true;
            return false;
        }
        return true;
    }
    (void)输入SSE(解析器, 数据, 长度);
    if (解析器->正文过大) {
        return false;
    }
    return 解析器->响应 == NULL;
}

static bool HTTP取消检查(void *用户)
{
    MCP_HTTP工作 *工作 = (MCP_HTTP工作 *)用户;
    if (atomic_load(&工作->取消)) {
        return true;
    }
    if (单调毫秒() >= 工作->截止时间) {
        atomic_store(&工作->取消, true);
        return true;
    }
    return false;
}

static void HTTP头回调(void *用户, const char *名称, const char *值)
{
    if (!名称 || !值) {
        return;
    }
    MCP_HTTP工作 *工作 = (MCP_HTTP工作 *)用户;
    if (strcasecmp(名称, "Mcp-Session-Id") == 0 && *值) {
        复制字符串(工作->会话标识, 值, sizeof(工作->会话标识));
        工作->有会话标识 = true;
    }
}

static void 释放HTTP工作(MCP_HTTP工作 *工作)
{
    if (!工作) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 工作->头数量; 索引++) {
        free(工作->头名称[索引]);
        free(工作->头值[索引]);
    }
    free(工作->头名称);
    free(工作->头值);
    free(工作->地址);
    free(工作->正文);
    释放事件解析器(&工作->解析器);
    pthread_cond_destroy(&工作->条件);
    pthread_mutex_destroy(&工作->锁);
    服务器状态 *服务器 = 工作->服务器;
    free(工作);
    if (服务器) {
        释放服务器引用(服务器);
    }
}

static void 追加请求头(MCP_HTTP工作 *工作, size_t *索引, const char *名称,
                       const char *值)
{
    工作->头名称[*索引] = 复制文本(名称);
    工作->头值[*索引] = 复制文本(值);
    (*索引)++;
}

static MCP_HTTP工作 *创建HTTP工作(服务器状态 *服务器, const char *正文,
                                  size_t 正文长度, int64_t 标识,
                                  ag_error *错误)
{
    MCP_HTTP工作 *工作 = 分配清零内存(1, sizeof(*工作));
    if (!工作) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    工作->服务器 = 服务器;
    工作->超时毫秒 = 服务器->超时毫秒;
    工作->截止时间 = 单调毫秒() + 服务器->超时毫秒;
    atomic_init(&工作->取消, false);
    初始化事件解析器(&工作->解析器, 标识, 标识 != 0);
    if (pthread_mutex_init(&工作->锁, NULL) != 0) {
        free(工作);
        设置错误(错误, AG_ERR_IO, "cannot initialize HTTP mutex");
        return NULL;
    }
    if (pthread_cond_init(&工作->条件, NULL) != 0) {
        pthread_mutex_destroy(&工作->锁);
        free(工作);
        设置错误(错误, AG_ERR_IO, "cannot initialize HTTP condition");
        return NULL;
    }

    /* Keep the server alive even if the caller abandons this request. */
    保留服务器(服务器);

    size_t 配置头数量 = 服务器->请求头.长度;
    size_t 总数 = 2 + 配置头数量;
    if (服务器->会话标识[0]) {
        总数++;
    }
    if (服务器->协议版本[0]) {
        总数++;
    }
    工作->头名称 = 分配清零内存(总数 ? 总数 : 1, sizeof(char *));
    工作->头值 = 分配清零内存(总数 ? 总数 : 1, sizeof(char *));
    工作->地址 = 复制文本(服务器->地址 ? 服务器->地址 : "");
    工作->正文 = 复制文本长度(正文 ? 正文 : "", 正文长度);
    工作->正文长度 = 正文长度;
    bool 成功 = 工作->头名称 && 工作->头值 && 工作->地址 && 工作->正文;
    size_t 索引 = 0;
    if (成功) {
        追加请求头(工作, &索引, "Content-Type", "application/json");
        追加请求头(工作, &索引, "Accept",
                  "application/json, text/event-stream");
        for (size_t 项 = 0; 项 < 配置头数量; 项++) {
            const 键值条目 *条目 = 服务器->请求头.项目[项];
            if (!条目) {
                continue;
            }
            追加请求头(工作, &索引, 条目->名称, 条目->值);
        }
        if (服务器->会话标识[0]) {
            追加请求头(工作, &索引, "Mcp-Session-Id", 服务器->会话标识);
        }
        if (服务器->协议版本[0]) {
            追加请求头(工作, &索引, "MCP-Protocol-Version",
                      服务器->协议版本);
        }
        for (size_t 项 = 0; 项 < 索引 && 成功; 项++) {
            成功 = 工作->头名称[项] && 工作->头值[项];
        }
        工作->头数量 = 索引;
    }
    if (!成功) {
        释放HTTP工作(工作);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }

    工作->接收器.用户 = 工作;
    工作->接收器.状态回调 = HTTP状态回调;
    工作->接收器.正文回调 = HTTP正文回调;
    工作->接收器.发送完成回调 = NULL;
    工作->接收器.取消检查 = HTTP取消检查;
    工作->接收器.头回调 = HTTP头回调;
    工作->请求.方法 = "POST";
    工作->请求.地址 = 工作->地址;
    工作->请求.头名称 = (const char *const *)工作->头名称;
    工作->请求.头值 = (const char *const *)工作->头值;
    工作->请求.头数量 = 工作->头数量;
    工作->请求.正文 = 工作->正文;
    工作->请求.正文长度 = 工作->正文长度;
    工作->状态 = 0;
    工作->结果码 = AG_OK;
    清空错误(&工作->错误);
    return 工作;
}

static void *HTTP请求线程(void *用户)
{
    MCP_HTTP工作 *工作 = (MCP_HTTP工作 *)用户;
    工作->结果码 = 执行HTTP请求(&工作->请求,
                                 (const ag_http_sink *)&工作->接收器,
                                 NULL, &工作->错误);
    if (工作->结果码 == AG_OK) {
        if (工作->解析器.正文过大) {
            工作->结果码 = AG_ERR_LIMIT;
            设置错误(&工作->错误, AG_ERR_LIMIT,
                     "MCP response exceeds %u bytes", 响应正文最大字节);
        } else if (工作->状态 < 200 || 工作->状态 >= 300) {
            工作->结果码 = AGENT_ERR_HTTP;
            if (工作->状态 == 404) {
                /* Streamable HTTP 会话可能过期；不要再把死掉的 id
                 * 无限期带到后续请求里。 */
                工作->服务器->会话标识[0] = '\0';
            }
            设置错误(&工作->错误, AGENT_ERR_HTTP, "HTTP %d: %.480s",
                     工作->状态,
                     工作->解析器.原文.数据 ? 工作->解析器.原文.数据
                                            : "(empty response)");
        } else if (!完成响应解析(&工作->解析器)) {
            工作->结果码 = AGENT_ERR_PROVIDER;
            设置错误(&工作->错误, AGENT_ERR_PROVIDER,
                     "MCP server returned no matching response");
        }
    }

    pthread_mutex_lock(&工作->锁);
    工作->完成 = true;
    pthread_cond_signal(&工作->条件);
    pthread_mutex_unlock(&工作->锁);
    /* 服务器互斥锁由发起线程解锁；工作对象也由发起线程统一释放。
     * pthread mutex 不允许跨线程 unlock。 */
    return NULL;
}

static bool 等待HTTP完成(MCP_HTTP工作 *工作, int64_t 截止)
{
    bool 完成 = false;
    pthread_mutex_lock(&工作->锁);
    while (!工作->完成) {
        int64_t 剩余 = 截止 - 单调毫秒();
        if (剩余 <= 0) {
            break;
        }
        struct timespec 等待时刻;
        计算等待时刻(&等待时刻, 剩余);
        (void)pthread_cond_timedwait(&工作->条件, &工作->锁, &等待时刻);
    }
    完成 = 工作->完成;
    pthread_mutex_unlock(&工作->锁);
    return 完成;
}

static bool 执行HTTP工作(服务器状态 *服务器, MCP_HTTP工作 *工作,
                         const ag_tool_exec *执行, yyjson_doc **响应,
                         ag_error *错误)
{
    pthread_t 线程;
    int 创建结果 = pthread_create(&线程, NULL, HTTP请求线程, 工作);
    if (创建结果 != 0) {
        pthread_mutex_unlock(&服务器->互斥锁);
        释放HTTP工作(工作);
        设置错误(错误, AG_ERR_IO, "cannot start HTTP worker: %s",
                  strerror(创建结果));
        return false;
    }
    (void)pthread_detach(线程);
    工作->线程 = 线程;

    pthread_mutex_lock(&工作->锁);
    for (;;) {
        if (工作->完成) {
            break;
        }
        if (是否已取消(执行)) {
            工作->放弃 = true;
            atomic_store(&工作->取消, true);
            pthread_mutex_unlock(&工作->锁);
            中断HTTP请求线程(工作->线程);
            if (!等待HTTP完成(工作, 单调毫秒() + 2000)) {
                /* worker 卡在不可中断的 IO：既不能 free 工作对象，也不能
                 * 销毁服务器锁；标记损坏并解锁，后续请求快速失败。 */
                atomic_store(&服务器->损坏, true);
                pthread_mutex_unlock(&服务器->互斥锁);
                设置错误(错误, AG_ERR_IO,
                        "cancelled MCP request did not finish");
                return false;
            }
            释放HTTP工作(工作);
            pthread_mutex_unlock(&服务器->互斥锁);
            设置错误(错误, AG_ERR_CANCELLED, "MCP request cancelled");
            return false;
        }
        if (单调毫秒() >= 工作->截止时间) {
            工作->放弃 = true;
            atomic_store(&工作->取消, true);
            pthread_mutex_unlock(&工作->锁);
            中断HTTP请求线程(工作->线程);
            if (!等待HTTP完成(工作, 单调毫秒() + 2000)) {
                atomic_store(&服务器->损坏, true);
                pthread_mutex_unlock(&服务器->互斥锁);
                设置错误(错误, AG_ERR_IO,
                        "timed out MCP request did not finish");
                return false;
            }
            释放HTTP工作(工作);
            pthread_mutex_unlock(&服务器->互斥锁);
            设置错误(错误, AG_ERR_IO,
                     "timed out waiting for MCP server '%s'",
                     服务器->名称 ? 服务器->名称 : "?");
            return false;
        }
        struct timespec 等待时刻;
        计算等待时刻(&等待时刻, HTTP等待轮询毫秒);
        (void)pthread_cond_timedwait(&工作->条件, &工作->锁, &等待时刻);
    }
    pthread_mutex_unlock(&工作->锁);

    if (工作->有会话标识) {
        复制字符串(服务器->会话标识, 工作->会话标识,
                  sizeof(服务器->会话标识));
    }
    bool 成功 = 工作->结果码 == AG_OK;
    if (成功 && 响应) {
        *响应 = 工作->解析器.响应;
        工作->解析器.响应 = NULL;
    } else if (!成功) {
        设置错误(错误, 工作->错误.代码 ? 工作->错误.代码 : AG_ERR_IO,
                 "%s", 工作->错误.消息[0] ? 工作->错误.消息
                                            : "MCP HTTP request failed");
    }
    释放HTTP工作(工作);
    pthread_mutex_unlock(&服务器->互斥锁);
    return 成功;
}

static bool 锁定服务器(服务器状态 *服务器, const ag_tool_exec *执行,
                       ag_error *错误)
{
    if (atomic_load(&服务器->损坏)) {
        设置错误(错误, AG_ERR_IO, "MCP server '%s' is unusable",
                服务器->名称 ? 服务器->名称 : "?");
        return false;
    }
    int64_t 截止时间 = 单调毫秒() + 服务器->超时毫秒;
    for (;;) {
        if (是否已取消(执行)) {
            设置错误(错误, AG_ERR_CANCELLED, "MCP request cancelled");
            return false;
        }
        int 结果 = pthread_mutex_trylock(&服务器->互斥锁);
        if (结果 == 0) {
            return true;
        }
        if (结果 != EBUSY) {
            设置错误(错误, AG_ERR_IO, "lock MCP server '%s': %s",
                     服务器->名称 ? 服务器->名称 : "?", strerror(结果));
            return false;
        }
        if (单调毫秒() >= 截止时间) {
            设置错误(错误, AG_ERR_IO,
                     "timed out waiting for MCP server '%s'",
                     服务器->名称 ? 服务器->名称 : "?");
            return false;
        }
        (void)poll(NULL, 0, 10);
    }
}

static bool 读取一行到缓冲(服务器状态 *服务器, int64_t 截止时间,
                            ag_error *错误)
{
    for (;;) {
        if (服务器->读取缓冲.数据 &&
            memchr(服务器->读取缓冲.数据, '\n', 服务器->读取缓冲.长度)) {
            return true;
        }
        if (服务器->读取缓冲.长度 > 响应正文最大字节) {
            设置错误(错误, AG_ERR_LIMIT, "MCP response from '%s' is too large",
                     服务器->名称 ? 服务器->名称 : "?");
            /* 读缓冲已经不可恢复；标记传输损坏，让调用方关闭服务器并
             * 释放缓冲，而不是每次请求都在这里失败。 */
            服务器->传输断开 = true;
            atomic_store(&服务器->损坏, true);
            重置缓冲(&服务器->读取缓冲);
            return false;
        }
        int64_t 当前 = 单调毫秒();
        if (当前 >= 截止时间) {
            设置错误(错误, AG_ERR_IO, "timed out waiting for MCP server '%s'",
                     服务器->名称 ? 服务器->名称 : "?");
            return false;
        }
        int 等待毫秒 = (int)AG_MIN((int64_t)200, 截止时间 - 当前);
        struct pollfd 描述 = {.fd = 服务器->读取描述符, .events = POLLIN};
        int 轮询结果 = poll(&描述, 1, 等待毫秒);
        if (轮询结果 < 0) {
            if (errno == EINTR) {
                continue;
            }
            设置错误(错误, AG_ERR_IO, "poll MCP server '%s': %s",
                     服务器->名称 ? 服务器->名称 : "?", strerror(errno));
            return false;
        }
        if (轮询结果 == 0) {
            continue;
        }
        char 块[4096];
        ssize_t 数量 = read(服务器->读取描述符, 块, sizeof(块));
        if (数量 > 0) {
            if (!缓冲追加(&服务器->读取缓冲, 块, (size_t)数量)) {
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                return false;
            }
            continue;
        }
        if (数量 == 0) {
            服务器->传输断开 = true;
            设置错误(错误, AG_ERR_IO, "MCP server '%s' closed stdout",
                     服务器->名称 ? 服务器->名称 : "?");
            return false;
        }
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
            continue;
        }
        服务器->传输断开 = true;
        设置错误(错误, AG_ERR_IO, "read MCP server '%s': %s",
                 服务器->名称 ? 服务器->名称 : "?", strerror(errno));
        return false;
    }
}

static bool 等待响应(服务器状态 *服务器, int64_t 期望标识,
                     const ag_tool_exec *执行, yyjson_doc **响应,
                     ag_error *错误)
{
    int64_t 截止时间 = 单调毫秒() + 服务器->超时毫秒;
    for (;;) {
        if (是否已取消(执行)) {
            设置错误(错误, AG_ERR_CANCELLED, "MCP request cancelled");
            return false;
        }
        if (单调毫秒() >= 截止时间) {
            设置错误(错误, AG_ERR_IO, "timed out waiting for MCP server '%s'",
                     服务器->名称 ? 服务器->名称 : "?");
            return false;
        }
        if (!读取一行到缓冲(服务器, 截止时间, 错误)) {
            return false;
        }
        size_t 行长度 = 0;
        size_t 消耗长度 = 0;
        char *行 = 取出一行(服务器, &行长度, &消耗长度);
        yyjson_doc *文档 = yyjson_read(行, 行长度, 0);
        移除已消费(&服务器->读取缓冲, 消耗长度);
        if (!文档) {
            写日志(AG_LOG_WARN, "mcp[%s]: ignoring non-JSON output",
                   服务器->名称 ? 服务器->名称 : "?");
            continue;
        }
        yyjson_val *匹配 = 查找响应项(yyjson_doc_get_root(文档), 期望标识);
        if (!匹配) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            if (yyjson_is_obj(根) && yyjson_obj_get(根, "method")) {
                写日志(AG_LOG_DEBUG, "mcp[%s]: ignoring server message",
                       服务器->名称 ? 服务器->名称 : "?");
            }
            yyjson_doc_free(文档);
            continue;
        }
        *响应 = 文档;
        return true;
    }
}

static char *序列化文档(yyjson_mut_doc *文档, size_t *长度输出)
{
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, 0, &长度);
    if (文本 && 长度输出) {
        *长度输出 = 长度;
    }
    return 文本;
}

static bool 发送stdio文本(服务器状态 *服务器, const char *文本, size_t 长度,
                        const ag_tool_exec *执行, ag_error *错误)
{
    int64_t 截止时间 = 单调毫秒() +
                        (服务器->超时毫秒 > 0 ? 服务器->超时毫秒
                                              : 默认请求超时毫秒);
    return 写入全部(服务器->写入描述符, 文本, 长度, 截止时间, 执行,
                    错误) &&
           写入全部(服务器->写入描述符, "\n", 1, 截止时间, 执行,
                    错误);
}

static bool 请求一次(服务器状态 *服务器, char *请求文本, size_t 请求长度,
                     int64_t 标识, const ag_tool_exec *执行,
                     yyjson_doc **响应输出, ag_error *错误)
{
    if (响应输出) {
        *响应输出 = NULL;
    }
    if (!锁定服务器(服务器, 执行, 错误)) {
        free(请求文本);
        return false;
    }
    if (服务器->传输 == 传输_http) {
        MCP_HTTP工作 *工作 = 创建HTTP工作(服务器, 请求文本, 请求长度,
                                          标识, 错误);
        free(请求文本);
        if (!工作) {
            pthread_mutex_unlock(&服务器->互斥锁);
            return false;
        }
        return 执行HTTP工作(服务器, 工作, 执行, 响应输出, 错误);
    }

    bool 发送成功 = 发送stdio文本(服务器, 请求文本, 请求长度, 执行, 错误);
    bool 成功 = 发送成功;
    free(请求文本);
    if (成功 && 标识 != 0) {
        成功 = 等待响应(服务器, 标识, 执行, 响应输出, 错误);
    }
    if (!成功) {
        写日志(AG_LOG_WARN, "mcp[%s]: request failed: %s",
               服务器->名称 ? 服务器->名称 : "?",
               错误 && 错误->消息[0] ? 错误->消息 : "transport error");
        /* 取消/等待超时只是本次请求失败；晚到的响应会按 id 丢弃。
         * 只有写失败或 stdout 断开才说明传输已死，需要关闭服务器。 */
        if (!发送成功 || 服务器->传输断开) {
            关闭服务器(服务器);
        }
    }
    pthread_mutex_unlock(&服务器->互斥锁);
    return 成功;
}

static int64_t 分配请求标识(服务器状态 *服务器)
{
    int64_t 标识 = atomic_fetch_add(&服务器->下一个请求标识, (int64_t)1);
    return 标识 >= 1 ? 标识 : 1;
}

static yyjson_mut_doc *构建初始化请求(服务器状态 *服务器, int64_t 标识)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_val *参数 = yyjson_mut_obj(文档);
    yyjson_mut_val *客户端 = yyjson_mut_obj(文档);
    yyjson_mut_val *能力 = yyjson_mut_obj(文档);
    const char *协议版本 = 服务器->传输 == 传输_http ? "2025-03-26"
                                                     : "2024-11-05";
    bool 成功 = false;
    if (根 && 参数 && 客户端 && 能力) {
        yyjson_mut_doc_set_root(文档, 根);
        成功 = yyjson_mut_obj_add_str(文档, 根, "jsonrpc", "2.0") &&
               yyjson_mut_obj_add_sint(文档, 根, "id", 标识) &&
               yyjson_mut_obj_add_str(文档, 根, "method", "initialize") &&
               yyjson_mut_obj_add_str(文档, 参数, "protocolVersion",
                                     协议版本) &&
               yyjson_mut_obj_add_val(文档, 参数, "capabilities", 能力) &&
               yyjson_mut_obj_add_str(文档, 客户端, "name",
                                      "android-agent") &&
               yyjson_mut_obj_add_str(文档, 客户端, "version", "1.0.0") &&
               yyjson_mut_obj_add_val(文档, 参数, "clientInfo", 客户端) &&
               yyjson_mut_obj_add_val(文档, 根, "params", 参数);
    }
    if (!成功) {
        yyjson_mut_doc_free(文档);
        return NULL;
    }
    return 文档;
}

static yyjson_mut_doc *构建通知(服务器状态 *服务器, const char *方法)
{
    (void)服务器;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    if (!根) {
        yyjson_mut_doc_free(文档);
        return NULL;
    }
    yyjson_mut_doc_set_root(文档, 根);
    if (!yyjson_mut_obj_add_str(文档, 根, "jsonrpc", "2.0") ||
        !yyjson_mut_obj_add_str(文档, 根, "method", 方法)) {
        yyjson_mut_doc_free(文档);
        return NULL;
    }
    return 文档;
}

static yyjson_mut_doc *构建列表请求(int64_t 标识, const char *游标)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_val *参数 = NULL;
    bool 有游标 = 游标 && *游标;
    if (有游标) {
        参数 = yyjson_mut_obj(文档);
    }
    bool 成功 = 根 != NULL;
    if (成功) {
        yyjson_mut_doc_set_root(文档, 根);
        成功 = yyjson_mut_obj_add_str(文档, 根, "jsonrpc", "2.0") &&
               yyjson_mut_obj_add_sint(文档, 根, "id", 标识) &&
               yyjson_mut_obj_add_str(文档, 根, "method", "tools/list");
        if (成功 && 有游标) {
            成功 = 参数 &&
                   yyjson_mut_obj_add_str(文档, 参数, "cursor", 游标) &&
                   yyjson_mut_obj_add_val(文档, 根, "params", 参数);
        }
    }
    if (!成功) {
        yyjson_mut_doc_free(文档);
        return NULL;
    }
    return 文档;
}

static yyjson_mut_doc *构建调用文档(const char *远程名称,
                                    const yyjson_doc *参数文档,
                                    int64_t 标识)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_val *参数 = yyjson_mut_obj(文档);
    yyjson_mut_val *实参 = yyjson_val_mut_copy(
        文档, yyjson_doc_get_root((yyjson_doc *)参数文档));
    bool 成功 = false;
    if (根 && 参数 && 实参) {
        yyjson_mut_doc_set_root(文档, 根);
        成功 = yyjson_mut_obj_add_str(文档, 根, "jsonrpc", "2.0") &&
               yyjson_mut_obj_add_sint(文档, 根, "id", 标识) &&
               yyjson_mut_obj_add_str(文档, 根, "method", "tools/call") &&
               yyjson_mut_obj_add_str(文档, 参数, "name", 远程名称) &&
               yyjson_mut_obj_add_val(文档, 参数, "arguments", 实参) &&
               yyjson_mut_obj_add_val(文档, 根, "params", 参数);
    }
    if (!成功) {
        yyjson_mut_doc_free(文档);
        return NULL;
    }
    return 文档;
}

static bool 发送通知(服务器状态 *服务器, const char *方法, ag_error *错误)
{
    yyjson_mut_doc *文档 = 构建通知(服务器, 方法);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    size_t 长度 = 0;
    char *文本 = 序列化文档(文档, &长度);
    yyjson_mut_doc_free(文档);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    return 请求一次(服务器, 文本, 长度, 0, NULL, NULL, 错误);
}

static bool 初始化握手(服务器状态 *服务器, yyjson_mut_doc **工具列表,
                       ag_error *错误)
{
    int64_t 标识 = 分配请求标识(服务器);
    yyjson_mut_doc *请求 = 构建初始化请求(服务器, 标识);
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    size_t 长度 = 0;
    char *文本 = 序列化文档(请求, &长度);
    yyjson_mut_doc_free(请求);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_doc *响应 = NULL;
    if (!请求一次(服务器, 文本, 长度, 标识, NULL, &响应, 错误)) {
        return false;
    }
    yyjson_val *根 = 查找响应项(yyjson_doc_get_root(响应), 标识);
    if (!根) {
        yyjson_doc_free(响应);
        设置错误(错误, AG_ERR_INVALID,
                 "MCP server '%s' returned no matching initialize response",
                 服务器->名称);
        return false;
    }
    if (yyjson_obj_get(根, "error")) {
        char 错误文本[512];
        提取错误文本(根, 错误文本, sizeof(错误文本));
        yyjson_doc_free(响应);
        设置错误(错误, AGENT_ERR_PROVIDER, "MCP initialize failed: %s",
                 错误文本);
        return false;
    }
    yyjson_val *结果 = yyjson_obj_get(根, "result");
    if (!yyjson_is_obj(结果)) {
        yyjson_doc_free(响应);
        设置错误(错误, AG_ERR_INVALID,
                 "MCP server '%s' returned an invalid initialize result",
                 服务器->名称);
        return false;
    }
    const char *版本 = yyjson_get_str(yyjson_obj_get(结果, "protocolVersion"));
    if (版本 && *版本) {
        复制字符串(服务器->协议版本, 版本, sizeof(服务器->协议版本));
    } else {
        复制字符串(服务器->协议版本,
                 服务器->传输 == 传输_http ? "2025-03-26" : "2024-11-05",
                 sizeof(服务器->协议版本));
    }
    yyjson_doc_free(响应);

    if (!发送通知(服务器, "notifications/initialized", 错误)) {
        return false;
    }

    yyjson_mut_doc *合并 = yyjson_mut_doc_new(NULL);
    if (!合并) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_val *合并根 = yyjson_mut_obj(合并);
    yyjson_mut_val *合并结果 = yyjson_mut_obj(合并);
    yyjson_mut_val *合并数组 = yyjson_mut_arr(合并);
    bool 成功 = 合并根 && 合并结果 && 合并数组;
    if (成功) {
        yyjson_mut_doc_set_root(合并, 合并根);
        成功 = yyjson_mut_obj_add_val(合并, 合并根, "result", 合并结果) &&
               yyjson_mut_obj_add_val(合并, 合并结果, "tools", 合并数组);
    }
    if (!成功) {
        yyjson_mut_doc_free(合并);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }

    char *游标 = NULL;
    for (size_t 页 = 0; 页 < 最大列表分页; 页++) {
        标识 = 分配请求标识(服务器);
        请求 = 构建列表请求(标识, 游标);
        if (!请求) {
            成功 = false;
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            break;
        }
        长度 = 0;
        文本 = 序列化文档(请求, &长度);
        yyjson_mut_doc_free(请求);
        if (!文本) {
            成功 = false;
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            break;
        }
        响应 = NULL;
        if (!请求一次(服务器, 文本, 长度, 标识, NULL, &响应, 错误)) {
            成功 = false;
            break;
        }
        根 = 查找响应项(yyjson_doc_get_root(响应), 标识);
        if (!根) {
            yyjson_doc_free(响应);
            设置错误(错误, AG_ERR_INVALID,
                     "MCP server '%s' returned no matching tools/list "
                     "response",
                     服务器->名称);
            成功 = false;
            break;
        }
        if (yyjson_obj_get(根, "error")) {
            char 错误文本[512];
            提取错误文本(根, 错误文本, sizeof(错误文本));
            yyjson_doc_free(响应);
            设置错误(错误, AGENT_ERR_PROVIDER, "MCP tools/list failed: %s",
                     错误文本);
            成功 = false;
            break;
        }
        yyjson_val *页结果 = yyjson_obj_get(根, "result");
        yyjson_val *数组 = 页结果 ? yyjson_obj_get(页结果, "tools") : NULL;
        if (!yyjson_is_arr(数组)) {
            yyjson_doc_free(响应);
            设置错误(错误, AG_ERR_INVALID,
                     "MCP server '%s' returned no tool list",
                     服务器->名称);
            成功 = false;
            break;
        }
        yyjson_arr_iter 迭代;
        yyjson_arr_iter_init(数组, &迭代);
        yyjson_val *工具值;
        while ((工具值 = yyjson_arr_iter_next(&迭代)) != NULL) {
            yyjson_mut_val *副本 = yyjson_val_mut_copy(合并, 工具值);
            if (!副本 || !yyjson_mut_arr_add_val(合并数组, 副本)) {
                成功 = false;
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                break;
            }
        }
        if (!成功) {
            yyjson_doc_free(响应);
            break;
        }
        const char *下一个 =
            yyjson_get_str(yyjson_obj_get(页结果, "nextCursor"));
        bool 有下一页 = 下一个 && *下一个;
        if (有下一页 && 游标 && strcmp(下一个, 游标) == 0) {
            yyjson_doc_free(响应);
            设置错误(错误, AG_ERR_INVALID,
                     "MCP server '%s' returned a non-advancing cursor",
                     服务器->名称);
            成功 = false;
            break;
        }
        free(游标);
        游标 = NULL;
        if (有下一页) {
            游标 = 复制文本(下一个);
            if (!游标) {
                yyjson_doc_free(响应);
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                成功 = false;
                break;
            }
        }
        yyjson_doc_free(响应);
        响应 = NULL;
        if (!有下一页) {
            break;
        }
        if (页 + 1 == 最大列表分页) {
            设置错误(错误, AG_ERR_LIMIT,
                     "MCP server '%s' exceeded %d tool list pages",
                     服务器->名称, 最大列表分页);
            成功 = false;
        }
    }
    free(游标);
    if (响应) {
        yyjson_doc_free(响应);
    }
    if (!成功) {
        yyjson_mut_doc_free(合并);
        return false;
    }
    *工具列表 = 合并;
    return true;
}

static void 报告进程退出(pid_t 进程, int 状态, const char *名称)
{
    if (进程 <= 0) {
        return;
    }
    ag_trace_event 事件 = {
        .类型 = AG_TRACE_PROCESS_EXIT,
        .子进程标识 = (int32_t)进程,
        .状态 = 状态,
        .成功 = WIFEXITED(状态) && WEXITSTATUS(状态) == 0,
        .说明 = 名称,
    };
    记录跟踪(&事件);
}

static void 结束进程(pid_t 进程, const char *名称)
{
    if (进程 <= 0) {
        return;
    }
    (void)kill(进程, SIGTERM);
    int64_t 截止时间 = 单调毫秒() + 进程结束等待毫秒;
    for (;;) {
        int 状态 = 0;
        pid_t 结果 = waitpid(进程, &状态, WNOHANG);
        if (结果 == 进程) {
            报告进程退出(进程, 状态, 名称);
            return;
        }
        if (结果 < 0 && errno == ECHILD) {
            报告进程退出(进程, -1, 名称);
            return;
        }
        if (结果 < 0 && errno != EINTR) {
            return;
        }
        if (单调毫秒() >= 截止时间) {
            break;
        }
        (void)poll(NULL, 0, 10);
    }
    (void)kill(进程, SIGKILL);
    截止时间 = 单调毫秒() + 进程结束等待毫秒;
    for (;;) {
        int 状态 = 0;
        pid_t 结果 = waitpid(进程, &状态, WNOHANG);
        if (结果 == 进程) {
            报告进程退出(进程, 状态, 名称);
            return;
        }
        if (结果 < 0 && errno == ECHILD) {
            报告进程退出(进程, -1, 名称);
            return;
        }
        if (结果 < 0 && errno != EINTR) {
            return;
        }
        if (单调毫秒() >= 截止时间) {
            return;
        }
        (void)poll(NULL, 0, 10);
    }
}

static void 关闭服务器(服务器状态 *服务器)
{
    if (!服务器) {
        return;
    }
    if (服务器->写入描述符 >= 0) {
        close(服务器->写入描述符);
        服务器->写入描述符 = -1;
    }
    if (服务器->读取描述符 >= 0) {
        close(服务器->读取描述符);
        服务器->读取描述符 = -1;
    }
    if (服务器->进程 > 0) {
        /* 必须在把 进程 置 -1 之前注销，否则 session.runtime 的进程表会
         * 永久残留一条已被回收的 pid。 */
        if (服务器->已登记进程 && 服务器->归属上下文 &&
            服务器->归属工作区) {
            注销服务器进程(服务器);
            服务器->已登记进程 = false;
        }
        结束进程(服务器->进程, 服务器->名称);
        服务器->进程 = -1;
    }
}

static void 释放键值列表(ag_ptrvec *列表)
{
    if (!列表) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 列表->长度; 索引++) {
        键值条目 *条目 = 列表->项目[索引];
        if (条目) {
            free(条目->名称);
            free(条目->值);
            free(条目);
        }
    }
    释放指针向量(列表);
}

static void 销毁服务器(服务器状态 *服务器)
{
    if (!服务器) {
        return;
    }
    if (服务器->已登记进程 && 服务器->归属上下文 &&
        服务器->归属工作区) {
        注销服务器进程(服务器);
        服务器->已登记进程 = false;
    }
    关闭服务器(服务器);
    释放缓冲(&服务器->读取缓冲);
    释放键值列表(&服务器->环境变量);
    释放键值列表(&服务器->请求头);
    free(服务器->名称);
    free(服务器->工具前缀);
    free(服务器->工作目录);
    free(服务器->地址);
    free(服务器->归属工作区);
    free(服务器->归属会话);
    if (服务器->互斥锁已初始化) {
        pthread_mutex_destroy(&服务器->互斥锁);
    }
    free(服务器);
}

static void 保留服务器(服务器状态 *服务器)
{
    if (服务器) {
        atomic_fetch_add(&服务器->引用计数, 1);
    }
}

static void 释放服务器引用(服务器状态 *服务器)
{
    if (服务器 && atomic_fetch_sub(&服务器->引用计数, 1) == 1) {
        销毁服务器(服务器);
    }
}

static void 释放代理工具(代理工具状态 *工具)
{
    if (!工具) {
        return;
    }
    free(工具->远程名称);
    free(工具->名称副本);
    free(工具->描述副本);
    free(工具->模式副本);
    free(工具->工作区);
    free(工具->会话标识);
    free(工具);
}

static char *提取工具文本(yyjson_val *结果)
{
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    bool 找到文本 = false;
    yyjson_val *内容 = yyjson_is_obj(结果)
                           ? yyjson_obj_get(结果, "content")
                           : NULL;
    if (yyjson_is_arr(内容)) {
        yyjson_arr_iter 迭代;
        yyjson_arr_iter_init(内容, &迭代);
        yyjson_val *项;
        while ((项 = yyjson_arr_iter_next(&迭代)) != NULL) {
            if (!yyjson_is_obj(项)) {
                continue;
            }
            const char *类型 = yyjson_get_str(yyjson_obj_get(项, "type"));
            if (类型 && strcmp(类型, "text") != 0) {
                continue;
            }
            const char *片段 = yyjson_get_str(yyjson_obj_get(项, "text"));
            if (!片段) {
                continue;
            }
            找到文本 = true;
            if (缓冲.长度 && !缓冲追加字符(&缓冲, '\n')) {
                释放缓冲(&缓冲);
                return NULL;
            }
            if (!缓冲追加字符串(&缓冲, 片段)) {
                释放缓冲(&缓冲);
                return NULL;
            }
        }
    }
    if (找到文本) {
        return 取出缓冲(&缓冲);
    }
    释放缓冲(&缓冲);
    char *文本 = yyjson_val_write(结果, 0, NULL);
    if (!文本) {
        文本 = 复制文本("(empty MCP result)");
    }
    return 文本;
}

static int 代理工具执行(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    代理工具状态 *代理 = (代理工具状态 *)用户;
    if (!代理 || !代理->服务器 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid MCP tool call");
        return AG_ERR_INVALID;
    }
    服务器状态 *服务器 = 代理->服务器;
    const char *当前工作区 = 运行时工作区或插件(
        执行 ? 执行->插件上下文 : 0);
    const char *当前会话 = 运行时会话标识();
    /* 远端进程调用 runtime-tools 时 ag_tool_exec 不带插件上下文，也没有
     * 线程运行时；此时靠 runtime-tools 的会话分发做隔离，不能再拿 "."
     * 和空会话去比较，否则所有 MCP 工具调用都会被误拒绝。 */
    const ag_runtime_context *线程运行时 = 取线程运行时();
    if (线程运行时) {
        if ((代理->工作区 &&
             strcmp(代理->工作区, 线程运行时->工作区) != 0) ||
            strcmp(代理->会话标识 ? 代理->会话标识 : "",
                   线程运行时->会话标识) != 0) {
            return 工具错误(输出,
                            "MCP tool is not available in this session");
        }
    } else if (!当前工作区 || !当前会话) {
        return 工具错误(输出, "MCP tool is not available in this session");
    }
    if (服务器->传输 == 传输_stdio &&
        (服务器->写入描述符 < 0 || 服务器->读取描述符 < 0)) {
        return 工具错误(输出, "MCP server '%s' is not running", 服务器->名称);
    }
    yyjson_doc *参数文档 = 解析参数文档(参数JSON, 错误);
    if (!参数文档) {
        return AG_ERR_INVALID;
    }
    int64_t 标识 = 分配请求标识(服务器);
    yyjson_mut_doc *请求 =
        构建调用文档(代理->远程名称, 参数文档, 标识);
    yyjson_doc_free(参数文档);
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    size_t 长度 = 0;
    char *文本 = 序列化文档(请求, &长度);
    yyjson_mut_doc_free(请求);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }

    ag_error 传输错误;
    清空错误(&传输错误);
    yyjson_doc *响应 = NULL;
    if (!请求一次(服务器, 文本, 长度, 标识, 执行, &响应, &传输错误)) {
        if (传输错误.代码 == AG_ERR_CANCELLED) {
            设置错误(错误, AG_ERR_CANCELLED, "%s", 传输错误.消息);
            return AG_ERR_CANCELLED;
        }
        return 工具错误(输出, "MCP server '%s': %s", 服务器->名称,
                        传输错误.消息[0] ? 传输错误.消息
                                          : "request failed");
    }

    yyjson_val *根 = 查找响应项(yyjson_doc_get_root(响应), 标识);
    if (!根) {
        yyjson_doc_free(响应);
        return 工具错误(
            输出, "MCP server '%s' returned no matching response",
            服务器->名称);
    }
    if (yyjson_obj_get(根, "error")) {
        char 错误文本[512];
        提取错误文本(根, 错误文本, sizeof(错误文本));
        yyjson_doc_free(响应);
        return 工具错误(输出, "%s", 错误文本);
    }
    yyjson_val *结果 = yyjson_obj_get(根, "result");
    if (!结果) {
        yyjson_doc_free(响应);
        return 工具错误(输出, "MCP server '%s' returned an empty result",
                        服务器->名称);
    }
    yyjson_val *错误标志 = yyjson_is_obj(结果)
                               ? yyjson_obj_get(结果, "isError")
                               : NULL;
    bool 是错误 = yyjson_is_bool(错误标志) && yyjson_get_bool(错误标志);
    char *结果文本 = 提取工具文本(结果);
    yyjson_doc_free(响应);
    if (!结果文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 结果文本);
    输出->是错误 = 是错误;
    return AG_OK;
}

static void 注册服务器工具(MCP会话状态 *会话, 服务器状态 *服务器,
                            yyjson_mut_val *数组)
{
    if (!会话 || !yyjson_mut_is_arr(数组)) {
        return;
    }
    yyjson_mut_arr_iter 迭代;
    yyjson_mut_arr_iter_init(数组, &迭代);
    yyjson_mut_val *工具值;
    while ((工具值 = yyjson_mut_arr_iter_next(&迭代)) != NULL) {
        if (!yyjson_mut_is_obj(工具值)) {
            continue;
        }
        const char *远程名称 =
            yyjson_mut_get_str(yyjson_mut_obj_get(工具值, "name"));
        if (!远程名称 || !*远程名称) {
            continue;
        }
        代理工具状态 *代理 = 分配清零内存(1, sizeof(*代理));
        if (!代理) {
            写日志(AG_LOG_WARN, "mcp[%s]: out of memory while adding tools",
                   服务器->名称);
            return;
        }
        代理->服务器 = 服务器;
        代理->远程名称 = 复制文本(远程名称);
        代理->工作区 = 复制文本(服务器->归属工作区);
        代理->会话标识 = 复制文本(服务器->归属会话);
        char *工具名 = 格式化输出("%s_%s", 服务器->工具前缀, 远程名称);
        if (!代理->远程名称 || !代理->工作区 || !代理->会话标识 ||
            !工具名) {
            写日志(AG_LOG_WARN, "mcp[%s]: out of memory while adding tools",
                   服务器->名称);
            free(工具名);
            释放代理工具(代理);
            return;
        }
        规范化工具名(工具名);
        bool 重名 = false;
        for (size_t 现有 = 0; 现有 < 会话->工具列表.长度; 现有++) {
            const 代理工具状态 *其他 =
                (const 代理工具状态 *)会话->工具列表.项目[现有];
            if (其他 && 其他->规格.名称 &&
                strcmp(其他->规格.名称, 工具名) == 0) {
                重名 = true;
                break;
            }
        }
        if (重名) {
            写日志(AG_LOG_WARN,
                    "mcp[%s]: duplicate tool name '%s' ignored",
                    服务器->名称, 工具名);
            free(工具名);
            释放代理工具(代理);
            continue;
        }
        代理->名称副本 = 工具名;
        const char *描述 = yyjson_mut_get_str(
            yyjson_mut_obj_get(工具值, "description"));
        if (描述 && *描述) {
            代理->描述副本 = 复制文本(描述);
        }
        if (!代理->描述副本) {
            代理->描述副本 =
                格式化输出("MCP tool %s from server %s", 远程名称,
                           服务器->名称);
        }
        yyjson_mut_val *模式 = yyjson_mut_obj_get(工具值, "inputSchema");
        if (模式 && yyjson_mut_is_obj(模式)) {
            代理->模式副本 = yyjson_mut_val_write(模式, 0, NULL);
        }
        if (!代理->模式副本) {
            代理->模式副本 =
                复制文本("{\"type\":\"object\",\"properties\":{}}");
        }
        if (!代理->描述副本 || !代理->模式副本) {
            写日志(AG_LOG_WARN, "mcp[%s]: out of memory while adding tools",
                   服务器->名称);
            释放代理工具(代理);
            return;
        }
        代理->规格.名称 = 代理->名称副本;
        代理->规格.描述 = 代理->描述副本;
        代理->规格.参数JSON = 代理->模式副本;
        代理->规格.只读 = false;
        代理->规格.需要授权 = true;
        /* MCP 工具可能删除远端/本地数据；自主模式只在工具名像删除操作
         * （delete/remove/drop/clear/...）时确认，普通读写调用直接放行。 */
        代理->规格.破坏性 = true;
        if (!压入指针向量(&会话->工具列表, 代理)) {
            写日志(AG_LOG_WARN, "mcp[%s]: out of memory while adding tools",
                   服务器->名称);
            释放代理工具(代理);
            return;
        }
    }
}

static char **构建参数向量(const char *命令, yyjson_val *参数数组)
{
    size_t 数量 = yyjson_is_arr(参数数组) ? yyjson_arr_size(参数数组) : 0;
    char **向量 = 分配清零内存(数量 + 2, sizeof(char *));
    if (!向量) {
        return NULL;
    }
    向量[0] = (char *)命令;
    size_t 索引 = 0;
    if (yyjson_is_arr(参数数组)) {
        yyjson_arr_iter 迭代;
        yyjson_arr_iter_init(参数数组, &迭代);
        yyjson_val *项;
        while ((项 = yyjson_arr_iter_next(&迭代)) != NULL) {
            const char *参数 = yyjson_get_str(项);
            if (参数) {
                向量[1 + 索引++] = (char *)参数;
            }
        }
    }
    向量[1 + 索引] = NULL;
    return 向量;
}

static bool 名称被覆盖(const char *环境项, const ag_ptrvec *覆盖)
{
    const char *等号 = strchr(环境项, '=');
    size_t 名称长度 = 等号 ? (size_t)(等号 - 环境项) : strlen(环境项);
    for (size_t 索引 = 0; 索引 < 覆盖->长度; 索引++) {
        const 键值条目 *条目 = 覆盖->项目[索引];
        if (条目 && strlen(条目->名称) == 名称长度 &&
            strncmp(环境项, 条目->名称, 名称长度) == 0) {
            return true;
        }
    }
    return false;
}

static char **构建环境向量(const ag_ptrvec *覆盖, size_t *数量输出)
{
    extern char **environ;
    size_t 基准数量 = 0;
    while (environ && environ[基准数量]) {
        基准数量++;
    }
    size_t 保留数量 = 0;
    for (size_t 索引 = 0; 索引 < 基准数量; 索引++) {
        if (!覆盖 || !名称被覆盖(environ[索引], 覆盖)) {
            保留数量++;
        }
    }
    size_t 覆盖数量 = 覆盖 ? 覆盖->长度 : 0;
    char **向量 = 分配清零内存(保留数量 + 覆盖数量 + 1, sizeof(char *));
    if (!向量) {
        return NULL;
    }
    size_t 位置 = 0;
    for (size_t 索引 = 0; 索引 < 基准数量; 索引++) {
        if (覆盖 && 名称被覆盖(environ[索引], 覆盖)) {
            continue;
        }
        向量[位置] = 复制文本(environ[索引]);
        if (!向量[位置]) {
            goto 失败;
        }
        位置++;
    }
    for (size_t 索引 = 0; 索引 < 覆盖数量; 索引++) {
        const 键值条目 *条目 = 覆盖->项目[索引];
        if (!条目) {
            continue;
        }
        向量[位置] = 格式化输出("%s=%s", 条目->名称, 条目->值);
        if (!向量[位置]) {
            goto 失败;
        }
        位置++;
    }
    向量[位置] = NULL;
    if (数量输出) {
        *数量输出 = 位置;
    }
    return 向量;

失败:
    for (size_t 索引 = 0; 索引 < 位置; 索引++) {
        free(向量[索引]);
    }
    free(向量);
    return NULL;
}

static void 释放环境向量(char **向量)
{
    if (!向量) {
        return;
    }
    for (size_t 索引 = 0; 向量[索引]; 索引++) {
        free(向量[索引]);
    }
    free(向量);
}

static bool 服务器已存在(MCP会话状态 *会话, const char *名称)
{
    for (size_t 索引 = 0; 索引 < 会话->服务器列表.长度; 索引++) {
        const 服务器状态 *服务器 = 会话->服务器列表.项目[索引];
        if (服务器 && strcmp(服务器->名称, 名称) == 0) {
            return true;
        }
    }
    return false;
}

static char *取字符串值(yyjson_val *对象, const char *键)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    return (值 && yyjson_is_str(值)) ? (char *)yyjson_get_str(值) : NULL;
}

static bool 解析键值对象(yyjson_val *对象, ag_ptrvec *输出,
                          const char *服务器名, const char *用途,
                          bool 是HTTP头)
{
    if (!对象) {
        return true;
    }
    if (!yyjson_is_obj(对象)) {
        写日志(AG_LOG_WARN, "mcp[%s]: '%s' must be an object", 服务器名,
               用途);
        return true;
    }
    yyjson_obj_iter 迭代;
    yyjson_obj_iter_init(对象, &迭代);
    yyjson_val *键;
    while ((键 = yyjson_obj_iter_next(&迭代)) != NULL) {
        const char *名称 = yyjson_get_str(键);
        yyjson_val *值 = yyjson_obj_iter_get_val(键);
        if (!名称 || !*名称) {
            continue;
        }
        bool 名称合法 = !strchr(名称, '=') &&
                        !strchr(名称, '\r') && !strchr(名称, '\n');
        if (是HTTP头) {
            for (const char *字符 = 名称; *字符 && 名称合法; 字符++) {
                unsigned char 字节 = (unsigned char)*字符;
                if (字节 <= ' ' || 字节 >= 0x7f || *字符 == ':') {
                    名称合法 = false;
                }
            }
        }
        if (!名称合法) {
            写日志(AG_LOG_WARN, "mcp[%s]: ignoring invalid %s name '%s'",
                   服务器名, 用途, 名称);
            continue;
        }
        char *值文本 = NULL;
        if (yyjson_is_str(值)) {
            值文本 = 复制文本(yyjson_get_str(值));
        } else if (yyjson_is_bool(值) || yyjson_is_int(值) ||
                   yyjson_is_real(值)) {
            值文本 = yyjson_val_write(值, 0, NULL);
        }
        if (!值文本) {
            写日志(AG_LOG_WARN,
                   "mcp[%s]: ignoring %s '%s' with unsupported value",
                   服务器名, 用途, 名称);
            continue;
        }
        if (是HTTP头 && (strchr(值文本, '\r') || strchr(值文本, '\n'))) {
            写日志(AG_LOG_WARN,
                   "mcp[%s]: ignoring %s '%s' with a line break in its value",
                   服务器名, 用途, 名称);
            free(值文本);
            continue;
        }
        键值条目 *条目 = 分配清零内存(1, sizeof(*条目));
        if (!条目) {
            free(值文本);
            写日志(AG_LOG_WARN, "mcp[%s]: out of memory", 服务器名);
            return false;
        }
        条目->名称 = 复制文本(名称);
        条目->值 = 值文本;
        if (!条目->名称 || !压入指针向量(输出, 条目)) {
            free(条目->名称);
            free(条目->值);
            free(条目);
            写日志(AG_LOG_WARN, "mcp[%s]: out of memory", 服务器名);
            return false;
        }
    }
    return true;
}

static bool 设置超时(服务器状态 *服务器, yyjson_val *配置项,
                     const char *名称)
{
    服务器->超时毫秒 = 默认请求超时毫秒;
    yyjson_val *值 = yyjson_obj_get(配置项, "timeout_ms");
    if (!值) {
        return true;
    }
    if (!yyjson_is_int(值)) {
        写日志(AG_LOG_WARN, "mcp[%s]: timeout_ms must be an integer", 名称);
        return true;
    }
    int64_t 毫秒 = yyjson_get_sint(值);
    if (毫秒 <= 0 || 毫秒 > 最大请求超时毫秒) {
        写日志(AG_LOG_WARN,
               "mcp[%s]: timeout_ms out of range, using %d ms", 名称,
               默认请求超时毫秒);
        return true;
    }
    服务器->超时毫秒 = (int)毫秒;
    return true;
}

static bool 设置工作目录(服务器状态 *服务器, yyjson_val *配置项,
                         const char *名称, const char *工作区)
{
    const char *目录 = 取字符串值(配置项, "cwd");
    if (!目录 || !*目录) {
        服务器->工作目录 = 复制文本(工作区 && *工作区 ? 工作区 : ".");
        return 服务器->工作目录 != NULL;
    }
    char 解析后[4096];
    ag_error 路径错误;
    清空错误(&路径错误);
    if (!解析路径(工作区, 目录, 解析后, sizeof(解析后), &路径错误)) {
        写日志(AG_LOG_WARN, "mcp[%s]: invalid cwd '%s': %s", 名称, 目录,
               路径错误.消息[0] ? 路径错误.消息 : "invalid path");
        return false;
    }
    if (!是目录(解析后)) {
        写日志(AG_LOG_WARN, "mcp[%s]: cwd '%s' is not a directory", 名称,
               解析后);
        return false;
    }
    服务器->工作目录 = 复制文本(解析后);
    return 服务器->工作目录 != NULL;
}

static bool 启动stdio进程(服务器状态 *服务器, const char *命令,
                          yyjson_val *参数数组, const char *名称)
{
    int 输入管道[2] = {-1, -1};
    int 输出管道[2] = {-1, -1};
    char **参数向量 = NULL;
    char **环境向量 = NULL;
    bool 成功 = false;

    if (!创建管道(输入管道)) {
        写日志(AG_LOG_WARN, "mcp[%s]: pipe failed: %s", 名称,
               strerror(errno));
        goto 清理;
    }
    if (!创建管道(输出管道)) {
        写日志(AG_LOG_WARN, "mcp[%s]: pipe failed: %s", 名称,
               strerror(errno));
        goto 清理;
    }
    参数向量 = 构建参数向量(命令, 参数数组);
    环境向量 = 构建环境向量(&服务器->环境变量, NULL);
    if (!参数向量 || !环境向量) {
        写日志(AG_LOG_WARN, "mcp[%s]: out of memory", 名称);
        goto 清理;
    }

    pid_t 子进程 = fork();
    if (子进程 < 0) {
        写日志(AG_LOG_WARN, "mcp[%s]: fork failed: %s", 名称,
               strerror(errno));
        goto 清理;
    }
    if (子进程 == 0) {
        close(输入管道[1]);
        close(输出管道[0]);
        if (dup2(输入管道[0], STDIN_FILENO) < 0 ||
            dup2(输出管道[1], STDOUT_FILENO) < 0) {
            _exit(126);
        }
        close(输入管道[0]);
        close(输出管道[1]);
        关闭继承描述符();
        if (服务器->工作目录 && *服务器->工作目录 &&
            chdir(服务器->工作目录) != 0) {
            _exit(126);
        }
        execvpe(命令, 参数向量, 环境向量);
        _exit(127);
    }

    服务器->进程 = 子进程;
    ag_trace_event 启动事件 = {
        .类型 = AG_TRACE_PROCESS_START,
        .子进程标识 = (int32_t)子进程,
        .路径 = 服务器->工作目录,
        .命令 = 命令,
        .说明 = 名称,
        .成功 = true,
    };
    记录跟踪(&启动事件);
    服务器->写入描述符 = 输入管道[1];
    输入管道[1] = -1;
    服务器->读取描述符 = 输出管道[0];
    输出管道[0] = -1;
    服务器->传输断开 = false;
    int 写标志 = fcntl(服务器->写入描述符, F_GETFL, 0);
    if (写标志 >= 0) {
        (void)fcntl(服务器->写入描述符, F_SETFL,
                    写标志 | O_NONBLOCK);
    }
    成功 = true;

清理:
    for (size_t 索引 = 0; 索引 < 2; 索引++) {
        if (输入管道[索引] >= 0) {
            close(输入管道[索引]);
        }
        if (输出管道[索引] >= 0) {
            close(输出管道[索引]);
        }
    }
    free(参数向量);
    释放环境向量(环境向量);
    return 成功;
}

static void 启动服务器(插件状态 *插件, MCP会话状态 *会话,
                        yyjson_val *配置项, const char *工作区)
{
    const char *名称 = 取字符串值(配置项, "name");
    if (!名称 || !*名称) {
        写日志(AG_LOG_WARN,
               "mcp: server entry requires a non-empty name");
        return;
    }
    pthread_mutex_lock(&插件->锁);
    bool 已存在 = 服务器已存在(会话, 名称);
    pthread_mutex_unlock(&插件->锁);
    if (已存在) {
        写日志(AG_LOG_WARN, "mcp: duplicate server name '%s' ignored", 名称);
        return;
    }

    const char *传输文本 = 取字符串值(配置项, "transport");
    传输类型 传输 = 传输_stdio;
    if (传输文本) {
        if (strcmp(传输文本, "http") == 0) {
            传输 = 传输_http;
        } else if (strcmp(传输文本, "stdio") != 0) {
            写日志(AG_LOG_WARN, "mcp[%s]: unknown transport '%s'", 名称,
                   传输文本);
            return;
        }
    } else if (yyjson_obj_get(配置项, "url")) {
        传输 = 传输_http;
    }

    const char *命令 = 取字符串值(配置项, "command");
    const char *地址 = 取字符串值(配置项, "url");
    if (传输 == 传输_stdio && (!命令 || !*命令)) {
        写日志(AG_LOG_WARN,
               "mcp: stdio server '%s' requires a non-empty command", 名称);
        return;
    }
    if (传输 == 传输_http && (!地址 || !*地址)) {
        写日志(AG_LOG_WARN,
               "mcp: HTTP server '%s' requires a non-empty url", 名称);
        return;
    }
    if (传输 == 传输_http && !以开头(地址, "http://") &&
        !以开头(地址, "https://")) {
        写日志(AG_LOG_WARN, "mcp[%s]: url must start with http:// or https://",
               名称);
        return;
    }

    服务器状态 *服务器 = 分配清零内存(1, sizeof(*服务器));
    if (!服务器) {
        写日志(AG_LOG_WARN, "mcp[%s]: out of memory", 名称);
        return;
    }
    服务器->进程 = -1;
    服务器->写入描述符 = -1;
    服务器->读取描述符 = -1;
    服务器->传输 = 传输;
    atomic_init(&服务器->下一个请求标识, (int64_t)1);
    atomic_init(&服务器->引用计数, 1);
    初始化缓冲(&服务器->读取缓冲);
    初始化指针向量(&服务器->环境变量);
    初始化指针向量(&服务器->请求头);
    if (pthread_mutex_init(&服务器->互斥锁, NULL) != 0) {
        写日志(AG_LOG_WARN, "mcp[%s]: cannot initialize mutex", 名称);
        free(服务器);
        return;
    }
    服务器->互斥锁已初始化 = true;
    服务器->名称 = 复制文本(名称);
    服务器->工具前缀 = 生成服务器前缀(名称);
    服务器->归属上下文 = 插件->上下文;
    服务器->归属工作区 = 复制文本(工作区);
    服务器->归属会话 = 复制文本(会话->会话标识);
    设置超时(服务器, 配置项, 名称);

    bool 配置成功 = 服务器->名称 && 服务器->工具前缀 &&
                    服务器->归属工作区 && 服务器->归属会话;
    if (配置成功) {
        配置成功 = 解析键值对象(yyjson_obj_get(配置项, "env"),
                                &服务器->环境变量, 名称, "env", false);
    }
    if (配置成功) {
        配置成功 = 解析键值对象(yyjson_obj_get(配置项, "headers"),
                                &服务器->请求头, 名称, "header", true);
    }
    if (配置成功) {
        配置成功 = 设置工作目录(服务器, 配置项, 名称, 工作区);
    }
    if (配置成功 && 传输 == 传输_http) {
        服务器->地址 = 复制文本(地址);
        配置成功 = 服务器->地址 != NULL;
    }
    if (!配置成功) {
        写日志(AG_LOG_WARN, "mcp[%s]: invalid configuration", 名称);
        释放服务器引用(服务器);
        return;
    }

    if (传输 == 传输_stdio) {
        if (!启动stdio进程(服务器, 命令,
                           yyjson_obj_get(配置项, "args"), 名称)) {
            释放服务器引用(服务器);
            return;
        }
        if (注册服务器进程(服务器)) {
            服务器->已登记进程 = true;
        }
    }

    ag_error 握手错误;
    清空错误(&握手错误);
    yyjson_mut_doc *工具列表 = NULL;
    if (!初始化握手(服务器, &工具列表, &握手错误)) {
        写日志(AG_LOG_WARN, "mcp[%s]: %s", 名称,
               握手错误.消息[0] ? 握手错误.消息 : "initialization failed");
        if (工具列表) {
            yyjson_mut_doc_free(工具列表);
        }
        释放服务器引用(服务器);
        return;
    }
    pthread_mutex_lock(&插件->锁);
    bool 压入成功 = 压入指针向量(&会话->服务器列表, 服务器);
    if (压入成功) {
        yyjson_mut_val *合并根 = yyjson_mut_doc_get_root(工具列表);
        yyjson_mut_val *合并结果 = yyjson_mut_obj_get(合并根, "result");
        yyjson_mut_val *数组 = 合并结果
                                   ? yyjson_mut_obj_get(合并结果, "tools")
                                   : NULL;
        注册服务器工具(会话, 服务器, 数组);
    }
    pthread_mutex_unlock(&插件->锁);
    if (!压入成功) {
        写日志(AG_LOG_WARN, "mcp[%s]: out of memory", 名称);
        yyjson_mut_doc_free(工具列表);
        释放服务器引用(服务器);
        return;
    }
    yyjson_mut_doc_free(工具列表);
}

static void 释放会话状态(MCP会话状态 *会话)
{
    if (!会话) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 会话->工具列表.长度; 索引++) {
        释放代理工具((代理工具状态 *)会话->工具列表.项目[索引]);
    }
    释放指针向量(&会话->工具列表);
    for (size_t 索引 = 0; 索引 < 会话->服务器列表.长度; 索引++) {
        释放服务器引用((服务器状态 *)会话->服务器列表.项目[索引]);
    }
    释放指针向量(&会话->服务器列表);
    if (会话->加载条件已初始化) {
        pthread_cond_destroy(&会话->加载条件);
    }
    free(会话->工作区);
    free(会话->会话标识);
    free(会话);
}

/* 会话槽被 runtime 丢弃时释放该会话的 MCP 子进程和工具表；否则长期运行
 * 的 App 会在每次删除/切换会话后累积 stdio 服务器。 */
static bool 会话结束钩子(void *用户, const char *事件, void *载荷,
                        ag_error *错误)
{
    (void)事件;
    (void)错误;
    插件状态 *状态 = (插件状态 *)用户;
    ag_runtime_session_event *会话事件 = (ag_runtime_session_event *)载荷;
    if (!状态 || !会话事件 || !会话事件->工作区 ||
        !会话事件->会话标识) {
        return true;
    }
    pthread_mutex_lock(&状态->锁);
    MCP会话状态 **游标 = &状态->会话列表;
    MCP会话状态 *目标 = NULL;
    while (*游标) {
        MCP会话状态 *会话 = *游标;
        if (strcmp(会话->工作区, 会话事件->工作区) == 0 &&
            strcmp(会话->会话标识, 会话事件->会话标识) == 0) {
            *游标 = 会话->下一个;
            会话->下一个 = NULL;
            目标 = 会话;
            break;
        }
        游标 = &会话->下一个;
    }
    pthread_mutex_unlock(&状态->锁);
    if (目标) {
        释放会话状态(目标);
    }
    return true;
}

static void 插件卸载(void *用户)
{
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态) {
        return;
    }
    MCP会话状态 *会话 = 状态->会话列表;
    while (会话) {
        MCP会话状态 *下一个 = 会话->下一个;
        会话->下一个 = NULL;
        释放会话状态(会话);
        会话 = 下一个;
    }
    pthread_mutex_destroy(&状态->锁);
    free(状态->允许工作区);
    free(状态);
}

static MCP会话状态 *查找会话锁定(插件状态 *状态, const char *工作区,
                                const char *会话标识)
{
    for (MCP会话状态 *会话 = 状态->会话列表; 会话; 会话 = 会话->下一个) {
        if (strcmp(会话->工作区, 工作区) == 0 &&
            strcmp(会话->会话标识, 会话标识 ? 会话标识 : "") == 0) {
            return 会话;
        }
    }
    return NULL;
}

static void 加载会话配置(插件状态 *插件, MCP会话状态 *会话)
{
    if (!插件->允许工作区 || !*插件->允许工作区 ||
        strcmp(插件->允许工作区, 会话->工作区) != 0) {
        /* 静默执行工作区里的命令等于把任意仓库内容变成代码执行。 */
        写日志(AG_LOG_WARN,
               "mcp: workspace config is not trusted for %s",
               会话->工作区 ? 会话->工作区 : "");
        return;
    }
    char 配置路径[4096];
    if (!拼接路径(配置路径, sizeof(配置路径), 会话->工作区,
                   ".agent/mcp.json")) {
        写日志(AG_LOG_WARN, "mcp: config path is too long");
        return;
    }
    if (!文件存在(配置路径)) {
        return;
    }
    ag_buf 文本;
    初始化缓冲(&文本);
    ag_error 读取错误;
    清空错误(&读取错误);
    if (!文件读取(配置路径, &文本, 配置文件最大字节, &读取错误)) {
        写日志(AG_LOG_WARN, "mcp: cannot read %s: %s", 配置路径,
               读取错误.消息);
        释放缓冲(&文本);
        return;
    }
    yyjson_doc *文档 = yyjson_read(文本.数据 ? 文本.数据 : "", 文本.长度, 0);
    释放缓冲(&文本);
    if (!文档) {
        写日志(AG_LOG_WARN, "mcp: %s is not valid JSON", 配置路径);
        return;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *服务器数组 =
        yyjson_is_obj(根) ? yyjson_obj_get(根, "servers") : NULL;
    if (!yyjson_is_arr(服务器数组)) {
        写日志(AG_LOG_WARN, "mcp: 'servers' must be an array in %s",
               配置路径);
        yyjson_doc_free(文档);
        return;
    }
    yyjson_arr_iter 迭代;
    yyjson_arr_iter_init(服务器数组, &迭代);
    yyjson_val *配置项;
    while ((配置项 = yyjson_arr_iter_next(&迭代)) != NULL) {
        if (yyjson_is_obj(配置项)) {
            启动服务器(插件, 会话, 配置项, 会话->工作区);
        }
    }
    yyjson_doc_free(文档);
}

/* 会话创建/加载在全局锁外执行；同一会话的并发调用用条件变量等待，
 * 其他会话不再被一个 MCP 服务器握手阻塞。 */
static MCP会话状态 *确保会话(插件状态 *状态, const char *工作区,
                              const char *会话标识)
{
    if (!状态 || !工作区) {
        return NULL;
    }
    pthread_mutex_lock(&状态->锁);
    MCP会话状态 *会话 = 查找会话锁定(状态, 工作区, 会话标识);
    if (!会话) {
        会话 = 分配清零内存(1, sizeof(*会话));
        if (!会话) {
            pthread_mutex_unlock(&状态->锁);
            return NULL;
        }
        会话->插件 = 状态;
        会话->工作区 = 复制文本(工作区);
        会话->会话标识 = 复制文本(会话标识 ? 会话标识 : "");
        初始化指针向量(&会话->服务器列表);
        初始化指针向量(&会话->工具列表);
        if (!会话->工作区 || !会话->会话标识 ||
            pthread_cond_init(&会话->加载条件, NULL) != 0) {
            free(会话->工作区);
            free(会话->会话标识);
            free(会话);
            pthread_mutex_unlock(&状态->锁);
            return NULL;
        }
        会话->加载条件已初始化 = true;
        会话->下一个 = 状态->会话列表;
        状态->会话列表 = 会话;
    }
    while (会话->加载中) {
        pthread_cond_wait(&会话->加载条件, &状态->锁);
    }
    if (会话->已加载) {
        pthread_mutex_unlock(&状态->锁);
        return 会话;
    }
    会话->加载中 = true;
    pthread_mutex_unlock(&状态->锁);

    加载会话配置(状态, 会话);

    pthread_mutex_lock(&状态->锁);
    会话->加载中 = false;
    会话->已加载 = true;
    pthread_cond_broadcast(&会话->加载条件);
    pthread_mutex_unlock(&状态->锁);
    return 会话;
}

static bool 运行时MCP允许(插件状态 *状态)
{
    if (!状态) {
        return false;
    }
    const ag_config *配置 = 取代理配置(状态->上下文);
    const char *模式 = 配置 && 配置->工作模式 ? 配置->工作模式 : "auto";
    return strcmp(模式, "workspace") != 0 && strcmp(模式, "plan") != 0;
}

static size_t 运行时工具数量(void *用户, const char *工作区,
                            const char *会话标识)
{
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态 || !运行时MCP允许(状态)) {
        return 0;
    }
    MCP会话状态 *会话 = 确保会话(状态, 工作区, 会话标识);
    if (!会话) {
        return 0;
    }
    pthread_mutex_lock(&状态->锁);
    size_t 数量 = 会话->工具列表.长度;
    pthread_mutex_unlock(&状态->锁);
    return 数量;
}

static const ag_tool_spec *运行时工具取(void *用户, const char *工作区,
                                       const char *会话标识, size_t 索引)
{
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态 || !运行时MCP允许(状态)) {
        return NULL;
    }
    MCP会话状态 *会话 = 确保会话(状态, 工作区, 会话标识);
    if (!会话) {
        return NULL;
    }
    const ag_tool_spec *规格 = NULL;
    pthread_mutex_lock(&状态->锁);
    if (索引 < 会话->工具列表.长度) {
        代理工具状态 *代理 =
            (代理工具状态 *)会话->工具列表.项目[索引];
        规格 = 代理 ? &代理->规格 : NULL;
    }
    pthread_mutex_unlock(&状态->锁);
    return 规格;
}

static 代理工具状态 *查找会话工具锁定(MCP会话状态 *会话,
                                        const char *名称)
{
    if (!会话 || !名称) {
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 会话->工具列表.长度; 索引++) {
        代理工具状态 *代理 =
            (代理工具状态 *)会话->工具列表.项目[索引];
        if (代理 && 代理->规格.名称 &&
            strcmp(代理->规格.名称, 名称) == 0) {
            return 代理;
        }
    }
    return NULL;
}

static bool 运行时工具拥有(void *用户, const char *工作区,
                          const char *会话标识, const char *工具名称)
{
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态 || !运行时MCP允许(状态)) {
        return false;
    }
    pthread_mutex_lock(&状态->锁);
    MCP会话状态 *会话 = 查找会话锁定(状态, 工作区, 会话标识);
    bool 拥有 = 查找会话工具锁定(会话, 工具名称) != NULL;
    pthread_mutex_unlock(&状态->锁);
    return 拥有;
}

static int 运行时工具调用(void *用户, const char *工作区,
                          const char *会话标识, const char *工具名称,
                          const char *参数JSON, ag_tool_output *输出,
                          const ag_tool_exec *执行, ag_error *错误)
{
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态 || !工具名称) {
        设置错误(错误, AG_ERR_INVALID, "invalid MCP tool call");
        return AG_ERR_INVALID;
    }
    if (!运行时MCP允许(状态)) {
        设置错误(错误, AGENT_ERR_TOOL,
                 "MCP tools are not available in this work mode");
        return AGENT_ERR_TOOL;
    }
    MCP会话状态 *会话 = 确保会话(状态, 工作区, 会话标识);
    代理工具状态 *代理 = NULL;
    if (会话) {
        pthread_mutex_lock(&状态->锁);
        代理 = 查找会话工具锁定(会话, 工具名称);
        pthread_mutex_unlock(&状态->锁);
    }
    if (!代理) {
        设置错误(错误, AGENT_ERR_TOOL, "unknown MCP tool: %s", 工具名称);
        return AGENT_ERR_TOOL;
    }
    return 代理工具执行(代理, 参数JSON, 输出, 执行, 错误);
}

static const ag_runtime_tools_ops 运行时工具操作 = {
    .数量 = 运行时工具数量,
    .取 = 运行时工具取,
    .拥有 = 运行时工具拥有,
    .调用 = 运行时工具调用,
};

static int 插件应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    if (!上下文) {
        设置错误(错误, AG_ERR_INVALID, "missing plugin context");
        return AG_ERR_INVALID;
    }
    插件状态 *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    状态->上下文 = 上下文;
    if (配置JSON && *配置JSON) {
        yyjson_doc *文档 = yyjson_read(配置JSON, strlen(配置JSON), 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            yyjson_val *值 = yyjson_obj_get(根, "allowed_workspace");
            if (yyjson_is_str(值)) {
                状态->允许工作区 = 复制文本(yyjson_get_str(值));
            }
            yyjson_doc_free(文档);
        }
    }
    if (pthread_mutex_init(&状态->锁, NULL) != 0) {
        free(状态->允许工作区);
        free(状态);
        设置错误(错误, AG_ERR_IO, "cannot initialize MCP lock");
        return AG_ERR_IO;
    }
    int 结果码 = 添加上下文清理(上下文, 插件卸载, 状态, 错误);
    if (结果码 != AG_OK) {
        插件卸载(状态);
        return 结果码;
    }
    状态->接口.操作 = &运行时工具操作;
    状态->接口.状态 = 状态;
    结果码 = 添加上下文接口(上下文, "runtime-tools", &状态->接口, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    结果码 = 添加上下文运行时工具提供者(域, "mcp", 错误);
    释放代理域(域);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    结果码 = 添加上下文钩子(上下文, AG_RUNTIME_SESSION_END_EVENT,
                            会话结束钩子, 状态, 错误);
    return 结果码;
}

static const char *const MCP可选依赖[] = {
    "session.runtime", NULL,
};

const ag_plugin_v2 ag_plugin_mcp = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "mcp",
    .名称 = "MCP client",
    .版本 = "1.1.0",
    .描述 = "Connect to stdio and Streamable HTTP MCP servers configured in "
            "<workspace>/.agent/mcp.json (requires allowed_workspace).",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{\"allowed_workspace\":"
        "{\"type\":\"string\",\"default\":\"\"}},"
        "\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .可选依赖 = MCP可选依赖,
    .应用 = 插件应用,
};
