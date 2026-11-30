#include "agent/plugin.h"

/* 只用于验证“缺少 ELF 元数据必须被拒绝”；不要加 AG_PLUGIN_METADATA。 */

static int 应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    (void)上下文;
    (void)配置JSON;
    (void)错误;
    return AG_OK;
}

static const ag_plugin_v2 插件 = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "test.no_metadata",
    .名称 = "No metadata fixture",
    .版本 = "1.0.0",
    .描述 = "Plugin without ELF metadata.",
    .应用 = 应用,
};

const ag_plugin_v2 *ag_plugin_descriptor(void)
{
    return &插件;
}
