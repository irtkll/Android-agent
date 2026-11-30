#ifndef AGENT_CONTEXT_USAGE_H
#define AGENT_CONTEXT_USAGE_H

#include "agent/message.h"
#include "agent/tools.h"
#include "agent/usage.h"

#include <stddef.h>
#include <stdint.h>

void 初始化用量(ag_usage *用量);

/* 轻量 UTF-8 感知估算：ASCII 约 4 字符/token，CJK 约 1 字符/token。 */
int64_t 估算文本令牌(const char *文本, size_t 长度);

/* 按消息角色和工具定义估算上下文构成。 */
void 估算消息列表用量(const ag_message_list *消息列表,
                       const ag_tool_spec *工具列表, size_t 工具数量,
                       ag_usage *用量);

/* 有精确输入 token 时，按估算比例缩放分类，使分类之和等于输入总量。 */
void 归一化分类令牌(ag_usage *用量);

#endif
