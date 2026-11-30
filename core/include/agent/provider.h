#ifndef AGENT_PROVIDER_H
#define AGENT_PROVIDER_H

#include "agent/config.h"
#include "agent/domain_type.h"
#include "插件宿主/error.h"
#include "agent/plugin.h"
#include "agent/message.h"
#include "agent/tools.h"
#include "agent/usage.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AG_PROVIDER_ABI_VERSION 5u

typedef struct ag_stream_sink {
    void *用户;
    void (*文本回调)(void *用户, const char *文本);
    void (*推理回调)(void *用户, const char *文本);
    void (*工具开始回调)(void *用户, size_t 序号, const char *标识,
                          const char *名称);
    void (*工具参数回调)(void *用户, size_t 序号, const char *片段);
    void (*用量回调)(void *用户, const ag_usage *用量);
    bool (*取消检查)(void *用户);
} ag_stream_sink;

typedef struct ag_provider {
    uint32_t ABI版本;
    void *状态;
    int (*完成)(void *状态, const ag_message_list *消息列表,
                    const ag_tool_spec *工具列表, size_t 工具数量,
                    const ag_stream_sink *接收器, ag_message **助手,
                    ag_error *错误);
    void (*销毁)(void *状态);
    /* 配置是不可变快照；发布新快照后由 Agent 循环刷新。 */
    void (*设置配置)(void *状态, const ag_config *配置);
} ag_provider;

typedef ag_provider *(*ag_provider_factory_fn)(const ag_config *配置,
                                                 ag_error *错误);

#ifndef AGENT_DOMAIN_IMPL
int 添加上下文提供者(ag_agent_domain *域, const char *名称,
                             ag_provider_factory_fn 工厂, ag_error *错误);
ag_provider *创建提供者(ag_agent_domain *域, const char *名称,
                                       ag_error *错误);
ag_provider *创建提供者带配置(ag_agent_domain *域, const char *名称,
                             const ag_config *配置, ag_error *错误);
const char *取提供者插件标识(ag_agent_domain *域, const char *名称);
#endif

void 销毁提供者(ag_provider *提供者);
void 设置提供者配置(ag_provider *提供者, const ag_config *配置);
int 执行提供者请求(ag_provider *提供者, const ag_message_list *消息列表,
                         const ag_tool_spec *工具列表, size_t 工具数量,
                         const ag_stream_sink *接收器, ag_message **助手,
                         ag_error *错误);

#ifdef __cplusplus
}
#endif

#endif
