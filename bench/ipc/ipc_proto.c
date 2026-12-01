#define _GNU_SOURCE 1

#include "ipc_ring.h"
#include "ipc_uring.h"

#include <errno.h>
#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif

static _Atomic uint32_t 全局子进程变化;
static 队列状态 *全局等待队列;
static int 全局子事件fd = -1;
static 共享完成 *全局完成区;

static void 子进程信号(int 信号)
{
    (void)信号;
    (void)syscall(SYS_futex, (uint32_t *)&全局子进程变化, FUTEX_WAKE,
                  1, NULL, NULL, 0);
    if (全局等待队列) {
        (void)syscall(SYS_futex, (uint32_t *)&全局等待队列->序号,
                      FUTEX_WAKE, 1, NULL, NULL, 0);
    }
    if (全局完成区) {
        (void)syscall(SYS_futex, (uint32_t *)&全局完成区->序号,
                      FUTEX_WAKE, 1, NULL, NULL, 0);
    }
    if (全局子事件fd >= 0) {
        uint64_t 一 = 1;
        ssize_t 结果 = write(全局子事件fd, &一, sizeof(一));
        (void)结果;
    }
}

static void 安装子进程信号(void)
{
    struct sigaction 动作;
    memset(&动作, 0, sizeof(动作));
    动作.sa_handler = 子进程信号;
    sigemptyset(&动作.sa_mask);
    动作.sa_flags = 0;
    (void)sigaction(SIGCHLD, &动作, NULL);
}

typedef struct 选项 {
    bool 宿主;
    bool 子进程;
    const char *场景;
    const char *崩溃方式;
    等待模式 模式;
    const char *循环;
    uint64_t 次数;
    uint32_t 载荷;
    uint32_t 批量;
    int 超时毫秒;
    int 慢毫秒;
    int 宿主cpu;
    int 子cpu;
    uint32_t 运行器数量;
    uint32_t 自旋次数;
    bool 数组全部;
    bool json;
    bool smoke;
    int 共享fd;
    int 宿主事件fd;
    int 子事件fd;
    int 就绪fd;
    int 完成fd;
    uint32_t 完成标识;
} 选项配置;

typedef struct 调度器 {
    共享区 *区;
    等待器 *等待器;
    int 事件fd;
    等待模式 模式;
    pthread_t 线程;
    pthread_mutex_t 锁;
    pthread_cond_t 条件;
    bool 运行;
    _Atomic uint32_t 停止;
    bool 有响应;
    命令项 响应;
    uint8_t *结果;
    size_t 结果容量;
    size_t 结果长度;
} 调度器;

static void 用法(const char *程序)
{
    fprintf(stderr,
            "用法: %s [--scenario=pingpong|tool|arena|stream|slow|crash|smoke]\n"
            "  --wake=spin|futex|global-futex|uring-futex|uring-poll|epoll\n"
            "  --loop=single|dispatcher\n"
            "  --n=<次数> --payload=<字节> --batch=<条数>\n"
            "  --timeout-ms=<毫秒> --slow-ms=<毫秒> --crash=segv|abort|exit|hang\n"
            "  --runners=<4|16|64> --array=active|all --spin=<次数> "
            "--cpu-host=<CPU> --cpu-child=<CPU> --json --smoke\n"
            "  内部模式: --runner --shm-fd=N --host-eventfd=N --child-eventfd=N\n",
            程序);
}

static bool 取值(const char *参数, const char *名称, const char **值)
{
    size_t 长度 = strlen(名称);
    if (strncmp(参数, 名称, 长度) == 0 && 参数[长度] == '=') {
        *值 = 参数 + 长度 + 1;
        return true;
    }
    return false;
}

static bool 解析模式(const char *文本, 等待模式 *模式)
{
    if (strcmp(文本, "spin") == 0) {
        *模式 = 等待_自旋;
    } else if (strcmp(文本, "futex") == 0) {
        *模式 = 等待_FUTEX;
    } else if (strcmp(文本, "global-futex") == 0) {
        *模式 = 等待_全局FUTEX;
    } else if (strcmp(文本, "uring-futex") == 0) {
        *模式 = 等待_IOURING_FUTEX;
    } else if (strcmp(文本, "uring-poll") == 0) {
        *模式 = 等待_IOURING_POLL;
    } else if (strcmp(文本, "epoll") == 0) {
        *模式 = 等待_EPOLL;
    } else {
        return false;
    }
    return true;
}

static bool 解析选项(int argc, char **argv, 选项配置 *选项)
{
    memset(选项, 0, sizeof(*选项));
    选项->场景 = "pingpong";
    选项->崩溃方式 = "segv";
    选项->模式 = 等待_FUTEX;
    选项->循环 = "single";
    选项->次数 = 100000;
    选项->载荷 = 64;
    选项->批量 = 64;
    选项->超时毫秒 = 5000;
    选项->慢毫秒 = 5;
    选项->宿主cpu = -1;
    选项->子cpu = -1;
    选项->运行器数量 = 4;
    选项->自旋次数 = 0;
    选项->共享fd = -1;
    选项->宿主事件fd = -1;
    选项->子事件fd = -1;
    选项->就绪fd = -1;
    选项->完成fd = -1;
    选项->完成标识 = 0;
    const char *唤醒文本 = NULL;
    for (int 索引 = 1; 索引 < argc; 索引++) {
        const char *参数 = argv[索引];
        const char *值 = NULL;
        if (strcmp(参数, "--host") == 0) {
            选项->宿主 = true;
        } else if (strcmp(参数, "--runner") == 0) {
            选项->子进程 = true;
        } else if (strcmp(参数, "--json") == 0) {
            选项->json = true;
        } else if (strcmp(参数, "--smoke") == 0) {
            选项->smoke = true;
        } else if (strcmp(参数, "--wake") == 0 && 索引 + 1 < argc) {
            唤醒文本 = argv[++索引];
        } else if (取值(参数, "--wake", &值)) {
            唤醒文本 = 值;
        } else if (strcmp(参数, "--scenario") == 0 && 索引 + 1 < argc) {
            选项->场景 = argv[++索引];
        } else if (取值(参数, "--scenario", &值)) {
            选项->场景 = 值;
        } else if (strcmp(参数, "--loop") == 0 && 索引 + 1 < argc) {
            选项->循环 = argv[++索引];
        } else if (取值(参数, "--loop", &值)) {
            选项->循环 = 值;
        } else if (strcmp(参数, "--crash") == 0 && 索引 + 1 < argc) {
            选项->崩溃方式 = argv[++索引];
        } else if (取值(参数, "--crash", &值)) {
            选项->崩溃方式 = 值;
        } else if (strcmp(参数, "--n") == 0 && 索引 + 1 < argc) {
            选项->次数 = strtoull(argv[++索引], NULL, 10);
        } else if (取值(参数, "--n", &值)) {
            选项->次数 = strtoull(值, NULL, 10);
        } else if (strcmp(参数, "--payload") == 0 && 索引 + 1 < argc) {
            选项->载荷 = (uint32_t)strtoul(argv[++索引], NULL, 10);
        } else if (取值(参数, "--payload", &值)) {
            选项->载荷 = (uint32_t)strtoul(值, NULL, 10);
        } else if (strcmp(参数, "--batch") == 0 && 索引 + 1 < argc) {
            选项->批量 = (uint32_t)strtoul(argv[++索引], NULL, 10);
        } else if (取值(参数, "--batch", &值)) {
            选项->批量 = (uint32_t)strtoul(值, NULL, 10);
        } else if (strcmp(参数, "--timeout-ms") == 0 && 索引 + 1 < argc) {
            选项->超时毫秒 = atoi(argv[++索引]);
        } else if (取值(参数, "--timeout-ms", &值)) {
            选项->超时毫秒 = atoi(值);
        } else if (strcmp(参数, "--slow-ms") == 0 && 索引 + 1 < argc) {
            选项->慢毫秒 = atoi(argv[++索引]);
        } else if (取值(参数, "--slow-ms", &值)) {
            选项->慢毫秒 = atoi(值);
        } else if (strcmp(参数, "--cpu-host") == 0 && 索引 + 1 < argc) {
            选项->宿主cpu = atoi(argv[++索引]);
        } else if (取值(参数, "--cpu-host", &值)) {
            选项->宿主cpu = atoi(值);
        } else if (strcmp(参数, "--cpu-child") == 0 && 索引 + 1 < argc) {
            选项->子cpu = atoi(argv[++索引]);
        } else if (取值(参数, "--cpu-child", &值)) {
            选项->子cpu = atoi(值);
        } else if (strcmp(参数, "--runners") == 0 && 索引 + 1 < argc) {
            选项->运行器数量 = (uint32_t)strtoul(argv[++索引], NULL, 10);
        } else if (取值(参数, "--runners", &值)) {
            选项->运行器数量 = (uint32_t)strtoul(值, NULL, 10);
        } else if (strcmp(参数, "--array") == 0 && 索引 + 1 < argc) {
            选项->数组全部 = strcmp(argv[++索引], "all") == 0;
        } else if (取值(参数, "--array", &值)) {
            选项->数组全部 = strcmp(值, "all") == 0;
        } else if (strcmp(参数, "--spin") == 0 && 索引 + 1 < argc) {
            选项->自旋次数 = (uint32_t)strtoul(argv[++索引], NULL, 10);
        } else if (取值(参数, "--spin", &值)) {
            选项->自旋次数 = (uint32_t)strtoul(值, NULL, 10);
        } else if (strcmp(参数, "--shm-fd") == 0 && 索引 + 1 < argc) {
            选项->共享fd = atoi(argv[++索引]);
        } else if (取值(参数, "--shm-fd", &值)) {
            选项->共享fd = atoi(值);
        } else if (strcmp(参数, "--host-eventfd") == 0 &&
                   索引 + 1 < argc) {
            选项->宿主事件fd = atoi(argv[++索引]);
        } else if (取值(参数, "--host-eventfd", &值)) {
            选项->宿主事件fd = atoi(值);
        } else if (strcmp(参数, "--child-eventfd") == 0 &&
                   索引 + 1 < argc) {
            选项->子事件fd = atoi(argv[++索引]);
        } else if (取值(参数, "--child-eventfd", &值)) {
            选项->子事件fd = atoi(值);
        } else if (strcmp(参数, "--ready-fd") == 0 && 索引 + 1 < argc) {
            选项->就绪fd = atoi(argv[++索引]);
        } else if (取值(参数, "--ready-fd", &值)) {
            选项->就绪fd = atoi(值);
        } else if (strcmp(参数, "--complete-fd") == 0 &&
                   索引 + 1 < argc) {
            选项->完成fd = atoi(argv[++索引]);
        } else if (取值(参数, "--complete-fd", &值)) {
            选项->完成fd = atoi(值);
        } else if (strcmp(参数, "--complete-id") == 0 &&
                   索引 + 1 < argc) {
            选项->完成标识 = (uint32_t)strtoul(argv[++索引], NULL, 10);
        } else if (取值(参数, "--complete-id", &值)) {
            选项->完成标识 = (uint32_t)strtoul(值, NULL, 10);
        } else if (strcmp(参数, "--help") == 0) {
            用法(argv[0]);
            return false;
        }
    }
    if (唤醒文本 && !解析模式(唤醒文本, &选项->模式)) {
        fprintf(stderr, "未知 wake: %s\n", 唤醒文本);
        return false;
    }
    if (选项->smoke) {
        选项->场景 = "pingpong";
        选项->模式 = 等待_FUTEX;
        选项->次数 = 1000;
    }
    if (选项->批量 == 0) {
        选项->批量 = 1;
    }
    if (选项->运行器数量 == 0) {
        选项->运行器数量 = 4;
    }
    if (选项->运行器数量 > 64) {
        选项->运行器数量 = 64;
    }
    return true;
}

static void 绑核(int cpu)
{
    if (cpu < 0) {
        return;
    }
    cpu_set_t 集合;
    CPU_ZERO(&集合);
    CPU_SET(cpu, &集合);
    (void)sched_setaffinity(0, sizeof(集合), &集合);
}

static uint64_t 进程cpu毫秒(void)
{
    struct rusage 使用;
    memset(&使用, 0, sizeof(使用));
    if (getrusage(RUSAGE_SELF, &使用) != 0) {
        return 0;
    }
    uint64_t 毫秒 = (uint64_t)(使用.ru_utime.tv_sec +
                              使用.ru_stime.tv_sec) *
                    1000ull;
    毫秒 += (uint64_t)(使用.ru_utime.tv_usec +
                       使用.ru_stime.tv_usec) /
            1000ull;
    return 毫秒;
}

static void 填充命令(命令项 *项, uint64_t 调用标识, 操作码 操作,
                    uint32_t 参数偏移, uint32_t 参数长度,
                    uint32_t 结果偏移, uint32_t 结果长度)
{
    memset(项, 0, sizeof(*项));
    项->调用标识 = 调用标识;
    项->操作码 = (uint32_t)操作;
    项->参数偏移 = 参数偏移;
    项->参数长度 = 参数长度;
    项->结果偏移 = 结果偏移;
    项->结果长度 = 结果长度;
}

static void 写时间戳(void *数据, uint32_t 长度)
{
    if (长度 >= sizeof(uint64_t)) {
        uint64_t 时间 = 当前纳秒();
        memcpy(数据, &时间, sizeof(时间));
    }
}

static int 比较样本(const void *左, const void *右)
{
    uint64_t 甲 = *(const uint64_t *)左;
    uint64_t 乙 = *(const uint64_t *)右;
    return 甲 < 乙 ? -1 : (甲 > 乙 ? 1 : 0);
}

static uint64_t 百分位(uint64_t *样本, size_t 数量, unsigned 百分比)
{
    if (数量 == 0) {
        return 0;
    }
    size_t 位置 = 数量 * 百分比 / 100u;
    if (位置 >= 数量) {
        位置 = 数量 - 1;
    }
    return 样本[位置];
}

static void 输出结果(const 选项配置 *选项, const char *场景,
                     uint64_t *样本, size_t 样本数, uint64_t 总时间,
                     uint64_t cpu毫秒)
{
    if (样本数 == 0 || 总时间 == 0) {
        return;
    }
    qsort(样本, 样本数, sizeof(uint64_t), 比较样本);
    double 纳秒每操作 = (double)总时间 / (double)样本数;
    double 操作每秒 = 1e9 / 纳秒每操作;
    double 吞吐 = 操作每秒 * (double)选项->载荷 / (1024.0 * 1024.0);
    if (选项->json) {
        printf("{\"scenario\":\"%s\",\"wake\":%d,\"loop\":\"%s\","
               "\"n\":%llu,\"payload\":%u,\"batch\":%u,"
               "\"p50_ns\":%llu,\"p99_ns\":%llu,\"p999_ns\":%llu,"
               "\"ns_per_op\":%.1f,\"ops_per_s\":%.0f,"
               "\"mb_per_s\":%.1f,\"cpu_ms\":%llu}\n",
               场景, (int)选项->模式, 选项->循环,
               (unsigned long long)样本数, 选项->载荷, 选项->批量,
               (unsigned long long)百分位(样本, 样本数, 50),
               (unsigned long long)百分位(样本, 样本数, 99),
               (unsigned long long)百分位(样本, 样本数, 999),
               纳秒每操作, 操作每秒, 吞吐,
               (unsigned long long)cpu毫秒);
    } else {
        printf("%s,%d,%s,%llu,%u,%u,%llu,%llu,%llu,%.1f,%.0f,%.1f,%llu\n",
               场景, (int)选项->模式, 选项->循环,
               (unsigned long long)样本数, 选项->载荷, 选项->批量,
               (unsigned long long)百分位(样本, 样本数, 50),
               (unsigned long long)百分位(样本, 样本数, 99),
               (unsigned long long)百分位(样本, 样本数, 999),
               纳秒每操作, 操作每秒, 吞吐,
               (unsigned long long)cpu毫秒);
    }
}

static bool 等待响应(共享区 *区, 等待器 *等待器, int 事件fd,
                     等待模式 模式, uint64_t 期望, 命令项 *响应,
                     int 超时毫秒, pid_t 子进程)
{
    uint64_t 截止 = 当前纳秒() +
                    (uint64_t)(超时毫秒 > 0 ? 超时毫秒 : 5000) *
                        1000000ull;
    for (;;) {
        if (队列_出队(区, &区->控制->子队列, 响应)) {
            if (响应->调用标识 != 期望) {
                if (响应->结果长度 > 0) {
                    区_释放(区, &区->控制->子队列,
                            响应->结果长度);
                }
                continue;
            }
            return true;
        }
        uint64_t 现在 = 当前纳秒();
        if (现在 >= 截止) {
            return false;
        }
        uint64_t 剩余 = (截止 - 现在) / 1000000ull;
        if (剩余 == 0) {
            剩余 = 1;
        }
        if (!队列_等待(&区->控制->子队列, 等待器, 事件fd, 模式,
                       (int)剩余)) {
            return false;
        }
        int 状态 = 0;
        pid_t 结果 = waitpid(子进程, &状态, WNOHANG);
        if (结果 == 子进程 || 结果 < 0) {
            return false;
        }
    }
}

/* ---------------- 子进程 ---------------- */

static void 子进程崩溃(const char *方式)
{
    if (strcmp(方式, "abort") == 0) {
        abort();
    } else if (strcmp(方式, "exit") == 0) {
        _exit(9);
    } else if (strcmp(方式, "hang") == 0) {
        for (;;) {
            pause();
        }
    } else {
        raise(SIGSEGV);
    }
}

static void 子进程生产事件(共享区 *区, 等待器 *等待器, int 子事件fd,
                           const 选项配置 *选项, 共享完成 *完成)
{
    uint8_t *载荷 = malloc(选项->载荷 ? 选项->载荷 : 1);
    if (!载荷) {
        _exit(10);
    }
    memset(载荷, 0x5a, 选项->载荷);
    for (uint64_t 索引 = 0; 索引 < 选项->次数; 索引++) {
        写时间戳(载荷, 选项->载荷);
        uint32_t 偏移 = 0;
        while (!区_写(区, &区->控制->子队列, 载荷, 选项->载荷,
                        &偏移)) {
            __asm__ __volatile__("pause");
        }
        命令项 事件;
        填充命令(&事件, 索引, 操作_事件, 0, 0, 偏移, 选项->载荷);
        while (!队列_入队(区, &区->控制->子队列, &事件)) {
            __asm__ __volatile__("pause");
        }
        if ((索引 + 1) % 选项->批量 == 0) {
            if (完成) {
                完成_通知(完成, 选项->完成标识);
            } else {
                队列_唤醒(&区->控制->子队列, 子事件fd, 选项->模式);
            }
        }
    }
    if (完成) {
        完成_通知(完成, 选项->完成标识);
    } else {
        队列_唤醒(&区->控制->子队列, 子事件fd, 选项->模式);
    }
    free(载荷);
}

static int 运行子进程(const 选项配置 *选项)
{
    绑核(选项->子cpu);
    设置队列自旋次数(选项->自旋次数);
    char 错误[256];
    共享区 *区 = 共享区_映射(选项->共享fd, IPC_总大小, 错误,
                              sizeof(错误));
    if (!区) {
        fprintf(stderr, "runner map: %s\n", 错误);
        return 1;
    }
    if (!共享区_验证(区, 错误, sizeof(错误))) {
        fprintf(stderr, "runner validate: %s\n", 错误);
        共享区_销毁(区);
        return 1;
    }
    完成区 *完成区 = NULL;
    共享完成 *完成 = NULL;
    if (选项->完成fd >= 0) {
        完成区 = 完成区_映射(选项->完成fd, 错误, sizeof(错误));
        if (!完成区) {
            fprintf(stderr, "runner complete: %s\n", 错误);
            共享区_销毁(区);
            return 1;
        }
        完成 = 完成区->完成;
    }
    bool 支持io_uring = false;
    等待器 *等待器 = 等待器_创建(选项->模式, 选项->宿主事件fd,
                                  &支持io_uring, 错误, sizeof(错误));
    if (!等待器) {
        fprintf(stderr, "runner waiter: %s\n", 错误);
        完成区_销毁(完成区);
        共享区_销毁(区);
        return 1;
    }
    atomic_store_explicit(&区->控制->状态, 子进程_就绪,
                          memory_order_release);
    (void)syscall(SYS_futex, (uint32_t *)&区->控制->状态, FUTEX_WAKE,
                  1, NULL, NULL, 0);
    bool 运行 = true;
    uint8_t *参数 = malloc(选项->载荷 ? 选项->载荷 : 1);
    uint8_t *结果 = malloc(选项->载荷 ? 选项->载荷 : 1);
    if (!参数 || !结果) {
        运行 = false;
    }
    if (运行 && 选项->就绪fd >= 0) {
        char 一 = 1;
        ssize_t 写结果 = write(选项->就绪fd, &一, 1);
        (void)写结果;
        close(选项->就绪fd);
    }
    while (运行) {
        if (!队列_有数据(&区->控制->宿主队列)) {
            if (!队列_等待(&区->控制->宿主队列, 等待器,
                           选项->宿主事件fd, 选项->模式, -1)) {
                break;
            }
        }
        命令项 命令;
        while (队列_出队(区, &区->控制->宿主队列, &命令)) {
            if (命令.操作码 == 操作_停止) {
                运行 = false;
                break;
            }
            if (命令.操作码 == 操作_崩溃) {
                子进程崩溃(选项->崩溃方式);
            }
            if (命令.操作码 == 操作_启动) {
                子进程生产事件(区, 等待器, 选项->子事件fd, 选项,
                               完成);
                continue;
            }
            if (命令.操作码 == 操作_慢调用) {
                if (选项->慢毫秒 > 0) {
                    usleep((useconds_t)选项->慢毫秒 * 1000u);
                }
            }
            if (命令.操作码 == 操作_调用) {
                uint32_t 长度 = 命令.参数长度;
                if (长度 > 选项->载荷) {
                    长度 = 选项->载荷;
                }
                区_读(区, &区->控制->宿主队列, 命令.参数偏移, 长度,
                      参数);
                区_释放(区, &区->控制->宿主队列, 命令.参数长度);
                memcpy(结果, 参数, 长度);
                uint32_t 结果偏移 = 0;
                while (!区_写(区, &区->控制->子队列, 结果, 长度,
                                &结果偏移)) {
                    __asm__ __volatile__("pause");
                }
                命令项 响应;
                填充命令(&响应, 命令.调用标识, 操作_调用, 0, 0,
                         结果偏移, 长度);
                while (!队列_入队(区, &区->控制->子队列, &响应)) {
                    __asm__ __volatile__("pause");
                }
            } else {
                命令项 响应;
                填充命令(&响应, 命令.调用标识,
                          (操作码)命令.操作码, 0, 0, 0, 0);
                while (!队列_入队(区, &区->控制->子队列, &响应)) {
                    __asm__ __volatile__("pause");
                }
            }
            if (完成) {
                完成_通知(完成, 选项->完成标识);
            } else {
                队列_唤醒(&区->控制->子队列, 选项->子事件fd,
                          选项->模式);
            }
        }
    }
    free(参数);
    free(结果);
    等待器_销毁(等待器);
    完成区_销毁(完成区);
    共享区_销毁(区);
    return 0;
}

/* ---------------- 调度器（dispatcher） ---------------- */

static void *调度器线程(void *用户)
{
    调度器 *调度 = (调度器 *)用户;
    while (true) {
        pthread_mutex_lock(&调度->锁);
        bool 运行 = 调度->运行;
        pthread_mutex_unlock(&调度->锁);
        if (!运行) {
            break;
        }
        命令项 响应;
        if (!队列_出队(调度->区, &调度->区->控制->子队列, &响应)) {
            if (调度->模式 == 等待_自旋) {
                (void)队列_等待(&调度->区->控制->子队列,
                                 调度->等待器, 调度->事件fd,
                                 调度->模式, 100);
                continue;
            }
            if (调度->模式 == 等待_FUTEX) {
                uint32_t 期望 = atomic_load_explicit(
                    &调度->区->控制->子队列.序号,
                    memory_order_acquire);
                atomic_store_explicit(
                    &调度->区->控制->子队列.等待, 1,
                    memory_order_release);
                if (队列_有数据(&调度->区->控制->子队列)) {
                    atomic_store_explicit(
                        &调度->区->控制->子队列.等待, 0,
                        memory_order_release);
                    continue;
                }
                futex等待项 等待[2] = {
                    {
                        .值 = 期望,
                        .地址 = (uintptr_t)&调度->区->控制->子队列.序号,
                        .标志 = FUTEX2_SIZE_U32,
                    },
                    {
                        .值 = atomic_load_explicit(
                            &调度->停止, memory_order_acquire),
                        .地址 = (uintptr_t)&调度->停止,
                        .标志 = FUTEX2_SIZE_U32 | FUTEX2_PRIVATE,
                    },
                };
                (void)等待futex数组(等待, 2, NULL);
                atomic_store_explicit(
                    &调度->区->控制->子队列.等待, 0,
                    memory_order_release);
                continue;
            }
            if (!队列_等待(&调度->区->控制->子队列, 调度->等待器,
                           调度->事件fd, 调度->模式, -1)) {
                continue;
            }
            continue;
        }
        size_t 长度 = 响应.结果长度;
        if (长度 > 调度->结果容量) {
            长度 = 调度->结果容量;
        }
        if (长度 > 0) {
            区_读(调度->区, &调度->区->控制->子队列, 响应.结果偏移,
                  长度, 调度->结果);
            区_释放(调度->区, &调度->区->控制->子队列,
                    响应.结果长度);
        }
        pthread_mutex_lock(&调度->锁);
        调度->响应 = 响应;
        调度->结果长度 = 长度;
        调度->有响应 = true;
        pthread_cond_signal(&调度->条件);
        pthread_mutex_unlock(&调度->锁);
    }
    return NULL;
}

static bool 调度器启动(调度器 *调度, 共享区 *区, 等待器 *等待器,
                       int 事件fd, 等待模式 模式, uint32_t 载荷)
{
    memset(调度, 0, sizeof(*调度));
    调度->区 = 区;
    调度->等待器 = 等待器;
    调度->事件fd = 事件fd;
    调度->模式 = 模式;
    调度->结果容量 = 载荷 ? 载荷 : 1;
    调度->结果 = malloc(调度->结果容量);
    if (!调度->结果) {
        return false;
    }
    if (pthread_mutex_init(&调度->锁, NULL) != 0 ||
        pthread_cond_init(&调度->条件, NULL) != 0) {
        free(调度->结果);
        return false;
    }
    调度->运行 = true;
    atomic_init(&调度->停止, 0);
    if (pthread_create(&调度->线程, NULL, 调度器线程, 调度) != 0) {
        free(调度->结果);
        return false;
    }
    return true;
}

static void 调度器停止(调度器 *调度)
{
    pthread_mutex_lock(&调度->锁);
    调度->运行 = false;
    pthread_cond_broadcast(&调度->条件);
    pthread_mutex_unlock(&调度->锁);
    atomic_store_explicit(&调度->停止, 1, memory_order_release);
    (void)syscall(SYS_futex, (uint32_t *)&调度->停止, FUTEX_WAKE,
                  1, NULL, NULL, 0);
    队列_唤醒(&调度->区->控制->子队列, 调度->事件fd, 调度->模式);
    pthread_join(调度->线程, NULL);
    pthread_mutex_destroy(&调度->锁);
    pthread_cond_destroy(&调度->条件);
    free(调度->结果);
}

static bool 调度器等待(调度器 *调度, uint64_t 调用标识, 命令项 *响应,
                       uint8_t *结果, size_t *结果长度)
{
    pthread_mutex_lock(&调度->锁);
    while (!调度->有响应) {
        struct timespec 截止;
        clock_gettime(CLOCK_REALTIME, &截止);
        截止.tv_sec += 5;
        if (pthread_cond_timedwait(&调度->条件, &调度->锁,
                                   &截止) == ETIMEDOUT) {
            pthread_mutex_unlock(&调度->锁);
            return false;
        }
    }
    if (调度->响应.调用标识 != 调用标识) {
        pthread_mutex_unlock(&调度->锁);
        return false;
    }
    *响应 = 调度->响应;
    *结果长度 = 调度->结果长度;
    if (结果 && *结果长度 > 0) {
        memcpy(结果, 调度->结果, *结果长度);
    }
    调度->有响应 = false;
    pthread_mutex_unlock(&调度->锁);
    return true;
}

/* ---------------- 宿主 ---------------- */

static bool 启动子进程带fd(const 选项配置 *选项, int 共享fd,
                           int 宿主事件fd, int 子事件fd, int 就绪fd,
                           int 完成fd, pid_t *子进程)
{
    char 自身[PATH_MAX];
    ssize_t 长度 = readlink("/proc/self/exe", 自身, sizeof(自身) - 1);
    if (长度 <= 0) {
        return false;
    }
    自身[长度] = '\0';
    char 缓冲[20][64];
    const char *参数[32];
    int 数量 = 0;
    参数[数量++] = 自身;
    参数[数量++] = "--runner";
    snprintf(缓冲[0], sizeof(缓冲[0]), "--shm-fd=%d", 共享fd);
    参数[数量++] = 缓冲[0];
    snprintf(缓冲[1], sizeof(缓冲[1]), "--host-eventfd=%d",
             宿主事件fd);
    参数[数量++] = 缓冲[1];
    snprintf(缓冲[2], sizeof(缓冲[2]), "--child-eventfd=%d",
             子事件fd);
    参数[数量++] = 缓冲[2];
    snprintf(缓冲[3], sizeof(缓冲[3]), "--wake=%s",
             选项->模式 == 等待_自旋   ? "spin"
             : 选项->模式 == 等待_FUTEX ? "futex"
             : 选项->模式 == 等待_IOURING_FUTEX ? "uring-futex"
             : 选项->模式 == 等待_IOURING_POLL  ? "uring-poll"
                                                : "epoll");
    参数[数量++] = 缓冲[3];
    snprintf(缓冲[4], sizeof(缓冲[4]), "--scenario=%s", 选项->场景);
    参数[数量++] = 缓冲[4];
    snprintf(缓冲[5], sizeof(缓冲[5]), "--n=%llu",
             (unsigned long long)选项->次数);
    参数[数量++] = 缓冲[5];
    snprintf(缓冲[6], sizeof(缓冲[6]), "--payload=%u", 选项->载荷);
    参数[数量++] = 缓冲[6];
    snprintf(缓冲[7], sizeof(缓冲[7]), "--batch=%u", 选项->批量);
    参数[数量++] = 缓冲[7];
    snprintf(缓冲[8], sizeof(缓冲[8]), "--slow-ms=%d", 选项->慢毫秒);
    参数[数量++] = 缓冲[8];
    snprintf(缓冲[9], sizeof(缓冲[9]), "--crash=%s", 选项->崩溃方式);
    参数[数量++] = 缓冲[9];
    snprintf(缓冲[10], sizeof(缓冲[10]), "--cpu-child=%d", 选项->子cpu);
    参数[数量++] = 缓冲[10];
    snprintf(缓冲[11], sizeof(缓冲[11]), "--ready-fd=%d", 就绪fd);
    参数[数量++] = 缓冲[11];
    snprintf(缓冲[12], sizeof(缓冲[12]), "--complete-fd=%d", 完成fd);
    参数[数量++] = 缓冲[12];
    snprintf(缓冲[13], sizeof(缓冲[13]), "--spin=%u", 选项->自旋次数);
    参数[数量++] = 缓冲[13];
    snprintf(缓冲[14], sizeof(缓冲[14]), "--complete-id=%u",
             选项->完成标识);
    参数[数量++] = 缓冲[14];
    参数[数量] = NULL;
    pid_t 进程 = fork();
    if (进程 < 0) {
        return false;
    }
    if (进程 == 0) {
        execv(自身, (char *const *)参数);
        _exit(127);
    }
    *子进程 = 进程;
    return true;
}

static bool 启动子进程(const 选项配置 *选项, pid_t *子进程)
{
    return 启动子进程带fd(选项, 选项->共享fd, 选项->宿主事件fd,
                          选项->子事件fd, 选项->就绪fd, 选项->完成fd,
                          子进程);
}

static bool 等待子进程退出(pid_t 子进程, int 超时毫秒, int *状态)
{
    int 局部状态 = 0;
    if (!状态) {
        状态 = &局部状态;
    }
    int 描述符 = (int)syscall(SYS_pidfd_open, 子进程, 0);
    if (描述符 >= 0) {
        struct pollfd 等待 = {.fd = 描述符, .events = POLLIN};
        int 结果 = poll(&等待, 1, 超时毫秒);
        close(描述符);
        if (结果 > 0 && waitpid(子进程, 状态, 0) == 子进程) {
            return true;
        }
        return false;
    }
    /* pidfd 不可用时用 SIGCHLD 唤醒的本地 futex；不是周期轮询。 */
    uint32_t 期望 = atomic_load_explicit(&全局子进程变化,
                                         memory_order_acquire);
    struct timespec 时间;
    时间.tv_sec = 超时毫秒 / 1000;
    时间.tv_nsec = (long)(超时毫秒 % 1000) * 1000000L;
    (void)syscall(SYS_futex, (uint32_t *)&全局子进程变化,
                  FUTEX_WAIT, 期望, &时间, NULL, 0);
    return waitpid(子进程, 状态, WNOHANG) == 子进程;
}

static bool 等待就绪(int 就绪fd, pid_t 子进程)
{
    if (就绪fd < 0) {
        return false;
    }
    struct pollfd 等待 = {.fd = 就绪fd, .events = POLLIN};
    int 可读 = poll(&等待, 1, 5000);
    if (可读 <= 0) {
        return false;
    }
    char 字节 = 0;
    ssize_t 结果;
    do {
        结果 = read(就绪fd, &字节, 1);
    } while (结果 < 0 && errno == EINTR);
    if (结果 == 1) {
        return true;
    }
    int 状态 = 0;
    (void)waitpid(子进程, &状态, WNOHANG);
    return false;
}

static bool 发送命令(共享区 *区, const 命令项 *命令, int 事件fd,
                     等待模式 模式)
{
    while (!队列_入队(区, &区->控制->宿主队列, 命令)) {
        __asm__ __volatile__("pause");
    }
    队列_唤醒(&区->控制->宿主队列, 事件fd, 模式);
    return true;
}

static int 运行宿主(const 选项配置 *选项)
{
    绑核(选项->宿主cpu);
    设置队列自旋次数(选项->自旋次数);
    安装子进程信号();
    全局等待队列 = NULL;
    全局子事件fd = -1;
    char 错误[256];
    size_t 总大小 = 0;
    int 共享fd = -1;
    共享区 *区 = 共享区_创建(&总大小, &共享fd, 错误, sizeof(错误));
    if (!区) {
        fprintf(stderr, "host create: %s\n", 错误);
        return 1;
    }
    共享区_初始化(区);
    mlock(区->基址, 区->大小);
    madvise(区->基址, 区->大小, MADV_HUGEPAGE);
    选项配置 实际 = *选项;
    实际.共享fd = 共享fd;
    实际.宿主事件fd = -1;
    实际.子事件fd = -1;
    if (实际.模式 == 等待_IOURING_POLL || 实际.模式 == 等待_EPOLL) {
        实际.宿主事件fd = 事件fd_创建();
        实际.子事件fd = 事件fd_创建();
        if (实际.宿主事件fd < 0 || 实际.子事件fd < 0) {
            fprintf(stderr, "eventfd failed\n");
            共享区_销毁(区);
            return 1;
        }
    }
    等待器 *等待器 = 等待器_创建(
        实际.模式, 实际.子事件fd, NULL, 错误, sizeof(错误));
    if (!等待器) {
        fprintf(stderr, "host waiter: %s\n", 错误);
        共享区_销毁(区);
        return 1;
    }
    int 就绪管道[2] = {-1, -1};
    if (pipe(就绪管道) != 0) {
        fprintf(stderr, "ready pipe failed: %s\n", strerror(errno));
        等待器_销毁(等待器);
        共享区_销毁(区);
        return 1;
    }
    实际.就绪fd = 就绪管道[1];
    pid_t 子进程 = -1;
    if (!启动子进程(&实际, &子进程)) {
        fprintf(stderr, "fork/exec failed\n");
        close(就绪管道[0]);
        close(就绪管道[1]);
        等待器_销毁(等待器);
        共享区_销毁(区);
        return 1;
    }
    close(就绪管道[1]);
    if (!等待就绪(就绪管道[0], 子进程)) {
        fprintf(stderr, "runner did not become ready\n");
        close(就绪管道[0]);
        kill(子进程, SIGKILL);
        waitpid(子进程, NULL, 0);
        等待器_销毁(等待器);
        共享区_销毁(区);
        return 1;
    }
    close(就绪管道[0]);
    全局等待队列 = &区->控制->子队列;
    全局子事件fd = 实际.子事件fd;
    调度器 调度;
    bool 使用调度器 = strcmp(选项->循环, "dispatcher") == 0 &&
                       strcmp(选项->场景, "stream") != 0 &&
                       strcmp(选项->场景, "slow") != 0 &&
                       strcmp(选项->场景, "crash") != 0;
    if (使用调度器 && !调度器启动(&调度, 区, 等待器, 实际.子事件fd,
                                  实际.模式, 实际.载荷)) {
        fprintf(stderr, "dispatcher start failed\n");
        使用调度器 = false;
    }
    uint8_t *参数 = malloc(实际.载荷 ? 实际.载荷 : 1);
    uint8_t *结果 = malloc(实际.载荷 ? 实际.载荷 : 1);
    uint64_t *样本 = calloc((size_t)(实际.次数 ? 实际.次数 : 1),
                            sizeof(uint64_t));
    if (!参数 || !结果 || !样本) {
        fprintf(stderr, "out of memory\n");
        if (使用调度器) {
            调度器停止(&调度);
        }
        kill(子进程, SIGKILL);
        waitpid(子进程, NULL, 0);
        等待器_销毁(等待器);
        共享区_销毁(区);
        return 1;
    }
    memset(参数, 0x33, 实际.载荷);
    uint64_t cpu前 = 进程cpu毫秒();
    uint64_t 开始 = 当前纳秒();
    bool 成功 = true;
    if (strcmp(实际.场景, "crash") == 0) {
        命令项 命令;
        填充命令(&命令, 1, 操作_崩溃, 0, 0, 0, 0);
        发送命令(区, &命令, 实际.宿主事件fd, 实际.模式);
        uint64_t 崩溃开始 = 当前纳秒();
        int 状态 = 0;
        if (!等待子进程退出(子进程, 实际.超时毫秒, &状态)) {
            kill(子进程, SIGKILL);
            waitpid(子进程, &状态, 0);
        }
        uint64_t 检测 = 当前纳秒() - 崩溃开始;
        printf("crash,%d,%s,1,0,0,%llu,%llu,%llu,%.1f,0,0,0\n",
               (int)实际.模式, 实际.崩溃方式,
               (unsigned long long)检测,
               (unsigned long long)检测,
               (unsigned long long)检测, (double)检测);
        子进程 = -1;
    } else if (strcmp(实际.场景, "stream") == 0) {
        命令项 命令;
        填充命令(&命令, 0, 操作_启动, 0, 0, 0, 0);
        发送命令(区, &命令, 实际.宿主事件fd, 实际.模式);
        uint64_t 收到 = 0;
        while (收到 < 实际.次数) {
            if (!队列_有数据(&区->控制->子队列)) {
                if (!队列_等待(&区->控制->子队列, 等待器,
                               实际.子事件fd, 实际.模式, -1)) {
                    成功 = false;
                    break;
                }
                int 子状态 = 0;
                if (waitpid(子进程, &子状态, WNOHANG) == 子进程) {
                    成功 = false;
                    break;
                }
            }
            命令项 响应;
            while (队列_出队(区, &区->控制->子队列, &响应)) {
                if (响应.操作码 != 操作_事件) {
                    continue;
                }
                uint32_t 长度 = 响应.结果长度;
                if (长度 > 实际.载荷) {
                    长度 = 实际.载荷;
                }
                区_读(区, &区->控制->子队列, 响应.结果偏移, 长度,
                      结果);
                区_释放(区, &区->控制->子队列, 响应.结果长度);
                uint64_t 发送时间 = 0;
                if (长度 >= sizeof(uint64_t)) {
                    memcpy(&发送时间, 结果, sizeof(发送时间));
                }
                uint64_t 现在 = 当前纳秒();
                样本[收到] = 发送时间 ? 现在 - 发送时间 : 0;
                收到++;
                if (收到 >= 实际.次数) {
                    break;
                }
            }
        }
        if (收到 < 实际.次数) {
            成功 = false;
        }
    } else {
        uint64_t 慢命令标识 = 实际.次数 + 1;
        if (strcmp(实际.场景, "slow") == 0) {
            uint32_t 偏移 = 0;
            区_写(区, &区->控制->宿主队列, 参数, 实际.载荷, &偏移);
            命令项 慢命令;
            填充命令(&慢命令, 慢命令标识, 操作_慢调用, 偏移,
                     实际.载荷, 0, 0);
            发送命令(区, &慢命令, 实际.宿主事件fd, 实际.模式);
        }
        for (uint64_t 索引 = 0; 索引 < 实际.次数; 索引++) {
            uint32_t 参数偏移 = 0;
            命令项 命令;
            if (strcmp(实际.场景, "pingpong") == 0) {
                填充命令(&命令, 索引, 操作_乒乓, 0, 0, 0, 0);
            } else {
                if (!区_写(区, &区->控制->宿主队列, 参数, 实际.载荷,
                            &参数偏移)) {
                    成功 = false;
                    break;
                }
                填充命令(&命令, 索引, 操作_调用, 参数偏移,
                         实际.载荷, 0, 0);
            }
            uint64_t 开始单次 = 当前纳秒();
            发送命令(区, &命令, 实际.宿主事件fd, 实际.模式);
            命令项 响应;
            size_t 结果长度 = 0;
            bool 得到 = false;
            if (使用调度器) {
                得到 = 调度器等待(&调度, 索引, &响应, 结果,
                                  &结果长度);
            } else {
                得到 = 等待响应(区, 等待器, 实际.子事件fd, 实际.模式,
                                索引, &响应, 实际.超时毫秒, 子进程);
                if (得到) {
                    结果长度 = 响应.结果长度;
                    if (结果长度 > 实际.载荷) {
                        结果长度 = 实际.载荷;
                    }
                    if (结果长度 > 0) {
                        区_读(区, &区->控制->子队列, 响应.结果偏移,
                              结果长度, 结果);
                        区_释放(区, &区->控制->子队列,
                                响应.结果长度);
                    }
                }
            }
            if (!得到) {
                成功 = false;
                break;
            }
            样本[索引] = 当前纳秒() - 开始单次;
            if (strcmp(实际.场景, "pingpong") == 0 &&
                响应.操作码 != 操作_乒乓) {
                成功 = false;
                break;
            }
            if (strcmp(实际.场景, "slow") == 0 && 索引 == 0) {
                /* slow 的第一条响应先于/晚于 fast；这里只测 fast 的延迟。 */
            }
        }
    }
    uint64_t 结束 = 当前纳秒();
    uint64_t cpu后 = 进程cpu毫秒();
    if (子进程 > 0) {
        命令项 停止;
        填充命令(&停止, 0, 操作_停止, 0, 0, 0, 0);
        发送命令(区, &停止, 实际.宿主事件fd, 实际.模式);
        int 状态 = 0;
        if (等待子进程退出(子进程, 1000, &状态)) {
            子进程 = -1;
        } else {
            kill(子进程, SIGKILL);
            waitpid(子进程, &状态, 0);
        }
    }
    if (使用调度器) {
        调度器停止(&调度);
    }
    if (成功 && strcmp(实际.场景, "crash") != 0) {
        输出结果(&实际, 实际.场景, 样本, (size_t)实际.次数,
                 结束 - 开始, cpu后 - cpu前);
    }
    free(参数);
    free(结果);
    free(样本);
    等待器_销毁(等待器);
    if (实际.宿主事件fd >= 0) {
        close(实际.宿主事件fd);
    }
    if (实际.子事件fd >= 0) {
        close(实际.子事件fd);
    }
    共享区_销毁(区);
    return 成功 ? 0 : 1;
}

static const char *模式文本(等待模式 模式)
{
    switch (模式) {
    case 等待_自旋: return "spin";
    case 等待_FUTEX: return "futex";
    case 等待_全局FUTEX: return "global-futex";
    case 等待_IOURING_FUTEX: return "uring-futex";
    case 等待_IOURING_POLL: return "uring-poll";
    case 等待_EPOLL: return "epoll";
    }
    return "unknown";
}

static bool 添加epoll(int epollfd, int fd)
{
    struct epoll_event 事件;
    memset(&事件, 0, sizeof(事件));
    事件.events = EPOLLIN;
    事件.data.fd = fd;
    return epoll_ctl(epollfd, EPOLL_CTL_ADD, fd, &事件) == 0;
}

/* 多 runner futex_waitv 基准：
 * 等待数组 = [子进程变化, 内核队列占位, runner0.seq, ...]。
 * 空闲时 futex_waitv(..., NULL) 阻塞；没有心跳、没有周期唤醒。
 * --wake=epoll 用同样拓扑但每个 runner 一个 eventfd，作为对照。 */
static int 运行futexv(const 选项配置 *配置)
{
    enum { 最大运行器 = 64 };
    if (配置->模式 != 等待_FUTEX &&
        配置->模式 != 等待_全局FUTEX &&
        配置->模式 != 等待_EPOLL) {
        fprintf(stderr, "futexv 只支持 --wake=futex|global-futex|epoll\n");
        return 2;
    }
    bool 全局完成 = 配置->模式 == 等待_全局FUTEX;
    等待模式 子模式 = 全局完成 ? 等待_FUTEX : 配置->模式;
    uint32_t 运行器数 = 配置->运行器数量;
    if (运行器数 == 0) {
        运行器数 = 1;
    }
    if (运行器数 > 最大运行器) {
        运行器数 = 最大运行器;
    }
    安装子进程信号();
    全局等待队列 = NULL;
    全局子事件fd = -1;
    全局完成区 = NULL;
    atomic_store_explicit(&全局子进程变化, 0, memory_order_release);

    共享区 *区[最大运行器] = {0};
    pid_t 进程[最大运行器] = {0};
    bool 存活[最大运行器] = {0};
    int 共享fd[最大运行器];
    int 宿主事件fd[最大运行器];
    int 子事件fd[最大运行器];
    int 就绪读[最大运行器];
    int 完成fd = -1;
    完成区 *完成区 = NULL;
    for (uint32_t 索引 = 0; 索引 < 最大运行器; 索引++) {
        共享fd[索引] = -1;
        宿主事件fd[索引] = -1;
        子事件fd[索引] = -1;
        就绪读[索引] = -1;
    }
    char 错误[256];
    int epollfd = -1;
    int 子进程事件fd = -1;
    uint64_t *样本 = NULL;
    bool 成功 = true;
    int 结果 = 1;

    if (配置->模式 == 等待_EPOLL) {
        epollfd = epoll_create1(EPOLL_CLOEXEC);
        子进程事件fd = 事件fd_创建();
        if (epollfd < 0 || 子进程事件fd < 0 ||
            !添加epoll(epollfd, 子进程事件fd)) {
            fprintf(stderr, "futexv epoll setup failed: %s\n",
                    strerror(errno));
            goto 清理;
        }
        全局子事件fd = 子进程事件fd;
    }
    if (全局完成) {
        完成区 = 完成区_创建(&完成fd, 错误, sizeof(错误));
        if (!完成区) {
            fprintf(stderr, "futexv complete: %s\n", 错误);
            goto 清理;
        }
        全局完成区 = 完成区->完成;
    }

    for (uint32_t 索引 = 0; 索引 < 运行器数; 索引++) {
        区[索引] = 共享区_创建(NULL, &共享fd[索引], 错误,
                                  sizeof(错误));
        if (!区[索引]) {
            fprintf(stderr, "futexv create %u: %s\n", 索引, 错误);
            goto 清理;
        }
        共享区_初始化(区[索引]);
        mlock(区[索引]->基址, 区[索引]->大小);
        madvise(区[索引]->基址, 区[索引]->大小, MADV_HUGEPAGE);
        选项配置 子配置 = *配置;
        子配置.共享fd = 共享fd[索引];
        子配置.模式 = 子模式;
        子配置.完成fd = 全局完成 ? 完成fd : -1;
        子配置.完成标识 = 索引;
        子配置.自旋次数 = 配置->自旋次数; /* 默认 0；--spin 仅实验 */
        子配置.场景 = "pingpong";
        子配置.次数 = 1;
        子配置.载荷 = 64;
        子配置.宿主事件fd = -1;
        子配置.子事件fd = -1;
        int 就绪管道[2] = {-1, -1};
        if (pipe(就绪管道) != 0) {
            fprintf(stderr, "futexv ready pipe %u failed: %s\n",
                    索引, strerror(errno));
            goto 清理;
        }
        子配置.就绪fd = 就绪管道[1];
        if (配置->模式 == 等待_EPOLL) {
            宿主事件fd[索引] = 事件fd_创建();
            子事件fd[索引] = 事件fd_创建();
            if (宿主事件fd[索引] < 0 || 子事件fd[索引] < 0 ||
                !添加epoll(epollfd, 子事件fd[索引])) {
                fprintf(stderr, "futexv eventfd %u failed: %s\n",
                        索引, strerror(errno));
                goto 清理;
            }
            子配置.宿主事件fd = 宿主事件fd[索引];
            子配置.子事件fd = 子事件fd[索引];
        }
        if (!启动子进程带fd(&子配置, 共享fd[索引], 宿主事件fd[索引],
                            子事件fd[索引], 就绪管道[1],
                            子配置.完成fd, &进程[索引])) {
            fprintf(stderr, "futexv fork %u failed\n", 索引);
            close(就绪管道[0]);
            close(就绪管道[1]);
            goto 清理;
        }
        close(就绪管道[1]);
        就绪读[索引] = 就绪管道[0];
    }
    for (uint32_t 索引 = 0; 索引 < 运行器数; 索引++) {
        if (!等待就绪(就绪读[索引], 进程[索引])) {
            fprintf(stderr, "futexv runner %u not ready\n", 索引);
            成功 = false;
            goto 清理;
        }
        close(就绪读[索引]);
        就绪读[索引] = -1;
        存活[索引] = true;
    }
    样本 = calloc((size_t)(配置->次数 ? 配置->次数 : 1),
                  sizeof(uint64_t));
    if (!样本) {
        fprintf(stderr, "futexv out of memory\n");
        成功 = false;
        goto 清理;
    }

    _Atomic uint32_t 占位;
    atomic_init(&占位, 0);
    futex等待项 等待[最大运行器 + 2];
    uint64_t cpu前 = 进程cpu毫秒();
    uint64_t 开始 = 当前纳秒();
    for (uint64_t 轮次 = 0; 轮次 < 配置->次数; 轮次++) {
        uint32_t 目标 = (uint32_t)(轮次 % 运行器数);
        if (!存活[目标]) {
            成功 = false;
            break;
        }
        命令项 命令;
        填充命令(&命令, 轮次, 操作_乒乓, 0, 0, 0, 0);
        发送命令(区[目标], &命令, 宿主事件fd[目标], 子模式);
        uint64_t 单次开始 = 当前纳秒();
        bool 得到 = false;
        while (!得到) {
            if (!存活[目标]) {
                成功 = false;
                break;
            }
            /* 全局完成 futex：先读期望序号，再排空，最后 futex_wait；
             * 响应在排空后到达会改变序号，wait 返回 EAGAIN，不丢唤醒。 */
            uint32_t 全局期望 = 0;
            uint64_t 完成位图0 = 0;
            uint64_t 完成位图1 = 0;
            if (全局完成) {
                全局期望 = atomic_load_explicit(&完成区->完成->序号,
                                                memory_order_acquire);
                /* 取走完成位图：runner 只置自己那一位，host 不再扫 64 个 ring。 */
                完成位图0 = atomic_exchange_explicit(
                    &完成区->完成->位图[0], 0, memory_order_acquire);
                完成位图1 = atomic_exchange_explicit(
                    &完成区->完成->位图[1], 0, memory_order_acquire);
            }
            /* futex_waitv 直接等 runner 的子队列 seq；这些队列的“等待”
             * 标志也要由宿主置位，否则 runner 入队时不会 futex_wake。
             * active 只有一个 target 活跃，绝不能给全部 runner 置位/清零。 */
            if (配置->模式 == 等待_FUTEX) {
                for (uint32_t 索引 = 0; 索引 < 运行器数; 索引++) {
                    if (!配置->数组全部 && 索引 != 目标) {
                        continue;
                    }
                    atomic_store_explicit(
                        &区[索引]->控制->子队列.等待, 1,
                        memory_order_release);
                }
            }
            /* 先按当前 seq 建数组，再排空队列，最后等待：
             * 如果响应在排空后到达，seq 变过，futex_waitv 返回 EAGAIN，
             * 不会在“数据已入队”的情况下睡死。 */
            size_t 等待数量 = 0;
            if (配置->模式 == 等待_FUTEX) {
                等待[等待数量++] = (futex等待项){
                    .值 = atomic_load_explicit(&全局子进程变化,
                                               memory_order_acquire),
                    .地址 = (uintptr_t)&全局子进程变化,
                    .标志 = FUTEX2_SIZE_U32 | FUTEX2_PRIVATE,
                };
                等待[等待数量++] = (futex等待项){
                    .值 = atomic_load_explicit(&占位,
                                               memory_order_acquire),
                    .地址 = (uintptr_t)&占位,
                    .标志 = FUTEX2_SIZE_U32 | FUTEX2_PRIVATE,
                };
                for (uint32_t 索引 = 0; 索引 < 运行器数; 索引++) {
                    if (!配置->数组全部 && 索引 != 目标) {
                        continue;
                    }
                    等待[等待数量++] = (futex等待项){
                        .值 = atomic_load_explicit(
                            &区[索引]->控制->子队列.序号,
                            memory_order_acquire),
                        .地址 = (uintptr_t)&区[索引]->控制->子队列.序号,
                        .标志 = FUTEX2_SIZE_U32,
                    };
                }
            }
            if (全局完成) {
                for (uint64_t 位 = 完成位图0; 位; 位 &= 位 - 1) {
                    uint32_t 索引 = (uint32_t)__builtin_ctzll(位);
                    if (索引 >= 运行器数) {
                        continue;
                    }
                    命令项 响应;
                    while (队列_出队(区[索引],
                                     &区[索引]->控制->子队列, &响应)) {
                        if (索引 == 目标 && 响应.调用标识 == 轮次) {
                            得到 = true;
                        } else if (响应.结果长度 > 0) {
                            区_释放(区[索引],
                                    &区[索引]->控制->子队列,
                                    响应.结果长度);
                        }
                    }
                }
                for (uint64_t 位 = 完成位图1; 位; 位 &= 位 - 1) {
                    uint32_t 索引 =
                        64u + (uint32_t)__builtin_ctzll(位);
                    if (索引 >= 运行器数) {
                        continue;
                    }
                    命令项 响应;
                    while (队列_出队(区[索引],
                                     &区[索引]->控制->子队列, &响应)) {
                        if (索引 == 目标 && 响应.调用标识 == 轮次) {
                            得到 = true;
                        } else if (响应.结果长度 > 0) {
                            区_释放(区[索引],
                                    &区[索引]->控制->子队列,
                                    响应.结果长度);
                        }
                    }
                }
            } else {
                uint32_t 扫描起点 = 0;
                uint32_t 扫描终点 = 运行器数;
                if (配置->模式 == 等待_FUTEX && !配置->数组全部) {
                    扫描起点 = 目标;
                    扫描终点 = 目标 + 1;
                }
                for (uint32_t 索引 = 扫描起点; 索引 < 扫描终点; 索引++) {
                    命令项 响应;
                    while (队列_出队(区[索引],
                                     &区[索引]->控制->子队列, &响应)) {
                        if (索引 == 目标 && 响应.调用标识 == 轮次) {
                            得到 = true;
                        } else if (响应.结果长度 > 0) {
                            区_释放(区[索引],
                                    &区[索引]->控制->子队列,
                                    响应.结果长度);
                        }
                    }
                }
            }
            if (得到) {
                if (配置->模式 == 等待_FUTEX) {
                    for (uint32_t 索引 = 0; 索引 < 运行器数; 索引++) {
                        if (!配置->数组全部 && 索引 != 目标) {
                            continue;
                        }
                        atomic_store_explicit(
                            &区[索引]->控制->子队列.等待, 0,
                            memory_order_release);
                    }
                }
                break;
            }
            if (全局完成) {
                struct timespec 时间;
                struct timespec *时间指针 = NULL;
                if (配置->超时毫秒 > 0) {
                    时间.tv_sec = 配置->超时毫秒 / 1000;
                    时间.tv_nsec =
                        (long)(配置->超时毫秒 % 1000) * 1000000L;
                    时间指针 = &时间;
                }
                atomic_store_explicit(&完成区->完成->等待, 1,
                                      memory_order_release);
                int 等待结果 = (int)syscall(
                    SYS_futex, (uint32_t *)&完成区->完成->序号,
                    FUTEX_WAIT, 全局期望, 时间指针, NULL, 0);
                atomic_store_explicit(&完成区->完成->等待, 0,
                                      memory_order_release);
                if (等待结果 < 0 && errno == ETIMEDOUT) {
                    fprintf(stderr, "futexv global futex timeout\n");
                    成功 = false;
                    break;
                }
                continue;
            }
            if (配置->模式 == 等待_FUTEX) {
                /* futex_waitv 在这台内核上带 timeout 时没有按预期被
                 * futex_wake 唤醒；基准用 NULL 无限等待，生产改用单个
                 * 全局完成 futex + 普通 futex_wait(timeout)。 */
                int 索引 = 等待futex数组(等待, (unsigned)等待数量, NULL);
                for (uint32_t 子 = 0; 子 < 运行器数; 子++) {
                    if (!配置->数组全部 && 子 != 目标) {
                        continue;
                    }
                    atomic_store_explicit(
                        &区[子]->控制->子队列.等待, 0,
                        memory_order_release);
                }
                if (索引 < 0) {
                    if (errno == EINTR || errno == EAGAIN) {
                        continue;
                    }
                    fprintf(stderr, "futexv futex_waitv: %s\n",
                            strerror(errno));
                    成功 = false;
                    break;
                }
                if (索引 == 0) {
                    for (uint32_t 子 = 0; 子 < 运行器数; 子++) {
                        if (!存活[子]) {
                            continue;
                        }
                        int 状态 = 0;
                        if (waitpid(进程[子], &状态, WNOHANG) ==
                            进程[子]) {
                            存活[子] = false;
                            进程[子] = 0;
                        }
                    }
                }
            } else {
                struct epoll_event 事件[16];
                int 数量 = epoll_wait(
                    epollfd, 事件, 16,
                    配置->超时毫秒 > 0 ? 配置->超时毫秒 : -1);
                if (数量 == 0) {
                    fprintf(stderr, "futexv epoll timeout\n");
                    成功 = false;
                    break;
                }
                if (数量 < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    fprintf(stderr, "futexv epoll_wait: %s\n",
                            strerror(errno));
                    成功 = false;
                    break;
                }
                for (int 序号 = 0; 序号 < 数量; 序号++) {
                    事件fd_读(事件[序号].data.fd);
                    if (事件[序号].data.fd == 子进程事件fd) {
                        for (uint32_t 子 = 0; 子 < 运行器数; 子++) {
                            if (!存活[子]) {
                                continue;
                            }
                            int 状态 = 0;
                            if (waitpid(进程[子], &状态, WNOHANG) ==
                                进程[子]) {
                                存活[子] = false;
                                进程[子] = 0;
                            }
                        }
                    }
                }
            }
        }
        if (!成功 || !得到) {
            成功 = false;
            break;
        }
        样本[轮次] = 当前纳秒() - 单次开始;
    }
    uint64_t 结束 = 当前纳秒();
    uint64_t cpu后 = 进程cpu毫秒();

清理:
    for (uint32_t 索引 = 0; 索引 < 运行器数; 索引++) {
        if (进程[索引] > 0) {
            if (成功 && 存活[索引]) {
                命令项 停止;
                填充命令(&停止, 0, 操作_停止, 0, 0, 0, 0);
                发送命令(区[索引], &停止, 宿主事件fd[索引],
                         子模式);
                int 状态 = 0;
                if (!等待子进程退出(进程[索引], 500, &状态)) {
                    kill(进程[索引], SIGKILL);
                    (void)waitpid(进程[索引], &状态, 0);
                }
            } else {
                kill(进程[索引], SIGKILL);
                (void)waitpid(进程[索引], NULL, 0);
            }
            进程[索引] = 0;
        }
        if (就绪读[索引] >= 0) {
            close(就绪读[索引]);
        }
        if (宿主事件fd[索引] >= 0) {
            close(宿主事件fd[索引]);
        }
        if (子事件fd[索引] >= 0) {
            close(子事件fd[索引]);
        }
        if (区[索引]) {
            共享区_销毁(区[索引]);
        }
    }
    if (子进程事件fd >= 0) {
        close(子进程事件fd);
    }
    if (epollfd >= 0) {
        close(epollfd);
    }
    全局子事件fd = -1;
    全局等待队列 = NULL;
    if (完成区) {
        完成区_销毁(完成区);
        完成区 = NULL;
    }
    全局完成区 = NULL;

    if (成功 && 配置->次数 > 0 && 样本) {
        qsort(样本, (size_t)配置->次数, sizeof(uint64_t), 比较样本);
        double 纳秒每操作 =
            (double)(结束 - 开始) / (double)配置->次数;
        const char *数组文本 =
            配置->模式 == 等待_全局FUTEX
                ? "global"
                : (配置->数组全部 ? "all" : "active");
        printf("futexv,%s,%u,%s,%llu,%llu,%llu,%llu,%.1f,%.0f,%llu\n",
               模式文本(配置->模式), 运行器数, 数组文本,
               (unsigned long long)配置->次数,
               (unsigned long long)百分位(样本, (size_t)配置->次数, 50),
               (unsigned long long)百分位(样本, (size_t)配置->次数, 99),
               (unsigned long long)百分位(样本, (size_t)配置->次数, 999),
               纳秒每操作, 1e9 / 纳秒每操作,
               (unsigned long long)(cpu后 - cpu前));
        结果 = 0;
    }
    free(样本);
    return 结果;
}

int main(int argc, char **argv)
{
    选项配置 选项;
    if (!解析选项(argc, argv, &选项)) {
        return 2;
    }
    if (选项.子进程) {
        return 运行子进程(&选项);
    }
    if (strcmp(选项.场景, "futexv") == 0) {
        printf("futexv,wake,runners,array,n,p50_ns,p99_ns,p999_ns,"
               "ns_per_op,ops_per_s,cpu_ms\n");
        return 运行futexv(&选项);
    }
    printf("scenario,wake,loop,n,payload,batch,p50_ns,p99_ns,p999_ns,"
           "ns_per_op,ops_per_s,mb_per_s,cpu_ms\n");
    return 运行宿主(&选项);
}
