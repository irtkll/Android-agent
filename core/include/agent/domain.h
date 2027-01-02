#ifndef AGENT_DOMAIN_H
#define AGENT_DOMAIN_H

#include "agent/agent.h"
#include "agent/command.h"
#include "agent/config.h"
#include "agent/domain_type.h"
#include "agent/host_api.h"
#include "插件宿主/error.h"
#include "agent/plugin.h"
#include "agent/prompt.h"
#include "agent/provider.h"
#include "agent/session.h"
#include "agent/tools.h"
#include "插件宿主/util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Agent 域接口：agent.domain 插件持有域注册表并注册这张表。
 * 能力插件只持有 ag_agent_domain 句柄，通过 调用插件接口 使用。 */
typedef struct ag_agent_domain_ops {
    int (*添加工具)(void *状态, ag_context 所有者,
                   const ag_tool_spec *规格, ag_tool_execute_fn 执行,
                   void *用户, ag_error *错误);
    size_t (*工具数量)(void *状态);
    const ag_tool_spec *(*取工具)(void *状态, size_t 序号);
    const ag_tool_spec *(*查找工具)(void *状态, const char *名称);
    const char *(*取工具插件标识)(void *状态, const char *名称);
    int (*调用工具)(void *状态, const char *名称, const char *参数JSON,
                   const ag_tool_exec *执行, ag_tool_output *输出,
                   ag_error *错误);

    int (*添加提供者)(void *状态, ag_context 所有者, const char *名称,
                     ag_provider_factory_fn 工厂, ag_error *错误);
    ag_provider *(*创建提供者带配置)(void *状态, const char *名称,
                                    const ag_config *配置, ag_error *错误);
    const char *(*取提供者插件标识)(void *状态, const char *名称);

    int (*添加会话工厂)(void *状态, ag_context 所有者, const char *名称,
                       ag_session_factory_fn 工厂, ag_error *错误);
    int (*添加会话管理器)(void *状态, ag_context 所有者, const char *名称,
                         const ag_session_manager_ops *操作, void *状态指针,
                         ag_error *错误);
    ag_session_manager *(*取会话管理器)(void *状态, const char *名称);
    ag_session_manager *(*查找会话管理器)(void *状态);
    ag_session *(*创建会话带配置)(void *状态, const char *名称,
                                 const ag_config *配置, ag_error *错误);
    const char *(*取会话插件标识)(void *状态, const char *名称);

    int (*添加提示段)(void *状态, ag_context 所有者, const char *名称,
                     int 顺序, const char *文本, ag_error *错误);
    int (*添加动态提示段)(void *状态, ag_context 所有者, const char *名称,
                         int 顺序, ag_prompt_context_fn 提供, void *用户,
                         ag_effect_fn 释放, ag_error *错误);
    char *(*生成提示文本)(void *状态, ag_error *错误);

    int (*添加循环)(void *状态, ag_context 所有者, const char *名称,
                   ag_agent_factory_fn 工厂, ag_error *错误);
    const char *(*取循环插件标识)(void *状态, const char *名称);
    ag_agent *(*创建代理带配置)(void *状态, const ag_config *配置,
                              ag_event_cb 事件回调, void *事件用户,
                              ag_permission_cb 权限回调, void *权限用户,
                              ag_error *错误);

    int (*添加命令)(void *状态, ag_context 所有者,
                   const ag_command_spec *规格, ag_error *错误);
    size_t (*命令数量)(void *状态);
    const ag_command_spec *(*取命令)(void *状态, size_t 序号);
    const ag_command_spec *(*查找命令)(void *状态, const char *名称);
    const char *(*取命令插件标识)(void *状态, const char *名称);
    int (*执行命令)(void *状态, ag_agent_domain *调用者域, const char *名称,
                   ag_agent *代理, const char *参数, ag_buf *输出,
                   ag_error *错误);

    /* 运行时工具提供者与带会话上下文的动态提示段（协议版本 3 起）。 */
    int (*添加运行时工具提供者)(void *状态, ag_context 所有者,
                              const char *标识, ag_error *错误);
    size_t (*运行时工具提供者数量)(void *状态);
    int (*取运行时工具提供者标识)(void *状态, size_t 序号, char *输出,
                               size_t 容量, ag_error *错误);
    int (*添加动态提示段上下文)(void *状态, ag_context 所有者,
                              const char *名称, int 顺序,
                              ag_prompt_context_v2_fn 提供, void *用户,
                              ag_effect_fn 释放, ag_error *错误);

    /* 接口协议版本；获取句柄时用它验证插件已启用。 */
    int (*版本)(void *状态);
} ag_agent_domain_ops;

typedef struct ag_agent_domain_binding {
    const ag_agent_domain_ops *操作;
    void *状态;
} ag_agent_domain_binding;

/* 由 agent.domain 在应用时注册；消费方不要直接调用。 */
extern const ag_agent_domain_ops 代理域操作;

/* 获取/释放域句柄。调用者必须是声明了 agent.domain 依赖的插件上下文。
 * 句柄只保存调用者上下文，实际调用每次都走插件接口。 */
ag_agent_domain *获取代理域(ag_context 调用者, ag_error *错误);
void 释放代理域(ag_agent_domain *域);
ag_context 代理域调用者(const ag_agent_domain *域);

#ifdef __cplusplus
}
#endif

#endif
