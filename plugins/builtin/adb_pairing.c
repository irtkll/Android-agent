/* Android 11 无线调试配对。
 *
 * 协议（AOSP adb pairing_connection / pairing_auth）：
 *   1. TLS 1.3 连接配对端口，客户端证书用 ADB RSA 密钥自签名；
 *   2. 从 TLS 导出 64 字节 keying material，追加到 6 位配对码后作为 SPAKE2 密码；
 *   3. 交换 SPAKE2 消息，得到 key material，HKDF-SHA256 派生 AES-128-GCM 密钥；
 *   4. 加密交换 8192 字节 PeerInfo：客户端发送 ADB 公钥，服务端返回设备 GUID。
 *
 * SPAKE2 在 Android 系统 libcrypto（BoringSSL）里，运行时 dlopen 使用。 */
#include "adb_pairing.h"

#include "adb_key.h"
#include "adb_tls.h"
#include "插件宿主/util.h"
#include "yyjson.h"

#include "mbedtls/gcm.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/md.h"

#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

const char adb配对服务类型[] = "_adb-tls-pairing._tcp.local";
const char adb连接服务类型[] = "_adb-tls-connect._tcp.local";

int adb系统无线端口(void)
{
#ifdef __ANDROID__
    char 值[PROP_VALUE_MAX] = {0};
    int 长度 = __system_property_get("service.adb.tls.port", 值);
    if (长度 <= 0) {
        return 0;
    }
    int 端口 = atoi(值);
    return 端口 > 0 && 端口 <= 65535 ? 端口 : 0;
#else
    return 0;
#endif
}

#define 配对包版本 1
#define 配对类型SPAKE2 0
#define 配对类型PEERINFO 1
#define 配对最大负载 (8192u * 2u)
#define 配对最大消息 16384u
#define 配对超时毫秒 30000
#define 配对节点大小 8192u
#define 导出密钥长度 64u

typedef struct 配对节点信息 {
    uint8_t 类型;
    uint8_t 数据[配对节点大小 - 1];
} __attribute__((packed)) 配对节点信息;

typedef struct spake2接口 {
    void *库;
    void *(*新建)(int 角色, const unsigned char *我方名, size_t 我方长,
                  const unsigned char *对方名, size_t 对方长);
    void (*释放)(void *上下文);
    int (*生成)(void *上下文, unsigned char *输出, size_t *输出长,
                size_t 容量, const unsigned char *密码, size_t 密码长);
    int (*处理)(void *上下文, unsigned char *密钥, size_t *密钥长,
                size_t 容量, const unsigned char *对方消息,
                size_t 对方消息长);
} spake2接口;

static bool 加载SPAKE2(spake2接口 *接口, ag_error *错误)
{
    memset(接口, 0, sizeof(*接口));
    static const char *候选[] = {
        "libcrypto.so",
        "/system/lib64/libcrypto.so",
        "/system/lib/libcrypto.so",
        "/apex/com.android.conscrypt/lib64/libcrypto.so",
    };
    for (size_t 索引 = 0; 索引 < sizeof(候选) / sizeof(候选[0]); 索引++) {
        接口->库 = dlopen(候选[索引], RTLD_NOW | RTLD_LOCAL);
        if (接口->库) {
            break;
        }
    }
    if (!接口->库) {
        const char *原因 = dlerror();
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "cannot load system libcrypto for SPAKE2: %s",
                原因 ? 原因 : "unknown error");
        return false;
    }
    接口->新建 = (void *(*)(int, const unsigned char *, size_t,
                            const unsigned char *, size_t))
        dlsym(接口->库, "SPAKE2_CTX_new");
    接口->释放 = (void (*)(void *))dlsym(接口->库, "SPAKE2_CTX_free");
    接口->生成 = (int (*)(void *, unsigned char *, size_t *, size_t,
                          const unsigned char *, size_t))
        dlsym(接口->库, "SPAKE2_generate_msg");
    接口->处理 = (int (*)(void *, unsigned char *, size_t *, size_t,
                          const unsigned char *, size_t))
        dlsym(接口->库, "SPAKE2_process_msg");
    if (!接口->新建 || !接口->释放 || !接口->生成 || !接口->处理) {
        dlclose(接口->库);
        memset(接口, 0, sizeof(*接口));
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "system libcrypto does not export the SPAKE2 API");
        return false;
    }
    return true;
}

static void 释放SPAKE2(spake2接口 *接口)
{
    if (接口 && 接口->库) {
        dlclose(接口->库);
        接口->库 = NULL;
    }
}

static int 写满(adb_tls *TLS, const void *数据, size_t 长度, int 超时毫秒,
               ag_error *错误)
{
    return adb_tls写(TLS, 数据, 长度,
                    当前毫秒() + (超时毫秒 > 0 ? 超时毫秒 : 配对超时毫秒),
                    错误);
}

static int 写配对包(adb_tls *TLS, uint8_t 类型, const void *负载,
                    uint32_t 长度, int 超时毫秒, ag_error *错误)
{
    if (长度 == 0 || 长度 > 配对最大负载) {
        设置错误(错误, AG_ERR_LIMIT, "invalid pairing packet size");
        return AG_ERR_LIMIT;
    }
    unsigned char 头[6];
    头[0] = 配对包版本;
    头[1] = 类型;
    uint32_t 网络长度 = htonl(长度);
    memcpy(头 + 2, &网络长度, sizeof(网络长度));
    int 结果 = 写满(TLS, 头, sizeof(头), 超时毫秒, 错误);
    if (结果 != AG_OK) {
        return 结果;
    }
    return 写满(TLS, 负载, 长度, 超时毫秒, 错误);
}

static int 读配对包(adb_tls *TLS, uint8_t *类型, unsigned char **负载,
                    uint32_t *长度, int 超时毫秒, ag_error *错误)
{
    *类型 = 0;
    *负载 = NULL;
    *长度 = 0;
    unsigned char 头[6];
    int64_t 截止 = 当前毫秒() +
                   (超时毫秒 > 0 ? 超时毫秒 : 配对超时毫秒);
    int 结果 = adb_tls读(TLS, 头, sizeof(头), 截止, 错误);
    if (结果 != AG_OK) {
        return 结果;
    }
    if (头[0] != 配对包版本) {
        设置错误(错误, AG_ERR_INVALID,
                "adb pairing packet version mismatch: %u", 头[0]);
        return AG_ERR_INVALID;
    }
    if (头[1] != 配对类型SPAKE2 && 头[1] != 配对类型PEERINFO) {
        设置错误(错误, AG_ERR_INVALID,
                "unknown adb pairing packet type: %u", 头[1]);
        return AG_ERR_INVALID;
    }
    uint32_t 网络长度 = 0;
    memcpy(&网络长度, 头 + 2, sizeof(网络长度));
    uint32_t 大小 = ntohl(网络长度);
    if (大小 == 0 || 大小 > 配对最大负载) {
        设置错误(错误, AG_ERR_LIMIT,
                "adb pairing payload is out of range: %u", 大小);
        return AG_ERR_LIMIT;
    }
    unsigned char *缓冲 = malloc((size_t)大小 + 1);
    if (!缓冲) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    结果 = adb_tls读(TLS, 缓冲, 大小,
                    当前毫秒() +
                        (超时毫秒 > 0 ? 超时毫秒 : 配对超时毫秒),
                    错误);
    if (结果 != AG_OK) {
        free(缓冲);
        return 结果;
    }
    缓冲[大小] = '\0';
    *类型 = 头[1];
    *负载 = 缓冲;
    *长度 = 大小;
    return AG_OK;
}

static int 派生AES密钥(const unsigned char *材料, size_t 材料长,
                      unsigned char 密钥[16], ag_error *错误)
{
    const mbedtls_md_info_t *信息 =
        mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!信息) {
        设置错误(错误, AG_ERR_IO, "SHA-256 is unavailable");
        return AG_ERR_IO;
    }
    static const unsigned char 信息文本[] =
        "adb pairing_auth aes-128-gcm key";
    int 结果 = mbedtls_hkdf(信息, NULL, 0, 材料, 材料长,
                            信息文本, sizeof(信息文本) - 1, 密钥, 16);
    if (结果 != 0) {
        设置错误(错误, AG_ERR_IO, "cannot derive pairing AES key: %d",
                结果);
        return AG_ERR_IO;
    }
    return AG_OK;
}

static void 填充随机数(unsigned char 随机数[12])
{
    /* AOSP 把 uint64 序号按本机字节序写入 nonce 前 8 字节；
     * 首次加密序号为 0，因此 nonce 全零。 */
    memset(随机数, 0, 12);
}

static int 加密节点信息(const unsigned char 密钥[16],
                        const 配对节点信息 *信息,
                        unsigned char *输出, size_t 容量,
                        size_t *输出长度, ag_error *错误)
{
    if (容量 < sizeof(*信息) + 16) {
        设置错误(错误, AG_ERR_LIMIT, "pairing cipher buffer is too small");
        return AG_ERR_LIMIT;
    }
    unsigned char 随机数[12];
    填充随机数(随机数);
    mbedtls_gcm_context GCM;
    mbedtls_gcm_init(&GCM);
    int 结果 = mbedtls_gcm_setkey(&GCM, MBEDTLS_CIPHER_ID_AES,
                                  密钥, 128);
    if (结果 == 0) {
        结果 = mbedtls_gcm_crypt_and_tag(
            &GCM, MBEDTLS_GCM_ENCRYPT, sizeof(*信息), 随机数,
            sizeof(随机数), NULL, 0, (const unsigned char *)信息,
            输出, 16, 输出 + sizeof(*信息));
    }
    mbedtls_gcm_free(&GCM);
    if (结果 != 0) {
        设置错误(错误, AG_ERR_IO, "cannot encrypt pairing peer info: %d",
                结果);
        return AG_ERR_IO;
    }
    *输出长度 = sizeof(*信息) + 16;
    return AG_OK;
}

static int 解密节点信息(const unsigned char 密钥[16],
                        const unsigned char *输入, size_t 输入长度,
                        配对节点信息 *信息, ag_error *错误)
{
    if (输入长度 != sizeof(*信息) + 16) {
        设置错误(错误, AG_ERR_INVALID,
                "unexpected pairing peer info size: %zu", 输入长度);
        return AG_ERR_INVALID;
    }
    unsigned char 随机数[12];
    填充随机数(随机数);
    mbedtls_gcm_context GCM;
    mbedtls_gcm_init(&GCM);
    int 结果 = mbedtls_gcm_setkey(&GCM, MBEDTLS_CIPHER_ID_AES,
                                  密钥, 128);
    if (结果 == 0) {
        结果 = mbedtls_gcm_auth_decrypt(
            &GCM, sizeof(*信息), 随机数, sizeof(随机数), NULL, 0,
            输入 + sizeof(*信息), 16, 输入,
            (unsigned char *)信息);
    }
    mbedtls_gcm_free(&GCM);
    if (结果 != 0) {
        设置错误(错误, AG_ERR_PERMISSION,
                "pairing failed: wrong code or the peer rejected it");
        return AG_ERR_PERMISSION;
    }
    return AG_OK;
}

int adb配对(const adb配对选项 *选项, adb配对结果 *结果,
            ag_error *错误)
{
    if (!选项 || !结果 || !选项->密钥路径[0] || !选项->配对码[0]) {
        设置错误(错误, AG_ERR_INVALID,
                "pairing requires a key path and a pairing code");
        return AG_ERR_INVALID;
    }
    size_t 配对码长 = strlen(选项->配对码);
    if (配对码长 > 32) {
        设置错误(错误, AG_ERR_INVALID, "pairing code is too long");
        return AG_ERR_INVALID;
    }
    memset(结果, 0, sizeof(*结果));
    int 超时 = 选项->超时毫秒 > 0 ? 选项->超时毫秒 : 配对超时毫秒;

    char 配对主机[128];
    复制字符串(配对主机,
                选项->配对主机[0] ? 选项->配对主机 : "127.0.0.1",
                sizeof(配对主机));
    int 配对端口 = 选项->配对端口;
    if (配对端口 <= 0 || 配对端口 > 65535) {
        ag_error 发现错误;
        清空错误(&发现错误);
        bool 本机配对 = strcmp(配对主机, "127.0.0.1") == 0 ||
                        strcmp(配对主机, "localhost") == 0;
        int 发现码 = 本机配对
                         ? adb发现本机端口(adb配对服务类型, 4000,
                                          &配对端口, NULL, 0, &发现错误)
                         : adb发现端口(adb配对服务类型, 4000,
                                      &配对端口, NULL, 0, &发现错误);
        if (发现码 != AG_OK) {
            设置错误(错误, AG_ERR_IO,
                    "no pairing service found; open Wireless debugging > "
                    "Pair device with pairing code and enter its IP:port "
                    "(%s)",
                    发现错误.消息[0] ? 发现错误.消息 : "mDNS timeout");
            return AG_ERR_IO;
        }
    }

    adb密钥 密钥;
    int 结果码 = adb密钥初始化(&密钥, 错误);
    if (结果码 == AG_OK) {
        结果码 = adb密钥加载或生成(&密钥, 选项->密钥路径, 错误);
    }
    if (结果码 != AG_OK) {
        adb密钥销毁(&密钥);
        return 结果码;
    }

    int 描述符 = adb_tcp连接(配对主机, 配对端口, 错误);
    if (描述符 < 0) {
        adb密钥销毁(&密钥);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    adb_tls TLS;
    memset(&TLS, 0, sizeof(TLS));
    结果码 = adb_tls连接(&TLS, 描述符, adb密钥PKEY(&密钥),
                          adb密钥随机源(&密钥), 错误);
    if (结果码 != AG_OK) {
        adb_tls关闭(&TLS);
        close(描述符);
        adb密钥销毁(&密钥);
        return 结果码;
    }

    unsigned char 导出[导出密钥长度];
    结果码 = adb_tls导出密钥(&TLS, 导出, sizeof(导出), 错误);
    if (结果码 != AG_OK) {
        goto 失败;
    }

    unsigned char 密码[128];
    if (配对码长 + sizeof(导出) > sizeof(密码)) {
        设置错误(错误, AG_ERR_INVALID, "pairing code is too long");
        结果码 = AG_ERR_INVALID;
        goto 失败;
    }
    memcpy(密码, 选项->配对码, 配对码长);
    memcpy(密码 + 配对码长, 导出, sizeof(导出));
    size_t 密码长 = 配对码长 + sizeof(导出);

    spake2接口 SPAKE2;
    if (!加载SPAKE2(&SPAKE2, 错误)) {
        结果码 = AG_ERR_UNSUPPORTED;
        goto 失败;
    }
    static const char 客户端名[] = "adb pair client";
    static const char 服务端名[] = "adb pair server";
    void *认证 = SPAKE2.新建(0, (const unsigned char *)客户端名,
                            sizeof(客户端名),
                            (const unsigned char *)服务端名,
                            sizeof(服务端名));
    if (!认证) {
        设置错误(错误, AG_ERR_IO, "cannot create SPAKE2 context");
        释放SPAKE2(&SPAKE2);
        结果码 = AG_ERR_IO;
        goto 失败;
    }
    unsigned char 我方消息[32];
    size_t 我方长 = 0;
    int 生成 = SPAKE2.生成(认证, 我方消息, &我方长,
                           sizeof(我方消息), 密码, 密码长);
    if (生成 != 1 || 我方长 == 0) {
        设置错误(错误, AG_ERR_IO, "cannot generate SPAKE2 message");
        SPAKE2.释放(认证);
        释放SPAKE2(&SPAKE2);
        结果码 = AG_ERR_IO;
        goto 失败;
    }
    uint8_t 类型 = 0;
    unsigned char *对方消息 = NULL;
    uint32_t 对方长 = 0;
    结果码 = 写配对包(&TLS, 配对类型SPAKE2, 我方消息,
                      (uint32_t)我方长, 超时, 错误);
    if (结果码 == AG_OK) {
        结果码 = 读配对包(&TLS, &类型, &对方消息, &对方长, 超时, 错误);
    }
    if (结果码 == AG_OK && 类型 != 配对类型SPAKE2) {
        设置错误(错误, AG_ERR_INVALID,
                "expected SPAKE2 packet, got type %u", 类型);
        结果码 = AG_ERR_INVALID;
    }
    unsigned char 材料[64];
    size_t 材料长 = 0;
    if (结果码 == AG_OK) {
        生成 = SPAKE2.处理(认证, 材料, &材料长, sizeof(材料),
                           对方消息, 对方长);
        if (生成 != 1 || 材料长 == 0) {
            设置错误(错误, AG_ERR_PERMISSION,
                    "pairing failed: wrong pairing code");
            结果码 = AG_ERR_PERMISSION;
        }
    }
    free(对方消息);
    SPAKE2.释放(认证);
    释放SPAKE2(&SPAKE2);
    if (结果码 != AG_OK) {
        goto 失败;
    }

    unsigned char AES密钥[16];
    结果码 = 派生AES密钥(材料, 材料长, AES密钥, 错误);
    if (结果码 != AG_OK) {
        goto 失败;
    }

    配对节点信息 节点;
    memset(&节点, 0, sizeof(节点));
    节点.类型 = 0; /* ADB_RSA_PUB_KEY */
    char 公钥文本[2048];
    结果码 = adb公钥文本(&密钥, 公钥文本, sizeof(公钥文本), 错误);
    if (结果码 != AG_OK) {
        goto 失败;
    }
    size_t 公钥长度 = strlen(公钥文本);
    if (公钥长度 + 1 > sizeof(节点.数据)) {
        设置错误(错误, AG_ERR_LIMIT, "adb public key is too large");
        结果码 = AG_ERR_LIMIT;
        goto 失败;
    }
    memcpy(节点.数据, 公钥文本, 公钥长度 + 1);

    unsigned char 密文[配对节点大小 + 16];
    size_t 密文长度 = 0;
    结果码 = 加密节点信息(AES密钥, &节点, 密文, sizeof(密文),
                           &密文长度, 错误);
    if (结果码 == AG_OK) {
        结果码 = 写配对包(&TLS, 配对类型PEERINFO, 密文,
                          (uint32_t)密文长度, 超时, 错误);
    }
    unsigned char *对方密文 = NULL;
    uint32_t 对方密文长 = 0;
    if (结果码 == AG_OK) {
        结果码 = 读配对包(&TLS, &类型, &对方密文, &对方密文长, 超时,
                          错误);
    }
    if (结果码 == AG_OK && 类型 != 配对类型PEERINFO) {
        设置错误(错误, AG_ERR_INVALID,
                "expected PEER_INFO packet, got type %u", 类型);
        结果码 = AG_ERR_INVALID;
    }
    配对节点信息 对方节点;
    if (结果码 == AG_OK) {
        结果码 = 解密节点信息(AES密钥, 对方密文, 对方密文长,
                               &对方节点, 错误);
    }
    free(对方密文);
    if (结果码 != AG_OK) {
        goto 失败;
    }
    if (对方节点.类型 != 1) { /* ADB_DEVICE_GUID */
        设置错误(错误, AG_ERR_INVALID,
                "paired but the device returned unknown peer info type %u",
                对方节点.类型);
        结果码 = AG_ERR_INVALID;
        goto 失败;
    }
    size_t GUID长度 = strnlen((const char *)对方节点.数据,
                              sizeof(对方节点.数据));
    if (GUID长度 == 0 || GUID长度 >= sizeof(结果->设备GUID)) {
        设置错误(错误, AG_ERR_INVALID,
                "paired but the device GUID is invalid");
        结果码 = AG_ERR_INVALID;
        goto 失败;
    }
    memcpy(结果->设备GUID, 对方节点.数据, GUID长度);
    结果->设备GUID[GUID长度] = '\0';

    if (strcmp(配对主机, "127.0.0.1") != 0 &&
        strcmp(配对主机, "localhost") != 0) {
        复制字符串(结果->连接主机, 配对主机,
                    sizeof(结果->连接主机));
    } else {
        复制字符串(结果->连接主机, "127.0.0.1",
                    sizeof(结果->连接主机));
    }
    结果->连接端口 = 选项->连接端口;
    if (结果->连接端口 <= 0 &&
        (strcmp(结果->连接主机, "127.0.0.1") == 0 ||
         strcmp(结果->连接主机, "localhost") == 0)) {
        结果->连接端口 = adb系统无线端口();
    }
    if (结果->连接端口 <= 0 || 结果->连接端口 > 65535) {
        结果->连接端口 = 0;
        /* 连接服务在开启无线调试时已经注册，给 mDNS 一点时间。 */
        for (int 尝试 = 0; 尝试 < 3 && 结果->连接端口 == 0; 尝试++) {
            ag_error 发现错误;
            清空错误(&发现错误);
            bool 本机 = strcmp(结果->连接主机, "127.0.0.1") == 0 ||
                        strcmp(结果->连接主机, "localhost") == 0;
            if (本机) {
                (void)adb发现本机端口(adb连接服务类型, 3000,
                                     &结果->连接端口, NULL, 0,
                                     &发现错误);
            } else {
                (void)adb发现端口(adb连接服务类型, 3000,
                                 &结果->连接端口, NULL, 0,
                                 &发现错误);
            }
        }
    }
    结果->端口已发现 = 结果->连接端口 > 0 &&
                      结果->连接端口 <= 65535;

    结果码 = AG_OK;
失败:
    adb_tls关闭(&TLS);
    close(描述符);
    adb密钥销毁(&密钥);
    return 结果码;
}

/* ---------------- mDNS 发现 ---------------- */

static uint16_t 读网络16(const unsigned char *数据)
{
    return (uint16_t)(((uint16_t)数据[0] << 8) | 数据[1]);
}

static uint32_t 读网络32(const unsigned char *数据)
{
    return ((uint32_t)数据[0] << 24) | ((uint32_t)数据[1] << 16) |
           ((uint32_t)数据[2] << 8) | 数据[3];
}

static void 写网络16(unsigned char *数据, uint16_t 值)
{
    数据[0] = (unsigned char)(值 >> 8);
    数据[1] = (unsigned char)(值 & 0xff);
}

static bool 名字以服务结尾(const char *名字, const char *服务)
{
    size_t 名字长 = strlen(名字);
    size_t 服务长 = strlen(服务);
    if (名字长 < 服务长) {
        return false;
    }
    const char *尾部 = 名字 + 名字长 - 服务长;
    if (尾部 > 名字 && 尾部[-1] != '.') {
        return false;
    }
    return strcasecmp(尾部, 服务) == 0;
}

/* 解析 DNS 名字，支持压缩指针；下一偏移指向名字之后。 */
static bool 解析名字(const unsigned char *包, size_t 包长, size_t 偏移,
                     char *输出, size_t 容量, size_t *下一偏移)
{
    if (!输出 || 容量 == 0) {
        return false;
    }
    size_t 位置 = 偏移;
    size_t 下一 = 0;
    size_t 写入 = 0;
    bool 已跳转 = false;
    int 跳转次数 = 0;
    输出[0] = '\0';
    for (;;) {
        if (位置 >= 包长) {
            return false;
        }
        uint8_t 长度 = 包[位置];
        if ((长度 & 0xc0) == 0xc0) {
            if (位置 + 1 >= 包长) {
                return false;
            }
            size_t 指针 = ((size_t)(长度 & 0x3f) << 8) |
                          (size_t)包[位置 + 1];
            if (!已跳转) {
                下一 = 位置 + 2;
            }
            已跳转 = true;
            位置 = 指针;
            if (++跳转次数 > 16) {
                return false;
            }
            continue;
        }
        if (长度 == 0) {
            if (!已跳转) {
                下一 = 位置 + 1;
            }
            break;
        }
        if (长度 > 63 || 位置 + 1 + 长度 > 包长) {
            return false;
        }
        if (写入 > 0) {
            if (写入 + 1 >= 容量) {
                return false;
            }
            输出[写入++] = '.';
        }
        if (写入 + 长度 + 1 > 容量) {
            return false;
        }
        memcpy(输出 + 写入, 包 + 位置 + 1, 长度);
        写入 += 长度;
        位置 += 1 + 长度;
    }
    输出[写入] = '\0';
    if (下一偏移) {
        *下一偏移 = 下一;
    }
    return 写入 > 0;
}

static size_t 编码查询(unsigned char *包, size_t 容量, const char *服务)
{
    if (容量 < 64) {
        return 0;
    }
    memset(包, 0, 12);
    写网络16(包 + 4, 1);
    size_t 偏移 = 12;
    const char *游标 = 服务;
    while (*游标) {
        const char *点 = strchr(游标, '.');
        size_t 长度 = 点 ? (size_t)(点 - 游标) : strlen(游标);
        if (长度 == 0) {
            if (!点) {
                break;
            }
            游标 = 点 + 1;
            continue;
        }
        if (长度 > 63 || 偏移 + 1 + 长度 + 6 > 容量) {
            return 0;
        }
        包[偏移++] = (unsigned char)长度;
        memcpy(包 + 偏移, 游标, 长度);
        偏移 += 长度;
        if (!点) {
            break;
        }
        游标 = 点 + 1;
    }
    包[偏移++] = 0;
    写网络16(包 + 偏移, 12); /* PTR */
    偏移 += 2;
    写网络16(包 + 偏移, 1 | 0x8000); /* IN + 请求单播响应 */
    偏移 += 2;
    return 偏移;
}

static bool 本机端口可连接(int 端口)
{
    int 描述符 = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (描述符 < 0) {
        return false;
    }
    struct sockaddr_in 地址;
    memset(&地址, 0, sizeof(地址));
    地址.sin_family = AF_INET;
    地址.sin_port = htons((uint16_t)端口);
    地址.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool 成功 = connect(描述符, (struct sockaddr *)&地址,
                        sizeof(地址)) == 0;
    close(描述符);
    return 成功;
}

static int 解析响应(const unsigned char *包, size_t 包长,
                    const char *服务, char *实例, size_t 实例容量,
                    int *端口, bool 验证本机)
{
    if (包长 < 12) {
        return 0;
    }
    uint16_t 问题数 = 读网络16(包 + 4);
    uint16_t 回答数 = 读网络16(包 + 6);
    uint16_t 权威数 = 读网络16(包 + 8);
    uint16_t 附加数 = 读网络16(包 + 10);
    size_t 偏移 = 12;
    char 名字[512];
    for (uint16_t 索引 = 0; 索引 < 问题数; 索引++) {
        if (!解析名字(包, 包长, 偏移, 名字, sizeof(名字), &偏移)) {
            return 0;
        }
        if (偏移 + 4 > 包长) {
            return 0;
        }
        偏移 += 4;
    }
    unsigned 总记录 = (unsigned)回答数 + 权威数 + 附加数;
    for (unsigned 索引 = 0; 索引 < 总记录; 索引++) {
        size_t 名字偏移 = 偏移;
        if (!解析名字(包, 包长, 偏移, 名字, sizeof(名字), &偏移)) {
            return 0;
        }
        if (偏移 + 10 > 包长) {
            return 0;
        }
        uint16_t 类型 = 读网络16(包 + 偏移);
        uint16_t 类别 = 读网络16(包 + 偏移 + 2);
        (void)读网络32(包 + 偏移 + 4);
        uint16_t 数据长 = 读网络16(包 + 偏移 + 8);
        偏移 += 10;
        if (偏移 + 数据长 > 包长) {
            return 0;
        }
        if (类型 == 33 && (类别 & 0x7fff) == 1 && 数据长 >= 6 &&
            名字以服务结尾(名字, 服务)) {
            int 候选 = (int)读网络16(包 + 偏移 + 4);
            if (候选 > 0 && 候选 <= 65535 &&
                (!验证本机 || 本机端口可连接(候选))) {
                if (实例 && 实例容量 > 0) {
                    复制字符串(实例, 名字, 实例容量);
                }
                *端口 = 候选;
                (void)名字偏移;
                return 1;
            }
        }
        偏移 += 数据长;
    }
    return 0;
}

static int 发现端口内部(const char *服务类型, int 超时毫秒, int *端口,
                      char *实例, size_t 实例容量, bool 验证本机,
                      ag_error *错误)
{
    if (!服务类型 || !*服务类型 || !端口) {
        设置错误(错误, AG_ERR_INVALID, "invalid mDNS discovery request");
        return AG_ERR_INVALID;
    }
    *端口 = 0;
    if (实例 && 实例容量) {
        实例[0] = '\0';
    }
    unsigned char 查询[512];
    size_t 查询长 = 编码查询(查询, sizeof(查询), 服务类型);
    if (查询长 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid mDNS service name");
        return AG_ERR_INVALID;
    }
    int 单播 = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (单播 < 0) {
        设置错误(错误, AG_ERR_IO, "cannot create mDNS socket: %s",
                strerror(errno));
        return AG_ERR_IO;
    }
    unsigned char TTL = 255;
    (void)setsockopt(单播, IPPROTO_IP, IP_MULTICAST_TTL, &TTL,
                     sizeof(TTL));
    unsigned char 回环 = 1;
    (void)setsockopt(单播, IPPROTO_IP, IP_MULTICAST_LOOP, &回环,
                     sizeof(回环));

    struct sockaddr_in 目标;
    memset(&目标, 0, sizeof(目标));
    目标.sin_family = AF_INET;
    目标.sin_port = htons(5353);
    (void)inet_pton(AF_INET, "127.0.0.1", &目标.sin_addr);
    (void)sendto(单播, 查询, 查询长, 0,
                 (struct sockaddr *)&目标, sizeof(目标));
    (void)inet_pton(AF_INET, "224.0.0.251", &目标.sin_addr);
    (void)sendto(单播, 查询, 查询长, 0,
                 (struct sockaddr *)&目标, sizeof(目标));

    int 组播 = -1;
    struct sockaddr_in 本地;
    memset(&本地, 0, sizeof(本地));
    本地.sin_family = AF_INET;
    本地.sin_port = htons(5353);
    本地.sin_addr.s_addr = htonl(INADDR_ANY);
    组播 = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (组播 >= 0) {
        int 复用 = 1;
        (void)setsockopt(组播, SOL_SOCKET, SO_REUSEADDR, &复用,
                         sizeof(复用));
#ifdef SO_REUSEPORT
        (void)setsockopt(组播, SOL_SOCKET, SO_REUSEPORT, &复用,
                         sizeof(复用));
#endif
        if (bind(组播, (struct sockaddr *)&本地, sizeof(本地)) != 0) {
            close(组播);
            组播 = -1;
        } else {
            struct ip_mreq 组;
            memset(&组, 0, sizeof(组));
            (void)inet_pton(AF_INET, "224.0.0.251", &组.imr_multiaddr);
            组.imr_interface.s_addr = htonl(INADDR_ANY);
            if (setsockopt(组播, IPPROTO_IP, IP_ADD_MEMBERSHIP, &组,
                           sizeof(组)) != 0) {
                close(组播);
                组播 = -1;
            }
        }
    }

    int64_t 截止 = 当前毫秒() + (超时毫秒 > 0 ? 超时毫秒 : 3000);
    int64_t 下次查询 = 当前毫秒() + 1000;
    unsigned char 响应[9000];
    int 成功 = 0;
    while (!成功 && 当前毫秒() < 截止) {
        if (当前毫秒() >= 下次查询) {
            (void)inet_pton(AF_INET, "127.0.0.1", &目标.sin_addr);
            (void)sendto(单播, 查询, 查询长, 0,
                         (struct sockaddr *)&目标, sizeof(目标));
            (void)inet_pton(AF_INET, "224.0.0.251", &目标.sin_addr);
            (void)sendto(单播, 查询, 查询长, 0,
                         (struct sockaddr *)&目标, sizeof(目标));
            下次查询 = 当前毫秒() + 1000;
        }
        struct pollfd 项[2];
        int 数量 = 0;
        项[数量].fd = 单播;
        项[数量].events = POLLIN;
        项[数量].revents = 0;
        数量++;
        if (组播 >= 0) {
            项[数量].fd = 组播;
            项[数量].events = POLLIN;
            项[数量].revents = 0;
            数量++;
        }
        int64_t 剩余 = 截止 - 当前毫秒();
        if (剩余 > 500) {
            剩余 = 500;
        }
        int 轮询 = poll(项, (nfds_t)数量, (int)剩余);
        if (轮询 <= 0) {
            continue;
        }
        for (int 索引 = 0; 索引 < 数量 && !成功; 索引++) {
            if (!(项[索引].revents & POLLIN)) {
                continue;
            }
            ssize_t 收到 = recv(项[索引].fd, 响应, sizeof(响应), 0);
            if (收到 <= 0) {
                continue;
            }
            if (解析响应(响应, (size_t)收到, 服务类型, 实例,
                          实例容量, 端口, 验证本机)) {
                成功 = 1;
            }
        }
    }
    close(单播);
    if (组播 >= 0) {
        close(组播);
    }
    if (!成功) {
        设置错误(错误, AG_ERR_IO,
                "mDNS discovery timed out for %s", 服务类型);
        return AG_ERR_IO;
    }
    return AG_OK;
}

int adb发现端口(const char *服务类型, int 超时毫秒, int *端口,
                char *实例, size_t 实例容量, ag_error *错误)
{
    return 发现端口内部(服务类型, 超时毫秒, 端口, 实例, 实例容量,
                        false, 错误);
}

int adb发现本机端口(const char *服务类型, int 超时毫秒, int *端口,
                    char *实例, size_t 实例容量, ag_error *错误)
{
    return 发现端口内部(服务类型, 超时毫秒, 端口, 实例, 实例容量,
                        true, 错误);
}

/* ---------------- 无线状态持久化 ---------------- */

static bool 状态路径(const char *密钥路径, char *输出, size_t 容量,
                    ag_error *错误)
{
    char 目录[PATH_MAX];
    if (!路径目录(目录, sizeof(目录), 密钥路径)) {
        设置错误(错误, AG_ERR_INVALID, "invalid adb key path");
        return false;
    }
    int 长度 = snprintf(输出, 容量, "%s/adb_wireless.json", 目录);
    if (长度 < 0 || (size_t)长度 >= 容量) {
        设置错误(错误, AG_ERR_LIMIT, "adb state path is too long");
        return false;
    }
    return true;
}

int adb读取无线配置(const char *密钥路径, adb无线配置 *配置,
                    ag_error *错误)
{
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "missing wireless state");
        return AG_ERR_INVALID;
    }
    memset(配置, 0, sizeof(*配置));
    char 路径[PATH_MAX];
    if (!状态路径(密钥路径, 路径, sizeof(路径), 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    ag_buf 内容;
    初始化缓冲(&内容);
    if (!文件读取(路径, &内容, 64 * 1024, 错误)) {
        释放缓冲(&内容);
        /* 首次运行没有状态文件是正常情况。 */
        if (错误) {
            清空错误(错误);
        }
        return AG_OK;
    }
    yyjson_doc *文档 = yyjson_read(内容.数据, 内容.长度, 0);
    释放缓冲(&内容);
    if (!文档) {
        return AG_OK;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (根 && yyjson_is_obj(根)) {
        yyjson_val *授权 = yyjson_obj_get(根, "auth");
        yyjson_val *主机 = yyjson_obj_get(根, "host");
        yyjson_val *端口 = yyjson_obj_get(根, "port");
        yyjson_val *GUID = yyjson_obj_get(根, "guid");
        yyjson_val *已配对 = yyjson_obj_get(根, "paired");
        if (yyjson_is_str(授权)) {
            复制字符串(配置->授权, yyjson_get_str(授权),
                        sizeof(配置->授权));
        }
        if (yyjson_is_str(主机)) {
            复制字符串(配置->主机, yyjson_get_str(主机),
                        sizeof(配置->主机));
        }
        if (yyjson_is_int(端口)) {
            int64_t 值 = yyjson_get_sint(端口);
            if (值 > 0 && 值 <= 65535) {
                配置->端口 = (int)值;
            }
        }
        if (yyjson_is_str(GUID)) {
            复制字符串(配置->设备GUID, yyjson_get_str(GUID),
                        sizeof(配置->设备GUID));
        }
        配置->已配置 = yyjson_is_bool(已配对)
                           ? yyjson_get_bool(已配对)
                           : 配置->端口 > 0;
    }
    yyjson_doc_free(文档);
    return AG_OK;
}

int adb写入无线配置(const char *密钥路径, const adb无线配置 *配置,
                    ag_error *错误)
{
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "missing wireless state");
        return AG_ERR_INVALID;
    }
    char 路径[PATH_MAX];
    if (!状态路径(密钥路径, 路径, sizeof(路径), 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_bool(文档, 根, "paired", 配置->已配置);
    yyjson_mut_obj_add_strcpy(文档, 根, "auth",
                             配置->授权[0] ? 配置->授权 : "classic");
    yyjson_mut_obj_add_strcpy(文档, 根, "host",
                             配置->主机[0] ? 配置->主机 : "127.0.0.1");
    yyjson_mut_obj_add_int(文档, 根, "port", 配置->端口);
    yyjson_mut_obj_add_strcpy(文档, 根, "guid", 配置->设备GUID);
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, YYJSON_WRITE_PRETTY, &长度);
    yyjson_mut_doc_free(文档);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "cannot encode wireless state");
        return AG_ERR_NOMEM;
    }
    bool 成功 = 原子写文件(路径, 文本, 长度, 错误);
    free(文本);
    return 成功 ? AG_OK
                : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}
