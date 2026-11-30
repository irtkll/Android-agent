#ifndef AGENT_KERNEL_H
#define AGENT_KERNEL_H

#include "agent/agent.h"
#include "agent/command.h"
#include "agent/config.h"
#include "agent/domain.h"
#include "agent/events.h"
#include "agent/host_api.h"
#include "agent/plugin.h"
#include "agent/prompt.h"
#include "agent/provider.h"
#include "agent/session.h"
#include "agent/tools.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Agent 域实现初始化只由 agent.domain 插件的 应用 调用。
 * 能力插件通过 ag_agent_domain 句柄和 agent.domain 接口使用域。 */
int 注册代理域(ag_context 上下文, ag_error *错误);

#ifdef __cplusplus
}
#endif

#endif
