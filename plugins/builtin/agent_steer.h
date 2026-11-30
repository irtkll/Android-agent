#ifndef AGENT_STEER_H
#define AGENT_STEER_H

#include "agent/agent.h"

/* ReAct 专用：把用户消息放入运行中 Agent 的注入队列。Agent 不会打断当前
 * HTTP 请求或工具，而是在当前步骤完成后的下一个模型请求前插入消息，继续
 * 同一轮。非 ReAct 代理返回 AG_ERR_UNSUPPORTED，调用方可退回排队。 */
int ReAct注入用户消息(ag_agent *代理, const char *文本,
                     const ag_attachment *附件, size_t 附件数量,
                     ag_error *错误);

#endif
