#ifndef AGENT_PROMPT_H
#define AGENT_PROMPT_H

#include "agent/domain_type.h"
#include "插件宿主/error.h"
#include "agent/plugin.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 动态提示段在每次组装系统提示时调用，返回 malloc 字符串；返回 NULL 或
 * 空串表示本次不贡献内容。实现必须线程安全：不同会话可能并发组装提示。 */
typedef char *(*ag_prompt_context_fn)(void *用户, ag_error *错误);

/* 带会话上下文的动态提示段：组装提示时传入当前线程的工作区和会话标识，
 * 供多会话插件（如 agent.team）按成员注入不同的身份卡。 */
typedef char *(*ag_prompt_context_v2_fn)(void *用户, const char *工作区,
                                        const char *会话标识,
                                        ag_error *错误);

#ifndef AGENT_DOMAIN_IMPL
int 添加上下文提示段(ag_agent_domain *域, const char *名称,
                                   int 顺序, const char *文本,
                                   ag_error *错误);

int 添加上下文动态提示段(ag_agent_domain *域, const char *名称, int 顺序,
                          ag_prompt_context_fn 提供, void *用户,
                          ag_effect_fn 释放, ag_error *错误);

int 添加上下文动态提示段上下文(ag_agent_domain *域, const char *名称,
                              int 顺序, ag_prompt_context_v2_fn 提供,
                              void *用户, ag_effect_fn 释放,
                              ag_error *错误);

/* Returns a malloc'ed string containing every registered section, ordered by
 * order then name. Returns an empty string when no section exists. */
char *生成提示文本(ag_agent_domain *域, ag_error *错误);
#endif

#ifdef __cplusplus
}
#endif

#endif
