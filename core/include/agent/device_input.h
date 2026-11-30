#ifndef AGENT_DEVICE_INPUT_H
#define AGENT_DEVICE_INPUT_H

#include "插件宿主/error.h"
#include "插件宿主/util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* tools.device 暴露的原始输入查询接口：从当前 ADB/root 后端读取最近
 * 输入事件（dumpsys input 的 RecentQueue 或 getevent）。device.sense
 * 用它把精确坐标/物理键注入感知事件环。 */
typedef struct ag_device_input_ops {
    /* {"op":"status"} 或
     * {"op":"recent","since_ms":0,"limit":20,"max_age_ms":5000} */
    int (*请求)(void *状态, const char *请求JSON, ag_buf *响应,
                ag_error *错误);
} ag_device_input_ops;

typedef struct ag_device_input_binding {
    const ag_device_input_ops *操作;
    void *状态;
} ag_device_input_binding;

#ifdef __cplusplus
}
#endif

#endif
