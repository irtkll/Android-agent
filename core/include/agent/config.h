#ifndef AGENT_CONFIG_H
#define AGENT_CONFIG_H

#include "agent/host_api.h"
#include "插件宿主/error.h"
#include "agent/plugin.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ag_model_profile {
    char *名称;
    char *提供者名称;
    char *基础地址;
    char *模型;
    char *接口密钥;
    int 上下文窗口;
    int 最大令牌;
    char *思考强度;
} ag_model_profile;

typedef struct ag_config {
    char *基础地址;
    char *接口密钥;
    char *模型;
    char *系统提示;
    char *证书包;
    char *提供者名称;
    char *代理循环名称;
    char *会话名称;
    char *工作模式;
    char *思考强度;
    int 最大令牌;
    int 上下文窗口;
    double 温度;
    ag_model_profile *模型档案;
    size_t 模型档案数量;
    size_t 模型档案容量;
    char *当前模型档案;
    char **禁用插件;
    size_t 禁用插件数量;
    char **禁用界面插件;
    size_t 禁用界面插件数量;
} ag_config;

void 初始化配置(ag_config *配置);
void 释放配置(ag_config *配置);
void 配置默认值(ag_config *配置);
/* 产品默认值：Provider/模型/循环/Session 名称，只在空字段上填充。 */
void 配置产品默认值(ag_config *配置);
ag_config *复制配置(const ag_config *配置);
void 应用配置环境(ag_config *配置);

const ag_model_profile *取当前模型档案(const ag_config *配置);
const ag_model_profile *按名称取模型档案(const ag_config *配置,
                                               const char *名称);
int 应用模型档案(ag_config *配置, const ag_model_profile *档案,
                 ag_error *错误);
void 同步当前模型档案(ag_config *配置);
int 选择模型档案(ag_config *配置, size_t 序号, ag_error *错误);
int 新增模型档案(ag_config *配置, const char *名称, ag_error *错误);
int 删除模型档案(ag_config *配置, size_t 序号, ag_error *错误);
int 重命名当前模型档案(ag_config *配置, const char *名称,
                       ag_error *错误);
bool 配置插件已禁用(const ag_config *配置, const char *标识, bool 界面);
int 配置设置插件禁用(ag_config *配置, const char *标识, bool 界面,
                     bool 禁用, ag_error *错误);
int 配置设置插件禁用列表(ag_config *配置, const char *文本,
                         ag_error *错误);

int 加载配置(ag_config *配置, const char *路径, ag_error *错误);
/* 从内存 JSON 文本解析配置；文本为空时保持配置不变。 */
int 解析配置文本(ag_config *配置, const char *文本, size_t 长度,
                  ag_error *错误);
int 保存配置(const ag_config *配置, const char *路径, ag_error *错误);
char *序列化配置(const ag_config *配置, ag_error *错误);

/* Agent 配置插件：持有进程配置的读写入口，通过插件接口暴露。
 *
 * 消费方必须是启用了 agent.config 依赖的插件上下文；组合根不是
 * 插件上下文，启动时直接写入进程配置服务（config_service.h）。
 *
 * 取 返回稳定指针：原地更新时旧字段延迟回收，读到的配置在运行时销毁前
 * 保持有效。设置会先经过 Agent 域注册的检查（活动 Agent 时拒绝更换
 * Provider/Session/Agent 循环）。 */
extern const char *const 代理配置依赖[];

#define 代理配置插件标识 "agent.config"
#define 代理配置接口标识 "agent.config"

typedef bool (*ag_agent_config_check_fn)(const ag_config *旧配置,
                                         const ag_config *新配置,
                                         char *原因, size_t 容量, void *用户);

typedef struct ag_agent_config_ops {
    const ag_config *(*取)(void *状态);
    int (*设置)(void *状态, const ag_config *配置, ag_error *错误);
    int (*添加检查)(void *状态, ag_agent_config_check_fn 检查, void *用户,
                   ag_error *错误);
    void (*移除检查)(void *状态, void *用户);
} ag_agent_config_ops;

typedef struct ag_agent_config_binding {
    const ag_agent_config_ops *操作;
    void *状态;
} ag_agent_config_binding;

typedef struct 代理配置取参数 {
    const ag_config *配置;
} 代理配置取参数;

typedef struct 代理配置设置参数 {
    const ag_config *配置;
} 代理配置设置参数;

typedef struct 代理配置检查参数 {
    ag_agent_config_check_fn 检查;
    void *用户;
} 代理配置检查参数;

typedef struct 代理配置移除检查参数 {
    void *用户;
} 代理配置移除检查参数;

static inline int 代理配置取调用(const void *接口, void *用户, ag_error *错误)
{
    const ag_agent_config_binding *绑定 =
        (const ag_agent_config_binding *)接口;
    代理配置取参数 *参数 = (代理配置取参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->取 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "agent config interface unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    参数->配置 = 绑定->操作->取(绑定->状态);
    if (!参数->配置) {
        设置错误(错误, AG_ERR_INVALID, "agent config is not initialized");
        return AG_ERR_INVALID;
    }
    return AG_OK;
}

static inline int 代理配置设置调用(const void *接口, void *用户,
                                   ag_error *错误)
{
    const ag_agent_config_binding *绑定 =
        (const ag_agent_config_binding *)接口;
    代理配置设置参数 *参数 = (代理配置设置参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->设置 || !参数 ||
        !参数->配置) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "agent config interface unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->设置(绑定->状态, 参数->配置, 错误);
}

static inline const ag_config *取代理配置(ag_context 调用者)
{
    if (!调用者) {
        return NULL;
    }
    代理配置取参数 参数 = {0};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(调用者, 代理配置插件标识, 代理配置接口标识,
                     代理配置取调用, &参数, &错误) != AG_OK) {
        return NULL;
    }
    return 参数.配置;
}

static inline int 设置代理配置(ag_context 调用者, const ag_config *配置,
                               ag_error *错误)
{
    if (!调用者 || !配置) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent config caller");
        return AG_ERR_INVALID;
    }
    代理配置设置参数 参数 = {.配置 = 配置};
    return 调用插件接口(调用者, 代理配置插件标识, 代理配置接口标识,
                        代理配置设置调用, &参数, 错误);
}

static inline int 代理配置添加检查调用(const void *接口, void *用户,
                                     ag_error *错误)
{
    const ag_agent_config_binding *绑定 =
        (const ag_agent_config_binding *)接口;
    代理配置检查参数 *参数 = (代理配置检查参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->添加检查 || !参数 ||
        !参数->检查) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "agent config check interface unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->添加检查(绑定->状态, 参数->检查, 参数->用户, 错误);
}

static inline int 代理配置移除检查调用(const void *接口, void *用户,
                                     ag_error *错误)
{
    const ag_agent_config_binding *绑定 =
        (const ag_agent_config_binding *)接口;
    代理配置移除检查参数 *参数 = (代理配置移除检查参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->移除检查 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "agent config check interface unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    绑定->操作->移除检查(绑定->状态, 参数->用户);
    return AG_OK;
}

static inline int 添加代理配置检查(ag_context 调用者,
                                  ag_agent_config_check_fn 检查, void *用户,
                                  ag_error *错误)
{
    if (!调用者 || !检查) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent config check");
        return AG_ERR_INVALID;
    }
    代理配置检查参数 参数 = {.检查 = 检查, .用户 = 用户};
    return 调用插件接口(调用者, 代理配置插件标识, 代理配置接口标识,
                        代理配置添加检查调用, &参数, 错误);
}

static inline void 移除代理配置检查(ag_context 调用者, void *用户)
{
    if (!调用者) {
        return;
    }
    代理配置移除检查参数 参数 = {.用户 = 用户};
    ag_error 错误;
    清空错误(&错误);
    (void)调用插件接口(调用者, 代理配置插件标识, 代理配置接口标识,
                        代理配置移除检查调用, &参数, &错误);
}

#ifdef __cplusplus
}
#endif

#endif
