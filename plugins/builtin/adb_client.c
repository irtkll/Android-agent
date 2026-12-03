/* 内置 ADB 客户端：CNXN/AUTH/OPEN/WRTE/CLSE 最小实现。
 * 支持两种授权模式：
 *   - classic：明文 TCP + ADB RSA AUTH（默认 127.0.0.1:5555）；
 *   - wireless：Android 11 无线调试，配对后用 TLS 1.3 直接授权。 */
#include "adb_client.h"

#include "adb_key.h"
#include "adb_tls.h"
#include "插件宿主/util.h"

#include "mbedtls/md.h"
#include "mbedtls/rsa.h"

#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#define ADB_CMD_CNXN 0x4e584e43u
#define ADB_CMD_AUTH 0x48545541u
#define ADB_CMD_STLS 0x534c5453u
#define ADB_CMD_OPEN 0x4e45504fu
#define ADB_CMD_OKAY 0x59414b4fu
#define ADB_CMD_WRTE 0x45545257u
#define ADB_CMD_CLSE 0x45534c43u

#define ADB_AUTH_TOKEN 1u
#define ADB_AUTH_SIGNATURE 2u
#define ADB_AUTH_PUBLIC_KEY 3u

static _Thread_local adb取消检查 当前取消检查;
static _Thread_local void *当前取消用户;

void adb设置取消检查(adb取消检查 检查, void *用户)
{
    当前取消检查 = 检查;
    当前取消用户 = 用户;
}

static bool 请求已取消(void)
{
    return 当前取消检查 && 当前取消检查(当前取消用户);
}

#define ADB_PROTOCOL_VERSION 0x01000001u
#define ADB_MAX_PAYLOAD (256u * 1024u)
#define ADB_MAX_MESSAGE (16u * 1024u * 1024u)
#define ADB_KEY_BYTES 256

#define ADB_网络超时毫秒 5000

typedef struct adb消息 {
    uint32_t 命令;
    uint32_t 甲;
    uint32_t 乙;
    unsigned char *数据;
    size_t 长度;
} adb消息;

typedef struct adb传输 {
    int 描述符;
    adb_tls *TLS; /* NULL 表示明文 TCP */
} adb传输;

struct adb持久 {
    pthread_mutex_t 锁;
    adb传输 传输;
    adb_tls TLS;
    adb密钥 密钥;
    bool 已连接;
    bool 密钥已初始化;
    char 主机[128];
    int 端口;
    bool 使用TLS;
    uint32_t 下一本地ID;
};

static uint32_t 读32(const unsigned char *数据)
{
    return (uint32_t)数据[0] | ((uint32_t)数据[1] << 8) |
           ((uint32_t)数据[2] << 16) | ((uint32_t)数据[3] << 24);
}

static void 写32(unsigned char *数据, uint32_t 值)
{
    数据[0] = (unsigned char)(值 & 0xff);
    数据[1] = (unsigned char)((值 >> 8) & 0xff);
    数据[2] = (unsigned char)((值 >> 16) & 0xff);
    数据[3] = (unsigned char)((值 >> 24) & 0xff);
}

static uint32_t 校验和(const unsigned char *数据, size_t 长度)
{
    uint32_t 和 = 0;
    for (size_t 索引 = 0; 索引 < 长度; 索引++) {
        和 += 数据[索引];
    }
    return 和;
}

static int 传输读满(adb传输 *传输, void *数据, size_t 长度,
                   int64_t 截止, ag_error *错误)
{
    if (传输->TLS) {
        return adb_tls读(传输->TLS, 数据, 长度, 截止, 错误);
    }
    unsigned char *游标 = (unsigned char *)数据;
    while (长度 > 0) {
        if (请求已取消()) {
            设置错误(错误, AG_ERR_CANCELLED, "adb command cancelled");
            return AG_ERR_CANCELLED;
        }
        if (当前毫秒() >= 截止) {
            设置错误(错误, AG_ERR_IO, "adb read timeout");
            return AG_ERR_IO;
        }
        struct pollfd 轮询 = {.fd = 传输->描述符, .events = POLLIN};
        int 结果 = poll(&轮询, 1, 1000);
        if (结果 < 0) {
            if (errno == EINTR) {
                continue;
            }
            设置错误(错误, AG_ERR_IO, "adb poll: %s", strerror(errno));
            return AG_ERR_IO;
        }
        if (结果 == 0) {
            continue;
        }
        if (轮询.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            设置错误(错误, AG_ERR_IO, "adb connection closed");
            return AG_ERR_IO;
        }
        ssize_t 数量 = recv(传输->描述符, 游标, 长度, 0);
        if (数量 == 0) {
            设置错误(错误, AG_ERR_IO, "adb connection closed");
            return AG_ERR_IO;
        }
        if (数量 < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            设置错误(错误, AG_ERR_IO, "adb recv: %s", strerror(errno));
            return AG_ERR_IO;
        }
        游标 += (size_t)数量;
        长度 -= (size_t)数量;
    }
    return AG_OK;
}

static int 传输写全(adb传输 *传输, const void *数据, size_t 长度,
                   int64_t 截止, ag_error *错误)
{
    if (传输->TLS) {
        return adb_tls写(传输->TLS, 数据, 长度, 截止, 错误);
    }
    const unsigned char *游标 = (const unsigned char *)数据;
    while (长度 > 0) {
        ssize_t 数量 = send(传输->描述符, 游标, 长度, MSG_NOSIGNAL);
        if (数量 < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                struct pollfd 轮询 = {.fd = 传输->描述符,
                                       .events = POLLOUT};
                if (poll(&轮询, 1, 1000) < 0) {
                    设置错误(错误, AG_ERR_IO, "adb poll: %s",
                            strerror(errno));
                    return AG_ERR_IO;
                }
                continue;
            }
            设置错误(错误, AG_ERR_IO, "adb send: %s", strerror(errno));
            return AG_ERR_IO;
        }
        游标 += (size_t)数量;
        长度 -= (size_t)数量;
        if (当前毫秒() >= 截止) {
            设置错误(错误, AG_ERR_IO, "adb write timeout");
            return AG_ERR_IO;
        }
    }
    return AG_OK;
}

static bool 写消息(adb传输 *传输, uint32_t 命令, uint32_t 甲, uint32_t 乙,
                   const void *数据, size_t 长度, ag_error *错误)
{
    if (长度 > ADB_MAX_PAYLOAD) {
        设置错误(错误, AG_ERR_LIMIT, "adb message is too large");
        return false;
    }
    unsigned char 头[24];
    写32(头, 命令);
    写32(头 + 4, 甲);
    写32(头 + 8, 乙);
    写32(头 + 12, (uint32_t)长度);
    写32(头 + 16, 校验和((const unsigned char *)数据, 长度));
    写32(头 + 20, 命令 ^ 0xffffffffu);
    int64_t 截止 = 当前毫秒() + ADB_网络超时毫秒;
    if (传输写全(传输, 头, sizeof(头), 截止, 错误) != AG_OK) {
        return false;
    }
    return 长度 == 0 ||
           传输写全(传输, 数据, 长度, 截止, 错误) == AG_OK;
}

static bool 读消息(adb传输 *传输, int64_t 截止, adb消息 *消息,
                   ag_error *错误)
{
    memset(消息, 0, sizeof(*消息));
    unsigned char 头[24];
    if (传输读满(传输, 头, sizeof(头), 截止, 错误) != AG_OK) {
        return false;
    }
    消息->命令 = 读32(头);
    消息->甲 = 读32(头 + 4);
    消息->乙 = 读32(头 + 8);
    uint32_t 长度 = 读32(头 + 12);
    uint32_t 校验 = 读32(头 + 16);
    uint32_t 魔数 = 读32(头 + 20);
    if (魔数 != (消息->命令 ^ 0xffffffffu)) {
        设置错误(错误, AG_ERR_INVALID, "adb bad message magic");
        return false;
    }
    if (长度 > ADB_MAX_MESSAGE) {
        设置错误(错误, AG_ERR_LIMIT, "adb message too large");
        return false;
    }
    if (长度 > 0) {
        消息->数据 = malloc((size_t)长度 + 1);
        if (!消息->数据) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return false;
        }
        if (传输读满(传输, 消息->数据, 长度, 截止, 错误) != AG_OK) {
            free(消息->数据);
            消息->数据 = NULL;
            return false;
        }
        消息->数据[长度] = '\0';
        uint32_t 计算 = 校验和(消息->数据, 长度);
        if (getenv("AGENT_ADB_DEBUG")) {
            fprintf(stderr,
                    "adb msg cmd=%08x a0=%u a1=%u len=%u chk=%u calc=%u\n",
                    消息->命令, 消息->甲, 消息->乙, 长度, 校验, 计算);
        }
        /* 新版 adbd 对 CNXN/部分服务包把 data_check 置 0，表示不做校验；
         * 非 0 时仍按 ADB 协议校验。 */
        if (校验 != 0 && 计算 != 校验) {
            设置错误(错误, AG_ERR_INVALID, "adb bad message checksum");
            free(消息->数据);
            消息->数据 = NULL;
            return false;
        }
    }
    消息->长度 = 长度;
    return true;
}

static void 释放消息(adb消息 *消息)
{
    if (消息) {
        free(消息->数据);
        消息->数据 = NULL;
        消息->长度 = 0;
    }
}

static bool 签名令牌(adb密钥 *密钥, const unsigned char *令牌,
                     size_t 长度, unsigned char *签名, size_t *签名长,
                     ag_error *错误)
{
    unsigned char 摘要[20];
    const mbedtls_md_info_t *信息 =
        mbedtls_md_info_from_type(MBEDTLS_MD_SHA1);
    if (!信息 || mbedtls_md(信息, 令牌, 长度, 摘要) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot hash adb token");
        return false;
    }
    size_t 长度结果 = 0;
    int 结果 = mbedtls_pk_sign(adb密钥PKEY(密钥), MBEDTLS_MD_SHA1, 摘要,
                               sizeof(摘要), 签名, ADB_KEY_BYTES,
                               &长度结果, mbedtls_ctr_drbg_random,
                               adb密钥随机源(密钥));
    if (结果 != 0) {
        设置错误(错误, AG_ERR_IO, "cannot sign adb token: %d", 结果);
        return false;
    }
    *签名长 = 长度结果;
    return true;
}

static int 握手(adb传输 *传输, adb密钥 *密钥, bool 发送连接请求,
               ag_error *错误)
{
    static const char 标识[] = "host::";
    if (发送连接请求 &&
        !写消息(传输, ADB_CMD_CNXN, ADB_PROTOCOL_VERSION,
                ADB_MAX_PAYLOAD, 标识, sizeof(标识), 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    bool 已签名 = false;
    bool 已发公钥 = false;
    for (int 轮 = 0; 轮 < 8; 轮++) {
        /* 未授权时不要等满 60 秒：工具调用会一直占住宿主，设置页和感知
         * 轮询全部排队。公钥发完只给 15 秒等用户确认/拒绝。 */
        int64_t 截止 = 当前毫秒() + (已发公钥 ? 15000 : 5000);
        adb消息 消息;
        if (!读消息(传输, 截止, &消息, 错误)) {
            return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
        }
        if (消息.命令 == ADB_CMD_CNXN) {
            释放消息(&消息);
            return AG_OK;
        }
        if (消息.命令 == ADB_CMD_CLSE) {
            释放消息(&消息);
            设置错误(错误, AG_ERR_IO, "adb closed the connection");
            return AG_ERR_IO;
        }
        if (消息.命令 != ADB_CMD_AUTH) {
            释放消息(&消息);
            continue;
        }
        if (消息.甲 == ADB_AUTH_TOKEN && 消息.长度 > 0) {
            if (!已签名) {
                unsigned char 签名[ADB_KEY_BYTES];
                size_t 签名长 = 0;
                bool 签名成功 = 签名令牌(密钥, 消息.数据, 消息.长度,
                                          签名, &签名长, 错误);
                释放消息(&消息);
                if (!签名成功) {
                    return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
                }
                if (!写消息(传输, ADB_CMD_AUTH, ADB_AUTH_SIGNATURE, 0,
                            签名, 签名长, 错误)) {
                    return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
                }
                已签名 = true;
                continue;
            }
            if (!已发公钥) {
                unsigned char 公钥[8 + 512 + 4];
                size_t 公钥长 = 0;
                int 构造 = adb公钥导出(密钥, 公钥, sizeof(公钥),
                                       &公钥长, 错误);
                释放消息(&消息);
                if (构造 != AG_OK) {
                    return 构造;
                }
                if (!写消息(传输, ADB_CMD_AUTH, ADB_AUTH_PUBLIC_KEY, 0,
                            公钥, 公钥长, 错误)) {
                    return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
                }
                已发公钥 = true;
                continue;
            }
            释放消息(&消息);
            设置错误(错误, AG_ERR_PERMISSION,
                    "adb authorization is pending or was denied; approve the "
                    "'Allow USB debugging' prompt on the phone");
            return AG_ERR_PERMISSION;
        }
        释放消息(&消息);
    }
    设置错误(错误, AG_ERR_IO, "adb handshake timed out");
    return AG_ERR_IO;
}

static int 发起STLS(int 描述符, ag_error *错误)
{
    adb传输 明文;
    memset(&明文, 0, sizeof(明文));
    明文.描述符 = 描述符;
    static const char 标识[] = "host::";
    if (!写消息(&明文, ADB_CMD_CNXN, ADB_PROTOCOL_VERSION,
                ADB_MAX_PAYLOAD, 标识, sizeof(标识), 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    adb消息 消息;
    if (!读消息(&明文, 当前毫秒() + 5000, &消息, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    if (消息.命令 != ADB_CMD_STLS) {
        释放消息(&消息);
        设置错误(错误, AG_ERR_IO,
                "wireless adb did not answer with STLS");
        return AG_ERR_IO;
    }
    uint32_t 版本 = 消息.甲 ? 消息.甲 : 0x01000000u;
    释放消息(&消息);
    /* AOSP 客户端收到 STLS 后会回一个 STLS，adbd 收到后才开始 TLS。 */
    if (!写消息(&明文, ADB_CMD_STLS, 版本, 0, NULL, 0, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    return AG_OK;
}

static adb持久 *取持久(adb客户端 *客户端)
{
    if (!客户端) {
        return NULL;
    }
    if (!客户端->持久) {
        adb持久 *持久 = calloc(1, sizeof(*持久));
        if (!持久) {
            return NULL;
        }
        pthread_mutex_init(&持久->锁, NULL);
        持久->传输.描述符 = -1;
        持久->下一本地ID = 1;
        客户端->持久 = 持久;
    }
    return 客户端->持久;
}

static void 持久断开(adb持久 *持久)
{
    if (!持久) {
        return;
    }
    /* 即使 TLS 握手失败，adb_tls 也可能已分配部分资源；关闭函数对空
     * 结构安全。 */
    adb_tls关闭(&持久->TLS);
    if (持久->传输.描述符 >= 0) {
        close(持久->传输.描述符);
    }
    memset(&持久->TLS, 0, sizeof(持久->TLS));
    持久->传输.描述符 = -1;
    持久->传输.TLS = NULL;
    持久->已连接 = false;
}

void adb客户端关闭连接(adb客户端 *客户端)
{
    if (!客户端 || !客户端->持久) {
        return;
    }
    adb持久 *持久 = 客户端->持久;
    pthread_mutex_lock(&持久->锁);
    持久断开(持久);
    if (持久->密钥已初始化) {
        adb密钥销毁(&持久->密钥);
        持久->密钥已初始化 = false;
    }
    pthread_mutex_unlock(&持久->锁);
    pthread_mutex_destroy(&持久->锁);
    free(持久);
    客户端->持久 = NULL;
}

static int 持久连接(adb客户端 *客户端, adb持久 *持久, ag_error *错误)
{
    if (持久->已连接 &&
        strcmp(持久->主机, 客户端->主机) == 0 &&
        持久->端口 == 客户端->端口 &&
        持久->使用TLS == 客户端->使用TLS) {
        return AG_OK;
    }
    持久断开(持久);
    if (!持久->密钥已初始化) {
        int 码 = adb密钥初始化(&持久->密钥, 错误);
        if (码 != AG_OK) {
            return 码;
        }
        持久->密钥已初始化 = true;
    }
    int 码 = adb密钥加载或生成(&持久->密钥, 客户端->密钥路径, 错误);
    if (码 != AG_OK) {
        return 码;
    }
    持久->传输.描述符 = adb_tcp连接(客户端->主机, 客户端->端口, 错误);
    if (持久->传输.描述符 < 0) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    if (客户端->使用TLS) {
        码 = 发起STLS(持久->传输.描述符, 错误);
        if (码 == AG_OK) {
            码 = adb_tls连接(&持久->TLS, 持久->传输.描述符,
                             adb密钥PKEY(&持久->密钥),
                             adb密钥随机源(&持久->密钥), 错误);
        }
        if (码 == AG_OK) {
            持久->传输.TLS = &持久->TLS;
        }
    }
    if (码 == AG_OK) {
        码 = 握手(&持久->传输, &持久->密钥, !客户端->使用TLS, 错误);
    }
    if (码 != AG_OK) {
        持久断开(持久);
        return 码;
    }
    持久->已连接 = true;
    复制字符串(持久->主机, 客户端->主机, sizeof(持久->主机));
    持久->端口 = 客户端->端口;
    持久->使用TLS = 客户端->使用TLS;
    return AG_OK;
}

static int 执行服务(adb客户端 *客户端, const char *服务, int64_t 超时毫秒,
                    size_t 输出上限, ag_buf *输出, ag_error *错误)
{
    if (!客户端 || !服务 || !*服务 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid adb service request");
        return AG_ERR_INVALID;
    }
    adb持久 *持久 = 取持久(客户端);
    if (!持久) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    pthread_mutex_lock(&持久->锁);
    int 结果码 = 持久连接(客户端, 持久, 错误);
    if (结果码 != AG_OK) {
        pthread_mutex_unlock(&持久->锁);
        return 结果码;
    }
    adb传输 *传输 = &持久->传输;
    结果码 = AG_ERR_IO;
    bool 流已结束 = false;
    uint32_t 本地ID = 持久->下一本地ID++;
    if (本地ID == 0) {
        本地ID = 持久->下一本地ID++;
    }
    if (持久->下一本地ID == 0) {
        持久->下一本地ID = 1;
    }
    if (!写消息(传输, ADB_CMD_OPEN, 本地ID, 0, 服务, strlen(服务) + 1,
                错误)) {
        /* 持久连接可能已被 adbd 关闭；重连一次再试。 */
        持久断开(持久);
        结果码 = 持久连接(客户端, 持久, 错误);
        if (结果码 != AG_OK) {
            goto 完成;
        }
        本地ID = 持久->下一本地ID++;
        if (本地ID == 0) {
            本地ID = 持久->下一本地ID++;
        }
        if (持久->下一本地ID == 0) {
            持久->下一本地ID = 1;
        }
        if (!写消息(传输, ADB_CMD_OPEN, 本地ID, 0, 服务,
                    strlen(服务) + 1, 错误)) {
            goto 完成;
        }
    }
    int64_t 截止 = 当前毫秒() + (超时毫秒 > 0 ? 超时毫秒 : 20000);
    bool 已打开 = false;
    for (;;) {
        if (请求已取消()) {
            设置错误(错误, AG_ERR_CANCELLED, "adb command cancelled");
            结果码 = AG_ERR_CANCELLED;
            break;
        }
        adb消息 消息;
        if (!读消息(传输, 截止, &消息, 错误)) {
            break;
        }
        /* adbd 在复用 transport 时可能还有上一条流的 CLSE；只处理
         * remote-id 等于本次 OPEN 的 local-id 的消息。 */
        if (消息.乙 != 本地ID) {
            释放消息(&消息);
            continue;
        }
        if (getenv("AGENT_ADB_DEBUG")) {
            fprintf(stderr, "adb service msg cmd=%08x a0=%u a1=%u len=%zu\n",
                    消息.命令, 消息.甲, 消息.乙, 消息.长度);
        }
        if (消息.命令 == ADB_CMD_OKAY) {
            已打开 = true;
            释放消息(&消息);
            continue;
        }
        if (消息.命令 == ADB_CMD_WRTE) {
            if (消息.长度 > 0) {
                size_t 消息长度 = 消息.长度;
                size_t 剩余 = 输出上限 > 输出->长度
                                  ? 输出上限 - 输出->长度
                                  : 0;
                size_t 追加 = 消息长度 < 剩余 ? 消息长度 : 剩余;
                if (追加 > 0) {
                    缓冲追加(输出, 消息.数据, 追加);
                }
                uint32_t 甲 = 消息.甲;
                uint32_t 乙 = 消息.乙;
                释放消息(&消息);
                /* ADB 流控：每个 WRTE 必须回 OKAY，否则大输出会停住。
                 * 回包把收到的 (peer, local) 交换为 (local, peer)。 */
                if (!写消息(传输, ADB_CMD_OKAY, 乙, 甲, NULL, 0,
                            错误)) {
                    break;
                }
                if (追加 < 消息长度) {
                    结果码 = AG_OK;
                    break;
                }
            } else {
                释放消息(&消息);
            }
            continue;
        }
        if (消息.命令 == ADB_CMD_CLSE) {
            释放消息(&消息);
            结果码 = AG_OK;
            流已结束 = true;
            break;
        }
        释放消息(&消息);
    }
    if (结果码 != AG_OK && !已打开 && 错误 && !错误->消息[0]) {
        设置错误(错误, AG_ERR_IO, "adb service did not open");
    }
完成:
    /* 只有正常收到 CLSE 才能复用 transport；超时、截断或 I/O 错误会留下
     * 未读完的流，必须断开，避免下一条命令读到上一条的残留数据。 */
    if (!流已结束) {
        持久断开(持久);
    }
    pthread_mutex_unlock(&持久->锁);
    return 结果码;
}

int adb原始服务(adb客户端 *客户端, const char *服务, int64_t 超时毫秒,
                size_t 输出上限, ag_buf *输出, ag_error *错误)
{
    return 执行服务(客户端, 服务, 超时毫秒, 输出上限, 输出, 错误);
}

int adb执行(adb客户端 *客户端, const char *命令, int64_t 超时毫秒,
            size_t 输出上限, ag_buf *输出, int *退出码, ag_error *错误)
{
    if (退出码) {
        *退出码 = -1;
    }
    if (!命令 || !*命令) {
        设置错误(错误, AG_ERR_INVALID, "missing adb command");
        return AG_ERR_INVALID;
    }
    size_t 容量 = strlen(命令) + 96;
    char *服务 = malloc(容量);
    if (!服务) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    snprintf(服务, 容量, "shell:%s; echo __AGENT_ADB_EXIT__$?", 命令);
    int 结果码 = 执行服务(客户端, 服务, 超时毫秒, 输出上限, 输出, 错误);
    free(服务);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    if (输出->数据 && 输出->长度) {
        size_t 写入 = 0;
        for (size_t 索引 = 0; 索引 < 输出->长度; 索引++) {
            if (输出->数据[索引] != '\0') {
                输出->数据[写入++] = 输出->数据[索引];
            }
        }
        输出->数据[写入] = '\0';
        输出->长度 = 写入;
    }
    char *标记 = 输出->数据
                     ? strstr(输出->数据, "__AGENT_ADB_EXIT__")
                     : NULL;
    if (标记) {
        if (退出码) {
            *退出码 = atoi(标记 + strlen("__AGENT_ADB_EXIT__"));
        }
        size_t 新长度 = (size_t)(标记 - 输出->数据);
        while (新长度 > 0 &&
               (输出->数据[新长度 - 1] == '\n' ||
                输出->数据[新长度 - 1] == '\r')) {
            新长度--;
        }
        输出->长度 = 新长度;
        输出->数据[新长度] = '\0';
    }
    return AG_OK;
}
