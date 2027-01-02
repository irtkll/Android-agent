#ifndef PLUGIN_HOST_PLUGIN_SDK_H
#define PLUGIN_HOST_PLUGIN_SDK_H

#include "插件宿主/abi.h"
#include "插件宿主/error.h"
#include "插件宿主/export.h"
#include "插件宿主/plugin_metadata.h"
#include "插件宿主/process_ipc.h"
#include "插件宿主/process_plugin.h"
#include "插件宿主/process_protocol.h"
#include "插件宿主/trace.h"
#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 插件端 SDK。SDK 负责 ABI 校验、共享区映射、描述符发送、应用/就绪握手、
 * 命令循环和停止；插件只实现业务回调。
 *
 * 插件 .so 仍然必须用 AG_PLUGIN_METADATA(...) 或
 * AG_PLUGIN_METADATA_FULL(...) 定义 ag_plugin_metadata。SDK 直接根据这份
 * 元数据生成 进程描述符，避免插件再手写一遍 ID/名称/版本/依赖。 */

#define AG_PLUGIN_SDK_VERSION "1.0.0"

/* 生命周期状态与 process_protocol.h 的 进程生命周期事件.状态 数值一致。 */
#define 插件SDK_生命周期_注册 0u
#define 插件SDK_生命周期_启用 1u
#define 插件SDK_生命周期_停用 2u
#define 插件SDK_生命周期_卸载 3u

typedef struct 插件SDK 插件SDK;

/* 一次宿主 -> 插件的方法调用。字符串在回调期间有效，主体指向共享区或
 * SDK 私有缓冲，同样只在回调期间有效；需要保留请自行复制。 */
typedef struct 插件SDK调用 {
    const char *调用者;
    const char *目标;
    const char *接口;
    const char *方法;
    const void *主体;
    size_t 主体长度;
} 插件SDK调用;

/* 依赖边视图。共享区/队列指针在 插件SDK_运行 返回前有效。
 * 角色 0/1 与 ag_process_plugin_edge.角色 一致；发送/接收队列已按角色
 * 配好方向。高级用户可以直接使用 共享区 和队列做零拷贝收发。 */
typedef struct 插件SDK边 {
    uint32_t 索引;
    uint32_t 角色;
    const char *对端;
    进程共享区 *共享区;
    进程队列 *发送队列;
    进程队列 *接收队列;
} 插件SDK边;

/* 应用回调：配置文本是宿主下发的 JSON 字符串，已补 NUL。返回 AG_OK
 * 表示应用成功；其它状态会作为 进程消息_就绪 的状态发给宿主。成功后
 * 可以通过 插件SDK_配置 取到同一份配置。 */
typedef int (*插件SDK应用函数)(插件SDK *sdk, void *用户,
                              const char *配置, size_t 长度,
                              ag_error *错误);

/* 方法回调：回复 初始为空缓冲，回调可以追加响应主体。返回 AG_OK 时
 * SDK 发送 进程消息_方法结果 和 回复；其它状态只发状态。
 * 返回 AG_ERR_UNSUPPORTED 表示未实现该方法。 */
typedef int (*插件SDK方法函数)(插件SDK *sdk, void *用户,
                              const 插件SDK调用 *调用,
                              ag_buf *回复, ag_error *错误);

/* plugin.hook 单向事件。method 是事件名，载荷只在回调期间有效。 */
typedef void (*插件SDK钩子函数)(插件SDK *sdk, void *用户,
                               const char *事件,
                               const void *载荷, size_t 长度);

/* plugin.lifecycle topic 事件；状态值见 插件SDK_生命周期_*。 */
typedef void (*插件SDK生命周期函数)(插件SDK *sdk, void *用户,
                                   uint32_t 状态, const char *标识);

/* plugin.trace 事件；字符串和 data 只在回调期间有效。 */
typedef void (*插件SDK跟踪函数)(插件SDK *sdk, void *用户,
                               const ag_trace_event *事件);

/* 宿主队列空闲且存在依赖边时调用，用于轮询依赖边等非宿主消息。回调应
 * 做非阻塞工作，例如 插件SDK_边接收(边, 0, ...)；SDK 随后最多等 10ms
 * 再复查宿主队列。 */
typedef void (*插件SDK空闲函数)(插件SDK *sdk, void *用户);

typedef void (*插件SDK停止函数)(插件SDK *sdk, void *用户);

/* 插件主动发给宿主的调用收到结果时回调。只有
 * 插件SDK_发送宿主调用 返回的标识会到这里；SDK 内部订阅的结果不回调。 */
typedef void (*插件SDK结果函数)(插件SDK *sdk, void *用户,
                               uint64_t 调用标识, int32_t 状态,
                               const void *主体, size_t 长度);

/* 订阅类型，用于 订阅失败 回调。 */
typedef enum 插件SDK订阅类型 {
    插件SDK订阅_钩子 = 0,
    插件SDK订阅_观察者 = 1,
    插件SDK订阅_生命周期 = 2
} 插件SDK订阅类型;

/* 订阅在自动重试用尽后仍失败时回调；此时该 topic 的事件不会到达。
 * 事件 对钩子订阅是事件名，其它类型为 NULL。回调在 SDK 主循环里执行，
 * 可以重新订阅；不要在这里调用 插件SDK_运行/清理。 */
typedef void (*插件SDK订阅失败函数)(插件SDK *sdk, void *用户,
                                    插件SDK订阅类型 类型,
                                    const char *事件, int32_t 状态);

/* 选项可以整体零初始化。配置模式 为 NULL 时使用 "{}"。
 *
 * 订阅钩子/订阅观察者 在 apply 成功后自动发送 hook.add / observer.add；
 * 这时插件已经注册完成，宿主不会拒绝租约。也可以在运行中手动调用
 * 插件SDK_订阅钩子。 */
typedef struct 插件SDK选项 {
    const char *配置模式;
    const char *const *订阅钩子;
    size_t 订阅钩子数量;
    bool 订阅观察者;

    void *用户;
    插件SDK应用函数 应用;
    插件SDK方法函数 方法;
    插件SDK钩子函数 钩子;
    插件SDK生命周期函数 生命周期;
    插件SDK跟踪函数 跟踪;
    插件SDK空闲函数 空闲;
    插件SDK停止函数 停止;
    插件SDK结果函数 结果;
    插件SDK订阅失败函数 订阅失败;
} 插件SDK选项;

/* 运行完整插件生命周期，直到宿主发送停止或发生无法恢复的协议错误。
 * 返回 0 表示正常停止；非 0 表示插件进程应退出。错误 可为 NULL。 */
int 插件SDK_运行(const ag_process_plugin_host *宿主,
                 const 插件SDK选项 *选项, ag_error *错误);

const char *插件SDK_标识(const 插件SDK *sdk);
/* 当前应用配置；尚未应用时返回 "{}"。指针在下一次应用或运行返回前有效。 */
const char *插件SDK_配置(const 插件SDK *sdk);
const char *插件SDK_配置模式(const 插件SDK *sdk);
进程共享区 *插件SDK_共享区(插件SDK *sdk);
进程完成区 *插件SDK_完成区(插件SDK *sdk);
uint32_t 插件SDK_边数量(const 插件SDK *sdk);

/* 首次取边时映射该边的共享区，之后返回缓存视图。 */
bool 插件SDK_取边(插件SDK *sdk, uint32_t 索引, 插件SDK边 *输出,
                 ag_error *错误);
bool 插件SDK_按对端取边(插件SDK *sdk, const char *对端,
                       插件SDK边 *输出, ag_error *错误);

/* 低层发送：类型/调用标识/状态由调用方给出。主机协议的高级用法；
 * 普通插件应使用 插件SDK_回复 / 插件SDK_发送宿主调用。 */
bool 插件SDK_发送(插件SDK *sdk, uint32_t 类型, uint64_t 调用标识,
                 int32_t 状态, const void *数据, uint32_t 长度);
bool 插件SDK_回复(插件SDK *sdk, uint64_t 调用标识, int32_t 状态,
                 const void *数据, uint32_t 长度);

/* 向宿主发送请求/响应调用（异步）。返回插件侧调用标识，0 表示发送失败。
 * 结果通过 插件SDK选项.结果 回调返回。只接受 management 和
 * hook.add/observer.add/lifecycle.add；hook/trace/未知事件属于单向通知，
 * 必须用 插件SDK_发送宿主通知。接口/方法/主体长度受 process_protocol.h
 * 的字段上限约束。 */
uint64_t 插件SDK_发送宿主调用(插件SDK *sdk, const char *接口,
                            const char *方法, const void *主体,
                            size_t 长度, ag_error *错误);

/* 向宿主发送单向通知（异步、无结果）。宿主不会回 进程消息_方法结果，
 * 因此 选项.结果 不会被触发；用于 hook/trace 等 fire-and-forget 事件。
 * management、hook.add/observer.add/lifecycle.add 必须用
 * 插件SDK_发送宿主调用。发送失败（队列满或参数非法）返回 false。 */
bool 插件SDK_发送宿主通知(插件SDK *sdk, const char *接口,
                         const char *方法, const void *主体,
                         size_t 长度, ag_error *错误);

/* 向宿主发 hook.add / observer.add。通常不需要手动调用：
 * 选项.订阅钩子/订阅观察者 会在 apply 成功后自动发送。
 * 订阅请求被宿主拒绝（hook 数上限、广播 slot 用尽等）时 SDK 自动重试；
 * 重试用尽后写 ERROR 日志，插件可用 插件SDK_订阅完整 查询。 */
bool 插件SDK_订阅钩子(插件SDK *sdk, const char *事件, ag_error *错误);
bool 插件SDK_订阅观察者(插件SDK *sdk, ag_error *错误);
/* 全部订阅是否都已确认（或仍在自动重试）。返回 false 表示有订阅在
 * 重试用尽后仍失败，该 topic 的事件不会再到达。 */
bool 插件SDK_订阅完整(const 插件SDK *sdk);
/* 订阅全局 lifecycle topic。之后所有插件的注册/启用/停用/卸载事件都会
 * 调用 选项.生命周期 回调，载荷里的标识区分来源插件。这个扩展点主要给
 * 插件管理类插件使用；目标插件自己的 ENABLED 不再自动投递，SDK 在 apply
 * 成功后直接自动订阅 hook/observer。 */
bool 插件SDK_订阅生命周期(插件SDK *sdk, ag_error *错误);

/* 依赖边收发。发送会复制数据进边的共享区；接收会复制到 输出（先重置），
 * 然后释放共享区载荷。超时返回 false 且不设置错误；协议/内存错误返回
 * false 并设置错误。需要一个更大的零拷贝窗口时直接使用 插件SDK边 的
 * 共享区和队列调用 process_ipc.h 的 进程队列_预留/提交/直接/释放。 */
bool 插件SDK_边发送(插件SDK *sdk, 插件SDK边 *边,
                   const 进程项 *项, const void *数据, uint32_t 长度);
bool 插件SDK_边接收(插件SDK边 *边, int 超时毫秒, 进程项 *项,
                   ag_buf *输出, ag_error *错误);

/* 边共享区的直接访问辅助；配合 进程队列_出队 使用。 */
const void *插件SDK_边直接(插件SDK边 *边, uint32_t 偏移, uint32_t 长度);
void 插件SDK_边释放(插件SDK边 *边, uint32_t 长度);

#ifdef __cplusplus
}
#endif

#endif
