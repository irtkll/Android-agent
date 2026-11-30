#include "agent/host_api.h"
#include "agent/plugin.h"
#include "插件宿主/plugin_metadata.h"

#include <stdio.h>

/* 示例插件不订阅宿主事件；需要周期任务时使用插件自己的线程，
 * 并在清理器里回收。 */

static void 清理(void *用户)
{
    (void)用户;
    printf("[hello] cleanup\n");
    fflush(stdout);
}

static int 应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    (void)配置JSON;
    printf("[hello] applied\n");
    fflush(stdout);
    return 添加上下文清理(上下文, 清理, NULL, 错误);
}

static const ag_plugin_v2 插件 = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "kernel.hello",
    .名称 = "Kernel hello",
    .版本 = "1.0.0",
    .描述 = "Example plugin for the generic plugin host.",
    .应用 = 应用,
};

const ag_plugin_v2 *ag_plugin_descriptor(void)
{
    return &插件;
}

AG_PLUGIN_METADATA("kernel.hello")
