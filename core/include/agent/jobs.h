#ifndef AGENT_JOBS_H
#define AGENT_JOBS_H

#include "插件宿主/error.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AG_JOB_ID_MAX 64
#define AG_JOB_COMMAND_MAX 4096
#define AG_JOB_SESSION_MAX 128

typedef struct ag_job_info {
    char 标识[AG_JOB_ID_MAX];
    char 命令[AG_JOB_COMMAND_MAX];
    char 会话[AG_JOB_SESSION_MAX];
    char 日志路径[PATH_MAX];
    int64_t 进程组;
    int64_t 进程;
    int64_t 开始毫秒;
    int64_t 结束毫秒;
    int 退出码;
    bool 运行中;
    bool 已完成;
    bool 已取消;
} ag_job_info;

typedef struct ag_jobs_ops {
    int (*启动)(void *状态, const char *工作区, const char *命令,
                const char *会话标识, char *任务标识, size_t 容量,
                ag_error *错误);
    int (*状态)(void *状态, const char *工作区, const char *任务标识,
                ag_job_info *信息, ag_error *错误);
    int (*输出)(void *状态, const char *工作区, const char *任务标识,
                int64_t 偏移, char *输出, size_t 容量,
                int64_t *新偏移, bool *有更多, bool *已完成,
                ag_error *错误);
    int (*终止)(void *状态, const char *工作区, const char *任务标识,
                ag_error *错误);
    int (*列表)(void *状态, const char *工作区, ag_job_info **输出,
                size_t *数量, ag_error *错误);
    void (*释放列表)(ag_job_info *列表, size_t 数量);
} ag_jobs_ops;

#endif
