#include "pkg_net.h"

#include "agent/http.h"

#include "mbedtls/sha256.h"
#include "yyjson.h"

#include <zlib.h>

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
    bool gzip;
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
    if (!接收 || !名称 || !值) {
        return;
    }
    if (忽略大小写相等(名称, "content-encoding") &&
        strstr(值, "gzip")) {
        接收->gzip = true;
        return;
    }
    if (!接收->位置 || !忽略大小写相等(名称, "location")) {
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

#define PKG_文本上限 (4u * 1024u * 1024u)
#define 蓝奏UA "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 " \
               "(KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36"

typedef struct pkg文本接收 {
    ag_buf *缓冲;
    size_t 上限;
    bool 超限;
    bool gzip;
    int 状态;
    char 位置[4096];
    bool 有位置;
} pkg文本接收;

static void 文本状态回调(void *用户, int 状态)
{
    ((pkg文本接收 *)用户)->状态 = 状态;
}

static bool 文本正文回调(void *用户, const char *数据, size_t 长度)
{
    pkg文本接收 *接收 = (pkg文本接收 *)用户;
    if (接收->缓冲->长度 + 长度 > 接收->上限) {
        接收->超限 = true;
        return false;
    }
    return 缓冲追加(接收->缓冲, 数据, 长度);
}

static void 文本头回调(void *用户, const char *名称, const char *值)
{
    pkg文本接收 *接收 = (pkg文本接收 *)用户;
    if (!值) {
        return;
    }
    if (忽略大小写相等(名称, "Location")) {
        snprintf(接收->位置, sizeof(接收->位置), "%s", 值);
        接收->有位置 = true;
    } else if (忽略大小写相等(名称, "Content-Encoding") &&
               strstr(值, "gzip")) {
        接收->gzip = true;
    }
}

static bool 解压Gzip(const char *数据, size_t 长度, ag_buf *输出,
                      ag_error *错误)
{
    z_stream 流;
    memset(&流, 0, sizeof(流));
    流.next_in = (Bytef *)数据;
    流.avail_in = (uInt)长度;
    if (inflateInit2(&流, 16 + MAX_WBITS) != Z_OK) {
        设置错误(错误, AG_ERR_IO, "cannot initialize gzip decoder");
        return false;
    }
    unsigned char 块[64 * 1024];
    bool 成功 = false;
    for (;;) {
        流.next_out = 块;
        流.avail_out = sizeof(块);
        int 结果 = inflate(&流, Z_NO_FLUSH);
        if (结果 != Z_OK && 结果 != Z_STREAM_END) {
            设置错误(错误, AG_ERR_IO, "invalid gzip response");
            break;
        }
        size_t 有 = sizeof(块) - 流.avail_out;
        if (有 > 0 && !缓冲追加(输出, 块, 有)) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            break;
        }
        if (输出->长度 > PKG_文本上限) {
            设置错误(错误, AG_ERR_LIMIT, "response exceeds text limit");
            break;
        }
        if (结果 == Z_STREAM_END) {
            成功 = true;
            break;
        }
    }
    inflateEnd(&流);
    return 成功;
}

static bool 解压Gzip文件(const char *路径, size_t 上限, ag_error *错误)
{
    FILE *输入 = fopen(路径, "rb");
    if (!输入) {
        设置错误(错误, AG_ERR_IO, "cannot open %s: %s", 路径,
                strerror(errno));
        return false;
    }
    char 临时[PATH_MAX];
    int 长度 = snprintf(临时, sizeof(临时), "%s.gunzip-%ld", 路径,
                        (long)getpid());
    if (长度 < 0 || (size_t)长度 >= sizeof(临时)) {
        fclose(输入);
        设置错误(错误, AG_ERR_LIMIT, "gzip path too long");
        return false;
    }
    FILE *输出 = fopen(临时, "wb");
    if (!输出) {
        fclose(输入);
        设置错误(错误, AG_ERR_IO, "cannot create %s: %s", 临时,
                strerror(errno));
        return false;
    }
    z_stream 流;
    memset(&流, 0, sizeof(流));
    if (inflateInit2(&流, 16 + MAX_WBITS) != Z_OK) {
        fclose(输入);
        fclose(输出);
        unlink(临时);
        设置错误(错误, AG_ERR_IO, "cannot initialize gzip decoder");
        return false;
    }
    unsigned char 输入块[64 * 1024];
    unsigned char 输出块[64 * 1024];
    size_t 已写 = 0;
    bool 成功 = false;
    for (;;) {
        if (流.avail_in == 0) {
            size_t 读取 = fread(输入块, 1, sizeof(输入块), 输入);
            if (读取 == 0) {
                if (ferror(输入)) {
                    设置错误(错误, AG_ERR_IO, "cannot read %s", 路径);
                } else {
                    设置错误(错误, AG_ERR_IO, "truncated gzip response");
                }
                break;
            }
            流.next_in = 输入块;
            流.avail_in = (uInt)读取;
        }
        流.next_out = 输出块;
        流.avail_out = sizeof(输出块);
        int 结果 = inflate(&流, Z_NO_FLUSH);
        if (结果 != Z_OK && 结果 != Z_STREAM_END) {
            设置错误(错误, AG_ERR_IO, "invalid gzip response");
            break;
        }
        size_t 有 = sizeof(输出块) - 流.avail_out;
        if (有 > 0) {
            if (已写 + 有 > 上限) {
                设置错误(错误, AG_ERR_LIMIT, "gzip output exceeds limit");
                break;
            }
            if (fwrite(输出块, 1, 有, 输出) != 有) {
                设置错误(错误, AG_ERR_IO, "cannot write %s", 临时);
                break;
            }
            已写 += 有;
        }
        if (结果 == Z_STREAM_END) {
            成功 = true;
            break;
        }
    }
    inflateEnd(&流);
    fclose(输入);
    if (fclose(输出) != 0 && 成功) {
        设置错误(错误, AG_ERR_IO, "cannot flush %s", 临时);
        成功 = false;
    }
    if (成功 && rename(临时, 路径) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot replace %s: %s", 路径,
                strerror(errno));
        成功 = false;
    }
    if (!成功) {
        unlink(临时);
    }
    return 成功;
}

static int 取文本(const char *地址, const char *引用, const char *cookie,
                   const char *方法, const char *正文, size_t 正文长度,
                   ag_buf *输出, int *状态值, ag_error *错误)
{
    初始化缓冲(输出);
    pkg文本接收 接收;
    memset(&接收, 0, sizeof(接收));
    接收.缓冲 = 输出;
    接收.上限 = PKG_文本上限;
    const char *名[8];
    const char *值[8];
    size_t 数量 = 0;
    名[数量] = "User-Agent";
    值[数量++] = 蓝奏UA;
    名[数量] = "Accept";
    值[数量++] = "*/*";
    名[数量] = "Accept-Encoding";
    值[数量++] = "identity";
    if (引用 && *引用) {
        名[数量] = "Referer";
        值[数量++] = 引用;
    }
    if (cookie && *cookie) {
        名[数量] = "Cookie";
        值[数量++] = cookie;
    }
    if (正文) {
        名[数量] = "Content-Type";
        值[数量++] = "application/x-www-form-urlencoded";
    }
    ag_http_request 请求 = {
        .方法 = 方法,
        .地址 = 地址,
        .头名称 = 名,
        .头值 = 值,
        .头数量 = 数量,
        .正文 = 正文,
        .正文长度 = 正文长度,
    };
    ag_http_sink 接收器 = {
        .用户 = &接收,
        .状态回调 = 文本状态回调,
        .正文回调 = 文本正文回调,
        .头回调 = 文本头回调,
    };
    int 结果 = 执行HTTP请求(&请求, &接收器, NULL, 错误);
    if (状态值) {
        *状态值 = 接收.状态;
    }
    if (接收.超限) {
        设置错误(错误, AG_ERR_LIMIT, "response exceeds text limit");
        释放缓冲(输出);
        return AG_ERR_LIMIT;
    }
    if (接收.gzip) {
        ag_buf 解压;
        初始化缓冲(&解压);
        bool 成功 = 解压Gzip(输出->数据 ? 输出->数据 : "", 输出->长度,
                             &解压, 错误);
        释放缓冲(输出);
        if (!成功) {
            释放缓冲(&解压);
            return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
        }
        *输出 = 解压;
    }
    if (结果 != AG_OK && 接收.状态 == 0) {
        释放缓冲(输出);
        return 结果;
    }
    return AG_OK;
}

static int 十六进制值(char 字符)
{
    if (字符 >= '0' && 字符 <= '9') {
        return 字符 - '0';
    }
    if (字符 >= 'a' && 字符 <= 'f') {
        return 字符 - 'a' + 10;
    }
    if (字符 >= 'A' && 字符 <= 'F') {
        return 字符 - 'A' + 10;
    }
    return -1;
}

/* Lanzou 的 acw_sc__v2 反爬：固定的位置表和异或密钥。 */
static void 蓝奏Cookie(const char *arg1, char 输出[41])
{
    static const unsigned char 位置[40] = {
        0x0f, 0x23, 0x1d, 0x18, 0x21, 0x10, 0x01, 0x26, 0x0a, 0x09,
        0x13, 0x1f, 0x28, 0x1b, 0x16, 0x17, 0x19, 0x0d, 0x06, 0x0b,
        0x27, 0x12, 0x14, 0x08, 0x0e, 0x15, 0x20, 0x1a, 0x02, 0x1e,
        0x07, 0x04, 0x11, 0x05, 0x03, 0x1c, 0x22, 0x25, 0x0c, 0x24,
    };
    static const char 密钥[] = "3000176000856006061501533003690027800375";
    char 重排[40];
    memset(重排, '0', sizeof(重排));
    size_t 长度 = strlen(arg1);
    if (长度 > 40) {
        长度 = 40;
    }
    for (size_t 源 = 0; 源 < 长度; 源++) {
        for (size_t 目 = 0; 目 < 40; 目++) {
            if (位置[目] == 源 + 1) {
                重排[目] = arg1[源];
            }
        }
    }
    for (size_t 索引 = 0; 索引 < 40; 索引 += 2) {
        int 左 = 十六进制值(重排[索引]);
        int 右 = 十六进制值(重排[索引 + 1]);
        int 密钥左 = 十六进制值(密钥[索引]);
        int 密钥右 = 十六进制值(密钥[索引 + 1]);
        int 值 = ((左 << 4) | 右) ^ ((密钥左 << 4) | 密钥右);
        snprintf(输出 + 索引, 3, "%02x", 值);
    }
    输出[40] = '\0';
}

static bool 提取arg1(const char *文本, char 输出[41])
{
    if (!文本) {
        return false;
    }
    const char *位置 = strstr(文本, "arg1='");
    if (!位置) {
        return false;
    }
    位置 += 6;
    for (size_t 索引 = 0; 索引 < 40; 索引++) {
        if (十六进制值(位置[索引]) < 0) {
            return false;
        }
        输出[索引] = 位置[索引];
    }
    输出[40] = '\0';
    return true;
}

/* 找 键 = '值'，跳过空占位（页面里 isngis 会先声明为空再赋值）。 */
static bool 提取引号值(const char *文本, const char *键, char *输出,
                        size_t 容量)
{
    if (!文本 || !键 || !输出) {
        return false;
    }
    const char *游标 = 文本;
    while ((游标 = strstr(游标, 键)) != NULL) {
        游标 += strlen(键);
        const char *等号 = strchr(游标, '=');
        if (!等号) {
            continue;
        }
        const char *值 = 等号 + 1;
        while (*值 == ' ' || *值 == '\t') {
            值++;
        }
        if (*值 != '\'' && *值 != '"') {
            continue;
        }
        char 引号 = *值++;
        const char *结尾 = strchr(值, 引号);
        if (!结尾) {
            return false;
        }
        size_t 长度 = (size_t)(结尾 - 值);
        if (长度 == 0 || 长度 >= 容量) {
            游标 = 结尾 + 1;
            continue;
        }
        memcpy(输出, 值, 长度);
        输出[长度] = '\0';
        return true;
    }
    return false;
}

static bool 提取文件标识(const char *文本, char *输出, size_t 容量)
{
    const char *位置 = 文本 ? strstr(文本, "ajaxfile.php?file=") : NULL;
    if (!位置) {
        return false;
    }
    位置 += strlen("ajaxfile.php?file=");
    size_t 长度 = 0;
    while (位置[长度] >= '0' && 位置[长度] <= '9') {
        长度++;
    }
    if (长度 == 0 || 长度 >= 容量) {
        return false;
    }
    memcpy(输出, 位置, 长度);
    输出[长度] = '\0';
    return true;
}

static void 表单转义(ag_buf *输出, const char *输入)
{
    static const char 十六进制[] = "0123456789ABCDEF";
    for (const unsigned char *游标 = (const unsigned char *)输入; *游标;
         游标++) {
        unsigned char 字符 = *游标;
        if ((字符 >= 'a' && 字符 <= 'z') ||
            (字符 >= 'A' && 字符 <= 'Z') ||
            (字符 >= '0' && 字符 <= '9') || 字符 == '-' || 字符 == '_' ||
            字符 == '.' || 字符 == '~') {
            缓冲追加字符(输出, (char)字符);
        } else {
            缓冲追加字符(输出, '%');
            缓冲追加字符(输出, 十六进制[字符 >> 4]);
            缓冲追加字符(输出, 十六进制[字符 & 0x0f]);
        }
    }
}

static bool 是蓝奏地址(const char *地址)
{
    const char *协议 = strstr(地址, "://");
    if (!协议) {
        return false;
    }
    const char *主机 = 协议 + 3;
    size_t 长度 = 0;
    while (主机[长度] && 主机[长度] != '/' && 主机[长度] != ':' &&
           主机[长度] != '?') {
        长度++;
    }
    char 缓冲[256];
    if (长度 >= sizeof(缓冲)) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < 长度; 索引++) {
        缓冲[索引] = (char)tolower((unsigned char)主机[索引]);
    }
    缓冲[长度] = '\0';
    return strstr(缓冲, "lanzou") != NULL;
}

/* 从 URL 中取出 #pwd=...；返回不含 fragment 的地址。 */
static void 拆分下载地址(const char *地址, char *干净, size_t 干净容量,
                          char *密码, size_t 密码容量)
{
    const char *井号 = strchr(地址, '#');
    size_t 长度 = 井号 ? (size_t)(井号 - 地址) : strlen(地址);
    if (长度 >= 干净容量) {
        长度 = 干净容量 - 1;
    }
    memcpy(干净, 地址, 长度);
    干净[长度] = '\0';
    密码[0] = '\0';
    if (!井号) {
        return;
    }
    const char *片段 = 井号 + 1;
    if (strncmp(片段, "pwd=", 4) != 0) {
        return;
    }
    片段 += 4;
    size_t 游标 = 0;
    while (*片段 && 游标 + 1 < 密码容量) {
        if (片段[0] == '%' && 十六进制值(片段[1]) >= 0 &&
            十六进制值(片段[2]) >= 0) {
            密码[游标++] = (char)((十六进制值(片段[1]) << 4) |
                                   十六进制值(片段[2]));
            片段 += 3;
        } else {
            密码[游标++] = *片段++;
        }
    }
    密码[游标] = '\0';
}

static bool 取分享页(const char *地址, ag_buf *输出, ag_error *错误)
{
    ag_buf 页面;
    int 状态 = 0;
    int 结果 = 取文本(地址, NULL, NULL, "GET", NULL, 0, &页面, &状态, 错误);
    if (结果 != AG_OK) {
        return false;
    }
    char arg1[41];
    if (提取arg1(页面.数据 ? 页面.数据 : "", arg1)) {
        char 值[41];
        蓝奏Cookie(arg1, 值);
        char cookie[64];
        snprintf(cookie, sizeof(cookie), "acw_sc__v2=%s", 值);
        释放缓冲(&页面);
        状态 = 0;
        结果 = 取文本(地址, NULL, cookie, "GET", NULL, 0, &页面, &状态,
                      错误);
        if (结果 != AG_OK) {
            return false;
        }
        if (页面.数据 && 提取arg1(页面.数据, arg1)) {
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "Lanzou anti-bot challenge did not clear");
            释放缓冲(&页面);
            return false;
        }
    }
    *输出 = 页面;
    return true;
}

static bool 解析蓝奏直链(const char *分享地址, const char *密码,
                          char *直链, size_t 直链容量, ag_error *错误)
{
    ag_buf 页面;
    if (!取分享页(分享地址, &页面, 错误)) {
        return false;
    }
    char 签名[2048];
    char 文件[32];
    const char *文本 = 页面.数据 ? 页面.数据 : "";
    if (!提取引号值(文本, "isngis", 签名, sizeof(签名)) ||
        !提取文件标识(文本, 文件, sizeof(文件))) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "Lanzou share page format changed; update pkg");
        释放缓冲(&页面);
        return false;
    }
    释放缓冲(&页面);

    ag_buf 表单;
    初始化缓冲(&表单);
    缓冲追加字符串(&表单, "action=downprocess&sign=");
    表单转义(&表单, 签名);
    缓冲追加字符串(&表单, "&kd=1&p=");
    表单转义(&表单, 密码 ? 密码 : "");
    char API[256];
    snprintf(API, sizeof(API),
             "https://apifile2.woozooo.com/ajaxfile.php?file=%s", 文件);
    ag_buf JSON;
    int 状态 = 0;
    int 结果 = 取文本(API, 分享地址, NULL, "POST", 表单.数据, 表单.长度,
                      &JSON, &状态, 错误);
    释放缓冲(&表单);
    if (结果 != AG_OK) {
        return false;
    }
    yyjson_doc *文档 = yyjson_read(JSON.数据 ? JSON.数据 : "", JSON.长度, 0);
    释放缓冲(&JSON);
    if (!文档) {
        设置错误(错误, AG_ERR_INVALID, "invalid Lanzou API response");
        return false;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *代码 = yyjson_obj_get(根, "zt");
    yyjson_val *域 = yyjson_obj_get(根, "dom");
    yyjson_val *路径 = yyjson_obj_get(根, "url");
    yyjson_val *信息 = yyjson_obj_get(根, "inf");
    bool 成功 = yyjson_is_int(代码) && yyjson_get_sint(代码) == 1 &&
                yyjson_is_str(域) && yyjson_is_str(路径);
    if (!成功) {
        设置错误(错误, AG_ERR_INVALID, "Lanzou download rejected: %s",
                yyjson_is_str(信息) ? yyjson_get_str(信息) : "unknown");
    } else {
        int 长度 = snprintf(直链, 直链容量, "%s/file/%s",
                            yyjson_get_str(域), yyjson_get_str(路径));
        if (长度 < 0 || (size_t)长度 >= 直链容量) {
            设置错误(错误, AG_ERR_LIMIT, "Lanzou direct URL too long");
            成功 = false;
        }
    }
    yyjson_doc_free(文档);
    return 成功;
}

/* 一次 HTTP 请求，正文写入已经打开的临时文件。 */
static int 下载一次(const char *地址, FILE *文件, size_t 上限,
                    const ag_tool_exec *执行, const char *cookie,
                    const char *引用, pkg下载接收 *接收,
                    ag_error *错误)
{
    memset(接收, 0, sizeof(*接收));
    接收->文件 = 文件;
    接收->上限 = 上限;
    接收->执行 = 执行;
    char 位置[4096];
    接收->位置 = 位置;
    接收->位置容量 = sizeof(位置);

    const char *头名称[8];
    const char *头值[8];
    size_t 头数量 = 0;
    头名称[头数量] = "User-Agent";
    头值[头数量++] = 蓝奏UA;
    头名称[头数量] = "Accept";
    头值[头数量++] = "*/*";
    头名称[头数量] = "Accept-Encoding";
    头值[头数量++] = "identity";
    if (cookie && *cookie) {
        头名称[头数量] = "Cookie";
        头值[头数量++] = cookie;
    }
    if (引用 && *引用) {
        头名称[头数量] = "Referer";
        头值[头数量++] = 引用;
    }
    ag_http_request 请求 = {
        .方法 = "GET",
        .地址 = 地址,
        .头名称 = 头名称,
        .头值 = 头值,
        .头数量 = 头数量,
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
    char 请求地址[4096];
    char 密码[128];
    拆分下载地址(地址, 请求地址, sizeof(请求地址), 密码, sizeof(密码));
    char 引用[4096] = {0};
    if (是蓝奏地址(请求地址)) {
        if (!密码[0]) {
            设置错误(错误, AG_ERR_INVALID,
                    "Lanzou share URL needs #pwd=<password>");
            return false;
        }
        snprintf(引用, sizeof(引用), "%s", 请求地址);
        char 直链[4096];
        if (!解析蓝奏直链(请求地址, 密码, 直链, sizeof(直链), 错误)) {
            return false;
        }
        snprintf(请求地址, sizeof(请求地址), "%s", 直链);
    }
    char 当前地址[4096];
    if (strlen(请求地址) >= sizeof(当前地址)) {
        设置错误(错误, AG_ERR_INVALID, "url too long");
        return false;
    }
    strcpy(当前地址, 请求地址);

    char cookie[64] = {0};
    int 挑战次数 = 0;
    for (int 跳转 = 0; 跳转 <= PKG_重定向上限 + 2; 跳转++) {
        FILE *文件 = fopen(临时, "wb");
        if (!文件) {
            设置错误(错误, AG_ERR_IO, "cannot create %s: %s", 临时,
                    strerror(errno));
            return false;
        }
        pkg下载接收 接收;
        int 结果 = 下载一次(当前地址, 文件, 上限, 执行,
                            cookie[0] ? cookie : NULL,
                            引用[0] ? 引用 : NULL, &接收, 错误);
        if (fclose(文件) != 0 && 结果 == AG_OK) {
            设置错误(错误, AG_ERR_IO, "cannot flush download file");
            unlink(临时);
            return false;
        }
        if (结果 != AG_OK) {
            unlink(临时);
            return false;
        }
        if (接收.gzip &&
            !解压Gzip文件(临时, 上限, 错误)) {
            unlink(临时);
            return false;
        }
        if (接收.状态 >= 200 && 接收.状态 < 300) {
            char 开头[256] = {0};
            FILE *检查 = fopen(临时, "rb");
            if (检查) {
                size_t 读取 = fread(开头, 1, sizeof(开头) - 1, 检查);
                开头[读取] = '\0';
                fclose(检查);
            }
            if (strstr(开头, "arg1='")) {
                char arg1[41];
                char 值[41];
                if (挑战次数 < 2 && 提取arg1(开头, arg1)) {
                    蓝奏Cookie(arg1, 值);
                    snprintf(cookie, sizeof(cookie), "acw_sc__v2=%s", 值);
                    挑战次数++;
                    unlink(临时);
                    continue;
                }
                设置错误(错误, AG_ERR_UNSUPPORTED,
                        "Lanzou anti-bot challenge failed");
                unlink(临时);
                return false;
            }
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

static bool 检查名字(const char *条目, ag_error *错误)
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

/* 符号链接目标允许 ../，但按词法解析后不能跑出包根。 */
static bool 检查链接目标(const char *名字, const char *目标, ag_error *错误)
{
    if (!目标 || !*目标) {
        return true;
    }
    if (目标[0] == '/') {
        设置错误(错误, AG_ERR_INVALID,
                "archive contains absolute link target: %s -> %s",
                名字, 目标);
        return false;
    }
    long 深度 = 0;
    for (const char *指针 = 名字; *指针; 指针++) {
        if (*指针 == '/') {
            深度++;
        }
    }
    const char *指针 = 目标;
    while (*指针) {
        while (*指针 == '/') {
            指针++;
        }
        if (!*指针) {
            break;
        }
        const char *开始 = 指针;
        while (*指针 && *指针 != '/') {
            指针++;
        }
        size_t 长度 = (size_t)(指针 - 开始);
        if (长度 == 2 && 开始[0] == '.' && 开始[1] == '.') {
            深度--;
            if (深度 < 0) {
                设置错误(错误, AG_ERR_INVALID,
                        "archive link escapes package: %s -> %s",
                        名字, 目标);
                return false;
            }
        } else if (!(长度 == 1 && 开始[0] == '.')) {
            深度++;
        }
    }
    return true;
}

static bool 检查条目(const char *条目, ag_error *错误)
{
    if (!条目 || !*条目) {
        return true;
    }
    char 名字[PATH_MAX];
    const char *目标 = NULL;
    const char *箭头 = strstr(条目, " -> ");
    const char *硬链接 = strstr(条目, " link to ");
    size_t 名字长度 = strlen(条目);
    if (箭头) {
        名字长度 = (size_t)(箭头 - 条目);
        目标 = 箭头 + 4;
    } else if (硬链接) {
        名字长度 = (size_t)(硬链接 - 条目);
        目标 = 硬链接 + 9;
    }
    if (名字长度 >= sizeof(名字)) {
        设置错误(错误, AG_ERR_LIMIT, "archive entry too long");
        return false;
    }
    memcpy(名字, 条目, 名字长度);
    名字[名字长度] = '\0';
    if (!检查名字(名字, 错误)) {
        return false;
    }
    return 检查链接目标(名字, 目标, 错误);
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

static bool 删除目标项(const char *路径, ag_error *错误)
{
    struct stat 信息;
    if (lstat(路径, &信息) != 0) {
        return errno == ENOENT || 错误 == NULL;
    }
    if (S_ISDIR(信息.st_mode) && !S_ISLNK(信息.st_mode)) {
        return pkg删除目录(路径, 错误);
    }
    return unlink(路径) == 0;
}

static bool 合并目录项(const char *源, const char *目标, ag_error *错误)
{
    DIR *目录 = opendir(源);
    if (!目录) {
        设置错误(错误, AG_ERR_IO, "cannot open %s: %s", 源,
                strerror(errno));
        return false;
    }
    bool 成功 = true;
    struct dirent *项;
    while ((项 = readdir(目录)) != NULL) {
        if (strcmp(项->d_name, ".") == 0 || strcmp(项->d_name, "..") == 0) {
            continue;
        }
        char 源路径[PATH_MAX];
        char 目标路径[PATH_MAX];
        if (!拼接路径(源路径, sizeof(源路径), 源, 项->d_name) ||
            !拼接路径(目标路径, sizeof(目标路径), 目标, 项->d_name)) {
            设置错误(错误, AG_ERR_LIMIT, "path too long");
            成功 = false;
            break;
        }
        struct stat 信息;
        if (lstat(源路径, &信息) != 0) {
            设置错误(错误, AG_ERR_IO, "cannot stat %s: %s", 源路径,
                    strerror(errno));
            成功 = false;
            break;
        }
        bool 源是目录 = S_ISDIR(信息.st_mode);
        if (源是目录) {
            struct stat 目标信息;
            if (lstat(目标路径, &目标信息) == 0 &&
                (!S_ISDIR(目标信息.st_mode) ||
                 S_ISLNK(目标信息.st_mode))) {
                if (!删除目标项(目标路径, 错误)) {
                    成功 = false;
                    break;
                }
            }
        } else if (!删除目标项(目标路径, 错误) && errno != ENOENT) {
            成功 = false;
            break;
        }
        if (S_ISLNK(信息.st_mode)) {
            char 链接[PATH_MAX];
            ssize_t 长度 = readlink(源路径, 链接, sizeof(链接) - 1);
            if (长度 < 0 || (size_t)长度 >= sizeof(链接) - 1) {
                设置错误(错误, AG_ERR_IO, "cannot read link %s: %s", 源路径,
                        strerror(errno));
                成功 = false;
                break;
            }
            链接[长度] = '\0';
            if (symlink(链接, 目标路径) != 0) {
                设置错误(错误, AG_ERR_IO, "cannot link %s: %s", 目标路径,
                        strerror(errno));
                成功 = false;
                break;
            }
        } else if (S_ISDIR(信息.st_mode)) {
            if (!创建目录(目标路径, 错误) ||
                !合并目录项(源路径, 目标路径, 错误)) {
                成功 = false;
                break;
            }
        } else if (S_ISREG(信息.st_mode)) {
            FILE *输入 = fopen(源路径, "rb");
            FILE *输出 = 输入 ? fopen(目标路径, "wb") : NULL;
            if (!输入 || !输出) {
                设置错误(错误, AG_ERR_IO, "cannot copy %s: %s", 源路径,
                        strerror(errno));
                if (输入) {
                    fclose(输入);
                }
                if (输出) {
                    fclose(输出);
                }
                成功 = false;
                break;
            }
            unsigned char 块[64 * 1024];
            size_t 数量;
            while ((数量 = fread(块, 1, sizeof(块), 输入)) > 0) {
                if (fwrite(块, 1, 数量, 输出) != 数量) {
                    设置错误(错误, AG_ERR_IO, "cannot write %s", 目标路径);
                    成功 = false;
                    break;
                }
            }
            if (ferror(输入) && 成功) {
                设置错误(错误, AG_ERR_IO, "cannot read %s: %s", 源路径,
                        strerror(errno));
                成功 = false;
            }
            fclose(输入);
            if (fclose(输出) != 0 && 成功) {
                设置错误(错误, AG_ERR_IO, "cannot flush %s: %s", 目标路径,
                        strerror(errno));
                成功 = false;
            }
            if (成功) {
                chmod(目标路径, 信息.st_mode & 07777);
            }
            if (!成功) {
                break;
            }
        }
    }
    closedir(目录);
    return 成功;
}

bool pkg合并目录(const char *源, const char *目标, ag_error *错误)
{
    struct stat 信息;
    if (lstat(源, &信息) != 0 || !S_ISDIR(信息.st_mode)) {
        设置错误(错误, AG_ERR_INVALID, "%s is not a directory", 源);
        return false;
    }
    if (!创建目录(目标, 错误)) {
        return false;
    }
    return 合并目录项(源, 目标, 错误);
}
