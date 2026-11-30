#ifndef AGENT_AGENT_H
#define AGENT_AGENT_H

#include "agent/config.h"
#include "agent/domain_type.h"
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

/* 续写哨兵：Agent 循环识别它并续写最后一条可继续的 assistant 消息。
 * 必须拆成两个字符串字面量，否则 \x01A 会被当成一个十六进制转义。 */
#define AGENT_CONTINUE_TEXT "\x01" "AGENT_CONTINUE"

typedef enum ag_event_type {
    AG_EV_TURN_START = 0,
    AG_EV_TEXT_DELTA,
    AG_EV_REASONING_DELTA,
    AG_EV_TOOL_START,
    AG_EV_TOOL_END,
    AG_EV_USAGE,
    AG_EV_TURN_END,
    AG_EV_ERROR,
    AG_EV_CANCELLED,
    /* 一个模型请求卡片结束时的事件；耗时毫秒为从步骤开始到模型响应
     * 结束的墙钟时间，不含工具执行。追加在末尾，保持既有枚举值不变。 */
    AG_EV_STEP_END,
    /* 可重试的模型请求失败，准备退避后重试；文本为给用户的状态说明。 */
    AG_EV_RETRY
} ag_event_type;

/* Event strings are borrowed and only valid for the duration of the callback. */
typedef struct ag_event {
    ag_event_type 类型;
    int 步数;
    const char *文本;
    const char *工具名称;
    const char *工具参数;
    const char *工具结果;
    const char *工具调用标识;
    int64_t 耗时毫秒;
    bool 是错误;
    ag_usage 用量;
} ag_event;

typedef void (*ag_event_cb)(void *用户, const ag_event *事件);

/* Return true to allow a mutating tool call. Called on the agent thread.
 * On denial the callback may put a user message in 用户消息; the agent then
 * returns it to the model as part of the tool result. */
typedef bool (*ag_permission_cb)(void *用户, const ag_tool_spec *工具,
                                 const char *参数JSON,
                                 char *用户消息, size_t 消息容量);

typedef struct ag_agent ag_agent;

typedef struct ag_agent_ops {
    int (*运行)(ag_agent *代理, const char *用户文本, ag_error *错误);
    int (*运行带附件)(ag_agent *代理, const char *用户文本,
                     const ag_attachment *附件, size_t 附件数量,
                     ag_error *错误);
    void (*取消)(ag_agent *代理);
    bool (*取消检查)(const ag_agent *代理);
    void (*重置)(ag_agent *代理);
    const ag_message_list *(*消息列表)(const ag_agent *代理);
    int (*压缩)(ag_agent *代理, ag_error *错误);
    int (*分叉)(ag_agent *代理, const char *名称, char *输出,
                size_t 容量, ag_error *错误);
    void (*销毁)(ag_agent *代理);
    /* 只进会话历史投影、不进入模型消息列表的界面事件（如 diff）。 */
    int (*追加界面事件)(ag_agent *代理, const char *JSON, ag_error *错误);
} ag_agent_ops;

struct ag_agent {
    const ag_agent_ops *操作;
    void *状态;
    /* 由 agent.domain 设置；销毁代理时注销域内计数。 */
    void (*注销实例)(ag_agent *代理);
};

typedef struct ag_agent_hook_info {
    ag_agent *代理;
    int 步数;
    const char *用户文本;
    const char *错误消息;
} ag_agent_hook_info;

typedef ag_agent *(*ag_agent_factory_fn)(const ag_config *配置,
                                          ag_event_cb 事件回调,
                                          void *事件用户,
                                          ag_permission_cb 权限回调,
                                          void *权限用户,
                                          ag_error *错误);

#ifndef AGENT_DOMAIN_IMPL
int 添加上下文代理循环(ag_agent_domain *域, const char *名称,
                               ag_agent_factory_fn 工厂, ag_error *错误);
const char *取代理循环插件标识(ag_agent_domain *域, const char *名称);

/* Selects the loop from cfg->代理循环名称. */
ag_agent *创建代理(ag_agent_domain *域, ag_event_cb 事件回调,
                                 void *事件用户,
                                 ag_permission_cb 权限回调,
                                 void *权限用户, ag_error *错误);
ag_agent *创建代理带配置(ag_agent_domain *域, const ag_config *配置,
                         ag_event_cb 事件回调, void *事件用户,
                         ag_permission_cb 权限回调, void *权限用户,
                         ag_error *错误);
#endif

int 运行代理(ag_agent *代理, const char *用户文本, ag_error *错误);
int 运行代理带附件(ag_agent *代理, const char *用户文本,
                   const ag_attachment *附件, size_t 附件数量,
                   ag_error *错误);
void 取消代理(ag_agent *代理);
bool 代理已取消(const ag_agent *代理);
void 重置代理(ag_agent *代理);
void 销毁代理(ag_agent *代理);
const ag_message_list *取代理消息(const ag_agent *代理);
int 压缩代理(ag_agent *代理, ag_error *错误);
int 分叉代理(ag_agent *代理, const char *名称, char *输出,
             size_t 容量, ag_error *错误);

#ifdef __cplusplus
}
#endif

#endif
