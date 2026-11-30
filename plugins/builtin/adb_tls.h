#ifndef AGENT_ADB_TLS_H
#define AGENT_ADB_TLS_H

#include "插件宿主/error.h"

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/pk.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Android 11 无线调试使用 TLS 1.3 作为传输；配对和之后的 ADB 连接
 * 都用同一把 RSA 密钥生成的自签名客户端证书。
 *
 * TLS 实现运行时加载系统 libssl（Android 上是 BoringSSL，和 adbd、adb
 * 客户端同一实现），避免 mbedTLS 的 ClientHello 被部分 OEM adbd 拒绝。
 * 证书和私钥仍由 mbedTLS 生成。 */
typedef struct adb_tls {
    int 描述符;
    void *库;
    void *接口;
    void *上下文;
    void *会话;
    void *证书材料;
    bool 已握手;
} adb_tls;

/* 连接 TCP 端点；成功返回非负描述符。 */
int adb_tcp连接(const char *主机, int 端口, ag_error *错误);

/* 在已连接的描述符上完成 TLS 1.3 客户端握手。 */
int adb_tls连接(adb_tls *tls, int 描述符, mbedtls_pk_context *密钥,
                mbedtls_ctr_drbg_context *随机, ag_error *错误);
void adb_tls关闭(adb_tls *tls);

int adb_tls读(adb_tls *tls, void *数据, size_t 长度, int64_t 截止,
              ag_error *错误);
int adb_tls写(adb_tls *tls, const void *数据, size_t 长度, int64_t 截止,
              ag_error *错误);

/* TLS 1.3 exported keying material；标签 "adb-label"（含结尾 NUL）。 */
int adb_tls导出密钥(adb_tls *tls, unsigned char *输出, size_t 长度,
                    ag_error *错误);

#ifdef __cplusplus
}
#endif

#endif
