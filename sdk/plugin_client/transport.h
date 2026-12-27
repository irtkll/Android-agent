/* Agent 插件通道：官方 plugin_host_sdk 之上的 Agent 语义适配层。
 *
 * 官方 SDK 负责 runner 握手、描述符、配置应用、宿主方法/钩子/观察器分发
 * 和依赖边映射；这里只做 Agent 需要的事：
 *   - 插件 -> agent.core（或其它依赖方）的同步边调用；
 *   - 宿主管理调用（plugin.management）的同步包装；
 *   - 插件生命周期事件转发到本地钩子；
 *   - Agent 接口表的入站分发。
 *
 * 所有边队列都是 SPSC：同一方向的发送用发送锁串行化，接收只在 SDK 主
 * 线程的 空闲 回调里进行；没有额外线程。 */
#ifndef AGENT_PLUGIN_TRANSPORT_H
#define AGENT_PLUGIN_TRANSPORT_H

#include "agent/plugin.h"
#include "插件宿主/error.h"
#include "插件宿主/plugin_sdk.h"
#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct 插件传输 插件传输;

typedef bool (*传输方法_fn)(void *用户, const char *调用者,
                            const char *接口, const char *方法,
                            const void *主体, size_t 长度, ag_buf *响应,
                            ag_error *错误);
typedef bool (*传输事件_fn)(void *用户, const char *调用者,
                            const char *事件, const void *主体,
                            size_t 长度, ag_error *错误);

/* 创建通道：缓存 SDK、映射依赖边、记录 SDK 主线程。 */
int 传输_创建(插件SDK *sdk, const char *插件标识, 插件传输 **输出,
              ag_error *错误);
void 传输_销毁(插件传输 *传输);

bool 传输_注册接口(插件传输 *传输, const char *接口标识,
                  传输方法_fn 处理, void *用户);
void 传输_设置事件处理(插件传输 *传输, 传输事件_fn 处理, void *用户);

/* 插件是否已经收到 ENABLED；未启用时入站调用返回 AG_ERR_UNSUPPORTED，
 * 宿主订阅延迟到启用后发送。 */
void 传输_设置已启用(插件传输 *传输, bool 已启用);
bool 传输_已启用(const 插件传输 *传输);

/* 同步调用依赖方。目标可以是精确插件 ID 或 agent.core 提供的虚拟 ID；
 * 首次使用时按可选依赖向宿主申请建边并缓存，仍找不到才回退 agent.core。 */
bool 传输_调用(插件传输 *传输, const char *目标, const char *接口,
               const char *方法, const void *请求, size_t 长度,
               ag_buf *响应, int 超时毫秒, ag_error *错误);

/* 单向通知依赖方。 */
bool 传输_通知(插件传输 *传输, const char *目标, const char *接口,
               const char *方法, const void *主体, size_t 长度,
               ag_error *错误);

/* 向宿主发单向通知（plugin.hook / plugin.trace 事件名）。 */
bool 传输_通知宿主(插件传输 *传输, const char *接口, const char *方法,
                   const void *主体, size_t 长度, ag_error *错误);

/* 订阅钩子/观察器；未启用时记录并在 ENABLED 后发送。 */
bool 传输_订阅钩子(插件传输 *传输, const char *事件, ag_error *错误);
bool 传输_订阅观察器(插件传输 *传输, ag_error *错误);

/* 同步插件管理调用。只能在非 SDK 主线程调用；主线程返回 AG_ERR_BUSY。 */
bool 传输_管理调用(插件传输 *传输, const char *方法, const char *参数JSON,
                   ag_buf *输出, ag_error *错误);

/* 官方 SDK 结果回调把宿主方法结果送回等待中的管理调用。 */
void 传输_完成宿主结果(插件传输 *传输, uint64_t 标识, int32_t 状态,
                     const void *主体, size_t 长度);

/* 入站方法调用可以延迟回复：处理器把结果交给工作线程后调用
 * 传输_延迟回复，SDK 分发线程不再自动发送结果；工作线程用
 * 传输_回复调用 发送。当前入站标识 用于把结果和调用对应起来。 */
uint64_t 传输_当前入站标识(插件传输 *传输);
bool 传输_延迟回复(插件传输 *传输);
void 传输_取消延迟(插件传输 *传输, uint64_t 标识);
bool 传输_回复调用(插件传输 *传输, uint64_t 标识, int32_t 状态,
                   const void *数据, size_t 长度);

/* 从所有依赖边取出并处理最多 条目上限 条消息；返回是否处理了数据。
 * 只在 SDK 主线程调用。 */
bool 传输_泵边(插件传输 *传输, int 条目上限);

/* 入站边/宿主调用分发；是事件 表示单向钩子/跟踪通知，不回复。 */
int 传输_处理调用(插件传输 *传输, const char *调用者, const char *接口,
                  const char *方法, const void *主体, size_t 长度,
                  ag_buf *响应, bool *是事件, ag_error *错误);

/* 宿主钩子事件（已由官方 SDK 去掉调用头）。 */
void 传输_分发钩子(插件传输 *传输, const char *事件, const void *载荷,
                   size_t 长度);

/* 生命周期事件：更新启用状态并转发给事件处理/本地钩子。 */
void 传输_分发生命周期(插件传输 *传输, uint32_t 状态, const char *标识);

#ifdef __cplusplus
}
#endif

#endif
