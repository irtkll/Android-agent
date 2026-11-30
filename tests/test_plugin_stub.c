/* 纯库测试不加载插件，但会链接 agent_plugin_client 以获得 SDK 辅助符号。
 * process_client 需要一个描述符符号；这里提供最小桩，避免把测试变成
 * 进程内插件宿主。测试不会调用 插件客户端_运行。 */
#include "agent/plugin.h"
#include "插件宿主/plugin_metadata.h"

static const ag_plugin_v2 测试桩插件 = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "test.stub",
    .名称 = "Test stub",
    .版本 = "1.0.0",
    .描述 = "unit-test symbol stub",
};

const ag_plugin_v2 *ag_plugin_descriptor(void)
{
    return &测试桩插件;
}

AG_PLUGIN_METADATA("test.stub")
