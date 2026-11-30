#ifndef AGENT_BUILTIN_DOMAIN_H
#define AGENT_BUILTIN_DOMAIN_H

/* Agent 域插件是工具/Provider/Session/循环/命令的共同宿主。
 * 依赖数组放在头里，插件模块各自持有只读副本，不链接其他插件。 */
static const char *const 代理域依赖[] = {
    "agent.domain", "agent.config", NULL,
};

#endif
