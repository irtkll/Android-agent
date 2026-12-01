#define _GNU_SOURCE 1

#include "ipc_ring.h"

#include "ipc_uring.h"

#include <errno.h>
#include <linux/futex.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* 默认不空转；--spin=N 仅用于延迟实验。 */
#define IPC_自旋次数 0u

static _Atomic uint32_t 队列自旋次数 = IPC_自旋次数;

void 设置队列自旋次数(uint32_t 次数)
{
    atomic_store_explicit(&队列自旋次数, 次数, memory_order_release);
}

#ifndef SYS_futex_waitv
#define SYS_futex_waitv 449
#endif

static void 设置错误(char *错误, size_t 容量, const char *格式, ...)
{
    if (!错误 || 容量 == 0) {
        return;
    }
    va_list 参数;
    va_start(参数, 格式);
    vsnprintf(错误, 容量, 格式, 参数);
    va_end(参数);
}

static inline void 处理器暂停(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause");
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#else
    __asm__ __volatile__("" ::: "memory");
#endif
}

uint64_t 当前纳秒(void)
{
    struct timespec 时间;
    clock_gettime(CLOCK_MONOTONIC_RAW, &时间);
    return (uint64_t)时间.tv_sec * 1000000000ull + (uint64_t)时间.tv_nsec;
}

static void 时间规格(int 超时毫秒, struct timespec *时间)
{
    if (超时毫秒 < 0) {
        return;
    }
    时间->tv_sec = 超时毫秒 / 1000;
    时间->tv_nsec = (long)(超时毫秒 % 1000) * 1000000L;
}

static bool 容量是二的幂(uint32_t 值)
{
    return 值 != 0 && (值 & (值 - 1u)) == 0;
}

共享区 *共享区_创建(size_t *总大小, int *描述符, char *错误,
                     size_t 错误容量)
{
    int fd = (int)syscall(SYS_memfd_create, "ipc-proto", 0);
    if (fd < 0) {
        设置错误(错误, 错误容量, "memfd_create: %s", strerror(errno));
        return NULL;
    }
    if (ftruncate(fd, (off_t)IPC_总大小) != 0) {
        设置错误(错误, 错误容量, "ftruncate: %s", strerror(errno));
        close(fd);
        return NULL;
    }
    void *基址 = mmap(NULL, IPC_总大小, PROT_READ | PROT_WRITE,
                      MAP_SHARED, fd, 0);
    if (基址 == MAP_FAILED) {
        设置错误(错误, 错误容量, "mmap: %s", strerror(errno));
        close(fd);
        return NULL;
    }
    共享区 *区 = calloc(1, sizeof(*区));
    if (!区) {
        设置错误(错误, 错误容量, "out of memory");
        munmap(基址, IPC_总大小);
        close(fd);
        return NULL;
    }
    区->基址 = 基址;
    区->大小 = IPC_总大小;
    区->描述符 = fd;
    区->控制 = (共享控制 *)基址;
    if (总大小) {
        *总大小 = IPC_总大小;
    }
    if (描述符) {
        *描述符 = fd;
    }
    return 区;
}

共享区 *共享区_映射(int 描述符, size_t 大小, char *错误,
                     size_t 错误容量)
{
    if (描述符 < 0 || 大小 < IPC_总大小) {
        设置错误(错误, 错误容量, "invalid shared mapping");
        return NULL;
    }
    void *基址 = mmap(NULL, 大小, PROT_READ | PROT_WRITE,
                      MAP_SHARED, 描述符, 0);
    if (基址 == MAP_FAILED) {
        设置错误(错误, 错误容量, "mmap: %s", strerror(errno));
        return NULL;
    }
    共享区 *区 = calloc(1, sizeof(*区));
    if (!区) {
        设置错误(错误, 错误容量, "out of memory");
        munmap(基址, 大小);
        return NULL;
    }
    区->基址 = 基址;
    区->大小 = 大小;
    区->描述符 = 描述符;
    区->控制 = (共享控制 *)基址;
    return 区;
}

void 共享区_销毁(共享区 *区)
{
    if (!区) {
        return;
    }
    if (区->基址 && 区->基址 != MAP_FAILED) {
        munmap(区->基址, 区->大小);
    }
    if (区->描述符 >= 0) {
        close(区->描述符);
    }
    free(区);
}

完成区 *完成区_创建(int *描述符, char *错误, size_t 错误容量)
{
    int fd = (int)syscall(SYS_memfd_create, "ipc-complete", 0);
    if (fd < 0) {
        设置错误(错误, 错误容量, "complete memfd_create: %s",
                 strerror(errno));
        return NULL;
    }
    if (ftruncate(fd, (off_t)sizeof(共享完成)) != 0) {
        设置错误(错误, 错误容量, "complete ftruncate: %s",
                 strerror(errno));
        close(fd);
        return NULL;
    }
    void *基址 = mmap(NULL, sizeof(共享完成), PROT_READ | PROT_WRITE,
                      MAP_SHARED, fd, 0);
    if (基址 == MAP_FAILED) {
        设置错误(错误, 错误容量, "complete mmap: %s", strerror(errno));
        close(fd);
        return NULL;
    }
    完成区 *区 = calloc(1, sizeof(*区));
    if (!区) {
        设置错误(错误, 错误容量, "out of memory");
        munmap(基址, sizeof(共享完成));
        close(fd);
        return NULL;
    }
    区->基址 = 基址;
    区->大小 = sizeof(共享完成);
    区->描述符 = fd;
    区->完成 = (共享完成 *)基址;
    memset(区->完成, 0, sizeof(*区->完成));
    atomic_init(&区->完成->序号, 0);
    atomic_init(&区->完成->等待, 0);
    atomic_init(&区->完成->位图[0], 0);
    atomic_init(&区->完成->位图[1], 0);
    if (描述符) {
        *描述符 = fd;
    }
    return 区;
}

完成区 *完成区_映射(int 描述符, char *错误, size_t 错误容量)
{
    if (描述符 < 0) {
        设置错误(错误, 错误容量, "invalid complete fd");
        return NULL;
    }
    void *基址 = mmap(NULL, sizeof(共享完成), PROT_READ | PROT_WRITE,
                      MAP_SHARED, 描述符, 0);
    if (基址 == MAP_FAILED) {
        设置错误(错误, 错误容量, "complete mmap: %s", strerror(errno));
        return NULL;
    }
    完成区 *区 = calloc(1, sizeof(*区));
    if (!区) {
        设置错误(错误, 错误容量, "out of memory");
        munmap(基址, sizeof(共享完成));
        return NULL;
    }
    区->基址 = 基址;
    区->大小 = sizeof(共享完成);
    区->描述符 = 描述符;
    区->完成 = (共享完成 *)基址;
    return 区;
}

void 完成区_销毁(完成区 *区)
{
    if (!区) {
        return;
    }
    if (区->基址 && 区->基址 != MAP_FAILED) {
        munmap(区->基址, 区->大小);
    }
    if (区->描述符 >= 0) {
        close(区->描述符);
    }
    free(区);
}

void 完成_通知(共享完成 *完成, uint32_t 标识)
{
    if (!完成) {
        return;
    }
    if (标识 < 128) {
        atomic_fetch_or_explicit(&完成->位图[标识 / 64],
                                 1ull << (标识 % 64),
                                 memory_order_release);
    }
    atomic_fetch_add_explicit(&完成->序号, 1, memory_order_release);
    if (atomic_load_explicit(&完成->等待, memory_order_acquire)) {
        (void)syscall(SYS_futex, (uint32_t *)&完成->序号, FUTEX_WAKE,
                      1, NULL, NULL, 0);
    }
}

void 队列_初始化(队列状态 *队列, uint32_t 容量, uint32_t 区容量,
                 uint32_t 项偏移, uint32_t 区偏移)
{
    memset(队列, 0, sizeof(*队列));
    atomic_init(&队列->头, 0);
    atomic_init(&队列->尾, 0);
    atomic_init(&队列->序号, 0);
    atomic_init(&队列->等待, 0);
    atomic_init(&队列->区头, 0);
    atomic_init(&队列->区尾, 0);
    队列->容量 = 容量;
    队列->区容量 = 区容量;
    队列->项偏移 = 项偏移;
    队列->区偏移 = 区偏移;
    if (!容量是二的幂(容量) || !容量是二的幂(区容量)) {
        fprintf(stderr, "ipc: 队列容量必须是 2 的幂\n");
        abort();
    }
}

void 共享区_初始化(共享区 *区)
{
    if (!区 || !区->控制) {
        return;
    }
    memset(区->控制, 0, sizeof(*区->控制));
    区->控制->魔数 = IPC_魔数;
    区->控制->版本 = IPC_版本;
    atomic_init(&区->控制->状态, 子进程_未就绪);
    atomic_init(&区->控制->退出码, 0);
    atomic_init(&区->控制->下一代调用, 1);
    队列_初始化(&区->控制->宿主队列, IPC_环容量, IPC_区容量,
                IPC_宿主项偏移, IPC_宿主区偏移);
    队列_初始化(&区->控制->子队列, IPC_环容量, IPC_区容量,
                IPC_子项偏移, IPC_子区偏移);
}

bool 共享区_验证(共享区 *区, char *错误, size_t 错误容量)
{
    if (!区 || !区->控制) {
        设置错误(错误, 错误容量, "missing shared region");
        return false;
    }
    if (区->控制->魔数 != IPC_魔数 || 区->控制->版本 != IPC_版本) {
        设置错误(错误, 错误容量, "shared region version mismatch");
        return false;
    }
    if (区->控制->宿主队列.容量 != IPC_环容量 ||
        区->控制->子队列.容量 != IPC_环容量) {
        设置错误(错误, 错误容量, "shared ring size mismatch");
        return false;
    }
    return true;
}

bool 队列_入队(共享区 *区, 队列状态 *队列, const 命令项 *项)
{
    uint64_t 尾 = atomic_load_explicit(&队列->尾, memory_order_relaxed);
    uint64_t 头 = atomic_load_explicit(&队列->头, memory_order_acquire);
    if (尾 - 头 >= 队列->容量) {
        return false;
    }
    *队列_项地址(区, 队列, 尾) = *项;
    atomic_store_explicit(&队列->尾, 尾 + 1, memory_order_release);
    atomic_fetch_add_explicit(&队列->序号, 1, memory_order_release);
    return true;
}

bool 队列_出队(共享区 *区, 队列状态 *队列, 命令项 *输出)
{
    uint64_t 头 = atomic_load_explicit(&队列->头, memory_order_relaxed);
    uint64_t 尾 = atomic_load_explicit(&队列->尾, memory_order_acquire);
    if (头 == 尾) {
        return false;
    }
    *输出 = *队列_项地址(区, 队列, 头);
    atomic_store_explicit(&队列->头, 头 + 1, memory_order_release);
    return true;
}

bool 区_写(共享区 *区, 队列状态 *队列, const void *数据, uint32_t 长度,
           uint32_t *偏移)
{
    if (长度 > 队列->区容量) {
        return false;
    }
    uint64_t 尾 = atomic_load_explicit(&队列->区尾, memory_order_relaxed);
    uint64_t 头 = atomic_load_explicit(&队列->区头, memory_order_acquire);
    if (队列->区容量 - (尾 - 头) < 长度) {
        return false;
    }
    uint32_t 位置 = (uint32_t)(尾 & (uint64_t)(队列->区容量 - 1u));
    uint8_t *基 = 队列_区地址(区, 队列);
    size_t 第一 = (size_t)队列->区容量 - 位置;
    if (第一 > 长度) {
        第一 = 长度;
    }
    memcpy(基 + 位置, 数据, 第一);
    if (长度 > 第一) {
        memcpy(基, (const uint8_t *)数据 + 第一, 长度 - 第一);
    }
    atomic_store_explicit(&队列->区尾, 尾 + 长度, memory_order_relaxed);
    if (偏移) {
        *偏移 = 位置;
    }
    return true;
}

void 区_读(共享区 *区, 队列状态 *队列, uint32_t 偏移, uint32_t 长度,
           void *输出)
{
    if (!输出 || 长度 == 0) {
        return;
    }
    if (偏移 >= 队列->区容量 || 长度 > 队列->区容量) {
        memset(输出, 0, 长度);
        return;
    }
    uint8_t *基 = 队列_区地址(区, 队列);
    size_t 第一 = (size_t)队列->区容量 - 偏移;
    if (第一 > 长度) {
        第一 = 长度;
    }
    memcpy(输出, 基 + 偏移, 第一);
    if (长度 > 第一) {
        memcpy((uint8_t *)输出 + 第一, 基, 长度 - 第一);
    }
}

void 区_释放(共享区 *区, 队列状态 *队列, uint32_t 长度)
{
    (void)区;
    if (长度 == 0) {
        return;
    }
    uint64_t 头 = atomic_load_explicit(&队列->区头, memory_order_relaxed);
    atomic_store_explicit(&队列->区头, 头 + 长度, memory_order_release);
}

void 队列_唤醒(队列状态 *队列, int 事件fd, 等待模式 模式)
{
    if (模式 == 等待_FUTEX || 模式 == 等待_IOURING_FUTEX) {
        if (atomic_load_explicit(&队列->等待, memory_order_acquire)) {
            (void)syscall(SYS_futex, (uint32_t *)&队列->序号,
                          FUTEX_WAKE, 1, NULL, NULL, 0);
        }
    } else if (模式 == 等待_IOURING_POLL || 模式 == 等待_EPOLL) {
        事件fd_写(事件fd, 1);
    }
}

bool 队列_等待(队列状态 *队列, 等待器 *等待器, int 事件fd,
              等待模式 模式, int 超时毫秒)
{
    if (队列_有数据(队列)) {
        return true;
    }
    if (模式 == 等待_自旋) {
        uint64_t 开始 = 当前纳秒();
        uint32_t 计数 = 0;
        for (;;) {
            if (队列_有数据(队列)) {
                return true;
            }
            处理器暂停();
            if ((++计数 & 1023u) == 0 && 超时毫秒 >= 0 &&
                (当前纳秒() - 开始) >=
                    (uint64_t)超时毫秒 * 1000000ull) {
                return true;
            }
        }
    }
    if (模式 == 等待_FUTEX) {
        return 队列_等待FUTEX(队列, 超时毫秒);
    }
    if (!等待器) {
        return false;
    }
    return 等待器_等待(等待器, 队列, 事件fd, 超时毫秒);
}

bool 队列_等待FUTEX(队列状态 *队列, int 超时毫秒)
{
    if (队列_有数据(队列)) {
        return true;
    }
    uint32_t 自旋 = atomic_load_explicit(&队列自旋次数,
                                         memory_order_acquire);
    for (uint32_t 索引 = 0; 索引 < 自旋; 索引++) {
        if (队列_有数据(队列)) {
            return true;
        }
        处理器暂停();
    }
    /* 先读序号再设置等待：生产者在两者之间入队时要么被 recheck 看到，
     * 要么会看到等待标志并 futex_wake；不会丢唤醒。 */
    uint32_t 期望 = atomic_load_explicit(&队列->序号, memory_order_acquire);
    atomic_store_explicit(&队列->等待, 1, memory_order_release);
    if (队列_有数据(队列)) {
        atomic_store_explicit(&队列->等待, 0, memory_order_release);
        return true;
    }
    struct timespec 时间;
    struct timespec *时间指针 = NULL;
    if (超时毫秒 >= 0) {
        时间规格(超时毫秒, &时间);
        时间指针 = &时间;
    }
    (void)syscall(SYS_futex, (uint32_t *)&队列->序号, FUTEX_WAIT,
                  期望, 时间指针, NULL, 0);
    atomic_store_explicit(&队列->等待, 0, memory_order_release);
    return true;
}

int 事件fd_创建(void)
{
    return eventfd(0, EFD_NONBLOCK);
}

void 事件fd_写(int fd, uint64_t 值)
{
    if (fd < 0) {
        return;
    }
    uint64_t 一 = 值;
    ssize_t 结果 = write(fd, &一, sizeof(一));
    (void)结果;
}

void 事件fd_读(int fd)
{
    if (fd < 0) {
        return;
    }
    uint64_t 值 = 0;
    for (;;) {
        ssize_t 结果 = read(fd, &值, sizeof(值));
        if (结果 == (ssize_t)sizeof(值) || 结果 >= 0) {
            break;
        }
        if (errno != EINTR) {
            break;
        }
    }
}

int 等待futex数组(futex等待项 *等待, unsigned 数量,
                  const struct timespec *超时)
{
    if (!等待 || 数量 == 0 || 数量 > IPC_FUTEX_WAITV_MAX) {
        errno = EINVAL;
        return -1;
    }
    /* futex_waitv 的内核结构布局与 futex等待项 一致；
     * 64 位 Linux 上 struct timespec 与 __kernel_timespec 布局一致。 */
    return (int)syscall(SYS_futex_waitv, 等待, 数量, 0, 超时,
                        CLOCK_MONOTONIC);
}
