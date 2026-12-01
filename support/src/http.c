#include "agent/http.h"

#include "agent/util_compat.h"
#include "插件宿主/util.h"

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define AG_HTTP_MAX_HEADER (64 * 1024)
#define AG_HTTP_IO_TIMEOUT_MS 30000
#define AG_HTTP_CONNECT_TIMEOUT_MS 8000
/* 流式响应两次数据之间最多等 15 秒；失败交给 agent.react 重试，
 * 避免单个坏连接把整个回合卡几分钟。 */
#define AG_HTTP_IDLE_TIMEOUT_MS 12000
#define AG_HTTP_POLL_TIMEOUT_MS 250
/* getaddrinfo 阻塞且不可中断；DNS 卡住时客户端会停在“正在思考”且
 * 取消也无法打断。放到可超时/可放弃的线程里解析。 */
#define AG_HTTP_DNS_TIMEOUT_MS 8000
#define AG_HTTP_USER_AGENT "AndroidAgent/0.1"

#define AG_HTTP_MAX_ACTIVE 64

typedef struct 活动套接字项 {
    pthread_t 线程;
    int 描述符;
    bool 使用中;
} 活动套接字项;

/* 多会话并发时每个会话线程都有自己的 socket；取消一个会话只能打断它
 * 自己的请求，不能 shutdown 别的会话正在使用的连接。 */
static 活动套接字项 活动套接字表[AG_HTTP_MAX_ACTIVE];
static pthread_mutex_t 活动套接字锁 = PTHREAD_MUTEX_INITIALIZER;

void 中断HTTP请求线程(pthread_t 线程)
{
    pthread_mutex_lock(&活动套接字锁);
    for (size_t 索引 = 0; 索引 < AG_HTTP_MAX_ACTIVE; 索引++) {
        if (活动套接字表[索引].使用中 &&
            pthread_equal(活动套接字表[索引].线程, 线程)) {
            shutdown(活动套接字表[索引].描述符, SHUT_RDWR);
        }
    }
    pthread_mutex_unlock(&活动套接字锁);
}

void 中断HTTP请求(void)
{
    pthread_mutex_lock(&活动套接字锁);
    for (size_t 索引 = 0; 索引 < AG_HTTP_MAX_ACTIVE; 索引++) {
        if (活动套接字表[索引].使用中) {
            shutdown(活动套接字表[索引].描述符, SHUT_RDWR);
        }
    }
    pthread_mutex_unlock(&活动套接字锁);
}

static bool 登记套接字(int 描述符)
{
    pthread_t 自己 = pthread_self();
    bool 空槽 = false;
    size_t 空位 = 0;
    pthread_mutex_lock(&活动套接字锁);
    for (size_t 索引 = 0; 索引 < AG_HTTP_MAX_ACTIVE; 索引++) {
        if (活动套接字表[索引].使用中 &&
            pthread_equal(活动套接字表[索引].线程, 自己)) {
            活动套接字表[索引].描述符 = 描述符;
            pthread_mutex_unlock(&活动套接字锁);
            return true;
        }
        if (!活动套接字表[索引].使用中 && !空槽) {
            空槽 = true;
            空位 = 索引;
        }
    }
    if (!空槽) {
        /* 不覆盖已有槽：那会让另一个线程的取消失效。表满就让本次请求
         * 明确失败，调用方可以重试。 */
        pthread_mutex_unlock(&活动套接字锁);
        return false;
    }
    活动套接字表[空位].线程 = 自己;
    活动套接字表[空位].描述符 = 描述符;
    活动套接字表[空位].使用中 = true;
    pthread_mutex_unlock(&活动套接字锁);
    return true;
}

static void 注销套接字(int 描述符)
{
    pthread_t 自己 = pthread_self();
    pthread_mutex_lock(&活动套接字锁);
    for (size_t 索引 = 0; 索引 < AG_HTTP_MAX_ACTIVE; 索引++) {
        if (活动套接字表[索引].使用中 &&
            活动套接字表[索引].描述符 == 描述符 &&
            pthread_equal(活动套接字表[索引].线程, 自己)) {
            活动套接字表[索引].使用中 = false;
            break;
        }
    }
    pthread_mutex_unlock(&活动套接字锁);
}

typedef struct http_url {
    bool TLS;
    char 主机[256];
    char 端口[8];
    char 路径[4096];
} http_url;

typedef struct http_conn {
    bool TLS;
    mbedtls_net_context 网络;
    mbedtls_ssl_context SSL;
    mbedtls_ssl_config 配置;
    mbedtls_x509_crt 本地证书;
    const mbedtls_x509_crt *证书;
    bool 自有证书;
    bool SSL就绪;
    bool 网络就绪;
    bool 已握手;
    int64_t 最后活动;
    size_t 已读字节;
    const ag_http_sink *接收器;
} http_conn;

typedef enum chunk_state {
    CHUNK_SIZE = 0,
    CHUNK_DATA,
    CHUNK_DATA_CRLF,
    CHUNK_DATA_LF,
    CHUNK_TRAILERS,
    CHUNK_DONE,
    CHUNK_ERROR
} chunk_state;

typedef struct chunk_decoder {
    chunk_state 状态;
    ag_buf 行;
    size_t 剩余;
    const ag_http_sink *接收器;
    bool 已停止;
    bool 错误标志;
    ag_error *错误;
} chunk_decoder;

static void 设置TLS错误(ag_error *错误, ag_status 代码, int 结果码, const char *描述)
{
    char 详情[192] = "";
    mbedtls_strerror(结果码, 详情, sizeof(详情));
    设置错误(错误, 代码, "%s: %s (-0x%04x)", 描述, 详情, (unsigned)-结果码);
}

static bool 解析URL(const char *地址, http_url *输出, ag_error *错误)
{
    if (!地址 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "missing URL");
        return false;
    }
    memset(输出, 0, sizeof(*输出));
    const char *剩余地址;
    if (strncmp(地址, "https://", 8) == 0) {
        输出->TLS = true;
        输出->端口[0] = '\0';
        复制字符串(输出->端口, "443", sizeof(输出->端口));
        剩余地址 = 地址 + 8;
    } else if (strncmp(地址, "http://", 7) == 0) {
        输出->TLS = false;
        复制字符串(输出->端口, "80", sizeof(输出->端口));
        剩余地址 = 地址 + 7;
    } else {
        设置错误(错误, AG_ERR_INVALID, "URL must start with https:// or http://");
        return false;
    }
    /* authority 在 '/', '?' 或 '#' 处结束；没有路径时请求目标补 "/"，
     * 查询串仍要保留。 */
    const char *路径开始 = strpbrk(剩余地址, "/?#");
    const char *地址结尾 = 路径开始 ? 路径开始
                                   : 剩余地址 + strlen(剩余地址);
    if (地址结尾 == 剩余地址) {
        设置错误(错误, AG_ERR_INVALID, "URL has no host");
        return false;
    }
    if (memchr(剩余地址, '@', (size_t)(地址结尾 - 剩余地址))) {
        设置错误(错误, AG_ERR_INVALID, "URL userinfo is not supported");
        return false;
    }

    const char *主机开始 = 剩余地址;
    const char *主机结束 = 地址结尾;
    const char *端口开始 = NULL;
    if (*剩余地址 == '[') {
        const char *右括号位置 = memchr(剩余地址, ']', (size_t)(地址结尾 - 剩余地址));
        if (!右括号位置) {
            设置错误(错误, AG_ERR_INVALID, "invalid IPv6 URL");
            return false;
        }
        主机开始 = 剩余地址 + 1;
        主机结束 = 右括号位置;
        if (右括号位置 + 1 < 地址结尾 && 右括号位置[1] == ':') {
            端口开始 = 右括号位置 + 2;
        } else if (右括号位置 + 1 != 地址结尾) {
            设置错误(错误, AG_ERR_INVALID, "invalid URL authority");
            return false;
        }
    } else {
        const char *冒号位置 = memchr(剩余地址, ':', (size_t)(地址结尾 - 剩余地址));
        if (冒号位置) {
            主机结束 = 冒号位置;
            端口开始 = 冒号位置 + 1;
        }
    }
    size_t 主机长度 = (size_t)(主机结束 - 主机开始);
    if (主机长度 == 0 || 主机长度 >= sizeof(输出->主机)) {
        设置错误(错误, AG_ERR_INVALID, "invalid URL host");
        return false;
    }
    memcpy(输出->主机, 主机开始, 主机长度);
    输出->主机[主机长度] = '\0';
    if (端口开始) {
        char *结束 = NULL;
        errno = 0;
        long 端口数值 = strtol(端口开始, &结束, 10);
        /* authority 在 '/'、'?' 或 '#' 结束；端口必须正好占满这一段。 */
        if (结束 != 地址结尾 || 结束 == 端口开始 ||
            errno == ERANGE || 端口数值 < 1 || 端口数值 > 65535) {
            设置错误(错误, AG_ERR_INVALID, "invalid URL port");
            return false;
        }
        snprintf(输出->端口, sizeof(输出->端口), "%ld", 端口数值);
    }
    char 路径缓冲[PATH_MAX * 2];
    if (路径开始) {
        if (*路径开始 == '/') {
            snprintf(路径缓冲, sizeof(路径缓冲), "%s", 路径开始);
        } else {
            snprintf(路径缓冲, sizeof(路径缓冲), "/%s", 路径开始);
        }
    } else {
        复制字符串(路径缓冲, "/", sizeof(路径缓冲));
    }
    char *井号 = strchr(路径缓冲, '#');
    if (井号) {
        *井号 = '\0';
    }
    if (strlen(路径缓冲) >= sizeof(输出->路径)) {
        设置错误(错误, AG_ERR_LIMIT, "URL path too long");
        return false;
    }
    复制字符串(输出->路径, 路径缓冲, sizeof(输出->路径));
    if (strpbrk(输出->主机, "\r\n") || strpbrk(输出->端口, "\r\n") ||
        strpbrk(输出->路径, "\r\n")) {
        设置错误(错误, AG_ERR_INVALID, "URL contains control characters");
        return false;
    }
    return true;
}

typedef struct 系统CA缓存 {
    pthread_mutex_t 锁;
    mbedtls_x509_crt *证书;
    char 路径[PATH_MAX];
    struct timespec 修改时间;
    bool 有效;
} 系统CA缓存;

static 系统CA缓存 系统CA = {.锁 = PTHREAD_MUTEX_INITIALIZER};

static bool 时间相同(const struct timespec *甲, const struct timespec *乙)
{
    return 甲->tv_sec == 乙->tv_sec && 甲->tv_nsec == 乙->tv_nsec;
}

static bool 加载CA文件(mbedtls_x509_crt *证书, const char *路径, bool 目录,
                       ag_error *错误)
{
    int 结果码 = 目录
                     ? mbedtls_x509_crt_parse_path(证书, 路径)
                     : mbedtls_x509_crt_parse_file(证书, 路径);
    if (结果码 < 0) {
        设置TLS错误(错误, AGENT_ERR_TLS, 结果码,
                   目录 ? "cannot load CA directory" : "cannot load CA bundle");
        return false;
    }
    if (证书->raw.len == 0) {
        设置错误(错误, AGENT_ERR_TLS, "CA bundle contains no certificates");
        return false;
    }
    return true;
}

/* 系统 CA 解析一次即可；按路径 + mtime 缓存，证书包更新时换新对象，
 * 旧对象不释放，避免并发连接还持有它。 */
static bool 准备证书(http_conn *连接, const char *证书包, ag_error *错误)
{
    if (证书包 && *证书包) {
        struct stat 包信息;
        bool 是目录 = stat(证书包, &包信息) == 0 &&
                      S_ISDIR(包信息.st_mode);
        mbedtls_x509_crt_init(&连接->本地证书);
        连接->自有证书 = true;
        连接->证书 = &连接->本地证书;
        if (!加载CA文件(&连接->本地证书, 证书包, 是目录, 错误)) {
            return false;
        }
        return true;
    }

    static const char *文件列表[] = {
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/cert.pem",
    };
    static const char *目录列表[] = {
        "/system/etc/security/cacerts",
        "/apex/com.android.conscrypt/cacerts",
        "/etc/ssl/certs",
    };
    const char *源 = NULL;
    bool 是目录 = false;
    struct stat 信息;
    for (size_t 索引 = 0; 索引 < AG_ARRAY_LEN(文件列表); 索引++) {
        if (access(文件列表[索引], R_OK) == 0 &&
            stat(文件列表[索引], &信息) == 0 &&
            S_ISREG(信息.st_mode)) {
            源 = 文件列表[索引];
            break;
        }
    }
    if (!源) {
        for (size_t 索引 = 0; 索引 < AG_ARRAY_LEN(目录列表); 索引++) {
            if (access(目录列表[索引], R_OK) == 0 &&
                stat(目录列表[索引], &信息) == 0 &&
                S_ISDIR(信息.st_mode)) {
                源 = 目录列表[索引];
                是目录 = true;
                break;
            }
        }
    }
    if (!源) {
        设置错误(错误, AGENT_ERR_TLS, "no system CA certificates found");
        return false;
    }

    pthread_mutex_lock(&系统CA.锁);
    if (系统CA.有效 && 系统CA.证书 &&
        strcmp(系统CA.路径, 源) == 0 &&
        时间相同(&系统CA.修改时间, &信息.st_mtim)) {
        连接->证书 = 系统CA.证书;
        连接->自有证书 = false;
        pthread_mutex_unlock(&系统CA.锁);
        return true;
    }
    mbedtls_x509_crt *新证书 = calloc(1, sizeof(*新证书));
    if (!新证书) {
        pthread_mutex_unlock(&系统CA.锁);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    mbedtls_x509_crt_init(新证书);
    if (!加载CA文件(新证书, 源, 是目录, 错误)) {
        mbedtls_x509_crt_free(新证书);
        free(新证书);
        pthread_mutex_unlock(&系统CA.锁);
        return false;
    }
    系统CA.证书 = 新证书;
    复制字符串(系统CA.路径, 源, sizeof(系统CA.路径));
    系统CA.修改时间 = 信息.st_mtim;
    系统CA.有效 = true;
    连接->证书 = 新证书;
    连接->自有证书 = false;
    pthread_mutex_unlock(&系统CA.锁);
    return true;
}

typedef struct 线程随机状态 {
    mbedtls_ctr_drbg_context 随机;
    mbedtls_entropy_context 熵;
    bool 已种子;
} 线程随机状态;

static _Thread_local 线程随机状态 线程随机源;

static bool 确保线程随机源(ag_error *错误)
{
    if (线程随机源.已种子) {
        return true;
    }
    mbedtls_ctr_drbg_init(&线程随机源.随机);
    mbedtls_entropy_init(&线程随机源.熵);
    static const unsigned char 个性化数据[] = "android-agent-tls";
    int 结果码 = mbedtls_ctr_drbg_seed(
        &线程随机源.随机, mbedtls_entropy_func, &线程随机源.熵,
        个性化数据, sizeof(个性化数据) - 1);
    if (结果码 != 0) {
        设置TLS错误(错误, AGENT_ERR_TLS, 结果码, "RNG seed failed");
        mbedtls_ctr_drbg_free(&线程随机源.随机);
        mbedtls_entropy_free(&线程随机源.熵);
        return false;
    }
    线程随机源.已种子 = true;
    return true;
}

static bool 请求已取消(const ag_http_sink *接收器);

typedef struct dns_任务 {
    char *主机;
    char *端口;
    struct addrinfo *列表;
    int 结果;
    pthread_mutex_t 锁;
    pthread_cond_t 条件;
    bool 完成;
    bool 放弃;
} dns_任务;

static void 释放DNS任务(dns_任务 *任务)
{
    free(任务->主机);
    free(任务->端口);
    pthread_mutex_destroy(&任务->锁);
    pthread_cond_destroy(&任务->条件);
    free(任务);
}

static void *DNS解析线程(void *用户)
{
    dns_任务 *任务 = (dns_任务 *)用户;
    struct addrinfo 提示;
    memset(&提示, 0, sizeof(提示));
    提示.ai_family = AF_UNSPEC;
    提示.ai_socktype = SOCK_STREAM;
    提示.ai_protocol = IPPROTO_TCP;
    struct addrinfo *列表 = NULL;
    int 解析结果 = getaddrinfo(任务->主机, 任务->端口, &提示, &列表);
    pthread_mutex_lock(&任务->锁);
    任务->结果 = 解析结果;
    任务->列表 = 列表;
    任务->完成 = true;
    bool 放弃 = 任务->放弃;
    pthread_cond_broadcast(&任务->条件);
    pthread_mutex_unlock(&任务->锁);
    if (放弃) {
        if (列表) {
            freeaddrinfo(列表);
        }
        释放DNS任务(任务);
    }
    return NULL;
}

static int 解析地址(const char *主机, const char *端口,
                     struct addrinfo **输出, const ag_http_sink *接收器,
                     ag_error *错误)
{
    *输出 = NULL;
    dns_任务 *任务 = calloc(1, sizeof(*任务));
    if (!任务) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    任务->主机 = strdup(主机 ? 主机 : "");
    任务->端口 = strdup(端口 ? 端口 : "");
    if (!任务->主机 || !任务->端口 ||
        pthread_mutex_init(&任务->锁, NULL) != 0 ||
        pthread_cond_init(&任务->条件, NULL) != 0) {
        free(任务->主机);
        free(任务->端口);
        free(任务);
        设置错误(错误, AG_ERR_NOMEM, "cannot create DNS resolver");
        return AG_ERR_NOMEM;
    }
    pthread_t 线程;
    if (pthread_create(&线程, NULL, DNS解析线程, 任务) != 0) {
        释放DNS任务(任务);
        设置错误(错误, AG_ERR_IO, "cannot start DNS resolver");
        return AG_ERR_IO;
    }
    pthread_detach(线程);
    int64_t 开始 = 当前毫秒();
    pthread_mutex_lock(&任务->锁);
    for (;;) {
        if (任务->完成) {
            break;
        }
        if (请求已取消(接收器)) {
            任务->放弃 = true;
            pthread_mutex_unlock(&任务->锁);
            设置错误(错误, AG_ERR_CANCELLED, "request cancelled");
            return AG_ERR_CANCELLED;
        }
        if (当前毫秒() - 开始 >= AG_HTTP_DNS_TIMEOUT_MS) {
            任务->放弃 = true;
            pthread_mutex_unlock(&任务->锁);
            设置错误(错误, AG_ERR_IO, "DNS resolution timed out");
            return AG_ERR_IO;
        }
        struct timespec 截止;
        clock_gettime(CLOCK_REALTIME, &截止);
        截止.tv_nsec += 250 * 1000 * 1000;
        if (截止.tv_nsec >= 1000 * 1000 * 1000) {
            截止.tv_sec += 1;
            截止.tv_nsec -= 1000 * 1000 * 1000;
        }
        pthread_cond_timedwait(&任务->条件, &任务->锁, &截止);
    }
    int 解析结果 = 任务->结果;
    struct addrinfo *列表 = 任务->列表;
    任务->列表 = NULL;
    pthread_mutex_unlock(&任务->锁);
    释放DNS任务(任务);
    if (解析结果 != 0 || !列表) {
        设置错误(错误, AG_ERR_IO, "resolve failed: %s",
                 gai_strerror(解析结果));
        return AG_ERR_IO;
    }
    *输出 = 列表;
    return AG_OK;
}

static int 连接主机(http_conn *连接, const http_url *地址,
                     const ag_http_sink *接收器, ag_error *错误)
{
    struct addrinfo *列表 = NULL;
    int 解析码 = 解析地址(地址->主机, 地址->端口, &列表, 接收器, 错误);
    if (解析码 != AG_OK) {
        return 解析码;
    }
    int64_t 开始 = 当前毫秒();
    int 最后错误 = 0;
    for (int 轮次 = 0; 轮次 < 2; 轮次++) {
    for (struct addrinfo *项 = 列表; 项; 项 = 项->ai_next) {
        if (轮次 == 0 && 项->ai_family != AF_INET) {
            continue;
        }
        if (轮次 == 1 && 项->ai_family == AF_INET) {
            continue;
        }
        if (请求已取消(接收器)) {
            设置错误(错误, AG_ERR_CANCELLED, "request cancelled");
            freeaddrinfo(列表);
            return AG_ERR_CANCELLED;
        }
        int 描述符 = socket(项->ai_family, 项->ai_socktype, 项->ai_protocol);
        if (描述符 < 0) {
            最后错误 = errno;
            continue;
        }
        if (!登记套接字(描述符)) {
            close(描述符);
            设置错误(错误, AG_ERR_BUSY,
                     "too many concurrent HTTP requests");
            freeaddrinfo(列表);
            return AG_ERR_BUSY;
        }
        int 原标志 = fcntl(描述符, F_GETFL, 0);
        if (原标志 < 0 || fcntl(描述符, F_SETFL, 原标志 | O_NONBLOCK) < 0) {
            最后错误 = errno;
            注销套接字(描述符);
            close(描述符);
            continue;
        }
        int64_t 单项开始 = 当前毫秒();
        int 连接结果 = connect(描述符, 项->ai_addr, 项->ai_addrlen);
        if (连接结果 != 0 && errno != EINPROGRESS) {
            最后错误 = errno;
            注销套接字(描述符);
            close(描述符);
            continue;
        }
        if (连接结果 != 0) {
            bool 成功 = false;
            for (;;) {
                if (请求已取消(接收器)) {
                    设置错误(错误, AG_ERR_CANCELLED, "request cancelled");
                    注销套接字(描述符);
                    close(描述符);
                    freeaddrinfo(列表);
                    return AG_ERR_CANCELLED;
                }
                /* 一个坏地址不能吃掉整个连接预算：DNS 返回多个 A/AAAA
                 * 时，前面的地址超时后仍要继续尝试后面的地址。 */
                if (当前毫秒() - 单项开始 > AG_HTTP_CONNECT_TIMEOUT_MS ||
                    当前毫秒() - 开始 > AG_HTTP_IO_TIMEOUT_MS) {
                    最后错误 = ETIMEDOUT;
                    break;
                }
                struct pollfd 就绪 = {
                    .fd = 描述符,
                    .events = POLLOUT,
                };
                int 轮询 = poll(&就绪, 1, AG_HTTP_POLL_TIMEOUT_MS);
                if (轮询 == 0) {
                    continue;
                }
                if (轮询 < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    最后错误 = errno;
                    break;
                }
                int 套接字错误 = 0;
                socklen_t 长度 = sizeof(套接字错误);
                if (getsockopt(描述符, SOL_SOCKET, SO_ERROR,
                               &套接字错误, &长度) != 0) {
                    最后错误 = errno;
                    break;
                }
                if (套接字错误 != 0) {
                    最后错误 = 套接字错误;
                    break;
                }
                成功 = true;
                break;
            }
            if (!成功) {
                char 地址文本[NI_MAXHOST] = "";
                if (getnameinfo(项->ai_addr, 项->ai_addrlen, 地址文本,
                                sizeof(地址文本), NULL, 0,
                                NI_NUMERICHOST) != 0) {
                    复制字符串(地址文本, "?", sizeof(地址文本));
                }
                fprintf(stderr,
                        "http connect %s:%s (%s) failed: %s\n",
                        地址->主机, 地址->端口, 地址文本,
                        strerror(最后错误));
                注销套接字(描述符);
                close(描述符);
                continue;
            }
        }
        fcntl(描述符, F_SETFL, 原标志 | O_NONBLOCK);
        连接->网络.fd = 描述符;
        连接->网络就绪 = true;
        freeaddrinfo(列表);
        return AG_OK;
    }
    }
    freeaddrinfo(列表);
    设置错误(错误, AG_ERR_IO, "connect failed: %s", strerror(最后错误));
    return AG_ERR_IO;
}

static bool 请求已取消(const ag_http_sink *接收器);

/* mbedTLS 默认的 net_send 在阻塞 socket 上最长会卡 30 秒，取消/TLS 握手
 * 失败时都无法及时返回。这里用非阻塞 socket + 250ms poll，并在每次
 * 轮询前检查取消标志。 */
static int TLS发送(void *用户, const unsigned char *数据, size_t 长度)
{
    http_conn *连接 = (http_conn *)用户;
    int64_t 开始 = 当前毫秒();
    for (;;) {
        if (!连接 || 请求已取消(连接->接收器) ||
            当前毫秒() - 开始 > AG_HTTP_IO_TIMEOUT_MS) {
            return MBEDTLS_ERR_NET_SEND_FAILED;
        }
        ssize_t 结果 = send(连接->网络.fd, 数据, 长度, MSG_NOSIGNAL);
        if (结果 >= 0) {
            return (int)结果;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            return MBEDTLS_ERR_NET_SEND_FAILED;
        }
        struct pollfd 就绪 = {.fd = 连接->网络.fd, .events = POLLOUT};
        if (poll(&就绪, 1, AG_HTTP_POLL_TIMEOUT_MS) < 0 && errno != EINTR) {
            return MBEDTLS_ERR_NET_SEND_FAILED;
        }
    }
}

static int TLS接收(void *用户, unsigned char *数据, size_t 长度)
{
    http_conn *连接 = (http_conn *)用户;
    int64_t 开始 = 当前毫秒();
    int64_t 限制 = 连接 && 连接->已握手
                       ? AG_HTTP_IDLE_TIMEOUT_MS : AG_HTTP_IO_TIMEOUT_MS;
    for (;;) {
        if (!连接 || 请求已取消(连接->接收器) ||
            当前毫秒() - 开始 > 限制) {
            return MBEDTLS_ERR_NET_RECV_FAILED;
        }
        ssize_t 结果 = recv(连接->网络.fd, 数据, 长度, MSG_DONTWAIT);
        if (结果 >= 0) {
            return (int)结果;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            return MBEDTLS_ERR_NET_RECV_FAILED;
        }
        struct pollfd 就绪 = {.fd = 连接->网络.fd, .events = POLLIN};
        if (poll(&就绪, 1, AG_HTTP_POLL_TIMEOUT_MS) < 0 && errno != EINTR) {
            return MBEDTLS_ERR_NET_RECV_FAILED;
        }
    }
}

static int TLS接收超时(void *用户, unsigned char *数据, size_t 长度,
                      uint32_t 超时毫秒)
{
    (void)超时毫秒;
    return TLS接收(用户, 数据, 长度);
}

static int 打开连接(http_conn *连接, const http_url *地址, const char *证书包,
                     const ag_http_sink *接收器, ag_error *错误)
{
    memset(连接, 0, sizeof(*连接));
    连接->最后活动 = 当前毫秒();
    连接->接收器 = 接收器;
    mbedtls_net_init(&连接->网络);
    mbedtls_ssl_init(&连接->SSL);
    mbedtls_ssl_config_init(&连接->配置);
    连接->TLS = 地址->TLS;

    int 结果码 = 连接主机(连接, 地址, 接收器, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    连接->最后活动 = 当前毫秒();

    struct timeval tv = {
        .tv_sec = AG_HTTP_IO_TIMEOUT_MS / 1000,
        .tv_usec = (AG_HTTP_IO_TIMEOUT_MS % 1000) * 1000,
    };
    setsockopt(连接->网络.fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(连接->网络.fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (!地址->TLS) {
        return AG_OK;
    }

    if (!准备证书(连接, 证书包, 错误)) {
        return AGENT_ERR_TLS;
    }
    if (!确保线程随机源(错误)) {
        return AGENT_ERR_TLS;
    }
    结果码 = mbedtls_ssl_config_defaults(&连接->配置, MBEDTLS_SSL_IS_CLIENT,
                                     MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT);
    if (结果码 != 0) {
        设置TLS错误(错误, AGENT_ERR_TLS, 结果码, "TLS config failed");
        return AGENT_ERR_TLS;
    }
    mbedtls_ssl_conf_min_tls_version(&连接->配置, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_authmode(&连接->配置, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&连接->配置,
                              (mbedtls_x509_crt *)连接->证书, NULL);
    mbedtls_ssl_conf_rng(&连接->配置, mbedtls_ctr_drbg_random,
                         &线程随机源.随机);
    mbedtls_ssl_conf_read_timeout(&连接->配置, AG_HTTP_POLL_TIMEOUT_MS);
    if (mbedtls_ssl_setup(&连接->SSL, &连接->配置) != 0) {
        设置错误(错误, AGENT_ERR_TLS, "TLS setup failed");
        return AGENT_ERR_TLS;
    }
    结果码 = mbedtls_ssl_set_hostname(&连接->SSL, 地址->主机);
    if (结果码 != 0) {
        设置TLS错误(错误, AGENT_ERR_TLS, 结果码, "TLS hostname failed");
        return AGENT_ERR_TLS;
    }
    mbedtls_ssl_set_bio(&连接->SSL, 连接, TLS发送,
                        TLS接收, TLS接收超时);
    连接->SSL就绪 = true;

    int64_t 握手开始 = 当前毫秒();
    while ((结果码 = mbedtls_ssl_handshake(&连接->SSL)) != 0) {
        if (请求已取消(接收器)) {
            设置错误(错误, AG_ERR_CANCELLED, "request cancelled");
            return AG_ERR_CANCELLED;
        }
        if (结果码 == MBEDTLS_ERR_SSL_WANT_READ ||
            结果码 == MBEDTLS_ERR_SSL_WANT_WRITE ||
            结果码 == MBEDTLS_ERR_SSL_TIMEOUT) {
            if (当前毫秒() - 握手开始 > AG_HTTP_IO_TIMEOUT_MS) {
                设置错误(错误, AGENT_ERR_TLS, "TLS handshake timed out");
                return AGENT_ERR_TLS;
            }
            continue;
        }
        设置TLS错误(错误, AGENT_ERR_TLS, 结果码, "TLS handshake failed");
        return AGENT_ERR_TLS;
    }
    uint32_t 校验结果 = mbedtls_ssl_get_verify_result(&连接->SSL);
    if (校验结果 != 0) {
        char 信息[256] = "";
        mbedtls_x509_crt_verify_info(信息, sizeof(信息), "", 校验结果);
        char *去空白结果 = 去空白(信息);
        设置错误(错误, AGENT_ERR_TLS, "certificate verification failed: %s", 去空白结果);
        return AGENT_ERR_TLS;
    }
    连接->最后活动 = 当前毫秒();
    连接->已握手 = true;
    return AG_OK;
}

static void 关闭连接(http_conn *连接)
{
    if (连接->网络就绪 && 连接->网络.fd >= 0) {
        注销套接字(连接->网络.fd);
    }
    if (连接->SSL就绪) {
        if (连接->已握手) {
            mbedtls_ssl_close_notify(&连接->SSL);
        }
        mbedtls_ssl_free(&连接->SSL);
    }
    if (连接->网络就绪) {
        mbedtls_net_free(&连接->网络);
    }
    mbedtls_ssl_config_free(&连接->配置);
    if (连接->自有证书) {
        mbedtls_x509_crt_free(&连接->本地证书);
        连接->自有证书 = false;
    }
}

static int 连接写入(http_conn *连接, const char *数据, size_t 长度,
                     const ag_http_sink *接收器, ag_error *错误)
{
    size_t 偏移 = 0;
    while (偏移 < 长度) {
        if (请求已取消(接收器)) {
            设置错误(错误, AG_ERR_CANCELLED, "request cancelled");
            return AG_ERR_CANCELLED;
        }
        /* 请求体写完后第一次读取不应把整个上传时间算成“响应空闲”。 */
        if (当前毫秒() - 连接->最后活动 > AG_HTTP_IDLE_TIMEOUT_MS) {
            设置错误(错误, AG_ERR_IO,
                     "request write idle timeout after %d seconds",
                     AG_HTTP_IDLE_TIMEOUT_MS / 1000);
            return AG_ERR_IO;
        }
        int 结果码;
        if (连接->TLS) {
            结果码 = mbedtls_ssl_write(&连接->SSL, (const unsigned char *)数据 + 偏移,
                                   长度 - 偏移);
            if (结果码 == MBEDTLS_ERR_SSL_TIMEOUT) {
                continue;
            }
        } else {
            结果码 = (int)send(连接->网络.fd, 数据 + 偏移, 长度 - 偏移, MSG_NOSIGNAL);
        }
        if (结果码 == MBEDTLS_ERR_SSL_WANT_READ || 结果码 == MBEDTLS_ERR_SSL_WANT_WRITE) {
            continue;
        }
        if (结果码 <= 0) {
            if (!连接->TLS && 结果码 < 0 &&
                (errno == EAGAIN || errno == EWOULDBLOCK)) {
                struct pollfd 就绪 = {.fd = 连接->网络.fd,
                                      .events = POLLOUT};
                if (poll(&就绪, 1, AG_HTTP_POLL_TIMEOUT_MS) < 0 &&
                    errno != EINTR) {
                    设置错误(错误, AG_ERR_IO, "send poll failed: %s",
                             strerror(errno));
                    return AG_ERR_IO;
                }
                continue;
            }
            if (!连接->TLS && 结果码 < 0 && errno == EINTR) {
                continue;
            }
            if (!连接->TLS) {
                设置错误(错误, AG_ERR_IO, "send failed: %s", strerror(errno));
            } else {
                设置TLS错误(错误, AG_ERR_IO, 结果码, "send failed");
            }
            return AG_ERR_IO;
        }
        偏移 += (size_t)结果码;
        连接->最后活动 = 当前毫秒();
    }
    return AG_OK;
}

static bool 请求已取消(const ag_http_sink *接收器)
{
    return 接收器 && 接收器->取消检查 &&
           接收器->取消检查(接收器->用户);
}

static int 连接读取(http_conn *连接, char *数据, size_t 长度,
                     const ag_http_sink *接收器, ag_error *错误)
{
    for (;;) {
        if (请求已取消(接收器)) {
            设置错误(错误, AG_ERR_CANCELLED, "request cancelled");
            return -1;
        }
        if (当前毫秒() - 连接->最后活动 > AG_HTTP_IDLE_TIMEOUT_MS) {
            设置错误(错误, AG_ERR_IO,
                     "response idle timeout after %d seconds",
                     AG_HTTP_IDLE_TIMEOUT_MS / 1000);
            return -1;
        }
        if (连接->TLS) {
            int 结果码 = mbedtls_ssl_read(&连接->SSL,
                                          (unsigned char *)数据, 长度);
            if (结果码 == MBEDTLS_ERR_SSL_WANT_READ ||
                结果码 == MBEDTLS_ERR_SSL_WANT_WRITE ||
                结果码 == MBEDTLS_ERR_SSL_TIMEOUT) {
                continue;
            }
            if (结果码 == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
                return 0;
            }
            if (结果码 < 0) {
                if (当前毫秒() - 连接->最后活动 >=
                        AG_HTTP_IDLE_TIMEOUT_MS) {
                    设置错误(错误, AG_ERR_IO,
                            "response idle timeout after %d seconds",
                            AG_HTTP_IDLE_TIMEOUT_MS / 1000);
                    return -1;
                }
                设置TLS错误(错误, AG_ERR_IO, 结果码, "receive failed");
                return -1;
            }
            连接->最后活动 = 当前毫秒();
            连接->已读字节 += (size_t)结果码;
            return 结果码;
        }
        struct pollfd 描述符 = {
            .fd = 连接->网络.fd,
            .events = POLLIN,
        };
        int 就绪 = poll(&描述符, 1, AG_HTTP_POLL_TIMEOUT_MS);
        if (就绪 == 0) {
            continue;
        }
        if (就绪 < 0) {
            if (errno == EINTR) {
                continue;
            }
            设置错误(错误, AG_ERR_IO, "poll failed: %s", strerror(errno));
            return -1;
        }
        int 结果码 = (int)recv(连接->网络.fd, 数据, 长度, MSG_DONTWAIT);
        if (结果码 < 0 && (errno == EINTR || errno == EAGAIN ||
                           errno == EWOULDBLOCK)) {
            continue;
        }
        if (结果码 < 0) {
            设置错误(错误, AG_ERR_IO, "receive failed: %s", strerror(errno));
            return -1;
        }
        连接->最后活动 = 当前毫秒();
        连接->已读字节 += (size_t)结果码;
        return 结果码;
    }
}

static bool 头包含令牌(const char *值, const char *令牌)
{
    size_t 令牌长度 = strlen(令牌);
    const char *指针 = 值;
    while (*指针) {
        while (*指针 == ',' || isspace((unsigned char)*指针)) {
            指针++;
        }
        const char *开始 = 指针;
        while (*指针 && *指针 != ',') {
            指针++;
        }
        const char *结束 = 指针;
        while (结束 > 开始 && isspace((unsigned char)结束[-1])) {
            结束--;
        }
        if ((size_t)(结束 - 开始) == 令牌长度 &&
            strncasecmp(开始, 令牌, 令牌长度) == 0) {
            return true;
        }
    }
    return false;
}

static void 初始化分块解码器(chunk_decoder *解码器, const ag_http_sink *接收器,
                               ag_error *错误)
{
    memset(解码器, 0, sizeof(*解码器));
    解码器->状态 = CHUNK_SIZE;
    初始化缓冲(&解码器->行);
    解码器->接收器 = 接收器;
    解码器->错误 = 错误;
}

static void 释放分块解码器(chunk_decoder *解码器)
{
    释放缓冲(&解码器->行);
}

static bool 发出响应体(chunk_decoder *解码器, const char *数据, size_t 长度)
{
    if (解码器->已停止 || 长度 == 0) {
        return !解码器->错误标志;
    }
    if (解码器->接收器 && 解码器->接收器->取消检查 &&
        解码器->接收器->取消检查(解码器->接收器->用户)) {
        设置错误(解码器->错误, AG_ERR_CANCELLED, "request cancelled");
        解码器->错误标志 = true;
        return false;
    }
    if (解码器->接收器 && 解码器->接收器->正文回调 &&
        !解码器->接收器->正文回调(解码器->接收器->用户, 数据, 长度)) {
        解码器->已停止 = true;
    }
    return true;
}

static bool 处理分块行(chunk_decoder *解码器, char *行)
{
    if (解码器->状态 == CHUNK_SIZE) {
        if (!isxdigit((unsigned char)行[0])) {
            设置错误(解码器->错误, AGENT_ERR_HTTP, "invalid chunk size");
            解码器->状态 = CHUNK_ERROR;
            return false;
        }
        char *结束 = NULL;
        errno = 0;
        unsigned long long 大小 = strtoull(行, &结束, 16);
        if (结束 == 行 || errno == ERANGE || 大小 > SIZE_MAX) {
            设置错误(解码器->错误, AGENT_ERR_HTTP, "invalid chunk size");
            解码器->状态 = CHUNK_ERROR;
            return false;
        }
        while (*结束 && isspace((unsigned char)*结束)) {
            结束++;
        }
        if (*结束 && *结束 != ';') {
            设置错误(解码器->错误, AGENT_ERR_HTTP, "invalid chunk size");
            解码器->状态 = CHUNK_ERROR;
            return false;
        }
        解码器->剩余 = (size_t)大小;
        if (解码器->剩余 == 0) {
            解码器->状态 = CHUNK_TRAILERS;
        } else {
            解码器->状态 = CHUNK_DATA;
        }
        return true;
    }
    if (解码器->状态 == CHUNK_TRAILERS) {
        if (行[0] == '\0') {
            解码器->状态 = CHUNK_DONE;
        }
        return true;
    }
    return true;
}

static bool 输入分块数据(chunk_decoder *解码器, const char *数据, size_t 长度)
{
    size_t 索引 = 0;
    while (索引 < 长度) {
        if (解码器->状态 == CHUNK_ERROR || 解码器->错误标志) {
            return false;
        }
        if (解码器->已停止) {
            return true;
        }
        switch (解码器->状态) {
        case CHUNK_DATA: {
            size_t 使用量 = AG_MIN(长度 - 索引, 解码器->剩余);
            if (!发出响应体(解码器, 数据 + 索引, 使用量)) {
                return false;
            }
            索引 += 使用量;
            解码器->剩余 -= 使用量;
            if (解码器->剩余 == 0) {
                解码器->状态 = CHUNK_DATA_CRLF;
            }
            break;
        }
        case CHUNK_DATA_CRLF:
            if (数据[索引] == '\r') {
                索引++;
                解码器->状态 = CHUNK_DATA_LF;
            } else if (数据[索引] == '\n') {
                索引++;
                解码器->状态 = CHUNK_SIZE;
            } else {
                设置错误(解码器->错误, AGENT_ERR_HTTP, "malformed chunk terminator");
                解码器->状态 = CHUNK_ERROR;
                return false;
            }
            break;
        case CHUNK_DATA_LF:
            if (数据[索引] != '\n') {
                设置错误(解码器->错误, AGENT_ERR_HTTP, "malformed chunk terminator");
                解码器->状态 = CHUNK_ERROR;
                return false;
            }
            索引++;
            解码器->状态 = CHUNK_SIZE;
            break;
        case CHUNK_SIZE:
        case CHUNK_TRAILERS: {
            const char *换行位置 = memchr(数据 + 索引, '\n', 长度 - 索引);
            size_t 取用 = 换行位置 ? (size_t)(换行位置 - (数据 + 索引)) : 长度 - 索引;
            if (解码器->行.长度 + 取用 > 4096) {
                设置错误(解码器->错误, AGENT_ERR_HTTP, "chunk line too long");
                解码器->状态 = CHUNK_ERROR;
                return false;
            }
            if (取用 && !缓冲追加(&解码器->行, 数据 + 索引, 取用)) {
                设置错误(解码器->错误, AG_ERR_NOMEM, "out of memory");
                解码器->状态 = CHUNK_ERROR;
                return false;
            }
            索引 += 取用;
            if (!换行位置) {
                return true;
            }
            索引++; /* consume '\n' */
            size_t 行长 = 解码器->行.长度;
            if (行长 && 解码器->行.数据[行长 - 1] == '\r') {
                行长--;
            }
            char *行 = 复制文本长度(解码器->行.数据 ? 解码器->行.数据 : "", 行长);
            if (!行) {
                设置错误(解码器->错误, AG_ERR_NOMEM, "out of memory");
                解码器->状态 = CHUNK_ERROR;
                return false;
            }
            bool 成功 = 处理分块行(解码器, 行);
            free(行);
            重置缓冲(&解码器->行);
            if (!成功) {
                return false;
            }
            break;
        }
        case CHUNK_DONE:
            return true;
        case CHUNK_ERROR:
            return false;
        }
    }
    return true;
}

static int 读取响应(http_conn *连接, const ag_http_sink *接收器, ag_error *错误,
                         int *状态输出)
{
    ag_buf 头缓冲;
    初始化缓冲(&头缓冲);
    int 状态 = 0;
    size_t 头结束 = 0;
    int 结果 = AG_OK;
    bool 分块编码 = false;
    bool 有内容长度 = false;
    bool 头错误 = false;
    long long 内容长度 = -1;
    /* 头错误/3xx 也会走统一出口；解码器必须在任何 goto 之前初始化。 */
    chunk_decoder 解码器;
    初始化分块解码器(&解码器, 接收器, 错误);
    if (状态输出) {
        *状态输出 = 0;
    }

    for (int 信息响应次数 = 0;; 信息响应次数++) {
        头结束 = 0;
        分块编码 = false;
        有内容长度 = false;
        头错误 = false;
        内容长度 = -1;
        while (头结束 == 0) {
            /* 1xx 之后缓冲区里可能已经带着最终响应，先查再读，避免
             * 把同一 TCP 段里的字节丢掉。 */
            const char *结束 = 查找内存(头缓冲.数据, 头缓冲.长度,
                                        "\r\n\r\n", 4);
            size_t 分隔长度 = 4;
            if (!结束) {
                结束 = 查找内存(头缓冲.数据, 头缓冲.长度, "\n\n", 2);
                分隔长度 = 2;
            }
            if (结束) {
                头结束 = (size_t)(结束 - 头缓冲.数据);
                /* 把正文移到头部之后，缓冲区变成 [header][body]。 */
                size_t 正文偏移 = 头结束 + 分隔长度;
                if (正文偏移 < 头缓冲.长度) {
                    memmove(头缓冲.数据 + 头结束,
                            头缓冲.数据 + 正文偏移,
                            头缓冲.长度 - 正文偏移);
                    头缓冲.长度 = 头结束 + (头缓冲.长度 - 正文偏移);
                    头缓冲.数据[头缓冲.长度] = '\0';
                } else {
                    头缓冲.长度 = 头结束;
                    头缓冲.数据[头缓冲.长度] = '\0';
                }
                break;
            }
            if (接收器 && 接收器->取消检查 &&
                接收器->取消检查(接收器->用户)) {
                设置错误(错误, AG_ERR_CANCELLED, "request cancelled");
                释放缓冲(&头缓冲);
                return AG_ERR_CANCELLED;
            }
            if (头缓冲.长度 > AG_HTTP_MAX_HEADER) {
                设置错误(错误, AGENT_ERR_HTTP,
                        "response headers too large");
                释放缓冲(&头缓冲);
                return AGENT_ERR_HTTP;
            }
            char 块[8192];
            int 数量 = 连接读取(连接, 块, sizeof(块), 接收器, 错误);
            if (数量 < 0) {
                释放缓冲(&头缓冲);
                return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
            }
            if (数量 == 0) {
                /* 连接级 EOF 属于可重试的网络错误；非 2xx 状态仍由
                 * AGENT_ERR_HTTP 表示。 */
                设置错误(错误, AG_ERR_IO,
                        "connection closed before response headers");
                释放缓冲(&头缓冲);
                return AG_ERR_IO;
            }
            if (!缓冲追加(&头缓冲, 块, (size_t)数量)) {
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                释放缓冲(&头缓冲);
                return AG_ERR_NOMEM;
            }
        }

        char *头副本 = 复制文本长度(头缓冲.数据, 头结束);
        if (!头副本) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            释放缓冲(&头缓冲);
            return AG_ERR_NOMEM;
        }
        char *保存指针 = NULL;
        char *行 = strtok_r(头副本, "\n", &保存指针);
        if (行) {
            while (*行 == '\r' || isspace((unsigned char)*行)) {
                行++;
            }
            if (strncmp(行, "HTTP/", 5) != 0) {
                设置错误(错误, AGENT_ERR_HTTP, "invalid HTTP status line");
                free(头副本);
                释放缓冲(&头缓冲);
                return AGENT_ERR_HTTP;
            }
            char *空格位置 = strchr(行, ' ');
            if (!空格位置) {
                设置错误(错误, AGENT_ERR_HTTP, "invalid HTTP status line");
                free(头副本);
                释放缓冲(&头缓冲);
                return AGENT_ERR_HTTP;
            }
            状态 = atoi(空格位置 + 1);
            if (状态 < 100 || 状态 > 999) {
                设置错误(错误, AGENT_ERR_HTTP, "invalid HTTP status code");
                free(头副本);
                释放缓冲(&头缓冲);
                return AGENT_ERR_HTTP;
            }
        }

        while ((行 = strtok_r(NULL, "\n", &保存指针)) != NULL) {
            while (*行 == '\r') {
                行++;
            }
            char *冒号位置 = strchr(行, ':');
            if (!冒号位置) {
                continue;
            }
            *冒号位置 = '\0';
            char *名称 = 去空白(行);
            char *值 = 去空白(冒号位置 + 1);
            if (接收器 && 接收器->头回调) {
                接收器->头回调(接收器->用户, 名称, 值);
            }
            if (strcasecmp(名称, "Transfer-Encoding") == 0 &&
                头包含令牌(值, "chunked")) {
                分块编码 = true;
                /* chunked 优先，忽略冲突的 Content-Length。 */
                内容长度 = -1;
                有内容长度 = false;
            } else if (!分块编码 &&
                       strcasecmp(名称, "Content-Length") == 0) {
                char *结束 = NULL;
                errno = 0;
                long long 数量 = strtoll(值, &结束, 10);
                while (结束 && *结束 && isspace((unsigned char)*结束)) {
                    结束++;
                }
                if (有内容长度 || 结束 == 值 || !结束 || *结束 != '\0' ||
                    errno == ERANGE || 数量 < 0) {
                    头错误 = true;
                } else {
                    内容长度 = 数量;
                    有内容长度 = true;
                }
            }
        }
        free(头副本);
        if (头错误) {
            设置错误(错误, AGENT_ERR_HTTP,
                     "invalid or duplicate Content-Length header");
            结果 = AGENT_ERR_HTTP;
            goto 已完成;
        }
        if (状态 >= 300 && 状态 < 400) {
            /* 不跟随重定向；把 3xx 明确报给调用方，避免把登录页当正文。
             * 仍触发状态回调，让 pkg 这类调用方可以读取 Location 自行跟随。 */
            if (状态输出) {
                *状态输出 = 状态;
            }
            if (接收器 && 接收器->状态回调) {
                接收器->状态回调(接收器->用户, 状态);
            }
            设置错误(错误, AGENT_ERR_HTTP,
                     "HTTP %d redirect is not supported", 状态);
            结果 = AGENT_ERR_HTTP;
            goto 已完成;
        }

        if (状态 < 100 || 状态 >= 200) {
            break;
        }
        if (信息响应次数 >= 8) {
            设置错误(错误, AGENT_ERR_HTTP,
                    "too many informational responses");
            释放缓冲(&头缓冲);
            return AGENT_ERR_HTTP;
        }
        /* 丢掉 1xx 头，保留它后面的最终响应字节。 */
        size_t 保留 = 头缓冲.长度 - 头结束;
        if (保留) {
            memmove(头缓冲.数据, 头缓冲.数据 + 头结束, 保留);
        }
        头缓冲.长度 = 保留;
        头缓冲.数据[保留] = '\0';
    }

    if (状态输出) {
        *状态输出 = 状态;
    }
    if (接收器 && 接收器->状态回调) {
        接收器->状态回调(接收器->用户, 状态);
    }

    size_t 正文位置 = 头结束;
    long long 剩余 = 内容长度;
    if (正文位置 < 头缓冲.长度) {
        size_t 可用长度 = 头缓冲.长度 - 正文位置;
        if (分块编码) {
            if (!输入分块数据(&解码器, 头缓冲.数据 + 正文位置, 可用长度)) {
                结果 = 解码器.错误 ? (错误 && 错误->代码 ? 错误->代码 : AGENT_ERR_HTTP) : AG_OK;
                goto 已完成;
            }
        } else if (剩余 < 0 || (long long)可用长度 <= 剩余) {
            if (!发出响应体(&解码器, 头缓冲.数据 + 正文位置, 可用长度)) {
                结果 = 解码器.错误 ? (错误 && 错误->代码 ? 错误->代码 : AGENT_ERR_HTTP) : AG_OK;
                goto 已完成;
            }
            if (剩余 >= 0) {
                剩余 -= (long long)可用长度;
            }
        } else {
            if (!发出响应体(&解码器, 头缓冲.数据 + 正文位置, (size_t)剩余)) {
                结果 = 解码器.错误 ? (错误 && 错误->代码 ? 错误->代码 : AGENT_ERR_HTTP) : AG_OK;
                goto 已完成;
            }
            剩余 = 0;
        }
    }
    if (解码器.已停止) {
        goto 已完成;
    }

    if (剩余 == 0 || (分块编码 && 解码器.状态 == CHUNK_DONE)) {
        goto 已完成;
    }

    for (;;) {
        if (接收器 && 接收器->取消检查 && 接收器->取消检查(接收器->用户)) {
            设置错误(错误, AG_ERR_CANCELLED, "request cancelled");
            结果 = AG_ERR_CANCELLED;
            goto 已完成;
        }
        char 块[8192];
        int 数量 = 连接读取(连接, 块, sizeof(块), 接收器, 错误);
        if (数量 < 0) {
            结果 = 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
            goto 已完成;
        }
        if (数量 == 0) {
            if (分块编码 && 解码器.状态 != CHUNK_DONE) {
                设置错误(错误, AG_ERR_IO, "truncated chunked response");
                结果 = AG_ERR_IO;
            } else if (!分块编码 && 剩余 > 0) {
                设置错误(错误, AG_ERR_IO, "truncated response body");
                结果 = AG_ERR_IO;
            }
            goto 已完成;
        }
        if (分块编码) {
            if (!输入分块数据(&解码器, 块, (size_t)数量)) {
                结果 = 解码器.错误 ? (错误 && 错误->代码 ? 错误->代码 : AGENT_ERR_HTTP) : AG_OK;
                goto 已完成;
            }
        } else {
            size_t 使用量 = (size_t)数量;
            if (剩余 >= 0) {
                使用量 = AG_MIN((size_t)剩余, 使用量);
            }
            if (!发出响应体(&解码器, 块, 使用量)) {
                结果 = 解码器.错误 ? (错误 && 错误->代码 ? 错误->代码 : AGENT_ERR_HTTP) : AG_OK;
                goto 已完成;
            }
            if (剩余 >= 0) {
                剩余 -= (long long)使用量;
            }
        }
        if (解码器.已停止 || (分块编码 && 解码器.状态 == CHUNK_DONE) || 剩余 == 0) {
            goto 已完成;
        }
    }

已完成:
    释放分块解码器(&解码器);
    释放缓冲(&头缓冲);
    return 结果;
}

static bool 幂等方法(const char *方法)
{
    return 方法 &&
           (strcasecmp(方法, "GET") == 0 ||
            strcasecmp(方法, "HEAD") == 0 ||
            strcasecmp(方法, "OPTIONS") == 0);
}

/* 只重试幂等且已完整发送/未发送的请求；证书校验失败不重试。 */
static bool 可重试请求(const ag_http_request *请求, int 结果码)
{
    return 请求 && 请求->正文长度 == 0 && 结果码 == AG_ERR_IO &&
           幂等方法(请求->方法);
}

int 执行HTTP请求(const ag_http_request *请求, const ag_http_sink *接收器,
                    const char *证书包, ag_error *错误)
{
    清空错误(错误);
    if (!请求 || !请求->地址 || !请求->方法 ||
        strpbrk(请求->方法, "\r\n") != NULL) {
        设置错误(错误, AG_ERR_INVALID, "invalid HTTP request");
        return AG_ERR_INVALID;
    }
    http_url 地址;
    if (!解析URL(请求->地址, &地址, 错误)) {
        return 错误 ? 错误->代码 : AG_ERR_INVALID;
    }
    bool 本地明文 = strcmp(地址.主机, "localhost") == 0 ||
                    strcmp(地址.主机, "127.0.0.1") == 0 ||
                    strcmp(地址.主机, "::1") == 0 ||
                    strcmp(地址.主机, "10.0.2.2") == 0;
    if (!地址.TLS && !本地明文) {
        设置错误(错误, AG_ERR_INVALID,
                     "plain HTTP is only allowed for localhost and 10.0.2.2");
        return AG_ERR_INVALID;
    }

    int 尝试 = 0;
重试:;
    http_conn 连接;
    int 结果码 = 打开连接(&连接, &地址, 证书包, 接收器, 错误);
    if (结果码 != AG_OK) {
        关闭连接(&连接);
        if (可重试请求(请求, 结果码) && 尝试 < 2 &&
            !请求已取消(接收器)) {
            尝试++;
            清空错误(错误);
            usleep(300000U * (useconds_t)尝试);
            goto 重试;
        }
        return 结果码;
    }

    bool 默认端口 = (地址.TLS && strcmp(地址.端口, "443") == 0) ||
                    (!地址.TLS && strcmp(地址.端口, "80") == 0);
    bool 主机是IPv6 = strchr(地址.主机, ':') != NULL;
    char 主机头[sizeof(地址.主机) + 3];
    int 主机头长度 = snprintf(主机头, sizeof(主机头), "%s%s%s",
                              主机是IPv6 ? "[" : "", 地址.主机,
                              主机是IPv6 ? "]" : "");
    if (主机头长度 < 0 || (size_t)主机头长度 >= sizeof(主机头)) {
        设置错误(错误, AG_ERR_INVALID, "invalid HTTP host");
        return AG_ERR_INVALID;
    }
    ag_buf 请求缓冲;
    初始化缓冲(&请求缓冲);
    bool 自带UA = false;
    for (size_t 索引 = 0; 索引 < 请求->头数量; 索引++) {
        const char *名称 = 请求->头名称 ? 请求->头名称[索引] : NULL;
        if (!名称 || strlen(名称) != strlen("User-Agent")) {
            continue;
        }
        bool 相同 = true;
        for (size_t 字符 = 0; 字符 < strlen("User-Agent"); 字符++) {
            if (tolower((unsigned char)名称[字符]) !=
                tolower((unsigned char)"User-Agent"[字符])) {
                相同 = false;
                break;
            }
        }
        if (相同) {
            自带UA = true;
            break;
        }
    }
    if (!缓冲追加格式(&请求缓冲, "%s %s HTTP/1.1\r\n", 请求->方法, 地址.路径) ||
        !缓冲追加格式(&请求缓冲, "Host: %s%s%s\r\n", 主机头,
                       默认端口 ? "" : ":", 默认端口 ? "" : 地址.端口) ||
        (!自带UA &&
         !缓冲追加格式(&请求缓冲, "User-Agent: %s\r\n",
                       AG_HTTP_USER_AGENT)) ||
        !缓冲追加格式(&请求缓冲, "Connection: close\r\n")) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        释放缓冲(&请求缓冲);
        关闭连接(&连接);
        return AG_ERR_NOMEM;
    }
    for (size_t 索引 = 0; 索引 < 请求->头数量; 索引++) {
        const char *名称 = 请求->头名称 ? 请求->头名称[索引] : NULL;
        const char *值 = 请求->头值 ? 请求->头值[索引] : NULL;
        if (!名称 || !值) {
            continue;
        }
        size_t 名称长度 = strlen(名称);
        size_t 值长度 = strlen(值);
        if (名称长度 == 0 || 名称长度 > 128 ||
            memchr(名称, '\r', 名称长度) || memchr(名称, '\n', 名称长度) ||
            memchr(值, '\r', 值长度) || memchr(值, '\n', 值长度)) {
            设置错误(错误, AG_ERR_INVALID, "unsafe HTTP header");
            释放缓冲(&请求缓冲);
            关闭连接(&连接);
            return AG_ERR_INVALID;
        }
        for (size_t 字符 = 0; 字符 < 名称长度; 字符++) {
            unsigned char 当前 = (unsigned char)名称[字符];
            if (!(isalnum(当前) || strchr("!#$%&'*+-.^_`|~", 当前))) {
                设置错误(错误, AG_ERR_INVALID, "invalid HTTP header name");
                释放缓冲(&请求缓冲);
                关闭连接(&连接);
                return AG_ERR_INVALID;
            }
        }
        /* 调用方的头（尤其 MCP 工作区配置）不能覆盖 framing/hop-by-hop
         * 头，否则可以构造 Content-Length + Transfer-Encoding 歧义请求。 */
        static const char *const 禁用头[] = {
            "host", "content-length", "transfer-encoding", "connection",
            "upgrade", "te", "trailer", "expect", "proxy-connection",
        };
        bool 禁用 = false;
        for (size_t 屏障 = 0;
             屏障 < sizeof(禁用头) / sizeof(禁用头[0]); 屏障++) {
            if (strcasecmp(名称, 禁用头[屏障]) == 0) {
                禁用 = true;
                break;
            }
        }
        if (禁用 || strncasecmp(名称, "proxy-", 6) == 0) {
            设置错误(错误, AG_ERR_INVALID, "reserved HTTP header: %s", 名称);
            释放缓冲(&请求缓冲);
            关闭连接(&连接);
            return AG_ERR_INVALID;
        }
        if (!缓冲追加格式(&请求缓冲, "%s: %s\r\n", 名称, 值)) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            释放缓冲(&请求缓冲);
            关闭连接(&连接);
            return AG_ERR_NOMEM;
        }
    }
    if (请求->正文 && 请求->正文长度) {
        if (!缓冲追加格式(&请求缓冲, "Content-Length: %zu\r\n", 请求->正文长度) ||
            !缓冲追加字符串(&请求缓冲, "\r\n") ||
            !缓冲追加(&请求缓冲, 请求->正文, 请求->正文长度)) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            释放缓冲(&请求缓冲);
            关闭连接(&连接);
            return AG_ERR_NOMEM;
        }
    } else if (!缓冲追加字符串(&请求缓冲, "\r\n")) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        释放缓冲(&请求缓冲);
        关闭连接(&连接);
        return AG_ERR_NOMEM;
    }

    结果码 = 连接写入(&连接, 请求缓冲.数据, 请求缓冲.长度, 接收器, 错误);
    释放缓冲(&请求缓冲);
    if (结果码 != AG_OK) {
        关闭连接(&连接);
        if (可重试请求(请求, 结果码) && 尝试 < 2 &&
            !请求已取消(接收器)) {
            尝试++;
            清空错误(错误);
            usleep(300000U * (useconds_t)尝试);
            goto 重试;
        }
        return 结果码;
    }
    if (接收器 && 接收器->发送完成回调) {
        接收器->发送完成回调(接收器->用户);
    }

    int 状态 = 0;
    结果码 = 读取响应(&连接, 接收器, 错误, &状态);
    if (结果码 != AG_OK && 连接.已读字节 == 0 && 请求->正文长度 == 0 &&
        幂等方法(请求->方法) &&
        尝试 < 2 && !请求已取消(接收器) &&
        (结果码 == AGENT_ERR_TLS || 结果码 == AG_ERR_IO)) {
        关闭连接(&连接);
        尝试++;
        清空错误(错误);
        usleep(300000U * (useconds_t)尝试);
        goto 重试;
    }
    关闭连接(&连接);
    return 结果码;
}
