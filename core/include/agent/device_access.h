#ifndef AGENT_DEVICE_ACCESS_H
#define AGENT_DEVICE_ACCESS_H

#include "插件宿主/error.h"
#include "插件宿主/util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 设备权限/访问代理：唯一负责设备能力状态、授权入口和特权访问策略。
 * 其他插件通过 device.access 接口查询状态或请求打开对应设置页；
 * 具体设备控制/采集仍由 tools.device、device.sense 实现。 */
typedef struct ag_device_access_ops {
    /* 请求JSON 为空或 "{}"；响应为能力状态 JSON。 */
    int (*状态)(void *状态, const char *请求JSON, ag_buf *响应,
                ag_error *错误);
    /* {"capability":"accessibility|notifications|adb|root|background",
     *  "action":"open_settings"} */
    int (*请求)(void *状态, const char *请求JSON, ag_buf *响应,
                ag_error *错误);
} ag_device_access_ops;

typedef struct ag_device_access_binding {
    const ag_device_access_ops *操作;
    void *状态;
} ag_device_access_binding;

#ifdef __cplusplus
}
#endif

#endif
