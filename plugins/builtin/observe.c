/* 可观测性插件：文件 API trace、工作区 inotify、子进程 stdout/stderr。 */
#include "agent/kernel.h"
#include "插件宿主/trace.h"
#include "插件宿主/util.h"
#include "diff.h"
#include "agent/runtime.h"
#include "agent/session_runtime.h"
#include "agent/workspace.h"

#include "yyjson.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__linux__)
#include <poll.h>
#include <linux/fanotify.h>
#include <sys/inotify.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

/* 单个事件日志上限。超过后轮转为 events.jsonl.1，只保留一代，避免
 * 长时间运行把手机存储写满。 */
#define 观察日志上限 (64u * 1024u * 1024u)

typedef struct 监视项 {
    int 描述符;
    char *路径;
} 监视项;

typedef struct 文件缓存 {
    char *路径;
    char *内容;
    size_t 长度;
    off_t 大小;
    struct timespec 修改时间;
    bool 有信息;
} 文件缓存;

typedef struct 观察管理器 观察管理器;

typedef struct 观察状态 {
    观察管理器 *管理器;
    char 工作区[PATH_MAX];
    char 日志目录[PATH_MAX];
    char 日志路径[PATH_MAX];
    char 观察标识[64];
    int 日志文件;
    off_t 日志大小;
    pthread_mutex_t 日志锁;
    bool 日志锁已就绪;
    pthread_mutex_t 写入锁;
    bool 写入锁已就绪;
    pthread_mutex_t 缓存锁;
    bool 缓存锁已就绪;
    char *最近写入路径;
    uint64_t 最近写入时间;
    pthread_t 监视线程;
    bool 线程已启动;
    atomic_bool 停止;
    bool 需要全量对账;
    uint64_t 上次对账;
#if defined(__linux__)
    int 通知描述符;
    bool 使用fanotify;
    int fanotify描述符;
    pthread_t fanotify线程;
    bool fanotify线程已启动;
#endif
    监视项 *监视列表;
    size_t 监视数量;
    size_t 监视容量;
    文件缓存 *缓存;
    size_t 缓存数量;
    size_t 缓存容量;
    size_t 缓存字节;
    struct 观察状态 *下一个;
} 观察状态;

struct 观察管理器 {
    ag_context 上下文;
    pthread_mutex_t 锁;
    观察状态 *列表;
};

static bool 路径在目录下(const char *路径, const char *目录);
static void 记录文件差异(观察状态 *状态, const char *路径, bool 删除,
                         const char *会话, const char *来源);

static const char *跟踪类型名称(ag_trace_kind 类型)
{
    switch (类型) {
    case AG_TRACE_FILE_READ: return "file.read";
    case AG_TRACE_FILE_WRITE: return "file.write";
    case AG_TRACE_FILE_RENAME: return "file.rename";
    case AG_TRACE_FILE_DELETE: return "file.delete";
    case AG_TRACE_PROCESS_START: return "process.start";
    case AG_TRACE_PROCESS_OUTPUT: return "process.output";
    case AG_TRACE_PROCESS_EXIT: return "process.exit";
    case AG_TRACE_THREAD_START: return "thread.start";
    case AG_TRACE_THREAD_END: return "thread.end";
    default: return "unknown";
    }
}

static void 写日志文本(观察状态 *状态, const char *文本, size_t 长度)
{
    if (!状态 || 状态->日志文件 < 0 || !文本) {
        return;
    }
    pthread_mutex_lock(&状态->日志锁);
    if (状态->日志大小 > 0 &&
        (uint64_t)状态->日志大小 + (uint64_t)长度 + 1 > 观察日志上限) {
        close(状态->日志文件);
        char 旧路径[PATH_MAX];
        int 路径长度 = snprintf(旧路径, sizeof(旧路径), "%s.1",
                               状态->日志路径);
        if (路径长度 > 0 && (size_t)路径长度 < sizeof(旧路径)) {
            (void)unlink(旧路径);
            (void)rename(状态->日志路径, 旧路径);
        }
        状态->日志文件 = open(状态->日志路径,
                              O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC,
                              0600);
        状态->日志大小 = 0;
        if (状态->日志文件 < 0) {
            pthread_mutex_unlock(&状态->日志锁);
            return;
        }
    }
    size_t 已写 = 0;
    while (已写 < 长度) {
        ssize_t 数量 = write(状态->日志文件, 文本 + 已写, 长度 - 已写);
        if (数量 < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        已写 += (size_t)数量;
    }
    if (已写 == 长度) {
        const char 换行 = '\n';
        while (write(状态->日志文件, &换行, 1) < 0 && errno == EINTR) {
        }
        状态->日志大小 += 1;
    }
    状态->日志大小 += (off_t)已写;
    pthread_mutex_unlock(&状态->日志锁);
}

static char *可记录数据(const char *数据, size_t 长度, size_t 上限,
                        size_t *输出长度, const char **编码)
{
    if (!数据 || 长度 == 0) {
        *输出长度 = 0;
        *编码 = "utf8";
        return NULL;
    }
    size_t 保留 = 长度 < 上限 ? 长度 : 上限;
    char *结果 = 分配内存(保留 * 2 + 1);
    if (!结果) {
        *输出长度 = 0;
        *编码 = "utf8";
        return NULL;
    }
    if (UTF8有效(数据, 保留)) {
        memcpy(结果, 数据, 保留);
        结果[保留] = '\0';
        *输出长度 = 保留;
        *编码 = "utf8";
        return 结果;
    }
    static const char 十六进制[] = "0123456789abcdef";
    for (size_t 索引 = 0; 索引 < 保留; 索引++) {
        unsigned char 值 = (unsigned char)数据[索引];
        结果[索引 * 2] = 十六进制[值 >> 4];
        结果[索引 * 2 + 1] = 十六进制[值 & 0x0f];
    }
    结果[保留 * 2] = '\0';
    *输出长度 = 保留 * 2;
    *编码 = "hex";
    return 结果;
}

static void 跟踪回调(void *用户, const ag_trace_event *事件)
{
    观察状态 *状态 = (观察状态 *)用户;
    if (!状态 || !事件 || 状态->日志文件 < 0) {
        return;
    }
    bool 属于工作区 = false;
    if (事件->路径 && *事件->路径) {
        属于工作区 = strcmp(事件->路径, 状态->工作区) == 0 ||
                     路径在目录下(事件->路径, 状态->工作区);
    } else {
        const char *工作区 = 运行时工作区或插件(
            状态->管理器 ? 状态->管理器->上下文 : 0);
        属于工作区 = 工作区 && strcmp(工作区, 状态->工作区) == 0;
    }
    if (!属于工作区) {
        return;
    }
    const char *会话 = 运行时会话标识();
    if (事件->类型 == AG_TRACE_FILE_WRITE && 事件->成功 &&
        事件->路径) {
        char *副本 = 复制文本(事件->路径);
        if (副本) {
            pthread_mutex_lock(&状态->写入锁);
            free(状态->最近写入路径);
            状态->最近写入路径 = 副本;
            状态->最近写入时间 = (uint64_t)事件->时间毫秒;
            pthread_mutex_unlock(&状态->写入锁);
        }
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "type", 跟踪类型名称(事件->类型));
    yyjson_mut_obj_add_str(文档, 根, "workspace", 状态->工作区);
    if (会话 && *会话) {
        yyjson_mut_obj_add_str(文档, 根, "session", 会话);
    }
    yyjson_mut_obj_add_int(文档, 根, "time_ms", 事件->时间毫秒);
    yyjson_mut_obj_add_int(文档, 根, "tid", 事件->线程标识);
    yyjson_mut_obj_add_int(文档, 根, "pid", 事件->进程标识);
    if (事件->子进程标识) {
        yyjson_mut_obj_add_int(文档, 根, "child_pid", 事件->子进程标识);
    }
    if (事件->路径) {
        yyjson_mut_obj_add_str(文档, 根, "path", 事件->路径);
    }
    if (事件->命令) {
        yyjson_mut_obj_add_str(文档, 根, "command", 事件->命令);
    }
    if (事件->流) {
        yyjson_mut_obj_add_str(文档, 根, "stream", 事件->流);
    }
    if (事件->说明) {
        yyjson_mut_obj_add_str(文档, 根, "note", 事件->说明);
    }
    if (事件->数据 && 事件->数据长度) {
        size_t 记录长度 = 0;
        const char *编码 = "utf8";
        char *数据 = 可记录数据(事件->数据, 事件->数据长度, 2048,
                                 &记录长度, &编码);
        if (数据) {
            if (记录长度 > 0) {
                yyjson_mut_obj_add_strncpy(文档, 根, "data", 数据, 记录长度);
            }
            free(数据);
        }
        yyjson_mut_obj_add_str(文档, 根, "data_encoding", 编码);
        yyjson_mut_obj_add_bool(文档, 根, "data_truncated",
                                事件->数据长度 > 2048);
    }
    yyjson_mut_obj_add_int(文档, 根, "bytes", (int64_t)事件->字节数);
    yyjson_mut_obj_add_int(文档, 根, "status", 事件->状态);
    yyjson_mut_obj_add_bool(文档, 根, "success", 事件->成功);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, 0, &长度);
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        return;
    }
    写日志文本(状态, JSON, 长度);
    free(JSON);
    if (事件->类型 == AG_TRACE_FILE_WRITE && 事件->成功 &&
        事件->路径) {
        记录文件差异(状态, 事件->路径, false, 会话, "fs");
    }
}

#if defined(__linux__)

static bool 是观察目录(const 观察状态 *状态, const char *路径)
{
    if (!状态 || !路径 || !状态->日志目录[0]) {
        return false;
    }
    size_t 长度 = strlen(状态->日志目录);
    return strncmp(路径, 状态->日志目录, 长度) == 0 &&
           (路径[长度] == '\0' || 路径[长度] == '/');
}

static void 记录监视(观察状态 *状态, int 描述符, const char *路径)
{
    if (!状态 || 描述符 < 0 || !路径) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 状态->监视数量; 索引++) {
        if (状态->监视列表[索引].描述符 == 描述符) {
            char *副本 = 复制文本(路径);
            if (副本) {
                free(状态->监视列表[索引].路径);
                状态->监视列表[索引].路径 = 副本;
            }
            return;
        }
    }
    if (状态->监视数量 == 状态->监视容量) {
        size_t 容量 = 状态->监视容量 ? 状态->监视容量 * 2 : 32;
        监视项 *列表 = 重新分配内存(
            状态->监视列表, 容量 * sizeof(监视项));
        if (!列表) {
            return;
        }
        状态->监视列表 = 列表;
        状态->监视容量 = 容量;
    }
    char *副本 = 复制文本(路径);
    if (!副本) {
        return;
    }
    状态->监视列表[状态->监视数量++] = (监视项){
        .描述符 = 描述符, .路径 = 副本};
}

static const char *取监视路径(观察状态 *状态, int 描述符)
{
    if (!状态) {
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 状态->监视数量; 索引++) {
        if (状态->监视列表[索引].描述符 == 描述符) {
            return 状态->监视列表[索引].路径;
        }
    }
    return NULL;
}

static bool 是代理路径(const 观察状态 *状态, const char *路径)
{
    if (!状态 || !路径) {
        return false;
    }
    char 代理目录[PATH_MAX];
    int 数量 = snprintf(代理目录, sizeof(代理目录), "%s/.agent",
                         状态->工作区);
    if (数量 < 0 || (size_t)数量 >= sizeof(代理目录)) {
        return false;
    }
    size_t 长度 = (size_t)数量;
    return strncmp(路径, 代理目录, 长度) == 0 &&
           (路径[长度] == '\0' || 路径[长度] == '/');
}

static bool 是临时文件路径(const char *路径)
{
    if (!路径) {
        return false;
    }
    if (strstr(路径, ".tmp.")) {
        return true;
    }
    /* mksh 的 heredoc/here-string 会在 TMPDIR 里建 shXXXX.tmp；这些文件
     * 在命令结束后就消失，不应出现在 diff 卡片和“本轮修改”里。 */
    const char *名称 = strrchr(路径, '/');
    名称 = 名称 ? 名称 + 1 : 路径;
    size_t 长度 = strlen(名称);
    return 长度 > 4 && strcmp(名称 + 长度 - 4, ".tmp") == 0;
}

static 文件缓存 *查找缓存(观察状态 *状态, const char *路径)
{
    if (!状态 || !路径) {
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 状态->缓存数量; 索引++) {
        if (strcmp(状态->缓存[索引].路径, 路径) == 0) {
            return &状态->缓存[索引];
        }
    }
    return NULL;
}

static void 移除缓存(观察状态 *状态, const char *路径)
{
    if (!状态 || !路径) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 状态->缓存数量; 索引++) {
        if (strcmp(状态->缓存[索引].路径, 路径) != 0) {
            continue;
        }
        size_t 内容长度 = 状态->缓存[索引].长度;
        free(状态->缓存[索引].路径);
        free(状态->缓存[索引].内容);
        memmove(&状态->缓存[索引], &状态->缓存[索引 + 1],
                (状态->缓存数量 - 索引 - 1) * sizeof(文件缓存));
        状态->缓存数量--;
        if (状态->缓存字节 >= 内容长度) {
            状态->缓存字节 -= 内容长度;
        } else {
            状态->缓存字节 = 0;
        }
        return;
    }
}

static void 更新缓存(观察状态 *状态, const char *路径,
                     const char *内容, size_t 长度)
{
    if (!状态 || !路径 || 长度 > 1024 * 1024) {
        return;
    }
    文件缓存 *缓存 = 查找缓存(状态, 路径);
    if (缓存) {
        char *副本 = 分配内存(长度 + 1);
        if (!副本) {
            return;
        }
        if (长度) {
            memcpy(副本, 内容, 长度);
        }
        副本[长度] = '\0';
        状态->缓存字节 -= 缓存->长度;
        free(缓存->内容);
        缓存->内容 = 副本;
        缓存->长度 = 长度;
        状态->缓存字节 += 长度;
        return;
    }
    if (状态->缓存数量 >= 2048 ||
        状态->缓存字节 + 长度 > 32 * 1024 * 1024) {
        return;
    }
    if (状态->缓存数量 == 状态->缓存容量) {
        size_t 容量 = 状态->缓存容量 ? 状态->缓存容量 * 2 : 32;
        文件缓存 *列表 = 重新分配内存(
            状态->缓存, 容量 * sizeof(文件缓存));
        if (!列表) {
            return;
        }
        状态->缓存 = 列表;
        状态->缓存容量 = 容量;
    }
    char *路径副本 = 复制文本(路径);
    char *内容副本 = 分配内存(长度 + 1);
    if (!路径副本 || !内容副本) {
        free(路径副本);
        free(内容副本);
        return;
    }
    if (长度) {
        memcpy(内容副本, 内容, 长度);
    }
    内容副本[长度] = '\0';
    状态->缓存[状态->缓存数量++] = (文件缓存){
        .路径 = 路径副本, .内容 = 内容副本, .长度 = 长度};
    状态->缓存字节 += 长度;
}

static void 缓存文件(观察状态 *状态, const char *路径)
{
    if (!状态 || !路径 || 是代理路径(状态, 路径) ||
        是临时文件路径(路径)) {
        return;
    }
    int64_t 大小 = 文件大小(路径);
    if (大小 <= 0 || 大小 > 1024 * 1024) {
        return;
    }
    ag_buf 内容;
    初始化缓冲(&内容);
    ag_error 错误;
    清空错误(&错误);
    if (文件读取(路径, &内容, 1024 * 1024, &错误) &&
        !memchr(内容.数据 ? 内容.数据 : "", '\0', 内容.长度)) {
        /* 只把更新缓存放在锁内；读文件本身在锁外，避免 trace 回调
         * 在持锁线程里提交内核命令造成死锁。 */
        if (状态->缓存锁已就绪) {
            pthread_mutex_lock(&状态->缓存锁);
        }
        更新缓存(状态, 路径, 内容.数据, 内容.长度);
        if (状态->缓存锁已就绪) {
            pthread_mutex_unlock(&状态->缓存锁);
        }
    }
    释放缓冲(&内容);
}

/* 文件读取/事件派发不能放在缓存锁内：文件读取本身会产生 trace 事件，
 * 事件派发又会提交内核命令；调度线程一旦在等缓存锁就会 ABBA 死锁。
 * 这里先在锁外读文件，锁内只做缓存比较/更新，最后在锁外派发事件。 */
static void 记录文件差异(观察状态 *状态, const char *路径, bool 删除,
                         const char *会话, const char *来源)
{
    if (!状态 || !状态->管理器 || !路径 || 是代理路径(状态, 路径) ||
        是临时文件路径(路径)) {
        return;
    }
    struct stat 文件信息;
    bool 有信息 = stat(路径, &文件信息) == 0;
    ag_buf 新内容;
    初始化缓冲(&新内容);
    bool 有新内容 = false;
    if (!删除 && 有信息 && S_ISREG(文件信息.st_mode) &&
        文件信息.st_size > 0 && 文件信息.st_size <= 1024 * 1024) {
        ag_error 错误;
        清空错误(&错误);
        if (文件读取(路径, &新内容, 1024 * 1024, &错误) &&
            !memchr(新内容.数据 ? 新内容.数据 : "", '\0',
                    新内容.长度)) {
            有新内容 = true;
        }
    }
    const char *相对 = 路径;
    size_t 工作区长度 = strlen(状态->工作区);
    if (strncmp(路径, 状态->工作区, 工作区长度) == 0 &&
        路径[工作区长度] == '/') {
        相对 = 路径 + 工作区长度 + 1;
    }
    char *差异 = NULL;
    bool 创建 = false;
    pthread_mutex_lock(&状态->缓存锁);
    文件缓存 *旧 = 查找缓存(状态, 路径);
    bool 无变化 = !删除 && 旧 && 有信息 && 旧->有信息 &&
                  旧->大小 == 文件信息.st_size &&
                  旧->修改时间.tv_sec == 文件信息.st_mtim.tv_sec &&
                  旧->修改时间.tv_nsec == 文件信息.st_mtim.tv_nsec;
    if (!无变化 && (旧 || 有新内容)) {
        差异 = 生成统一差异(
            旧 ? 旧->内容 : "", 旧 ? 旧->长度 : 0,
            有新内容 ? 新内容.数据 : "", 有新内容 ? 新内容.长度 : 0,
            相对, 64 * 1024);
        创建 = 旧 == NULL && 有新内容;
        if (有新内容) {
            更新缓存(状态, 路径, 新内容.数据, 新内容.长度);
            文件缓存 *缓存 = 查找缓存(状态, 路径);
            if (缓存 && 有信息) {
                缓存->大小 = 文件信息.st_size;
                缓存->修改时间 = 文件信息.st_mtim;
                缓存->有信息 = true;
            }
        } else {
            移除缓存(状态, 路径);
        }
    }
    pthread_mutex_unlock(&状态->缓存锁);
    if (差异 && *差异) {
        ag_fs_change_event 载荷 = {
            .路径 = 相对,
            .差异 = 差异,
            .创建 = 创建,
            .删除 = 删除,
            .工作区 = 状态->工作区,
            .会话标识 = 会话 && *会话 ? 会话 : NULL,
            .来源 = 来源 ? 来源 : "unknown",
        };
        ag_error 错误;
        清空错误(&错误);
        if (状态->管理器 && 状态->管理器->上下文) {
            发出事件(状态->管理器->上下文,
                     AG_EVENT_FS_CHANGED, &载荷, &错误);
        }
    }
    free(差异);
    释放缓冲(&新内容);
}

static bool 路径在目录下(const char *路径, const char *目录)
{
    if (!路径 || !目录) {
        return false;
    }
    size_t 长度 = strlen(目录);
    return strncmp(路径, 目录, 长度) == 0 &&
           (路径[长度] == '\0' || 路径[长度] == '/');
}

static bool 最近代理写入(观察状态 *状态, const char *路径)
{
    if (!状态 || !路径) {
        return false;
    }
    bool 命中 = false;
    pthread_mutex_lock(&状态->写入锁);
    if (状态->最近写入路径 &&
        strcmp(状态->最近写入路径, 路径) == 0) {
        uint64_t 当前 = (uint64_t)当前毫秒();
        命中 = 当前 >= 状态->最近写入时间 &&
               当前 - 状态->最近写入时间 <= 3000;
    }
    pthread_mutex_unlock(&状态->写入锁);
    return 命中;
}

static bool 添加单个监视(观察状态 *状态, const char *路径);

static void 清理目录缓存(观察状态 *状态, const char *目录)
{
    if (!状态 || !目录) {
        return;
    }
    pthread_mutex_lock(&状态->缓存锁);
    size_t 索引 = 0;
    while (索引 < 状态->缓存数量) {
        char *路径 = 状态->缓存[索引].路径;
        if (!路径在目录下(路径, 目录)) {
            索引++;
            continue;
        }
        char *副本 = 复制文本(路径);
        if (副本) {
            记录文件差异(状态, 副本, true, NULL, "inotify");
            移除缓存(状态, 副本);
            free(副本);
        } else {
            索引++;
        }
    }
    pthread_mutex_unlock(&状态->缓存锁);
}

static void 全量对账目录(观察状态 *状态, const char *路径)
{
    if (!状态 || !路径 || 是代理路径(状态, 路径) ||
        是临时文件路径(路径)) {
        return;
    }
    if (!添加单个监视(状态, 路径)) {
        状态->需要全量对账 = true;
    }
    DIR *目录 = opendir(路径);
    if (!目录) {
        return;
    }
    struct dirent *条目;
    while ((条目 = readdir(目录)) != NULL) {
        if (strcmp(条目->d_name, ".") == 0 ||
            strcmp(条目->d_name, "..") == 0) {
            continue;
        }
        char 子路径[PATH_MAX];
        if (!拼接路径(子路径, sizeof(子路径), 路径, 条目->d_name)) {
            continue;
        }
        struct stat 状态信息;
        if (lstat(子路径, &状态信息) != 0) {
            continue;
        }
        if (S_ISDIR(状态信息.st_mode)) {
            全量对账目录(状态, 子路径);
        } else if (S_ISREG(状态信息.st_mode)) {
            记录文件差异(状态, 子路径, false, NULL, "inotify");
        }
    }
    closedir(目录);
}

static void 全量对账(观察状态 *状态)
{
    if (!状态) {
        return;
    }
    pthread_mutex_lock(&状态->缓存锁);
    全量对账目录(状态, 状态->工作区);
    size_t 索引 = 0;
    while (索引 < 状态->缓存数量) {
        char *路径 = 状态->缓存[索引].路径;
        if (文件存在(路径) && !是目录(路径)) {
            索引++;
            continue;
        }
        char *副本 = 复制文本(路径);
        if (副本) {
            记录文件差异(状态, 副本, true, NULL, "inotify");
            移除缓存(状态, 副本);
            free(副本);
        } else {
            索引++;
        }
    }
    状态->需要全量对账 = false;
    状态->上次对账 = (uint64_t)当前毫秒();
    pthread_mutex_unlock(&状态->缓存锁);
}

static void 移除监视(观察状态 *状态, int 描述符)
{
    if (!状态) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 状态->监视数量; 索引++) {
        if (状态->监视列表[索引].描述符 != 描述符) {
            continue;
        }
        free(状态->监视列表[索引].路径);
        memmove(&状态->监视列表[索引], &状态->监视列表[索引 + 1],
                (状态->监视数量 - 索引 - 1) * sizeof(监视项));
        状态->监视数量--;
        return;
    }
}

static bool 添加单个监视(观察状态 *状态, const char *路径)
{
    if (!状态 || 状态->通知描述符 < 0 || !路径 ||
        是观察目录(状态, 路径) || 是代理路径(状态, 路径)) {
        return true;
    }
    int 描述符 = inotify_add_watch(
        状态->通知描述符, 路径,
        IN_ACCESS | IN_ATTRIB | IN_CREATE | IN_DELETE | IN_MODIFY |
        IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE);
    if (描述符 < 0) {
        return false;
    }
    记录监视(状态, 描述符, 路径);
    return true;
}

static bool 递归添加监视(观察状态 *状态, const char *路径,
                        bool 生成差异)
{
    if (!状态 || !路径 || 是观察目录(状态, 路径) ||
        是代理路径(状态, 路径)) {
        return true;
    }
    bool 监视成功 = 添加单个监视(状态, 路径);
    if (!监视成功) {
        状态->需要全量对账 = true;
    }
    DIR *目录 = opendir(路径);
    if (!目录) {
        return 监视成功;
    }
    struct dirent *条目;
    while ((条目 = readdir(目录)) != NULL) {
        if (strcmp(条目->d_name, ".") == 0 ||
            strcmp(条目->d_name, "..") == 0) {
            continue;
        }
        char 子路径[PATH_MAX];
        if (!拼接路径(子路径, sizeof(子路径), 路径, 条目->d_name)) {
            continue;
        }
        struct stat 状态信息;
        if (lstat(子路径, &状态信息) == 0) {
            if (S_ISDIR(状态信息.st_mode)) {
                监视成功 = 递归添加监视(状态, 子路径, 生成差异) &&
                           监视成功;
            } else if (S_ISREG(状态信息.st_mode)) {
                if (生成差异) {
                    记录文件差异(状态, 子路径, false, NULL, "inotify");
                } else {
                    缓存文件(状态, 子路径);
                }
            }
        }
    }
    closedir(目录);
    return 监视成功;
}

static void 追加掩码名称(char *输出, size_t 容量, const char *名称)
{
    if (!输出 || 容量 == 0 || !名称) {
        return;
    }
    size_t 长度 = strlen(输出);
    if (长度 > 0 && 长度 + 1 < 容量) {
        输出[长度++] = ',';
        输出[长度] = '\0';
    }
    if (长度 + strlen(名称) >= 容量) {
        return;
    }
    memcpy(输出 + 长度, 名称, strlen(名称) + 1);
}

static void 掩码文本(uint32_t 掩码, char *输出, size_t 容量)
{
    if (!输出 || 容量 == 0) {
        return;
    }
    输出[0] = '\0';
    if (掩码 & IN_ACCESS) 追加掩码名称(输出, 容量, "access");
    if (掩码 & IN_ATTRIB) 追加掩码名称(输出, 容量, "attrib");
    if (掩码 & IN_CREATE) 追加掩码名称(输出, 容量, "create");
    if (掩码 & IN_DELETE) 追加掩码名称(输出, 容量, "delete");
    if (掩码 & IN_MODIFY) 追加掩码名称(输出, 容量, "modify");
    if (掩码 & IN_MOVED_FROM) 追加掩码名称(输出, 容量, "moved_from");
    if (掩码 & IN_MOVED_TO) 追加掩码名称(输出, 容量, "moved_to");
    if (掩码 & IN_CLOSE_WRITE) 追加掩码名称(输出, 容量, "close_write");
    if (掩码 & IN_DELETE_SELF) 追加掩码名称(输出, 容量, "delete_self");
    if (掩码 & IN_MOVE_SELF) 追加掩码名称(输出, 容量, "move_self");
    if (掩码 & IN_IGNORED) 追加掩码名称(输出, 容量, "ignored");
    if (掩码 & IN_Q_OVERFLOW) 追加掩码名称(输出, 容量, "overflow");
}

static void 记录文件通知(观察状态 *状态, const char *路径,
                          uint32_t 掩码, int 进程, const char *会话,
                          const char *来源)
{
    if (!状态 || 状态->日志文件 < 0) {
        return;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "type", "file.event");
    yyjson_mut_obj_add_str(文档, 根, "workspace", 状态->工作区);
    if (会话 && *会话) {
        yyjson_mut_obj_add_str(文档, 根, "session", 会话);
    }
    yyjson_mut_obj_add_str(文档, 根, "source", 来源 ? 来源 : "inotify");
    yyjson_mut_obj_add_int(文档, 根, "time_ms", 当前毫秒());
    yyjson_mut_obj_add_int(文档, 根, "tid", 0);
    yyjson_mut_obj_add_int(文档, 根, "pid",
                            (int64_t)(进程 > 0 ? 进程 : getpid()));
    if (路径) {
        yyjson_mut_obj_add_str(文档, 根, "path", 路径);
    }
    char 掩码名称[256];
    掩码文本(掩码, 掩码名称, sizeof(掩码名称));
    yyjson_mut_obj_add_str(文档, 根, "event", 掩码名称);
    yyjson_mut_obj_add_bool(文档, 根, "success", true);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, 0, &长度);
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        return;
    }
    写日志文本(状态, JSON, 长度);
    free(JSON);
}

static void *监视主循环(void *用户)
{
    观察状态 *状态 = (观察状态 *)用户;
    char 缓冲[16384] __attribute__((aligned(8)));
    while (!atomic_load(&状态->停止)) {
        struct pollfd 描述 = {
            .fd = 状态->通知描述符, .events = POLLIN};
        int 结果 = poll(&描述, 1, 100);
        if (结果 < 0) {
            if (errno == EINTR) {
                continue;
            }
        }
        if (结果 == 0) {
            /* 空闲时也要走周期对账；否则 watch 失败或事件丢失永远补不上。 */
            if (状态->需要全量对账 ||
                (uint64_t)当前毫秒() - 状态->上次对账 >= 5000) {
                全量对账(状态);
            }
            continue;
        }
        ssize_t 数量 = read(状态->通知描述符, 缓冲, sizeof(缓冲));
        if (数量 <= 0) {
            continue;
        }
        for (char *位置 = 缓冲; 位置 < 缓冲 + 数量;) {
            struct inotify_event *事件 = (struct inotify_event *)位置;
            size_t 事件长 = sizeof(*事件) + 事件->len;
            if (事件->mask & IN_Q_OVERFLOW) {
                记录文件通知(状态, NULL, 事件->mask, 0, NULL,
                              "inotify");
                状态->需要全量对账 = true;
            } else {
                const char *基准 = 取监视路径(状态, 事件->wd);
                char 路径[PATH_MAX];
                路径[0] = '\0';
                if (基准) {
                    if (事件->len && 事件->name[0]) {
                        拼接路径(路径, sizeof(路径), 基准, 事件->name);
                    } else {
                        复制字符串(路径, 基准, sizeof(路径));
                    }
                }
                if (事件->mask & IN_IGNORED) {
                    移除监视(状态, 事件->wd);
                }
                if (路径[0]) {
                    if (!是代理路径(状态, 路径)) {
                        记录文件通知(状态, 路径, 事件->mask, 0, NULL,
                                      "inotify");
                    }
                    if (事件->mask & IN_ISDIR) {
                        if (事件->mask &
                            (IN_DELETE | IN_MOVED_FROM |
                             IN_DELETE_SELF | IN_MOVE_SELF)) {
                            清理目录缓存(状态, 路径);
                        }
                    } else {
                        if (!最近代理写入(状态, 路径)) {
                            if (事件->mask &
                                (IN_CLOSE_WRITE | IN_MOVED_TO)) {
                                记录文件差异(状态, 路径, false, NULL,
                                             "inotify");
                            } else if (事件->mask &
                                       (IN_DELETE | IN_MOVED_FROM)) {
                                记录文件差异(状态, 路径, true, NULL,
                                             "inotify");
                            }
                        }
                    }
                }
                if ((事件->mask & (IN_CREATE | IN_MOVED_TO)) &&
                    事件->len && (事件->mask & IN_ISDIR) &&
                    路径[0]) {
                    递归添加监视(状态, 路径, true);
                }
            }
            位置 += 事件长;
        }
        if (状态->需要全量对账 ||
            (uint64_t)当前毫秒() - 状态->上次对账 >= 5000) {
            全量对账(状态);
        }
    }
    return NULL;
}

#endif

#if defined(__linux__)
static bool 取fanotify路径(int 描述符, char *输出, size_t 容量)
{
    if (描述符 < 0 || !输出 || 容量 == 0) {
        return false;
    }
    char 链接[64];
    int 长度 = snprintf(链接, sizeof(链接), "/proc/self/fd/%d", 描述符);
    if (长度 <= 0 || (size_t)长度 >= sizeof(链接)) {
        return false;
    }
    ssize_t 读取 = readlink(链接, 输出, 容量 - 1);
    if (读取 <= 0 || (size_t)读取 >= 容量) {
        return false;
    }
    输出[读取] = '\0';
    char *尾缀 = strstr(输出, " (deleted)");
    if (尾缀) {
        *尾缀 = '\0';
    }
    return true;
}

typedef struct 进程会话查询 {
    const char *工作区;
    int 进程;
    char *输出;
    size_t 容量;
    bool 找到;
} 进程会话查询;

static int 查询进程会话回调(const ag_session_runtime_ops *操作, void *状态,
                             void *用户, ag_error *错误)
{
    进程会话查询 *查询 = (进程会话查询 *)用户;
    if (!操作 || !操作->查找进程会话 || !查询) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session runtime unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    查询->找到 = 操作->查找进程会话(状态, 查询->工作区, 查询->进程,
                                     查询->输出, 查询->容量);
    return AG_OK;
}

static bool 取进程会话(观察状态 *状态, int 进程, char *输出,
                        size_t 容量)
{
    if (!状态 || 进程 <= 0 || 进程 == (int)getpid() || !输出 ||
        容量 == 0 || !状态->管理器 || !状态->管理器->上下文) {
        return false;
    }
    进程会话查询 查询 = {
        .工作区 = 状态->工作区,
        .进程 = 进程,
        .输出 = 输出,
        .容量 = 容量,
    };
    ag_error 错误;
    清空错误(&错误);
    if (调用会话运行时(状态->管理器->上下文, 查询进程会话回调, &查询,
                        &错误) != AG_OK) {
        return false;
    }
    return 查询.找到;
}

static void 记录文件访问(观察状态 *状态, const char *路径, int 进程,
                          const char *会话, const char *来源)
{
    if (!状态 || 状态->日志文件 < 0 || !路径) {
        return;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "type", "file.access");
    yyjson_mut_obj_add_str(文档, 根, "workspace", 状态->工作区);
    if (会话 && *会话) {
        yyjson_mut_obj_add_str(文档, 根, "session", 会话);
    }
    yyjson_mut_obj_add_str(文档, 根, "source", 来源 ? 来源 : "fanotify");
    yyjson_mut_obj_add_int(文档, 根, "time_ms", 当前毫秒());
    yyjson_mut_obj_add_int(文档, 根, "pid", 进程);
    yyjson_mut_obj_add_str(文档, 根, "path", 路径);
    yyjson_mut_obj_add_bool(文档, 根, "success", true);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, 0, &长度);
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        return;
    }
    写日志文本(状态, JSON, 长度);
    free(JSON);
}

static void *fanotify主循环(void *用户) __attribute__((unused));
static void *fanotify主循环(void *用户)
{
    观察状态 *状态 = (观察状态 *)用户;
    char 缓冲[16384] __attribute__((aligned(8)));
    while (!atomic_load(&状态->停止)) {
        struct pollfd 描述 = {.fd = 状态->fanotify描述符,
                              .events = POLLIN};
        int 结果 = poll(&描述, 1, 100);
        if (结果 < 0) {
            if (errno == EINTR) {
                continue;
            }
        }
        if (结果 == 0) {
            if (状态->需要全量对账 ||
                (uint64_t)当前毫秒() - 状态->上次对账 >= 5000) {
                全量对账(状态);
            }
            continue;
        }
        ssize_t 数量 = read(状态->fanotify描述符, 缓冲, sizeof(缓冲));
        if (数量 <= 0) {
            continue;
        }
        for (struct fanotify_event_metadata *事件 =
                 (struct fanotify_event_metadata *)缓冲;
             事件 < (struct fanotify_event_metadata *)(缓冲 + 数量);
             事件 = (struct fanotify_event_metadata *)(
                 (char *)事件 + 事件->event_len)) {
            if (事件->event_len == 0 ||
                事件->event_len >
                    (size_t)(缓冲 + 数量 - (char *)事件)) {
                break;
            }
            char 路径[PATH_MAX];
            bool 有路径 = 取fanotify路径(事件->fd, 路径, sizeof(路径));
            if (事件->fd >= 0) {
                close(事件->fd);
            }
            if (!有路径 || !*路径 ||
                !路径在目录下(路径, 状态->工作区) ||
                是代理路径(状态, 路径) || 是临时文件路径(路径)) {
                continue;
            }
            char 会话[AG_SESSION_ID_MAX];
            bool 有会话 = 取进程会话(状态, 事件->pid, 会话,
                                      sizeof(会话));
            const char *来源 = 有会话 ? "fanotify" : "fanotify-external";
            if ((事件->mask & FAN_ACCESS) &&
                !(事件->mask & (FAN_CLOSE_WRITE | FAN_DELETE |
                               FAN_MOVED_FROM | FAN_MOVED_TO))) {
                if (有会话) {
                    记录文件访问(状态, 路径, 事件->pid, 会话, 来源);
                }
                continue;
            }
            if (事件->pid == (int)getpid()) {
                /* fs 工具本身在 trace 回调里用当前会话发精确事件。 */
                continue;
            }
            if (事件->mask & FAN_CLOSE_WRITE) {
                记录文件差异(状态, 路径, false,
                            有会话 ? 会话 : NULL, 来源);
            } else if (事件->mask & (FAN_DELETE | FAN_MOVED_FROM)) {
                记录文件差异(状态, 路径, true,
                            有会话 ? 会话 : NULL, 来源);
            } else if (事件->mask & FAN_MOVED_TO) {
                记录文件差异(状态, 路径, false,
                            有会话 ? 会话 : NULL, 来源);
            }
        }
        if (状态->需要全量对账 ||
            (uint64_t)当前毫秒() - 状态->上次对账 >= 5000) {
            全量对账(状态);
        }
    }
    return NULL;
}

static bool 启动fanotify(观察状态 *状态)
{
#if defined(__ANDROID__)
    (void)状态;
    return false;
#else
    if (!状态) {
        return false;
    }
#if defined(SYS_fanotify_init) && defined(SYS_fanotify_mark)
    int 描述符 = (int)syscall(SYS_fanotify_init,
                              FAN_CLASS_NOTIF | FAN_CLOEXEC | FAN_NONBLOCK,
                              O_RDONLY | O_LARGEFILE | O_CLOEXEC);
#else
    int 描述符 = -1;
#endif
    if (描述符 < 0) {
        return false;
    }
    uint64_t 掩码 = FAN_ACCESS | FAN_CREATE | FAN_DELETE | FAN_MODIFY |
                    FAN_CLOSE_WRITE | FAN_MOVED_FROM | FAN_MOVED_TO;
#if defined(SYS_fanotify_mark)
    int 标记结果 = (int)syscall(SYS_fanotify_mark, 描述符,
                                FAN_MARK_ADD | FAN_MARK_MOUNT, 掩码,
                                AT_FDCWD, 状态->工作区);
#else
    int 标记结果 = -1;
#endif
    if (标记结果 != 0) {
        close(描述符);
        return false;
    }
    状态->fanotify描述符 = 描述符;
    状态->使用fanotify = true;
    状态->通知描述符 = -1;
    递归添加监视(状态, 状态->工作区, false);
    状态->上次对账 = (uint64_t)当前毫秒();
    if (pthread_create(&状态->fanotify线程, NULL, fanotify主循环,
                       状态) != 0) {
        close(描述符);
        状态->fanotify描述符 = -1;
        状态->使用fanotify = false;
        return false;
    }
    状态->fanotify线程已启动 = true;
    return true;
#endif
}
#endif

static void 观察状态清理(观察状态 *状态)
{
    if (!状态) {
        return;
    }
    atomic_store(&状态->停止, true);
    if (状态->线程已启动) {
        pthread_join(状态->监视线程, NULL);
        状态->线程已启动 = false;
    }
#if defined(__linux__)
    if (状态->fanotify线程已启动) {
        pthread_join(状态->fanotify线程, NULL);
        状态->fanotify线程已启动 = false;
    }
    if (状态->通知描述符 >= 0) {
        close(状态->通知描述符);
        状态->通知描述符 = -1;
    }
    if (状态->fanotify描述符 >= 0) {
        close(状态->fanotify描述符);
        状态->fanotify描述符 = -1;
    }
    for (size_t 索引 = 0; 索引 < 状态->监视数量; 索引++) {
        free(状态->监视列表[索引].路径);
    }
    free(状态->监视列表);
#endif
    if (状态->日志文件 >= 0) {
        close(状态->日志文件);
        状态->日志文件 = -1;
    }
    free(状态->最近写入路径);
    for (size_t 索引 = 0; 索引 < 状态->缓存数量; 索引++) {
        free(状态->缓存[索引].路径);
        free(状态->缓存[索引].内容);
    }
    free(状态->缓存);
    if (状态->缓存锁已就绪) {
        pthread_mutex_destroy(&状态->缓存锁);
    }
    if (状态->写入锁已就绪) {
        pthread_mutex_destroy(&状态->写入锁);
    }
    if (状态->日志锁已就绪) {
        pthread_mutex_destroy(&状态->日志锁);
    }
    free(状态);
}

static void 观察管理器清理(void *用户)
{
    观察管理器 *管理器 = (观察管理器 *)用户;
    if (!管理器) {
        return;
    }
    观察状态 *状态 = 管理器->列表;
    while (状态) {
        观察状态 *下一个 = 状态->下一个;
        状态->下一个 = NULL;
        观察状态清理(状态);
        状态 = 下一个;
    }
    pthread_mutex_destroy(&管理器->锁);
    free(管理器);
}

static 观察状态 *查找观察状态锁定(观察管理器 *管理器,
                                   const char *工作区)
{
    for (观察状态 *状态 = 管理器->列表; 状态; 状态 = 状态->下一个) {
        if (strcmp(状态->工作区, 工作区) == 0) {
            return 状态;
        }
    }
    return NULL;
}

static void 生成观察标识(char *输出, size_t 容量, const char *工作区)
{
    uint64_t 哈希 = 1469598103934665603ULL;
    for (const unsigned char *指针 = (const unsigned char *)工作区;
         指针 && *指针; 指针++) {
        哈希 ^= *指针;
        哈希 *= 1099511628211ULL;
    }
    snprintf(输出, 容量, "observe.trace.%016llx",
             (unsigned long long)哈希);
}

static 观察状态 *创建观察状态(观察管理器 *管理器, const char *工作区,
                               ag_error *错误)
{
    if (!管理器 || !工作区 || !*工作区) {
        设置错误(错误, AG_ERR_INVALID, "invalid observability workspace");
        return NULL;
    }
    观察状态 *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    状态->管理器 = 管理器;
    状态->日志文件 = -1;
#if defined(__linux__)
    状态->通知描述符 = -1;
    状态->fanotify描述符 = -1;
#endif
    atomic_init(&状态->停止, false);
    char 真实[PATH_MAX];
    const char *规范化 = realpath(工作区, 真实) ? 真实 : 工作区;
    复制字符串(状态->工作区, 规范化, sizeof(状态->工作区));
    生成观察标识(状态->观察标识, sizeof(状态->观察标识),
                  状态->工作区);
    if (!拼接路径(状态->日志目录, sizeof(状态->日志目录),
                  状态->工作区, ".agent/observability") ||
        !拼接路径(状态->日志路径, sizeof(状态->日志路径),
                  状态->日志目录, "events.jsonl")) {
        观察状态清理(状态);
        设置错误(错误, AG_ERR_INVALID, "invalid observability path");
        return NULL;
    }
    ag_error 目录错误;
    清空错误(&目录错误);
    if (!创建目录(状态->日志目录, &目录错误)) {
        观察状态清理(状态);
        设置错误(错误, AG_ERR_IO, "observability dir: %s",
                 目录错误.消息);
        return NULL;
    }
    状态->日志文件 = open(状态->日志路径,
                          O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC,
                          0600);
    if (状态->日志文件 < 0) {
        int 保存错误 = errno;
        char 路径[PATH_MAX];
        复制字符串(路径, 状态->日志路径, sizeof(路径));
        观察状态清理(状态);
        设置错误(错误, AG_ERR_IO, "open %s: %s", 路径,
                 strerror(保存错误));
        return NULL;
    }
    off_t 日志大小 = lseek(状态->日志文件, 0, SEEK_END);
    状态->日志大小 = 日志大小 > 0 ? 日志大小 : 0;
    if (pthread_mutex_init(&状态->日志锁, NULL) != 0) {
        观察状态清理(状态);
        设置错误(错误, AG_ERR_NOMEM, "mutex init failed");
        return NULL;
    }
    状态->日志锁已就绪 = true;
    if (pthread_mutex_init(&状态->写入锁, NULL) != 0) {
        观察状态清理(状态);
        设置错误(错误, AG_ERR_NOMEM, "mutex init failed");
        return NULL;
    }
    状态->写入锁已就绪 = true;
    pthread_mutexattr_t 属性;
    if (pthread_mutexattr_init(&属性) != 0 ||
        pthread_mutexattr_settype(&属性, PTHREAD_MUTEX_RECURSIVE) != 0 ||
        pthread_mutex_init(&状态->缓存锁, &属性) != 0) {
        pthread_mutexattr_destroy(&属性);
        观察状态清理(状态);
        设置错误(错误, AG_ERR_NOMEM, "mutex init failed");
        return NULL;
    }
    pthread_mutexattr_destroy(&属性);
    状态->缓存锁已就绪 = true;
    if (添加上下文观察器(管理器->上下文, 状态->观察标识, 跟踪回调,
                          状态, 错误) != AG_OK) {
        观察状态清理(状态);
        return NULL;
    }
#if defined(__linux__)
    if (!启动fanotify(状态)) {
        状态->通知描述符 = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (状态->通知描述符 >= 0) {
            递归添加监视(状态, 状态->工作区, false);
            状态->上次对账 = (uint64_t)当前毫秒();
            if (pthread_create(&状态->监视线程, NULL, 监视主循环,
                               状态) == 0) {
                状态->线程已启动 = true;
            }
        } else {
            写日志(AG_LOG_WARN,
                   "observe: fanotify unavailable and inotify failed for %s",
                   状态->工作区);
        }
    }
#endif
    状态->下一个 = 管理器->列表;
    管理器->列表 = 状态;
    return 状态;
}

static 观察状态 *确保观察状态(观察管理器 *管理器, const char *工作区,
                               ag_error *错误)
{
    if (!管理器 || !工作区 || !*工作区) {
        设置错误(错误, AG_ERR_INVALID, "invalid observability workspace");
        return NULL;
    }
    char 真实[PATH_MAX];
    const char *规范化 = realpath(工作区, 真实) ? 真实 : 工作区;
    pthread_mutex_lock(&管理器->锁);
    观察状态 *状态 = 查找观察状态锁定(管理器, 规范化);
    if (!状态) {
        状态 = 创建观察状态(管理器, 规范化, 错误);
    }
    pthread_mutex_unlock(&管理器->锁);
    return 状态;
}

static bool 会话开始钩子(void *用户, const char *事件, void *载荷,
                         ag_error *错误)
{
    (void)事件;
    观察管理器 *管理器 = (观察管理器 *)用户;
    const ag_runtime_session_event *会话 =
        (const ag_runtime_session_event *)载荷;
    if (!管理器 || !会话 || !会话->工作区) {
        return true;
    }
    ag_error 本地错误;
    清空错误(&本地错误);
    if (!确保观察状态(管理器, 会话->工作区, &本地错误)) {
        写日志(AG_LOG_WARN, "observe workspace %s: %s", 会话->工作区,
               本地错误.消息[0] ? 本地错误.消息 : "unavailable");
    }
    (void)错误;
    return true;
}

static int 观察插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    (void)配置JSON;
    if (!上下文) {
        设置错误(错误, AG_ERR_INVALID, "missing plugin context");
        return AG_ERR_INVALID;
    }
    观察管理器 *管理器 = 分配清零内存(1, sizeof(*管理器));
    if (!管理器) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    管理器->上下文 = 上下文;
    if (pthread_mutex_init(&管理器->锁, NULL) != 0) {
        free(管理器);
        设置错误(错误, AG_ERR_IO, "cannot initialize observability lock");
        return AG_ERR_IO;
    }
    int 结果码 = 添加上下文清理(上下文, 观察管理器清理, 管理器, 错误);
    if (结果码 != AG_OK) {
        观察管理器清理(管理器);
        return 结果码;
    }
    结果码 = 添加上下文钩子(上下文, AG_RUNTIME_SESSION_START_EVENT,
                            会话开始钩子, 管理器, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    const char *工作区 = 内置工作区(管理器->上下文);
    if (!工作区 || !*工作区) {
        设置错误(错误, AG_ERR_INVALID, "observability requires workspace");
        return AG_ERR_INVALID;
    }
    if (!确保观察状态(管理器, 工作区, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    return AG_OK;
}

static const char *const 观察可选依赖[] = {
    "session.runtime", NULL,
};

const ag_plugin_v2 ag_plugin_observe = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "observe",
    .名称 = "Observability",
    .版本 = "1.0.0",
    .描述 = "File API trace, workspace inotify events, and child process "
            "stdout/stderr journal.",
    .订阅跟踪 = true,
    .依赖 = 工作区依赖,
    .可选依赖 = 观察可选依赖,
    .应用 = 观察插件应用,
};
