/*
 * Android 执行垫片（LD_PRELOAD）。
 *
 * targetSdk >= 29 的 App 不能对本应用数据目录里的文件做 execve，但系统
 * 允许把数据文件交给 /system/bin/linker64 通过 mmap 加载。这个垫片拦截
 * 工具链进程的 exec* 系调用：
 *   - ELF 文件改走 linker64（动态加载，不需要 execve 数据文件）；
 *   - 脚本交给 /system/bin/sh 读取执行（sh 只需读权限）；
 *   - Termux 绝对前缀映射到当前包根，兼容预编译包的 shebang / 子进程路径。
 *
 * 只接管 AG_EXEC_ROOT 之下的路径，系统二进制和普通命令不受影响。
 * 子进程继承 LD_PRELOAD，因此编译器、make、git helper 的再派生也会被接管。
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(__LP64__)
#define 动态链接器 "/system/bin/linker64"
#else
#define 动态链接器 "/system/bin/linker"
#endif

#define 悬空深度 8

extern char **environ;

#if defined(__GNUC__)
#define 导出 __attribute__((visibility("default")))
#else
#define 导出
#endif

/* Termux 预编译包把前缀写死在 shebang 和程序里；安装到 App 私有目录后
 * 用 AG_PACKAGE_PREFIX 顶替这个字面前缀。 */
static const char 默认工具链前缀[] = "/data/data/com.termux/files/usr";

static int 执行入口(const char *路径, char *const 参数[],
                    char *const 环境[], int 深度);

static int 直接执行(const char *路径, char *const 参数[],
                    char *const 环境[])
{
    return (int)syscall(SYS_execve, 路径, 参数, 环境);
}

/* 把路径里的旧前缀替换成新前缀；无需替换时直接返回原指针。 */
static const char *映射前缀(const char *路径, char *缓冲, size_t 大小)
{
    const char *旧 = getenv("AG_TERMUX_PREFIX");
    const char *新 = getenv("AG_PACKAGE_PREFIX");
    if (!旧) {
        旧 = 默认工具链前缀;
    }
    if (!路径 || !新 || !*新 || !*旧) {
        return 路径;
    }
    size_t 旧长 = strlen(旧);
    while (旧长 > 0 && 旧[旧长 - 1] == '/') {
        旧长--;
    }
    if (strncmp(路径, 旧, 旧长) != 0) {
        return 路径;
    }
    char 下一个 = 路径[旧长];
    if (下一个 != '\0' && 下一个 != '/') {
        return 路径;
    }
    const char *剩余 = 路径 + 旧长;
    int 长度 = snprintf(缓冲, 大小, "%s%s", 新, 剩余);
    if (长度 < 0 || (size_t)长度 >= 大小) {
        return 路径;
    }
    return 缓冲;
}

static bool 路径在根内(const char *路径, const char *根)
{
    if (!根 || !*根 || !路径 || !*路径) {
        return false;
    }
    /* App 数据目录常有两个别名（/data/user/0 与 /data/data）；realpath
     * 会把目标解析成后一种，根目录也必须做同样归一化。 */
    char 根实际[PATH_MAX];
    if (realpath(根, 根实际)) {
        根 = 根实际;
    }
    char 实际[PATH_MAX];
    const char *用于 = 路径;
    if (realpath(路径, 实际)) {
        用于 = 实际;
    }
    size_t 根长 = strlen(根);
    while (根长 > 0 && 根[根长 - 1] == '/') {
        根长--;
    }
    if (根长 == 0 || strncmp(用于, 根, 根长) != 0) {
        return false;
    }
    return 用于[根长] == '\0' || 用于[根长] == '/';
}

static bool 在工具链内(const char *路径)
{
    /* 工具链包根之外，workspace 里的编译产物/venv 也交给垫片处理；
     * 两者都是 App 私有目录。 */
    return 路径在根内(路径, getenv("AG_EXEC_ROOT")) ||
           路径在根内(路径, getenv("AG_EXEC_WORKSPACE"));
}

/* 0 = 不认识，1 = ELF，2 = 带 #! 的脚本，并把首行写进 行。 */
static int 识别文件(const char *路径, char *行, size_t 行大小)
{
    int 描述符 = open(路径, O_RDONLY | O_CLOEXEC);
    if (描述符 < 0) {
        return 0;
    }
    unsigned char 头[4];
    ssize_t 读取 = read(描述符, 头, sizeof(头));
    if (读取 >= 4 && 头[0] == 0x7f && 头[1] == 'E' && 头[2] == 'L' &&
        头[3] == 'F') {
        close(描述符);
        return 1;
    }
    if (读取 >= 2 && 头[0] == '#' && 头[1] == '!') {
        if (lseek(描述符, 0, SEEK_SET) == 0 && 行大小 > 1) {
            size_t 已读 = 0;
            while (已读 + 1 < 行大小) {
                char 字符;
                if (read(描述符, &字符, 1) != 1) {
                    break;
                }
                行[已读++] = 字符;
                if (字符 == '\n') {
                    break;
                }
            }
            行[已读] = '\0';
        }
        close(描述符);
        return 2;
    }
    close(描述符);
    return 0;
}

static int 执行ELF(const char *路径, char *const 参数[],
                   char *const 环境[])
{
    /* linker64 只接受绝对路径；调用方常用 "./a.out"。 */
    char 绝对[PATH_MAX];
    const char *目标 = 路径;
    if (路径 && 路径[0] != '/') {
        if (realpath(路径, 绝对)) {
            目标 = 绝对;
        } else {
            char 当前[PATH_MAX];
            if (getcwd(当前, sizeof(当前))) {
                int 长度 = snprintf(绝对, sizeof(绝对), "%s/%s", 当前,
                                    路径);
                if (长度 > 0 && (size_t)长度 < sizeof(绝对)) {
                    目标 = 绝对;
                }
            }
        }
    }
    size_t 数量 = 0;
    while (参数 && 参数[数量]) {
        数量++;
    }
    char **新参数 = (char **)malloc((数量 + 3) * sizeof(char *));
    if (!新参数) {
        errno = ENOMEM;
        return -1;
    }
    新参数[0] = (char *)动态链接器;
    新参数[1] = (char *)目标;
    for (size_t 索引 = 1; 索引 < 数量; 索引++) {
        新参数[索引 + 1] = 参数[索引];
    }
    新参数[数量 + 1] = NULL;
    int 结果 = (int)syscall(SYS_execve, 动态链接器, 新参数, 环境);
    int 保存 = errno;
    free(新参数);
    errno = 保存;
    return 结果;
}

/* 按空白切分 shebang 剩余部分。返回 token 数。 */
static size_t 切分参数(char *文本, char *令牌[], size_t 上限)
{
    size_t 数量 = 0;
    char *指针 = 文本;
    while (*指针 && 数量 < 上限) {
        while (*指针 == ' ' || *指针 == '\t' || *指针 == '\r') {
            指针++;
        }
        if (!*指针) {
            break;
        }
        令牌[数量++] = 指针;
        while (*指针 && *指针 != ' ' && *指针 != '\t' && *指针 != '\r') {
            指针++;
        }
        if (*指针) {
            *指针++ = '\0';
        }
    }
    return 数量;
}

static const char *路径基名(const char *路径)
{
    const char *斜杠 = strrchr(路径, '/');
    return 斜杠 ? 斜杠 + 1 : 路径;
}

/* 在 PATH 中查找可执行文件；找不到时返回 NULL。 */
static const char *查找可执行(const char *文件, char *缓冲, size_t 大小)
{
    if (!文件 || !*文件) {
        errno = ENOENT;
        return NULL;
    }
    if (strchr(文件, '/')) {
        if (strlen(文件) >= 大小) {
            errno = ENAMETOOLONG;
            return NULL;
        }
        strcpy(缓冲, 文件);
        return 缓冲;
    }
    const char *路径 = getenv("PATH");
    if (!路径 || !*路径) {
        路径 = "/system/bin:/system/xbin";
    }
    bool 无权限 = false;
    const char *游标 = 路径;
    while (true) {
        const char *冒号 = strchr(游标, ':');
        size_t 目录长 = 冒号 ? (size_t)(冒号 - 游标) : strlen(游标);
        if (目录长 > 0) {
            int 长度 = snprintf(缓冲, 大小, "%.*s/%s", (int)目录长, 游标,
                                文件);
            if (长度 > 0 && (size_t)长度 < 大小) {
                struct stat 信息;
                if (stat(缓冲, &信息) == 0) {
                    if (access(缓冲, X_OK) == 0) {
                        return 缓冲;
                    }
                    无权限 = true;
                }
            }
        }
        if (!冒号) {
            break;
        }
        游标 = 冒号 + 1;
    }
    errno = 无权限 ? EACCES : ENOENT;
    return NULL;
}

/* 执行脚本：把解释器和脚本路径重新组织成 argv。 */
static int 执行脚本(const char *脚本, const char *首行,
                    char *const 参数[], char *const 环境[], int 深度)
{
    char 行[512];
    snprintf(行, sizeof(行), "%s", 首行);
    char *指针 = 行;
    if (指针[0] == '#' && 指针[1] == '!') {
        指针 += 2;
    }
    while (*指针 == ' ' || *指针 == '\t') {
        指针++;
    }
    char *解释器 = 指针;
    while (*指针 && *指针 != ' ' && *指针 != '\t' && *指针 != '\r' &&
           *指针 != '\n') {
        指针++;
    }
    bool 有剩余 = false;
    if (*指针) {
        *指针++ = '\0';
        while (*指针 == ' ' || *指针 == '\t') {
            指针++;
        }
        有剩余 = *指针 != '\0' && *指针 != '\r' && *指针 != '\n';
    }
    if (!*解释器) {
        errno = ENOEXEC;
        return -1;
    }
    size_t 原有 = 0;
    while (参数 && 参数[原有]) {
        原有++;
    }
    char 解释器映射[PATH_MAX];
    const char *解释器路径 = 映射前缀(解释器, 解释器映射,
                                       sizeof(解释器映射));

    if (strcmp(路径基名(解释器路径), "env") == 0) {
        char *令牌[24];
        size_t 令牌数 = 有剩余 ? 切分参数(指针, 令牌, 24) : 0;
        size_t 起点 = 0;
        if (令牌数 > 0 && strcmp(令牌[0], "-S") == 0) {
            起点 = 1;
        }
        if (起点 >= 令牌数) {
            errno = ENOEXEC;
            return -1;
        }
        char 解析[PATH_MAX];
        const char *命令 = 查找可执行(令牌[起点], 解析, sizeof(解析));
        if (!命令) {
            return -1;
        }
        size_t 命令参数数 = 令牌数 - 起点 - 1;
        char **新参数 = (char **)malloc(
            (命令参数数 + 原有 + 3) * sizeof(char *));
        if (!新参数) {
            errno = ENOMEM;
            return -1;
        }
        size_t 游标 = 0;
        新参数[游标++] = (char *)命令;
        for (size_t 索引 = 起点 + 1; 索引 < 令牌数; 索引++) {
            新参数[游标++] = 令牌[索引];
        }
        新参数[游标++] = (char *)脚本;
        for (size_t 索引 = 1; 索引 < 原有; 索引++) {
            新参数[游标++] = 参数[索引];
        }
        新参数[游标] = NULL;
        int 结果 = 执行入口(命令, 新参数, 环境, 深度 + 1);
        int 保存 = errno;
        free(新参数);
        errno = 保存;
        return 结果;
    }

    char **新参数 = (char **)malloc((原有 + 4) * sizeof(char *));
    if (!新参数) {
        errno = ENOMEM;
        return -1;
    }
    size_t 游标 = 0;
    新参数[游标++] = (char *)解释器路径;
    if (有剩余) {
        char *结尾 = 指针 + strlen(指针);
        while (结尾 > 指针 && (结尾[-1] == '\r' || 结尾[-1] == '\n' ||
                               结尾[-1] == ' ' || 结尾[-1] == '\t')) {
            *--结尾 = '\0';
        }
        if (*指针) {
            新参数[游标++] = 指针;
        }
    }
    新参数[游标++] = (char *)脚本;
    for (size_t 索引 = 1; 索引 < 原有; 索引++) {
        新参数[游标++] = 参数[索引];
    }
    新参数[游标] = NULL;
    int 结果 = 执行入口(解释器路径, 新参数, 环境, 深度 + 1);
    int 保存 = errno;
    free(新参数);
    errno = 保存;
    return 结果;
}

static int 执行入口(const char *路径, char *const 参数[],
                    char *const 环境[], int 深度)
{
    char 映射缓冲[PATH_MAX];
    const char *实际 = 映射前缀(路径, 映射缓冲, sizeof(映射缓冲));
    if (!在工具链内(实际)) {
        return 直接执行(实际, 参数, 环境);
    }
    char 首行[256];
    首行[0] = '\0';
    int 类型 = 识别文件(实际, 首行, sizeof(首行));
    if (类型 == 1) {
        return 执行ELF(实际, 参数, 环境);
    }
    if (类型 == 2 && 深度 < 悬空深度) {
        return 执行脚本(实际, 首行, 参数, 环境, 深度);
    }
    /* 不是可执行格式时保留原始错误（ENOEXEC/EACCES）。 */
    return 直接执行(实际, 参数, 环境);
}

导出 int execve(const char *路径, char *const 参数[], char *const 环境[])
{
    return 执行入口(路径, 参数, 环境, 0);
}

导出 int execv(const char *路径, char *const 参数[])
{
    return 执行入口(路径, 参数, environ, 0);
}

导出 int execvp(const char *文件, char *const 参数[])
{
    if (!文件 || !*文件) {
        errno = ENOENT;
        return -1;
    }
    if (strchr(文件, '/')) {
        return 执行入口(文件, 参数, environ, 0);
    }
    const char *路径 = getenv("PATH");
    if (!路径 || !*路径) {
        路径 = "/system/bin:/system/xbin";
    }
    bool 无权限 = false;
    const char *游标 = 路径;
    char 候选[PATH_MAX];
    while (true) {
        const char *冒号 = strchr(游标, ':');
        size_t 目录长 = 冒号 ? (size_t)(冒号 - 游标) : strlen(游标);
        if (目录长 > 0) {
            int 长度 = snprintf(候选, sizeof(候选), "%.*s/%s",
                                (int)目录长, 游标, 文件);
            if (长度 > 0 && (size_t)长度 < sizeof(候选)) {
                (void)执行入口(候选, 参数, environ, 0);
                if (errno == EACCES) {
                    无权限 = true;
                }
            }
        }
        if (!冒号) {
            break;
        }
        游标 = 冒号 + 1;
    }
    errno = 无权限 ? EACCES : ENOENT;
    return -1;
}

导出 int execvpe(const char *文件, char *const 参数[],
                 char *const 环境[])
{
    if (!文件 || !*文件) {
        errno = ENOENT;
        return -1;
    }
    if (strchr(文件, '/')) {
        return 执行入口(文件, 参数, 环境, 0);
    }
    const char *路径 = getenv("PATH");
    if (!路径 || !*路径) {
        路径 = "/system/bin:/system/xbin";
    }
    bool 无权限 = false;
    const char *游标 = 路径;
    char 候选[PATH_MAX];
    while (true) {
        const char *冒号 = strchr(游标, ':');
        size_t 目录长 = 冒号 ? (size_t)(冒号 - 游标) : strlen(游标);
        if (目录长 > 0) {
            int 长度 = snprintf(候选, sizeof(候选), "%.*s/%s",
                                (int)目录长, 游标, 文件);
            if (长度 > 0 && (size_t)长度 < sizeof(候选)) {
                int 结果 = 执行入口(候选, 参数, 环境, 0);
                (void)结果;
                if (errno == EACCES) {
                    无权限 = true;
                }
            }
        }
        if (!冒号) {
            break;
        }
        游标 = 冒号 + 1;
    }
    errno = 无权限 ? EACCES : ENOENT;
    return -1;
}

static int 变参执行(const char *路径, const char *首参数, va_list 参数,
                    char *const 环境[], bool 查路径)
{
    size_t 数量 = 1;
    va_list 副本;
    va_copy(副本, 参数);
    while (va_arg(副本, const char *)) {
        数量++;
    }
    va_end(副本);
    if (数量 > 4096) {
        errno = E2BIG;
        return -1;
    }
    char **新参数 = (char **)malloc((数量 + 1) * sizeof(char *));
    if (!新参数) {
        errno = ENOMEM;
        return -1;
    }
    新参数[0] = (char *)首参数;
    for (size_t 索引 = 1; 索引 < 数量; 索引++) {
        新参数[索引] = va_arg(参数, char *);
    }
    新参数[数量] = NULL;
    int 结果;
    if (查路径) {
        结果 = execvp(路径, 新参数);
    } else {
        结果 = 执行入口(路径, 新参数, 环境, 0);
    }
    int 保存 = errno;
    free(新参数);
    errno = 保存;
    return 结果;
}

导出 int execl(const char *路径, const char *首参数, ...)
{
    va_list 参数;
    va_start(参数, 首参数);
    int 结果 = 变参执行(路径, 首参数, 参数, environ, false);
    va_end(参数);
    return 结果;
}

导出 int execlp(const char *文件, const char *首参数, ...)
{
    va_list 参数;
    va_start(参数, 首参数);
    int 结果 = 变参执行(文件, 首参数, 参数, environ, true);
    va_end(参数);
    return 结果;
}

导出 int execle(const char *路径, const char *首参数, ...)
{
    va_list 参数;
    va_start(参数, 首参数);
    size_t 数量 = 1;
    va_list 副本;
    va_copy(副本, 参数);
    const char *项;
    while ((项 = va_arg(副本, const char *)) != NULL) {
        (void)项;
        数量++;
    }
    char *const *环境 = va_arg(副本, char *const *);
    va_end(副本);
    char **新参数 = (char **)malloc((数量 + 1) * sizeof(char *));
    if (!新参数) {
        errno = ENOMEM;
        va_end(参数);
        return -1;
    }
    新参数[0] = (char *)首参数;
    for (size_t 索引 = 1; 索引 < 数量; 索引++) {
        新参数[索引] = va_arg(参数, char *);
    }
    新参数[数量] = NULL;
    int 结果 = 执行入口(路径, 新参数, (char *const *)环境, 0);
    int 保存 = errno;
    free(新参数);
    va_end(参数);
    errno = 保存;
    return 结果;
}

/* 用 sh 的 exec 内建转发一次 posix_spawn，保留 file_actions/attr；
 * sh 继承 LD_PRELOAD，真正的 execve 仍由本垫片接管。 */
static char **构造转发参数(const char *路径, const char *const 参数[],
                            size_t *输出数量)
{
    size_t 原有 = 0;
    while (参数 && 参数[原有]) {
        原有++;
    }
    char **新参数 = (char **)malloc((原有 + 5) * sizeof(char *));
    if (!新参数) {
        return NULL;
    }
    size_t 游标 = 0;
    新参数[游标++] = (char *)"/system/bin/sh";
    新参数[游标++] = (char *)"-c";
    新参数[游标++] = (char *)"exec \"$0\" \"$@\"";
    新参数[游标++] = (char *)路径;
    for (size_t 索引 = 1; 索引 < 原有; 索引++) {
        新参数[游标++] = (char *)参数[索引];
    }
    新参数[游标] = NULL;
    if (输出数量) {
        *输出数量 = 游标;
    }
    return 新参数;
}

static bool 需要转发(const char *路径)
{
    char 映射缓冲[PATH_MAX];
    const char *实际 = 映射前缀(路径, 映射缓冲, sizeof(映射缓冲));
    return 在工具链内(实际);
}

static int 真实spawn(pid_t *进程, const char *路径, const posix_spawn_file_actions_t *动作,
                     const posix_spawnattr_t *属性, char *const 参数[],
                     char *const 环境[])
{
    typedef int (*spawn_fn)(pid_t *, const char *,
                            const posix_spawn_file_actions_t *,
                            const posix_spawnattr_t *, char *const[],
                            char *const[]);
    static spawn_fn 真实 = NULL;
    if (!真实) {
        真实 = (spawn_fn)dlsym(RTLD_NEXT, "posix_spawn");
        if (!真实) {
            return ENOSYS;
        }
    }
    return 真实(进程, 路径, 动作, 属性, 参数, 环境);
}

导出 int posix_spawn(pid_t *进程, const char *路径,
                     const posix_spawn_file_actions_t *动作,
                     const posix_spawnattr_t *属性, char *const 参数[],
                     char *const 环境[])
{
    if (!需要转发(路径)) {
        return 真实spawn(进程, 路径, 动作, 属性, 参数, 环境);
    }
    char 映射缓冲[PATH_MAX];
    const char *实际 = 映射前缀(路径, 映射缓冲, sizeof(映射缓冲));
    char **新参数 = 构造转发参数(实际, (const char *const *)参数, NULL);
    if (!新参数) {
        return ENOMEM;
    }
    int 结果 = 真实spawn(进程, "/system/bin/sh", 动作, 属性, 新参数,
                         环境);
    free(新参数);
    return 结果;
}

导出 int posix_spawnp(pid_t *进程, const char *文件,
                      const posix_spawn_file_actions_t *动作,
                      const posix_spawnattr_t *属性, char *const 参数[],
                      char *const 环境[])
{
    char 解析[PATH_MAX];
    const char *路径 = 查找可执行(文件, 解析, sizeof(解析));
    if (!路径) {
        return errno == EACCES ? EACCES : ENOENT;
    }
    return posix_spawn(进程, 路径, 动作, 属性, 参数, 环境);
}
