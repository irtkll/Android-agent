#ifndef AGENT_HTTP_H
#define AGENT_HTTP_H

#include "agent/error.h"
#include "插件宿主/error.h"

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ag_http_request {
    const char *方法;
    const char *地址;
    const char *const *头名称;
    const char *const *头值;
    size_t 头数量;
    const char *正文;
    size_t 正文长度;
} ag_http_request;

typedef struct ag_http_sink {
    void *用户;
    /* Called once after response headers have been parsed. */
    void (*状态回调)(void *用户, int 状态);
    /* Body chunks are decoded (chunked transfer encoding is removed). */
    bool (*正文回调)(void *用户, const char *数据, size_t 长度);
    /* Called once after the request body has been written to the socket.
     * Providers use this to measure first-token latency without counting
     * DNS/TLS/upload time. */
    void (*发送完成回调)(void *用户);
    bool (*取消检查)(void *用户);
    /* Called for every response header after parsing. 名称/值 只在回调期间
     * 有效，回调返回后立即失效；需要保留必须自行复制。 */
    void (*头回调)(void *用户, const char *名称, const char *值);
} ag_http_sink;

/* Performs a blocking HTTP/1.1 request. TLS is mandatory for https URLs and
 * certificates are verified against the system trust store unless ca_bundle
 * points at a PEM bundle or directory.
 *
 * 状态回调对 1xx 以外的每个响应触发；3xx 直接返回 AGENT_ERR_HTTP（不跟随
 * 重定向），4xx/5xx 仍返回 AG_OK，调用方需自行检查状态。正文回调的数据
 * 只在回调期间有效。 */
int 执行HTTP请求(const ag_http_request *请求, const ag_http_sink *接收器,
                    const char *证书包, ag_error *错误);

/* Aborts the active HTTP sockets, if any. Safe to call from another thread;
 * used by the UI stop action to wake blocking connect/read/write calls. */
void 中断HTTP请求(void);

/* Aborts only the HTTP socket owned by 线程. 会话取消必须用这个版本，
 * 否则并发会话会被一起打断。 */
void 中断HTTP请求线程(pthread_t 线程);

#ifdef __cplusplus
}
#endif

#endif
