#ifndef AGENT_TOOLS_H
#define AGENT_TOOLS_H

#include "agent/domain_type.h"
#include "agent/error.h"
#include "插件宿主/error.h"
#include "agent/plugin.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ag_config ag_config;

typedef struct ag_tool_spec {
    const char *名称;
    const char *描述;
    const char *参数JSON;
    bool 只读;
    bool 需要授权;
    bool (*启用)(const ag_config *配置); /* 可选；返回 false 时该工具不暴露给模型 */
    /* 跨进程规格无法携带函数指针；由所有者按当前配置求值后置位。 */
    bool 已禁用;
    /* 该工具的路径由 workspace 解析，允许在工作区模式暴露。 */
    bool 工作区工具;
    /* 工具输出可带 attach/path，由循环作为视觉上下文附加。 */
    bool 可附加媒体;
    /* 该工具可能删除文件；自主模式只对实际删除操作要求确认。shell/pkg
     * 按调用参数判断，MCP 等按工具名判断；full/confirm 模式不看它。 */
    bool 破坏性;
    /* 必须在当前回合内完成（如 ask_user 等待用户回答），不进入 2 秒
     * 后台窗口。 */
    bool 始终同步;
} ag_tool_spec;

static inline bool 工具已启用(const ag_tool_spec *规格, const ag_config *配置)
{
    return 规格 && !规格->已禁用 &&
           (!规格->启用 || 规格->启用(配置));
}

typedef struct ag_tool_output {
    char *文本;      /* allocated with malloc/ag_malloc; caller frees */
    bool 是错误;
} ag_tool_output;

/* Execution-scoped information for a tool body. */
typedef struct ag_tool_exec {
    const ag_config *配置;
    bool (*取消检查)(void *用户);
    void *取消用户;
    /* 工具所属插件上下文；工具函数用它发起定向接口调用。 */
    ag_context 插件上下文;
    /* 本次调用的唯一标识（形如 "会话标识/call_id"）。工具把它写进 trace
     * 事件的“说明”字段，Agent 侧据此把中途输出归到正确的工具调用。跨进程
     * 时由调用方序列化传递；为空表示不追踪增量输出。 */
    const char *工具调用标识;
} ag_tool_exec;

typedef int (*ag_tool_execute_fn)(void *用户, const char *参数JSON,
                                  ag_tool_output *输出,
                                  const ag_tool_exec *执行,
                                  ag_error *错误);

typedef struct ag_tool_hook_info {
    const ag_tool_spec *规格;
    const char *参数JSON;
    ag_tool_output *输出;
    bool 拒绝;
    char 原因[512];
} ag_tool_hook_info;

/* Replaces the output of a tool from a post-execute hook.  The helper frees the
 * previous text; hooks must not free or assign 输出->文本 directly. */
bool 设置工具输出(ag_tool_hook_info *信息, const char *文本, bool 是错误);

/* 自主模式权限判定：只有这次调用会删除文件时才要求确认。工具在规格里用
 * 破坏性 声明自己可能删除文件；shell_run/device_shell 分析 command 参数，
 * pkg 分析 remove/clean 参数，其他工具按工具名里的 delete/remove/unlink
 * 等词判断。参数缺失或不是删除操作时返回 false。 */
bool 工具调用会删除文件(const ag_tool_spec *规格, const char *参数JSON);

#ifndef AGENT_DOMAIN_IMPL
int 添加上下文工具(ag_agent_domain *域, const ag_tool_spec *规格,
                        ag_tool_execute_fn 执行函数, void *用户, ag_error *错误);

size_t 内核工具数量(ag_agent_domain *域);
const ag_tool_spec *取工具(ag_agent_domain *域, size_t 序号);
const ag_tool_spec *查找工具(ag_agent_domain *域, const char *名称);
const char *取工具插件标识(ag_agent_domain *域, const char *名称);
int 调用工具(ag_agent_domain *域, const char *名称,
                        const char *参数JSON, const ag_tool_exec *执行,
                        ag_tool_output *输出, ag_error *错误);
#endif
void 释放工具输出(ag_tool_output *输出);

#ifdef __cplusplus
}
#endif

#endif
