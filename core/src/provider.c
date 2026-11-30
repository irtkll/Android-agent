#include "agent/provider.h"

#include "插件宿主/util.h"

#include <stdlib.h>

void 销毁提供者(ag_provider *提供者)
{
    if (!提供者) {
        return;
    }
    if (提供者->销毁) {
        提供者->销毁(提供者->状态);
    }
    free(提供者);
}

void 设置提供者配置(ag_provider *提供者, const ag_config *配置)
{
    if (提供者 && 提供者->设置配置) {
        提供者->设置配置(提供者->状态, 配置);
    }
}

int 执行提供者请求(ag_provider *提供者, const ag_message_list *消息列表,
                   const ag_tool_spec *工具列表, size_t 工具数量,
                   const ag_stream_sink *接收器, ag_message **助手,
                   ag_error *错误)
{
    if (!提供者 || 提供者->ABI版本 != AG_PROVIDER_ABI_VERSION ||
        !提供者->完成) {
        设置错误(错误, AG_ERR_INVALID, "invalid provider");
        return AG_ERR_INVALID;
    }
    return 提供者->完成(提供者->状态, 消息列表, 工具列表, 工具数量,
                        接收器, 助手, 错误);
}
