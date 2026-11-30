#ifndef AGENT_CHECKPOINT_H
#define AGENT_CHECKPOINT_H

#include "agent/session.h"
#include "插件宿主/error.h"

#include <stdbool.h>
#include <stddef.h>

#define AG_CHECKPOINT_NAME_MAX 160
#define AG_CHECKPOINT_TIME_MAX 80

typedef struct ag_checkpoint_info {
    char 标识[AG_CHECKPOINT_NAME_MAX];
    char 类型[16];
    char 创建时间[AG_CHECKPOINT_TIME_MAX];
    long long 文件数;
    bool 有会话;
    char 会话标识[AG_SESSION_ID_MAX];
    long long 轮次数;
    bool 有轮次;
} ag_checkpoint_info;

typedef struct ag_checkpoint_ops {
    /* 列出指定工作区的检查点或分支；类型为 "checkpoints" 或 "branches"。 */
    int (*列出)(void *状态, const char *工作区, const char *类型,
                ag_checkpoint_info **列表, size_t *数量, ag_error *错误);
    void (*释放列表)(ag_checkpoint_info *列表, size_t 数量);
} ag_checkpoint_ops;

typedef struct ag_checkpoint_binding {
    const ag_checkpoint_ops *操作;
    void *状态;
} ag_checkpoint_binding;

#endif
