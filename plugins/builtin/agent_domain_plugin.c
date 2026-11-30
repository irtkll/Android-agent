#include "agent/kernel.h"
#include "domain.h"

static const ag_agent_domain_binding 代理域绑定 = {
    .操作 = &代理域操作,
    .状态 = NULL,
};

static int 代理域插件应用(ag_context 上下文, const char *配置JSON,
                          ag_error *错误)
{
    (void)配置JSON;
    int 结果码 = 注册代理域(上下文, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    return 添加上下文接口(上下文, 代理域接口标识, &代理域绑定, 错误);
}

const ag_plugin_v2 ag_plugin_agent_domain = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "agent.domain",
    .名称 = "Agent domain",
    .版本 = "1.0.0",
    .描述 = "Typed registries and lifecycle checks for Agent capabilities.",
    .依赖 = 代理配置依赖,
    .应用 = 代理域插件应用,
};
