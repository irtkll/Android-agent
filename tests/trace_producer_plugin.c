#include "agent/plugin.h"
#include "插件宿主/plugin_metadata.h"
#include "插件宿主/trace.h"

#include <pthread.h>
#include <time.h>

/* 宿主在 apply 回调里不接受任何宿主方法（包括 trace），此时产生的
 * 事件会被拒绝。先在 apply 里启动一个轻量线程，等宿主提交启用、
 * 观察者订阅生效后再发事件。 */
static void *延迟生产(void *参数)
{
    (void)参数;
    struct timespec 延迟 = {.tv_sec = 0, .tv_nsec = 100000000L};
    nanosleep(&延迟, NULL);
    ag_trace_event 事件 = {
        .类型 = AG_TRACE_FILE_WRITE,
        .路径 = "trace-producer-event",
        .成功 = true,
        .说明 = "test",
    };
    for (int 次数 = 0; 次数 < 200; 次数++) {
        记录跟踪(&事件);
        struct timespec 间隔 = {.tv_sec = 0, .tv_nsec = 1000000L};
        nanosleep(&间隔, NULL);
    }
    return NULL;
}

static int 生产应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    (void)上下文;
    (void)配置JSON;
    pthread_t 线程;
    if (pthread_create(&线程, NULL, 延迟生产, NULL) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot start trace producer thread");
        return AG_ERR_IO;
    }
    pthread_detach(线程);
    return AG_OK;
}

static const ag_plugin_v2 生产插件 = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "test.trace.producer",
    .名称 = "Trace producer test plugin",
    .版本 = "1.0.0",
    .描述 = "Emits trace events for process trace tests.",
    .应用 = 生产应用,
};

const ag_plugin_v2 *ag_plugin_descriptor(void)
{
    return &生产插件;
}

AG_PLUGIN_METADATA("test.trace.producer")
