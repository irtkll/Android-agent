/* 临时测试服务端：在手机上模拟 Android 11 的配对服务端和 TLS adbd。
 *
 * 用法：
 *   adb_test_server pair <端口> <配对码>
 *   adb_test_server adb <端口>
 *
 * 只用于验证 adb_pairing.c / adb_tls.c，不随产品发布。 */
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/gcm.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/md.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/rsa.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define 配对包版本 1
#define 配对类型SPAKE2 0
#define 配对类型PEERINFO 1
#define 配对最大负载 (8192u * 2u)
#define 导出密钥长度 64u
#define 配对节点大小 8192u

typedef struct 配对节点信息 {
    uint8_t 类型;
    uint8_t 数据[配对节点大小 - 1];
} __attribute__((packed)) 配对节点信息;

typedef struct spake2接口 {
    void *库;
    void *(*新建)(int, const unsigned char *, size_t,
                  const unsigned char *, size_t);
    void (*释放)(void *);
    int (*生成)(void *, unsigned char *, size_t *, size_t,
                const unsigned char *, size_t);
    int (*处理)(void *, unsigned char *, size_t *, size_t,
                const unsigned char *, size_t);
} spake2接口;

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

static int TLS发送(void *上下文, const unsigned char *数据, size_t 长度)
{
    int 描述符 = *(int *)上下文;
    ssize_t 数量 = send(描述符, 数据, 长度, MSG_NOSIGNAL);
    if (数量 < 0) {
        if (errno == EINTR) {
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        }
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return (int)数量;
}

static int TLS接收(void *上下文, unsigned char *数据, size_t 长度)
{
    int 描述符 = *(int *)上下文;
    ssize_t 数量 = recv(描述符, 数据, 长度, 0);
    if (数量 < 0) {
        if (errno == EINTR) {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    return (int)数量;
}

static int 总是通过(void *数据, mbedtls_x509_crt *证书, int 深度,
                   uint32_t *标志)
{
    (void)数据;
    (void)证书;
    (void)深度;
    *标志 = 0;
    return 0;
}

static int 生成证书(mbedtls_pk_context *密钥, mbedtls_x509_crt *证书,
                   mbedtls_ctr_drbg_context *随机)
{
    int 结果 = mbedtls_pk_setup(密钥,
                                mbedtls_pk_info_from_type(MBEDTLS_PK_RSA));
    if (结果 != 0) {
        return 结果;
    }
    结果 = mbedtls_rsa_gen_key(mbedtls_pk_rsa(*密钥),
                               mbedtls_ctr_drbg_random, 随机, 2048, 65537);
    if (结果 != 0) {
        return 结果;
    }
    mbedtls_x509write_cert 写入;
    mbedtls_x509write_crt_init(&写入);
    mbedtls_x509write_crt_set_subject_key(&写入, 密钥);
    mbedtls_x509write_crt_set_issuer_key(&写入, 密钥);
    结果 = mbedtls_x509write_crt_set_subject_name(
        &写入, "CN=AndroidAgentTestServer");
    if (结果 == 0) {
        结果 = mbedtls_x509write_crt_set_issuer_name(
            &写入, "CN=AndroidAgentTestServer");
    }
    unsigned char 序列[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    if (结果 == 0) {
        结果 = mbedtls_x509write_crt_set_serial_raw(
            &写入, 序列, sizeof(序列));
    }
    if (结果 == 0) {
        结果 = mbedtls_x509write_crt_set_validity(
            &写入, "20200101000000", "20991231235959");
    }
    if (结果 == 0) {
        结果 = mbedtls_x509write_crt_set_basic_constraints(&写入, 0, 0);
    }
    if (结果 == 0) {
        mbedtls_x509write_crt_set_md_alg(&写入, MBEDTLS_MD_SHA256);
    }
    unsigned char DER[4096];
    if (结果 == 0) {
        结果 = mbedtls_x509write_crt_der(
            &写入, DER, sizeof(DER), mbedtls_ctr_drbg_random, 随机);
    }
    mbedtls_x509write_crt_free(&写入);
    if (结果 < 0) {
        return 结果;
    }
    size_t DER长度 = (size_t)结果;
    return mbedtls_x509_crt_parse_der(
        证书, DER + sizeof(DER) - DER长度, DER长度);
}

static int 建立TLS(int *描述符, mbedtls_ssl_context *SSL,
                   mbedtls_ssl_config *配置,
                   mbedtls_x509_crt *证书, mbedtls_pk_context *密钥,
                   mbedtls_ctr_drbg_context *随机,
                   mbedtls_entropy_context *熵)
{
    mbedtls_ssl_init(SSL);
    mbedtls_ssl_config_init(配置);
    mbedtls_x509_crt_init(证书);
    mbedtls_pk_init(密钥);
    mbedtls_ctr_drbg_init(随机);
    mbedtls_entropy_init(熵);
    int 结果 = mbedtls_ctr_drbg_seed(随机, mbedtls_entropy_func, 熵,
                                      (const unsigned char *)"pair-test",
                                      9);
    if (结果 == 0) {
        结果 = 生成证书(密钥, 证书, 随机);
    }
    if (结果 == 0) {
        结果 = mbedtls_ssl_config_defaults(
            配置, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
            MBEDTLS_SSL_PRESET_DEFAULT);
    }
    if (结果 == 0) {
        mbedtls_ssl_conf_min_tls_version(配置,
                                         MBEDTLS_SSL_VERSION_TLS1_3);
        mbedtls_ssl_conf_max_tls_version(配置,
                                         MBEDTLS_SSL_VERSION_TLS1_3);
        mbedtls_ssl_conf_authmode(配置, MBEDTLS_SSL_VERIFY_OPTIONAL);
        mbedtls_ssl_conf_verify(配置, 总是通过, NULL);
        mbedtls_ssl_conf_rng(配置, mbedtls_ctr_drbg_random, 随机);
        结果 = mbedtls_ssl_conf_own_cert(配置, 证书, 密钥);
    }
    if (结果 == 0) {
        结果 = mbedtls_ssl_setup(SSL, 配置);
    }
    if (结果 == 0) {
        mbedtls_ssl_set_bio(SSL, 描述符, TLS发送, TLS接收, NULL);
        结果 = mbedtls_ssl_handshake(SSL);
    }
    return 结果;
}

static bool 加载SPAKE2(spake2接口 *接口)
{
    static const char *候选[] = {
        "libcrypto.so",
        "/system/lib64/libcrypto.so",
        "/apex/com.android.conscrypt/lib64/libcrypto.so",
    };
    for (size_t 索引 = 0; 索引 < sizeof(候选) / sizeof(候选[0]); 索引++) {
        接口->库 = dlopen(候选[索引], RTLD_NOW | RTLD_LOCAL);
        if (接口->库) {
            break;
        }
    }
    if (!接口->库) {
        fprintf(stderr, "dlopen libcrypto failed: %s\n", dlerror());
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
    return 接口->新建 && 接口->释放 && 接口->生成 && 接口->处理;
}

static int TLS读满(mbedtls_ssl_context *SSL, void *数据, size_t 长度)
{
    unsigned char *游标 = 数据;
    while (长度 > 0) {
        int 结果 = mbedtls_ssl_read(SSL, 游标, 长度);
        if (结果 <= 0) {
            return 结果;
        }
        游标 += (size_t)结果;
        长度 -= (size_t)结果;
    }
    return 1;
}

static int TLS写全(mbedtls_ssl_context *SSL, const void *数据, size_t 长度)
{
    const unsigned char *游标 = 数据;
    while (长度 > 0) {
        int 结果 = mbedtls_ssl_write(SSL, 游标, 长度);
        if (结果 <= 0) {
            return 结果;
        }
        游标 += (size_t)结果;
        长度 -= (size_t)结果;
    }
    return 1;
}

static int 写配对包(mbedtls_ssl_context *SSL, uint8_t 类型,
                    const void *负载, uint32_t 长度)
{
    unsigned char 头[6];
    头[0] = 配对包版本;
    头[1] = 类型;
    uint32_t 网络 = htonl(长度);
    memcpy(头 + 2, &网络, 4);
    if (TLS写全(SSL, 头, sizeof(头)) <= 0) {
        return -1;
    }
    return TLS写全(SSL, 负载, 长度) <= 0 ? -1 : 0;
}

static int 读配对包(mbedtls_ssl_context *SSL, uint8_t *类型,
                    unsigned char *负载, size_t 容量, uint32_t *长度)
{
    unsigned char 头[6];
    int 读结果 = TLS读满(SSL, 头, sizeof(头));
    if (读结果 <= 0) {
        fprintf(stderr, "header read failed %d\n", 读结果);
        return -1;
    }
    if (头[0] != 配对包版本) {
        fprintf(stderr, "bad version %u\n", 头[0]);
        return -1;
    }
    uint32_t 网络 = 0;
    memcpy(&网络, 头 + 2, 4);
    uint32_t 大小 = ntohl(网络);
    if (大小 == 0 || 大小 > 配对最大负载 || 大小 > 容量) {
        fprintf(stderr, "bad payload %u\n", 大小);
        return -1;
    }
    读结果 = TLS读满(SSL, 负载, 大小);
    if (读结果 <= 0) {
        fprintf(stderr, "payload read failed %d len=%u\n", 读结果, 大小);
        return -1;
    }
    *类型 = 头[1];
    *长度 = 大小;
    return 0;
}

static int 派生AES密钥(const unsigned char *材料, size_t 材料长,
                      unsigned char 密钥[16])
{
    const mbedtls_md_info_t *信息 =
        mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    static const unsigned char 文本[] =
        "adb pairing_auth aes-128-gcm key";
    return mbedtls_hkdf(信息, NULL, 0, 材料, 材料长, 文本,
                        sizeof(文本) - 1, 密钥, 16);
}

static int 服务端配对(int 监听, const char *配对码)
{
    int 描述符 = accept(监听, NULL, NULL);
    if (描述符 < 0) {
        perror("accept");
        return 1;
    }
    mbedtls_ssl_context SSL;
    mbedtls_ssl_config 配置;
    mbedtls_x509_crt 证书;
    mbedtls_pk_context 密钥;
    mbedtls_ctr_drbg_context 随机;
    mbedtls_entropy_context 熵;
    int 结果 = 建立TLS(&描述符, &SSL, &配置, &证书, &密钥, &随机, &熵);
    if (结果 != 0) {
        fprintf(stderr, "TLS handshake failed -0x%04x\n", -结果);
        return 1;
    }
    printf("TLS_OK peer_cert=%d\n",
           mbedtls_ssl_get_peer_cert(&SSL) != NULL ? 1 : 0);
    fflush(stdout);

    unsigned char 导出[导出密钥长度];
    结果 = mbedtls_ssl_export_keying_material(
        &SSL, 导出, sizeof(导出), "adb-label", sizeof("adb-label"),
        NULL, 0, 0);
    if (结果 != 0) {
        fprintf(stderr, "exporter failed -0x%04x\n", -结果);
        return 1;
    }

    char 密码[128];
    size_t 码长 = strlen(配对码);
    if (码长 + sizeof(导出) > sizeof(密码)) {
        return 1;
    }
    memcpy(密码, 配对码, 码长);
    memcpy(密码 + 码长, 导出, sizeof(导出));
    size_t 密码长 = 码长 + sizeof(导出);

    spake2接口 SPAKE2;
    if (!加载SPAKE2(&SPAKE2)) {
        return 1;
    }
    static const char 服务端名[] = "adb pair server";
    static const char 客户端名[] = "adb pair client";
    void *认证 = SPAKE2.新建(1, (const unsigned char *)服务端名,
                            sizeof(服务端名),
                            (const unsigned char *)客户端名,
                            sizeof(客户端名));
    unsigned char 我方[32];
    size_t 我方长 = 0;
    if (!认证 || SPAKE2.生成(认证, 我方, &我方长, sizeof(我方),
                              (const unsigned char *)密码, 密码长) != 1) {
        fprintf(stderr, "SPAKE2 generate failed\n");
        return 1;
    }
    uint8_t 类型 = 0;
    unsigned char 负载[配对最大负载];
    uint32_t 负载长 = 0;
    if (读配对包(&SSL, &类型, 负载, sizeof(负载), &负载长) != 0 ||
        类型 != 配对类型SPAKE2) {
        fprintf(stderr, "read client SPAKE2 failed type=%u\n", 类型);
        return 1;
    }
    if (写配对包(&SSL, 配对类型SPAKE2, 我方, (uint32_t)我方长) != 0) {
        fprintf(stderr, "write server SPAKE2 failed\n");
        return 1;
    }
    unsigned char 材料[64];
    size_t 材料长 = 0;
    if (SPAKE2.处理(认证, 材料, &材料长, sizeof(材料), 负载,
                    负载长) != 1) {
        fprintf(stderr, "SPAKE2 process failed\n");
        return 1;
    }
    SPAKE2.释放(认证);
    dlclose(SPAKE2.库);
    unsigned char AES密钥[16];
    if (派生AES密钥(材料, 材料长, AES密钥) != 0) {
        fprintf(stderr, "HKDF failed\n");
        return 1;
    }

    if (读配对包(&SSL, &类型, 负载, sizeof(负载), &负载长) != 0 ||
        类型 != 配对类型PEERINFO || 负载长 != 配对节点大小 + 16) {
        fprintf(stderr, "read client peer info failed type=%u len=%u\n",
                类型, 负载长);
        return 1;
    }
    配对节点信息 客户端节点;
    unsigned char 随机数[12] = {0};
    mbedtls_gcm_context GCM;
    mbedtls_gcm_init(&GCM);
    if (mbedtls_gcm_setkey(&GCM, MBEDTLS_CIPHER_ID_AES, AES密钥, 128) != 0 ||
        mbedtls_gcm_auth_decrypt(
            &GCM, 配对节点大小, 随机数, sizeof(随机数), NULL, 0,
            负载 + 配对节点大小, 16, 负载,
            (unsigned char *)&客户端节点) != 0) {
        fprintf(stderr, "AES decrypt peer info failed\n");
        return 1;
    }
    mbedtls_gcm_free(&GCM);
    printf("PEER_INFO type=%u key=%.32s\n", 客户端节点.类型,
           客户端节点.数据);
    fflush(stdout);

    配对节点信息 服务端节点;
    memset(&服务端节点, 0, sizeof(服务端节点));
    服务端节点.类型 = 1;
    memcpy(服务端节点.数据, "adb-test-guid", sizeof("adb-test-guid"));
    unsigned char 密文[配对节点大小 + 16];
    memset(随机数, 0, sizeof(随机数));
    mbedtls_gcm_init(&GCM);
    if (mbedtls_gcm_setkey(&GCM, MBEDTLS_CIPHER_ID_AES, AES密钥, 128) != 0 ||
        mbedtls_gcm_crypt_and_tag(
            &GCM, MBEDTLS_GCM_ENCRYPT, 配对节点大小, 随机数,
            sizeof(随机数), NULL, 0, (const unsigned char *)&服务端节点,
            密文, 16, 密文 + 配对节点大小) != 0) {
        fprintf(stderr, "AES encrypt server peer info failed\n");
        return 1;
    }
    mbedtls_gcm_free(&GCM);
    if (写配对包(&SSL, 配对类型PEERINFO, 密文, sizeof(密文)) != 0) {
        fprintf(stderr, "write server peer info failed\n");
        return 1;
    }
    printf("PAIR_OK\n");
    fflush(stdout);
    mbedtls_ssl_close_notify(&SSL);
    close(描述符);
    mbedtls_ssl_free(&SSL);
    mbedtls_ssl_config_free(&配置);
    mbedtls_x509_crt_free(&证书);
    mbedtls_pk_free(&密钥);
    mbedtls_ctr_drbg_free(&随机);
    mbedtls_entropy_free(&熵);
    return 0;
}

static int 写ADB消息(mbedtls_ssl_context *SSL, uint32_t 命令,
                     uint32_t 甲, uint32_t 乙, const void *数据,
                     size_t 长度)
{
    unsigned char 头[24];
    写32(头, 命令);
    写32(头 + 4, 甲);
    写32(头 + 8, 乙);
    写32(头 + 12, (uint32_t)长度);
    uint32_t 校验 = 0;
    const unsigned char *字节 = 数据;
    for (size_t 索引 = 0; 索引 < 长度; 索引++) {
        校验 += 字节[索引];
    }
    写32(头 + 16, 校验);
    写32(头 + 20, 命令 ^ 0xffffffffu);
    return TLS写全(SSL, 头, sizeof(头)) > 0 &&
                   (长度 == 0 || TLS写全(SSL, 数据, 长度) > 0)
               ? 0 : -1;
}

static int 原始写全(int 描述符, const void *数据, size_t 长度)
{
    const unsigned char *游标 = 数据;
    while (长度 > 0) {
        ssize_t 数量 = write(描述符, 游标, 长度);
        if (数量 <= 0) {
            return -1;
        }
        游标 += (size_t)数量;
        长度 -= (size_t)数量;
    }
    return 0;
}

static int 原始读满(int 描述符, void *数据, size_t 长度)
{
    unsigned char *游标 = 数据;
    while (长度 > 0) {
        ssize_t 数量 = read(描述符, 游标, 长度);
        if (数量 <= 0) {
            return -1;
        }
        游标 += (size_t)数量;
        长度 -= (size_t)数量;
    }
    return 0;
}

static int 服务端ADB(int 监听)
{
    int 描述符 = accept(监听, NULL, NULL);
    if (描述符 < 0) {
        perror("accept");
        return 1;
    }
    unsigned char 头[24];
    unsigned char 负载[4096];
    if (原始读满(描述符, 头, sizeof(头)) != 0) {
        return 1;
    }
    uint32_t 命令 = 读32(头);
    uint32_t 长度 = 读32(头 + 12);
    if (长度 > sizeof(负载) ||
        原始读满(描述符, 负载, 长度) != 0) {
        return 1;
    }
    printf("PLAIN_CMD %08x len=%u\n", 命令, 长度);
    fflush(stdout);
    if (命令 != 0x4e584e43u) {
        return 1;
    }
    unsigned char STLS[24];
    写32(STLS, 0x534c5453u);
    写32(STLS + 4, 0x01000000u);
    写32(STLS + 8, 0);
    写32(STLS + 12, 0);
    写32(STLS + 16, 0);
    写32(STLS + 20, 0x534c5453u ^ 0xffffffffu);
    if (原始写全(描述符, STLS, sizeof(STLS)) != 0) {
        return 1;
    }
    if (原始读满(描述符, 头, sizeof(头)) != 0) {
        return 1;
    }
    if (读32(头) != 0x534c5453u) {
        fprintf(stderr, "client did not echo STLS\n");
        return 1;
    }

    mbedtls_ssl_context SSL;
    mbedtls_ssl_config 配置;
    mbedtls_x509_crt 证书;
    mbedtls_pk_context 密钥;
    mbedtls_ctr_drbg_context 随机;
    mbedtls_entropy_context 熵;
    int 结果 = 建立TLS(&描述符, &SSL, &配置, &证书, &密钥, &随机, &熵);
    if (结果 != 0) {
        fprintf(stderr, "TLS handshake failed -0x%04x\n", -结果);
        return 1;
    }
    printf("TLS_OK peer_cert=%d\n",
           mbedtls_ssl_get_peer_cert(&SSL) != NULL ? 1 : 0);
    fflush(stdout);
    写ADB消息(&SSL, 0x4e584e43u, 0x01000001u, 0x100000,
              "device::test", 13);
    for (;;) {
        if (TLS读满(&SSL, 头, sizeof(头)) <= 0) {
            break;
        }
        uint32_t 命令 = 读32(头);
        uint32_t 甲 = 读32(头 + 4);
        uint32_t 乙 = 读32(头 + 8);
        uint32_t 长度 = 读32(头 + 12);
        if (长度 > sizeof(负载)) {
            break;
        }
        if (长度 > 0 && TLS读满(&SSL, 负载, 长度) <= 0) {
            break;
        }
        printf("ADB_CMD %08x a0=%u a1=%u len=%u\n", 命令, 甲, 乙, 长度);
        fflush(stdout);
        if (命令 == 0x4e45504fu) { /* OPEN */
            写ADB消息(&SSL, 0x59414b4fu, 0, 甲, NULL, 0);
            const char 输出[] = "fake-adb-ok\n__AGENT_ADB_EXIT__0\n";
            写ADB消息(&SSL, 0x45545257u, 0, 甲, 输出,
                      sizeof(输出) - 1);
            写ADB消息(&SSL, 0x45534c43u, 0, 甲, NULL, 0);
        } else if (命令 == 0x45534c43u) { /* CLSE */
            break;
        }
    }
    printf("ADB_DONE\n");
    fflush(stdout);
    mbedtls_ssl_close_notify(&SSL);
    close(描述符);
    mbedtls_ssl_free(&SSL);
    mbedtls_ssl_config_free(&配置);
    mbedtls_x509_crt_free(&证书);
    mbedtls_pk_free(&密钥);
    mbedtls_ctr_drbg_free(&随机);
    mbedtls_entropy_free(&熵);
    return 0;
}

int main(int 参数数量, char **参数)
{
    if (参数数量 < 3) {
        fprintf(stderr, "usage: %s pair|adb <port> [code]\n", 参数[0]);
        return 2;
    }
    int 端口 = atoi(参数[2]);
    int 监听 = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    int 复用 = 1;
    setsockopt(监听, SOL_SOCKET, SO_REUSEADDR, &复用, sizeof(复用));
    struct sockaddr_in 地址;
    memset(&地址, 0, sizeof(地址));
    地址.sin_family = AF_INET;
    地址.sin_port = htons((uint16_t)端口);
    地址.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(监听, (struct sockaddr *)&地址, sizeof(地址)) != 0) {
        perror("bind");
        return 1;
    }
    if (listen(监听, 4) != 0) {
        perror("listen");
        return 1;
    }
    printf("LISTEN %d\n", 端口);
    fflush(stdout);
    if (strcmp(参数[1], "pair") == 0) {
        return 服务端配对(监听, 参数数量 > 3 ? 参数[3] : "123456");
    }
    return 服务端ADB(监听);
}
