/* ADB 认证密钥的加载、生成与公钥编码，经典 ADB 和无线配对共用。 */
#include "adb_key.h"

#include "插件宿主/util.h"

#include "mbedtls/base64.h"
#include "mbedtls/md.h"
#include "mbedtls/pem.h"
#include "mbedtls/rsa.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ADB_KEY_BITS 2048
#define ADB_KEY_BYTES (ADB_KEY_BITS / 8)
#define ADB_PUBKEY_BYTES (8 + ADB_KEY_BYTES * 2 + 4)

typedef struct adb公钥 {
    unsigned char 数据[ADB_PUBKEY_BYTES];
    size_t 长度;
} adb公钥;

static uint32_t 模逆32(uint32_t 值)
{
    uint32_t 逆 = 值;
    for (int 轮 = 0; 轮 < 5; 轮++) {
        逆 *= 2u - 值 * 逆;
    }
    return 逆;
}

static void 写32(unsigned char *数据, uint32_t 值)
{
    数据[0] = (unsigned char)(值 & 0xff);
    数据[1] = (unsigned char)((值 >> 8) & 0xff);
    数据[2] = (unsigned char)((值 >> 16) & 0xff);
    数据[3] = (unsigned char)((值 >> 24) & 0xff);
}

int adb密钥初始化(adb密钥 *密钥, ag_error *错误)
{
    if (!密钥) {
        设置错误(错误, AG_ERR_INVALID, "missing adb key state");
        return AG_ERR_INVALID;
    }
    memset(密钥, 0, sizeof(*密钥));
    mbedtls_entropy_init(&密钥->熵);
    密钥->熵已初始化 = true;
    mbedtls_ctr_drbg_init(&密钥->随机);
    密钥->随机已初始化 = true;
    static const unsigned char 个人化[] = "androidagent-adb-client";
    int 结果 = mbedtls_ctr_drbg_seed(&密钥->随机, mbedtls_entropy_func,
                                      &密钥->熵, 个人化,
                                      sizeof(个人化) - 1);
    if (结果 != 0) {
        设置错误(错误, AG_ERR_IO, "cannot seed adb RNG: %d", 结果);
        return AG_ERR_IO;
    }
    mbedtls_pk_init(&密钥->密钥);
    密钥->密钥已初始化 = true;
    return AG_OK;
}

void adb密钥销毁(adb密钥 *密钥)
{
    if (!密钥) {
        return;
    }
    if (密钥->密钥已初始化) {
        mbedtls_pk_free(&密钥->密钥);
        密钥->密钥已初始化 = false;
    }
    if (密钥->随机已初始化) {
        mbedtls_ctr_drbg_free(&密钥->随机);
        密钥->随机已初始化 = false;
    }
    if (密钥->熵已初始化) {
        mbedtls_entropy_free(&密钥->熵);
        密钥->熵已初始化 = false;
    }
}

static int 生成密钥(adb密钥 *密钥, ag_error *错误)
{
    int 结果 = mbedtls_pk_setup(&密钥->密钥,
                                mbedtls_pk_info_from_type(MBEDTLS_PK_RSA));
    if (结果 != 0) {
        设置错误(错误, AG_ERR_IO, "cannot set up adb RSA key: %d", 结果);
        return AG_ERR_IO;
    }
    结果 = mbedtls_rsa_gen_key(mbedtls_pk_rsa(密钥->密钥),
                               mbedtls_ctr_drbg_random, &密钥->随机,
                               ADB_KEY_BITS, 65537);
    if (结果 != 0) {
        设置错误(错误, AG_ERR_IO, "cannot generate adb RSA key: %d", 结果);
        return AG_ERR_IO;
    }
    return AG_OK;
}

static int 解析密钥内容(adb密钥 *密钥, const unsigned char *数据,
                        size_t 长度, ag_error *错误)
{
    if (长度 >= 8 && 数据[0] == 0x30) {
        int 结果 = mbedtls_pk_parse_key(
            &密钥->密钥, 数据, 长度, NULL, 0,
            mbedtls_ctr_drbg_random, &密钥->随机);
        if (结果 != 0) {
            设置错误(错误, AG_ERR_IO, "cannot parse adb DER key: %d", 结果);
            return AG_ERR_IO;
        }
        return AG_OK;
    }
    /* mbedTLS 3.6 的 mbedtls_pk_parse_key(PEM) 在当前构建里会对
     * PKCS#1/PKCS#8 私钥返回 RSA_PRIVATE_FAILED；先解 PEM 再按 DER 解析。 */
    static const struct {
        const char *头;
        const char *尾;
    } 外壳[] = {
        {"-----BEGIN RSA PRIVATE KEY-----", "-----END RSA PRIVATE KEY-----"},
        {"-----BEGIN PRIVATE KEY-----", "-----END PRIVATE KEY-----"},
    };
    for (size_t 索引 = 0; 索引 < sizeof(外壳) / sizeof(外壳[0]); 索引++) {
        mbedtls_pem_context PEM;
        mbedtls_pem_init(&PEM);
        size_t 使用 = 0;
        int 结果 = mbedtls_pem_read_buffer(
            &PEM, 外壳[索引].头, 外壳[索引].尾, 数据, NULL, 0, &使用);
        if (结果 == 0) {
            size_t DER长度 = 0;
            const unsigned char *DER = mbedtls_pem_get_buffer(
                &PEM, &DER长度);
            结果 = mbedtls_pk_parse_key(
                &密钥->密钥, DER, DER长度, NULL, 0,
                mbedtls_ctr_drbg_random, &密钥->随机);
            mbedtls_pem_free(&PEM);
            if (结果 != 0) {
                设置错误(错误, AG_ERR_IO, "cannot parse adb key: %d", 结果);
                return AG_ERR_IO;
            }
            return AG_OK;
        }
        mbedtls_pem_free(&PEM);
    }
    设置错误(错误, AG_ERR_IO, "adb key is neither DER nor a supported PEM");
    return AG_ERR_IO;
}

int adb密钥加载或生成(adb密钥 *密钥, const char *路径, ag_error *错误)
{
    if (!路径 || !*路径) {
        设置错误(错误, AG_ERR_INVALID, "missing adb key path");
        return AG_ERR_INVALID;
    }
    if (access(路径, R_OK) == 0) {
        ag_buf 内容;
        初始化缓冲(&内容);
        if (!文件读取(路径, &内容, 64 * 1024, 错误)) {
            释放缓冲(&内容);
            return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
        }
        int 结果码 = 解析密钥内容(
            密钥, (const unsigned char *)内容.数据, 内容.长度, 错误);
        释放缓冲(&内容);
        return 结果码;
    }
    char 目录[PATH_MAX];
    ag_error 目录错误;
    清空错误(&目录错误);
    if (路径目录(目录, sizeof(目录), 路径) &&
        !创建目录(目录, &目录错误)) {
        设置错误(错误, AG_ERR_IO, "cannot create adb key directory: %s",
                目录错误.消息[0] ? 目录错误.消息 : "io error");
        return AG_ERR_IO;
    }
    int 结果码 = 生成密钥(密钥, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    unsigned char DER[4096];
    int 写结果 = mbedtls_pk_write_key_der(&密钥->密钥, DER, sizeof(DER));
    if (写结果 < 0) {
        设置错误(错误, AG_ERR_IO, "cannot encode adb key: %d", 写结果);
        return AG_ERR_IO;
    }
    size_t DER长度 = (size_t)写结果;
    const unsigned char *DER起点 = DER + sizeof(DER) - DER长度;
    if (!原子写文件(路径, DER起点, DER长度, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    (void)chmod(路径, 0600);
    return AG_OK;
}

mbedtls_pk_context *adb密钥PKEY(adb密钥 *密钥)
{
    return 密钥 ? &密钥->密钥 : NULL;
}

mbedtls_ctr_drbg_context *adb密钥随机源(adb密钥 *密钥)
{
    return 密钥 ? &密钥->随机 : NULL;
}

static bool 构造公钥(adb密钥 *密钥, adb公钥 *公钥, ag_error *错误)
{
    mbedtls_rsa_context *RSA = mbedtls_pk_rsa(密钥->密钥);
    if (!RSA || mbedtls_rsa_get_len(RSA) != ADB_KEY_BYTES) {
        设置错误(错误, AG_ERR_INVALID, "adb key must be 2048-bit RSA");
        return false;
    }
    unsigned char 模[ADB_KEY_BYTES];
    unsigned char 指数[4] = {0, 0, 0, 0};
    int 导出 = mbedtls_rsa_export_raw(RSA, 模, sizeof(模), NULL, 0,
                                       NULL, 0, NULL, 0, 指数,
                                       sizeof(指数));
    if (导出 != 0) {
        设置错误(错误, AG_ERR_IO, "cannot export adb RSA key: %d", 导出);
        return false;
    }
    unsigned char 小端模[ADB_KEY_BYTES];
    for (size_t 索引 = 0; 索引 < ADB_KEY_BYTES; 索引++) {
        小端模[索引] = 模[ADB_KEY_BYTES - 1 - 索引];
    }
    uint32_t 最低字 = (uint32_t)小端模[0] |
                      ((uint32_t)小端模[1] << 8) |
                      ((uint32_t)小端模[2] << 16) |
                      ((uint32_t)小端模[3] << 24);
    uint32_t n0inv = 0u - 模逆32(最低字);

    mbedtls_mpi N;
    mbedtls_mpi R;
    mbedtls_mpi RR;
    mbedtls_mpi_init(&N);
    mbedtls_mpi_init(&R);
    mbedtls_mpi_init(&RR);
    bool 成功 = false;
    unsigned char RR大端[ADB_KEY_BYTES];
    unsigned char RR小端[ADB_KEY_BYTES];
    if (mbedtls_rsa_export(RSA, &N, NULL, NULL, NULL, NULL) != 0 ||
        mbedtls_mpi_lset(&R, 1) != 0 ||
        mbedtls_mpi_shift_l(&R, ADB_KEY_BITS) != 0 ||
        mbedtls_mpi_mod_mpi(&R, &R, &N) != 0 ||
        mbedtls_mpi_mul_mpi(&RR, &R, &R) != 0 ||
        mbedtls_mpi_mod_mpi(&RR, &RR, &N) != 0 ||
        mbedtls_mpi_write_binary(&RR, RR大端, sizeof(RR大端)) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot compute adb RSA RR");
        goto 完成;
    }
    for (size_t 索引 = 0; 索引 < ADB_KEY_BYTES; 索引++) {
        RR小端[索引] = RR大端[ADB_KEY_BYTES - 1 - 索引];
    }
    写32(公钥->数据, ADB_KEY_BYTES / 4);
    写32(公钥->数据 + 4, n0inv);
    memcpy(公钥->数据 + 8, 小端模, ADB_KEY_BYTES);
    memcpy(公钥->数据 + 8 + ADB_KEY_BYTES, RR小端, ADB_KEY_BYTES);
    uint32_t 指数值 = ((uint32_t)指数[0] << 24) |
                      ((uint32_t)指数[1] << 16) |
                      ((uint32_t)指数[2] << 8) | (uint32_t)指数[3];
    写32(公钥->数据 + 8 + ADB_KEY_BYTES * 2, 指数值);
    公钥->长度 = ADB_PUBKEY_BYTES;
    成功 = true;
完成:
    mbedtls_mpi_free(&N);
    mbedtls_mpi_free(&R);
    mbedtls_mpi_free(&RR);
    return 成功;
}

int adb公钥导出(adb密钥 *密钥, unsigned char *输出, size_t 容量,
                size_t *长度, ag_error *错误)
{
    if (!密钥 || !输出 || !长度) {
        设置错误(错误, AG_ERR_INVALID, "invalid adb public key request");
        return AG_ERR_INVALID;
    }
    adb公钥 公钥;
    if (!构造公钥(密钥, &公钥, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    if (容量 < 公钥.长度) {
        设置错误(错误, AG_ERR_LIMIT, "adb public key buffer is too small");
        return AG_ERR_LIMIT;
    }
    memcpy(输出, 公钥.数据, 公钥.长度);
    *长度 = 公钥.长度;
    return AG_OK;
}

int adb公钥文本(adb密钥 *密钥, char *输出, size_t 容量, ag_error *错误)
{
    if (!输出 || 容量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid adb public key buffer");
        return AG_ERR_INVALID;
    }
    unsigned char 二进制[ADB_PUBKEY_BYTES];
    size_t 二进制长度 = 0;
    int 结果码 = adb公钥导出(密钥, 二进制, sizeof(二进制),
                             &二进制长度, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    size_t 编码长度 = 0;
    int 编码 = mbedtls_base64_encode((unsigned char *)输出, 容量,
                                     &编码长度, 二进制, 二进制长度);
    if (编码 != 0) {
        设置错误(错误, AG_ERR_LIMIT,
                "adb public key base64 buffer is too small: %d", 编码);
        return AG_ERR_LIMIT;
    }
    static const char 注释[] = " androidagent@android";
    if (编码长度 + sizeof(注释) > 容量) {
        设置错误(错误, AG_ERR_LIMIT,
                "adb public key text buffer is too small");
        return AG_ERR_LIMIT;
    }
    memcpy(输出 + 编码长度, 注释, sizeof(注释));
    return AG_OK;
}
