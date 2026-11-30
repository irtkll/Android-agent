#ifndef AGENT_PLUGIN_H
#define AGENT_PLUGIN_H

#include "插件宿主/abi.h"
#include "插件宿主/error.h"
#include "插件宿主/trace.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Agent 能力插件的本地描述符和上下文契约。
 *
 * 通用宿主 ABI 已改为进程插件 + 官方 plugin_host_sdk：宿主不再认识
 * ag_context / ag_plugin_v2，也不再中转插件间调用。这里保留 Agent 能力
 * 插件在进程内部使用的描述符和上下文类型，由 sdk/plugin_client 的官方
 * SDK 适配层解释；跨进程注册和能力调用走 agent.core 依赖边。 */

/* 插件上下文是不透明值句柄；0 表示无效。 */
typedef uint64_t ag_context;

typedef void (*ag_effect_fn)(void *用户);
typedef bool (*ag_hook_fn)(void *用户, const char *事件, void *载荷,
                           ag_error *错误);
typedef void (*ag_trace_observe_fn)(void *用户, const ag_trace_event *事件);

/* 能力插件描述符。依赖/提供/平替的跨进程解析由官方插件元数据
 * （AG_PLUGIN_METADATA_FULL）负责；这里的字段只描述进程内聚合插件的
 * 应用顺序和接口归属。
 *
 * 宿主进程测试会同时包含宿主的内部头，那里有一个仅供进程代理使用的
 * 同名占位结构；包含顺序固定为宿主内部头在前时跳过本地定义，避免同一
 * 翻译单元里重复定义。功能插件不得包含宿主内部头。 */
#ifndef PLUGIN_HOST_KERNEL_MANAGER_INTERNAL_H
typedef struct ag_plugin_v2 {
    uint32_t ABI版本;
    const char *标识;
    const char *名称;
    const char *版本;
    const char *描述;
    /* 需要在应用成功后订阅宿主 trace 广播的插件置 true；订阅由官方
     * 插件 SDK 在主循环启动后发送 observer.add，避免在应用回调里同步
     * 订阅导致 trace 环被灌满。 */
    bool 订阅跟踪;
    const char *配置模式JSON;
    const char *const *依赖; /* NULL-terminated plugin IDs */
    const char *const *可选依赖; /* NULL-terminated plugin IDs */
    const char *const *提供; /* NULL-terminated plugin IDs */
    const char *const *平替; /* NULL-terminated plugin IDs */
    void *用户;
    int (*应用)(ag_context 上下文, const char *配置JSON, ag_error *错误);
} ag_plugin_v2;
#endif

/* 通用插件生命周期事件：注册、启用、停用、卸载。数值与官方 SDK 的
 * 插件SDK_生命周期_* 以及进程生命周期事件线格式一致。 */
#define AG_EVENT_PLUGIN_LIFECYCLE "plugin/lifecycle"
typedef enum ag_plugin_lifecycle_state {
    AG_PLUGIN_LIFECYCLE_REGISTERED = 0,
    AG_PLUGIN_LIFECYCLE_ENABLED,
    AG_PLUGIN_LIFECYCLE_DISABLED,
    AG_PLUGIN_LIFECYCLE_UNLOADED
} ag_plugin_lifecycle_state;

typedef struct ag_plugin_lifecycle_event {
    const char *标识;
    ag_plugin_lifecycle_state 状态;
} ag_plugin_lifecycle_event;

#ifdef __cplusplus
}
#endif

#endif
