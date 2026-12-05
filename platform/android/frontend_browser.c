/* frontend.android 的浏览器域：把 tools.browser 的请求转发给 App 进程的
 * 系统 WebView（BrowserControl.handle），再等待 App 的 JSON 回包。 */
#include "frontend_internal.h"

#include "agent/browser_control.h"

#include <stdlib.h>
#include <string.h>

static int 浏览器控制请求(void *状态, const char *请求JSON, ag_buf *响应,
                           ag_error *错误)
{
    (void)状态;
    if (!响应) {
        设置错误(错误, AG_ERR_INVALID, "missing browser response buffer");
        return AG_ERR_INVALID;
    }
    if (!前端.上下文 || !atomic_load(&前端.运行中)) {
        设置错误(错误, AG_ERR_IO, "frontend is not running");
        return AG_ERR_IO;
    }
    uint64_t 标识 = 0;
    等待项 *项 = 注册等待(&标识);
    if (!项) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    int64_t 超时毫秒 = 45000;
    if (请求JSON && *请求JSON) {
        yyjson_doc *请求文档 = yyjson_read(请求JSON, strlen(请求JSON), 0);
        if (请求文档) {
            yyjson_val *超时值 = yyjson_obj_get(
                yyjson_doc_get_root(请求文档), "timeout_ms");
            if (yyjson_is_int(超时值)) {
                超时毫秒 = yyjson_get_sint(超时值);
            }
            yyjson_doc_free(请求文档);
        }
    }
    if (超时毫秒 < 1000) {
        超时毫秒 = 1000;
    }
    if (超时毫秒 > 120000) {
        超时毫秒 = 120000;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    bool 发送成功 = false;
    if (文档) {
        yyjson_mut_val *根 = yyjson_mut_obj(文档);
        yyjson_mut_doc_set_root(文档, 根);
        yyjson_mut_obj_add_str(文档, 根, "event", "browser");
        yyjson_mut_obj_add_uint(文档, 根, "id", 标识);
        yyjson_mut_obj_add_str(文档, 根, "params",
                                请求JSON && *请求JSON ? 请求JSON : "{}");
        发送成功 = 发送文档(文档);
    }
    struct timespec 截止;
    clock_gettime(CLOCK_REALTIME, &截止);
    截止.tv_sec += 超时毫秒 / 1000;
    截止.tv_nsec += (long)(超时毫秒 % 1000) * 1000000L;
    if (截止.tv_nsec >= 1000000000L) {
        截止.tv_sec++;
        截止.tv_nsec -= 1000000000L;
    }
    bool 完成 = 发送成功 && 等待回复(项, &截止);
    bool 成功 = 完成 && 项->成功 && 项->文本 && *项->文本;
    if (成功) {
        缓冲追加字符串(响应, 项->文本);
    } else {
        设置错误(错误, AG_ERR_IO, "browser control failed: %s",
                项->文本 && *项->文本 ? 项->文本
                                       : (完成 ? "empty response"
                                               : "app did not respond"));
    }
    注销等待(项);
    return 成功 ? AG_OK : AG_ERR_IO;
}

const ag_browser_control_ops 浏览器控制操作 = {
    .请求 = 浏览器控制请求,
};
