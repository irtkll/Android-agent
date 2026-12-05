#ifndef AGENT_BROWSER_CONTROL_H
#define AGENT_BROWSER_CONTROL_H

#include "插件宿主/error.h"
#include "插件宿主/util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* frontend.android 暴露给 tools.browser 的 WebView 控制接口。
 * 请求和响应都是 JSON 文本；App 侧在系统 WebView 的内核上执行
 * navigate / DOM snapshot / click / type / eval。 */
typedef struct ag_browser_control_ops {
    int (*请求)(void *状态, const char *请求JSON, ag_buf *响应,
                ag_error *错误);
} ag_browser_control_ops;

typedef struct ag_browser_control_binding {
    const ag_browser_control_ops *操作;
    void *状态;
} ag_browser_control_binding;

#ifdef __cplusplus
}
#endif

#endif
