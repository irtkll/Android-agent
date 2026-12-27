#ifndef AGENT_HOST_API_H
#define AGENT_HOST_API_H

/* 插件进程侧的宿主 API 契约。
 *
 * 通用宿主的 host.h 只把上下文/interfaces API 暴露给同进程测试；生产插件
 * 进程由 sdk/plugin_client（或 agent.core 聚合进程的 shim）实现同一组入口。
 * 能力插件只依赖这里的声明，不链接宿主实现。 */

#include "agent/plugin.h"
#include "agent/util_compat.h"
#include "插件宿主/error.h"
#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*ag_plugin_interface_call_fn)(const void *接口, void *用户,
                                           ag_error *错误);

void *取上下文插件用户(ag_context 上下文);
const char *取上下文插件标识(ag_context 上下文);

int 添加上下文接口(ag_context 上下文, const char *接口标识,
                   const void *接口, ag_error *错误);
int 添加上下文清理(ag_context 上下文, ag_effect_fn 函数,
                   void *用户, ag_error *错误);
int 添加上下文钩子(ag_context 上下文, const char *事件,
                   ag_hook_fn 钩子, void *用户, ag_error *错误);
int 添加上下文观察器(ag_context 上下文, const char *标识,
                     ag_trace_observe_fn 函数, void *用户,
                     ag_error *错误);
int 发出事件(ag_context 调用者, const char *事件, void *载荷,
             ag_error *错误);

/* 插件管理控制面：由插件客户端转发到宿主，方法/参数由宿主解释。 */
int 调用插件管理(ag_context 调用者, const char *方法, const char *参数JSON,
                  ag_buf *输出, ag_error *错误);

/* 定向调用其它插件的接口表项；回调在调用方线程执行。 */
int 调用插件接口(ag_context 调用者, const char *需求ID, const char *接口标识,
                  ag_plugin_interface_call_fn 调用, void *用户,
                  ag_error *错误);

/* 临时压低当前线程后续同步插件调用的超时（0 恢复默认 120 秒）。
 * 控制面状态查询用它避免被长工具/繁忙插件拖住自己的分发线程。 */
void 设置插件调用超时(int 超时毫秒);

#ifdef __cplusplus
}
#endif

#endif
