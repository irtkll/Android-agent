#include "agent/browser_control.h"
#include "agent/device_control.h"
#include "agent/host_api.h"
#include "agent/plugin.h"
#include "插件宿主/plugin_metadata.h"
#include "插件宿主/util.h"
#include "yyjson.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static char 截图路径[PATH_MAX];

static void 添加测试感知状态(yyjson_mut_doc *文档, yyjson_mut_val *对象)
{
    int64_t 现在 = (int64_t)time(NULL) * 1000;
    yyjson_mut_val *状态 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_str(文档, 状态, "foreground", "com.example.chat");
    yyjson_mut_obj_add_str(文档, 状态, "foreground_label", "Chat");
    yyjson_mut_obj_add_str(文档, 状态, "window", "ChatActivity");
    yyjson_mut_obj_add_bool(文档, 状态, "screen_on", true);
    yyjson_mut_obj_add_bool(文档, 状态, "accessibility", true);
    yyjson_mut_obj_add_bool(文档, 状态, "notifications", true);
    yyjson_mut_obj_add_bool(文档, 状态, "raw_input", true);
    yyjson_mut_obj_add_str(文档, 状态, "raw_input_error", "");
    yyjson_mut_obj_add_int(文档, 状态, "last_touch_ms", 现在 - 3000);
    yyjson_mut_obj_add_int(文档, 状态, "last_key_ms", 现在 - 20000);
    yyjson_mut_obj_add_int(文档, 状态, "last_mouse_ms", 0);
    yyjson_mut_obj_add_int(文档, 状态, "last_activity_ms", 现在 - 3000);
    yyjson_mut_obj_add_bool(文档, 状态, "capture_motion", true);
    yyjson_mut_obj_add_bool(文档, 状态, "capture_environment", true);

    yyjson_mut_val *传感器 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_bool(文档, 传感器, "available", true);
    yyjson_mut_obj_add_bool(文档, 传感器, "motion_enabled", true);
    yyjson_mut_obj_add_bool(文档, 传感器, "environment_enabled", true);
    yyjson_mut_obj_add_str(文档, 传感器, "motion", "still");
    yyjson_mut_obj_add_str(文档, 传感器, "posture", "screen up");
    yyjson_mut_obj_add_str(文档, 传感器, "orientation", "portrait");
    yyjson_mut_obj_add_real(文档, 传感器, "tilt_deg", 12.5);
    yyjson_mut_obj_add_real(文档, 传感器, "accel_g", 0.03);
    yyjson_mut_obj_add_real(文档, 传感器, "gyro_dps", 0.6);
    yyjson_mut_obj_add_real(文档, 传感器, "light_lux", 120);
    yyjson_mut_obj_add_str(文档, 传感器, "proximity", "near");
    yyjson_mut_obj_add_real(文档, 传感器, "proximity_cm", 0);
    yyjson_mut_obj_add_real(文档, 传感器, "pressure_hpa", 1012.3);
    yyjson_mut_obj_add_real(文档, 传感器, "ambient_c", 23.1);
    yyjson_mut_obj_add_real(文档, 传感器, "humidity_pct", 45);
    yyjson_mut_obj_add_int(文档, 传感器, "steps_total", 1234);
    yyjson_mut_obj_add_bool(文档, 传感器, "steps_available", true);
    yyjson_mut_val *清单 = yyjson_mut_arr(文档);
    yyjson_mut_arr_add_str(文档, 清单, "accelerometer");
    yyjson_mut_arr_add_str(文档, 清单, "gyroscope");
    yyjson_mut_arr_add_str(文档, 清单, "light");
    yyjson_mut_arr_add_str(文档, 清单, "step counter");
    yyjson_mut_obj_add_val(文档, 传感器, "sensors", 清单);
    yyjson_mut_obj_add_val(文档, 状态, "sensors", 传感器);

    yyjson_mut_val *输入 = yyjson_mut_arr(文档);
    yyjson_mut_val *触摸屏 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_str(文档, 触摸屏, "name", "touchpanel");
    yyjson_mut_obj_add_str(文档, 触摸屏, "kind", "touchscreen");
    yyjson_mut_obj_add_bool(文档, 触摸屏, "virtual", false);
    yyjson_mut_arr_add_val(输入, 触摸屏);
    yyjson_mut_val *键盘 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_str(文档, 键盘, "name", "mtk-kpd");
    yyjson_mut_obj_add_str(文档, 键盘, "kind", "keyboard");
    yyjson_mut_obj_add_bool(文档, 键盘, "virtual", false);
    yyjson_mut_arr_add_val(输入, 键盘);
    yyjson_mut_obj_add_val(文档, 状态, "inputs", 输入);
    yyjson_mut_obj_add_val(文档, 对象, "state", 状态);
}

static void 添加测试感知事件(yyjson_mut_doc *文档, yyjson_mut_val *数组)
{
    int64_t 现在 = (int64_t)time(NULL) * 1000;
    yyjson_mut_val *通知 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_uint(文档, 通知, "seq", 1);
    yyjson_mut_obj_add_int(文档, 通知, "t", 现在 - 2500);
    yyjson_mut_obj_add_str(文档, 通知, "kind", "notification");
    yyjson_mut_obj_add_str(文档, 通知, "app", "com.example.chat");
    yyjson_mut_obj_add_str(文档, 通知, "label", "Chat");
    yyjson_mut_obj_add_str(文档, 通知, "text", "Alice: hello");
    yyjson_mut_arr_add_val(数组, 通知);

    yyjson_mut_val *触摸 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_uint(文档, 触摸, "seq", 2);
    yyjson_mut_obj_add_int(文档, 触摸, "t", 现在 - 1200);
    yyjson_mut_obj_add_str(文档, 触摸, "kind", "touch");
    yyjson_mut_obj_add_str(文档, 触摸, "app", "com.example.chat");
    yyjson_mut_obj_add_str(文档, 触摸, "label", "Chat");
    yyjson_mut_obj_add_str(文档, 触摸, "text", "down x=540 y=1200");
    yyjson_mut_arr_add_val(数组, 触摸);

    yyjson_mut_val *按键 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_uint(文档, 按键, "seq", 3);
    yyjson_mut_obj_add_int(文档, 按键, "t", 现在 - 800);
    yyjson_mut_obj_add_str(文档, 按键, "kind", "key");
    yyjson_mut_obj_add_str(文档, 按键, "app", "");
    yyjson_mut_obj_add_str(文档, 按键, "label", "");
    yyjson_mut_obj_add_str(文档, 按键, "text", "h");
    yyjson_mut_arr_add_val(数组, 按键);
}

static int 设备请求(void *状态, const char *请求JSON, ag_buf *响应,
                     ag_error *错误)
{
    (void)状态;
    if (!响应) {
        设置错误(错误, AG_ERR_INVALID, "missing response");
        return AG_ERR_INVALID;
    }
    const char *文本 = 请求JSON && *请求JSON ? 请求JSON : "{}";
    yyjson_doc *文档 = yyjson_read(文本, strlen(文本), 0);
    if (!文档) {
        设置错误(错误, AG_ERR_INVALID, "bad request");
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    const char *操作 = "";
    yyjson_val *操作值 = yyjson_obj_get(根, "op");
    if (yyjson_is_str(操作值)) {
        操作 = yyjson_get_str(操作值);
    }
    yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
    if (!回包) {
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(回包);
    yyjson_mut_doc_set_root(回包, 对象);
    yyjson_mut_obj_add_bool(回包, 对象, "ok", true);
    yyjson_mut_obj_add_str(回包, 对象, "backend", "accessibility");
    if (strcmp(操作, "probe") == 0) {
        yyjson_mut_obj_add_bool(回包, 对象, "enabled", true);
        yyjson_mut_obj_add_int(回包, 对象, "sdk", 35);
        yyjson_mut_obj_add_str(回包, 对象, "model", "Fake Accessibility");
    } else if (strcmp(操作, "info") == 0) {
        yyjson_mut_obj_add_str(回包, 对象, "model", "Fake Accessibility");
        yyjson_mut_obj_add_str(回包, 对象, "brand", "Fake");
        yyjson_mut_obj_add_str(回包, 对象, "android", "15");
        yyjson_mut_obj_add_int(回包, 对象, "sdk", 35);
        yyjson_mut_obj_add_int(回包, 对象, "width", 1080);
        yyjson_mut_obj_add_int(回包, 对象, "height", 2400);
        yyjson_mut_obj_add_int(回包, 对象, "density", 480);
        yyjson_mut_obj_add_int(回包, 对象, "rotation", 0);
        yyjson_mut_obj_add_str(回包, 对象, "package", "com.example");
        yyjson_mut_obj_add_str(回包, 对象, "window_class",
                               "com.example.MainActivity");
        yyjson_mut_obj_add_str(回包, 对象, "activity",
                               "com.example.MainActivity");
    } else if (strcmp(操作, "ui") == 0) {
        yyjson_mut_obj_add_str(
            回包, 对象, "text",
            "# ui backend=accessibility rotation=0 screen=1080x2400 "
            "package=com.example\n"
            "      [0] android.widget.FrameLayout bounds=0,0,1080,2400\n"
            "        [1] android.widget.TextView text=\"设置\" "
            "id=\"com.example:id/settings\" bounds=100,200,300,400\n"
            "        [2] android.widget.EditText text=\"搜索\" "
            "id=\"com.example:id/search\" bounds=100,500,900,600 editable "
            "focused\n");
        yyjson_mut_obj_add_int(回包, 对象, "width", 1080);
        yyjson_mut_obj_add_int(回包, 对象, "height", 2400);
        yyjson_mut_obj_add_int(回包, 对象, "rotation", 0);
        yyjson_mut_obj_add_str(回包, 对象, "package", "com.example");
    } else if (strcmp(操作, "tap") == 0 ||
               strcmp(操作, "long_press") == 0) {
        yyjson_mut_obj_add_str(回包, 对象, "action", 操作);
        yyjson_mut_obj_add_int(
            回包, 对象, "x",
            yyjson_get_sint(yyjson_obj_get(根, "x")));
        yyjson_mut_obj_add_int(
            回包, 对象, "y",
            yyjson_get_sint(yyjson_obj_get(根, "y")));
    } else if (strcmp(操作, "swipe") == 0) {
        yyjson_mut_obj_add_str(回包, 对象, "action", "swipe");
        yyjson_mut_obj_add_int(回包, 对象, "x1", 10);
        yyjson_mut_obj_add_int(回包, 对象, "y1", 20);
        yyjson_mut_obj_add_int(回包, 对象, "x2", 30);
        yyjson_mut_obj_add_int(回包, 对象, "y2", 40);
        yyjson_val *点数组 = yyjson_obj_get(根, "points");
        yyjson_mut_obj_add_int(
            回包, 对象, "points_count",
            yyjson_is_arr(点数组) ? (int64_t)yyjson_arr_size(点数组) : 0);
        yyjson_val *停留 = yyjson_obj_get(根, "hold_ms");
        yyjson_val *时长 = yyjson_obj_get(根, "duration_ms");
        yyjson_mut_obj_add_int(回包, 对象, "hold_ms",
                               yyjson_is_int(停留)
                                   ? yyjson_get_sint(停留) : 0);
        yyjson_mut_obj_add_int(回包, 对象, "duration_ms",
                               yyjson_is_int(时长)
                                   ? yyjson_get_sint(时长) : 0);
    } else if (strcmp(操作, "scroll") == 0) {
        yyjson_mut_obj_add_str(回包, 对象, "action", "scroll");
        yyjson_mut_obj_add_str(回包, 对象, "direction", "up");
    } else if (strcmp(操作, "tap_text") == 0) {
        yyjson_mut_obj_add_str(回包, 对象, "action", "tap_text");
        yyjson_mut_obj_add_int(回包, 对象, "x", 200);
        yyjson_mut_obj_add_int(回包, 对象, "y", 300);
        yyjson_val *值 = yyjson_obj_get(根, "text");
        yyjson_mut_obj_add_str(
            回包, 对象, "text",
            yyjson_is_str(值) ? yyjson_get_str(值) : "");
    } else if (strcmp(操作, "type") == 0) {
        yyjson_val *值 = yyjson_obj_get(根, "text");
        const char *类型文本 =
            yyjson_is_str(值) ? yyjson_get_str(值) : "";
        bool Unicode = false;
        for (const unsigned char *游标 =
                 (const unsigned char *)类型文本;
             *游标; 游标++) {
            if (*游标 >= 0x80) {
                Unicode = true;
                break;
            }
        }
        yyjson_mut_obj_add_str(回包, 对象, "action", "type");
        yyjson_mut_obj_add_int(回包, 对象, "bytes",
                               (int64_t)strlen(类型文本));
        yyjson_mut_obj_add_bool(回包, 对象, "unicode", Unicode);
        yyjson_mut_obj_add_str(回包, 对象, "mode", "append");
        yyjson_mut_obj_add_bool(回包, 对象, "submitted", false);
    } else if (strcmp(操作, "key") == 0) {
        yyjson_mut_obj_add_str(回包, 对象, "action", "key");
        yyjson_mut_obj_add_int(
            回包, 对象, "key",
            yyjson_get_sint(yyjson_obj_get(根, "key")));
        yyjson_mut_obj_add_int(
            回包, 对象, "count",
            yyjson_get_sint(yyjson_obj_get(根, "count")));
    } else if (strcmp(操作, "open") == 0) {
        yyjson_mut_obj_add_str(回包, 对象, "action", "open");
        yyjson_val *应用 = yyjson_obj_get(根, "package");
        if (yyjson_is_str(应用)) {
            yyjson_mut_obj_add_str(回包, 对象, "package",
                                   yyjson_get_str(应用));
        }
    } else if (strcmp(操作, "apps") == 0) {
        yyjson_mut_val *数组 = yyjson_mut_arr(回包);
        yyjson_mut_arr_add_str(回包, 数组, "com.example.one");
        yyjson_mut_arr_add_str(回包, 数组, "com.example.two");
        yyjson_mut_obj_add_val(回包, 对象, "packages", 数组);
        yyjson_mut_obj_add_int(回包, 对象, "count", 2);
    } else if (strcmp(操作, "screenshot") == 0) {
        yyjson_mut_obj_add_str(回包, 对象, "path",
                               截图路径[0] ? 截图路径 : "/nonexistent.png");
        yyjson_mut_obj_add_int(回包, 对象, "width", 1);
        yyjson_mut_obj_add_int(回包, 对象, "height", 1);
        yyjson_mut_obj_add_int(回包, 对象, "bytes", 67);
    } else if (strcmp(操作, "sense_poll") == 0) {
        yyjson_val *游标值 = yyjson_obj_get(根, "after");
        uint64_t 游标 = yyjson_is_uint(游标值)
                            ? yyjson_get_uint(游标值) : 0;
        yyjson_mut_val *数组 = yyjson_mut_arr(回包);
        if (游标 < 1) {
            添加测试感知事件(回包, 数组);
        }
        yyjson_mut_obj_add_val(回包, 对象, "events", 数组);
        yyjson_mut_obj_add_uint(回包, 对象, "last_seq", 3);
        添加测试感知状态(回包, 对象);
    } else if (strcmp(操作, "permissions") == 0) {
        yyjson_mut_obj_add_bool(回包, 对象, "accessibility", true);
        yyjson_mut_obj_add_bool(回包, 对象, "notifications", true);
        yyjson_mut_obj_add_bool(回包, 对象, "notification_granted", true);
        yyjson_mut_obj_add_bool(回包, 对象, "raw_input", false);
    } else if (strcmp(操作, "sense_state") == 0 ||
               strcmp(操作, "sense_control") == 0) {
        yyjson_mut_obj_add_uint(回包, 对象, "last_seq", 3);
        添加测试感知状态(回包, 对象);
    } else if (strcmp(操作, "virtual_screen") == 0) {
        const char *动作值 = "";
        yyjson_val *动作 = yyjson_obj_get(根, "action");
        if (yyjson_is_str(动作)) {
            动作值 = yyjson_get_str(动作);
        }
        bool 关闭 = strcmp(动作值, "close") == 0;
        yyjson_mut_obj_add_bool(回包, 对象, "created", !关闭);
        if (!关闭) {
            yyjson_mut_obj_add_int(回包, 对象, "display_id", 42);
            yyjson_mut_obj_add_int(回包, 对象, "width", 720);
            yyjson_mut_obj_add_int(回包, 对象, "height", 1600);
            yyjson_mut_obj_add_int(回包, 对象, "density", 320);
            yyjson_mut_obj_add_bool(回包, 对象, "has_frame", true);
        }
        if (strcmp(动作值, "screenshot") == 0) {
            yyjson_mut_obj_add_str(回包, 对象, "path",
                                   "/tmp/fake-virtual.jpg");
            yyjson_mut_obj_add_str(回包, 对象, "mime", "image/jpeg");
            yyjson_mut_obj_add_int(回包, 对象, "width", 720);
            yyjson_mut_obj_add_int(回包, 对象, "height", 1600);
            yyjson_mut_obj_add_int(回包, 对象, "bytes", 4321);
            yyjson_mut_obj_add_int(回包, 对象, "age_ms", 100);
        }
    } else if (strcmp(操作, "sense_camera") == 0) {
        yyjson_mut_obj_add_str(回包, 对象, "path",
                               "/tmp/fake-camera.jpg");
        yyjson_mut_obj_add_str(回包, 对象, "mime", "image/jpeg");
        yyjson_mut_obj_add_str(回包, 对象, "lens", "back");
        yyjson_mut_obj_add_int(回包, 对象, "width", 1280);
        yyjson_mut_obj_add_int(回包, 对象, "height", 720);
        yyjson_mut_obj_add_int(回包, 对象, "bytes", 1234);
    } else {
        yyjson_mut_obj_add_bool(回包, 对象, "ok", false);
        yyjson_mut_obj_add_str(回包, 对象, "code", "unsupported");
        yyjson_mut_obj_add_str(回包, 对象, "error", "unsupported op");
    }
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(回包, 0, &长度);
    yyjson_mut_doc_free(回包);
    yyjson_doc_free(文档);
    if (!JSON) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (getenv("AGENT_DEVICE_DEBUG")) {
        fprintf(stderr, "fake resp=%p len=%zu cap=%zu json=%zu: %s\n", (void*)响应, 响应?响应->长度:0, 响应?响应->容量:0, strlen(JSON), JSON);
    }
    bool 成功 = 缓冲追加字符串(响应, JSON);
    free(JSON);
    if (!成功) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    return AG_OK;
}

static const ag_device_control_ops 测试操作 = {
    .请求 = 设备请求,
};

static const ag_device_control_binding 测试绑定 = {
    .操作 = &测试操作,
    .状态 = NULL,
};

static int 浏览器请求(void *状态, const char *请求JSON, ag_buf *响应,
                       ag_error *错误)
{
    (void)状态;
    if (!响应) {
        设置错误(错误, AG_ERR_INVALID, "missing browser response");
        return AG_ERR_INVALID;
    }
    const char *请求 = 请求JSON && *请求JSON ? 请求JSON : "{}";
    if (strstr(请求, "\"op\":\"open\"")) {
        缓冲追加字符串(
            响应,
            "{\"ok\":true,\"url\":\"https://example.com/\","
            "\"title\":\"Example\",\"loading\":false}");
    } else if (strstr(请求, "\"op\":\"snapshot\"")) {
        缓冲追加字符串(
            响应,
            "{\"ok\":true,\"snapshot\":\"url: https://example.com/\\n"
            "interactive:\\n[1] button \\\"Go\\\"\\n\"}");
    } else if (strstr(请求, "\"op\":\"click\"")) {
        缓冲追加字符串(
            响应,
            "{\"ok\":true,\"op\":\"click\",\"ref\":1,"
            "\"trusted_touch\":true}");
    } else if (strstr(请求, "\"op\":\"screenshot\"")) {
        缓冲追加字符串(
            响应,
            "{\"ok\":true,\"width\":1,\"height\":1,\"data\":"
            "\"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lE"
            "QVR42mP8/x8AAusB9Wl2ZQAAAABJRU5ErkJggg==\"}");
    } else {
        缓冲追加字符串(响应, "{\"ok\":true,\"result\":\"ok\"}");
    }
    return AG_OK;
}

static const ag_browser_control_ops 测试浏览器操作 = {
    .请求 = 浏览器请求,
};

static const ag_browser_control_binding 测试浏览器绑定 = {
    .操作 = &测试浏览器操作,
    .状态 = NULL,
};

static int 测试浏览器接口(ag_context 上下文, ag_error *错误);

static int 测试应用(ag_context 上下文, const char *配置JSON,
                     ag_error *错误)
{
    if (配置JSON && *配置JSON) {
        yyjson_doc *文档 = yyjson_read(配置JSON, strlen(配置JSON), 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            yyjson_val *值 = yyjson_obj_get(根, "png");
            if (yyjson_is_str(值)) {
                复制字符串(截图路径, yyjson_get_str(值), sizeof(截图路径));
            }
            yyjson_doc_free(文档);
        }
    }
    int 结果 = 添加上下文接口(上下文, "device.control", &测试绑定,
                             错误);
    if (结果 != AG_OK) {
        return 结果;
    }
    return 测试浏览器接口(上下文, 错误);
}

static int 测试浏览器接口(ag_context 上下文, ag_error *错误)
{
    return 添加上下文接口(上下文, "browser.control",
                           &测试浏览器绑定, 错误);
}

const ag_plugin_v2 ag_plugin_test_device_control = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "frontend.android",
    .名称 = "Test device control",
    .版本 = "1.0.0",
    .描述 = "Canned device.control provider for tools.device tests.",
    .应用 = 测试应用,
};

const ag_plugin_v2 *ag_plugin_descriptor(void)
{
    return &ag_plugin_test_device_control;
}

AG_PLUGIN_METADATA("frontend.android")
