/* Android 11 无线调试的 TLS 1.3 客户端传输。
 *
 * 运行时加载系统 libssl（Android 是 BoringSSL，与 adbd/adb 客户端同一实现），
 * 证书和 RSA 私钥由 mbedTLS 生成。部分 OEM adbd 会拒绝 mbedTLS 的
 * ClientHello，所以这里不复用 mbedTLS 的 TLS 栈。 */
#include "adb_tls.h"

#include "插件宿主/util.h"

#include "mbedtls/error.h"
#include "mbedtls/x509_crt.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define ADB_TLS握手超时毫秒 5000
#define SSL_ERROR_WANT_READ 2
#define SSL_ERROR_WANT_WRITE 3
#define SSL_ERROR_SYSCALL 5
#define SSL_ERROR_ZERO_RETURN 6
#define SSL_VERIFY_NONE 0
#define SSL_VERIFY_PEER 1
#define SSL_VERIFY_FAIL_IF_NO_PEER_CERT 2
#define SSL_CTRL_SET_MIN_PROTO_VERSION 123
#define SSL_CTRL_SET_MAX_PROTO_VERSION 124
#define TLS1_3_VERSION 0x0304

typedef struct ssl接口 {
    void *库;
    const void *(*方法)(void);
    void *(*上下文新建)(const void *方法);
    void (*上下文释放)(void *上下文);
    int (*设置最低版本)(void *上下文, int 版本);
    int (*设置最高版本)(void *上下文, int 版本);
    long (*控制)(void *上下文, int 命令, long 参数, void *指针);
    void (*设置校验)(void *上下文, int 模式, void *回调);
    void (*设置证书校验回调)(void *上下文,
                            int (*回调)(void *存储上下文, void *参数),
                            void *参数);
    int (*装载证书)(void *上下文, size_t 长度,
                    const unsigned char *DER);
    int (*装载RSA密钥)(void *上下文, const unsigned char *DER,
                       size_t 长度);
    void (*设置证书回调)(void *上下文,
                        int (*回调)(void *会话, void *参数), void *参数);
    int (*会话装载证书)(void *会话, const unsigned char *DER, size_t 长度);
    int (*会话装载RSA密钥)(void *会话, const unsigned char *DER,
                          size_t 长度);
    void *(*会话新建)(void *上下文);
    void (*会话释放)(void *会话);
    int (*设置描述符)(void *会话, int 描述符);
    int (*连接)(void *会话);
    int (*读)(void *会话, void *数据, int 长度);
    int (*写)(void *会话, const void *数据, int 长度);
    int (*取错误)(const void *会话, int 返回值);
    int (*关闭)(void *会话);
    int (*导出密钥)(const void *会话, unsigned char *输出, size_t 长度,
                    const char *标签, size_t 标签长,
                    const unsigned char *上下文, size_t 上下文长,
                    int 使用上下文);
} ssl接口;

typedef struct tls证书材料 {
    ssl接口 *接口;
    unsigned char 证书[4096];
    size_t 证书长;
    unsigned char 密钥[4096];
    size_t 密钥长;
} tls证书材料;

/* 服务端的 CertificateRequest 带 CA 列表时，libssl 默认只发送与 CA 匹配
 * 的证书；adbd 的 CA 列表来自 adb_keys，和自签名客户端证书的 issuer 不
 * 匹配。这里强制在回调里装载同一把证书和私钥，等价于 AOSP adb 的
 * SSL_CTX_set_cert_cb 用法。 */
static int 接受服务器证书(void *存储上下文, void *参数)
{
    (void)存储上下文;
    (void)参数;
    return 1;
}

static int 选择证书(void *会话, void *参数)
{
    tls证书材料 *材料 = (tls证书材料 *)参数;
    if (!材料 || !材料->接口) {
        return 0;
    }
    if (!材料->接口->会话装载证书(会话, 材料->证书, 材料->证书长)) {
        return 0;
    }
    if (!材料->接口->会话装载RSA密钥(会话, 材料->密钥,
                                     材料->密钥长)) {
        return 0;
    }
    return 1;
}

static int 轮询(int 描述符, short 事件, int64_t 截止)
{
    for (;;) {
        int64_t 剩余 = 截止 - 当前毫秒();
        if (剩余 <= 0) {
            return 0;
        }
        int 等待 = 剩余 > 500 ? 500 : (int)剩余;
        struct pollfd 项 = {.fd = 描述符, .events = 事件};
        int 结果 = poll(&项, 1, 等待);
        if (结果 < 0 && errno == EINTR) {
            continue;
        }
        if (结果 < 0) {
            return -1;
        }
        if (结果 > 0) {
            if (项.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                return -1;
            }
            return 1;
        }
    }
}

int adb_tcp连接(const char *主机, int 端口, ag_error *错误)
{
    if (!主机 || !*主机 || 端口 <= 0 || 端口 > 65535) {
        设置错误(错误, AG_ERR_INVALID, "invalid adb endpoint %s:%d",
                主机 ? 主机 : "", 端口);
        return -1;
    }
    char 端口文本[16];
    snprintf(端口文本, sizeof(端口文本), "%d", 端口);
    struct addrinfo 提示;
    memset(&提示, 0, sizeof(提示));
    提示.ai_family = AF_UNSPEC;
    提示.ai_socktype = SOCK_STREAM;
    struct addrinfo *结果 = NULL;
    int 查询 = getaddrinfo(主机, 端口文本, &提示, &结果);
    if (查询 != 0) {
        设置错误(错误, AG_ERR_IO, "cannot resolve %s: %s", 主机,
                gai_strerror(查询));
        return -1;
    }
    int 描述符 = -1;
    int 最后错误 = 0;
    for (struct addrinfo *项 = 结果; 项; 项 = 项->ai_next) {
        描述符 = socket(项->ai_family, 项->ai_socktype | SOCK_CLOEXEC,
                        项->ai_protocol);
        if (描述符 < 0) {
            最后错误 = errno;
            continue;
        }
        /* 对端掉线/换 IP 时阻塞 connect 可能挂到内核超时（几十秒到
         * 两分钟），会把整个 tools.device runner 卡住。统一 5 秒上限。 */
        int 原标志 = fcntl(描述符, F_GETFL, 0);
        if (原标志 >= 0) {
            (void)fcntl(描述符, F_SETFL, 原标志 | O_NONBLOCK);
        }
        int 连接 = connect(描述符, 项->ai_addr, 项->ai_addrlen);
        if (连接 < 0 && errno == EINPROGRESS) {
            struct pollfd 就绪 = {.fd = 描述符, .events = POLLOUT};
            int 等待 = poll(&就绪, 1, 5000);
            if (等待 > 0) {
                int 套接字错误 = 0;
                socklen_t 长度 = sizeof(套接字错误);
                if (getsockopt(描述符, SOL_SOCKET, SO_ERROR,
                               &套接字错误, &长度) == 0 &&
                    套接字错误 == 0) {
                    连接 = 0;
                } else {
                    errno = 套接字错误 ? 套接字错误 : ETIMEDOUT;
                }
            } else {
                errno = 等待 == 0 ? ETIMEDOUT : errno;
            }
        }
        if (原标志 >= 0) {
            (void)fcntl(描述符, F_SETFL, 原标志);
        }
        if (连接 == 0) {
            break;
        }
        最后错误 = errno;
        close(描述符);
        描述符 = -1;
    }
    freeaddrinfo(结果);
    if (描述符 < 0) {
        设置错误(错误, AG_ERR_IO, "cannot connect to %s:%d: %s", 主机,
                端口, 最后错误 ? strerror(最后错误) : "unknown error");
        return -1;
    }
    struct timeval 超时 = {.tv_sec = 5, .tv_usec = 0};
    (void)setsockopt(描述符, SOL_SOCKET, SO_RCVTIMEO, &超时,
                     sizeof(超时));
    (void)setsockopt(描述符, SOL_SOCKET, SO_SNDTIMEO, &超时,
                     sizeof(超时));
    return 描述符;
}

static ssl接口 *加载接口(ag_error *错误)
{
    static const char *候选[] = {
        "libssl.so",
        "/system/lib64/libssl.so",
        "/system/lib/libssl.so",
        "/apex/com.android.conscrypt/lib64/libssl.so",
    };
    ssl接口 *接口 = calloc(1, sizeof(*接口));
    if (!接口) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < sizeof(候选) / sizeof(候选[0]); 索引++) {
        /* getevent 采集线程也会建立 TLS 连接；线程退出时 Bionic 会调用
         * OpenSSL 注册的线程局部 destructor。若这里 dlclose 卸载了
         * libssl，destructor 的代码地址已经无效，线程退出会 SIGSEGV，
         * 直接把整个 tools.device runner 打掉。系统库保持常驻即可。 */
#ifndef RTLD_NODELETE
#define RTLD_NODELETE 0
#endif
        接口->库 = dlopen(候选[索引],
                          RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
        if (接口->库) {
            break;
        }
    }
    if (!接口->库) {
        const char *原因 = dlerror();
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "cannot load system libssl: %s",
                原因 ? 原因 : "unknown error");
        free(接口);
        return NULL;
    }
#define 取符号(字段, 名称)                                                     \
    do {                                                                     \
        *(void **)(&接口->字段) = dlsym(接口->库, 名称);                      \
        if (!接口->字段) {                                                    \
            设置错误(错误, AG_ERR_UNSUPPORTED,                                \
                    "system libssl does not export %s", 名称);                \
            goto 失败;                                                       \
        }                                                                    \
    } while (0)
    取符号(方法, "TLS_method");
    取符号(上下文新建, "SSL_CTX_new");
    取符号(上下文释放, "SSL_CTX_free");
    取符号(设置校验, "SSL_CTX_set_verify");
    取符号(设置证书校验回调, "SSL_CTX_set_cert_verify_callback");
    取符号(装载证书, "SSL_CTX_use_certificate_ASN1");
    取符号(装载RSA密钥, "SSL_CTX_use_RSAPrivateKey_ASN1");
    取符号(设置证书回调, "SSL_CTX_set_cert_cb");
    取符号(会话装载证书, "SSL_use_certificate_ASN1");
    取符号(会话装载RSA密钥, "SSL_use_RSAPrivateKey_ASN1");
    取符号(会话新建, "SSL_new");
    取符号(会话释放, "SSL_free");
    取符号(设置描述符, "SSL_set_fd");
    取符号(连接, "SSL_connect");
    取符号(读, "SSL_read");
    取符号(写, "SSL_write");
    取符号(取错误, "SSL_get_error");
    取符号(关闭, "SSL_shutdown");
    取符号(导出密钥, "SSL_export_keying_material");
    *(void **)(&接口->设置最低版本) =
        dlsym(接口->库, "SSL_CTX_set_min_proto_version");
    *(void **)(&接口->设置最高版本) =
        dlsym(接口->库, "SSL_CTX_set_max_proto_version");
    *(void **)(&接口->控制) = dlsym(接口->库, "SSL_CTX_ctrl");
#undef 取符号
    return 接口;
失败:
    dlclose(接口->库);
    free(接口);
    return NULL;
}

static int 生成证书(mbedtls_pk_context *密钥,
                    unsigned char *输出, size_t 容量, size_t *长度,
                    mbedtls_ctr_drbg_context *随机, ag_error *错误)
{
    mbedtls_x509write_cert 写入;
    mbedtls_x509write_crt_init(&写入);
    mbedtls_x509write_crt_set_subject_key(&写入, 密钥);
    mbedtls_x509write_crt_set_issuer_key(&写入, 密钥);
    int 结果 = mbedtls_x509write_crt_set_subject_name(
        &写入, "CN=AndroidAgent,O=AndroidAgent");
    if (结果 == 0) {
        结果 = mbedtls_x509write_crt_set_issuer_name(
            &写入, "CN=AndroidAgent,O=AndroidAgent");
    }
    unsigned char 序列[8];
    if (结果 == 0) {
        结果 = mbedtls_ctr_drbg_random(随机, 序列, sizeof(序列));
    }
    if (结果 == 0) {
        bool 全零 = true;
        for (size_t 索引 = 0; 索引 < sizeof(序列); 索引++) {
            if (序列[索引]) {
                全零 = false;
                break;
            }
        }
        if (全零) {
            序列[0] = 1;
        }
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
        结果 = mbedtls_x509write_crt_set_key_usage(
            &写入, MBEDTLS_X509_KU_DIGITAL_SIGNATURE |
                       MBEDTLS_X509_KU_KEY_ENCIPHERMENT);
    }
    if (结果 == 0) {
        mbedtls_x509write_crt_set_md_alg(&写入, MBEDTLS_MD_SHA256);
    }
    unsigned char 临时[4096];
    if (结果 == 0) {
        结果 = mbedtls_x509write_crt_der(
            &写入, 临时, sizeof(临时), mbedtls_ctr_drbg_random, 随机);
    }
    mbedtls_x509write_crt_free(&写入);
    if (结果 < 0) {
        设置错误(错误, AG_ERR_IO,
                "cannot generate adb TLS certificate: -0x%04x", -结果);
        return AG_ERR_IO;
    }
    size_t DER长度 = (size_t)结果;
    if (DER长度 > 容量) {
        设置错误(错误, AG_ERR_LIMIT, "adb TLS certificate is too large");
        return AG_ERR_LIMIT;
    }
    memcpy(输出, 临时 + sizeof(临时) - DER长度, DER长度);
    *长度 = DER长度;
    return AG_OK;
}

static int 握手(adb_tls *tls, ssl接口 *接口, ag_error *错误)
{
    int64_t 截止 = 当前毫秒() + ADB_TLS握手超时毫秒;
    for (;;) {
        int 结果 = 接口->连接(tls->会话);
        if (结果 == 1) {
            return AG_OK;
        }
        int 错误码 = 接口->取错误(tls->会话, 结果);
        if (错误码 == SSL_ERROR_WANT_READ ||
            (错误码 == SSL_ERROR_SYSCALL && errno == EAGAIN)) {
            if (轮询(tls->描述符, POLLIN, 截止) <= 0) {
                设置错误(错误, AG_ERR_IO,
                        "adb TLS handshake timed out waiting for read");
                return AG_ERR_IO;
            }
            continue;
        }
        if (错误码 == SSL_ERROR_WANT_WRITE) {
            if (轮询(tls->描述符, POLLOUT, 截止) <= 0) {
                设置错误(错误, AG_ERR_IO,
                        "adb TLS handshake timed out waiting for write");
                return AG_ERR_IO;
            }
            continue;
        }
        设置错误(错误, AG_ERR_IO,
                "adb TLS handshake failed: SSL error %d (errno=%d)",
                错误码, errno);
        return AG_ERR_IO;
    }
}

int adb_tls连接(adb_tls *tls, int 描述符, mbedtls_pk_context *密钥,
                mbedtls_ctr_drbg_context *随机, ag_error *错误)
{
    if (!tls || 描述符 < 0 || !密钥 || !随机) {
        设置错误(错误, AG_ERR_INVALID, "invalid adb TLS request");
        return AG_ERR_INVALID;
    }
    memset(tls, 0, sizeof(*tls));
    tls->描述符 = 描述符;
    ssl接口 *接口 = 加载接口(错误);
    if (!接口) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    tls->接口 = 接口;
    tls->库 = 接口->库;

    tls->上下文 = 接口->上下文新建(接口->方法());
    if (!tls->上下文) {
        设置错误(错误, AG_ERR_IO, "SSL_CTX_new failed");
        goto 失败;
    }
    int 版本结果 = 0;
    if (接口->设置最低版本) {
        版本结果 = 接口->设置最低版本(tls->上下文, TLS1_3_VERSION);
    } else if (接口->控制) {
        版本结果 = 接口->控制(tls->上下文,
                               SSL_CTRL_SET_MIN_PROTO_VERSION,
                               TLS1_3_VERSION, NULL) > 0;
    }
    if (!版本结果) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "system libssl cannot require TLS 1.3");
        goto 失败;
    }
    if (接口->设置最高版本) {
        版本结果 = 接口->设置最高版本(tls->上下文, TLS1_3_VERSION);
    } else if (接口->控制) {
        版本结果 = 接口->控制(tls->上下文,
                               SSL_CTRL_SET_MAX_PROTO_VERSION,
                               TLS1_3_VERSION, NULL) > 0;
    }
    if (!版本结果) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "system libssl cannot limit TLS 1.3");
        goto 失败;
    }
    接口->设置校验(tls->上下文,
                    SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);
    接口->设置证书校验回调(tls->上下文, 接受服务器证书, NULL);

    unsigned char 证书[4096];
    size_t 证书长度 = 0;
    int 结果码 = 生成证书(密钥, 证书, sizeof(证书), &证书长度,
                          随机, 错误);
    if (结果码 != AG_OK) {
        goto 失败;
    }
    if (!接口->装载证书(tls->上下文, 证书长度, 证书)) {
        设置错误(错误, AG_ERR_IO,
                "SSL_CTX_use_certificate_ASN1 failed");
        goto 失败;
    }
    unsigned char 密钥DER[4096];
    int 密钥写 = mbedtls_pk_write_key_der(密钥, 密钥DER,
                                          sizeof(密钥DER));
    if (密钥写 < 0) {
        设置错误(错误, AG_ERR_IO, "cannot encode adb TLS key: %d", 密钥写);
        goto 失败;
    }
    const unsigned char *密钥起点 =
        密钥DER + sizeof(密钥DER) - (size_t)密钥写;
    if (!接口->装载RSA密钥(tls->上下文, 密钥起点, (size_t)密钥写)) {
        设置错误(错误, AG_ERR_IO,
                "SSL_CTX_use_RSAPrivateKey_ASN1 failed");
        goto 失败;
    }
    tls证书材料 *材料 = calloc(1, sizeof(*材料));
    if (!材料) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        goto 失败;
    }
    tls->证书材料 = 材料;
    材料->接口 = 接口;
    memcpy(材料->证书, 证书, 证书长度);
    材料->证书长 = 证书长度;
    memcpy(材料->密钥, 密钥起点, (size_t)密钥写);
    材料->密钥长 = (size_t)密钥写;
    接口->设置证书回调(tls->上下文, 选择证书, 材料);

    tls->会话 = 接口->会话新建(tls->上下文);
    if (!tls->会话) {
        设置错误(错误, AG_ERR_IO, "SSL_new failed");
        goto 失败;
    }
    if (!接口->设置描述符(tls->会话, 描述符)) {
        设置错误(错误, AG_ERR_IO, "SSL_set_fd failed");
        goto 失败;
    }
    int 标志 = fcntl(描述符, F_GETFL, 0);
    if (标志 >= 0) {
        (void)fcntl(描述符, F_SETFL, 标志 | O_NONBLOCK);
    }
    结果码 = 握手(tls, 接口, 错误);
    if (结果码 != AG_OK) {
        goto 失败;
    }
    tls->已握手 = true;
    return AG_OK;

失败:
    adb_tls关闭(tls);
    return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
}

void adb_tls关闭(adb_tls *tls)
{
    if (!tls) {
        return;
    }
    ssl接口 *接口 = tls->接口;
    if (接口 && tls->会话) {
        if (tls->已握手) {
            (void)接口->关闭(tls->会话);
        }
        接口->会话释放(tls->会话);
        tls->会话 = NULL;
    }
    if (接口 && tls->上下文) {
        接口->上下文释放(tls->上下文);
        tls->上下文 = NULL;
    }
    if (tls->库) {
        dlclose(tls->库);
        tls->库 = NULL;
    }
    free(tls->证书材料);
    tls->证书材料 = NULL;
    free(接口);
    tls->接口 = NULL;
    tls->已握手 = false;
}

int adb_tls读(adb_tls *tls, void *数据, size_t 长度, int64_t 截止,
              ag_error *错误)
{
    if (!tls || !tls->已握手 || !tls->接口) {
        设置错误(错误, AG_ERR_INVALID, "adb TLS is not connected");
        return AG_ERR_INVALID;
    }
    ssl接口 *接口 = tls->接口;
    unsigned char *游标 = (unsigned char *)数据;
    size_t 剩余 = 长度;
    while (剩余 > 0) {
        int 想要 = 剩余 > (size_t)INT_MAX ? INT_MAX : (int)剩余;
        int 结果 = 接口->读(tls->会话, 游标, 想要);
        if (结果 > 0) {
            游标 += (size_t)结果;
            剩余 -= (size_t)结果;
            continue;
        }
        int 错误码 = 接口->取错误(tls->会话, 结果);
        if (错误码 == SSL_ERROR_ZERO_RETURN) {
            设置错误(错误, AG_ERR_IO, "adb TLS connection closed");
            return AG_ERR_IO;
        }
        if (错误码 == SSL_ERROR_WANT_READ ||
            (错误码 == SSL_ERROR_SYSCALL && errno == EAGAIN)) {
            if (轮询(tls->描述符, POLLIN, 截止) <= 0) {
                设置错误(错误, AG_ERR_IO, "adb TLS read timeout");
                return AG_ERR_IO;
            }
            continue;
        }
        if (错误码 == SSL_ERROR_WANT_WRITE) {
            if (轮询(tls->描述符, POLLOUT, 截止) <= 0) {
                设置错误(错误, AG_ERR_IO, "adb TLS read timeout");
                return AG_ERR_IO;
            }
            continue;
        }
        设置错误(错误, AG_ERR_IO,
                "adb TLS read failed: SSL error %d (errno=%d)",
                错误码, errno);
        return AG_ERR_IO;
    }
    return AG_OK;
}

int adb_tls写(adb_tls *tls, const void *数据, size_t 长度, int64_t 截止,
              ag_error *错误)
{
    if (!tls || !tls->已握手 || !tls->接口) {
        设置错误(错误, AG_ERR_INVALID, "adb TLS is not connected");
        return AG_ERR_INVALID;
    }
    ssl接口 *接口 = tls->接口;
    const unsigned char *游标 = (const unsigned char *)数据;
    size_t 剩余 = 长度;
    while (剩余 > 0) {
        int 想要 = 剩余 > (size_t)INT_MAX ? INT_MAX : (int)剩余;
        int 结果 = 接口->写(tls->会话, 游标, 想要);
        if (结果 > 0) {
            游标 += (size_t)结果;
            剩余 -= (size_t)结果;
            continue;
        }
        int 错误码 = 接口->取错误(tls->会话, 结果);
        if (错误码 == SSL_ERROR_WANT_READ) {
            if (轮询(tls->描述符, POLLIN, 截止) <= 0) {
                设置错误(错误, AG_ERR_IO, "adb TLS write timeout");
                return AG_ERR_IO;
            }
            continue;
        }
        if (错误码 == SSL_ERROR_WANT_WRITE ||
            (错误码 == SSL_ERROR_SYSCALL && errno == EAGAIN)) {
            if (轮询(tls->描述符, POLLOUT, 截止) <= 0) {
                设置错误(错误, AG_ERR_IO, "adb TLS write timeout");
                return AG_ERR_IO;
            }
            continue;
        }
        设置错误(错误, AG_ERR_IO,
                "adb TLS write failed: SSL error %d (errno=%d)",
                错误码, errno);
        return AG_ERR_IO;
    }
    return AG_OK;
}

int adb_tls导出密钥(adb_tls *tls, unsigned char *输出, size_t 长度,
                    ag_error *错误)
{
    if (!tls || !tls->已握手 || !tls->接口 || !输出 || 长度 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid adb TLS exporter request");
        return AG_ERR_INVALID;
    }
    static const char 标签[] = "adb-label";
    ssl接口 *接口 = tls->接口;
    int 结果 = 接口->导出密钥(
        tls->会话, 输出, 长度, 标签, sizeof(标签), NULL, 0, 0);
    if (结果 != 1) {
        设置错误(错误, AG_ERR_IO,
                "cannot export adb TLS keying material");
        return AG_ERR_IO;
    }
    return AG_OK;
}
