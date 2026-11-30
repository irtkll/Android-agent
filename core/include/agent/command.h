#ifndef AGENT_COMMAND_H
#define AGENT_COMMAND_H

#include "agent/domain_type.h"
#include "插件宿主/error.h"
#include "agent/plugin.h"
#include "插件宿主/util.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ag_agent ag_agent;

typedef int (*ag_command_execute_fn)(ag_agent_domain *域, ag_agent *代理,
                                     const char *参数, ag_buf *输出,
                                     ag_error *错误);

typedef struct ag_command_spec {
    const char *名称;       /* 不带前导 / */
    const char *描述;
    ag_command_execute_fn 执行;
} ag_command_spec;

#ifndef AGENT_DOMAIN_IMPL
int 添加上下文命令(ag_agent_domain *域, const ag_command_spec *规格,
                   ag_error *错误);
size_t 内核命令数量(ag_agent_domain *域);
const ag_command_spec *取命令(ag_agent_domain *域, size_t 序号);
const ag_command_spec *查找命令(ag_agent_domain *域, const char *名称);
const char *取命令插件标识(ag_agent_domain *域, const char *名称);
int 执行命令(ag_agent_domain *域, const char *名称, ag_agent *代理,
             const char *参数, ag_buf *输出, ag_error *错误);
#endif

#ifdef __cplusplus
}
#endif

#endif
