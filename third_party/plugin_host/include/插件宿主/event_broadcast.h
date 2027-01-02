#ifndef PLUGIN_HOST_EVENT_BROADCAST_H
#define PLUGIN_HOST_EVENT_BROADCAST_H

#include <stdalign.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 按 topic 分开的广播共享区。宿主是唯一生产者，订阅该 topic 的 runner
 * 是多个消费者；payload 只写一次，订阅者用各自游标读取。共享区由宿主
 * 创建，订阅时通过 runner 的事件 fd socket 把 memfd 交给订阅者；没有
 * 订阅者的 runner 不会映射。
 *
 * 布局固定为：控制块、每个订阅者一页游标槽、事件项环、payload arena。
 * 游标槽单独一页，订阅者只映射自己那一页为可写，避免互相改游标。 */
#define 事件广播_魔数 0x41474556u /* AGEV */
#define 事件广播_环容量 1024u
#define 事件广播_项大小 64u
#define 事件广播_区容量 (2u * 1024u * 1024u)
#define 事件广播_最大订阅者 256u
#define 事件广播_名称最大 128u
#define 事件广播_控制大小 4096u
#define 事件广播_槽大小 4096u
#define 事件广播_槽偏移 事件广播_控制大小
#define 事件广播_项偏移 \
    (事件广播_槽偏移 + 事件广播_最大订阅者 * 事件广播_槽大小)
#define 事件广播_区偏移 \
    (事件广播_项偏移 + 事件广播_环容量 * 事件广播_项大小)
#define 事件广播_总大小 (事件广播_区偏移 + 事件广播_区容量)

typedef enum 事件广播类型 {
    /* hook：一个事件名一个 topic，订阅者只映射自己订阅的事件名。 */
    事件广播_类型_钩子 = 1,
    /* trace：所有观察者共享一个固定 trace topic。 */
    事件广播_类型_跟踪 = 2,
    /* lifecycle：所有插件共享一个固定 topic，事件载荷带插件 ID；
     * 订阅者通过 lifecycle.add 显式订阅。 */
    事件广播_类型_生命周期 = 3
} 事件广播类型;

typedef struct 事件广播控制 {
    uint32_t 魔数;
    uint32_t 版本; /* 等于 AG_PLUGIN_ABI_VERSION */
    uint32_t 类型; /* 事件广播类型 */
    uint32_t 环容量;
    uint32_t 区容量;
    char 事件名[事件广播_名称最大];
    /* 宿主发布事件时递增；订阅者 acquire 读取后消费自己的区间。 */
    alignas(64) _Atomic uint64_t 尾;
    /* futex 字：宿主发布后 FUTEX_WAKE(INT_MAX)，订阅者 futex_wait。 */
    alignas(64) _Atomic uint32_t 序号;
    /* arena 绝对字节位置；只有宿主写。 */
    alignas(64) _Atomic uint64_t 区尾;
    alignas(64) _Atomic uint64_t 区头;
} 事件广播控制;

/* 每个订阅者一页；订阅者只映射自己的页为可写。游标是下一个要读的
 * 事件序号，宿主取所有活跃槽的最小值来回收 arena；等待 是该订阅者
 * 是否睡在事件环 futex 上，宿主用它决定是否 FUTEX_WAKE。槽的活跃
 * 状态只由宿主私有记录维护，不放进共享页。 */
typedef struct 事件广播槽 {
    alignas(64) _Atomic uint64_t 游标;
    alignas(64) _Atomic uint32_t 等待;
    uint8_t 对齐填充[事件广播_槽大小 - 128];
} 事件广播槽;

/* 事件项：payload 在 arena 的偏移/长度；序号用于校验订阅者没有越过
 * 已被覆盖的区间。 */
typedef struct 事件广播项 {
    uint64_t 序号;
    uint32_t 主偏移;
    uint32_t 主长度;
    uint8_t 对齐填充[事件广播_项大小 - 16];
} 事件广播项;

/* 宿主/SDK 的映射视图。槽 指向本订阅者自己的槽页。 */
typedef struct 事件广播区 {
    void *基址;
    size_t 大小;
    int 描述符;
    事件广播控制 *控制;
    事件广播项 *项;
    uint8_t *区;
    事件广播槽 *槽;
    uint32_t 槽位;
} 事件广播区;

/* 宿主通过事件 fd socket 发给 runner 的通知；fd 放在 SCM_RIGHTS 里。 */
#define 事件广播_通知类型 1u
typedef struct 事件广播通知 {
    uint32_t 消息类型; /* 事件广播_通知类型 */
    uint32_t 广播类型; /* 事件广播类型 */
    uint32_t 槽位;
    uint64_t 起始;
    char 事件名[事件广播_名称最大];
} 事件广播通知;

_Static_assert(sizeof(事件广播控制) <= 事件广播_控制大小,
               "事件广播控制块必须放在控制页");
_Static_assert(sizeof(事件广播槽) == 事件广播_槽大小,
               "事件广播槽必须占满一页");
_Static_assert(sizeof(事件广播项) == 事件广播_项大小,
               "事件广播项必须是固定大小");

#endif
