#include "pkg_net.h"

#include "agent/http.h"

#include "mbedtls/sha256.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define PKG_下载默认上限 (256u * 1024u * 1024u)
#define PKG_重定向上限 5

typedef struct pkg下载接收 {
    FILE *文件;
    size_t 已写;
    size_t 上限;
    bool 写失败;
    bool 超限;
    bool 取消;
    const ag_tool_exec *执行;
    int 状态;
    char *位置;
    size_t 位置容量;
    bool 有位置;
} pkg下载接收;

static bool 忽略大小写相等(const char *左, const char *右)
{
    if (!左 || !右) {
        return false;
    }
    while (*左 && *右) {
        if (tolower((unsigned char)*左) != tolower((unsigned char)*右)) {
            return false;
        }
        左++;
        右++;
    }
    return *左 == '\0' && *右 == '\0';
}

static bool 十六进制相等(const char *左, const char *右)
{
    if (!左 || !右) {
        return false;
    }
    while (*左 && *右) {
        if (tolower((unsigned char)*左) != tolower((unsigned char)*右)) {
            return false;
        }
        左++;
        右++;
    }
    return *左 == '\0' && *右 == '\0';
}

static void 下载状态回调(void *用户, int 状态)
{
    pkg下载接收 *接收 = (pkg下载接收 *)用户;
    接收->状态 = 状态;
}

static void 下载头回调(void *用户, const char *名称, const char *值)
{
    pkg下载接收 *接收 = (pkg下载接收 *)用户;
    if (!接收 || !接收->位置 || !名称 || !值 ||
        !忽略大小写相等(名称, "location")) {
        return;
    }
    while (*值 == ' ' || *值 == '\t') {
        值++;
    }
    size_t 长度 = strlen(值);
    while (长度 > 0 && (值[长度 - 1] == ' ' || 值[长度 - 1] == '\t' ||
                        值[长度 - 1] == '\r')) {
        长度--;
    }
    if (长度 >= 接收->位置容量) {
        长度 = 接收->位置容量 - 1;
    }
    memcpy(接收->位置, 值, 长度);
    接收->位置[长度] = '\0';
    接收->有位置 = true;
}

static bool 下载正文回调(void *用户, const char *数据, size_t 长度)
{
    pkg下载接收 *接收 = (pkg下载接收 *)用户;
    if (!接收 || 接收->写失败 || 接收->超限 || 接收->取消) {
        return false;
    }
    if (接收->执行 && 接收->执行->取消检查 &&
        接收->执行->取消检查(接收->执行->取消用户)) {
        接收->取消 = true;
        return false;
    }
    if (接收->上限 && 接收->已写 + 长度 > 接收->上限) {
        接收->超限 = true;
        return false;
    }
    if (!接收->文件 || fwrite(数据, 1, 长度, 接收->文件) != 长度) {
        接收->写失败 = true;
        return false;
    }
    接收->已写 += 长度;
    return true;
}

static bool 下载取消检查(void *用户)
{
    pkg下载接收 *接收 = (pkg下载接收 *)用户;
    return 接收 && (接收->取消 || 接收->写失败 || 接收->超限);
}

/* 一次 HTTP 请求，正文写入已经打开的临时文件。 */
static int 下载一次(const char *地址, FILE *文件, size_t 上限,
                    const ag_tool_exec *执行, pkg下载接收 *接收,
                    ag_error *错误)
{
    memset(接收, 0, sizeof(*接收));
    接收->文件 = 文件;
    接收->上限 = 上限;
    接收->执行 = 执行;
    char 位置[4096];
    接收->位置 = 位置;
    接收->位置容量 = sizeof(位置);

    static const char *头名称[] = {"User-Agent", "Accept"};
    static const char *头值[] = {"AndroidAgent/0.5.2", "*/*"};
    ag_http_request 请求 = {
        .方法 = "GET",
        .地址 = 地址,
        .头名称 = 头名称,
        .头值 = 头值,
        .头数量 = 2,
        .正文 = NULL,
        .正文长度 = 0,
    };
    ag_http_sink 接收器 = {
        .用户 = 接收,
        .状态回调 = 下载状态回调,
        .正文回调 = 下载正文回调,
        .头回调 = 下载头回调,
        .取消检查 = 下载取消检查,
    };
    int 结果 = 执行HTTP请求(&请求, &接收器, NULL, 错误);
    if (接收->取消) {
        设置错误(错误, AG_ERR_CANCELLED, "download cancelled");
        return AG_ERR_CANCELLED;
    }
    if (接收->超限) {
        设置错误(错误, AG_ERR_LIMIT, "download exceeds size limit");
        return AG_ERR_LIMIT;
    }
    if (接收->写失败) {
        设置错误(错误, AG_ERR_IO, "cannot write download file");
        return AG_ERR_IO;
    }
    if (结果 != AG_OK && 接收->状态 == 0) {
        return 结果;
    }
    return AG_OK;
}

bool pkg下载文件(const char *地址, const char *目标,
                  const char *期望SHA256, size_t 上限,
                  const ag_tool_exec *执行, ag_error *错误)
{
    if (!地址 || !*地址 || !目标 || !*目标) {
        设置错误(错误, AG_ERR_INVALID, "download requires url and path");
        return false;
    }
    bool 本地文件 = false;
    const char *本地源 = 地址;
    if (strncmp(地址, "file://", 7) == 0) {
        本地文件 = true;
        本地源 = 地址 + 7;
    } else if (!strstr(地址, "://")) {
        本地文件 = true;
    } else if (strncmp(地址, "http://", 7) != 0 &&
               strncmp(地址, "https://", 8) != 0) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "only http(s)/file(s) URLs are supported: %s", 地址);
        return false;
    }
    if (上限 == 0) {
        上限 = PKG_下载默认上限;
    }
    char 临时[PATH_MAX];
    int 长度 = snprintf(临时, sizeof(临时), "%s.part-%ld", 目标,
                        (long)getpid());
    if (长度 < 0 || (size_t)长度 >= sizeof(临时)) {
        设置错误(错误, AG_ERR_INVALID, "download path too long");
        return false;
    }
    if (本地文件) {
        FILE *输入 = fopen(本地源, "rb");
        if (!输入) {
            设置错误(错误, AG_ERR_IO, "cannot open %s: %s", 本地源,
                    strerror(errno));
            return false;
        }
        FILE *输出文件 = fopen(临时, "wb");
        if (!输出文件) {
            fclose(输入);
            设置错误(错误, AG_ERR_IO, "cannot create %s: %s", 临时,
                    strerror(errno));
            return false;
        }
        unsigned char 缓冲[64 * 1024];
        size_t 已写 = 0;
        bool 成功 = true;
        for (;;) {
            size_t 读取 = fread(缓冲, 1, sizeof(缓冲), 输入);
            if (读取 > 0) {
                if (已写 + 读取 > 上限) {
                    设置错误(错误, AG_ERR_LIMIT, "file exceeds size limit");
                    成功 = false;
                    break;
                }
                if (fwrite(缓冲, 1, 读取, 输出文件) != 读取) {
                    设置错误(错误, AG_ERR_IO, "cannot write %s", 临时);
                    成功 = false;
                    break;
                }
                已写 += 读取;
            }
            if (读取 < sizeof(缓冲)) {
                if (ferror(输入)) {
                    设置错误(错误, AG_ERR_IO, "cannot read %s", 本地源);
                    成功 = false;
                }
                break;
            }
        }
        fclose(输入);
        if (fclose(输出文件) != 0 && 成功) {
            设置错误(错误, AG_ERR_IO, "cannot flush %s", 临时);
            成功 = false;
        }
        if (成功 && 期望SHA256 && *期望SHA256) {
            char 实际[65];
            if (!pkg计算SHA256(临时, 实际, 错误)) {
                成功 = false;
            } else if (!十六进制相等(实际, 期望SHA256)) {
                设置错误(错误, AG_ERR_INVALID,
                        "sha256 mismatch: expected %s, got %s",
                        期望SHA256, 实际);
                成功 = false;
            }
        }
        if (成功 && rename(临时, 目标) != 0) {
            设置错误(错误, AG_ERR_IO, "cannot move %s to %s: %s", 临时,
                    目标, strerror(errno));
            成功 = false;
        }
        if (!成功) {
            unlink(临时);
        }
        return 成功;
    }
    char 当前地址[4096];
    if (strlen(地址) >= sizeof(当前地址)) {
        设置错误(错误, AG_ERR_INVALID, "url too long");
        return false;
    }
    strcpy(当前地址, 地址);

    for (int 跳转 = 0; 跳转 <= PKG_重定向上限; 跳转++) {
        FILE *文件 = fopen(临时, "wb");
        if (!文件) {
            设置错误(错误, AG_ERR_IO, "cannot create %s: %s", 临时,
                    strerror(errno));
            return false;
        }
        pkg下载接收 接收;
        int 结果 = 下载一次(当前地址, 文件, 上限, 执行, &接收, 错误);
        if (fclose(文件) != 0 && 结果 == AG_OK) {
            设置错误(错误, AG_ERR_IO, "cannot flush download file");
            unlink(临时);
            return false;
        }
        if (结果 != AG_OK) {
            unlink(临时);
            return false;
        }
        if (接收.状态 >= 200 && 接收.状态 < 300) {
            if (期望SHA256 && *期望SHA256) {
                char 实际[65];
                if (!pkg计算SHA256(临时, 实际, 错误)) {
                    unlink(临时);
                    return false;
                }
                if (!十六进制相等(实际, 期望SHA256)) {
                    设置错误(错误, AG_ERR_INVALID,
                             "sha256 mismatch: expected %s, got %s",
                             期望SHA256, 实际);
                    unlink(临时);
                    return false;
                }
            }
            if (rename(临时, 目标) != 0) {
                设置错误(错误, AG_ERR_IO, "cannot move %s to %s: %s",
                        临时, 目标, strerror(errno));
                unlink(临时);
                return false;
            }
            return true;
        }
        if ((接收.状态 == 301 || 接收.状态 == 302 ||
             接收.状态 == 303 || 接收.状态 == 307 ||
             接收.状态 == 308) && 接收.有位置) {
            unlink(临时);
            if (strlen(接收.位置) >= sizeof(当前地址)) {
                设置错误(错误, AG_ERR_LIMIT, "redirect URL too long");
                return false;
            }
            strcpy(当前地址, 接收.位置);
            continue;
        }
        unlink(临时);
        设置错误(错误, AGENT_ERR_HTTP, "HTTP %d for %s", 接收.状态,
                当前地址);
        return false;
    }
    unlink(临时);
    设置错误(错误, AGENT_ERR_HTTP, "too many redirects");
    return false;
}

bool pkg计算SHA256(const char *路径, char 输出[65], ag_error *错误)
{
    if (!路径 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "sha256 requires a path");
        return false;
    }
    FILE *文件 = fopen(路径, "rb");
    if (!文件) {
        设置错误(错误, AG_ERR_IO, "cannot open %s: %s", 路径,
                strerror(errno));
        return false;
    }
    mbedtls_sha256_context 上下文;
    mbedtls_sha256_init(&上下文);
    bool 成功 = false;
    if (mbedtls_sha256_starts(&上下文, 0) != 0) {
        设置错误(错误, AG_ERR_IO, "sha256 init failed");
        goto 结束;
    }
    unsigned char 缓冲[64 * 1024];
    for (;;) {
        size_t 读取 = fread(缓冲, 1, sizeof(缓冲), 文件);
        if (读取 > 0 &&
            mbedtls_sha256_update(&上下文, 缓冲, 读取) != 0) {
            设置错误(错误, AG_ERR_IO, "sha256 update failed");
            goto 结束;
        }
        if (读取 < sizeof(缓冲)) {
            if (ferror(文件)) {
                设置错误(错误, AG_ERR_IO, "cannot read %s", 路径);
                goto 结束;
            }
            break;
        }
    }
    unsigned char 摘要[32];
    if (mbedtls_sha256_finish(&上下文, 摘要) != 0) {
        设置错误(错误, AG_ERR_IO, "sha256 finish failed");
        goto 结束;
    }
    static const char 十六进制[] = "0123456789abcdef";
    for (size_t 索引 = 0; 索引 < sizeof(摘要); 索引++) {
        输出[索引 * 2] = 十六进制[摘要[索引] >> 4];
        输出[索引 * 2 + 1] = 十六进制[摘要[索引] & 0x0f];
    }
    输出[64] = '\0';
    成功 = true;
结束:
    mbedtls_sha256_free(&上下文);
    fclose(文件);
    return 成功;
}

static const char *tar程序(void)
{
#if defined(__ANDROID__)
    return "/system/bin/tar";
#else
    if (access("/bin/tar", X_OK) == 0) {
        return "/bin/tar";
    }
    if (access("/usr/bin/tar", X_OK) == 0) {
        return "/usr/bin/tar";
    }
    return "tar";
#endif
}

static void 关闭描述符(void)
{
    long 上限 = sysconf(_SC_OPEN_MAX);
    if (上限 < 0 || 上限 > 65536) {
        上限 = 65536;
    }
    for (int 描述符 = 3; 描述符 < 上限; 描述符++) {
        close(描述符);
    }
}

bool pkg运行程序(const char *程序, const char *const 参数[], bool 捕获,
                  ag_buf *输出, ag_error *错误)
{
    if (!程序 || !参数) {
        设置错误(错误, AG_ERR_INVALID, "invalid process request");
        return false;
    }
    int 管道[2] = {-1, -1};
    if (捕获 && pipe(管道) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot create pipe: %s",
                strerror(errno));
        return false;
    }
    pid_t 子进程 = fork();
    if (子进程 < 0) {
        设置错误(错误, AG_ERR_IO, "cannot fork: %s", strerror(errno));
        if (捕获) {
            close(管道[0]);
            close(管道[1]);
        }
        return false;
    }
    if (子进程 == 0) {
        if (捕获) {
            dup2(管道[1], STDOUT_FILENO);
            dup2(管道[1], STDERR_FILENO);
            close(管道[0]);
            close(管道[1]);
        } else {
            int 空 = open("/dev/null", O_WRONLY);
            if (空 >= 0) {
                dup2(空, STDOUT_FILENO);
                dup2(空, STDERR_FILENO);
                close(空);
            }
        }
        关闭描述符();
        execvp(程序, (char *const *)参数);
        _exit(127);
    }
    if (捕获) {
        close(管道[1]);
        char 缓冲[8192];
        for (;;) {
            ssize_t 读取 = read(管道[0], 缓冲, sizeof(缓冲));
            if (读取 > 0) {
                if (输出 && !缓冲追加(输出, 缓冲, (size_t)读取)) {
                    设置错误(错误, AG_ERR_NOMEM, "out of memory");
                    close(管道[0]);
                    waitpid(子进程, NULL, 0);
                    return false;
                }
            } else if (读取 == 0) {
                break;
            } else if (errno != EINTR) {
                break;
            }
        }
        close(管道[0]);
    }
    int 状态 = 0;
    while (waitpid(子进程, &状态, 0) < 0 && errno == EINTR) {
    }
    if (!WIFEXITED(状态) || WEXITSTATUS(状态) != 0) {
        设置错误(错误, AG_ERR_IO, "%s exited with status %d", 程序,
                WIFEXITED(状态) ? WEXITSTATUS(状态) : -1);
        return false;
    }
    return true;
}

static bool 检查条目(const char *条目, ag_error *错误)
{
    if (!条目 || !*条目) {
        return true;
    }
    if (条目[0] == '/') {
        设置错误(错误, AG_ERR_INVALID,
                "archive contains absolute path: %s", 条目);
        return false;
    }
    const char *指针 = 条目;
    while (*指针) {
        const char *斜杠 = strchr(指针, '/');
        size_t 长度 = 斜杠 ? (size_t)(斜杠 - 指针) : strlen(指针);
        if (长度 == 2 && 指针[0] == '.' && 指针[1] == '.') {
            设置错误(错误, AG_ERR_INVALID,
                    "archive contains parent path: %s", 条目);
            return false;
        }
        if (!斜杠) {
            break;
        }
        指针 = 斜杠 + 1;
    }
    return true;
}

bool pkg安全解包(const char *压缩包, const char *目标, ag_error *错误)
{
    if (!压缩包 || !目标) {
        设置错误(错误, AG_ERR_INVALID, "archive and target are required");
        return false;
    }
    const char *tar = tar程序();
    const char *列出参数[] = {tar, "-tzf", 压缩包, NULL};
    ag_buf 列表;
    初始化缓冲(&列表);
    bool 成功 = false;
    if (!pkg运行程序(tar, 列出参数, true, &列表, 错误)) {
        goto 结束;
    }
    size_t 位置 = 0;
    while (位置 < 列表.长度) {
        size_t 换行 = 位置;
        while (换行 < 列表.长度 && 列表.数据[换行] != '\n') {
            换行++;
        }
        size_t 长度 = 换行 - 位置;
        while (长度 > 0 && 列表.数据[位置 + 长度 - 1] == '\r') {
            长度--;
        }
        if (长度 > 0) {
            char 条目[PATH_MAX];
            if (长度 >= sizeof(条目)) {
                设置错误(错误, AG_ERR_LIMIT, "archive entry too long");
                goto 结束;
            }
            memcpy(条目, 列表.数据 + 位置, 长度);
            条目[长度] = '\0';
            if (!检查条目(条目, 错误)) {
                goto 结束;
            }
        }
        位置 = 换行 + 1;
    }
    if (!创建目录(目标, 错误)) {
        goto 结束;
    }
    const char *解包参数[] = {tar, "-xzf", 压缩包, "-C", 目标, NULL};
    if (!pkg运行程序(tar, 解包参数, false, NULL, 错误)) {
        goto 结束;
    }
    成功 = true;
结束:
    释放缓冲(&列表);
    return 成功;
}

bool pkg删除目录(const char *路径, ag_error *错误)
{
    if (!路径 || !*路径) {
        return true;
    }
    struct stat 信息;
    if (lstat(路径, &信息) != 0) {
        if (errno == ENOENT) {
            return true;
        }
        设置错误(错误, AG_ERR_IO, "cannot stat %s: %s", 路径,
                strerror(errno));
        return false;
    }
    if (!S_ISDIR(信息.st_mode)) {
        if (unlink(路径) != 0) {
            设置错误(错误, AG_ERR_IO, "cannot remove %s: %s", 路径,
                    strerror(errno));
            return false;
        }
        return true;
    }
    DIR *目录 = opendir(路径);
    if (!目录) {
        设置错误(错误, AG_ERR_IO, "cannot open %s: %s", 路径,
                strerror(errno));
        return false;
    }
    bool 成功 = true;
    struct dirent *条目;
    while ((条目 = readdir(目录)) != NULL) {
        if (strcmp(条目->d_name, ".") == 0 ||
            strcmp(条目->d_name, "..") == 0) {
            continue;
        }
        char 子项[PATH_MAX];
        if (拼接路径(子项, sizeof(子项), 路径, 条目->d_name)) {
            if (!pkg删除目录(子项, 错误)) {
                成功 = false;
            }
        } else {
            设置错误(错误, AG_ERR_LIMIT, "path too long");
            成功 = false;
        }
    }
    closedir(目录);
    if (成功 && rmdir(路径) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot remove directory %s: %s", 路径,
                strerror(errno));
        成功 = false;
    }
    return 成功;
}
