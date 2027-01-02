/* Agent 域公共 API：所有调用都通过 agent.domain 的 agent.domain
 * 接口进入，能力插件不链接域实现。 */
#include "agent/domain.h"

#include "插件宿主/util.h"

#include <stdlib.h>
#include <string.h>

struct ag_agent_domain {
    ag_context 调用者;
    unsigned 魔术;
};

#define 代理域句柄魔术 0x4147444Du

static bool 句柄有效(const ag_agent_domain *域)
{
    return 域 && 域->魔术 == 代理域句柄魔术 && 域->调用者;
}

static const ag_agent_domain_binding *取绑定(const void *接口)
{
    const ag_agent_domain_binding *绑定 =
        (const ag_agent_domain_binding *)接口;
    if (!绑定 || !绑定->操作) {
        return NULL;
    }
    return 绑定;
}

/* ------------------------------------------------------------------------- */
/* 工具                                                                       */
/* ------------------------------------------------------------------------- */

typedef struct 域工具注册参数 {
    ag_context 所有者;
    const ag_tool_spec *规格;
    ag_tool_execute_fn 执行;
    void *用户;
} 域工具注册参数;

typedef struct 域工具取参数 {
    size_t 序号;
    const ag_tool_spec *规格;
} 域工具取参数;

typedef struct 域字符串查询参数 {
    const char *名称;
    const void *结果;
} 域字符串查询参数;

typedef struct 域工具调用参数 {
    const char *名称;
    const char *参数JSON;
    const ag_tool_exec *执行;
    ag_tool_output *输出;
} 域工具调用参数;

static int 添加工具回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域工具注册参数 *参数 = (域工具注册参数 *)用户;
    if (!绑定 || !绑定->操作->添加工具) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加工具(绑定->状态, 参数->所有者, 参数->规格,
                                 参数->执行, 参数->用户, 错误);
}

static int 工具数量回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    size_t *输出 = (size_t *)用户;
    if (!绑定 || !绑定->操作->工具数量) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    *输出 = 绑定->操作->工具数量(绑定->状态);
    return AG_OK;
}

static int 取工具回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域工具取参数 *参数 = (域工具取参数 *)用户;
    if (!绑定 || !绑定->操作->取工具) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->规格 = 绑定->操作->取工具(绑定->状态, 参数->序号);
    return AG_OK;
}

static int 查找工具回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域字符串查询参数 *参数 = (域字符串查询参数 *)用户;
    if (!绑定 || !绑定->操作->查找工具) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->结果 = 绑定->操作->查找工具(绑定->状态, 参数->名称);
    return AG_OK;
}

static int 取工具插件标识回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域字符串查询参数 *参数 = (域字符串查询参数 *)用户;
    if (!绑定 || !绑定->操作->取工具插件标识) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->结果 = 绑定->操作->取工具插件标识(绑定->状态, 参数->名称);
    return AG_OK;
}

static int 调用工具回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域工具调用参数 *参数 = (域工具调用参数 *)用户;
    if (!绑定 || !绑定->操作->调用工具) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->调用工具(绑定->状态, 参数->名称, 参数->参数JSON,
                                 参数->执行, 参数->输出, 错误);
}

int 添加上下文工具(ag_agent_domain *域, const ag_tool_spec *规格,
                   ag_tool_execute_fn 执行函数, void *用户, ag_error *错误)
{
    if (!句柄有效(域) || !规格 || !执行函数) {
        设置错误(错误, AG_ERR_INVALID, "invalid tool registration");
        return AG_ERR_INVALID;
    }
    域工具注册参数 参数 = {
        .所有者 = 域->调用者,
        .规格 = 规格,
        .执行 = 执行函数,
        .用户 = 用户,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         添加工具回调, &参数, 错误);
}

size_t 内核工具数量(ag_agent_domain *域)
{
    if (!句柄有效(域)) {
        return 0;
    }
    size_t 数量 = 0;
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     工具数量回调, &数量, &错误) != AG_OK) {
        return 0;
    }
    return 数量;
}

const ag_tool_spec *取工具(ag_agent_domain *域, size_t 序号)
{
    if (!句柄有效(域)) {
        return NULL;
    }
    域工具取参数 参数 = {.序号 = 序号};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     取工具回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return 参数.规格;
}

const ag_tool_spec *查找工具(ag_agent_domain *域, const char *名称)
{
    if (!句柄有效(域) || !名称) {
        return NULL;
    }
    域字符串查询参数 参数 = {.名称 = 名称};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     查找工具回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return (const ag_tool_spec *)参数.结果;
}

const char *取工具插件标识(ag_agent_domain *域, const char *名称)
{
    if (!句柄有效(域) || !名称) {
        return NULL;
    }
    域字符串查询参数 参数 = {.名称 = 名称};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     取工具插件标识回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return 参数.结果;
}

int 调用工具(ag_agent_domain *域, const char *名称, const char *参数JSON,
             const ag_tool_exec *执行, ag_tool_output *输出, ag_error *错误)
{
    if (!句柄有效(域) || !名称 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid tool call");
        return AG_ERR_INVALID;
    }
    域工具调用参数 参数 = {
        .名称 = 名称,
        .参数JSON = 参数JSON,
        .执行 = 执行,
        .输出 = 输出,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         调用工具回调, &参数, 错误);
}

/* ------------------------------------------------------------------------- */
/* Provider                                                                   */
/* ------------------------------------------------------------------------- */

typedef struct 域提供者注册参数 {
    ag_context 所有者;
    const char *名称;
    ag_provider_factory_fn 工厂;
} 域提供者注册参数;

typedef struct 域提供者创建参数 {
    const char *名称;
    const ag_config *配置;
    ag_provider *提供者;
} 域提供者创建参数;

static int 添加提供者回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域提供者注册参数 *参数 = (域提供者注册参数 *)用户;
    if (!绑定 || !绑定->操作->添加提供者) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加提供者(绑定->状态, 参数->所有者, 参数->名称,
                                   参数->工厂, 错误);
}

static int 创建提供者回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域提供者创建参数 *参数 = (域提供者创建参数 *)用户;
    if (!绑定 || !绑定->操作->创建提供者带配置) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->提供者 = 绑定->操作->创建提供者带配置(
        绑定->状态, 参数->名称, 参数->配置, 错误);
    return 参数->提供者 ? AG_OK : (错误 && 错误->代码 ? 错误->代码
                                                       : AGENT_ERR_PROVIDER);
}

static int 取提供者插件标识回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域字符串查询参数 *参数 = (域字符串查询参数 *)用户;
    if (!绑定 || !绑定->操作->取提供者插件标识) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->结果 = 绑定->操作->取提供者插件标识(绑定->状态, 参数->名称);
    return AG_OK;
}

int 添加上下文提供者(ag_agent_domain *域, const char *名称,
                    ag_provider_factory_fn 工厂, ag_error *错误)
{
    if (!句柄有效(域) || !名称 || !工厂) {
        设置错误(错误, AG_ERR_INVALID, "invalid provider registration");
        return AG_ERR_INVALID;
    }
    域提供者注册参数 参数 = {
        .所有者 = 域->调用者,
        .名称 = 名称,
        .工厂 = 工厂,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         添加提供者回调, &参数, 错误);
}

ag_provider *创建提供者带配置(ag_agent_domain *域, const char *名称,
                              const ag_config *配置, ag_error *错误)
{
    if (!句柄有效(域) || !名称) {
        设置错误(错误, AG_ERR_INVALID, "invalid provider request");
        return NULL;
    }
    域提供者创建参数 参数 = {.名称 = 名称, .配置 = 配置};
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     创建提供者回调, &参数, 错误) != AG_OK) {
        return NULL;
    }
    return 参数.提供者;
}

ag_provider *创建提供者(ag_agent_domain *域, const char *名称,
                        ag_error *错误)
{
    return 创建提供者带配置(域, 名称, NULL, 错误);
}

const char *取提供者插件标识(ag_agent_domain *域, const char *名称)
{
    if (!句柄有效(域) || !名称) {
        return NULL;
    }
    域字符串查询参数 参数 = {.名称 = 名称};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     取提供者插件标识回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return 参数.结果;
}

/* ------------------------------------------------------------------------- */
/* Session                                                                    */
/* ------------------------------------------------------------------------- */

typedef struct 域会话注册参数 {
    ag_context 所有者;
    const char *名称;
    ag_session_factory_fn 工厂;
} 域会话注册参数;

typedef struct 域会话管理器注册参数 {
    ag_context 所有者;
    const char *名称;
    const ag_session_manager_ops *操作;
    void *管理器状态;
} 域会话管理器注册参数;

typedef struct 域会话创建参数 {
    const char *名称;
    const ag_config *配置;
    ag_session *会话;
} 域会话创建参数;

typedef struct 域管理器输出参数 {
    const char *名称;
    ag_session_manager *管理器;
} 域管理器输出参数;

static int 添加会话工厂回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域会话注册参数 *参数 = (域会话注册参数 *)用户;
    if (!绑定 || !绑定->操作->添加会话工厂) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加会话工厂(绑定->状态, 参数->所有者, 参数->名称,
                                     参数->工厂, 错误);
}

static int 添加会话管理器回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域会话管理器注册参数 *参数 = (域会话管理器注册参数 *)用户;
    if (!绑定 || !绑定->操作->添加会话管理器) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加会话管理器(绑定->状态, 参数->所有者,
                                       参数->名称, 参数->操作,
                                       参数->管理器状态, 错误);
}

static int 创建会话回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域会话创建参数 *参数 = (域会话创建参数 *)用户;
    if (!绑定 || !绑定->操作->创建会话带配置) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->会话 = 绑定->操作->创建会话带配置(
        绑定->状态, 参数->名称, 参数->配置, 错误);
    return 参数->会话 ? AG_OK : (错误 && 错误->代码 ? 错误->代码
                                                     : AG_ERR_UNSUPPORTED);
}

static int 取会话管理器回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域管理器输出参数 *参数 = (域管理器输出参数 *)用户;
    if (!绑定 || !绑定->操作->取会话管理器) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->管理器 = 绑定->操作->取会话管理器(绑定->状态, 参数->名称);
    return AG_OK;
}

static int 查找会话管理器回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域管理器输出参数 *参数 = (域管理器输出参数 *)用户;
    if (!绑定 || !绑定->操作->查找会话管理器) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->管理器 = 绑定->操作->查找会话管理器(绑定->状态);
    return AG_OK;
}

static int 取会话插件标识回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域字符串查询参数 *参数 = (域字符串查询参数 *)用户;
    if (!绑定 || !绑定->操作->取会话插件标识) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->结果 = 绑定->操作->取会话插件标识(绑定->状态, 参数->名称);
    return AG_OK;
}

int 添加上下文会话工厂(ag_agent_domain *域, const char *名称,
                     ag_session_factory_fn 工厂, ag_error *错误)
{
    if (!句柄有效(域) || !名称 || !工厂) {
        设置错误(错误, AG_ERR_INVALID, "invalid session registration");
        return AG_ERR_INVALID;
    }
    域会话注册参数 参数 = {
        .所有者 = 域->调用者,
        .名称 = 名称,
        .工厂 = 工厂,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         添加会话工厂回调, &参数, 错误);
}

int 添加上下文会话管理器(ag_agent_domain *域, const char *名称,
                       const ag_session_manager_ops *操作, void *管理器状态,
                       ag_error *错误)
{
    if (!句柄有效(域) || !名称 || !操作) {
        设置错误(错误, AG_ERR_INVALID, "invalid session manager registration");
        return AG_ERR_INVALID;
    }
    域会话管理器注册参数 参数 = {
        .所有者 = 域->调用者,
        .名称 = 名称,
        .操作 = 操作,
        .管理器状态 = 管理器状态,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         添加会话管理器回调, &参数, 错误);
}

ag_session_manager *取会话管理器(ag_agent_domain *域, const char *名称)
{
    if (!句柄有效(域) || !名称) {
        return NULL;
    }
    域管理器输出参数 参数 = {.名称 = 名称};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     取会话管理器回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return 参数.管理器;
}

ag_session_manager *查找会话管理器(ag_agent_domain *域)
{
    if (!句柄有效(域)) {
        return NULL;
    }
    域管理器输出参数 参数 = {0};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     查找会话管理器回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return 参数.管理器;
}

ag_session *创建会话带配置(ag_agent_domain *域, const char *名称,
                           const ag_config *配置, ag_error *错误)
{
    if (!句柄有效(域) || !名称) {
        设置错误(错误, AG_ERR_INVALID, "invalid session request");
        return NULL;
    }
    域会话创建参数 参数 = {.名称 = 名称, .配置 = 配置};
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     创建会话回调, &参数, 错误) != AG_OK) {
        return NULL;
    }
    return 参数.会话;
}

ag_session *创建会话(ag_agent_domain *域, const char *名称, ag_error *错误)
{
    return 创建会话带配置(域, 名称, NULL, 错误);
}

const char *取会话插件标识(ag_agent_domain *域, const char *名称)
{
    if (!句柄有效(域) || !名称) {
        return NULL;
    }
    域字符串查询参数 参数 = {.名称 = 名称};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     取会话插件标识回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return 参数.结果;
}

/* ------------------------------------------------------------------------- */
/* Prompt / Agent loop                                                        */
/* ------------------------------------------------------------------------- */

typedef struct 域提示段参数 {
    ag_context 所有者;
    const char *名称;
    int 顺序;
    const char *文本;
} 域提示段参数;

typedef struct 域动态提示段参数 {
    ag_context 所有者;
    const char *名称;
    int 顺序;
    ag_prompt_context_fn 提供;
    ag_prompt_context_v2_fn 提供上下文;
    void *用户;
    ag_effect_fn 释放;
} 域动态提示段参数;

typedef struct 域运行时工具提供者参数 {
    ag_context 所有者;
    const char *标识;
} 域运行时工具提供者参数;

typedef struct 域运行时工具提供者数量参数 {
    size_t 数量;
} 域运行时工具提供者数量参数;

typedef struct 域运行时工具提供者标识参数 {
    size_t 序号;
    char *输出;
    size_t 容量;
} 域运行时工具提供者标识参数;

typedef struct 域循环注册参数 {
    ag_context 所有者;
    const char *名称;
    ag_agent_factory_fn 工厂;
} 域循环注册参数;

typedef struct 域代理创建参数 {
    const ag_config *配置;
    ag_event_cb 事件回调;
    void *事件用户;
    ag_permission_cb 权限回调;
    void *权限用户;
    ag_agent *代理;
} 域代理创建参数;

static int 添加提示段回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域提示段参数 *参数 = (域提示段参数 *)用户;
    if (!绑定 || !绑定->操作->添加提示段) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加提示段(绑定->状态, 参数->所有者, 参数->名称,
                                   参数->顺序, 参数->文本, 错误);
}

static int 添加动态提示段回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域动态提示段参数 *参数 = (域动态提示段参数 *)用户;
    if (!绑定 || !绑定->操作->添加动态提示段) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加动态提示段(
        绑定->状态, 参数->所有者, 参数->名称, 参数->顺序,
        参数->提供, 参数->用户, 参数->释放, 错误);
}

static int 添加上下文动态提示段上下文回调(const void *接口, void *用户,
                                      ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域动态提示段参数 *参数 = (域动态提示段参数 *)用户;
    if (!绑定 || !绑定->操作->添加动态提示段上下文) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加动态提示段上下文(
        绑定->状态, 参数->所有者, 参数->名称, 参数->顺序,
        参数->提供上下文, 参数->用户, 参数->释放, 错误);
}

static int 添加运行时工具提供者回调(const void *接口, void *用户,
                                    ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域运行时工具提供者参数 *参数 = (域运行时工具提供者参数 *)用户;
    if (!绑定 || !绑定->操作->添加运行时工具提供者) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加运行时工具提供者(
        绑定->状态, 参数->所有者, 参数->标识, 错误);
}

static int 生成提示文本回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    char **输出 = (char **)用户;
    if (!绑定 || !绑定->操作->生成提示文本) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    *输出 = 绑定->操作->生成提示文本(绑定->状态, 错误);
    return *输出 ? AG_OK : AG_ERR_NOMEM;
}

static int 添加循环回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域循环注册参数 *参数 = (域循环注册参数 *)用户;
    if (!绑定 || !绑定->操作->添加循环) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加循环(绑定->状态, 参数->所有者, 参数->名称,
                                 参数->工厂, 错误);
}

static int 取循环插件标识回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域字符串查询参数 *参数 = (域字符串查询参数 *)用户;
    if (!绑定 || !绑定->操作->取循环插件标识) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->结果 = 绑定->操作->取循环插件标识(绑定->状态, 参数->名称);
    return AG_OK;
}

static int 创建代理回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域代理创建参数 *参数 = (域代理创建参数 *)用户;
    if (!绑定 || !绑定->操作->创建代理带配置) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->代理 = 绑定->操作->创建代理带配置(
        绑定->状态, 参数->配置, 参数->事件回调, 参数->事件用户,
        参数->权限回调, 参数->权限用户, 错误);
    return 参数->代理 ? AG_OK : (错误 && 错误->代码 ? 错误->代码
                                                     : AG_ERR_UNSUPPORTED);
}

int 添加上下文提示段(ag_agent_domain *域, const char *名称, int 顺序,
                    const char *文本, ag_error *错误)
{
    if (!句柄有效(域) || !名称 || !文本) {
        设置错误(错误, AG_ERR_INVALID, "invalid prompt section");
        return AG_ERR_INVALID;
    }
    域提示段参数 参数 = {
        .所有者 = 域->调用者,
        .名称 = 名称,
        .顺序 = 顺序,
        .文本 = 文本,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         添加提示段回调, &参数, 错误);
}

int 添加上下文动态提示段(ag_agent_domain *域, const char *名称, int 顺序,
                          ag_prompt_context_fn 提供, void *用户,
                          ag_effect_fn 释放, ag_error *错误)
{
    if (!句柄有效(域) || !名称 || !提供) {
        设置错误(错误, AG_ERR_INVALID, "invalid dynamic prompt section");
        return AG_ERR_INVALID;
    }
    域动态提示段参数 参数 = {
        .所有者 = 域->调用者,
        .名称 = 名称,
        .顺序 = 顺序,
        .提供 = 提供,
        .用户 = 用户,
        .释放 = 释放,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         添加动态提示段回调, &参数, 错误);
}

int 添加上下文动态提示段上下文(ag_agent_domain *域, const char *名称,
                              int 顺序, ag_prompt_context_v2_fn 提供,
                              void *用户, ag_effect_fn 释放,
                              ag_error *错误)
{
    if (!句柄有效(域) || !名称 || !提供) {
        设置错误(错误, AG_ERR_INVALID, "invalid dynamic prompt section");
        return AG_ERR_INVALID;
    }
    域动态提示段参数 参数 = {
        .所有者 = 域->调用者,
        .名称 = 名称,
        .顺序 = 顺序,
        .提供上下文 = 提供,
        .用户 = 用户,
        .释放 = 释放,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         添加上下文动态提示段上下文回调, &参数, 错误);
}

int 添加上下文运行时工具提供者(ag_agent_domain *域, const char *提供者标识,
                            ag_error *错误)
{
    if (!句柄有效(域) || !提供者标识 || !*提供者标识) {
        设置错误(错误, AG_ERR_INVALID,
                 "invalid runtime tool provider registration");
        return AG_ERR_INVALID;
    }
    域运行时工具提供者参数 参数 = {
        .所有者 = 域->调用者,
        .标识 = 提供者标识,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         添加运行时工具提供者回调, &参数, 错误);
}

static int 运行时工具提供者数量回调(const void *接口, void *用户,
                                 ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域运行时工具提供者数量参数 *参数 =
        (域运行时工具提供者数量参数 *)用户;
    if (!绑定 || !绑定->操作->运行时工具提供者数量) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->数量 = 绑定->操作->运行时工具提供者数量(绑定->状态);
    return AG_OK;
}

size_t 运行时工具提供者数量(ag_agent_domain *域)
{
    if (!句柄有效(域)) {
        return 0;
    }
    域运行时工具提供者数量参数 参数 = {0};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     运行时工具提供者数量回调, &参数, &错误) != AG_OK) {
        return 0;
    }
    return 参数.数量;
}

static int 取运行时工具提供者标识回调(const void *接口, void *用户,
                                   ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域运行时工具提供者标识参数 *参数 =
        (域运行时工具提供者标识参数 *)用户;
    if (!绑定 || !绑定->操作->取运行时工具提供者标识) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->取运行时工具提供者标识(
        绑定->状态, 参数->序号, 参数->输出, 参数->容量, 错误);
}

int 取运行时工具提供者标识(ag_agent_domain *域, size_t 序号,
                         char *输出, size_t 容量, ag_error *错误)
{
    if (!句柄有效(域) || !输出 || 容量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime tool provider query");
        return AG_ERR_INVALID;
    }
    输出[0] = '\0';
    域运行时工具提供者标识参数 参数 = {
        .序号 = 序号,
        .输出 = 输出,
        .容量 = 容量,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         取运行时工具提供者标识回调, &参数, 错误);
}

char *生成提示文本(ag_agent_domain *域, ag_error *错误)
{
    if (!句柄有效(域)) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent domain");
        return NULL;
    }
    char *文本 = NULL;
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     生成提示文本回调, &文本, 错误) != AG_OK) {
        return NULL;
    }
    return 文本;
}

int 添加上下文代理循环(ag_agent_domain *域, const char *名称,
                      ag_agent_factory_fn 工厂, ag_error *错误)
{
    if (!句柄有效(域) || !名称 || !工厂) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent loop registration");
        return AG_ERR_INVALID;
    }
    域循环注册参数 参数 = {
        .所有者 = 域->调用者,
        .名称 = 名称,
        .工厂 = 工厂,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         添加循环回调, &参数, 错误);
}

const char *取代理循环插件标识(ag_agent_domain *域, const char *名称)
{
    if (!句柄有效(域) || !名称) {
        return NULL;
    }
    域字符串查询参数 参数 = {.名称 = 名称};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     取循环插件标识回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return 参数.结果;
}

ag_agent *创建代理带配置(ag_agent_domain *域, const ag_config *配置,
                         ag_event_cb 事件回调, void *事件用户,
                         ag_permission_cb 权限回调, void *权限用户,
                         ag_error *错误)
{
    if (!句柄有效(域)) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent domain");
        return NULL;
    }
    域代理创建参数 参数 = {
        .配置 = 配置,
        .事件回调 = 事件回调,
        .事件用户 = 事件用户,
        .权限回调 = 权限回调,
        .权限用户 = 权限用户,
    };
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     创建代理回调, &参数, 错误) != AG_OK) {
        return NULL;
    }
    return 参数.代理;
}

ag_agent *创建代理(ag_agent_domain *域, ag_event_cb 事件回调,
                   void *事件用户, ag_permission_cb 权限回调,
                   void *权限用户, ag_error *错误)
{
    return 创建代理带配置(域, NULL, 事件回调, 事件用户, 权限回调,
                         权限用户, 错误);
}

/* ------------------------------------------------------------------------- */
/* Command                                                                    */
/* ------------------------------------------------------------------------- */

typedef struct 域命令注册参数 {
    ag_context 所有者;
    const ag_command_spec *规格;
} 域命令注册参数;

typedef struct 域命令取参数 {
    size_t 序号;
    const ag_command_spec *规格;
} 域命令取参数;

typedef struct 域命令执行参数 {
    ag_agent_domain *调用者域;
    const char *名称;
    ag_agent *代理;
    const char *参数;
    ag_buf *输出;
} 域命令执行参数;

static int 添加命令回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域命令注册参数 *参数 = (域命令注册参数 *)用户;
    if (!绑定 || !绑定->操作->添加命令) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加命令(绑定->状态, 参数->所有者, 参数->规格,
                                 错误);
}

static int 命令数量回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    size_t *输出 = (size_t *)用户;
    if (!绑定 || !绑定->操作->命令数量) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    *输出 = 绑定->操作->命令数量(绑定->状态);
    return AG_OK;
}

static int 取命令回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域命令取参数 *参数 = (域命令取参数 *)用户;
    if (!绑定 || !绑定->操作->取命令) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->规格 = 绑定->操作->取命令(绑定->状态, 参数->序号);
    return AG_OK;
}

static int 查找命令回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域字符串查询参数 *参数 = (域字符串查询参数 *)用户;
    if (!绑定 || !绑定->操作->查找命令) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->结果 = 绑定->操作->查找命令(绑定->状态, 参数->名称);
    return AG_OK;
}

static int 取命令插件标识回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域字符串查询参数 *参数 = (域字符串查询参数 *)用户;
    if (!绑定 || !绑定->操作->取命令插件标识) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->结果 = 绑定->操作->取命令插件标识(绑定->状态, 参数->名称);
    return AG_OK;
}

static int 执行命令回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    域命令执行参数 *参数 = (域命令执行参数 *)用户;
    if (!绑定 || !绑定->操作->执行命令) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->执行命令(绑定->状态, 参数->调用者域, 参数->名称,
                                 参数->代理, 参数->参数, 参数->输出, 错误);
}

int 添加上下文命令(ag_agent_domain *域, const ag_command_spec *规格,
                  ag_error *错误)
{
    if (!句柄有效(域) || !规格) {
        设置错误(错误, AG_ERR_INVALID, "invalid command registration");
        return AG_ERR_INVALID;
    }
    域命令注册参数 参数 = {.所有者 = 域->调用者, .规格 = 规格};
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         添加命令回调, &参数, 错误);
}

size_t 内核命令数量(ag_agent_domain *域)
{
    if (!句柄有效(域)) {
        return 0;
    }
    size_t 数量 = 0;
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     命令数量回调, &数量, &错误) != AG_OK) {
        return 0;
    }
    return 数量;
}

const ag_command_spec *取命令(ag_agent_domain *域, size_t 序号)
{
    if (!句柄有效(域)) {
        return NULL;
    }
    域命令取参数 参数 = {.序号 = 序号};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     取命令回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return 参数.规格;
}

const ag_command_spec *查找命令(ag_agent_domain *域, const char *名称)
{
    if (!句柄有效(域) || !名称) {
        return NULL;
    }
    域字符串查询参数 参数 = {.名称 = 名称};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     查找命令回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return (const ag_command_spec *)参数.结果;
}

const char *取命令插件标识(ag_agent_domain *域, const char *名称)
{
    if (!句柄有效(域) || !名称) {
        return NULL;
    }
    域字符串查询参数 参数 = {.名称 = 名称};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                     取命令插件标识回调, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return 参数.结果;
}

int 执行命令(ag_agent_domain *域, const char *名称, ag_agent *代理,
             const char *参数, ag_buf *输出, ag_error *错误)
{
    if (!句柄有效(域) || !名称 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid command request");
        return AG_ERR_INVALID;
    }
    域命令执行参数 请求 = {
        .调用者域 = 域,
        .名称 = 名称,
        .代理 = 代理,
        .参数 = 参数,
        .输出 = 输出,
    };
    return 调用插件接口(域->调用者, 代理域插件标识, 代理域接口标识,
                         执行命令回调, &请求, 错误);
}

/* ------------------------------------------------------------------------- */
/* 句柄                                                                       */
/* ------------------------------------------------------------------------- */

static int 版本回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_domain_binding *绑定 = 取绑定(接口);
    int *版本 = (int *)用户;
    if (!绑定 || !绑定->操作->版本) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    *版本 = 绑定->操作->版本(绑定->状态);
    return *版本 > 0 ? AG_OK : AG_ERR_UNSUPPORTED;
}

ag_agent_domain *获取代理域(ag_context 调用者, ag_error *错误)
{
    if (!调用者) {
        设置错误(错误, AG_ERR_INVALID, "missing agent domain caller");
        return NULL;
    }
    int 版本 = 0;
    ag_error 验证错误;
    清空错误(&验证错误);
    if (调用插件接口(调用者, 代理域插件标识, 代理域接口标识,
                     版本回调, &版本, &验证错误) != AG_OK) {
        if (错误) {
            *错误 = 验证错误;
        }
        return NULL;
    }
    ag_agent_domain *域 = calloc(1, sizeof(*域));
    if (!域) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    域->调用者 = 调用者;
    域->魔术 = 代理域句柄魔术;
    return 域;
}

void 释放代理域(ag_agent_domain *域)
{
    if (!域) {
        return;
    }
    域->魔术 = 0;
    free(域);
}

ag_context 代理域调用者(const ag_agent_domain *域)
{
    return 句柄有效(域) ? 域->调用者 : 0;
}
