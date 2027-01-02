#ifndef AGENT_BUILTIN_RUNTIME_TOOLS_H
#define AGENT_BUILTIN_RUNTIME_TOOLS_H

#include "agent/tools.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 可选服务：按“工作区 + 会话”提供额外工具。
 *
 * MCP 等需要按会话隔离工具表/服务器进程的插件注册该服务；Agent 循环在
 * 刷新工具列表时把当前运行时的工具合并进来，执行时优先询问服务是否拥有
 * 该工具。这样不需要在运行期修改内核的全局能力表。 */
typedef struct ag_runtime_tools_ops {
    size_t (*数量)(void *状态, const char *工作区, const char *会话标识);
    const ag_tool_spec *(*取)(void *状态, const char *工作区,
                              const char *会话标识, size_t 索引);
    bool (*拥有)(void *状态, const char *工作区, const char *会话标识,
                 const char *工具名称);
    int (*调用)(void *状态, const char *工作区, const char *会话标识,
                const char *工具名称, const char *参数JSON,
                ag_tool_output *输出, const ag_tool_exec *执行,
                ag_error *错误);
} ag_runtime_tools_ops;

typedef struct ag_runtime_tools_binding {
    const ag_runtime_tools_ops *操作;
    void *状态;
} ag_runtime_tools_binding;

#ifndef AGENT_DOMAIN_IMPL
/* 多提供者注册：插件在应用时把自己的运行时工具提供者登记到 agent.domain。
 * Agent 循环按会话依次询问所有提供者，这样 MCP 与 agent.team 等能力可以
 * 共存，而不必在 agent_react.c 里写死具体插件 ID。提供者 ID 通常是登记
 * 插件自己的插件 ID，接口标识固定为 "runtime-tools"。 */
int 添加上下文运行时工具提供者(ag_agent_domain *域,
                            const char *提供者标识, ag_error *错误);
size_t 运行时工具提供者数量(ag_agent_domain *域);
int 取运行时工具提供者标识(ag_agent_domain *域, size_t 序号,
                         char *输出, size_t 容量, ag_error *错误);
/* 查询某个会话里的运行时工具提供者：返回提供者列表，调用方逐个使用
 * 调用插件接口(上下文, 提供者ID, "runtime-tools", ...)。 */
#endif

#ifdef __cplusplus
}
#endif

#endif
