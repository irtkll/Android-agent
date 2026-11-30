#ifndef AGENT_BACKGROUND_CONTROL_H
#define AGENT_BACKGROUND_CONTROL_H

#include "插件宿主/error.h"
#include "插件宿主/util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* App 层后台运行时控制接口：插件只发 JSON 请求，Android 前台服务、
 * 通知和权限都由 App/frontend 处理。 */
typedef struct ag_background_control_ops {
    int (*请求)(void *状态, const char *请求JSON, ag_buf *响应,
                ag_error *错误);
} ag_background_control_ops;

typedef struct ag_background_control_binding {
    const ag_background_control_ops *操作;
    void *状态;
} ag_background_control_binding;

#ifdef __cplusplus
}
#endif

#endif
