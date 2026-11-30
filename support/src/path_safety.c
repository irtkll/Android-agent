#include "agent/path_safety.h"

#include "插件宿主/util.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool 路径在根内(const char *根, const char *路径)
{
    size_t 数量 = strlen(根);
    if (!数量) {
        return false;
    }
    if (strcmp(根, "/") == 0) {
        return 路径[0] == '/';
    }
    if (strncmp(根, 路径, 数量) != 0) {
        return false;
    }
    return 路径[数量] == '\0' || 路径[数量] == '/';
}

static bool 规范化绝对路径(const char *路径, char *输出, size_t 容量)
{
    if (!路径 || 路径[0] != '/') {
        return false;
    }
    char 临时[PATH_MAX * 2];
    if (strlen(路径) >= sizeof(临时)) {
        return false;
    }
    复制字符串(临时, 路径, sizeof(临时));

    size_t 输出长度 = 1;
    if (输出长度 + 1 >= 容量) {
        return false;
    }
    输出[0] = '/';
    输出[1] = '\0';

    char *保存指针 = NULL;
    for (char *部分 = strtok_r(临时, "/", &保存指针); 部分; 部分 = strtok_r(NULL, "/", &保存指针)) {
        if (strcmp(部分, ".") == 0 || *部分 == '\0') {
            continue;
        }
        if (strcmp(部分, "..") == 0) {
            while (输出长度 > 1 && 输出[输出长度 - 1] != '/') {
                输出长度--;
            }
            if (输出长度 > 1) {
                输出长度--;
            }
            if (输出长度 == 0) {
                输出[输出长度++] = '/';
            }
            输出[输出长度] = '\0';
            continue;
        }
        size_t 部分长度 = strlen(部分);
        if (输出长度 > 1) {
            if (输出长度 + 1 >= 容量) {
                return false;
            }
            输出[输出长度++] = '/';
        }
        if (输出长度 + 部分长度 >= 容量) {
            return false;
        }
        memcpy(输出 + 输出长度, 部分, 部分长度);
        输出长度 += 部分长度;
        输出[输出长度] = '\0';
    }
    if (输出长度 == 0) {
        输出[输出长度++] = '/';
        输出[输出长度] = '\0';
    }
    return true;
}

/* 目标不存在时只校验了“最深已存在祖先”。如果尾部某一级是悬空符号链接，
 * realpath 也会返回 ENOENT，必须再逐级 lstat 拒绝符号链接，否则
 * open(O_CREAT) 会跟随链接写到根外。 */
static bool 尾部组件无符号链接(const char *完整路径, const char *基准,
                                ag_error *错误)
{
    if (!完整路径 || !基准) {
        return false;
    }
    size_t 基准长度 = strlen(基准);
    if (strncmp(完整路径, 基准, 基准长度) != 0) {
        return false;
    }
    const char *游标 = 完整路径 + 基准长度;
    if (*游标 == '/') {
        游标++;
    }
    char 当前[PATH_MAX];
    if (复制字符串(当前, 基准, sizeof(当前)) >= sizeof(当前)) {
        return false;
    }
    while (*游标) {
        const char *斜杠 = strchr(游标, '/');
        size_t 长度 = 斜杠 ? (size_t)(斜杠 - 游标) : strlen(游标);
        if (长度 == 0) {
            游标 += 1;
            continue;
        }
        size_t 已有 = strlen(当前);
        if (已有 + 1 + 长度 >= sizeof(当前)) {
            设置错误(错误, AG_ERR_LIMIT, "path too long");
            return false;
        }
        if (已有 > 1 || (已有 == 1 && 当前[0] != '/')) {
            当前[已有++] = '/';
        } else if (已有 == 1 && 当前[0] == '/') {
            /* 根已经以 '/' 结尾，不再重复。 */
        }
        memcpy(当前 + 已有, 游标, 长度);
        当前[已有 + 长度] = '\0';
        struct stat 信息;
        if (lstat(当前, &信息) == 0) {
            if (S_ISLNK(信息.st_mode)) {
                设置错误(错误, AG_ERR_PERMISSION,
                         "path contains symlink: %s", 当前);
                return false;
            }
        } else if (errno != ENOENT) {
            设置错误(错误, AG_ERR_IO, "lstat %s: %s", 当前,
                     strerror(errno));
            return false;
        } else {
            /* 这一级还不存在；后续路径无法在不创建父目录的情况下打开。 */
            break;
        }
        游标 += 长度;
        if (*游标 == '/') {
            游标++;
        }
    }
    return true;
}

#if defined(__linux__)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef RESOLVE_BENEATH
#define RESOLVE_BENEATH 0x08
#endif
#ifndef RESOLVE_NO_MAGICLINKS
#define RESOLVE_NO_MAGICLINKS 0x02
#endif

struct ag_open_how {
    uint64_t 标志;
    uint64_t 模式;
    uint64_t 解析;
};
#endif

/* 把根和输入都规范成绝对路径，并确认结果在根内。 */
static bool 规范根内路径(const char *根目录, const char *路径,
                          char *根规范, char *规范, ag_error *错误)
{
    if (!根目录 || !根规范 || !规范) {
        设置错误(错误, AG_ERR_INVALID, "invalid path");
        return false;
    }
    char 根真实[PATH_MAX];
    if (!realpath(根目录, 根真实)) {
        设置错误(错误, AG_ERR_IO, "root unavailable: %s", strerror(errno));
        return false;
    }
    if (!规范化绝对路径(根真实, 根规范, PATH_MAX)) {
        设置错误(错误, AG_ERR_INVALID, "invalid root path");
        return false;
    }
    char 候选[PATH_MAX];
    if (!路径 || !*路径) {
        复制字符串(候选, 根规范, sizeof(候选));
    } else if (路径[0] == '/') {
        if (复制字符串(候选, 路径, sizeof(候选)) >= sizeof(候选)) {
            设置错误(错误, AG_ERR_LIMIT, "path too long");
            return false;
        }
    } else if (!拼接路径(候选, sizeof(候选), 根规范, 路径)) {
        设置错误(错误, AG_ERR_INVALID, "path too long");
        return false;
    }
    if (!规范化绝对路径(候选, 规范, PATH_MAX)) {
        设置错误(错误, AG_ERR_INVALID, "invalid path");
        return false;
    }
    if (!路径在根内(根规范, 规范)) {
        设置错误(错误, AG_ERR_PERMISSION, "path escapes root: %s", 路径);
        return false;
    }
    return true;
}

/* openat2 不可用时的逐级回退：每一级都 O_NOFOLLOW，避免中间符号链接
 * 把路径带出根目录。 */
static int 逐级安全打开(int 根fd, const char *相对, int 标志, mode_t 模式,
                         ag_error *错误)
{
    if (!相对 || !*相对) {
        相对 = ".";
    }
    int 目录fd = fcntl(根fd, F_DUPFD_CLOEXEC, 3);
    if (目录fd < 0) {
        设置错误(错误, AG_ERR_IO, "dup root: %s", strerror(errno));
        return -1;
    }
    const char *游标 = 相对;
    for (;;) {
        const char *斜杠 = strchr(游标, '/');
        size_t 长度 = 斜杠 ? (size_t)(斜杠 - 游标) : strlen(游标);
        if (长度 == 0) {
            if (!斜杠) {
                break;
            }
            游标 = 斜杠 + 1;
            continue;
        }
        if (长度 >= NAME_MAX + 1 ||
            (长度 == 2 && 游标[0] == '.' && 游标[1] == '.')) {
            设置错误(错误, AG_ERR_PERMISSION, "invalid path component");
            close(目录fd);
            return -1;
        }
        char 组件[NAME_MAX + 1];
        memcpy(组件, 游标, 长度);
        组件[长度] = '\0';
        int 下一 = 0;
        if (斜杠) {
            下一 = openat(目录fd, 组件,
                          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        } else {
            下一 = openat(目录fd, 组件,
                          标志 | O_CLOEXEC | O_NOFOLLOW, 模式);
        }
        if (下一 < 0) {
            int 状态 = (errno == ELOOP || errno == ENOTDIR ||
                        errno == EXDEV)
                           ? AG_ERR_PERMISSION
                           : AG_ERR_IO;
            设置错误(错误, (ag_status)状态, "open %s: %s", 相对,
                     strerror(errno));
            close(目录fd);
            return -1;
        }
        close(目录fd);
        目录fd = 下一;
        if (!斜杠) {
            break;
        }
        游标 = 斜杠 + 1;
    }
    return 目录fd;
}

static int 打开根内路径(int 根fd, const char *相对, int 标志, mode_t 模式,
                         ag_error *错误)
{
#ifdef O_NONBLOCK
    /* 防止 FIFO/设备节点让工具线程永久阻塞；普通文件无副作用。 */
    标志 |= O_NONBLOCK;
#endif
#if defined(__linux__) && defined(__NR_openat2)
    struct ag_open_how 方式 = {
        .标志 = (uint64_t)(标志 | O_CLOEXEC),
        .模式 = (uint64_t)模式,
        .解析 = RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS,
    };
    int 描述符 = (int)syscall(__NR_openat2, 根fd, 相对, &方式,
                              sizeof(方式));
    if (描述符 >= 0) {
        return 描述符;
    }
    if (errno != ENOSYS && errno != EINVAL) {
        int 状态 = (errno == EXDEV || errno == ELOOP ||
                    errno == ENOTDIR)
                       ? AG_ERR_PERMISSION
                       : AG_ERR_IO;
        设置错误(错误, (ag_status)状态, "openat2 %s: %s", 相对,
                 strerror(errno));
        return -1;
    }
#endif
    return 逐级安全打开(根fd, 相对, 标志, 模式, 错误);
}

int 安全打开路径(const char *根目录, const char *路径, int 标志,
                  mode_t 模式, ag_error *错误)
{
    char 根规范[PATH_MAX];
    char 规范[PATH_MAX];
    if (!规范根内路径(根目录, 路径, 根规范, 规范, 错误)) {
        return -1;
    }
    int 根fd = open(根规范, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (根fd < 0) {
        设置错误(错误, AG_ERR_IO, "open root %s: %s", 根规范,
                 strerror(errno));
        return -1;
    }
    const char *相对 = 规范 + strlen(根规范);
    while (*相对 == '/') {
        相对++;
    }
    if (!*相对) {
        相对 = ".";
    }
    int 描述符 = 打开根内路径(根fd, 相对, 标志, 模式, 错误);
    close(根fd);
    return 描述符;
}

bool 安全读取文件(const char *根目录, const char *路径, ag_buf *输出,
                  size_t 上限, bool *截断, ag_error *错误)
{
    if (!输出) {
        return false;
    }
    if (截断) {
        *截断 = false;
    }
    if (上限 == 0) {
        上限 = 1;
    }
    int 描述符 = 安全打开路径(根目录, 路径, O_RDONLY, 0, 错误);
    if (描述符 < 0) {
        return false;
    }
    struct stat 信息;
    if (fstat(描述符, &信息) != 0 || !S_ISREG(信息.st_mode)) {
        设置错误(错误, AG_ERR_INVALID, "%s is not a regular file",
                 路径 ? 路径 : "");
        close(描述符);
        return false;
    }
    bool 超出 = (uint64_t)信息.st_size > (uint64_t)上限;
    if (截断) {
        *截断 = 超出;
    }
    重置缓冲(输出);
    char 块[64u * 1024u];
    for (;;) {
        if (输出->长度 >= 上限) {
            if (截断) {
                *截断 = true;
            }
            break;
        }
        size_t 要读 = 上限 - 输出->长度;
        if (要读 > sizeof(块)) {
            要读 = sizeof(块);
        }
        ssize_t 数量 = read(描述符, 块, 要读);
        if (数量 < 0) {
            if (errno == EINTR) {
                continue;
            }
            设置错误(错误, AG_ERR_IO, "read %s: %s",
                     路径 ? 路径 : "", strerror(errno));
            close(描述符);
            return false;
        }
        if (数量 == 0) {
            break;
        }
        if (!缓冲追加(输出, 块, (size_t)数量)) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory reading %s",
                     路径 ? 路径 : "");
            close(描述符);
            return false;
        }
    }
    close(描述符);
    return true;
}

bool 安全原子写文件(const char *根目录, const char *路径,
                    const void *数据, size_t 长度, ag_error *错误)
{
    char 根规范[PATH_MAX];
    char 规范[PATH_MAX];
    if (!规范根内路径(根目录, 路径, 根规范, 规范, 错误)) {
        return false;
    }
    char 父[PATH_MAX];
    复制字符串(父, 规范, sizeof(父));
    char *斜杠 = strrchr(父, '/');
    if (!斜杠) {
        设置错误(错误, AG_ERR_INVALID, "invalid target path");
        return false;
    }
    char 名称[NAME_MAX + 1];
    if (复制字符串(名称, 斜杠 + 1, sizeof(名称)) >= sizeof(名称) ||
        !名称[0] || strcmp(名称, ".") == 0 ||
        strcmp(名称, "..") == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid target name");
        return false;
    }
    if (斜杠 == 父) {
        父[1] = '\0';
    } else {
        *斜杠 = '\0';
    }
    int 父fd = 安全打开路径(根目录, 父, O_RDONLY | O_DIRECTORY, 0, 错误);
    if (父fd < 0) {
        return false;
    }
    static _Atomic unsigned 计数;
    char 临时[64];
    int 临时fd = -1;
    for (int 尝试 = 0; 尝试 < 64; 尝试++) {
        unsigned 序号 = atomic_fetch_add(&计数, 1);
        snprintf(临时, sizeof(临时), ".agent-tmp-%ld-%u",
                 (long)getpid(), 序号);
        临时fd = 打开根内路径(父fd, 临时,
                              O_WRONLY | O_CREAT | O_EXCL, 0600, 错误);
        if (临时fd >= 0) {
            break;
        }
        if (errno != EEXIST) {
            close(父fd);
            return false;
        }
    }
    if (临时fd < 0) {
        设置错误(错误, AG_ERR_IO, "cannot create temporary file");
        close(父fd);
        return false;
    }
    bool 成功 = true;
    const unsigned char *游标 = (const unsigned char *)数据;
    size_t 偏移 = 0;
    while (偏移 < 长度) {
        ssize_t 写入 = write(临时fd, 游标 + 偏移, 长度 - 偏移);
        if (写入 < 0) {
            if (errno == EINTR) {
                continue;
            }
            成功 = false;
            break;
        }
        偏移 += (size_t)写入;
    }
    if (成功 && fsync(临时fd) != 0) {
        成功 = false;
    }
    if (close(临时fd) != 0) {
        成功 = false;
    }
    if (成功 && renameat(父fd, 临时, 父fd, 名称) != 0) {
        成功 = false;
    }
    if (成功) {
        (void)fsync(父fd);
    } else {
        unlinkat(父fd, 临时, 0);
        设置错误(错误, AG_ERR_IO, "atomic write %s failed", 路径);
    }
    close(父fd);
    return 成功;
}

bool 解析路径(const char *根目录, const char *路径,
                     char *输出, size_t 容量, ag_error *错误)
{
    if (!根目录 || !输出 || 容量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid path");
        return false;
    }
    char 根真实路径[PATH_MAX];
    if (!realpath(根目录, 根真实路径)) {
        设置错误(错误, AG_ERR_IO, "root unavailable: %s", strerror(errno));
        return false;
    }
    char 根规范路径[PATH_MAX];
    if (!规范化绝对路径(根真实路径, 根规范路径, sizeof(根规范路径))) {
        设置错误(错误, AG_ERR_INVALID, "invalid root path");
        return false;
    }

    char 候选路径[PATH_MAX];
    if (!路径 || !*路径) {
        复制字符串(候选路径, 根规范路径, sizeof(候选路径));
    } else if (路径[0] == '/') {
        if (复制字符串(候选路径, 路径, sizeof(候选路径)) >=
            sizeof(候选路径)) {
            设置错误(错误, AG_ERR_LIMIT, "path too long");
            return false;
        }
    } else if (!拼接路径(候选路径, sizeof(候选路径), 根规范路径, 路径)) {
        设置错误(错误, AG_ERR_INVALID, "path too long");
        return false;
    }

    char 规范路径[PATH_MAX];
    if (!规范化绝对路径(候选路径, 规范路径, sizeof(规范路径))) {
        设置错误(错误, AG_ERR_INVALID, "invalid path");
        return false;
    }
    if (!路径在根内(根规范路径, 规范路径)) {
        设置错误(错误, AG_ERR_PERMISSION, "path escapes root: %s", 路径);
        return false;
    }

    char 解析结果[PATH_MAX];
    if (realpath(规范路径, 解析结果)) {
        if (!路径在根内(根规范路径, 解析结果)) {
            设置错误(错误, AG_ERR_PERMISSION, "path escapes root: %s", 路径);
            return false;
        }
        if (复制字符串(输出, 解析结果, 容量) >= 容量) {
            设置错误(错误, AG_ERR_LIMIT, "resolved path too long");
            return false;
        }
        return true;
    }

    if (errno != ENOENT) {
        设置错误(错误, AG_ERR_IO, "realpath %s: %s", 规范路径, strerror(errno));
        return false;
    }

    /* The target may not exist yet. Verify the deepest existing ancestor so a
     * symlinked parent cannot redirect a new file outside the root. */
    char 祖先路径[PATH_MAX];
    复制字符串(祖先路径, 规范路径, sizeof(祖先路径));
    char 尾部[PATH_MAX] = "";
    for (;;) {
        char *斜杠 = strrchr(祖先路径, '/');
        if (!斜杠 || 斜杠 == 祖先路径) {
            break;
        }
        char 名称[PATH_MAX];
        复制字符串(名称, 斜杠 + 1, sizeof(名称));
        *斜杠 = '\0';
        if (realpath(祖先路径, 解析结果)) {
            if (!路径在根内(根规范路径, 解析结果)) {
                设置错误(错误, AG_ERR_PERMISSION, "path escapes root: %s", 路径);
                return false;
            }
            ag_buf 完整;
            初始化缓冲(&完整);
            bool 拼接成功 = 缓冲追加字符串(&完整, 解析结果) &&
                            缓冲追加字符(&完整, '/') &&
                            缓冲追加字符串(&完整, 名称);
            if (拼接成功 && 尾部[0]) {
                拼接成功 = 缓冲追加字符(&完整, '/') &&
                          缓冲追加字符串(&完整, 尾部);
            }
            if (!拼接成功 || 完整.长度 >= 容量) {
                释放缓冲(&完整);
                设置错误(错误, AG_ERR_INVALID, "path too long");
                return false;
            }
            if (!尾部组件无符号链接(完整.数据, 解析结果, 错误)) {
                释放缓冲(&完整);
                return false;
            }
            复制字符串(输出, 完整.数据, 容量);
            释放缓冲(&完整);
            return true;
        }
        ag_buf 新尾部;
        初始化缓冲(&新尾部);
        if (尾部[0]) {
            缓冲追加字符串(&新尾部, 名称);
            缓冲追加字符(&新尾部, '/');
            缓冲追加字符串(&新尾部, 尾部);
        } else {
            缓冲追加字符串(&新尾部, 名称);
        }
        if (新尾部.长度 >= sizeof(尾部)) {
            释放缓冲(&新尾部);
            设置错误(错误, AG_ERR_INVALID, "path too long");
            return false;
        }
        复制字符串(尾部, 新尾部.数据, sizeof(尾部));
        释放缓冲(&新尾部);
    }

    设置错误(错误, AG_ERR_IO, "cannot resolve path: %s", 路径);
    return false;
}
