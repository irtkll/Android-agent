#ifndef PLUGIN_HOST_TRACE_H
#define PLUGIN_HOST_TRACE_H

#include "插件宿主/error.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ag_trace_kind {
    AG_TRACE_FILE_READ = 1,
    AG_TRACE_FILE_WRITE,
    AG_TRACE_FILE_RENAME,
    AG_TRACE_FILE_DELETE,
    AG_TRACE_PROCESS_START,
    AG_TRACE_PROCESS_OUTPUT,
    AG_TRACE_PROCESS_EXIT,
    AG_TRACE_THREAD_START,
    AG_TRACE_THREAD_END,
} ag_trace_kind;

/*
 * Observation event. String and data pointers are owned by the emitter and are
 * only valid for the duration of the observer callback. Observers that keep
 * data must copy it.
 */
typedef struct ag_trace_event {
    ag_trace_kind 类型;
    int64_t 时间毫秒;
    int32_t 线程标识;
    int32_t 进程标识;
    int32_t 子进程标识;
    const char *路径;
    const char *命令;
    const char *流;
    const char *数据;
    size_t 数据长度;
    size_t 字节数;
    int 状态;
    bool 成功;
    const char *说明;
} ag_trace_event;

typedef void (*ag_trace_sink_fn)(void *用户, const ag_trace_event *事件);

/* 内核设置接收器；support 只产生事件，不直接调用插件观察器。
 * 宿主当前只发出 AG_TRACE_FILE_READ / AG_TRACE_FILE_WRITE；其它类型
 * 保留给观察器或未来产生者。 */
void 设置跟踪接收器(ag_trace_sink_fn 函数, void *用户);
void 记录跟踪(const ag_trace_event *事件);

#ifdef __cplusplus
}
#endif

#endif
