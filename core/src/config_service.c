/* 进程配置服务：只由组合根和 agent.config 插件使用。
 * 能力插件通过 agent.config 接口访问，不直接链接这个实现。 */
#include "agent/config_service.h"

#include "插件宿主/util.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

static void *代理配置复制(const void *配置)
{
    const ag_config *来源 = (const ag_config *)配置;
    return 来源 ? 复制配置(来源) : NULL;
}

/* 配置更新一律发布完整的新对象，绝不原地改写正在被读者使用的 ag_config。 */
static void 代理配置释放(void *配置)
{
    ag_config *目标 = (ag_config *)配置;
    if (!目标) {
        return;
    }
    释放配置(目标);
    free(目标);
}

const ag_host_config_ops 代理配置操作 = {
    .复制 = 代理配置复制,
    .释放 = 代理配置释放,
};

/* 配置是域插件/组合根的数据，不再存放在内核 runtime 里。进程只保留一个
 * 当前配置指针；旧配置延迟释放，保证并发读者手里的指针仍然有效。 */
static _Atomic(void *) 进程配置;
static _Atomic(const ag_host_config_ops *) 进程配置操作;
static pthread_mutex_t 进程配置锁 = PTHREAD_MUTEX_INITIALIZER;

typedef struct 进程配置退役项 {
    void *配置;
    const ag_host_config_ops *操作;
    struct 进程配置退役项 *下一个;
} 进程配置退役项;

static 进程配置退役项 *进程配置退役列表;

typedef bool (*进程配置检查_fn)(const void *配置, char *原因,
                                 size_t 容量, void *用户);
static _Atomic(进程配置检查_fn) 进程配置检查;
static _Atomic(void *) 进程配置检查用户;

void 设置进程配置检查(进程配置检查_fn 检查, void *用户)
{
    atomic_store_explicit(&进程配置检查用户, 用户, memory_order_release);
    atomic_store_explicit(&进程配置检查, 检查, memory_order_release);
}

const void *取进程配置(void)
{
    return atomic_load_explicit(&进程配置, memory_order_acquire);
}

int 设置进程配置(const void *配置, const ag_host_config_ops *配置操作,
                  ag_error *错误)
{
    if (!配置 || !配置操作 || !配置操作->复制 || !配置操作->释放) {
        设置错误(错误, AG_ERR_INVALID, "invalid process config");
        return AG_ERR_INVALID;
    }
    进程配置检查_fn 检查 =
        atomic_load_explicit(&进程配置检查, memory_order_acquire);
    if (检查) {
        char 原因[256] = {0};
        if (!检查(配置, 原因, sizeof(原因),
                  atomic_load_explicit(&进程配置检查用户,
                                       memory_order_acquire))) {
            设置错误(错误, AG_ERR_BUSY, "%s",
                     原因[0] ? 原因 : "config rejected");
            return AG_ERR_BUSY;
        }
    }
    void *副本 = 配置操作->复制(配置);
    if (!副本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }

    pthread_mutex_lock(&进程配置锁);
    const ag_host_config_ops *旧操作 =
        atomic_load_explicit(&进程配置操作, memory_order_acquire);
    if (旧操作 && 旧操作 != 配置操作) {
        pthread_mutex_unlock(&进程配置锁);
        配置操作->释放(副本);
        设置错误(错误, AG_ERR_INVALID, "process config ops changed");
        return AG_ERR_INVALID;
    }
    void *旧配置 = atomic_load_explicit(&进程配置, memory_order_acquire);
    if (旧配置) {
        进程配置退役项 *退役 =
            分配清零内存(1, sizeof(*退役));
        if (!退役) {
            pthread_mutex_unlock(&进程配置锁);
            配置操作->释放(副本);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        退役->配置 = 旧配置;
        退役->操作 = 旧操作;
        退役->下一个 = 进程配置退役列表;
        进程配置退役列表 = 退役;
    }
    atomic_store_explicit(&进程配置操作, 配置操作, memory_order_release);
    atomic_store_explicit(&进程配置, 副本, memory_order_release);
    pthread_mutex_unlock(&进程配置锁);
    return AG_OK;
}

void 清除进程配置(void)
{
    pthread_mutex_lock(&进程配置锁);
    void *旧配置 = atomic_exchange_explicit(&进程配置, NULL,
                                            memory_order_acq_rel);
    const ag_host_config_ops *旧操作 =
        atomic_load_explicit(&进程配置操作, memory_order_acquire);
    if (旧配置) {
        进程配置退役项 *退役 = 分配清零内存(1, sizeof(*退役));
        if (退役) {
            退役->配置 = 旧配置;
            退役->操作 = 旧操作;
            退役->下一个 = 进程配置退役列表;
            进程配置退役列表 = 退役;
        }
        /* 分配失败时宁可不回收，也不能让并发读者拿到悬空指针。 */
    }
    atomic_store_explicit(&进程配置操作, NULL, memory_order_release);
    /* 清除是运行时销毁/进程退出前的最后一步：此时不再有合法读者，回收
     * 整条退役链，避免每次保存设置永久泄漏一份配置。 */
    进程配置退役项 *待释放 = 进程配置退役列表;
    进程配置退役列表 = NULL;
    pthread_mutex_unlock(&进程配置锁);
    while (待释放) {
        进程配置退役项 *下一个 = 待释放->下一个;
        if (待释放->操作 && 待释放->操作->释放) {
            待释放->操作->释放(待释放->配置);
        }
        free(待释放);
        待释放 = 下一个;
    }
}
