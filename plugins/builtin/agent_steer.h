#ifndef AGENT_STEER_H
#define AGENT_STEER_H

#include "agent/agent.h"

/* ReAct 专用：把用户消息放入运行中 Agent 的注入队列。Agent 不会打断当前
 * HTTP 请求或工具，而是在当前步骤完成后的下一个模型请求前插入消息，继续
 * 同一轮。非 ReAct 代理返回 AG_ERR_UNSUPPORTED，调用方可退回排队。 */
int ReAct注入用户消息(ag_agent *代理, const char *文本,
                     const ag_attachment *附件, size_t 附件数量,
                     ag_error *错误);

/* ReAct 专用：等待当前回合遗留的后台工具收尾，把真实结果写进会话。
 * 返回 true 表示这是 ReAct 代理且调用有效；*有结果 表示本次是否真的有结果
 * 进入会话。调用方（session_runtime 的回合线程）据此用续写哨兵再跑一轮，
 * 让模型看到工具最终结果——对应“回合已结束、后台任务完成后自动续跑”。 */
bool ReAct等待后台任务(ag_agent *代理, bool *有结果);

/* 把工具中途输出追加到对应调用（调用标识形如 "会话标识/call_id"）的 Agent。
 * core 子插件不能注册 trace 观察器，由外部观察者（observe）转发到这里。 */
void ReAct追加工具输出(const char *调用标识, const char *数据, size_t 长度);

/* 列出本会话的后台工具调用（含已完成的最近记录），供 UI 后台任务面板
 * 展示。返回 yyjson 数组字符串。 */
char *ReAct列出工具输出(const char *工作区, const char *会话标识,
                        ag_error *错误);

#endif
