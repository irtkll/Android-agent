#ifndef IPC_URING_H
#define IPC_URING_H

#include "ipc_shared.h"

#include <stdbool.h>
#include <stddef.h>

#if defined(HAVE_LIBURING) && HAVE_LIBURING
#include <liburing.h>
#endif

typedef struct 等待器 等待器;

struct 等待器 {
    等待模式 模式;
    int 事件fd;
    bool 支持io_uring;
    bool 回退FUTEX;
    bool 回退EPOLL;
    int epoll_fd;
#if defined(HAVE_LIBURING) && HAVE_LIBURING
    struct io_uring 环;
    bool 环已初始化;
#endif
};

等待器 *等待器_创建(等待模式 模式, int 事件fd, bool *支持io_uring,
                     char *错误, size_t 错误容量);
void 等待器_销毁(等待器 *等待器);
bool 等待器_等待(等待器 *等待器, 队列状态 *队列, int 事件fd,
                 int 超时毫秒);

#endif
