#define _GNU_SOURCE 1

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#ifndef __NR_io_uring_setup
#define __NR_io_uring_setup 425
#endif
#ifndef SYS_futex_waitv
#define SYS_futex_waitv 449
#endif
#ifndef FUTEX2_SIZE_U32
#define FUTEX2_SIZE_U32 0x02
#endif

struct 探测futex_waitv {
    unsigned long long 值;
    unsigned long long 地址;
    unsigned int 标志;
    unsigned int 保留;
};

int main(void)
{
    printf("ipc_android_probe pid=%d ptr=%zu\n", (int)getpid(),
           sizeof(void *));
    errno = 0;
    int 事件fd = eventfd(0, EFD_NONBLOCK);
    printf("eventfd=%d errno=%d (%s)\n", 事件fd, errno,
           事件fd < 0 ? strerror(errno) : "ok");
    if (事件fd >= 0) {
        close(事件fd);
    }
    errno = 0;
    int 内存fd = (int)syscall(SYS_memfd_create, "ipc-probe", 0);
    printf("memfd_create=%d errno=%d (%s)\n", 内存fd, errno,
           内存fd < 0 ? strerror(errno) : "ok");
    if (内存fd >= 0) {
        close(内存fd);
    }
    unsigned char 参数[256];
    memset(参数, 0, sizeof(参数));
    errno = 0;
    long 环 = syscall(__NR_io_uring_setup, 8, 参数);
    int 环错误 = errno;
    printf("io_uring_setup=%ld errno=%d (%s)\n", 环, 环错误,
           环 < 0 ? strerror(环错误) : "ok");
    if (环 >= 0) {
        close((int)环);
    }
    /* IORING_OP_FUTEX_WAIT 需要先建立 ring 并提交 SQE 才能探测；
     * 这里只报 setup。桌面 ipc_proto 会在首次 futex wait CQE 上探测。 */
    unsigned int 字 = 0;
    struct 探测futex_waitv 等待 = {
        .值 = 0,
        .地址 = (unsigned long long)(unsigned long)&字,
        .标志 = FUTEX2_SIZE_U32,
    };
    struct timespec 零 = {0, 0};
    errno = 0;
    long 数组等待 = syscall(SYS_futex_waitv, &等待, 1, 0, &零,
                            CLOCK_MONOTONIC);
    printf("futex_waitv=%ld errno=%d (%s)\n", 数组等待, errno,
           数组等待 == -1 && errno == ETIMEDOUT ? "available"
           : 数组等待 == -1 && errno == ENOSYS ? "unavailable"
                                                : strerror(errno));
    return 0;
}
