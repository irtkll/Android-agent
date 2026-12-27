/* 检查点插件：回合自动快照、工具日志、回滚、工作区差异与命名分支。 */
#include "agent/kernel.h"

#include "插件宿主/util.h"
#include "agent/checkpoint.h"
#include "agent/runtime.h"
#include "agent/workspace.h"
#include "diff.h"
#include "ptrvec.h"
#include "yyjson.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#define AG_CKPT_NAME_MAX 128
#define AG_CKPT_NAME_BUFFER (AG_CKPT_NAME_MAX + 32)
#define AG_CKPT_TIME_MAX 80
#define AG_CKPT_META_MAX (1024u * 1024u)
#define AG_CKPT_INDEX_MAX (16u * 1024u * 1024u)
#define AG_CKPT_SESSION_MAX (64u * 1024u * 1024u)
#define AG_CKPT_ARG_SUMMARY 4096u
#define AG_CKPT_RESULT_SUMMARY 2048u
#define AG_CKPT_COPY_BLOCK 65536u
/* 自动快照在每轮模型请求前同步执行；限制文件数和总字节，避免大工作区
 * 把“正在思考”拖成几分钟。超限的自动快照会失败并跳过，不影响回合。 */
#define AG_CKPT_FILE_MAX (8u * 1024u * 1024u)
#define AG_CKPT_TOTAL_MAX (64u * 1024u * 1024u)
#define AG_CKPT_FILES_MAX 10000u
/* 自动检查点每个用户回合一个；手机上工作区可能几十 MB，必须保留上限，
 * 否则几十条消息就能堆出数 GB。手动检查点/分支不受影响。 */
#define AG_CKPT_AUTO_KEEP 20u

static const char 代理目录名[] = ".agent";
static const char 检查点目录名[] = "checkpoints";
static const char 分支目录名[] = "branches";
static const char 会话文件名[] = "session.jsonl";
static const char 跳过清单文件名[] = "skipped.txt";
static const char 日志文件名[] = "journal.jsonl";
static const char 索引文件名[] = "index.jsonl";
static const char 快照子目录名[] = "files";
static const char 元数据文件名[] = "meta.json";

typedef struct 检查点状态 {
    ag_context 上下文;
    ag_agent_domain *域;
    char *工作区;
    char *代理目录;
    char *检查点目录;
    char *分支目录;
    char *日志路径;
    char *索引路径;
    char *会话路径;
    char 会话标识[AG_SESSION_ID_MAX];
    pthread_mutex_t 锁;
    bool 锁已就绪;
    uint64_t 工作区指纹;
    bool 有工作区指纹;
    struct 检查点状态 *下一个;
} 检查点状态;

typedef struct 元数据 {
    char 标识[AG_CKPT_NAME_BUFFER];
    char 类型[16];
    char 创建时间[AG_CKPT_TIME_MAX];
    char 会话标识[AG_SESSION_ID_MAX];
    long long 文件数;
    long long 轮次数;
    bool 有轮次;
    bool 有会话;
} 元数据;

typedef struct 文本列表 {
    char **项目;
    size_t 长度;
    size_t 容量;
} 文本列表;

static pthread_mutex_t 全局状态锁 = PTHREAD_MUTEX_INITIALIZER;
static 检查点状态 *全局状态列表 = NULL;
static ag_context 检查点上下文;

static 检查点状态 *创建状态(ag_context 上下文, const char *工作区,
                            ag_error *错误);
static bool 刷新工作区(检查点状态 *状态, ag_error *错误);

/* ---------- 名称与路径 ---------- */

static bool 字符允许(char 字符)
{
    return (字符 >= 'a' && 字符 <= 'z') ||
           (字符 >= 'A' && 字符 <= 'Z') ||
           (字符 >= '0' && 字符 <= '9') ||
           字符 == '-' || 字符 == '_';
}

static bool 是安全名称(const char *名称)
{
    if (!名称 || !*名称) {
        return false;
    }
    size_t 长度 = strlen(名称);
    if (长度 >= AG_CKPT_NAME_MAX) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < 长度; 索引++) {
        if (!字符允许(名称[索引])) {
            return false;
        }
    }
    return true;
}

static bool 含路径穿越(const char *名称)
{
    if (!名称) {
        return true;
    }
    if (strstr(名称, "..")) {
        return true;
    }
    for (size_t 索引 = 0; 名称[索引]; 索引++) {
        if (名称[索引] == '/' || 名称[索引] == '\\') {
            return true;
        }
    }
    return false;
}

/* 清洗为 [A-Za-z0-9_-]；显式传入的名称若含路径分量，直接拒绝。 */
static bool 清洗名称(const char *来源, char *输出, size_t 容量, ag_error *错误)
{
    if (!来源 || !*来源) {
        设置错误(错误, AG_ERR_INVALID, "missing name");
        return false;
    }
    if (含路径穿越(来源)) {
        设置错误(错误, AG_ERR_PERMISSION, "name contains a path component");
        return false;
    }
    if (容量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid name buffer");
        return false;
    }
    size_t 写入 = 0;
    for (size_t 索引 = 0; 来源[索引]; 索引++) {
        if (!字符允许(来源[索引])) {
            continue;
        }
        if (写入 + 1 < 容量) {
            输出[写入++] = 来源[索引];
        }
    }
    输出[写入] = '\0';
    if (写入 == 0) {
        设置错误(错误, AG_ERR_INVALID, "name is empty after sanitizing");
        return false;
    }
    return true;
}

static bool 路径在根内(const char *根, const char *路径)
{
    if (!根 || !路径) {
        return false;
    }
    size_t 长度 = strlen(根);
    if (长度 == 0) {
        return false;
    }
    if (长度 == 1 && 根[0] == '/') {
        return 路径[0] == '/';
    }
    if (strncmp(根, 路径, 长度) != 0) {
        return false;
    }
    return 路径[长度] == '\0' || 路径[长度] == '/';
}

static bool 拼接安全路径(char *输出, size_t 容量, const char *根,
                          const char *子项, ag_error *错误)
{
    if (!拼接路径(输出, 容量, 根, 子项)) {
        设置错误(错误, AG_ERR_INVALID, "path too long");
        return false;
    }
    if (!路径在根内(根, 输出)) {
        设置错误(错误, AG_ERR_PERMISSION, "path escapes workspace");
        return false;
    }
    return true;
}

static bool 链接存在(const char *路径)
{
    struct stat 状态;
    return 路径 && lstat(路径, &状态) == 0;
}

static bool 无符号链接目录(const char *路径, ag_error *错误)
{
    struct stat 状态;
    if (!路径 || lstat(路径, &状态) != 0) {
        设置错误(错误, AG_ERR_IO, "lstat %s: %s", 路径 ? 路径 : "(null)",
                 strerror(errno));
        return false;
    }
    if (!S_ISDIR(状态.st_mode)) {
        设置错误(错误, AG_ERR_INVALID, "%s is not a directory", 路径);
        return false;
    }
    return true;
}

static void 生成时间戳(char *输出, size_t 容量)
{
    time_t 当前 = time(NULL);
    struct tm 时间结构;
    if (!输出 || 容量 == 0) {
        return;
    }
    if (!localtime_r(&当前, &时间结构) ||
        strftime(输出, 容量, "%Y%m%d%H%M%S", &时间结构) == 0) {
        复制字符串(输出, "00000000000000", 容量);
    }
}

/* ---------- 文件与目录 ---------- */

static void 删除树静默(const char *路径);

static bool 删除树(const char *路径, ag_error *错误)
{
    struct stat 状态;
    if (!路径) {
        return true;
    }
    if (lstat(路径, &状态) != 0) {
        if (errno == ENOENT) {
            return true;
        }
        设置错误(错误, AG_ERR_IO, "lstat %s: %s", 路径, strerror(errno));
        return false;
    }
    if (!S_ISDIR(状态.st_mode)) {
        if (unlink(路径) != 0 && errno != ENOENT) {
            设置错误(错误, AG_ERR_IO, "unlink %s: %s", 路径, strerror(errno));
            return false;
        }
        return true;
    }
    DIR *目录 = opendir(路径);
    if (!目录) {
        设置错误(错误, AG_ERR_IO, "opendir %s: %s", 路径, strerror(errno));
        return false;
    }
    bool 成功 = true;
    for (;;) {
        errno = 0;
        struct dirent *项 = readdir(目录);
        if (!项) {
            if (errno != 0) {
                设置错误(错误, AG_ERR_IO, "readdir %s: %s", 路径,
                         strerror(errno));
                成功 = false;
            }
            break;
        }
        if (strcmp(项->d_name, ".") == 0 || strcmp(项->d_name, "..") == 0) {
            continue;
        }
        char 子路径[PATH_MAX];
        if (!拼接路径(子路径, sizeof(子路径), 路径, 项->d_name)) {
            设置错误(错误, AG_ERR_INVALID, "path too long");
            成功 = false;
            break;
        }
        if (!删除树(子路径, 错误)) {
            成功 = false;
            break;
        }
    }
    closedir(目录);
    if (!成功) {
        return false;
    }
    if (rmdir(路径) != 0) {
        设置错误(错误, AG_ERR_IO, "rmdir %s: %s", 路径, strerror(errno));
        return false;
    }
    return true;
}

static void 删除树静默(const char *路径)
{
    ag_error 忽略;
    清空错误(&忽略);
    删除树(路径, &忽略);
}

static bool 复制文件内容(const char *源, const char *目标, mode_t 模式,
                          ag_error *错误)
{
    if (!源 || !目标 || strcmp(源, 目标) == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid file copy");
        return false;
    }
    int 源描述符 = open(源, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (源描述符 < 0) {
        设置错误(错误, AG_ERR_IO, "open %s: %s", 源, strerror(errno));
        return false;
    }
    mode_t 权限 = (mode_t)(模式 & 0777);
    if (权限 == 0) {
        权限 = 0644;
    }
    int 目标描述符 = open(目标, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC |
                                   O_NOFOLLOW, 权限);
    if (目标描述符 < 0) {
        设置错误(错误, AG_ERR_IO, "open %s: %s", 目标, strerror(errno));
        close(源描述符);
        return false;
    }
    (void)fchmod(目标描述符, 权限);
    char 块[AG_CKPT_COPY_BLOCK];
    bool 成功 = true;
    for (;;) {
        ssize_t 数量 = read(源描述符, 块, sizeof(块));
        if (数量 < 0) {
            if (errno == EINTR) {
                continue;
            }
            设置错误(错误, AG_ERR_IO, "read %s: %s", 源, strerror(errno));
            成功 = false;
            break;
        }
        if (数量 == 0) {
            break;
        }
        size_t 已写 = 0;
        while (已写 < (size_t)数量) {
            ssize_t 写入 = write(目标描述符, 块 + 已写,
                                 (size_t)数量 - 已写);
            if (写入 < 0) {
                if (errno == EINTR) {
                    continue;
                }
                设置错误(错误, AG_ERR_IO, "write %s: %s", 目标,
                         strerror(errno));
                成功 = false;
                break;
            }
            已写 += (size_t)写入;
        }
        if (!成功) {
            break;
        }
    }
    if (close(目标描述符) != 0 && 成功) {
        设置错误(错误, AG_ERR_IO, "close %s: %s", 目标, strerror(errno));
        成功 = false;
    }
    close(源描述符);
    if (!成功) {
        unlink(目标);
    }
    return 成功;
}

typedef struct 复制统计 {
    size_t 文件数;
    size_t 字节数;
    bool 限制;
} 复制统计;

static bool 跳过快照目录(const char *名称)
{
    static const char *const 列表[] = {
        ".git",       "node_modules", ".gradle",   ".cache",
        "__pycache__", ".venv",       "venv",      "Pods",
        "DerivedData", "build",      "dist",      ".toolchains",
        "target",     "out",         ".next",     ".turbo",
    };
    for (size_t 索引 = 0; 索引 < AG_ARRAY_LEN(列表); 索引++) {
        if (strcmp(名称, 列表[索引]) == 0) {
            return true;
        }
    }
    /* build-模块化 / build-asan / cmake-build-* 这类并行构建目录。 */
    if (strncmp(名称, "build-", 6) == 0 ||
        strncmp(名称, "cmake-build-", 12) == 0) {
        return true;
    }
    return false;
}

/* 记录快照刻意跳过的目录和大文件；回滚时保留它们，避免把没进快照的
 * 数据一起删掉。符号链接不记录：回滚会删除链接本身，防止把外部目标
 * 带进工作区。 */
static void 追加跳过路径(ag_buf *跳过清单, const char *源允许根,
                         const char *源路径)
{
    if (!跳过清单 || !源允许根 || !源路径) {
        return;
    }
    const char *相对 = 源路径;
    size_t 根长度 = strlen(源允许根);
    if (strncmp(源路径, 源允许根, 根长度) == 0 &&
        (源路径[根长度] == '/' || 源路径[根长度] == '\0')) {
        相对 = 源路径 + 根长度;
        while (*相对 == '/') {
            相对++;
        }
        if (!*相对) {
            相对 = ".";
        }
    }
    缓冲追加格式(跳过清单, "%s\n", 相对);
}

static bool 复制目录树递归(const char *源允许根, const char *目标允许根,
                            const char *源目录, const char *目标目录,
                            int 深度, bool 跳过代理目录, 复制统计 *统计,
                            ag_buf *跳过清单, ag_error *错误)
{
    DIR *目录 = opendir(源目录);
    if (!目录) {
        设置错误(错误, AG_ERR_IO, "opendir %s: %s", 源目录, strerror(errno));
        return false;
    }
    bool 成功 = true;
    for (;;) {
        errno = 0;
        struct dirent *项 = readdir(目录);
        if (!项) {
            if (errno != 0) {
                设置错误(错误, AG_ERR_IO, "readdir %s: %s", 源目录,
                         strerror(errno));
                成功 = false;
            }
            break;
        }
        if (strcmp(项->d_name, ".") == 0 || strcmp(项->d_name, "..") == 0) {
            continue;
        }
        if (深度 == 0 && 跳过代理目录 &&
            strcmp(项->d_name, 代理目录名) == 0) {
            continue;
        }
        char 源路径[PATH_MAX];
        char 目标路径[PATH_MAX];
        if (!拼接路径(源路径, sizeof(源路径), 源目录, 项->d_name) ||
            !拼接路径(目标路径, sizeof(目标路径), 目标目录, 项->d_name) ||
            !路径在根内(源允许根, 源路径) ||
            !路径在根内(目标允许根, 目标路径)) {
            设置错误(错误, AG_ERR_PERMISSION, "path escapes root: %s",
                     项->d_name);
            成功 = false;
            break;
        }
        struct stat 状态;
        if (lstat(源路径, &状态) != 0) {
            设置错误(错误, AG_ERR_IO, "lstat %s: %s", 源路径,
                     strerror(errno));
            成功 = false;
            break;
        }
        if (S_ISDIR(状态.st_mode)) {
            if (统计 && 统计->限制 &&
                跳过快照目录(项->d_name)) {
                追加跳过路径(跳过清单, 源允许根, 源路径);
                continue;
            }
            if (!创建目录(目标路径, 错误)) {
                成功 = false;
                break;
            }
            if (!复制目录树递归(源允许根, 目标允许根, 源路径, 目标路径,
                                深度 + 1, false, 统计, 跳过清单, 错误)) {
                成功 = false;
                break;
            }
            /* 目录权限在子项复制完成后再收紧，避免 0500/0000 目录中断复制。 */
            (void)chmod(目标路径, (mode_t)(状态.st_mode & 0777));
        } else if (S_ISREG(状态.st_mode)) {
            if (统计 && 统计->限制) {
                if (状态.st_size > (off_t)AG_CKPT_FILE_MAX) {
                    追加跳过路径(跳过清单, 源允许根, 源路径);
                    continue;
                }
                if (统计->文件数 >= AG_CKPT_FILES_MAX ||
                    统计->字节数 + (size_t)状态.st_size >
                        AG_CKPT_TOTAL_MAX) {
                    设置错误(错误, AG_ERR_LIMIT,
                             "workspace snapshot exceeds limit (%u files / "
                             "%u MiB); reduce the workspace size or exclude "
                             "large build directories",
                             AG_CKPT_FILES_MAX,
                             AG_CKPT_TOTAL_MAX / (1024u * 1024u));
                    closedir(目录);
                    return false;
                }
            }
            if (!复制文件内容(源路径, 目标路径, 状态.st_mode, 错误)) {
                成功 = false;
                break;
            }
            if (统计) {
                统计->文件数++;
                统计->字节数 += (size_t)状态.st_size;
            }
        }
        /* 符号链接、设备、FIFO、套接字一律跳过。 */
    }
    closedir(目录);
    return 成功;
}

/* 回滚时保留快照里记录为“跳过”的目录和大文件；其余未被快照覆盖的内容
 * （回滚后新增的文件、符号链接等）删除，保证回滚语义。 */

static bool 清单包含(ag_ptrvec *清单, const char *相对)
{
    if (!清单 || !相对) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < 清单->长度; 索引++) {
        const char *项 = (const char *)清单->项目[索引];
        if (项 && strcmp(项, 相对) == 0) {
            return true;
        }
    }
    return false;
}

static void 释放跳过清单(ag_ptrvec *清单)
{
    if (!清单) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 清单->长度; 索引++) {
        free(清单->项目[索引]);
    }
    释放指针向量(清单);
}

static bool 清理目录保留清单(const char *当前路径, const char *相对前缀,
                              ag_ptrvec *清单, bool 顶层,
                              ag_error *错误)
{
    DIR *目录 = opendir(当前路径);
    if (!目录) {
        设置错误(错误, AG_ERR_IO, "opendir %s: %s", 当前路径,
                 strerror(errno));
        return false;
    }
    bool 成功 = true;
    for (;;) {
        errno = 0;
        struct dirent *项 = readdir(目录);
        if (!项) {
            if (errno != 0) {
                设置错误(错误, AG_ERR_IO, "readdir %s: %s", 当前路径,
                         strerror(errno));
                成功 = false;
            }
            break;
        }
        if (strcmp(项->d_name, ".") == 0 ||
            strcmp(项->d_name, "..") == 0) {
            continue;
        }
        if (顶层 && strcmp(项->d_name, 代理目录名) == 0) {
            continue;
        }
        char 相对[PATH_MAX];
        int 长度 = 相对前缀 && *相对前缀
                       ? snprintf(相对, sizeof(相对), "%s/%s",
                                  相对前缀, 项->d_name)
                       : snprintf(相对, sizeof(相对), "%s", 项->d_name);
        if (长度 <= 0 || (size_t)长度 >= sizeof(相对)) {
            设置错误(错误, AG_ERR_INVALID, "path too long");
            成功 = false;
            break;
        }
        if (清单包含(清单, 相对)) {
            continue;
        }
        char 子路径[PATH_MAX];
        if (!拼接安全路径(子路径, sizeof(子路径), 当前路径,
                          项->d_name, 错误)) {
            成功 = false;
            break;
        }
        struct stat 信息;
        if (lstat(子路径, &信息) != 0) {
            if (errno == ENOENT) {
                continue;
            }
            设置错误(错误, AG_ERR_IO, "lstat %s: %s", 子路径,
                     strerror(errno));
            成功 = false;
            break;
        }
        if (S_ISDIR(信息.st_mode)) {
            if (!清理目录保留清单(子路径, 相对, 清单, false, 错误)) {
                成功 = false;
                break;
            }
            if (rmdir(子路径) != 0 && errno != ENOTEMPTY &&
                errno != EEXIST) {
                设置错误(错误, AG_ERR_IO, "rmdir %s: %s", 子路径,
                         strerror(errno));
                成功 = false;
                break;
            }
        } else if (unlink(子路径) != 0 && errno != ENOENT) {
            设置错误(错误, AG_ERR_IO, "unlink %s: %s", 子路径,
                     strerror(errno));
            成功 = false;
            break;
        }
    }
    closedir(目录);
    return 成功;
}

static bool 清理工作区保留清单(检查点状态 *状态, ag_ptrvec *清单,
                                ag_error *错误)
{
    if (!状态->工作区 || strlen(状态->工作区) <= 1) {
        设置错误(错误, AG_ERR_PERMISSION,
                 "refusing to clear workspace root");
        return false;
    }
    return 清理目录保留清单(状态->工作区, "", 清单, true, 错误);
}

static bool 读取跳过清单(const char *快照根, ag_ptrvec *清单,
                          ag_error *错误)
{
    初始化指针向量(清单);
    char 路径[PATH_MAX];
    if (!拼接路径(路径, sizeof(路径), 快照根, 跳过清单文件名)) {
        设置错误(错误, AG_ERR_INVALID, "path too long");
        return false;
    }
    if (!文件存在(路径)) {
        return true;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 读取错误;
    清空错误(&读取错误);
    if (!文件读取(路径, &数据, 16 * 1024 * 1024, &读取错误)) {
        设置错误(错误, 读取错误.代码 ? 读取错误.代码 : AG_ERR_IO, "%s",
                 读取错误.消息[0] ? 读取错误.消息
                                  : "cannot read snapshot skip list");
        释放缓冲(&数据);
        return false;
    }
    size_t 位置 = 0;
    while (位置 < 数据.长度) {
        const char *行 = 数据.数据 + 位置;
        const char *换行 = memchr(行, '\n', 数据.长度 - 位置);
        size_t 行长 = 换行 ? (size_t)(换行 - 行) : 数据.长度 - 位置;
        if (行长 > 0) {
            char *副本 = 分配内存(行长 + 1);
            if (!副本) {
                释放缓冲(&数据);
                释放跳过清单(清单);
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                return false;
            }
            memcpy(副本, 行, 行长);
            副本[行长] = '\0';
            if (!压入指针向量(清单, 副本)) {
                free(副本);
                释放缓冲(&数据);
                释放跳过清单(清单);
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                return false;
            }
        }
        if (!换行) {
            break;
        }
        位置 += 行长 + 1;
    }
    释放缓冲(&数据);
    return true;
}

static ssize_t 读取完整块(int 描述符, void *缓冲, size_t 容量, bool *失败)
{
    size_t 总数 = 0;
    while (总数 < 容量) {
        ssize_t 数量 = read(描述符, (char *)缓冲 + 总数, 容量 - 总数);
        if (数量 < 0) {
            if (errno == EINTR) {
                continue;
            }
            *失败 = true;
            return -1;
        }
        if (数量 == 0) {
            break;
        }
        总数 += (size_t)数量;
    }
    return (ssize_t)总数;
}

static bool 文件内容相同(const char *左, const char *右, bool *相同,
                          ag_error *错误)
{
    *相同 = false;
    struct stat 左状态;
    struct stat 右状态;
    if (lstat(左, &左状态) != 0) {
        设置错误(错误, AG_ERR_IO, "lstat %s: %s", 左, strerror(errno));
        return false;
    }
    if (lstat(右, &右状态) != 0) {
        设置错误(错误, AG_ERR_IO, "lstat %s: %s", 右, strerror(errno));
        return false;
    }
    if (!S_ISREG(左状态.st_mode) || !S_ISREG(右状态.st_mode)) {
        return true;
    }
    if (左状态.st_size != 右状态.st_size) {
        return true;
    }
    if (左状态.st_size == 0) {
        *相同 = true;
        return true;
    }
    int 左描述符 = open(左, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (左描述符 < 0) {
        设置错误(错误, AG_ERR_IO, "open %s: %s", 左, strerror(errno));
        return false;
    }
    int 右描述符 = open(右, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (右描述符 < 0) {
        设置错误(错误, AG_ERR_IO, "open %s: %s", 右, strerror(errno));
        close(左描述符);
        return false;
    }
    char 左块[AG_CKPT_COPY_BLOCK];
    char 右块[AG_CKPT_COPY_BLOCK];
    bool 失败 = false;
    for (;;) {
        ssize_t 左读 = 读取完整块(左描述符, 左块, sizeof(左块), &失败);
        ssize_t 右读 = 读取完整块(右描述符, 右块, sizeof(右块), &失败);
        if (失败) {
            break;
        }
        if (左读 != 右读) {
            break;
        }
        if (左读 == 0) {
            *相同 = true;
            break;
        }
        if (memcmp(左块, 右块, (size_t)左读) != 0) {
            break;
        }
    }
    close(左描述符);
    close(右描述符);
    if (失败) {
        设置错误(错误, AG_ERR_IO, "read failed while comparing %s", 左);
        return false;
    }
    return true;
}

/* ---------- 文本列表 ---------- */

static void 初始化文本列表(文本列表 *列表)
{
    列表->项目 = NULL;
    列表->长度 = 0;
    列表->容量 = 0;
}

static void 释放文本列表(文本列表 *列表)
{
    if (!列表) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 列表->长度; 索引++) {
        free(列表->项目[索引]);
    }
    free(列表->项目);
    列表->项目 = NULL;
    列表->长度 = 0;
    列表->容量 = 0;
}

static bool 添加文本(文本列表 *列表, const char *文本)
{
    if (列表->长度 == 列表->容量) {
        size_t 容量 = 列表->容量 ? 列表->容量 * 2 : 16;
        char **项目 = 重新分配内存(列表->项目, 容量 * sizeof(*项目));
        if (!项目) {
            return false;
        }
        列表->项目 = 项目;
        列表->容量 = 容量;
    }
    char *副本 = 复制文本(文本);
    if (!副本) {
        return false;
    }
    列表->项目[列表->长度++] = 副本;
    return true;
}

static int 比较文本指针(const void *左, const void *右)
{
    const char *左文本 = *(const char *const *)左;
    const char *右文本 = *(const char *const *)右;
    return strcmp(左文本, 右文本);
}

static void 排序文本列表(文本列表 *列表)
{
    if (列表->长度 > 1) {
        qsort(列表->项目, 列表->长度, sizeof(*列表->项目), 比较文本指针);
    }
}

static bool 收集文件递归(const char *允许根, const char *相对目录, int 深度,
                          bool 跳过代理目录, 文本列表 *列表,
                          ag_error *错误)
{
    char 目录路径[PATH_MAX];
    if (!拼接安全路径(目录路径, sizeof(目录路径), 允许根, 相对目录, 错误)) {
        return false;
    }
    DIR *目录 = opendir(目录路径);
    if (!目录) {
        设置错误(错误, AG_ERR_IO, "opendir %s: %s", 目录路径,
                 strerror(errno));
        return false;
    }
    bool 成功 = true;
    for (;;) {
        errno = 0;
        struct dirent *项 = readdir(目录);
        if (!项) {
            if (errno != 0) {
                设置错误(错误, AG_ERR_IO, "readdir %s: %s", 目录路径,
                         strerror(errno));
                成功 = false;
            }
            break;
        }
        if (strcmp(项->d_name, ".") == 0 || strcmp(项->d_name, "..") == 0) {
            continue;
        }
        if (深度 == 0 && 跳过代理目录 &&
            strcmp(项->d_name, 代理目录名) == 0) {
            continue;
        }
        char 子相对[PATH_MAX];
        int 数量;
        if (!相对目录 || !*相对目录) {
            数量 = snprintf(子相对, sizeof(子相对), "%s", 项->d_name);
        } else {
            数量 = snprintf(子相对, sizeof(子相对), "%s/%s", 相对目录,
                            项->d_name);
        }
        if (数量 < 0 || (size_t)数量 >= sizeof(子相对)) {
            设置错误(错误, AG_ERR_INVALID, "path too long");
            成功 = false;
            break;
        }
        char 子路径[PATH_MAX];
        if (!拼接安全路径(子路径, sizeof(子路径), 允许根, 子相对, 错误)) {
            成功 = false;
            break;
        }
        struct stat 状态;
        if (lstat(子路径, &状态) != 0) {
            设置错误(错误, AG_ERR_IO, "lstat %s: %s", 子路径,
                     strerror(errno));
            成功 = false;
            break;
        }
        if (S_ISDIR(状态.st_mode)) {
            if (!收集文件递归(允许根, 子相对, 深度 + 1, false, 列表,
                              错误)) {
                成功 = false;
                break;
            }
        } else if (S_ISREG(状态.st_mode)) {
            if (!添加文本(列表, 子相对)) {
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                成功 = false;
                break;
            }
        }
    }
    closedir(目录);
    return 成功;
}

/* ---------- JSON 与索引 ---------- */

static bool 写JSON行(const char *路径, yyjson_mut_doc *文档, ag_error *错误)
{
    size_t 长度 = 0;
    char *行 = yyjson_mut_write(文档, 0, &长度);
    if (!行) {
        设置错误(错误, AG_ERR_NOMEM, "cannot encode JSON");
        return false;
    }
    FILE *文件 = fopen(路径, "ab");
    if (!文件) {
        int 保存的errno = errno;
        free(行);
        设置错误(错误, AG_ERR_IO, "fopen %s: %s", 路径,
                 strerror(保存的errno));
        return false;
    }
    off_t 起始 = lseek(fileno(文件), 0, SEEK_END);
    if (起始 < 0) {
        free(行);
        fclose(文件);
        设置错误(错误, AG_ERR_IO, "seek %s failed", 路径);
        return false;
    }
    /* 上次追加可能停在 JSON 和换行之间；先补一个换行，避免新行拼进
     * 残行后整条索引/日志都无法解析。 */
    bool 需要补换行 = false;
    int 检查 = open(路径, O_RDONLY | O_CLOEXEC);
    if (检查 >= 0) {
        char 末尾 = '\n';
        if (起始 > 0 && pread(检查, &末尾, 1, 起始 - 1) == 1 &&
            末尾 != '\n') {
            需要补换行 = true;
        }
        close(检查);
    }
    bool 成功 = true;
    if (需要补换行 && fputc('\n', 文件) == EOF) {
        成功 = false;
    }
    if (成功) {
        成功 = fwrite(行, 1, 长度, 文件) == 长度 &&
               fputc('\n', 文件) != EOF;
    }
    if (成功 && fflush(文件) != 0) {
        成功 = false;
    }
    if (!成功) {
        (void)ftruncate(fileno(文件), 起始);
    }
    if (fclose(文件) != 0) {
        成功 = false;
    }
    free(行);
    if (!成功) {
        设置错误(错误, AG_ERR_IO, "append %s failed", 路径);
    }
    return 成功;
}

static bool 写元数据(const char *目录, const char *标识, const char *类型,
                      const char *创建时间, size_t 文件数, bool 有会话,
                      const char *会话标识, long long 轮次数,
                      ag_error *错误)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    if (!根) {
        yyjson_mut_doc_free(文档);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "name", 标识);
    yyjson_mut_obj_add_str(文档, 根, "kind", 类型);
    yyjson_mut_obj_add_str(文档, 根, "created_at", 创建时间);
    yyjson_mut_obj_add_uint(文档, 根, "files", (uint64_t)文件数);
    yyjson_mut_obj_add_bool(文档, 根, "session", 有会话);
    yyjson_mut_obj_add_strcpy(文档, 根, "session_id",
                              会话标识 ? 会话标识 : "");
    yyjson_mut_obj_add_int(文档, 根, "turns", 轮次数);
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, 0, &长度);
    yyjson_mut_doc_free(文档);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "cannot encode metadata");
        return false;
    }
    char 路径[PATH_MAX];
    bool 成功 = 拼接安全路径(路径, sizeof(路径), 目录, 元数据文件名, 错误) &&
                原子写文件(路径, 文本, 长度, 错误);
    free(文本);
    return 成功;
}

static bool 追加索引(检查点状态 *状态, const char *标识, const char *类型,
                      const char *创建时间, size_t 文件数, bool 有会话,
                      const char *会话标识, long long 轮次数,
                      ag_error *错误)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    if (!根) {
        yyjson_mut_doc_free(文档);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "id", 标识);
    yyjson_mut_obj_add_str(文档, 根, "kind", 类型);
    yyjson_mut_obj_add_str(文档, 根, "created_at", 创建时间);
    yyjson_mut_obj_add_uint(文档, 根, "files", (uint64_t)文件数);
    yyjson_mut_obj_add_bool(文档, 根, "session", 有会话);
    yyjson_mut_obj_add_strcpy(文档, 根, "session_id",
                              会话标识 ? 会话标识 : "");
    yyjson_mut_obj_add_int(文档, 根, "turns", 轮次数);
    bool 成功 = 写JSON行(状态->索引路径, 文档, 错误);
    yyjson_mut_doc_free(文档);
    return 成功;
}

static bool 解析索引行(const char *行, size_t 行长, 元数据 *条目)
{
    yyjson_doc *文档 = yyjson_read(行, 行长, 0);
    if (!文档) {
        return false;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (!yyjson_is_obj(根)) {
        yyjson_doc_free(文档);
        return false;
    }
    memset(条目, 0, sizeof(*条目));
    yyjson_val *标识 = yyjson_obj_get(根, "id");
    if (!yyjson_is_str(标识) || !是安全名称(yyjson_get_str(标识))) {
        yyjson_doc_free(文档);
        return false;
    }
    复制字符串(条目->标识, yyjson_get_str(标识), sizeof(条目->标识));
    yyjson_val *类型 = yyjson_obj_get(根, "kind");
    if (yyjson_is_str(类型)) {
        复制字符串(条目->类型, yyjson_get_str(类型), sizeof(条目->类型));
    }
    yyjson_val *创建时间 = yyjson_obj_get(根, "created_at");
    if (yyjson_is_str(创建时间)) {
        复制字符串(条目->创建时间, yyjson_get_str(创建时间),
                   sizeof(条目->创建时间));
    }
    yyjson_val *文件数 = yyjson_obj_get(根, "files");
    if (yyjson_is_uint(文件数)) {
        条目->文件数 = (long long)yyjson_get_uint(文件数);
    } else if (yyjson_is_int(文件数)) {
        条目->文件数 = (long long)yyjson_get_sint(文件数);
    }
    yyjson_val *有会话 = yyjson_obj_get(根, "session");
    if (yyjson_is_bool(有会话)) {
        条目->有会话 = yyjson_get_bool(有会话);
    }
    yyjson_val *会话标识 = yyjson_obj_get(根, "session_id");
    if (yyjson_is_str(会话标识)) {
        复制字符串(条目->会话标识, yyjson_get_str(会话标识),
                   sizeof(条目->会话标识));
    }
    yyjson_val *轮次数 = yyjson_obj_get(根, "turns");
    if (yyjson_is_int(轮次数)) {
        条目->轮次数 = (long long)yyjson_get_sint(轮次数);
        条目->有轮次 = true;
    } else if (yyjson_is_uint(轮次数)) {
        条目->轮次数 = (long long)yyjson_get_uint(轮次数);
        条目->有轮次 = true;
    }
    yyjson_doc_free(文档);
    return true;
}

static bool 读取元数据(const char *路径, 元数据 *条目)
{
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 错误;
    清空错误(&错误);
    memset(条目, 0, sizeof(*条目));
    if (!文件存在(路径) ||
        !文件读取(路径, &数据, AG_CKPT_META_MAX, &错误)) {
        释放缓冲(&数据);
        return false;
    }
    yyjson_doc *文档 = yyjson_read(数据.数据 ? 数据.数据 : "", 数据.长度, 0);
    释放缓冲(&数据);
    if (!文档) {
        return false;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (!yyjson_is_obj(根)) {
        yyjson_doc_free(文档);
        return false;
    }
    yyjson_val *标识 = yyjson_obj_get(根, "name");
    if (yyjson_is_str(标识)) {
        复制字符串(条目->标识, yyjson_get_str(标识), sizeof(条目->标识));
    }
    yyjson_val *类型 = yyjson_obj_get(根, "kind");
    if (yyjson_is_str(类型)) {
        复制字符串(条目->类型, yyjson_get_str(类型), sizeof(条目->类型));
    }
    yyjson_val *创建时间 = yyjson_obj_get(根, "created_at");
    if (yyjson_is_str(创建时间)) {
        复制字符串(条目->创建时间, yyjson_get_str(创建时间),
                   sizeof(条目->创建时间));
    }
    yyjson_val *文件数 = yyjson_obj_get(根, "files");
    if (yyjson_is_uint(文件数)) {
        条目->文件数 = (long long)yyjson_get_uint(文件数);
    } else if (yyjson_is_int(文件数)) {
        条目->文件数 = (long long)yyjson_get_sint(文件数);
    }
    yyjson_val *有会话 = yyjson_obj_get(根, "session");
    if (yyjson_is_bool(有会话)) {
        条目->有会话 = yyjson_get_bool(有会话);
    }
    yyjson_val *会话标识 = yyjson_obj_get(根, "session_id");
    if (yyjson_is_str(会话标识)) {
        复制字符串(条目->会话标识, yyjson_get_str(会话标识),
                   sizeof(条目->会话标识));
    }
    yyjson_val *轮次数 = yyjson_obj_get(根, "turns");
    if (yyjson_is_int(轮次数)) {
        条目->轮次数 = (long long)yyjson_get_sint(轮次数);
        条目->有轮次 = true;
    } else if (yyjson_is_uint(轮次数)) {
        条目->轮次数 = (long long)yyjson_get_uint(轮次数);
        条目->有轮次 = true;
    }
    yyjson_doc_free(文档);
    return true;
}

/* ---------- 状态与工作区 ---------- */

static bool 刷新工作区(检查点状态 *状态, ag_error *错误)
{
    /* 每个状态绑定一个工作区；不要被另一会话的 TLS 工作区改写。 */
    const char *候选 = 状态->工作区 && *状态->工作区
                           ? 状态->工作区
                           : 运行时工作区或插件(状态->上下文);
    char 绝对工作区[PATH_MAX];
    if (!realpath(候选, 绝对工作区)) {
        设置错误(错误, AG_ERR_IO, "workspace unavailable: %s",
                 strerror(errno));
        return false;
    }

    char 代理目录[PATH_MAX];
    char 检查点目录[PATH_MAX];
    char 分支目录[PATH_MAX];
    char 日志路径[PATH_MAX];
    char 索引路径[PATH_MAX];
    char 会话路径[PATH_MAX];
    char 会话标识[AG_SESSION_ID_MAX];
    会话标识[0] = '\0';
    会话路径[0] = '\0';
    if (!拼接路径(代理目录, sizeof(代理目录), 绝对工作区, 代理目录名)) {
        设置错误(错误, AG_ERR_INVALID, "workspace path too long");
        return false;
    }
    if (!创建目录(代理目录, 错误) ||
        !无符号链接目录(代理目录, 错误)) {
        return false;
    }
    if (!拼接路径(检查点目录, sizeof(检查点目录), 代理目录,
                  检查点目录名) ||
        !拼接路径(分支目录, sizeof(分支目录), 代理目录, 分支目录名) ||
        !拼接路径(日志路径, sizeof(日志路径), 检查点目录, 日志文件名) ||
        !拼接路径(索引路径, sizeof(索引路径), 检查点目录, 索引文件名) ||
        !拼接路径(会话路径, sizeof(会话路径), 代理目录, 会话文件名)) {
        设置错误(错误, AG_ERR_INVALID, "workspace path too long");
        return false;
    }
    ag_session_manager *会话管理器 = 查找会话管理器(状态->域);
    if (会话管理器 && 会话管理器->操作 &&
        会话管理器->操作->当前会话路径) {
        char 管理路径[PATH_MAX];
        ag_error 路径错误;
        清空错误(&路径错误);
        if (会话管理器->操作->当前会话路径(
                会话管理器->状态, 管理路径, sizeof(管理路径),
                &路径错误) == AG_OK) {
            复制字符串(会话路径, 管理路径, sizeof(会话路径));
        }
    }
    const char *运行中会话 = 运行时会话标识();
    if (运行中会话 && *运行中会话) {
        复制字符串(会话标识, 运行中会话, sizeof(会话标识));
    } else if (会话管理器 && 会话管理器->操作 &&
               会话管理器->操作->当前) {
        ag_session_info 信息;
        memset(&信息, 0, sizeof(信息));
        ag_error 信息错误;
        清空错误(&信息错误);
        if (会话管理器->操作->当前(会话管理器->状态, &信息,
                                  &信息错误) == AG_OK) {
            复制字符串(会话标识, 信息.标识, sizeof(会话标识));
        }
    }
    /* 检查点必须快照/统计当前会话自己的文件；活动副本 session.jsonl 可能
     * 还是空会话或上一会话，会把轮次数永久记成 0。 */
    if (会话标识[0]) {
        char 会话文件[PATH_MAX];
        struct stat 会话信息;
        int 长度 = snprintf(会话文件, sizeof(会话文件),
                            "%s/.agent/sessions/%s", 绝对工作区, 会话标识);
        if (长度 > 0 && (size_t)长度 < sizeof(会话文件) &&
            stat(会话文件, &会话信息) == 0 &&
            S_ISREG(会话信息.st_mode) && 会话信息.st_size > 0) {
            复制字符串(会话路径, 会话文件, sizeof(会话路径));
        }
    }
    if (!创建目录(检查点目录, 错误) ||
        !无符号链接目录(检查点目录, 错误) ||
        !创建目录(分支目录, 错误) ||
        !无符号链接目录(分支目录, 错误)) {
        return false;
    }

    if (状态->工作区 && strcmp(状态->工作区, 绝对工作区) == 0 &&
        状态->会话路径 && strcmp(状态->会话路径, 会话路径) == 0) {
        复制字符串(状态->会话标识, 会话标识, sizeof(状态->会话标识));
        return true;
    }

    char *新工作区 = 复制文本(绝对工作区);
    char *新代理目录 = 复制文本(代理目录);
    char *新检查点目录 = 复制文本(检查点目录);
    char *新分支目录 = 复制文本(分支目录);
    char *新日志路径 = 复制文本(日志路径);
    char *新索引路径 = 复制文本(索引路径);
    char *新会话路径 = 复制文本(会话路径);
    if (!新工作区 || !新代理目录 || !新检查点目录 || !新分支目录 ||
        !新日志路径 || !新索引路径 || !新会话路径) {
        free(新工作区);
        free(新代理目录);
        free(新检查点目录);
        free(新分支目录);
        free(新日志路径);
        free(新索引路径);
        free(新会话路径);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    free(状态->工作区);
    free(状态->代理目录);
    free(状态->检查点目录);
    free(状态->分支目录);
    free(状态->日志路径);
    free(状态->索引路径);
    free(状态->会话路径);
    状态->工作区 = 新工作区;
    状态->代理目录 = 新代理目录;
    状态->检查点目录 = 新检查点目录;
    状态->分支目录 = 新分支目录;
    状态->日志路径 = 新日志路径;
    状态->索引路径 = 新索引路径;
    状态->会话路径 = 新会话路径;
    复制字符串(状态->会话标识, 会话标识, sizeof(状态->会话标识));
    return true;
}

static void 销毁状态(检查点状态 *状态)
{
    if (!状态) {
        return;
    }
    free(状态->工作区);
    free(状态->代理目录);
    free(状态->检查点目录);
    free(状态->分支目录);
    free(状态->日志路径);
    free(状态->索引路径);
    free(状态->会话路径);
    if (状态->锁已就绪) {
        pthread_mutex_destroy(&状态->锁);
    }
    释放代理域(状态->域);
    free(状态);
}

static 检查点状态 *创建状态(ag_context 上下文, const char *工作区,
                            ag_error *错误)
{
    检查点状态 *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    if (!工作区 || !*工作区) {
        工作区 = 内置工作区(上下文);
    }
    if (!工作区 || !*工作区) {
        设置错误(错误, AG_ERR_INVALID, "checkpoint workspace unavailable");
        free(状态);
        return NULL;
    }
    状态->工作区 = 复制文本(工作区);
    if (!状态->工作区) {
        free(状态);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    状态->上下文 = 上下文;
    状态->域 = 获取代理域(上下文, 错误);
    if (!状态->域) {
        free(状态->工作区);
        free(状态);
        return NULL;
    }
    if (pthread_mutex_init(&状态->锁, NULL) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot initialize checkpoint lock");
        释放代理域(状态->域);
        free(状态->工作区);
        free(状态);
        return NULL;
    }
    状态->锁已就绪 = true;
    if (!刷新工作区(状态, 错误)) {
        销毁状态(状态);
        return NULL;
    }
    return 状态;
}

static 检查点状态 *确保状态(const char *工作区, ag_error *错误)
{
    if (!工作区 || !*工作区) {
        工作区 = 内置工作区(检查点上下文);
    }
    if (!工作区 || !*工作区) {
        设置错误(错误, AG_ERR_INVALID, "checkpoint workspace unavailable");
        return NULL;
    }
    char 绝对[PATH_MAX];
    if (!realpath(工作区, 绝对)) {
        设置错误(错误, AG_ERR_IO, "workspace unavailable: %s",
                 strerror(errno));
        return NULL;
    }
    pthread_mutex_lock(&全局状态锁);
    检查点状态 *状态 = 全局状态列表;
    while (状态 && strcmp(状态->工作区, 绝对) != 0) {
        状态 = 状态->下一个;
    }
    pthread_mutex_unlock(&全局状态锁);
    if (状态) {
        pthread_mutex_lock(&状态->锁);
        (void)刷新工作区(状态, 错误);
        pthread_mutex_unlock(&状态->锁);
        return 状态;
    }
    状态 = 创建状态(检查点上下文, 绝对, 错误);
    if (!状态) {
        return NULL;
    }
    pthread_mutex_lock(&全局状态锁);
    检查点状态 *已有 = 全局状态列表;
    while (已有 && strcmp(已有->工作区, 绝对) != 0) {
        已有 = 已有->下一个;
    }
    if (已有) {
        pthread_mutex_unlock(&全局状态锁);
        销毁状态(状态);
        return 已有;
    }
    状态->下一个 = 全局状态列表;
    全局状态列表 = 状态;
    pthread_mutex_unlock(&全局状态锁);
    return 状态;
}

static 检查点状态 *当前状态(ag_error *错误)
{
    const char *工作区 = 运行时工作区();
    /* 运行时未设置时 运行时工作区() 返回 "."，不能用它当真实工作区。 */
    if (!工作区 || !*工作区 || strcmp(工作区, ".") == 0) {
        工作区 = 内置工作区(检查点上下文);
    }
    return 确保状态(工作区, 错误);
}



/* ---------- 快照 ---------- */

static bool 复制会话到快照(检查点状态 *状态, const char *目标,
                            bool *有会话, ag_error *错误)
{
    *有会话 = false;
    struct stat 状态信息;
    if (lstat(状态->会话路径, &状态信息) != 0) {
        if (errno == ENOENT) {
            return 原子写文件(目标, "", 0, 错误);
        }
        设置错误(错误, AG_ERR_IO, "lstat %s: %s", 状态->会话路径,
                 strerror(errno));
        return false;
    }
    if (!S_ISREG(状态信息.st_mode)) {
        /* 会话文件是符号链接或特殊文件时，与目录快照一致：跳过。 */
        return 原子写文件(目标, "", 0, 错误);
    }
    if (状态信息.st_size > (off_t)AG_CKPT_SESSION_MAX) {
        设置错误(错误, AG_ERR_LIMIT, "session file is too large");
        return false;
    }
    *有会话 = true;
    return 复制文件内容(状态->会话路径, 目标, 状态信息.st_mode, 错误);
}

static bool 保存快照(检查点状态 *状态, const char *父目录,
                      const char *标识, const char *类型,
                      size_t *文件数输出, bool *有会话输出,
                      const char *会话标识, long long 轮次数,
                      ag_error *错误)
{
    if (!是安全名称(标识)) {
        设置错误(错误, AG_ERR_INVALID, "invalid snapshot name");
        return false;
    }
    if (!无符号链接目录(父目录, 错误)) {
        return false;
    }
    char 目标根[PATH_MAX];
    char 临时名[AG_CKPT_NAME_BUFFER];
    int 名称长度 = snprintf(临时名, sizeof(临时名), ".tmp-%s-%ld", 标识,
                            (long)getpid());
    if (名称长度 < 0 || (size_t)名称长度 >= sizeof(临时名)) {
        设置错误(错误, AG_ERR_INVALID, "snapshot name too long");
        return false;
    }
    char 临时根[PATH_MAX];
    if (!拼接安全路径(目标根, sizeof(目标根), 父目录, 标识, 错误) ||
        !拼接安全路径(临时根, sizeof(临时根), 父目录, 临时名, 错误)) {
        return false;
    }
    if (链接存在(目标根)) {
        设置错误(错误, AG_ERR_INVALID, "snapshot already exists: %s", 标识);
        return false;
    }
    删除树静默(临时根);

    char 文件根[PATH_MAX];
    if (!拼接安全路径(文件根, sizeof(文件根), 临时根, 快照子目录名, 错误) ||
        !创建目录(文件根, 错误)) {
        删除树静默(临时根);
        return false;
    }
    复制统计 统计 = {.限制 = true};
    ag_buf 跳过清单;
    初始化缓冲(&跳过清单);
    if (!复制目录树递归(状态->工作区, 文件根, 状态->工作区, 文件根, 0,
                        true, &统计, &跳过清单, 错误)) {
        释放缓冲(&跳过清单);
        删除树静默(临时根);
        return false;
    }
    char 跳过路径[PATH_MAX];
    if (!拼接安全路径(跳过路径, sizeof(跳过路径), 临时根,
                      跳过清单文件名, 错误) ||
        !原子写文件(跳过路径, 跳过清单.数据 ? 跳过清单.数据 : "",
                    跳过清单.长度, 错误)) {
        释放缓冲(&跳过清单);
        删除树静默(临时根);
        return false;
    }
    释放缓冲(&跳过清单);
    size_t 文件数 = 统计.文件数;
    char 会话目标[PATH_MAX];
    bool 有会话 = false;
    if (!拼接安全路径(会话目标, sizeof(会话目标), 临时根, 会话文件名,
                      错误) ||
        !复制会话到快照(状态, 会话目标, &有会话, 错误)) {
        删除树静默(临时根);
        return false;
    }
    char 创建时间[AG_CKPT_TIME_MAX];
    当前ISO时间(创建时间, sizeof(创建时间));
    if (!写元数据(临时根, 标识, 类型, 创建时间, 文件数, 有会话,
                  会话标识, 轮次数, 错误)) {
        删除树静默(临时根);
        return false;
    }
    if (rename(临时根, 目标根) != 0) {
        int 保存的errno = errno;
        删除树静默(临时根);
        设置错误(错误, AG_ERR_IO, "rename %s: %s", 目标根,
                 strerror(保存的errno));
        return false;
    }
    if (文件数输出) {
        *文件数输出 = 文件数;
    }
    if (有会话输出) {
        *有会话输出 = 有会话;
    }
    return true;
}

static bool 恢复会话(检查点状态 *状态, const char *快照根, ag_error *错误)
{
    char 快照会话[PATH_MAX];
    if (!拼接安全路径(快照会话, sizeof(快照会话), 快照根, 会话文件名,
                      错误)) {
        return false;
    }
    struct stat 状态信息;
    if (lstat(快照会话, &状态信息) != 0) {
        if (errno == ENOENT) {
            return 原子写文件(状态->会话路径, "", 0, 错误);
        }
        设置错误(错误, AG_ERR_IO, "lstat %s: %s", 快照会话,
                 strerror(errno));
        return false;
    }
    if (!S_ISREG(状态信息.st_mode)) {
        设置错误(错误, AG_ERR_INVALID, "snapshot session is not a file");
        return false;
    }
    if (状态信息.st_size > (off_t)AG_CKPT_SESSION_MAX) {
        设置错误(错误, AG_ERR_LIMIT, "snapshot session is too large");
        return false;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    if (!文件读取(快照会话, &数据, AG_CKPT_SESSION_MAX, 错误)) {
        释放缓冲(&数据);
        return false;
    }
    bool 成功 = 原子写文件(状态->会话路径,
                          数据.数据 ? 数据.数据 : "", 数据.长度, 错误);
    释放缓冲(&数据);
    return 成功;
}

static bool 恢复快照(检查点状态 *状态, const char *快照根,
                      size_t *文件数输出, ag_error *错误)
{
    if (!无符号链接目录(快照根, 错误)) {
        return false;
    }
    char 文件根[PATH_MAX];
    if (!拼接安全路径(文件根, sizeof(文件根), 快照根, 快照子目录名,
                      错误) ||
        !无符号链接目录(文件根, 错误)) {
        return false;
    }
    char 保留目录[PATH_MAX];
    if (!拼接路径(保留目录, sizeof(保留目录), 文件根, 代理目录名)) {
        设置错误(错误, AG_ERR_INVALID, "path too long");
        return false;
    }
    if (链接存在(保留目录)) {
        设置错误(错误, AG_ERR_PERMISSION,
                 "snapshot contains a reserved .agent entry");
        return false;
    }
    ag_ptrvec 跳过清单;
    if (!读取跳过清单(快照根, &跳过清单, 错误)) {
        return false;
    }
    if (!创建目录(状态->代理目录, 错误)) {
        释放跳过清单(&跳过清单);
        return false;
    }
    /* 先把快照写回工作区，成功后再删除多余文件：中途失败时工作区只会多出
     * 旧文件，不会像“先清空再复制”那样把还没来得及复制的文件删掉。 */
    复制统计 统计 = {0};
    bool 复制成功 = 复制目录树递归(文件根, 状态->工作区, 文件根,
                                   状态->工作区, 0, true, &统计, NULL, 错误);
    bool 清理成功 = false;
    if (复制成功) {
        清理成功 = 清理工作区保留清单(状态, &跳过清单, 错误);
    }
    释放跳过清单(&跳过清单);
    if (!复制成功 || !清理成功) {
        return false;
    }
    size_t 文件数 = 统计.文件数;
    if (!恢复会话(状态, 快照根, 错误)) {
        return false;
    }
    if (文件数输出) {
        *文件数输出 = 文件数;
    }
    return true;
}

/* ---------- 检查点与分支操作 ---------- */

static int 当前错误码(const ag_error *错误)
{
    return 错误 && 错误->代码 != AG_OK ? (int)错误->代码 : AG_ERR_IO;
}

static size_t 计算自动序号(const char *父目录, const char *前缀)
{
    size_t 最大 = 0;
    DIR *目录 = opendir(父目录);
    if (!目录) {
        return 1;
    }
    size_t 前缀长度 = strlen(前缀);
    for (;;) {
        errno = 0;
        struct dirent *项 = readdir(目录);
        if (!项) {
            break;
        }
        if (strncmp(项->d_name, 前缀, 前缀长度) != 0) {
            continue;
        }
        char *结束 = NULL;
        unsigned long 值 = strtoul(项->d_name + 前缀长度, &结束, 10);
        if (结束 && *结束 == '\0' && 值 > 最大 && 值 < 1000000) {
            最大 = (size_t)值;
        }
    }
    closedir(目录);
    return 最大 + 1;
}

static bool 确保唯一名称(const char *父目录, const char *基名,
                          char *输出, size_t 容量, ag_error *错误)
{
    if (strlen(基名) >= AG_CKPT_NAME_MAX) {
        设置错误(错误, AG_ERR_INVALID, "name too long");
        return false;
    }
    复制字符串(输出, 基名, 容量);
    for (int 序号 = 2; 序号 < 100000; 序号++) {
        char 路径[PATH_MAX];
        if (!拼接安全路径(路径, sizeof(路径), 父目录, 输出, 错误)) {
            return false;
        }
        struct stat 状态;
        if (lstat(路径, &状态) != 0) {
            if (errno == ENOENT) {
                return true;
            }
            设置错误(错误, AG_ERR_IO, "lstat %s: %s", 路径, strerror(errno));
            return false;
        }
        int 数量 = snprintf(输出, 容量, "%s-%d", 基名, 序号);
        if (数量 < 0 || (size_t)数量 >= 容量) {
            设置错误(错误, AG_ERR_INVALID, "name too long");
            return false;
        }
    }
    设置错误(错误, AG_ERR_LIMIT, "too many snapshots with the same name");
    return false;
}

static long long 统计用户消息数(const char *路径)
{
    if (!路径 || !*路径) {
        return 0;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 错误;
    清空错误(&错误);
    if (!文件读取(路径, &数据, AG_CKPT_SESSION_MAX, &错误)) {
        释放缓冲(&数据);
        return 0;
    }
    long long 数量 = 0;
    char *游标 = 数据.数据;
    size_t 剩余 = 数据.长度;
    while (游标 && 剩余 > 0) {
        char *换行 = memchr(游标, '\n', 剩余);
        size_t 行长 = 换行 ? (size_t)(换行 - 游标) : 剩余;
        while (行长 > 0 && (游标[行长 - 1] == '\r' ||
                            游标[行长 - 1] == ' ' ||
                            游标[行长 - 1] == '\t')) {
            行长--;
        }
        if (行长 > 0) {
            yyjson_doc *文档 = yyjson_read(游标, 行长, 0);
            if (文档) {
                yyjson_val *根 = yyjson_doc_get_root(文档);
                yyjson_val *角色 = yyjson_obj_get(根, "role");
                if (yyjson_is_str(角色) &&
                    strcmp(yyjson_get_str(角色), "user") == 0) {
                    数量++;
                }
                yyjson_doc_free(文档);
            }
        }
        if (!换行) {
            break;
        }
        剩余 -= (size_t)(换行 - 游标) + 1;
        游标 = 换行 + 1;
    }
    释放缓冲(&数据);
    return 数量;
}

typedef struct 自动检查点项 {
    char 名称[AG_CKPT_NAME_BUFFER];
    time_t 时间;
} 自动检查点项;

static int 自动检查点比较(const void *左值, const void *右值)
{
    const 自动检查点项 *左 = (const 自动检查点项 *)左值;
    const 自动检查点项 *右 = (const 自动检查点项 *)右值;
    if (左->时间 != 右->时间) {
        return 左->时间 < 右->时间 ? -1 : 1;
    }
    return strcmp(左->名称, 右->名称);
}

/* 自动检查点按时间保留最近 AG_CKPT_AUTO_KEEP 个；删除失败只记日志，
 * 不影响刚创建的检查点。只处理 "auto-" 前缀，手动检查点和分支不动。 */
static void 清理旧自动检查点(检查点状态 *状态)
{
    if (!状态 || !状态->检查点目录) {
        return;
    }
    DIR *目录 = opendir(状态->检查点目录);
    if (!目录) {
        return;
    }
    自动检查点项 *项 = NULL;
    size_t 数量 = 0;
    size_t 容量 = 0;
    for (;;) {
        errno = 0;
        struct dirent *条目 = readdir(目录);
        if (!条目) {
            break;
        }
        if (strncmp(条目->d_name, "auto-", 5) != 0) {
            continue;
        }
        char 路径[PATH_MAX];
        if (!拼接路径(路径, sizeof(路径), 状态->检查点目录,
                      条目->d_name)) {
            continue;
        }
        struct stat 信息;
        if (lstat(路径, &信息) != 0 || !S_ISDIR(信息.st_mode)) {
            continue;
        }
        if (数量 == 容量) {
            size_t 新容量 = 容量 ? 容量 * 2 : 32;
            if (新容量 > 4096) {
                break;
            }
            自动检查点项 *新项 =
                重新分配内存(项, 新容量 * sizeof(*新项));
            if (!新项) {
                break;
            }
            项 = 新项;
            容量 = 新容量;
        }
        复制字符串(项[数量].名称, 条目->d_name,
                   sizeof(项[数量].名称));
        项[数量].时间 = 信息.st_mtime;
        数量++;
    }
    closedir(目录);
    if (数量 <= AG_CKPT_AUTO_KEEP) {
        free(项);
        return;
    }
    qsort(项, 数量, sizeof(*项), 自动检查点比较);
    size_t 删除数 = 数量 - AG_CKPT_AUTO_KEEP;
    for (size_t 索引 = 0; 索引 < 删除数; 索引++) {
        char 路径[PATH_MAX];
        if (拼接路径(路径, sizeof(路径), 状态->检查点目录,
                      项[索引].名称)) {
            删除树静默(路径);
        }
    }
    free(项);
}

static int 创建检查点内部(检查点状态 *状态, const char *请求名称,
                          const char *类型, ag_buf *输出, ag_error *错误)
{
    if (!刷新工作区(状态, 错误)) {
        return 当前错误码(错误);
    }
    char 标识[AG_CKPT_NAME_BUFFER];
    char 时间戳[32];
    生成时间戳(时间戳, sizeof(时间戳));
    if (请求名称 && *请求名称) {
        if (!清洗名称(请求名称, 标识, AG_CKPT_NAME_MAX, 错误)) {
            return 当前错误码(错误);
        }
    } else {
        char 前缀[64];
        int 前缀长度 = snprintf(前缀, sizeof(前缀), "%s-%s-", 类型, 时间戳);
        if (前缀长度 < 0 || (size_t)前缀长度 >= sizeof(前缀)) {
            设置错误(错误, AG_ERR_INVALID, "name prefix too long");
            return AG_ERR_INVALID;
        }
        size_t 序号 = 计算自动序号(状态->检查点目录, 前缀);
        int 数量 = snprintf(标识, sizeof(标识), "%s%zu", 前缀, 序号);
        if (数量 < 0 || (size_t)数量 >= sizeof(标识)) {
            设置错误(错误, AG_ERR_INVALID, "checkpoint name too long");
            return AG_ERR_INVALID;
        }
    }
    char 唯一名称[AG_CKPT_NAME_BUFFER];
    if (!确保唯一名称(状态->检查点目录, 标识, 唯一名称, sizeof(唯一名称),
                      错误)) {
        return 当前错误码(错误);
    }
    size_t 文件数 = 0;
    bool 有会话 = false;
    long long 轮次数 = 统计用户消息数(状态->会话路径);
    if (!保存快照(状态, 状态->检查点目录, 唯一名称, 类型, &文件数,
                  &有会话, 状态->会话标识, 轮次数, 错误)) {
        return 当前错误码(错误);
    }
    char 创建时间[AG_CKPT_TIME_MAX];
    当前ISO时间(创建时间, sizeof(创建时间));
    if (!追加索引(状态, 唯一名称, 类型, 创建时间, 文件数, 有会话,
                  状态->会话标识, 轮次数, 错误)) {
        char 快照路径[PATH_MAX];
        if (拼接路径(快照路径, sizeof(快照路径), 状态->检查点目录,
                     唯一名称)) {
            删除树静默(快照路径);
        }
        return 当前错误码(错误);
    }
    if (输出) {
        if (!缓冲追加格式(输出,
                          "已创建检查点 %s（%zu 个文件，会话%s）。\n",
                          唯一名称, 文件数,
                          有会话 ? "已保存" : "为空快照")) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
    }
    if (strcmp(类型, "auto") == 0) {
        清理旧自动检查点(状态);
    }
    return AG_OK;
}

/* 返回最新检查点标识；未找到时返回 false 且不设置错误。
 * 同一工作区可能同时有多个会话；带会话标识时必须只选该会话的快照。 */
static bool 取最新检查点(检查点状态 *状态, const char *会话标识,
                          char *标识, size_t 容量)
{
    bool 找到 = false;
    char 最新[AG_CKPT_NAME_BUFFER] = "";
    if (文件存在(状态->索引路径)) {
        ag_buf 数据;
        初始化缓冲(&数据);
        ag_error 错误;
        清空错误(&错误);
        if (文件读取(状态->索引路径, &数据, AG_CKPT_INDEX_MAX, &错误)) {
            size_t 位置 = 0;
            while (位置 < 数据.长度) {
                const char *行 = 数据.数据 + 位置;
                const char *换行 = memchr(行, '\n', 数据.长度 - 位置);
                size_t 行长 = 换行 ? (size_t)(换行 - 行)
                                   : 数据.长度 - 位置;
                if (行长 > 0) {
                    元数据 条目;
                    if (解析索引行(行, 行长, &条目)) {
                        bool 会话匹配 =
                            !(会话标识 && *会话标识 &&
                              条目.会话标识[0] &&
                              strcmp(条目.会话标识, 会话标识) != 0);
                        char 目录[PATH_MAX];
                        struct stat 状态信息;
                        if (会话匹配 &&
                            拼接路径(目录, sizeof(目录), 状态->检查点目录,
                                     条目.标识) &&
                            lstat(目录, &状态信息) == 0 &&
                            S_ISDIR(状态信息.st_mode)) {
                            复制字符串(最新, 条目.标识, sizeof(最新));
                            找到 = true;
                        }
                    }
                }
                if (!换行) {
                    break;
                }
                位置 += 行长 + 1;
            }
        }
        释放缓冲(&数据);
    }
    if (!找到) {
        DIR *目录 = opendir(状态->检查点目录);
        if (目录) {
            time_t 最新时间 = 0;
            for (;;) {
                errno = 0;
                struct dirent *项 = readdir(目录);
                if (!项) {
                    break;
                }
                if (项->d_name[0] == '.' || !是安全名称(项->d_name)) {
                    continue;
                }
                char 路径[PATH_MAX];
                struct stat 状态信息;
                if (!拼接路径(路径, sizeof(路径), 状态->检查点目录,
                              项->d_name) ||
                    lstat(路径, &状态信息) != 0 ||
                    !S_ISDIR(状态信息.st_mode)) {
                    continue;
                }
                char 元路径[PATH_MAX];
                元数据 元;
                if (!拼接路径(元路径, sizeof(元路径), 路径,
                              元数据文件名) ||
                    !读取元数据(元路径, &元) ||
                    (会话标识 && *会话标识 && 元.会话标识[0] &&
                     strcmp(元.会话标识, 会话标识) != 0)) {
                    continue;
                }
                if (!找到 || 状态信息.st_mtime > 最新时间 ||
                    (状态信息.st_mtime == 最新时间 &&
                     strcmp(项->d_name, 最新) > 0)) {
                    复制字符串(最新, 项->d_name, sizeof(最新));
                    最新时间 = 状态信息.st_mtime;
                    找到 = true;
                }
            }
            closedir(目录);
        }
    }
    if (找到 && 标识 && 容量) {
        复制字符串(标识, 最新, 容量);
    }
    return 找到;
}

static void 发出恢复事件(检查点状态 *状态, const char *名称)
{
    if (!状态 || !状态->上下文) {
        return;
    }
    ag_error 忽略;
    清空错误(&忽略);
    发出事件(状态->上下文, 名称, NULL, &忽略);
}

static int 回滚命令内部(检查点状态 *状态, const char *请求标识,
                        ag_buf *输出, ag_error *错误)
{
    if (!刷新工作区(状态, 错误)) {
        return 当前错误码(错误);
    }
    char 标识[AG_CKPT_NAME_BUFFER];
    if (请求标识 && *请求标识) {
        if (!清洗名称(请求标识, 标识, AG_CKPT_NAME_MAX, 错误)) {
            return 当前错误码(错误);
        }
    } else if (!取最新检查点(状态, 状态->会话标识, 标识,
                              sizeof(标识))) {
        设置错误(错误, AG_ERR_INVALID, "no checkpoints available");
        return AG_ERR_INVALID;
    }
    char 快照根[PATH_MAX];
    if (!拼接安全路径(快照根, sizeof(快照根), 状态->检查点目录, 标识,
                      错误)) {
        return 当前错误码(错误);
    }
    if (!无符号链接目录(快照根, 错误)) {
        return 当前错误码(错误);
    }
    size_t 文件数 = 0;
    发出恢复事件(状态, "workspace/restore-start");
    bool 恢复成功 = 恢复快照(状态, 快照根, &文件数, 错误);
    发出恢复事件(状态, "workspace/restore-end");
    if (!恢复成功) {
        return 当前错误码(错误);
    }
    ag_restore_event 恢复载荷 = {
        .文件数 = 文件数,
        .操作 = "rollback",
    };
    发出事件(状态->上下文, AG_EVENT_FS_RESTORED, &恢复载荷, 错误);
    if (输出 &&
        !缓冲追加格式(输出,
                      "已回滚到检查点 %s（恢复 %zu 个文件，会话已恢复）。\n"
                      "界面会自动重建代理；插件未调用 agent reset。\n",
                      标识, 文件数)) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    return AG_OK;
}

static int 保存分支内部(检查点状态 *状态, const char *名称,
                        ag_buf *输出, ag_error *错误)
{
    if (!刷新工作区(状态, 错误)) {
        return 当前错误码(错误);
    }
    char 标识[AG_CKPT_NAME_BUFFER];
    if (!清洗名称(名称, 标识, AG_CKPT_NAME_MAX, 错误)) {
        return 当前错误码(错误);
    }
    char 分支根[PATH_MAX];
    if (!拼接安全路径(分支根, sizeof(分支根), 状态->分支目录, 标识,
                      错误)) {
        return 当前错误码(错误);
    }
    if (链接存在(分支根)) {
        设置错误(错误, AG_ERR_INVALID, "branch already exists: %s", 标识);
        return AG_ERR_INVALID;
    }
    size_t 文件数 = 0;
    bool 有会话 = false;
    long long 轮次数 = 统计用户消息数(状态->会话路径);
    if (!保存快照(状态, 状态->分支目录, 标识, "branch", &文件数,
                  &有会话, 状态->会话标识, 轮次数, 错误)) {
        return 当前错误码(错误);
    }
    if (输出 &&
        !缓冲追加格式(输出,
                      "已保存分支 %s（%zu 个文件，会话%s）。\n", 标识,
                      文件数, 有会话 ? "已保存" : "为空快照")) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    return AG_OK;
}

static int 切换分支内部(检查点状态 *状态, const char *名称,
                        ag_buf *输出, ag_error *错误)
{
    if (!刷新工作区(状态, 错误)) {
        return 当前错误码(错误);
    }
    char 标识[AG_CKPT_NAME_BUFFER];
    if (!清洗名称(名称, 标识, AG_CKPT_NAME_MAX, 错误)) {
        return 当前错误码(错误);
    }
    char 分支根[PATH_MAX];
    if (!拼接安全路径(分支根, sizeof(分支根), 状态->分支目录, 标识,
                      错误)) {
        return 当前错误码(错误);
    }
    if (!无符号链接目录(分支根, 错误)) {
        return 当前错误码(错误);
    }
    size_t 文件数 = 0;
    发出恢复事件(状态, "workspace/restore-start");
    bool 恢复成功 = 恢复快照(状态, 分支根, &文件数, 错误);
    发出恢复事件(状态, "workspace/restore-end");
    if (!恢复成功) {
        return 当前错误码(错误);
    }
    ag_restore_event 恢复载荷 = {
        .文件数 = 文件数,
        .操作 = "switch",
    };
    发出事件(状态->上下文, AG_EVENT_FS_RESTORED, &恢复载荷, 错误);
    if (输出 &&
        !缓冲追加格式(输出,
                      "已切换到分支 %s（恢复 %zu 个文件，会话已恢复）。\n"
                      "界面会自动重建代理；插件未调用 agent reset。\n",
                      标识, 文件数)) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    return AG_OK;
}

/* ---------- 列表与差异 ---------- */

static int 输出失败(ag_error *错误)
{
    设置错误(错误, AG_ERR_NOMEM, "out of memory");
    return AG_ERR_NOMEM;
}

static int 列出检查点内部(检查点状态 *状态, ag_buf *输出,
                          ag_error *错误)
{
    if (!刷新工作区(状态, 错误)) {
        return 当前错误码(错误);
    }
    size_t 数量 = 0;
    if (文件存在(状态->索引路径)) {
        ag_buf 数据;
        初始化缓冲(&数据);
        if (!文件读取(状态->索引路径, &数据, AG_CKPT_INDEX_MAX, 错误)) {
            释放缓冲(&数据);
            return 当前错误码(错误);
        }
        size_t 位置 = 0;
        while (位置 < 数据.长度) {
            const char *行 = 数据.数据 + 位置;
            const char *换行 = memchr(行, '\n', 数据.长度 - 位置);
            size_t 行长 = 换行 ? (size_t)(换行 - 行) : 数据.长度 - 位置;
            if (行长 > 0) {
                元数据 条目;
                if (解析索引行(行, 行长, &条目)) {
                    char 目录[PATH_MAX];
                    struct stat 状态信息;
                    if (拼接路径(目录, sizeof(目录), 状态->检查点目录,
                                 条目.标识) &&
                        lstat(目录, &状态信息) == 0 &&
                        S_ISDIR(状态信息.st_mode)) {
                        if (数量 == 0 &&
                            !缓冲追加字符串(输出, "检查点：\n")) {
                            释放缓冲(&数据);
                            return 输出失败(错误);
                        }
                        if (!缓冲追加格式(
                                输出, "  %s  %s  files=%lld  session=%s  %s\n",
                                条目.标识, 条目.创建时间, 条目.文件数,
                                条目.有会话 ? "yes" : "no",
                                条目.类型)) {
                            释放缓冲(&数据);
                            return 输出失败(错误);
                        }
                        数量++;
                    }
                }
            }
            if (!换行) {
                break;
            }
            位置 += 行长 + 1;
        }
        释放缓冲(&数据);
    }

    if (数量 == 0) {
        文本列表 名称列表;
        初始化文本列表(&名称列表);
        DIR *目录 = opendir(状态->检查点目录);
        if (目录) {
            for (;;) {
                errno = 0;
                struct dirent *项 = readdir(目录);
                if (!项) {
                    break;
                }
                if (项->d_name[0] == '.' || !是安全名称(项->d_name)) {
                    continue;
                }
                char 路径[PATH_MAX];
                struct stat 状态信息;
                if (拼接路径(路径, sizeof(路径), 状态->检查点目录,
                             项->d_name) &&
                    lstat(路径, &状态信息) == 0 &&
                    S_ISDIR(状态信息.st_mode)) {
                    if (!添加文本(&名称列表, 项->d_name)) {
                        closedir(目录);
                        释放文本列表(&名称列表);
                        return 输出失败(错误);
                    }
                }
            }
            closedir(目录);
        }
        排序文本列表(&名称列表);
        for (size_t 索引 = 0; 索引 < 名称列表.长度; 索引++) {
            char 快照目录[PATH_MAX];
            char 元数据路径[PATH_MAX];
            if (!拼接路径(快照目录, sizeof(快照目录),
                          状态->检查点目录, 名称列表.项目[索引]) ||
                !拼接路径(元数据路径, sizeof(元数据路径), 快照目录,
                          元数据文件名)) {
                continue;
            }
            元数据 条目;
            if (!读取元数据(元数据路径, &条目)) {
                memset(&条目, 0, sizeof(条目));
            }
            if (数量 == 0 &&
                !缓冲追加字符串(输出, "检查点：\n")) {
                释放文本列表(&名称列表);
                return 输出失败(错误);
            }
            if (!缓冲追加格式(
                    输出, "  %s  %s  files=%lld  session=%s  %s\n",
                    名称列表.项目[索引], 条目.创建时间, 条目.文件数,
                    条目.有会话 ? "yes" : "no", 条目.类型)) {
                释放文本列表(&名称列表);
                return 输出失败(错误);
            }
            数量++;
        }
        释放文本列表(&名称列表);
    }
    if (数量 == 0) {
        if (!缓冲追加字符串(输出, "尚无检查点。\n")) {
            return 输出失败(错误);
        }
    }
    return AG_OK;
}

static int 列出分支内部(检查点状态 *状态, ag_buf *输出, ag_error *错误)
{
    if (!刷新工作区(状态, 错误)) {
        return 当前错误码(错误);
    }
    文本列表 名称列表;
    初始化文本列表(&名称列表);
    DIR *目录 = opendir(状态->分支目录);
    if (目录) {
        for (;;) {
            errno = 0;
            struct dirent *项 = readdir(目录);
            if (!项) {
                break;
            }
            if (项->d_name[0] == '.' || !是安全名称(项->d_name)) {
                continue;
            }
            char 路径[PATH_MAX];
            struct stat 状态信息;
            if (拼接路径(路径, sizeof(路径), 状态->分支目录,
                         项->d_name) &&
                lstat(路径, &状态信息) == 0 &&
                S_ISDIR(状态信息.st_mode)) {
                if (!添加文本(&名称列表, 项->d_name)) {
                    closedir(目录);
                    释放文本列表(&名称列表);
                    return 输出失败(错误);
                }
            }
        }
        closedir(目录);
    }
    排序文本列表(&名称列表);
    if (名称列表.长度 == 0) {
        释放文本列表(&名称列表);
        if (!缓冲追加字符串(输出, "尚无分支。\n")) {
            return 输出失败(错误);
        }
        return AG_OK;
    }
    if (!缓冲追加字符串(输出, "分支：\n")) {
        释放文本列表(&名称列表);
        return 输出失败(错误);
    }
    for (size_t 索引 = 0; 索引 < 名称列表.长度; 索引++) {
        char 分支根[PATH_MAX];
        char 元数据路径[PATH_MAX];
        元数据 条目;
        memset(&条目, 0, sizeof(条目));
        if (拼接路径(分支根, sizeof(分支根), 状态->分支目录,
                     名称列表.项目[索引]) &&
            拼接路径(元数据路径, sizeof(元数据路径), 分支根,
                      元数据文件名)) {
            读取元数据(元数据路径, &条目);
        }
        if (!缓冲追加格式(
                输出, "  %s  %s  files=%lld  session=%s\n",
                名称列表.项目[索引], 条目.创建时间, 条目.文件数,
                条目.有会话 ? "yes" : "no")) {
            释放文本列表(&名称列表);
            return 输出失败(错误);
        }
    }
    释放文本列表(&名称列表);
    return AG_OK;
}

static void 追加差异块(ag_buf *输出, const char *差异)
{
    if (!输出 || !差异) {
        return;
    }
    const char *位置 = 差异;
    while (*位置) {
        const char *换行 = strchr(位置, '\n');
        size_t 长度 = 换行 ? (size_t)(换行 - 位置) + 1 : strlen(位置);
        缓冲追加字符串(输出, "  | ");
        缓冲追加(输出, 位置, 长度);
        if (长度 == 0 || 位置[长度 - 1] != '\n') {
            缓冲追加字符(输出, '\n');
        }
        if (!换行) {
            break;
        }
        位置 += 长度;
    }
}

static void 统计与差异(const char *旧路径, const char *新路径,
                        const char *相对路径, size_t *增加, size_t *删除,
                        ag_buf *差异输出)
{
    *增加 = 0;
    *删除 = 0;
    ag_buf 旧内容;
    ag_buf 新内容;
    初始化缓冲(&旧内容);
    初始化缓冲(&新内容);
    ag_error 错误;
    bool 旧成功 = true;
    bool 新成功 = true;
    if (旧路径) {
        清空错误(&错误);
        旧成功 = 文件读取(旧路径, &旧内容, 16u * 1024u * 1024u, &错误);
    }
    if (新路径) {
        清空错误(&错误);
        新成功 = 文件读取(新路径, &新内容, 16u * 1024u * 1024u, &错误);
    }
    if (旧成功 && 新成功) {
        const char *旧 = 旧内容.数据 ? 旧内容.数据 : "";
        const char *新 = 新内容.数据 ? 新内容.数据 : "";
        统计统一差异行(旧, 旧内容.长度, 新, 新内容.长度, 增加, 删除);
        if (差异输出) {
            char *差异 = 生成统一差异(
                旧, 旧内容.长度, 新, 新内容.长度,
                相对路径, 4u * 1024u * 1024u);
            if (差异) {
                追加差异块(差异输出, 差异);
                free(差异);
            }
        }
    }
    释放缓冲(&旧内容);
    释放缓冲(&新内容);
}

static int 比较命令内部(检查点状态 *状态, ag_buf *输出, ag_error *错误,
                        bool 包含差异)
{
    if (!刷新工作区(状态, 错误)) {
        return 当前错误码(错误);
    }
    char 标识[AG_CKPT_NAME_BUFFER];
    if (!取最新检查点(状态, 状态->会话标识, 标识, sizeof(标识))) {
        if (!缓冲追加字符串(输出, "尚无检查点，无法比较。\n")) {
            return 输出失败(错误);
        }
        return AG_OK;
    }
    char 快照根[PATH_MAX];
    char 文件根[PATH_MAX];
    if (!拼接安全路径(快照根, sizeof(快照根), 状态->检查点目录, 标识,
                      错误) ||
        !无符号链接目录(快照根, 错误) ||
        !拼接安全路径(文件根, sizeof(文件根), 快照根, 快照子目录名,
                      错误) ||
        !无符号链接目录(文件根, 错误)) {
        return 当前错误码(错误);
    }

    文本列表 快照文件;
    文本列表 当前文件;
    初始化文本列表(&快照文件);
    初始化文本列表(&当前文件);
    if (!收集文件递归(文件根, "", 0, false, &快照文件, 错误) ||
        !收集文件递归(状态->工作区, "", 0, true, &当前文件, 错误)) {
        释放文本列表(&快照文件);
        释放文本列表(&当前文件);
        return 当前错误码(错误);
    }

    文本列表 新增;
    文本列表 修改;
    文本列表 删除;
    初始化文本列表(&新增);
    初始化文本列表(&修改);
    初始化文本列表(&删除);
    int 结果 = AG_OK;

    for (size_t 索引 = 0; 索引 < 快照文件.长度; 索引++) {
        char 快照路径[PATH_MAX];
        char 当前路径[PATH_MAX];
        if (!拼接安全路径(快照路径, sizeof(快照路径), 文件根,
                          快照文件.项目[索引], 错误) ||
            !拼接安全路径(当前路径, sizeof(当前路径), 状态->工作区,
                          快照文件.项目[索引], 错误)) {
            结果 = 当前错误码(错误);
            break;
        }
        struct stat 状态信息;
        if (lstat(当前路径, &状态信息) != 0) {
            if (errno == ENOENT) {
                if (!添加文本(&删除, 快照文件.项目[索引])) {
                    结果 = 输出失败(错误);
                    break;
                }
            } else {
                设置错误(错误, AG_ERR_IO, "lstat %s: %s", 当前路径,
                         strerror(errno));
                结果 = AG_ERR_IO;
                break;
            }
            continue;
        }
        if (!S_ISREG(状态信息.st_mode)) {
            if (!添加文本(&修改, 快照文件.项目[索引])) {
                结果 = 输出失败(错误);
                break;
            }
            continue;
        }
        bool 相同 = false;
        if (!文件内容相同(快照路径, 当前路径, &相同, 错误)) {
            结果 = 当前错误码(错误);
            break;
        }
        if (!相同 && !添加文本(&修改, 快照文件.项目[索引])) {
            结果 = 输出失败(错误);
            break;
        }
    }

    if (结果 == AG_OK) {
        for (size_t 索引 = 0; 索引 < 当前文件.长度; 索引++) {
            char 快照路径[PATH_MAX];
            if (!拼接安全路径(快照路径, sizeof(快照路径), 文件根,
                              当前文件.项目[索引], 错误)) {
                结果 = 当前错误码(错误);
                break;
            }
            struct stat 状态信息;
            if (lstat(快照路径, &状态信息) != 0) {
                if (errno == ENOENT) {
                    if (!添加文本(&新增, 当前文件.项目[索引])) {
                        结果 = 输出失败(错误);
                        break;
                    }
                } else {
                    设置错误(错误, AG_ERR_IO, "lstat %s: %s", 快照路径,
                             strerror(errno));
                    结果 = AG_ERR_IO;
                    break;
                }
            } else if (!S_ISREG(状态信息.st_mode)) {
                if (!添加文本(&新增, 当前文件.项目[索引])) {
                    结果 = 输出失败(错误);
                    break;
                }
            }
        }
    }

    if (结果 == AG_OK) {
        排序文本列表(&新增);
        排序文本列表(&修改);
        排序文本列表(&删除);
        if (!缓冲追加格式(输出, "工作区与最新检查点 %s 的差异：\n", 标识)) {
            结果 = 输出失败(错误);
        }
    }
    if (结果 == AG_OK && 新增.长度 + 修改.长度 + 删除.长度 == 0) {
        if (!缓冲追加字符串(输出, "  工作区与检查点一致。\n")) {
            结果 = 输出失败(错误);
        }
    }
    if (结果 == AG_OK && 新增.长度 > 0) {
        if (!缓冲追加字符串(输出, "新增：\n")) {
            结果 = 输出失败(错误);
        }
        for (size_t 索引 = 0; 结果 == AG_OK && 索引 < 新增.长度; 索引++) {
            char 当前路径[PATH_MAX];
            size_t 增加行 = 0;
            size_t 删除行 = 0;
            ag_buf 差异块;
            初始化缓冲(&差异块);
            if (snprintf(当前路径, sizeof(当前路径), "%s/%s",
                         状态->工作区, 新增.项目[索引]) <
                (int)sizeof(当前路径)) {
                统计与差异(NULL, 当前路径, 新增.项目[索引],
                            &增加行, &删除行,
                            包含差异 ? &差异块 : NULL);
            }
            bool 写入成功 = 缓冲追加格式(
                输出, "  + %s  +%zu -0\n", 新增.项目[索引], 增加行);
            if (写入成功 && 包含差异 && 差异块.长度 > 0) {
                写入成功 = 缓冲追加(输出, 差异块.数据, 差异块.长度);
            }
            释放缓冲(&差异块);
            if (!写入成功) {
                结果 = 输出失败(错误);
            }
        }
    }
    if (结果 == AG_OK && 修改.长度 > 0) {
        if (!缓冲追加字符串(输出, "修改：\n")) {
            结果 = 输出失败(错误);
        }
        for (size_t 索引 = 0; 结果 == AG_OK && 索引 < 修改.长度; 索引++) {
            char 快照路径[PATH_MAX];
            char 当前路径[PATH_MAX];
            size_t 增加行 = 0;
            size_t 删除行 = 0;
            ag_buf 差异块;
            初始化缓冲(&差异块);
            if (snprintf(快照路径, sizeof(快照路径), "%s/%s", 文件根,
                         修改.项目[索引]) < (int)sizeof(快照路径) &&
                snprintf(当前路径, sizeof(当前路径), "%s/%s",
                         状态->工作区, 修改.项目[索引]) <
                    (int)sizeof(当前路径)) {
                统计与差异(快照路径, 当前路径, 修改.项目[索引],
                            &增加行, &删除行,
                            包含差异 ? &差异块 : NULL);
            }
            bool 写入成功 = 缓冲追加格式(
                输出, "  M %s  +%zu -%zu\n", 修改.项目[索引],
                增加行, 删除行);
            if (写入成功 && 包含差异 && 差异块.长度 > 0) {
                写入成功 = 缓冲追加(输出, 差异块.数据, 差异块.长度);
            }
            释放缓冲(&差异块);
            if (!写入成功) {
                结果 = 输出失败(错误);
            }
        }
    }
    if (结果 == AG_OK && 删除.长度 > 0) {
        if (!缓冲追加字符串(输出, "删除：\n")) {
            结果 = 输出失败(错误);
        }
        for (size_t 索引 = 0; 结果 == AG_OK && 索引 < 删除.长度; 索引++) {
            char 快照路径[PATH_MAX];
            size_t 增加行 = 0;
            size_t 删除行 = 0;
            ag_buf 差异块;
            初始化缓冲(&差异块);
            if (snprintf(快照路径, sizeof(快照路径), "%s/%s", 文件根,
                         删除.项目[索引]) < (int)sizeof(快照路径)) {
                统计与差异(快照路径, NULL, 删除.项目[索引],
                            &增加行, &删除行,
                            包含差异 ? &差异块 : NULL);
            }
            bool 写入成功 = 缓冲追加格式(
                输出, "  - %s  +0 -%zu\n", 删除.项目[索引], 删除行);
            if (写入成功 && 包含差异 && 差异块.长度 > 0) {
                写入成功 = 缓冲追加(输出, 差异块.数据, 差异块.长度);
            }
            释放缓冲(&差异块);
            if (!写入成功) {
                结果 = 输出失败(错误);
            }
        }
    }

    释放文本列表(&新增);
    释放文本列表(&修改);
    释放文本列表(&删除);
    释放文本列表(&快照文件);
    释放文本列表(&当前文件);
    return 结果;
}

/* ---------- 工具日志 ---------- */

static void 计算摘要(const char *文本, size_t 上限, size_t *长度,
                      bool *已截断)
{
    if (!文本) {
        *长度 = 0;
        *已截断 = false;
        return;
    }
    size_t 总长度 = strlen(文本);
    if (总长度 <= 上限) {
        *长度 = 总长度;
        *已截断 = false;
        return;
    }
    size_t 截断 = 上限;
    while (截断 > 0 &&
           ((unsigned char)文本[截断] & 0xC0) == 0x80) {
        截断--;
    }
    *长度 = 截断;
    *已截断 = true;
}

static bool 记录工具调用(检查点状态 *状态, const ag_tool_hook_info *信息)
{
    ag_error 错误;
    清空错误(&错误);
    if (!刷新工作区(状态, &错误)) {
        写日志(AG_LOG_WARN, "checkpoint journal: %s", 错误.消息);
        return false;
    }
    const char *参数 = 信息 && 信息->参数JSON ? 信息->参数JSON : "{}";
    const char *结果 = 信息 && 信息->输出 && 信息->输出->文本
                           ? 信息->输出->文本
                           : "";
    size_t 参数长度 = 0;
    size_t 结果长度 = 0;
    bool 参数截断 = false;
    bool 结果截断 = false;
    计算摘要(参数, AG_CKPT_ARG_SUMMARY, &参数长度, &参数截断);
    计算摘要(结果, AG_CKPT_RESULT_SUMMARY, &结果长度, &结果截断);

    char 时间[AG_CKPT_TIME_MAX];
    当前ISO时间(时间, sizeof(时间));

    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        写日志(AG_LOG_WARN, "checkpoint journal: out of memory");
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    if (!根) {
        yyjson_mut_doc_free(文档);
        写日志(AG_LOG_WARN, "checkpoint journal: out of memory");
        return false;
    }
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "time", 时间);
    yyjson_mut_obj_add_str(文档, 根, "tool",
                          信息 && 信息->规格 && 信息->规格->名称
                              ? 信息->规格->名称
                              : "");
    yyjson_mut_obj_add_strn(文档, 根, "arguments", 参数, 参数长度);
    yyjson_mut_obj_add_bool(文档, 根, "arguments_truncated", 参数截断);
    yyjson_mut_obj_add_bool(文档, 根, "denied",
                            信息 ? 信息->拒绝 : false);
    if (信息 && 信息->拒绝) {
        yyjson_mut_obj_add_str(文档, 根, "reason", 信息->原因);
    }
    yyjson_mut_obj_add_strn(文档, 根, "result", 结果, 结果长度);
    yyjson_mut_obj_add_bool(文档, 根, "result_truncated", 结果截断);
    yyjson_mut_obj_add_bool(文档, 根, "is_error",
                            信息 && 信息->输出 ? 信息->输出->是错误 : false);
    bool 成功 = 写JSON行(状态->日志路径, 文档, &错误);
    yyjson_mut_doc_free(文档);
    if (!成功) {
        写日志(AG_LOG_WARN, "checkpoint journal: %s", 错误.消息);
    }
    return 成功;
}

/* ---------- 钩子 ---------- */

static uint64_t 指纹混合(uint64_t 值, const char *名称, off_t 大小,
                         const struct timespec *时间)
{
    for (const unsigned char *游标 = (const unsigned char *)名称;
         游标 && *游标; 游标++) {
        值 ^= *游标;
        值 *= 1099511628211ull;
    }
    值 ^= (uint64_t)大小;
    值 *= 1099511628211ull;
    值 ^= (uint64_t)时间->tv_sec;
    值 *= 1099511628211ull;
    值 ^= (uint64_t)时间->tv_nsec;
    值 *= 1099511628211ull;
    return 值;
}

static bool 计算指纹目录(const char *根, const char *路径, int 深度,
                         uint64_t *指纹, size_t *条目数)
{
    if (深度 > 64 || !指纹 || !条目数) {
        return false;
    }
    DIR *目录 = opendir(路径);
    if (!目录) {
        return true;
    }
    bool 成功 = true;
    struct dirent *项;
    while ((项 = readdir(目录)) != NULL) {
        if (strcmp(项->d_name, ".") == 0 ||
            strcmp(项->d_name, "..") == 0) {
            continue;
        }
        if (深度 == 0 && strcmp(项->d_name, 代理目录名) == 0) {
            continue;
        }
        if (跳过快照目录(项->d_name)) {
            continue;
        }
        char 子路径[PATH_MAX];
        if (!拼接路径(子路径, sizeof(子路径), 路径, 项->d_name)) {
            continue;
        }
        struct stat 信息;
        if (lstat(子路径, &信息) != 0 || S_ISLNK(信息.st_mode)) {
            continue;
        }
        if (++(*条目数) > 20000) {
            成功 = false;
            break;
        }
        if (S_ISDIR(信息.st_mode)) {
            if (!计算指纹目录(根, 子路径, 深度 + 1, 指纹, 条目数)) {
                成功 = false;
                break;
            }
        } else if (S_ISREG(信息.st_mode)) {
            const char *相对 = 子路径;
            size_t 根长 = strlen(根);
            if (strncmp(子路径, 根, 根长) == 0) {
                相对 = 子路径 + 根长;
                while (*相对 == '/') {
                    相对++;
                }
            }
            *指纹 = 指纹混合(*指纹, 相对, 信息.st_size,
                               &信息.st_mtim);
        }
    }
    closedir(目录);
    return 成功;
}

static bool 计算目录指纹(const char *工作区, uint64_t *指纹)
{
    if (!工作区 || !*工作区 || !指纹) {
        return false;
    }
    *指纹 = 1469598103934665603ull;
    size_t 条目数 = 0;
    return 计算指纹目录(工作区, 工作区, 0, 指纹, &条目数);
}

static bool 回合开始钩子(void *用户, const char *事件, void *载荷,
                         ag_error *错误)
{
    (void)事件;
    (void)载荷;
    (void)错误;
    (void)用户;
    ag_error 查找错误;
    清空错误(&查找错误);
    检查点状态 *状态 = 当前状态(&查找错误);
    if (!状态 || !状态->锁已就绪) {
        return true;
    }
    /* 工作区字符串会被另一会话的 刷新工作区 释放/替换；先复制到本地，
     * 指纹计算不能直接读状态->工作区。 */
    char *工作区 = NULL;
    pthread_mutex_lock(&状态->锁);
    if (状态->工作区) {
        工作区 = 复制文本(状态->工作区);
    }
    pthread_mutex_unlock(&状态->锁);
    if (!工作区) {
        return true;
    }
    uint64_t 指纹 = 0;
    bool 有指纹 = 计算目录指纹(工作区, &指纹);
    free(工作区);
    /* UI 是“每条用户消息对应一个自动检查点”。不能因为工作区没变就跳过
     * 创建，否则后续回合在长按菜单里找不到可回滚的检查点。 */
    ag_error 本地错误;
    清空错误(&本地错误);
    int64_t 开始 = 当前毫秒();
    pthread_mutex_lock(&状态->锁);
    int 结果 = 创建检查点内部(状态, NULL, "auto", NULL, &本地错误);
    if (结果 == AG_OK && 有指纹) {
        状态->工作区指纹 = 指纹;
        状态->有工作区指纹 = true;
    }
    pthread_mutex_unlock(&状态->锁);
    int64_t 耗时 = 当前毫秒() - 开始;
    if (结果 != AG_OK) {
        写日志(AG_LOG_WARN,
               "checkpoint auto snapshot failed after %lld ms: %s",
               (long long)耗时,
              本地错误.消息[0] ? 本地错误.消息 : "unknown error");
    } else if (耗时 > 1000) {
        写日志(AG_LOG_WARN,
               "checkpoint auto snapshot took %lld ms; workspace is large",
               (long long)耗时);
    }
    /* 自动快照失败不应阻断回合。 */
    return true;
}

static bool 工具后置钩子(void *用户, const char *事件, void *载荷,
                         ag_error *错误)
{
    (void)事件;
    (void)错误;
    (void)用户;
    if (!载荷) {
        return true;
    }
    ag_error 查找错误;
    清空错误(&查找错误);
    检查点状态 *状态 = 当前状态(&查找错误);
    if (!状态 || !状态->锁已就绪) {
        return true;
    }
    pthread_mutex_lock(&状态->锁);
    记录工具调用(状态, (const ag_tool_hook_info *)载荷);
    pthread_mutex_unlock(&状态->锁);
    return true;
}

/* ---------- 命令 ---------- */

static 检查点状态 *命令状态(ag_agent_domain *域, ag_error *错误)
{
    (void)域;
    const char *工作区 = 运行时工作区();
    /* 命令线程（UI 斜杠命令/execute_command）没有 TLS 工作区；此时
     * 用插件应用时的 workspace 服务解析，不能等第一次 turn-start 才
     * 初始化检查点状态。 */
    if (!工作区 || !*工作区 || strcmp(工作区, ".") == 0) {
        工作区 = 内置工作区(检查点上下文);
    }
    if (工作区 && *工作区) {
        return 确保状态(工作区, 错误);
    }
    /* 命令线程通常没有 TLS 工作区；只有一个检查点状态时沿用它。多个
     * 工作区并存时不能猜，否则会把一个项目回滚到另一个项目。 */
    pthread_mutex_lock(&全局状态锁);
    检查点状态 *状态 = 全局状态列表;
    bool 有多个 = 状态 && 状态->下一个;
    pthread_mutex_unlock(&全局状态锁);
    if (!状态) {
        设置错误(错误, AG_ERR_INVALID,
                 "checkpoint plugin is not initialized");
        return NULL;
    }
    if (有多个) {
        设置错误(错误, AG_ERR_BUSY,
                 "checkpoint workspace is ambiguous without runtime context");
        return NULL;
    }
    pthread_mutex_lock(&状态->锁);
    (void)刷新工作区(状态, 错误);
    pthread_mutex_unlock(&状态->锁);
    return 状态;
}

static void 准备参数(const char *参数, char *缓冲, size_t 容量, char **结果)
{
    if (!缓冲 || 容量 == 0) {
        if (结果) {
            *结果 = (char *)"";
        }
        return;
    }
    复制字符串(缓冲, 参数 ? 参数 : "", 容量);
    char *清理 = 去空白(缓冲);
    if (结果) {
        *结果 = 清理 ? 清理 : 缓冲;
    }
}

static int 检查点命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                      ag_buf *输出, ag_error *错误)
{
    (void)代理;
    检查点状态 *状态 = 命令状态(域, 错误);
    if (!状态) {
        return AG_ERR_INVALID;
    }
    char 缓冲[AG_CKPT_NAME_BUFFER * 2];
    char *名称 = NULL;
    准备参数(参数, 缓冲, sizeof(缓冲), &名称);
    pthread_mutex_lock(&状态->锁);
    int 结果 = 创建检查点内部(状态, 名称, "manual", 输出, 错误);
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 列出检查点命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                          ag_buf *输出, ag_error *错误)
{
    (void)代理;
    (void)参数;
    检查点状态 *状态 = 命令状态(域, 错误);
    if (!状态) {
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    int 结果 = 列出检查点内部(状态, 输出, 错误);
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 回滚命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                    ag_buf *输出, ag_error *错误)
{
    (void)代理;
    检查点状态 *状态 = 命令状态(域, 错误);
    if (!状态) {
        return AG_ERR_INVALID;
    }
    char 缓冲[AG_CKPT_NAME_BUFFER * 2];
    char *标识 = NULL;
    准备参数(参数, 缓冲, sizeof(缓冲), &标识);
    pthread_mutex_lock(&状态->锁);
    int 结果 = 回滚命令内部(状态, 标识, 输出, 错误);
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 变更命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                    ag_buf *输出, ag_error *错误)
{
    (void)代理;
    检查点状态 *状态 = 命令状态(域, 错误);
    if (!状态) {
        return AG_ERR_INVALID;
    }
    bool 包含差异 = 参数 && (strcmp(参数, "diff") == 0 ||
                              strcmp(参数, "--diff") == 0);
    pthread_mutex_lock(&状态->锁);
    int 结果 = 比较命令内部(状态, 输出, 错误, 包含差异);
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 分支命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                    ag_buf *输出, ag_error *错误)
{
    (void)代理;
    检查点状态 *状态 = 命令状态(域, 错误);
    if (!状态) {
        return AG_ERR_INVALID;
    }
    char 缓冲[AG_CKPT_NAME_BUFFER * 2];
    char *名称 = NULL;
    准备参数(参数, 缓冲, sizeof(缓冲), &名称);
    pthread_mutex_lock(&状态->锁);
    int 结果 = 保存分支内部(状态, 名称, 输出, 错误);
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 列出分支命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                        ag_buf *输出, ag_error *错误)
{
    (void)代理;
    (void)参数;
    检查点状态 *状态 = 命令状态(域, 错误);
    if (!状态) {
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    int 结果 = 列出分支内部(状态, 输出, 错误);
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 切换命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                    ag_buf *输出, ag_error *错误)
{
    (void)代理;
    检查点状态 *状态 = 命令状态(域, 错误);
    if (!状态) {
        return AG_ERR_INVALID;
    }
    char 缓冲[AG_CKPT_NAME_BUFFER * 2];
    char *名称 = NULL;
    准备参数(参数, 缓冲, sizeof(缓冲), &名称);
    pthread_mutex_lock(&状态->锁);
    int 结果 = 切换分支内部(状态, 名称, 输出, 错误);
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 分叉命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                    ag_buf *输出, ag_error *错误)
{
    (void)代理;
    检查点状态 *状态 = 命令状态(域, 错误);
    if (!状态) {
        return AG_ERR_INVALID;
    }
    char 参数副本[AG_CKPT_NAME_BUFFER * 2];
    snprintf(参数副本, sizeof(参数副本), "%s", 参数 ? 参数 : "");
    char *保存 = NULL;
    char *检查点名 = strtok_r(参数副本, " \t", &保存);
    while (保存 && (*保存 == ' ' || *保存 == '\t')) {
        保存++;
    }
    if (!检查点名 || !保存 || !*保存) {
        设置错误(错误, AG_ERR_INVALID,
                 "usage: fork-checkpoint <checkpoint> <name>");
        return AG_ERR_INVALID;
    }
    char *会话标题 = 保存;
    size_t 标题长度 = strlen(会话标题);
    while (标题长度 > 0 &&
           (会话标题[标题长度 - 1] == ' ' ||
            会话标题[标题长度 - 1] == '\t')) {
        会话标题[--标题长度] = '\0';
    }
    if (标题长度 == 0) {
        设置错误(错误, AG_ERR_INVALID, "fork name is empty");
        return AG_ERR_INVALID;
    }

    char 检查点标识[AG_CKPT_NAME_BUFFER];
    if (!清洗名称(检查点名, 检查点标识, AG_CKPT_NAME_MAX, 错误)) {
        return 当前错误码(错误);
    }

    pthread_mutex_lock(&状态->锁);
    int 结果 = AG_OK;
    if (!刷新工作区(状态, 错误)) {
        结果 = 当前错误码(错误);
        goto 完成;
    }
    char 源根[PATH_MAX];
    char 源会话[PATH_MAX];
    if (!拼接安全路径(源根, sizeof(源根), 状态->检查点目录, 检查点标识,
                      错误) ||
        !无符号链接目录(源根, 错误) ||
        !拼接安全路径(源会话, sizeof(源会话), 源根, 会话文件名, 错误)) {
        结果 = 当前错误码(错误);
        goto 完成;
    }
    ag_session_manager *管理器 = 查找会话管理器(状态->域);
    if (!管理器 || !管理器->操作 || !管理器->操作->从文件创建) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "session manager does not support conversation fork");
        结果 = AG_ERR_UNSUPPORTED;
        goto 完成;
    }
    char 新标识[AG_SESSION_ID_MAX];
    if (管理器->操作->从文件创建(管理器->状态, 源会话, 会话标题,
                                 新标识, sizeof(新标识), 错误) != AG_OK) {
        结果 = 当前错误码(错误);
        goto 完成;
    }
    if (输出 &&
        !缓冲追加格式(输出,
                      "已从检查点 %s 新建会话 %s（%s）。\n"
                      "工作区未改动；当前会话保留在会话列表。\n",
                      检查点标识, 新标识, 会话标题)) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        结果 = AG_ERR_NOMEM;
    }
完成:
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static void 检查点接口释放列表(ag_checkpoint_info *列表, size_t 数量)
{
    (void)数量;
    free(列表);
}

static int 检查点接口列出(void *用户, const char *工作区, const char *类型,
                          ag_checkpoint_info **输出, size_t *数量输出,
                          ag_error *错误)
{
    (void)用户;
    if (!输出 || !数量输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid checkpoint list request");
        return AG_ERR_INVALID;
    }
    *输出 = NULL;
    *数量输出 = 0;
    检查点状态 *状态 = 确保状态(工作区, 错误);
    if (!状态) {
        return 当前错误码(错误);
    }
    const char *目录 = 类型 && strcmp(类型, "branches") == 0
                           ? 状态->分支目录
                           : 状态->检查点目录;
    if (!目录 || !*目录) {
        设置错误(错误, AG_ERR_INVALID, "checkpoint directory unavailable");
        return AG_ERR_INVALID;
    }
    ag_checkpoint_info *列表 = NULL;
    size_t 数量 = 0;
    size_t 容量 = 0;
    pthread_mutex_lock(&状态->锁);
    DIR *句柄 = opendir(目录);
    if (!句柄) {
        pthread_mutex_unlock(&状态->锁);
        return AG_OK;
    }
    struct dirent *项目;
    while ((项目 = readdir(句柄)) != NULL) {
        if (项目->d_name[0] == '.' || !是安全名称(项目->d_name)) {
            continue;
        }
        char 项目路径[PATH_MAX];
        struct stat 信息;
        if (snprintf(项目路径, sizeof(项目路径), "%s/%s", 目录,
                     项目->d_name) >= (int)sizeof(项目路径) ||
            lstat(项目路径, &信息) != 0 || !S_ISDIR(信息.st_mode)) {
            continue;
        }
        char 元路径[PATH_MAX];
        if (snprintf(元路径, sizeof(元路径), "%s/meta.json", 项目路径) >=
            (int)sizeof(元路径)) {
            continue;
        }
        元数据 条目;
        if (!读取元数据(元路径, &条目)) {
            continue;
        }
        bool 有轮次 = 条目.有轮次;
        long long 轮次数 = 条目.轮次数;
        if (!有轮次 && 条目.有会话) {
            char 会话路径[PATH_MAX];
            if (snprintf(会话路径, sizeof(会话路径), "%s/session.jsonl",
                         项目路径) < (int)sizeof(会话路径)) {
                轮次数 = 统计用户消息数(会话路径);
                有轮次 = true;
            }
        }
        if (数量 == 容量) {
            size_t 新容量 = 容量 ? 容量 * 2 : 16;
            ag_checkpoint_info *新列表 = 重新分配内存(
                列表, 新容量 * sizeof(*新列表));
            if (!新列表) {
                break;
            }
            列表 = 新列表;
            容量 = 新容量;
        }
        memset(&列表[数量], 0, sizeof(列表[数量]));
        复制字符串(列表[数量].标识, 项目->d_name,
                    sizeof(列表[数量].标识));
        复制字符串(列表[数量].类型,
                    条目.类型[0] ? 条目.类型
                                  : (strcmp(类型 ? 类型 : "", "branches") == 0
                                         ? "branch" : "checkpoint"),
                    sizeof(列表[数量].类型));
        复制字符串(列表[数量].创建时间, 条目.创建时间,
                    sizeof(列表[数量].创建时间));
        列表[数量].文件数 = 条目.文件数;
        列表[数量].有会话 = 条目.有会话;
        复制字符串(列表[数量].会话标识, 条目.会话标识,
                    sizeof(列表[数量].会话标识));
        列表[数量].轮次数 = 轮次数;
        列表[数量].有轮次 = 有轮次;
        数量++;
    }
    closedir(句柄);
    pthread_mutex_unlock(&状态->锁);
    *输出 = 列表;
    *数量输出 = 数量;
    return AG_OK;
}

static const ag_checkpoint_ops 检查点接口操作 = {
    .列出 = 检查点接口列出,
    .释放列表 = 检查点接口释放列表,
};

static const ag_checkpoint_binding 检查点接口绑定 = {
    .操作 = &检查点接口操作,
    .状态 = NULL,
};

static const ag_command_spec 命令列表[] = {
    {.名称 = "checkpoint", .描述 = "创建检查点，参数为可选名称", .执行 = 检查点命令},
    {.名称 = "checkpoints", .描述 = "列出检查点", .执行 = 列出检查点命令},
    {.名称 = "rollback", .描述 = "回滚到指定或最新检查点", .执行 = 回滚命令},
    {.名称 = "changes", .描述 = "比较最新检查点与当前工作区", .执行 = 变更命令},
    {.名称 = "branch", .描述 = "保存当前工作区与会话为命名分支", .执行 = 分支命令},
    {.名称 = "branches", .描述 = "列出分支", .执行 = 列出分支命令},
    {.名称 = "switch", .描述 = "切换到命名分支", .执行 = 切换命令},
    {.名称 = "fork-checkpoint", .描述 = "从检查点在同一工作区新建会话", .执行 = 分叉命令},
};

/* ---------- 插件注册 ---------- */

static void 检查点全部清理(void *用户)
{
    (void)用户;
    pthread_mutex_lock(&全局状态锁);
    检查点状态 *状态 = 全局状态列表;
    全局状态列表 = NULL;
    pthread_mutex_unlock(&全局状态锁);
    while (状态) {
        检查点状态 *下一个 = 状态->下一个;
        状态->下一个 = NULL;
        销毁状态(状态);
        状态 = 下一个;
    }
    检查点上下文 = 0;
}

int 注册检查点能力(ag_context 上下文, ag_error *错误)
{
    if (!上下文) {
        设置错误(错误, AG_ERR_INVALID, "missing plugin context");
        return AG_ERR_INVALID;
    }
    检查点上下文 = 上下文;
    检查点状态 *状态 = 确保状态(内置工作区(上下文), 错误);
    if (!状态) {
        检查点上下文 = 0;
        return 当前错误码(错误);
    }
    int 结果码 = 添加上下文清理(上下文, 检查点全部清理, NULL, 错误);
    if (结果码 != AG_OK) {
        检查点全部清理(NULL);
        return 结果码;
    }
    结果码 = 添加上下文接口(上下文, "checkpoints", &检查点接口绑定, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    for (size_t 索引 = 0; 索引 < AG_ARRAY_LEN(命令列表); 索引++) {
        结果码 = 添加上下文命令(状态->域, &命令列表[索引], 错误);
        if (结果码 != AG_OK) {
            return 结果码;
        }
    }
    结果码 = 添加上下文钩子(上下文, "agent/turn-start", 回合开始钩子,
                            NULL, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    结果码 = 添加上下文钩子(上下文, "tools/post-execute", 工具后置钩子,
                            NULL, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    return AG_OK;
}

static const char *const 依赖列表[] = {
    "workspace",
    "agent.domain",
    NULL,
};

static int 检查点插件应用(ag_context 上下文, const char *配置JSON,
                          ag_error *错误)
{
    (void)配置JSON;
    return 注册检查点能力(上下文, 错误);
}

const ag_plugin_v2 ag_plugin_checkpoints = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "checkpoints",
    .名称 = "Checkpoints",
    .版本 = "1.0.0",
    .描述 = "Automatic turn checkpoints, tool journal, rollback, diffs, "
            "and named workspace branches.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 依赖列表,
    .应用 = 检查点插件应用,
};
