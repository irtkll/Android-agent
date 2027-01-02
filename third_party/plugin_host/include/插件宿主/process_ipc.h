#ifndef PLUGIN_HOST_PROCESS_IPC_H
#define PLUGIN_HOST_PROCESS_IPC_H

#include "插件宿主/abi.h"
#include "插件宿主/error.h"

#include <stdalign.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 进程插件 IPC：每 runner 一块共享区；命令环 host -> runner，响应环
 * runner -> host。每个 runner 有自己独享的完成位图（内嵌在控制区）；
 * 所有 runner 共用一个可 poll 的唤醒 pipe，它只负责叫醒宿主。futex 只
 * 保留给睡眠唤醒/测试。宿主生产代码不使用自旋、futex_waitv、epoll、
 * eventfd 或 socket 回退；runner/SDK 的事件环等待使用 futex_waitv。 */

#define 进程IPC_魔数 0x41475049u /* AGPI */
#define 进程IPC_环容量 1024u
#define 进程IPC_项大小 24u
#define 进程IPC_区容量 (2u * 1024u * 1024u)
#define 进程IPC_控制大小 4096u
#define 进程IPC_宿主项偏移 进程IPC_控制大小
#define 进程IPC_宿主区偏移 \
    (进程IPC_宿主项偏移 + 进程IPC_环容量 * 进程IPC_项大小)
#define 进程IPC_子项偏移 (进程IPC_宿主区偏移 + 进程IPC_区容量)
#define 进程IPC_子区偏移 \
    (进程IPC_子项偏移 + 进程IPC_环容量 * 进程IPC_项大小)
#define 进程IPC_总大小 (进程IPC_子区偏移 + 进程IPC_区容量)
#define 进程IPC_完成位数量 128u

typedef enum 进程消息类型 {
    进程消息_空 = 0,
    进程消息_描述符 = 1,
    进程消息_应用 = 2,
    进程消息_就绪 = 3,
    进程消息_停止 = 4,
    进程消息_错误 = 5,
    /* 通用方法转发：载荷是 16B 紧凑调用头 + 变长字段 + 主体字节。
     * 宿主只按插件 ID/接口/方法分发，不解析主体。 */
    进程消息_方法调用 = 6,
    进程消息_方法结果 = 7
} 进程消息类型;

typedef enum 进程状态 {
    进程状态_启动 = 0,
    进程状态_失败 = 1,
    进程状态_停止 = 2
} 进程状态;

/* 24 字节固定项。文本/JSON 数据放在 arena，用 偏移/长度 描述。 */
typedef struct 进程项 {
    uint64_t 调用标识;
    uint32_t 类型;
    int32_t 状态;
    uint32_t 主偏移;
    uint32_t 主长度;
} 进程项;

_Static_assert(sizeof(进程项) == 进程IPC_项大小, "进程项必须是 24 字节");

/* 一个方向一套 SPSC 队列。头/尾是绝对索引，区头/区尾是 arena 的绝对
 * 字节索引。队列几何由编译期常量决定，不放进共享内存，插件无法改写
 * 宿主使用的容量/偏移。没有锁，也没有自旋等待。 */
typedef struct 进程队列 {
    alignas(64) _Atomic uint64_t 头;
    alignas(64) _Atomic uint64_t 尾;
    alignas(64) _Atomic uint32_t 序号;
    alignas(64) _Atomic uint32_t 等待;
    alignas(64) _Atomic uint64_t 区头;
    alignas(64) _Atomic uint64_t 区尾;
    uint8_t 对齐填充[64];
} 进程队列;

/* 完成块。管理器块只由宿主写，位 127 保留给子进程退出/管理事件；
 * 每个 runner 的块内嵌在自己的 IPC 控制区里，由该 runner 独享，位图
 * 只影响自己的代理。 */
typedef struct 进程完成 {
    alignas(64) _Atomic uint32_t 序号;
    alignas(64) _Atomic uint32_t 等待;
    alignas(64) _Atomic uint64_t 位图[2];
    /* 可 poll 的完成唤醒管道：任意 runner 或宿主置位后写 1 字节。
     * 读端由宿主主循环 poll，写端由 runner 继承；管理器块没有 runner
     * 映射，只有宿主自己使用。内嵌块不使用这两个字段。 */
    int 唤醒读;
    int 唤醒写;
} 进程完成;

typedef struct 进程控制 {
    uint32_t 魔数;
    uint32_t 版本; /* 必须等于 AG_PLUGIN_ABI_VERSION */
    _Atomic uint32_t 状态;
    进程队列 宿主队列; /* host -> runner */
    进程队列 子队列;   /* runner -> host */
    /* 宿主控制的 trace 转发开关；插件进程只读，不修改。 */
    alignas(64) _Atomic uint32_t 跟踪转发;
    /* 依赖边在途操作计数：插件边发送/接收在触碰共享队列前后增减。
     * 宿主重置边控制块前必须等它归零；停止/失败状态已经阻止新的操作，
     * 这个计数只覆盖“已经通过状态检查、正在读写”的临界区。IPC 区的
     * 宿主/runner 不把它用于重置（宿主不会销毁正在使用的 IPC 区）。 */
    alignas(64) _Atomic uint32_t 操作中;
    /* runner 的完成位图与 IPC 共用一个 memfd，不再单独创建完成区。 */
    alignas(64) 进程完成 完成;
} 进程控制;

_Static_assert(sizeof(进程控制) <= 进程IPC_控制大小,
               "进程控制必须放在固定控制区");

typedef struct 进程共享区 {
    void *基址;
    size_t 大小;
    int 描述符;
    进程控制 *控制;
    /* 进程内单预留在途跟踪；不属于共享内存布局。 */
    const 进程队列 *预留队列;
    uint32_t 预留偏移;
    uint32_t 预留长度;
    uint64_t 预留令牌;
} 进程共享区;

typedef struct 进程完成区 {
    void *基址;
    size_t 大小;
    int 描述符;
    进程完成 *完成;
    /* 宿主/runner 私有的 fd 副本；共享块里的同名字段只用于 fork 继承时
     * 发现写端，运行期不再被宿主信任。 */
    int 唤醒读;
    int 唤醒写;
    /* 完成块内嵌在 IPC 控制区：完成指针借用 IPC 映射，销毁时不 unmap、
     * 不关闭 fd，也不回写共享块字段。 */
    bool 内嵌;
} 进程完成区;

int 进程共享区_创建(进程共享区 **输出, ag_error *错误);
/* 只创建 memfd 并写好控制块，不在宿主映射 arena；用于宿主不参与数据
 * 读写的依赖边。销毁函数接受未映射的区（基址为空）。 */
int 进程共享区_创建不映射(进程共享区 **输出, ag_error *错误);
/* 映射传入的 memfd。函数总是接管描述符：成功时归区所有、由销毁关闭；
 * 失败时由本函数关闭，调用方失败后不得再使用或关闭它。 */
int 进程共享区_映射(int 描述符, 进程共享区 **输出, ag_error *错误);
void 进程共享区_销毁(进程共享区 *区);
bool 进程共享区_验证(const 进程共享区 *区, ag_error *错误);

/* 创建带唤醒 pipe 的完成区（管理器用）。
 * 创建仅内存的完成区供测试/独立使用：它只有自己的位图 memfd，没有
 * pipe；runner 的完成块已内嵌在 IPC 控制区，不再走这个函数。 */
int 进程完成区_创建(进程完成区 **输出, ag_error *错误);
/* 测试/独立 runner 高级用法：只创建内嵌完成位图，不拥有唤醒 pipe。 */
int 进程完成区_创建仅内存(进程完成区 **输出, ag_error *错误);
/* runner 侧：完成位图内嵌在已映射的 IPC 控制区里，不再单独映射 fd。 */
int 进程完成区_指向内嵌(进程共享区 *区, 进程完成区 **输出,
                        ag_error *错误);
void 进程完成区_销毁(进程完成区 *区);

bool 进程队列_出队(进程共享区 *区, 进程队列 *队列, 进程项 *输出);
bool 进程队列_有数据(const 进程队列 *队列);
/* 头/尾由对端可写：消费/发送前校验记账范围。返回 false 表示对端写坏
 * 或队列未初始化；调用方必须把它当成该 runner 的确定失败，不能继续
 * 循环消费。 */
bool 进程队列_记账有效(const 进程队列 *队列);
void 进程队列_唤醒(进程队列 *队列);
/* 返回 false 表示超时或 futex 被信号打断；调用方应复查队列。 */
bool 进程队列_等待(进程队列 *队列, int 超时毫秒);

typedef struct 进程区段 {
    const void *数据;
    uint32_t 长度;
} 进程区段;


/* 生产者发送入口：一次完成“检查队列/arena 空位 + 写 arena + 入队 +
 * 唤醒”。成功时用段总长写入 项.主偏移/主长度；失败不改变队列和 arena。 */
bool 进程队列_发送(进程共享区 *区, 进程队列 *队列, const 进程项 *项,
                   const 进程区段 *段, size_t 段数);

/* 生产者预留一段连续 arena 空间，让调用方直接写入，不再经过私有缓冲；
 * 预留不推进队列/arena 尾，提交时才推进并入队/唤醒。单生产者模型。
 * 调用方必须保证同一进程内每个共享区同时只有一个预留在途：上一次提交/
 * 取消之前再次预留会失败。提交长度不得超过预留长度；两者不一致时只按
 * 提交长度推进 arena。预留要求这段空间在 arena 内连续；做不到时返回
 * false。
 * 令牌 是预留时的完整 arena 尾；提交必须带回同一个令牌，期间任何
 * 其他发送都会让令牌失配、提交被拒绝。 */
bool 进程队列_预留(进程共享区 *区, 进程队列 *队列, uint32_t 长度,
                   uint32_t *偏移, void **指针, uint64_t *令牌);
bool 进程队列_提交(进程共享区 *区, 进程队列 *队列, const 进程项 *项,
                   uint32_t 偏移, uint32_t 长度, uint64_t 令牌);
/* 取消当前预留在途状态；提交失败/放弃时调用。没有匹配预留时无操作。 */
void 进程队列_取消预留(进程共享区 *区, 进程队列 *队列);
bool 进程区_读(进程共享区 *区, 进程队列 *队列, uint32_t 偏移,
               uint32_t 长度, void *输出);
/* 返回连续 payload 的直接指针；跨 wrap 返回 NULL。 */
const void *进程区_直接(进程共享区 *区, 进程队列 *队列,
                        uint32_t 偏移, uint32_t 长度);
/* 释放消费过的 payload。返回 false 表示长度超过队列当前未释放字节数
 * （或 arena 记账已损坏），调用方应把对端判为协议错误而不是继续使用。 */
bool 进程区_释放(进程共享区 *区, 进程队列 *队列, uint32_t 长度);

/* 置位完成位图；宿主和 runner 应使用这个入口。标识必须小于
 * 进程IPC_完成位数量，越界返回 false。合法标识总是置位并返回 true；
 * 没有唤醒写 fd 时只置位、不写 pipe。 */
bool 进程完成_通知_区(进程完成区 *区, uint32_t 标识);
/* 一次取走并清零两个位图字；返回后逐位处理，处理期间新通知会重新置位。 */
void 进程完成_取并清(进程完成 *完成, uint64_t 输出[2]);

/* arena 环形拷贝：偏移到区尾的部分先拷，剩余从区头继续。宿主的事件广播、
 * IPC 读和 SDK 事件读共用同一份实现。 */
static inline void 进程区_环形写(uint8_t *区, uint32_t 容量, uint32_t 偏移,
                               const void *源, uint32_t 长度)
{
    size_t 第一 = (size_t)容量 - 偏移;
    if (第一 > 长度) {
        第一 = 长度;
    }
    if (第一) {
        memcpy(区 + 偏移, 源, 第一);
    }
    if (长度 > 第一) {
        memcpy(区, (const uint8_t *)源 + 第一, 长度 - 第一);
    }
}

static inline void 进程区_环形读(const uint8_t *区, uint32_t 容量,
                               uint32_t 偏移, void *目标, uint32_t 长度)
{
    size_t 第一 = (size_t)容量 - 偏移;
    if (第一 > 长度) {
        第一 = 长度;
    }
    if (第一) {
        memcpy(目标, 区 + 偏移, 第一);
    }
    if (长度 > 第一) {
        memcpy((uint8_t *)目标 + 第一, 区, 长度 - 第一);
    }
}

#ifdef __cplusplus
}
#endif

#endif
