#ifndef PLUGIN_HOST_PROCESS_PLUGIN_H
#define PLUGIN_HOST_PROCESS_PLUGIN_H

#include "插件宿主/abi.h"
#include "插件宿主/export.h"
#include "插件宿主/process_ipc.h"
#include "插件宿主/process_protocol.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 进程插件 .so 必须导出的唯一入口。宿主通过 --plugin-runner 模式
 * exec 出独立 runner，由 runner dlopen(RTLD_NOW | RTLD_LOCAL) 后按这个
 * 名字 dlsym，并同步调用；函数必须在整个插件生命周期内阻塞，返回 0
 * 表示正常退出。
 *
 * 握手顺序：
 *   1. 映射 IPC描述符 指向的共享区，校验共享区版本；完成位图就在该
 *      控制区里（进程完成区_指向内嵌）；
 *   2. 向 就绪描述符 写入 1 字节；
 *   3. 发送 进程消息_描述符（进程描述符.ABI版本 = AG_PLUGIN_ABI_VERSION）；
 *   4. 等待 进程消息_应用，回复 进程消息_就绪；
 *   5. 处理 进程消息_方法调用 / 进程消息_停止。
 *
 * 完成位图内嵌在 IPC 控制区；完成唤醒描述符是共享唤醒写端。通知时
 * 设置自己的完成位并写唤醒端，不要读取共享完成块里的 fd 字段。
 *
 * 插件 .so 还必须用 AG_PLUGIN_METADATA(...) 或 AG_PLUGIN_METADATA_FULL(...)
 * 导出 ag_plugin_metadata。宿主目录扫描和显式加载用它读取 ID；完整形式
 * 还带依赖图，宿主可在 spawn 前读取。 */
#define AG_PROCESS_PLUGIN_ENTRY "插件客户端_运行"

#define AG_PROCESS_PLUGIN_MAX_EDGES 32u
/* 宿主每个 runner 最多接受的不同 hook 事件名数量；SDK 用它计算事件环
 * 订阅槽容量（再加 observer/trace 与 lifecycle 两个全局 topic）。 */
#define AG_PROCESS_PLUGIN_MAX_HOOKS 64u

typedef struct ag_process_plugin_edge {
    int 描述符;
    uint32_t 角色;
    const char *对端;
} ag_process_plugin_edge;

/* 运行期追加依赖边：宿主在 runner 已经启动后，通过事件 fd socket 把新的
 * 边 memfd 发过去。消息类型和事件广播通知共用同一个 socket，SDK 按
 * 消息类型分派。状态非 AG_OK 时 描述符 为 -1，用于回复建边失败。 */
#define 进程边_通知类型 2u
typedef struct 进程边通知 {
    uint32_t 消息类型; /* 进程边_通知类型 */
    int32_t 状态;
    uint32_t 索引;
    uint32_t 角色;
    /* 对端 是实际提供者 ID；请求 是插件最初请求的需求名，SDK 用它匹配
     * 自己的建边等待。 */
    char 对端[进程调用_标识最大];
    char 请求[进程调用_标识最大];
} 进程边通知;

typedef struct ag_process_plugin_host {
    uint32_t ABI版本;
    uint32_t 结构大小;
    int IPC描述符;
    int 完成唤醒描述符;
    int 就绪描述符;
    /* 事件环 fd 传递 socket；hook 订阅时宿主把对应事件广播 memfd 发来。 */
    int 事件描述符;
    /* 依赖边共享区；每条边只映射给这条边的两个插件。 */
    uint32_t 边数量;
    ag_process_plugin_edge 边[AG_PROCESS_PLUGIN_MAX_EDGES];
} ag_process_plugin_host;

typedef int (*ag_process_plugin_run_fn)(const ag_process_plugin_host *宿主);

/* 由插件 .so 实现；宿主不提供实现。 */
AG_PLUGIN_API int 插件客户端_运行(const ag_process_plugin_host *宿主);

#ifdef __cplusplus
}
#endif

#endif
