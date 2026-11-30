#ifndef AGENT_CONFIG_SERVICE_H
#define AGENT_CONFIG_SERVICE_H

#include "agent/config.h"
#include "插件宿主/error.h"
#include "agent/plugin.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 进程配置服务只由组合根和 agent.config 插件实现使用；
 * 能力插件通过 agent.config 接口读写配置。
 *
 * 通用宿主不再持有 Agent 配置，也不再定义配置所有权操作；复制/释放
 * 是 Agent SDK 自己的契约，放在这里供组合根和插件实现共用。 */
typedef struct ag_host_config_ops {
    void *(*复制)(const void *配置);
    void (*释放)(void *配置);
} ag_host_config_ops;

extern const ag_host_config_ops 代理配置操作;
typedef bool (*ag_process_config_check_fn)(const void *配置, char *原因,
                                           size_t 容量, void *用户);
void 设置进程配置检查(ag_process_config_check_fn 检查, void *用户);
const void *取进程配置(void);
int 设置进程配置(const void *配置, const ag_host_config_ops *配置操作,
                  ag_error *错误);
void 清除进程配置(void);

#ifdef __cplusplus
}
#endif

#endif
