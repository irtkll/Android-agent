#ifndef IPC_SHARED_H
#define IPC_SHARED_H

#include <stdalign.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 共享内存 IPC 原型：host 与 plugin_runner 映射同一块 memfd。
 * 共享区里只放偏移和原子计数，不放进程内指针。 */

#define IPC_魔数 0x49504331u
#define IPC_版本 1u
#define IPC_环容量 1024u
#define IPC_环项大小 64u
#define IPC_区容量 (2u * 1024u * 1024u)
#define IPC_控制大小 4096u
#define IPC_宿主项偏移 IPC_控制大小
#define IPC_宿主区偏移 (IPC_宿主项偏移 + IPC_环容量 * IPC_环项大小)
#define IPC_子项偏移 (IPC_宿主区偏移 + IPC_区容量)
#define IPC_子区偏移 (IPC_子项偏移 + IPC_环容量 * IPC_环项大小)
#define IPC_总大小 (IPC_子区偏移 + IPC_区容量)
#define IPC_FUTEX_WAITV_MAX 128u

/* 与 Linux struct futex_waitv 同布局；用于 futex_waitv(2)。 */
typedef struct futex等待项 {
    uint64_t 值;
    uint64_t 地址;
    uint32_t 标志;
    uint32_t 保留;
} futex等待项;

typedef enum 等待模式 {
    等待_自旋 = 0,
    等待_FUTEX,
    等待_全局FUTEX,
    等待_IOURING_FUTEX,
    等待_IOURING_POLL,
    等待_EPOLL,
} 等待模式;

typedef enum 操作码 {
    操作_空 = 0,
    操作_乒乓,
    操作_调用,
    操作_启动,
    操作_事件,
    操作_慢调用,
    操作_崩溃,
    操作_停止,
} 操作码;

typedef enum 子进程状态 {
    子进程_未就绪 = 0,
    子进程_就绪 = 1,
    子进程_已退出 = 2,
    子进程_失败 = 3,
} 子进程状态;

typedef struct 命令项 {
    uint64_t 调用标识;
    uint32_t 操作码;
    uint32_t 参数偏移;
    uint32_t 参数长度;
    uint32_t 结果偏移;
    uint32_t 结果长度;
    int32_t 状态;
    uint32_t 标志;
    uint8_t 保留[28];
} 命令项;

_Static_assert(sizeof(命令项) == IPC_环项大小, "命令项必须是 64 字节");

/* 一个方向一套队列：头/尾是绝对索引，区头/区尾是 arena 的绝对字节索引。 */
typedef struct 队列状态 {
    alignas(64) _Atomic uint64_t 头;   /* 消费者推进 */
    alignas(64) _Atomic uint64_t 尾;   /* 生产者推进 */
    alignas(64) _Atomic uint32_t 序号; /* futex 唤醒序号 */
    alignas(64) _Atomic uint32_t 等待; /* 消费者是否已准备睡眠 */
    alignas(64) _Atomic uint64_t 区头; /* arena 消费者推进 */
    alignas(64) _Atomic uint64_t 区尾; /* arena 生产者推进 */
    uint32_t 容量;
    uint32_t 区容量;
    uint32_t 项偏移;
    uint32_t 区偏移;
    uint8_t 保留[64];
} 队列状态;

typedef struct 共享控制 {
    uint32_t 魔数;
    uint32_t 版本;
    _Atomic uint32_t 状态;
    _Atomic int32_t 退出码;
    _Atomic uint64_t 下一代调用;
    uint64_t 保留0;
    队列状态 宿主队列; /* host -> child */
    队列状态 子队列;   /* child -> host */
    uint8_t 保留1[64];
} 共享控制;

typedef struct 共享区 {
    void *基址;
    size_t 大小;
    int 描述符;
    共享控制 *控制;
} 共享区;

/* 单个全局完成 futex：所有 runner 共享；host 只等这一个。 */
typedef struct 共享完成 {
    alignas(64) _Atomic uint32_t 序号;
    alignas(64) _Atomic uint32_t 等待;
    alignas(64) _Atomic uint64_t 位图[2]; /* runner_id -> bit */
} 共享完成;

static inline 命令项 *队列_项地址(共享区 *区, 队列状态 *队列,
                                  uint64_t 索引)
{
    return (命令项 *)((uint8_t *)区->基址 + 队列->项偏移) +
           (索引 & (uint64_t)(队列->容量 - 1u));
}

static inline uint8_t *队列_区地址(共享区 *区, 队列状态 *队列)
{
    return (uint8_t *)区->基址 + 队列->区偏移;
}

static inline bool 队列_有数据(队列状态 *队列)
{
    return atomic_load_explicit(&队列->头, memory_order_relaxed) !=
           atomic_load_explicit(&队列->尾, memory_order_acquire);
}

#endif
