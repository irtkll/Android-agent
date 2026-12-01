#define _GNU_SOURCE 1

#include "ipc_uring.h"

#include "ipc_ring.h"

#include <errno.h>
#include <linux/futex.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <time.h>
#include <unistd.h>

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

static bool 初始化epoll(等待器 *等待器, char *错误, size_t 错误容量)
{
    if (等待器->事件fd < 0) {
        设置错误(错误, 错误容量, "epoll 需要 eventfd");
        return false;
    }
    等待器->epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (等待器->epoll_fd < 0) {
        设置错误(错误, 错误容量, "epoll_create1: %s", strerror(errno));
        return false;
    }
    struct epoll_event 事件;
    memset(&事件, 0, sizeof(事件));
    事件.events = EPOLLIN;
    事件.data.fd = 等待器->事件fd;
    if (epoll_ctl(等待器->epoll_fd, EPOLL_CTL_ADD, 等待器->事件fd,
                  &事件) != 0) {
        设置错误(错误, 错误容量, "epoll_ctl: %s", strerror(errno));
        close(等待器->epoll_fd);
        等待器->epoll_fd = -1;
        return false;
    }
    等待器->回退EPOLL = true;
    return true;
}

等待器 *等待器_创建(等待模式 模式, int 事件fd, bool *支持io_uring,
                     char *错误, size_t 错误容量)
{
    if (支持io_uring) {
        *支持io_uring = false;
    }
    等待器 *等待器 = calloc(1, sizeof(*等待器));
    if (!等待器) {
        设置错误(错误, 错误容量, "out of memory");
        return NULL;
    }
    等待器->模式 = 模式;
    等待器->事件fd = 事件fd;
    等待器->epoll_fd = -1;
    if (模式 == 等待_EPOLL) {
        if (!初始化epoll(等待器, 错误, 错误容量)) {
            free(等待器);
            return NULL;
        }
        return 等待器;
    }
    if (模式 != 等待_IOURING_FUTEX && 模式 != 等待_IOURING_POLL) {
        return 等待器;
    }
#if defined(HAVE_LIBURING) && HAVE_LIBURING
    unsigned 尝试[] = {
        IORING_SETUP_COOP_TASKRUN | IORING_SETUP_SINGLE_ISSUER |
            IORING_SETUP_DEFER_TASKRUN,
        IORING_SETUP_COOP_TASKRUN | IORING_SETUP_SINGLE_ISSUER,
        IORING_SETUP_COOP_TASKRUN,
        0u,
    };
    for (size_t 索引 = 0; 索引 < sizeof(尝试) / sizeof(尝试[0]); 索引++) {
        int 结果 = io_uring_queue_init(64, &等待器->环, 尝试[索引]);
        if (结果 == 0) {
            等待器->环已初始化 = true;
            等待器->支持io_uring = true;
            if (支持io_uring) {
                *支持io_uring = true;
            }
            break;
        }
    }
#endif
    if (!等待器->环已初始化) {
        if (模式 == 等待_IOURING_FUTEX) {
            等待器->回退FUTEX = true;
        } else if (!初始化epoll(等待器, 错误, 错误容量)) {
            等待器_销毁(等待器);
            return NULL;
        }
    }
    if (getenv("IPC_DEBUG")) {
        fprintf(stderr,
                "[waiter] mode=%d io_uring=%d fallback_futex=%d "
                "fallback_epoll=%d\n",
                (int)模式, (int)等待器->支持io_uring,
                (int)等待器->回退FUTEX,
                (int)等待器->回退EPOLL);
    }
    return 等待器;
}

void 等待器_销毁(等待器 *等待器)
{
    if (!等待器) {
        return;
    }
#if defined(HAVE_LIBURING) && HAVE_LIBURING
    if (等待器->环已初始化) {
        io_uring_queue_exit(&等待器->环);
        等待器->环已初始化 = false;
    }
#endif
    if (等待器->epoll_fd >= 0) {
        close(等待器->epoll_fd);
    }
    free(等待器);
}

static bool epoll等待(等待器 *等待器, int 超时毫秒)
{
    if (等待器->epoll_fd < 0) {
        return false;
    }
    struct epoll_event 事件;
    int 结果 = epoll_wait(等待器->epoll_fd, &事件, 1, 超时毫秒);
    if (结果 < 0) {
        return false;
    }
    if (结果 > 0) {
        事件fd_读(等待器->事件fd);
    }
    return true;
}

#if defined(HAVE_LIBURING) && HAVE_LIBURING
static int 提交并等待(等待器 *等待器, int 超时毫秒,
                      struct io_uring_cqe **输出)
{
    int 提交 = io_uring_submit(&等待器->环);
    if (提交 < 0) {
        return 提交;
    }
    if (超时毫秒 < 0) {
        return io_uring_wait_cqe(&等待器->环, 输出);
    }
    struct __kernel_timespec 时间;
    时间.tv_sec = 超时毫秒 / 1000;
    时间.tv_nsec = (long)(超时毫秒 % 1000) * 1000000L;
    return io_uring_wait_cqe_timeout(&等待器->环, 输出, &时间);
}
#endif

static bool iouring_futex等待(等待器 *等待器, 队列状态 *队列,
                              int 超时毫秒)
{
#if defined(HAVE_LIBURING) && HAVE_LIBURING
    for (;;) {
        if (队列_有数据(队列)) {
            return true;
        }
        uint32_t 期望 = atomic_load_explicit(&队列->序号,
                                             memory_order_acquire);
        atomic_store_explicit(&队列->等待, 1, memory_order_release);
        if (队列_有数据(队列)) {
            atomic_store_explicit(&队列->等待, 0, memory_order_release);
            return true;
        }
        struct io_uring_sqe *sqe = io_uring_get_sqe(&等待器->环);
        if (!sqe) {
            (void)io_uring_submit(&等待器->环);
            sqe = io_uring_get_sqe(&等待器->环);
            if (!sqe) {
                atomic_store_explicit(&队列->等待, 0,
                                      memory_order_release);
                return false;
            }
        }
        io_uring_prep_futex_wait(sqe, (uint32_t *)&队列->序号, 期望,
                                 FUTEX_BITSET_MATCH_ANY, 0, 0);
        sqe->user_data = 1;
        struct io_uring_cqe *cqe = NULL;
        int 结果 = 提交并等待(等待器, 超时毫秒, &cqe);
        if (结果 == -ETIME) {
            atomic_store_explicit(&队列->等待, 0, memory_order_release);
            return true;
        }
        if (结果 < 0) {
            atomic_store_explicit(&队列->等待, 0, memory_order_release);
            return false;
        }
        int 完成 = cqe->res;
        io_uring_cqe_seen(&等待器->环, cqe);
        atomic_store_explicit(&队列->等待, 0, memory_order_release);
        if (完成 == -EINVAL || 完成 == -ENOSYS ||
            完成 == -EOPNOTSUPP) {
            if (getenv("IPC_DEBUG")) {
                fprintf(stderr,
                        "[waiter] IORING_OP_FUTEX_WAIT 不可用: %d，"
                        "回退 futex\n", 完成);
            }
            等待器->回退FUTEX = true;
            等待器->支持io_uring = false;
            return 队列_等待FUTEX(队列, 超时毫秒);
        }
        return true;
    }
#else
    (void)等待器;
    (void)队列;
    return false;
#endif
}

static bool iouring_poll等待(等待器 *等待器, int 超时毫秒)
{
#if defined(HAVE_LIBURING) && HAVE_LIBURING
    for (;;) {
        struct io_uring_sqe *sqe = io_uring_get_sqe(&等待器->环);
        if (!sqe) {
            (void)io_uring_submit(&等待器->环);
            sqe = io_uring_get_sqe(&等待器->环);
            if (!sqe) {
                return false;
            }
        }
        io_uring_prep_poll_add(sqe, 等待器->事件fd, POLLIN);
        sqe->user_data = 2;
        struct io_uring_cqe *cqe = NULL;
        int 结果 = 提交并等待(等待器, 超时毫秒, &cqe);
        if (结果 == -ETIME) {
            return true;
        }
        if (结果 < 0) {
            return epoll等待(等待器, 超时毫秒);
        }
        int 完成 = cqe->res;
        io_uring_cqe_seen(&等待器->环, cqe);
        if (完成 == -EINVAL || 完成 == -ENOSYS ||
            完成 == -EOPNOTSUPP) {
            char 局部错误[128];
            if (等待器->epoll_fd < 0) {
                (void)初始化epoll(等待器, 局部错误,
                                  sizeof(局部错误));
            }
            等待器->回退EPOLL = true;
            return epoll等待(等待器, 超时毫秒);
        }
        if (完成 >= 0) {
            事件fd_读(等待器->事件fd);
        }
        return true;
    }
#else
    (void)等待器;
    return false;
#endif
}

bool 等待器_等待(等待器 *等待器, 队列状态 *队列, int 事件fd,
                 int 超时毫秒)
{
    if (!等待器) {
        return false;
    }
    (void)事件fd;
    if (等待器->模式 == 等待_IOURING_FUTEX) {
        if (等待器->回退FUTEX) {
            return 队列_等待FUTEX(队列, 超时毫秒);
        }
        return iouring_futex等待(等待器, 队列, 超时毫秒);
    }
    if (等待器->模式 == 等待_IOURING_POLL) {
        if (等待器->回退EPOLL) {
            return epoll等待(等待器, 超时毫秒);
        }
        return iouring_poll等待(等待器, 超时毫秒);
    }
    if (等待器->模式 == 等待_EPOLL) {
        return epoll等待(等待器, 超时毫秒);
    }
    return false;
}
