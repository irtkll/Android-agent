#ifndef AGENT_ADB_KEY_H
#define AGENT_ADB_KEY_H

#include "插件宿主/error.h"

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ADB 认证密钥（2048 位 RSA），同时用于经典 AUTH 签名、无线配对证书
 * 和无线调试的 TLS 客户端证书。 */
typedef struct adb密钥 {
    mbedtls_entropy_context 熵;
    mbedtls_ctr_drbg_context 随机;
    mbedtls_pk_context 密钥;
    bool 熵已初始化;
    bool 随机已初始化;
    bool 密钥已初始化;
} adb密钥;

int adb密钥初始化(adb密钥 *密钥, ag_error *错误);
void adb密钥销毁(adb密钥 *密钥);
int adb密钥加载或生成(adb密钥 *密钥, const char *路径, ag_error *错误);

/* 导出 Android adb 公钥二进制（8 + 512 + 4 字节）。 */
int adb公钥导出(adb密钥 *密钥, unsigned char *输出, size_t 容量,
                size_t *长度, ag_error *错误);

/* 导出 adb_keys 文本形式：base64(公钥二进制) + " androidagent@android"。 */
int adb公钥文本(adb密钥 *密钥, char *输出, size_t 容量, ag_error *错误);

mbedtls_pk_context *adb密钥PKEY(adb密钥 *密钥);
mbedtls_ctr_drbg_context *adb密钥随机源(adb密钥 *密钥);

#ifdef __cplusplus
}
#endif

#endif
