#include "attachment_data.h"
#include "agent/path_safety.h"
#include "utf8.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char Base64表[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

char *编码Base64(const void *数据, size_t 长度, size_t *输出长度)
{
    if (输出长度) {
        *输出长度 = 0;
    }
    if (!数据 && 长度 > 0) {
        return NULL;
    }
    if (长度 > (SIZE_MAX - 2) / 4 * 3) {
        return NULL;
    }
    size_t 容量 = ((长度 + 2) / 3) * 4 + 1;
    char *输出 = malloc(容量);
    if (!输出) {
        return NULL;
    }
    const unsigned char *字节 = (const unsigned char *)数据;
    size_t 写入 = 0;
    size_t 位置 = 0;
    while (位置 + 3 <= 长度) {
        输出[写入++] = Base64表[字节[位置] >> 2];
        输出[写入++] = Base64表[((字节[位置] & 0x03) << 4) |
                                 (字节[位置 + 1] >> 4)];
        输出[写入++] = Base64表[((字节[位置 + 1] & 0x0F) << 2) |
                                 (字节[位置 + 2] >> 6)];
        输出[写入++] = Base64表[字节[位置 + 2] & 0x3F];
        位置 += 3;
    }
    size_t 剩余 = 长度 - 位置;
    if (剩余 == 1) {
        输出[写入++] = Base64表[字节[位置] >> 2];
        输出[写入++] = Base64表[(字节[位置] & 0x03) << 4];
        输出[写入++] = '=';
        输出[写入++] = '=';
    } else if (剩余 == 2) {
        输出[写入++] = Base64表[字节[位置] >> 2];
        输出[写入++] = Base64表[((字节[位置] & 0x03) << 4) |
                                 (字节[位置 + 1] >> 4)];
        输出[写入++] = Base64表[(字节[位置 + 1] & 0x0F) << 2];
        输出[写入++] = '=';
    }
    输出[写入] = '\0';
    if (输出长度) {
        *输出长度 = 写入;
    }
    return 输出;
}

/* 附件路径会从会话 JSONL 恢复，不能信任其中的绝对路径或 `..`。
 * 用 openat2 在读取时同时校验+打开，避免 path-safety 的 TOCTOU。 */
static bool 安全读取附件(const char *工作区, const ag_attachment *附件,
                          ag_buf *输出, size_t 上限, bool *截断,
                          ag_error *错误)
{
    if (!工作区 || !*工作区 || !附件 || !附件->路径 || !输出) {
        return false;
    }
    ag_error 本地错误;
    清空错误(&本地错误);
    if (安全读取文件(工作区, 附件->路径, 输出, 上限, 截断, &本地错误)) {
        return true;
    }
    /* 桌面/测试的临时附件在 /tmp；App 私有目录仍会被拒绝。 */
    if (附件->路径[0] == '/') {
        清空错误(&本地错误);
        return 安全读取文件("/tmp", 附件->路径, 输出, 上限, 截断,
                            &本地错误);
    }
    if (错误) {
        *错误 = 本地错误;
    }
    return false;
}

bool 读取附件文本(const char *工作区, const ag_attachment *附件,
                   ag_buf *输出, size_t 最大字节数)
{
    if (!输出) {
        return false;
    }
    重置缓冲(输出);
    size_t 上限 = 最大字节数 ? 最大字节数 : 128 * 1024;
    bool 截断 = false;
    if (!安全读取附件(工作区, 附件, 输出, 上限, &截断, NULL) ||
        输出->长度 == 0 ||
        memchr(输出->数据, '\0', 输出->长度)) {
        重置缓冲(输出);
        return false;
    }
    if (截断) {
        缓冲追加字符串(输出, "\n[附件内容已截断]\n");
    }
    /* 附件可能是任意编码；provider 的 JSON 序列化遇到非法 UTF-8 会失败。 */
    char *清洗 = 清洗UTF8(输出->数据, 输出->长度);
    if (!清洗) {
        重置缓冲(输出);
        return false;
    }
    重置缓冲(输出);
    bool 追加成功 = 缓冲追加(输出, 清洗, strlen(清洗));
    free(清洗);
    if (!追加成功) {
        重置缓冲(输出);
        return false;
    }
    return true;
}

bool 读取附件Base64(const char *工作区, const ag_attachment *附件,
                     char **输出, size_t *输出长度)
{
    if (输出) {
        *输出 = NULL;
    }
    if (输出长度) {
        *输出长度 = 0;
    }
    if (!输出 || !输出长度) {
        return false;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    bool 截断 = false;
    bool 成功 = 安全读取附件(工作区, 附件, &数据, 8u * 1024u * 1024u,
                             &截断, NULL) &&
                !截断 && 数据.长度 > 0;
    if (成功) {
        *输出 = 编码Base64(数据.数据, 数据.长度, 输出长度);
        成功 = *输出 != NULL;
    }
    释放缓冲(&数据);
    return 成功;
}
