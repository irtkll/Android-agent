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

#ifdef __cplusplus
}
#endif

#endif
