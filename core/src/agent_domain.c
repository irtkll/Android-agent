/* Agent 能力域：工具 / Provider / Session / 提示段 / Agent 循环 / 命令。
 * 由 agent.domain 插件在应用时启用；能力插件依赖该插件。 */
#define AGENT_DOMAIN_IMPL
#include "agent/kernel.h"

#include "agent/runtime.h"
#include "插件宿主/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

static void 登记代理实例(void);
static void 注销代理实例(void);
static bool 代理实例存在(void);
static int 添加上下文工具(ag_context 上下文, const ag_tool_spec *规格,
                         ag_tool_execute_fn 执行, void *用户,
                         ag_error *错误);
static size_t 内核工具数量(void);
static const ag_tool_spec *取工具(size_t 序号);
static const ag_tool_spec *查找工具(const char *名称);
static const char *取工具插件标识(const char *名称);
static int 调用工具(const char *名称,
                   const char *参数JSON, const ag_tool_exec *执行,
                   ag_tool_output *输出, ag_error *错误);
static int 添加上下文提供者(ag_context 上下文, const char *名称,
                           ag_provider_factory_fn 工厂, ag_error *错误);
static ag_provider *创建提供者带配置(const char *名称,
                                    const ag_config *配置, ag_error *错误);
static const char *取提供者插件标识(const char *名称);
static int 添加上下文会话工厂(ag_context 上下文, const char *名称,
                             ag_session_factory_fn 工厂, ag_error *错误);
static ag_session *创建会话带配置(const char *名称,
                                 const ag_config *配置, ag_error *错误);
static const char *取会话插件标识(const char *名称);
static const char *取代理循环插件标识(const char *名称);
static int 添加上下文会话管理器(ag_context 上下文, const char *名称,
                               const ag_session_manager_ops *操作,
                               void *状态, ag_error *错误);
static ag_session_manager *取会话管理器(const char *名称);
static ag_session_manager *查找会话管理器(void);
static int 添加上下文提示段(ag_context 上下文, const char *名称,
                           int 顺序, const char *文本, ag_error *错误);
static char *生成提示文本(ag_error *错误);
static int 添加上下文代理循环(ag_context 上下文, const char *名称,
                             ag_agent_factory_fn 工厂, ag_error *错误);
static ag_agent *创建代理带配置(const ag_config *配置, ag_event_cb 事件回调,
                                void *事件用户, ag_permission_cb 权限回调,
                                void *权限用户, ag_error *错误);
static int 添加上下文命令(ag_context 上下文, const ag_command_spec *规格,
                         ag_error *错误);
static size_t 内核命令数量(void);
static const ag_command_spec *取命令(size_t 序号);
static const ag_command_spec *查找命令(const char *名称);
static const char *取命令插件标识(const char *名称);
static int 执行命令(ag_agent_domain *调用者域, const char *名称,
                   ag_agent *代理, const char *参数, ag_buf *输出,
                   ag_error *错误);

/* 域实现通过 agent.config 接口读配置，不直接依赖进程配置服务。 */
static ag_context 代理域上下文;

static const ag_config *当前代理配置(void)
{
    return 代理域上下文 ? 取代理配置(代理域上下文) : NULL;
}

static void 代理实例注销回调(ag_agent *代理)
{
    (void)代理;
    注销代理实例();
}

typedef void (*代理销毁_fn)(void *接口);

typedef struct 代理能力 {
    char *域;
    char *名称;
    char *所有者标识;
    const void *接口;
    ag_context 所有者;
    代理销毁_fn 销毁;
    struct 代理能力 *下一个;
} 代理能力;

static pthread_mutex_t 代理能力锁 = PTHREAD_MUTEX_INITIALIZER;
static 代理能力 *代理能力列表 = NULL;

static pthread_mutex_t 代理计数锁 = PTHREAD_MUTEX_INITIALIZER;
static size_t 代理实例计数;

static void 登记代理实例(void)
{
    pthread_mutex_lock(&代理计数锁);
    代理实例计数++;
    pthread_mutex_unlock(&代理计数锁);
}

static void 注销代理实例(void)
{
    pthread_mutex_lock(&代理计数锁);
    if (代理实例计数 > 0) {
        代理实例计数--;
    }
    pthread_mutex_unlock(&代理计数锁);
}

static bool 代理实例存在(void)
{
    pthread_mutex_lock(&代理计数锁);
    bool 存在 = 代理实例计数 > 0;
    pthread_mutex_unlock(&代理计数锁);
    return 存在;
}

static void 清理代理计数(void)
{
    pthread_mutex_lock(&代理计数锁);
    代理实例计数 = 0;
    pthread_mutex_unlock(&代理计数锁);
}

static void 移除代理能力(代理能力 *目标)
{
    if (!目标) {
        return;
    }
    pthread_mutex_lock(&代理能力锁);
    代理能力 *前一个 = NULL;
    代理能力 *当前 = 代理能力列表;
    while (当前 && 当前 != 目标) {
        前一个 = 当前;
        当前 = 当前->下一个;
    }
    if (当前) {
        if (前一个) {
            前一个->下一个 = 当前->下一个;
        } else {
            代理能力列表 = 当前->下一个;
        }
    }
    pthread_mutex_unlock(&代理能力锁);
    if (!当前) {
        return;
    }
    if (目标->销毁) {
        目标->销毁((void *)目标->接口);
    }
    free(目标->域);
    free(目标->名称);
    free(目标->所有者标识);
    free(目标);
}

static void 清理代理能力(void *用户)
{
    移除代理能力((代理能力 *)用户);
}

static int 添加上下文能力(ag_context 上下文, const char *域,
                          const char *名称, const void *接口,
                          void *状态, 代理销毁_fn 销毁,
                          ag_error *错误)
{
    (void)状态;
    if (!上下文 || !域 || !*域 || !名称 || !*名称 || !接口) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent capability");
        return AG_ERR_INVALID;
    }
    代理能力 *条目 = 分配清零内存(1, sizeof(*条目));
    if (!条目) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    条目->域 = 复制文本(域);
    条目->名称 = 复制文本(名称);
    条目->所有者标识 = 复制文本(取上下文插件标识(上下文));
    条目->接口 = 接口;
    条目->所有者 = 上下文;
    条目->销毁 = 销毁;
    if (!条目->域 || !条目->名称 || !条目->所有者标识) {
        free(条目->域);
        free(条目->名称);
        free(条目->所有者标识);
        free(条目);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    pthread_mutex_lock(&代理能力锁);
    for (代理能力 *当前 = 代理能力列表; 当前; 当前 = 当前->下一个) {
        if (strcmp(当前->域, 域) == 0 &&
            strcmp(当前->名称, 名称) == 0) {
            pthread_mutex_unlock(&代理能力锁);
            free(条目->域);
            free(条目->名称);
            free(条目->所有者标识);
            free(条目);
            设置错误(错误, AG_ERR_INVALID,
                     "duplicate agent capability: %s/%s", 域, 名称);
            return AG_ERR_INVALID;
        }
    }
    条目->下一个 = 代理能力列表;
    代理能力列表 = 条目;
    pthread_mutex_unlock(&代理能力锁);
    int 结果码 = 添加上下文清理(上下文, 清理代理能力, 条目, 错误);
    if (结果码 != AG_OK) {
        移除代理能力(条目);
        return 结果码;
    }
    return AG_OK;
}

static size_t 宿主能力数量(const char *域)
{
    if (!域 || !*域) {
        return 0;
    }
    size_t 数量 = 0;
    pthread_mutex_lock(&代理能力锁);
    for (代理能力 *当前 = 代理能力列表; 当前; 当前 = 当前->下一个) {
        if (strcmp(当前->域, 域) == 0) {
            数量++;
        }
    }
    pthread_mutex_unlock(&代理能力锁);
    return 数量;
}

static const void *宿主查找能力(const char *域, const char *名称)
{
    if (!域 || !名称) {
        return NULL;
    }
    const void *接口 = NULL;
    pthread_mutex_lock(&代理能力锁);
    for (代理能力 *当前 = 代理能力列表; 当前; 当前 = 当前->下一个) {
        if (strcmp(当前->域, 域) == 0 &&
            strcmp(当前->名称, 名称) == 0) {
            接口 = 当前->接口;
            break;
        }
    }
    pthread_mutex_unlock(&代理能力锁);
    return 接口;
}

static const void *宿主取能力(const char *域, size_t 序号,
                              const char **名称, ag_context *所有者)
{
    if (名称) {
        *名称 = NULL;
    }
    if (所有者) {
        *所有者 = 0;
    }
    if (!域 || !*域) {
        return NULL;
    }
    size_t 当前序号 = 0;
    const void *接口 = NULL;
    pthread_mutex_lock(&代理能力锁);
    for (代理能力 *当前 = 代理能力列表; 当前; 当前 = 当前->下一个) {
        if (strcmp(当前->域, 域) != 0) {
            continue;
        }
        if (当前序号++ != 序号) {
            continue;
        }
        接口 = 当前->接口;
        if (名称) {
            *名称 = 当前->名称;
        }
        if (所有者) {
            *所有者 = 当前->所有者;
        }
        break;
    }
    pthread_mutex_unlock(&代理能力锁);
    return 接口;
}

static const char *能力所有者标识(const char *域, const char *名称)
{
    if (!域 || !名称) {
        return NULL;
    }
    const char *结果 = NULL;
    pthread_mutex_lock(&代理能力锁);
    for (代理能力 *当前 = 代理能力列表; 当前; 当前 = 当前->下一个) {
        if (strcmp(当前->域, 域) == 0 &&
            strcmp(当前->名称, 名称) == 0) {
            结果 = 当前->所有者标识;
            break;
        }
    }
    pthread_mutex_unlock(&代理能力锁);
    return 结果;
}


typedef struct 工具绑定 {
    const ag_tool_spec *规格;
    ag_tool_execute_fn 执行;
    void *用户;
    ag_context 所有者;
} 工具绑定;

typedef struct 提供者绑定 {
    ag_provider_factory_fn 工厂;
} 提供者绑定;

typedef struct 会话绑定 {
    ag_session_factory_fn 工厂;
} 会话绑定;

typedef struct 会话管理器绑定 {
    ag_session_manager 管理器;
} 会话管理器绑定;

typedef struct 提示绑定 {
    int 顺序;
    char *文本;
    ag_prompt_context_fn 动态提供;
    ag_prompt_context_v2_fn 动态提供上下文;
    void *动态用户;
    ag_effect_fn 动态释放;
} 提示绑定;

typedef struct 运行时工具提供者绑定 {
    char *标识;
} 运行时工具提供者绑定;

typedef struct 循环绑定 {
    ag_agent_factory_fn 工厂;
} 循环绑定;

typedef struct 命令绑定 {
    const ag_command_spec *规格;
} 命令绑定;

static void 释放工具绑定(void *接口)
{
    free(接口);
}

static void 释放提供者绑定(void *接口)
{
    free(接口);
}

static void 释放会话绑定(void *接口)
{
    free(接口);
}

static void 释放会话管理器绑定(void *接口)
{
    free(接口);
}

static void 释放提示绑定(void *接口)
{
    提示绑定 *绑定 = (提示绑定 *)接口;
    if (!绑定) {
        return;
    }
    if (绑定->动态释放) {
        绑定->动态释放(绑定->动态用户);
    }
    free(绑定->文本);
    free(绑定);
}

static void 释放循环绑定(void *接口)
{
    free(接口);
}

static void 释放命令绑定(void *接口)
{
    free(接口);
}

static void 释放运行时工具提供者绑定(void *接口)
{
    运行时工具提供者绑定 *绑定 = (运行时工具提供者绑定 *)接口;
    if (!绑定) {
        return;
    }
    free(绑定->标识);
    free(绑定);
}

static int 添加上下文工具(ag_context 上下文, const ag_tool_spec *规格,
                        ag_tool_execute_fn 执行函数, void *用户,
                        ag_error *错误)
{
    if (!上下文 || !规格 || !规格->名称 || !执行函数) {
        设置错误(错误, AG_ERR_INVALID, "invalid tool registration");
        return AG_ERR_INVALID;
    }
    工具绑定 *绑定 = 分配清零内存(1, sizeof(*绑定));
    if (!绑定) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    绑定->规格 = 规格;
    绑定->执行 = 执行函数;
    绑定->用户 = 用户;
    绑定->所有者 = 上下文;
    int 结果码 = 添加上下文能力(上下文, "agent.tool", 规格->名称,
                                 绑定, NULL, 释放工具绑定, 错误);
    if (结果码 != AG_OK) {
        free(绑定);
    }
    return 结果码;
}

static size_t 内核工具数量()
{
    return 宿主能力数量("agent.tool");
}

static const ag_tool_spec *取工具(size_t 序号)
{
    const void *接口 = 宿主取能力("agent.tool", 序号, NULL, NULL);
    return 接口 ? ((const 工具绑定 *)接口)->规格 : NULL;
}

static const ag_tool_spec *查找工具(const char *名称)
{
    const void *接口 = 宿主查找能力("agent.tool", 名称);
    return 接口 ? ((const 工具绑定 *)接口)->规格 : NULL;
}

static const char *取工具插件标识(const char *名称)
{
    return 能力所有者标识("agent.tool", 名称);
}

static int 调用工具(const char *名称,
                        const char *参数JSON, const ag_tool_exec *执行,
                        ag_tool_output *输出, ag_error *错误)
{
    if (!名称 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid tool call");
        return AG_ERR_INVALID;
    }
    输出->文本 = NULL;
    输出->是错误 = false;
    const void *接口 = 宿主查找能力("agent.tool", 名称);
    if (!接口) {
        设置错误(错误, AGENT_ERR_TOOL, "unknown tool: %s", 名称);
        return AGENT_ERR_TOOL;
    }
    const 工具绑定 *绑定 = (const 工具绑定 *)接口;
    ag_tool_hook_info 信息 = {
        .规格 = 绑定->规格,
        .参数JSON = 参数JSON ? 参数JSON : "{}",
        .输出 = 输出,
    };
    ag_context 调用者 = 绑定->所有者;
    if (发出事件(调用者, "tools/pre-execute", &信息, 错误) != AG_OK ||
        信息.拒绝) {
        char 原因[512];
        复制字符串(原因, 信息.原因[0] ? 信息.原因 : "Tool call denied",
                   sizeof(原因));
        输出->文本 = 复制文本(原因);
        输出->是错误 = true;
        if (!输出->文本) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        return AG_OK;
    }
    ag_tool_exec 实际执行;
    const ag_tool_exec *传给 = 执行;
    if (执行) {
        实际执行 = *执行;
        实际执行.插件上下文 = 绑定->所有者;
        传给 = &实际执行;
    }
    int 结果码 = 绑定->执行(绑定->用户, 信息.参数JSON, 输出, 传给, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    if (!输出->文本) {
        输出->文本 = 复制文本("");
        if (!输出->文本) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
    }
    发出事件(调用者, "tools/post-execute", &信息, 错误);
    发出事件(调用者, "tools/result", &信息, 错误);
    return AG_OK;
}

static int 添加上下文提供者(ag_context 上下文, const char *名称,
                            ag_provider_factory_fn 工厂, ag_error *错误)
{
    if (!上下文 || !名称 || !*名称 || !工厂) {
        设置错误(错误, AG_ERR_INVALID, "invalid provider registration");
        return AG_ERR_INVALID;
    }
    提供者绑定 *绑定 = 分配清零内存(1, sizeof(*绑定));
    if (!绑定) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    绑定->工厂 = 工厂;
    int 结果码 = 添加上下文能力(上下文, "agent.provider", 名称,
                                 绑定, NULL, 释放提供者绑定, 错误);
    if (结果码 != AG_OK) {
        free(绑定);
    }
    return 结果码;
}

static ag_provider *创建提供者带配置(const char *名称,
                             const ag_config *配置, ag_error *错误)
{
    if (!名称 || !*名称) {
        设置错误(错误, AG_ERR_INVALID, "provider name is not configured");
        return NULL;
    }
    const void *接口 = 宿主查找能力("agent.provider", 名称);
    if (!接口) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "provider plugin not loaded: %s", 名称);
        return NULL;
    }
    return ((const 提供者绑定 *)接口)->工厂(
        配置 ? 配置 : 当前代理配置(), 错误);
}

static const char *取提供者插件标识(const char *名称)
{
    return 能力所有者标识("agent.provider", 名称);
}

static int 添加上下文会话工厂(ag_context 上下文, const char *名称,
                                    ag_session_factory_fn 工厂,
                                    ag_error *错误)
{
    if (!上下文 || !名称 || !*名称 || !工厂) {
        设置错误(错误, AG_ERR_INVALID, "invalid session registration");
        return AG_ERR_INVALID;
    }
    会话绑定 *绑定 = 分配清零内存(1, sizeof(*绑定));
    if (!绑定) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    绑定->工厂 = 工厂;
    int 结果码 = 添加上下文能力(上下文, "agent.session", 名称,
                                 绑定, NULL, 释放会话绑定, 错误);
    if (结果码 != AG_OK) {
        free(绑定);
    }
    return 结果码;
}

static ag_session *创建会话带配置(const char *名称,
                           const ag_config *配置, ag_error *错误)
{
    if (!名称 || !*名称) {
        设置错误(错误, AG_ERR_INVALID, "session name is not configured");
        return NULL;
    }
    const void *接口 = 宿主查找能力("agent.session", 名称);
    if (!接口) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session plugin not loaded: %s",
                 名称);
        return NULL;
    }
    return ((const 会话绑定 *)接口)->工厂(
        配置 ? 配置 : 当前代理配置(), 错误);
}

static const char *取会话插件标识(const char *名称)
{
    return 能力所有者标识("agent.session", 名称);
}

static const char *取代理循环插件标识(const char *名称)
{
    return 能力所有者标识("agent.loop", 名称);
}

static int 添加上下文会话管理器(ag_context 上下文, const char *名称,
                                    const ag_session_manager_ops *操作,
                                    void *状态, ag_error *错误)
{
    if (!上下文 || !名称 || !*名称 || !操作) {
        设置错误(错误, AG_ERR_INVALID,
                 "invalid session manager registration");
        return AG_ERR_INVALID;
    }
    会话管理器绑定 *绑定 = 分配清零内存(1, sizeof(*绑定));
    if (!绑定) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    绑定->管理器.操作 = 操作;
    绑定->管理器.状态 = 状态;
    int 结果码 = 添加上下文能力(上下文, "agent.session-manager", 名称,
                                 绑定, NULL, 释放会话管理器绑定, 错误);
    if (结果码 != AG_OK) {
        free(绑定);
    }
    return 结果码;
}

static ag_session_manager *取会话管理器(const char *名称)
{
    const void *接口 = 宿主查找能力("agent.session-manager", 名称);
    if (!接口) {
        return NULL;
    }
    return &((会话管理器绑定 *)接口)->管理器;
}

static ag_session_manager *查找会话管理器()
{
    const ag_config *配置 = 当前代理配置();
    const char *首选 = 配置 ? 配置->会话名称 : NULL;
    if (首选 && *首选) {
        ag_session_manager *匹配 = 取会话管理器(首选);
        if (匹配) {
            return 匹配;
        }
    }
    const void *接口 = 宿主取能力("agent.session-manager", 0, NULL, NULL);
    return 接口 ? &((会话管理器绑定 *)接口)->管理器 : NULL;
}

static int 添加上下文提示段(ag_context 上下文, const char *名称,
                                   int 顺序, const char *文本, ag_error *错误)
{
    if (!上下文 || !名称 || !*名称 || !文本) {
        设置错误(错误, AG_ERR_INVALID, "invalid prompt section");
        return AG_ERR_INVALID;
    }
    提示绑定 *绑定 = 分配清零内存(1, sizeof(*绑定));
    if (!绑定) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    绑定->顺序 = 顺序;
    绑定->文本 = 复制文本(文本);
    if (!绑定->文本) {
        free(绑定);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    int 结果码 = 添加上下文能力(上下文, "agent.prompt", 名称, 绑定, NULL,
                                 释放提示绑定, 错误);
    if (结果码 != AG_OK) {
        free(绑定->文本);
        free(绑定);
    }
    return 结果码;
}

static int 添加上下文动态提示段(ag_context 上下文, const char *名称,
                                 int 顺序, ag_prompt_context_fn 提供,
                                 void *用户, ag_effect_fn 释放,
                                 ag_error *错误)
{
    if (!上下文 || !名称 || !*名称 || !提供) {
        设置错误(错误, AG_ERR_INVALID, "invalid dynamic prompt section");
        return AG_ERR_INVALID;
    }
    提示绑定 *绑定 = 分配清零内存(1, sizeof(*绑定));
    if (!绑定) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    绑定->顺序 = 顺序;
    绑定->动态提供 = 提供;
    绑定->动态用户 = 用户;
    绑定->动态释放 = 释放;
    int 结果码 = 添加上下文能力(上下文, "agent.prompt", 名称, 绑定, NULL,
                                 释放提示绑定, 错误);
    if (结果码 != AG_OK) {
        free(绑定);
    }
    return 结果码;
}

static int 添加上下文动态提示段上下文(ag_context 上下文, const char *名称,
                                 int 顺序, ag_prompt_context_v2_fn 提供,
                                 void *用户, ag_effect_fn 释放,
                                 ag_error *错误)
{
    if (!上下文 || !名称 || !*名称 || !提供) {
        设置错误(错误, AG_ERR_INVALID, "invalid dynamic prompt section");
        return AG_ERR_INVALID;
    }
    提示绑定 *绑定 = 分配清零内存(1, sizeof(*绑定));
    if (!绑定) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    绑定->顺序 = 顺序;
    绑定->动态提供上下文 = 提供;
    绑定->动态用户 = 用户;
    绑定->动态释放 = 释放;
    int 结果码 = 添加上下文能力(上下文, "agent.prompt", 名称, 绑定, NULL,
                                 释放提示绑定, 错误);
    if (结果码 != AG_OK) {
        free(绑定);
    }
    return 结果码;
}

typedef struct 提示项 {
    const char *名称;
    const 提示绑定 *绑定;
} 提示项;

static int 提示项比较(const void *左值, const void *右值)
{
    const 提示项 *左 = (const 提示项 *)左值;
    const 提示项 *右 = (const 提示项 *)右值;
    if (左->绑定->顺序 != 右->绑定->顺序) {
        return 左->绑定->顺序 < 右->绑定->顺序 ? -1 : 1;
    }
    return strcmp(左->名称, 右->名称);
}

static char *生成提示文本(ag_error *错误)
{
    size_t 数量 = 宿主能力数量("agent.prompt");
    提示项 *列表 = 数量 ? 分配内存(数量 * sizeof(*列表)) : NULL;
    if (数量 && !列表) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        const char *名称 = NULL;
        ag_context 所有者 = 0;
        const void *接口 = 宿主取能力("agent.prompt", 索引, &名称,
                                      &所有者);
        (void)所有者;
        列表[索引] = (提示项){
            .名称 = 名称 ? 名称 : "",
            .绑定 = (const 提示绑定 *)接口,
        };
    }
    if (数量 > 1) {
        qsort(列表, 数量, sizeof(*列表), 提示项比较);
    }
    ag_buf 输出;
    初始化缓冲(&输出);
    const char *工作区 = 运行时工作区();
    const char *会话标识 = 运行时会话标识();
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        const 提示绑定 *绑定 = 列表[索引].绑定;
        if (绑定->文本) {
            缓冲追加字符串(&输出, 绑定->文本);
        } else if (绑定->动态提供上下文) {
            ag_error 提供错误;
            清空错误(&提供错误);
            char *文本 = 绑定->动态提供上下文(
                绑定->动态用户, 工作区, 会话标识, &提供错误);
            if (文本 && *文本) {
                缓冲追加字符串(&输出, 文本);
            }
            free(文本);
        } else if (绑定->动态提供) {
            ag_error 提供错误;
            清空错误(&提供错误);
            char *文本 = 绑定->动态提供(绑定->动态用户, &提供错误);
            if (文本 && *文本) {
                缓冲追加字符串(&输出, 文本);
            }
            free(文本);
        }
        if (输出.长度 && 输出.数据[输出.长度 - 1] != '\n') {
            缓冲追加字符(&输出, '\n');
        }
    }
    free(列表);
    return 取出缓冲(&输出);
}

static int 添加上下文代理循环(ag_context 上下文, const char *名称,
                               ag_agent_factory_fn 工厂, ag_error *错误)
{
    if (!上下文 || !名称 || !*名称 || !工厂) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent loop registration");
        return AG_ERR_INVALID;
    }
    循环绑定 *绑定 = 分配清零内存(1, sizeof(*绑定));
    if (!绑定) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    绑定->工厂 = 工厂;
    int 结果码 = 添加上下文能力(上下文, "agent.loop", 名称, 绑定, NULL,
                                 释放循环绑定, 错误);
    if (结果码 != AG_OK) {
        free(绑定);
    }
    return 结果码;
}

static ag_agent *创建代理带配置(const ag_config *配置,
                         ag_event_cb 事件回调, void *事件用户,
                         ag_permission_cb 权限回调, void *权限用户,
                         ag_error *错误)
{
    if (!配置) {
        配置 = 当前代理配置();
    }
    const char *需求 = 配置 ? 配置->代理循环名称 : NULL;
    if (!需求 || !*需求) {
        设置错误(错误, AG_ERR_INVALID, "agent loop name is not configured");
        return NULL;
    }
    const void *接口 = 宿主查找能力("agent.loop", 需求);
    if (!接口) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "agent loop plugin not loaded: %s", 需求);
        return NULL;
    }
    ag_agent *代理 = ((const 循环绑定 *)接口)->工厂(
        配置, 事件回调, 事件用户, 权限回调, 权限用户, 错误);
    if (代理) {
        代理->注销实例 = 代理实例注销回调;
        登记代理实例();
    }
    return 代理;
}

static int 添加上下文命令(ag_context 上下文, const ag_command_spec *规格,
                   ag_error *错误)
{
    if (!上下文 || !规格 || !规格->名称 || !规格->执行) {
        设置错误(错误, AG_ERR_INVALID, "invalid command registration");
        return AG_ERR_INVALID;
    }
    命令绑定 *绑定 = 分配清零内存(1, sizeof(*绑定));
    if (!绑定) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    绑定->规格 = 规格;
    int 结果码 = 添加上下文能力(上下文, "agent.command", 规格->名称,
                                 绑定, NULL, 释放命令绑定, 错误);
    if (结果码 != AG_OK) {
        free(绑定);
    }
    return 结果码;
}

static size_t 内核命令数量()
{
    return 宿主能力数量("agent.command");
}

static const ag_command_spec *取命令(size_t 序号)
{
    const void *接口 = 宿主取能力("agent.command", 序号, NULL, NULL);
    return 接口 ? ((const 命令绑定 *)接口)->规格 : NULL;
}

static const ag_command_spec *查找命令(const char *名称)
{
    const void *接口 = 宿主查找能力("agent.command", 名称);
    return 接口 ? ((const 命令绑定 *)接口)->规格 : NULL;
}

static const char *取命令插件标识(const char *名称)
{
    return 能力所有者标识("agent.command", 名称);
}

static int 执行命令(ag_agent_domain *调用者域, const char *名称,
                   ag_agent *代理, const char *参数, ag_buf *输出,
                   ag_error *错误)
{
    const ag_command_spec *规格 = 查找命令(名称);
    if (!规格 || !规格->执行) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "command not found: %s",
                 名称 ? 名称 : "");
        return AG_ERR_UNSUPPORTED;
    }
    return 规格->执行(调用者域, 代理, 参数 ? 参数 : "", 输出, 错误);
}

static bool 配置文本变化(const char *旧值, const char *新值)
{
    const char *左 = 旧值 ? 旧值 : "";
    const char *右 = 新值 ? 新值 : "";
    return strcmp(左, 右) != 0;
}

static bool 代理配置检查(const ag_config *旧配置, const ag_config *新配置,
                          char *原因, size_t 容量, void *用户)
{
    (void)用户;
    /* 配置检查只拦真正的活动 Agent：Agent 实例持有当前的 Provider、
     * Session 和循环，换选择前必须先销毁。 */
    if (!代理实例存在()) {
        return true;
    }
    if (!旧配置 || !新配置) {
        return true;
    }
    bool 变化 = 配置文本变化(旧配置->提供者名称, 新配置->提供者名称) ||
                配置文本变化(旧配置->会话名称, 新配置->会话名称) ||
                配置文本变化(旧配置->代理循环名称, 新配置->代理循环名称);
    if (!变化) {
        return true;
    }
    if (原因 && 容量) {
        snprintf(原因, 容量,
                 "destroy the agent before changing provider, session, or agent loop");
    }
    return false;
}

static void 清除代理配置检查(void *用户)
{
    (void)用户;
    if (代理域上下文) {
        移除代理配置检查(代理域上下文, NULL);
    }
    代理域上下文 = 0;
}

int 注册代理域(ag_context 上下文, ag_error *错误)
{
    if (!上下文) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent domain context");
        return AG_ERR_INVALID;
    }
    清理代理计数();
    代理域上下文 = 上下文;
    int 结果码 = 添加上下文清理(上下文, 清除代理配置检查, NULL, 错误);
    if (结果码 != AG_OK) {
        代理域上下文 = 0;
        return 结果码;
    }
    结果码 = 添加代理配置检查(上下文, 代理配置检查, NULL, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    return AG_OK;
}

/* agent.domain 接口的适配层：对外统一使用插件接口，内部仍走上面的注册表。 */
static int 域添加工具(void *状态, ag_context 所有者,
                      const ag_tool_spec *规格, ag_tool_execute_fn 执行,
                      void *用户, ag_error *错误)
{
    (void)状态;
    return 添加上下文工具(所有者, 规格, 执行, 用户, 错误);
}

static size_t 域工具数量(void *状态)
{
    (void)状态;
    return 内核工具数量();
}

static const ag_tool_spec *域取工具(void *状态, size_t 序号)
{
    (void)状态;
    return 取工具(序号);
}

static const ag_tool_spec *域查找工具(void *状态, const char *名称)
{
    (void)状态;
    return 查找工具(名称);
}

static const char *域取工具插件标识(void *状态, const char *名称)
{
    (void)状态;
    return 取工具插件标识(名称);
}

static int 域调用工具(void *状态, const char *名称, const char *参数JSON,
                      const ag_tool_exec *执行, ag_tool_output *输出,
                      ag_error *错误)
{
    (void)状态;
    return 调用工具(名称, 参数JSON, 执行, 输出, 错误);
}

static int 域添加提供者(void *状态, ag_context 所有者, const char *名称,
                        ag_provider_factory_fn 工厂, ag_error *错误)
{
    (void)状态;
    return 添加上下文提供者(所有者, 名称, 工厂, 错误);
}

static ag_provider *域创建提供者带配置(void *状态, const char *名称,
                                       const ag_config *配置, ag_error *错误)
{
    (void)状态;
    return 创建提供者带配置(名称, 配置, 错误);
}

static const char *域取提供者插件标识(void *状态, const char *名称)
{
    (void)状态;
    return 取提供者插件标识(名称);
}

static int 域添加会话工厂(void *状态, ag_context 所有者, const char *名称,
                          ag_session_factory_fn 工厂, ag_error *错误)
{
    (void)状态;
    return 添加上下文会话工厂(所有者, 名称, 工厂, 错误);
}

static int 域添加会话管理器(void *状态, ag_context 所有者, const char *名称,
                            const ag_session_manager_ops *操作,
                            void *管理器状态, ag_error *错误)
{
    (void)状态;
    return 添加上下文会话管理器(所有者, 名称, 操作, 管理器状态, 错误);
}

static ag_session_manager *域取会话管理器(void *状态, const char *名称)
{
    (void)状态;
    return 取会话管理器(名称);
}

static ag_session_manager *域查找会话管理器(void *状态)
{
    (void)状态;
    return 查找会话管理器();
}

static ag_session *域创建会话带配置(void *状态, const char *名称,
                                    const ag_config *配置, ag_error *错误)
{
    (void)状态;
    return 创建会话带配置(名称, 配置, 错误);
}

static const char *域取会话插件标识(void *状态, const char *名称)
{
    (void)状态;
    return 取会话插件标识(名称);
}

static int 域添加提示段(void *状态, ag_context 所有者, const char *名称,
                        int 顺序, const char *文本, ag_error *错误)
{
    (void)状态;
    return 添加上下文提示段(所有者, 名称, 顺序, 文本, 错误);
}

static int 域添加动态提示段(void *状态, ag_context 所有者, const char *名称,
                            int 顺序, ag_prompt_context_fn 提供, void *用户,
                            ag_effect_fn 释放, ag_error *错误)
{
    (void)状态;
    return 添加上下文动态提示段(所有者, 名称, 顺序, 提供, 用户, 释放,
                                 错误);
}

static int 域添加动态提示段上下文(void *状态, ag_context 所有者,
                                const char *名称, int 顺序,
                                ag_prompt_context_v2_fn 提供, void *用户,
                                ag_effect_fn 释放, ag_error *错误)
{
    (void)状态;
    return 添加上下文动态提示段上下文(所有者, 名称, 顺序, 提供, 用户,
                                       释放, 错误);
}

static size_t 域运行时工具提供者数量(void *状态)
{
    (void)状态;
    return 宿主能力数量("agent.runtime-tools");
}

static int 域取运行时工具提供者标识(void *状态, size_t 序号, char *输出,
                                 size_t 容量, ag_error *错误)
{
    (void)状态;
    if (!输出 || 容量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime tool provider query");
        return AG_ERR_INVALID;
    }
    输出[0] = '\0';
    const char *名称 = NULL;
    const void *接口 = 宿主取能力("agent.runtime-tools", 序号, &名称,
                                  NULL);
    const 运行时工具提供者绑定 *绑定 =
        (const 运行时工具提供者绑定 *)接口;
    if (!绑定 || !绑定->标识) {
        设置错误(错误, AG_ERR_INVALID,
                "runtime tool provider index is invalid");
        return AG_ERR_INVALID;
    }
    if (复制字符串(输出, 绑定->标识, 容量) >= 容量) {
        设置错误(错误, AG_ERR_LIMIT, "runtime tool provider id too long");
        return AG_ERR_LIMIT;
    }
    (void)名称;
    return AG_OK;
}

static int 域添加运行时工具提供者(void *状态, ag_context 所有者,
                                const char *标识, ag_error *错误)
{
    (void)状态;
    if (!所有者 || !标识 || !*标识) {
        设置错误(错误, AG_ERR_INVALID,
                 "runtime tool provider requires plugin and id");
        return AG_ERR_INVALID;
    }
    运行时工具提供者绑定 *绑定 =
        分配清零内存(1, sizeof(*绑定));
    if (!绑定) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    绑定->标识 = 复制文本(标识);
    if (!绑定->标识) {
        free(绑定);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    int 结果码 = 添加上下文能力(
        所有者, "agent.runtime-tools", 标识, 绑定, NULL,
        释放运行时工具提供者绑定, 错误);
    if (结果码 != AG_OK) {
        释放运行时工具提供者绑定(绑定);
    }
    return 结果码;
}

static char *域生成提示文本(void *状态, ag_error *错误)
{
    (void)状态;
    return 生成提示文本(错误);
}

static int 域添加循环(void *状态, ag_context 所有者, const char *名称,
                      ag_agent_factory_fn 工厂, ag_error *错误)
{
    (void)状态;
    return 添加上下文代理循环(所有者, 名称, 工厂, 错误);
}

static const char *域取循环插件标识(void *状态, const char *名称)
{
    (void)状态;
    return 取代理循环插件标识(名称);
}

static ag_agent *域创建代理带配置(void *状态, const ag_config *配置,
                                  ag_event_cb 事件回调, void *事件用户,
                                  ag_permission_cb 权限回调, void *权限用户,
                                  ag_error *错误)
{
    (void)状态;
    return 创建代理带配置(配置, 事件回调, 事件用户,
                         权限回调, 权限用户, 错误);
}

static int 域添加命令(void *状态, ag_context 所有者,
                      const ag_command_spec *规格, ag_error *错误)
{
    (void)状态;
    return 添加上下文命令(所有者, 规格, 错误);
}

static size_t 域命令数量(void *状态)
{
    (void)状态;
    return 内核命令数量();
}

static const ag_command_spec *域取命令(void *状态, size_t 序号)
{
    (void)状态;
    return 取命令(序号);
}

static const ag_command_spec *域查找命令(void *状态, const char *名称)
{
    (void)状态;
    return 查找命令(名称);
}

static const char *域取命令插件标识(void *状态, const char *名称)
{
    (void)状态;
    return 取命令插件标识(名称);
}

static int 域执行命令(void *状态, ag_agent_domain *调用者域, const char *名称,
                      ag_agent *代理, const char *参数, ag_buf *输出,
                      ag_error *错误)
{
    (void)状态;
    return 执行命令(调用者域, 名称, 代理, 参数, 输出, 错误);
}

static int 域版本(void *状态)
{
    (void)状态;
    return 3;
}

const ag_agent_domain_ops 代理域操作 = {
    .添加工具 = 域添加工具,
    .工具数量 = 域工具数量,
    .取工具 = 域取工具,
    .查找工具 = 域查找工具,
    .取工具插件标识 = 域取工具插件标识,
    .调用工具 = 域调用工具,
    .添加提供者 = 域添加提供者,
    .创建提供者带配置 = 域创建提供者带配置,
    .取提供者插件标识 = 域取提供者插件标识,
    .添加会话工厂 = 域添加会话工厂,
    .添加会话管理器 = 域添加会话管理器,
    .取会话管理器 = 域取会话管理器,
    .查找会话管理器 = 域查找会话管理器,
    .创建会话带配置 = 域创建会话带配置,
    .取会话插件标识 = 域取会话插件标识,
    .添加提示段 = 域添加提示段,
    .添加动态提示段 = 域添加动态提示段,
    .添加动态提示段上下文 = 域添加动态提示段上下文,
    .添加运行时工具提供者 = 域添加运行时工具提供者,
    .运行时工具提供者数量 = 域运行时工具提供者数量,
    .取运行时工具提供者标识 = 域取运行时工具提供者标识,
    .生成提示文本 = 域生成提示文本,
    .添加循环 = 域添加循环,
    .取循环插件标识 = 域取循环插件标识,
    .创建代理带配置 = 域创建代理带配置,
    .添加命令 = 域添加命令,
    .命令数量 = 域命令数量,
    .取命令 = 域取命令,
    .查找命令 = 域查找命令,
    .取命令插件标识 = 域取命令插件标识,
    .执行命令 = 域执行命令,
    .版本 = 域版本,
};
