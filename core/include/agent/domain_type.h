#ifndef AGENT_DOMAIN_TYPE_H
#define AGENT_DOMAIN_TYPE_H

/* Agent 域的插件接口类型。实现由 agent.domain 插件提供；
 * 能力插件不链接域实现，只持有域句柄并通过插件接口调用。 */
typedef struct ag_agent_domain ag_agent_domain;

#define 代理域插件标识 "agent.domain"
#define 代理域接口标识 "agent.domain"

#endif
