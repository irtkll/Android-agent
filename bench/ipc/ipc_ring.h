#ifndef IPC_RING_H
#define IPC_RING_H

#include "ipc_shared.h"

#include <stddef.h>
#include <time.h>

typedef struct 等待器 等待器;

typedef struct 完成区 {
    void *基址;
    size_t 大小;
    int 描述符;
    共享完成 *完成;
} 完成区;

完成区 *完成区_创建(int *描述符, char *错误, size_t 错误容量);
完成区 *完成区_映射(int 描述符, char *错误, size_t 错误容量);
void 完成区_销毁(完成区 *区);
void 完成_通知(共享完成 *完成, uint32_t 标识);

共享区 *共享区_创建(size_t *总大小, int *描述符, char *错误,
                     size_t 错误容量);
共享区 *共享区_映射(int 描述符, size_t 大小, char *错误,
                     size_t 错误容量);
void 共享区_销毁(共享区 *区);
void 共享区_初始化(共享区 *区);
bool 共享区_验证(共享区 *区, char *错误, size_t 错误容量);

void 队列_初始化(队列状态 *队列, uint32_t 容量, uint32_t 区容量,
                 uint32_t 项偏移, uint32_t 区偏移);
bool 队列_入队(共享区 *区, 队列状态 *队列, const 命令项 *项);
bool 队列_出队(共享区 *区, 队列状态 *队列, 命令项 *输出);
bool 区_写(共享区 *区, 队列状态 *队列, const void *数据, uint32_t 长度,
           uint32_t *偏移);
void 区_读(共享区 *区, 队列状态 *队列, uint32_t 偏移, uint32_t 长度,
           void *输出);
void 区_释放(共享区 *区, 队列状态 *队列, uint32_t 长度);

void 队列_唤醒(队列状态 *队列, int 事件fd, 等待模式 模式);
bool 队列_等待(队列状态 *队列, 等待器 *等待器, int 事件fd,
              等待模式 模式, int 超时毫秒);
bool 队列_等待FUTEX(队列状态 *队列, int 超时毫秒);
void 设置队列自旋次数(uint32_t 次数);
int 等待futex数组(futex等待项 *等待, unsigned 数量,
                  const struct timespec *超时);

int 事件fd_创建(void);
void 事件fd_写(int fd, uint64_t 值);
void 事件fd_读(int fd);

uint64_t 当前纳秒(void);

#endif
