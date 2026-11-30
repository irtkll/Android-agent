#ifndef AGENT_CONTEXT_ARCHIVE_H
#define AGENT_CONTEXT_ARCHIVE_H

#include "插件宿主/error.h"
#include "插件宿主/util.h"

#include <stddef.h>

/* Session 插件提供的历史归档检索；查询为空时返回最近归档。 */
typedef struct ag_context_archive_ops {
    int (*搜索)(void *状态, const char *工作区, const char *会话路径,
                const char *查询, size_t 限制, ag_buf *输出,
                ag_error *错误);
} ag_context_archive_ops;

#endif
