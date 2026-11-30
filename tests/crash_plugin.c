#include "agent/kernel.h"
#include "domain.h"
#include "插件宿主/plugin_metadata.h"

#include <stdlib.h>

static const ag_tool_spec 崩溃工具表[] = {
    {
        .名称 = "crash_now",
        .描述 = "Crash the plugin runner for isolation testing.",
        .参数JSON = "{\"type\":\"object\",\"properties\":{}}",
        .只读 = true,
        .需要授权 = false,
    },
};

static int 崩溃执行(void *用户, const char *参数JSON, ag_tool_output *输出,
                    const ag_tool_exec *执行, ag_error *错误)
{
    (void)用户;
    (void)参数JSON;
    (void)输出;
    (void)执行;
    (void)错误;
    abort();
}

static int 崩溃插件应用(ag_context 上下文, const char *配置JSON,
                        ag_error *错误)
{
    (void)配置JSON;
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    int 结果码 = 添加上下文工具(域, &崩溃工具表[0], 崩溃执行, NULL, 错误);
    释放代理域(域);
    return 结果码;
}

const ag_plugin_v2 ag_plugin_crash = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "test.crash",
    .名称 = "Crash test",
    .版本 = "1.0.0",
    .描述 = "Process isolation crash test plugin.",
    .依赖 = 代理域依赖,
    .应用 = 崩溃插件应用,
};

const ag_plugin_v2 *ag_plugin_descriptor(void)
{
    return &ag_plugin_crash;
}

AG_PLUGIN_METADATA_FULL("test.crash", "", "", "",
                        "agent.domain\nagent.config", "", "", "")
