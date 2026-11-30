#ifndef AGENT_SSE_H
#define AGENT_SSE_H

#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct ag_sse {
    ag_buf 行;
    ag_buf 数据;
    bool 有数据;
} ag_sse;

typedef void (*ag_sse_event_cb)(void *用户, char *数据, size_t 长度);

void 初始化SSE(ag_sse *SSE);
void 释放SSE(ag_sse *SSE);
bool SSE输入(ag_sse *SSE, const char *字节, size_t 长度,
                 ag_sse_event_cb 事件回调, void *用户);
/* EOF 时调用：dispatch 没有结尾空行的最后事件。 */
void 完成SSE(ag_sse *SSE, ag_sse_event_cb 事件回调, void *用户);

#endif
