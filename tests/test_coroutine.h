#ifndef AGENT_TEST_COROUTINE_H
#define AGENT_TEST_COROUTINE_H

#include "调度/协程调度器.h"
#include "调度/等待源.h"

#include <stdint.h>

typedef struct 测试协程参数 {
    int (*主体)(void *);
    void *参数;
    int 结果;
} 测试协程参数;

static void 测试协程包装(mco_coro *句柄)
{
    (void)句柄;
    测试协程参数 *参数 = (测试协程参数 *)协程_用户数据();
    参数->结果 = 参数->主体(参数->参数);
    协程调度器_停止();
}

/* 进程插件调用必须在协程上下文里执行；测试主体整体放进一条协程。 */
static inline int 测试运行协程(int (*主体)(void *), void *参数)
{
    if (等待源_初始化() != 0) {
        return -1;
    }
    协程调度器_重置停止();
    测试协程参数 包装 = {.主体 = 主体, .参数 = 参数};
    int 创建 = 协程调度器_创建协程(测试协程包装, &包装);
    if (创建 == 0) {
        (void)协程调度器_运行();
    }
    等待源_清理();
    return 创建 == 0 ? 包装.结果 : -1;
}

#endif
