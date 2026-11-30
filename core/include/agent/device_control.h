#ifndef AGENT_DEVICE_CONTROL_H
#define AGENT_DEVICE_CONTROL_H

#include "插件宿主/error.h"
#include "插件宿主/util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* frontend.android 暴露给 tools.device 的平台设备控制接口。
 * 请求和响应都是 JSON 文本；实现负责和 App 进程同步往返。 */
typedef struct ag_device_control_ops {
    int (*请求)(void *状态, const char *请求JSON, ag_buf *响应,
                ag_error *错误);
} ag_device_control_ops;

typedef struct ag_device_control_binding {
    const ag_device_control_ops *操作;
    void *状态;
} ag_device_control_binding;

#ifdef __cplusplus
}
#endif

#endif
