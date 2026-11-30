#include "agent/host_api.h"
#include "agent/plugin.h"
#include "插件宿主/plugin_metadata.h"

#include <stdio.h>
#include <string.h>

static void 观察回调(void *用户, const ag_trace_event *事件)
{
    (void)用户;
    if (!事件) {
        return;
    }
    if (事件->路径 && strcmp(事件->路径, "trace-producer-event") == 0) {
        printf("trace-observer-producer\n");
        fflush(stdout);
    }
    if (事件->路径 && strstr(事件->路径, "trace_producer_plugin.so")) {
        printf("trace-observer-host\n");
        fflush(stdout);
    }
    /* 跨 runner 的 trace 由宿主转发；进程标识非零即证明宿主转发链路生效。 */
    if (事件->进程标识 > 0 || 事件->子进程标识 > 0) {
        printf("trace-observer-host\n");
        fflush(stdout);
    }
}

static int 观察应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    (void)配置JSON;
    return 添加上下文观察器(上下文, "test.trace.observer", 观察回调, NULL,
                              错误);
}

static const ag_plugin_v2 观察插件 = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "test.trace.observer",
    .名称 = "Trace observer test plugin",
    .版本 = "1.0.0",
    .描述 = "Observes trace events for process trace tests.",
    .订阅跟踪 = true,
    .应用 = 观察应用,
};

const ag_plugin_v2 *ag_plugin_descriptor(void)
{
    return &观察插件;
}

AG_PLUGIN_METADATA("test.trace.observer")
