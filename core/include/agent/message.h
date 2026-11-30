#ifndef AGENT_MESSAGE_H
#define AGENT_MESSAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "agent/usage.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ag_role {
    AG_ROLE_SYSTEM = 0,
    AG_ROLE_USER,
    AG_ROLE_ASSISTANT,
    AG_ROLE_TOOL
} ag_role;

typedef struct ag_tool_call {
    char *标识;
    char *名称;
    char *参数;
} ag_tool_call;

typedef struct ag_attachment {
    char *路径;
    char *MIME;
} ag_attachment;

typedef struct ag_message {
    ag_role 角色;
    char *内容;
    char *推理;
    char *推理签名;
    char *工具调用标识;
    ag_tool_call *工具调用;
    size_t 工具调用数量;
    size_t 工具调用容量;
    ag_attachment *附件;
    size_t 附件数量;
    size_t 附件容量;
    ag_usage 用量;
    bool 有用量;
    int64_t 工具耗时毫秒;
    bool 工具错误;
    char *回合错误;
    bool 可继续;
    bool 可重试; /* 网络/流中断，重启后也应自动续写 */
    bool 模型结束; /* Provider 按 finish_reason/stop_reason 置位 */
    bool 有回合状态;
    /* JSONL 稳定消息标识：流式 journal 与最终消息用它对账，不比较时间。 */
    char *消息标识;
} ag_message;

typedef struct ag_message_list {
    ag_message *项目;
    size_t 长度;
    size_t 容量;
} ag_message_list;

void 初始化消息(ag_message *消息);
void 释放消息(ag_message *消息);

void 初始化消息列表(ag_message_list *列表);
void 释放消息列表(ag_message_list *列表);
void 重置消息列表(ag_message_list *列表);

ag_message *消息列表追加(ag_message_list *列表, ag_role 角色,
                                   const char *内容);
/* Moves ownership of *消息 into the list and resets *消息. */
ag_message *消息列表压入(ag_message_list *列表, ag_message *消息);
ag_tool_call *消息添加工具调用(ag_message *消息, const char *标识,
                                       const char *名称, const char *参数);
ag_attachment *消息添加附件(ag_message *消息, const char *路径,
                                    const char *MIME);
bool 消息设置内容(ag_message *消息, const char *内容);
bool 消息设置推理(ag_message *消息, const char *推理);
bool 消息设置推理签名(ag_message *消息, const char *签名);
bool 消息设置工具调用ID(ag_message *消息, const char *标识);
bool 消息设置标识(ag_message *消息, const char *标识);
const char *角色名称(ag_role 角色);
ag_role 名称转角色(const char *名称);

#ifdef __cplusplus
}
#endif

#endif
