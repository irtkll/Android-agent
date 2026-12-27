/* 设备权限/访问代理插件。
 *
 * 只做三件事：
 *   1. 汇总设备能力状态：无障碍、通知使用权、root/su、无线 ADB、后台运行；
 *   2. 打开对应的系统授权/设置页；
 *   3. 通过 device.access 接口把状态和请求入口暴露给其他插件。
 *
 * 不实现 tap/swipe/UI 树/截图（tools.device），也不实现事件归一化/提示
 * （device.sense）。底层 ADB/root 执行仍由 tools.device 提供。 */
#include "agent/agent.h"
#include "agent/background_control.h"
#include "agent/device_access.h"
#include "agent/device_control.h"
#include "agent/device_input.h"
#include "agent/domain.h"
#include "agent/host_api.h"
#include "agent/kernel.h"

#include "domain.h"
#include "tool_common.h"
#include "yyjson.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct 访问状态 {
    ag_context 上下文;
    ag_device_access_binding 绑定;
} 访问状态;

/* ------------------------------------------------------------------------- */
/* 跨插件调用                                                                 */
/* ------------------------------------------------------------------------- */

typedef struct 调用参数 {
    const char *请求;
    ag_buf *响应;
} 调用参数;

static int 设备控制回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_device_control_binding *绑定 =
        (const ag_device_control_binding *)接口;
    调用参数 *参数 = (调用参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->请求 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "device.control interface is unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->请求(绑定->状态, 参数->请求, 参数->响应, 错误);
}

static int 调用前端(访问状态 *状态, const char *请求JSON, ag_buf *响应,
                    ag_error *错误)
{
    调用参数 参数 = {.请求 = 请求JSON, .响应 = 响应};
    return 调用插件接口(状态->上下文, "frontend.android", "device.control",
                        设备控制回调, &参数, 错误);
}

static int 后台控制回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_background_control_binding *绑定 =
        (const ag_background_control_binding *)接口;
    调用参数 *参数 = (调用参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->请求 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "background.control interface is unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->请求(绑定->状态, 参数->请求, 参数->响应, 错误);
}

static int 调用后台(访问状态 *状态, const char *请求JSON, ag_buf *响应,
                    ag_error *错误)
{
    调用参数 参数 = {.请求 = 请求JSON, .响应 = 响应};
    return 调用插件接口(状态->上下文, "frontend.android",
                         "background.control", 后台控制回调, &参数, 错误);
}

static int 输入回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_device_input_binding *绑定 =
        (const ag_device_input_binding *)接口;
    调用参数 *参数 = (调用参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->请求 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "device.input interface is unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->请求(绑定->状态, 参数->请求, 参数->响应, 错误);
}

static int 调用输入(访问状态 *状态, const char *请求JSON, ag_buf *响应,
                    ag_error *错误)
{
    调用参数 参数 = {.请求 = 请求JSON, .响应 = 响应};
    return 调用插件接口(状态->上下文, "tools.device", "device.input",
                        输入回调, &参数, 错误);
}

/* ------------------------------------------------------------------------- */
/* 状态                                                                       */
/* ------------------------------------------------------------------------- */

static const char *const su候选[] = {
    "/system/bin/su",
    "/system/xbin/su",
    "/sbin/su",
    "/data/adb/ksu/bin/su",
    "/data/adb/magisk/su",
    NULL,
};

/* 宿主/前端的错误文本可能带 NUL 或非 UTF-8 字节，直接写 JSON 会让
 * 整个响应编码失败；错误信息只需要可读，统一净化成 ASCII 安全文本。 */
static void 添加安全文本(yyjson_mut_doc *文档, yyjson_mut_val *对象,
                         const char *键, const char *文本)
{
    char 缓冲[512];
    size_t 写入 = 0;
    if (文本) {
        for (const unsigned char *读取 = (const unsigned char *)文本;
             *读取 && 写入 + 1 < sizeof(缓冲); 读取++) {
            if (*读取 < 0x20 || *读取 == 0x7f) {
                缓冲[写入++] = ' ';
            } else if (*读取 < 0x80) {
                缓冲[写入++] = (char)*读取;
            } else {
                缓冲[写入++] = '?';
            }
        }
    }
    缓冲[写入] = '\0';
    yyjson_mut_obj_add_strcpy(文档, 对象, 键, 缓冲);
}

static bool su可见(void)
{
    for (size_t 索引 = 0; su候选[索引]; 索引++) {
        if (access(su候选[索引], X_OK) == 0) {
            return true;
        }
    }
    return false;
}

static yyjson_mut_val *解析前端状态(访问状态 *状态, yyjson_mut_doc *文档,
                                   char *错误文本, size_t 错误容量)
{
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    /* 设置页状态查询是控制面：App 忙时 3 秒内失败，不能占住分发线程。 */
    设置插件调用超时(3000);
    int 结果 = 调用前端(状态, "{\"op\":\"permissions\",\"action\":\"status\"}",
                       &响应, &错误);
    设置插件调用超时(0);
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    bool 成功 = false;
    const char *失败消息 = NULL;
    if (结果 == AG_OK && 响应.长度 > 0) {
        yyjson_doc *文档响应 = yyjson_read(响应.数据, 响应.长度, 0);
        if (文档响应) {
            yyjson_val *根 = yyjson_doc_get_root(文档响应);
            if (yyjson_is_obj(根) &&
                yyjson_get_bool(yyjson_obj_get(根, "ok"))) {
                yyjson_val *无障碍 = yyjson_obj_get(根, "accessibility");
                yyjson_val *通知 = yyjson_obj_get(根, "notifications");
                yyjson_val *授权 = yyjson_obj_get(根, "notification_granted");
                yyjson_val *原始 = yyjson_obj_get(根, "raw_input");
                yyjson_val *设备开关 = yyjson_obj_get(根, "device_control");
                yyjson_val *设备模式 = yyjson_obj_get(根, "device_mode");
                yyjson_mut_obj_add_bool(文档, 对象, "accessibility",
                                        yyjson_get_bool(无障碍));
                yyjson_mut_obj_add_bool(文档, 对象, "notifications",
                                        yyjson_get_bool(通知));
                yyjson_mut_obj_add_bool(文档, 对象, "notification_granted",
                                        yyjson_get_bool(授权));
                yyjson_mut_obj_add_bool(文档, 对象, "raw_input",
                                        yyjson_get_bool(原始));
                yyjson_mut_obj_add_bool(文档, 对象, "device_control",
                                        yyjson_get_bool(设备开关));
                if (yyjson_is_str(设备模式)) {
                    yyjson_mut_obj_add_strcpy(文档, 对象, "device_mode",
                                              yyjson_get_str(设备模式));
                }
                const char *布尔键[] = {
                    "camera_available", "camera_granted", "camera_capture",
                    "activity_recognition",
                };
                for (size_t 键索引 = 0;
                     键索引 < sizeof(布尔键) / sizeof(布尔键[0]);
                     键索引++) {
                    yyjson_val *值 = yyjson_obj_get(根, 布尔键[键索引]);
                    if (yyjson_is_bool(值)) {
                        yyjson_mut_obj_add_bool(文档, 对象,
                                                布尔键[键索引],
                                                yyjson_get_bool(值));
                    }
                }
                yyjson_val *传感器数 = yyjson_obj_get(根, "sensor_count");
                if (yyjson_is_int(传感器数)) {
                    yyjson_mut_obj_add_int(文档, 对象, "sensor_count",
                                           yyjson_get_sint(传感器数));
                }
                成功 = true;
            } else if (yyjson_is_obj(根)) {
                yyjson_val *错误值 = yyjson_obj_get(根, "error");
                失败消息 = yyjson_is_str(错误值) ? yyjson_get_str(错误值)
                                                  : NULL;
            }
            yyjson_doc_free(文档响应);
        }
    }
    yyjson_mut_obj_add_bool(文档, 对象, "ok", 成功);
    if (!成功) {
        const char *消息 = 失败消息 ? 失败消息
                                    : (错误.消息[0] ? 错误.消息
                                                    : "app did not respond");
        添加安全文本(文档, 对象, "error", 消息);
        if (错误文本 && 错误容量) {
            复制字符串(错误文本, 消息, 错误容量);
        }
    }
    释放缓冲(&响应);
    return 对象;
}

static yyjson_mut_val *解析输入状态(访问状态 *状态, yyjson_mut_doc *文档)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    /* tools.device 的分发线程可能正被长工具占住；控制面只等 2 秒，
     * 拿不到就把输入状态标成不可用，不能让设置页一直排队。 */
    设置插件调用超时(2000);
    int 结果 = 调用输入(状态, "{\"op\":\"status\"}", &响应, &错误);
    设置插件调用超时(0);
    if (结果 == AG_OK && 响应.长度 > 0) {
        yyjson_doc *文档响应 = yyjson_read(响应.数据, 响应.长度, 0);
        if (文档响应) {
            yyjson_val *根 = yyjson_doc_get_root(文档响应);
            if (yyjson_is_obj(根)) {
                yyjson_val *可用 = yyjson_obj_get(根, "available");
                yyjson_val *后端 = yyjson_obj_get(根, "backend");
                yyjson_val *来源 = yyjson_obj_get(根, "source");
                yyjson_val *错误值 = yyjson_obj_get(根, "error");
                yyjson_mut_obj_add_bool(文档, 对象, "available",
                                        yyjson_get_bool(可用));
                if (yyjson_is_str(后端)) {
                    yyjson_mut_obj_add_strcpy(文档, 对象, "backend",
                                              yyjson_get_str(后端));
                }
                if (yyjson_is_str(来源)) {
                    yyjson_mut_obj_add_strcpy(文档, 对象, "source",
                                              yyjson_get_str(来源));
                }
                if (yyjson_is_str(错误值)) {
                    添加安全文本(文档, 对象, "error",
                                 yyjson_get_str(错误值));
                }
            }
            yyjson_doc_free(文档响应);
        }
    } else {
        yyjson_mut_obj_add_bool(文档, 对象, "available", false);
        添加安全文本(文档, 对象, "error",
                     错误.消息[0] ? 错误.消息 : "tools.device unavailable");
    }
    释放缓冲(&响应);
    return 对象;
}

static char *生成权限状态(访问状态 *状态, ag_error *错误)
{
    (void)错误;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_bool(文档, 根, "ok", true);
    yyjson_mut_obj_add_val(文档, 根, "device",
                           解析前端状态(状态, 文档, NULL, 0));

    yyjson_mut_val *root = yyjson_mut_obj(文档);
    bool 宿主root = geteuid() == 0;
    bool 有su = su可见();
    yyjson_mut_obj_add_bool(文档, root, "available", 宿主root);
    yyjson_mut_obj_add_bool(文档, root, "host_root", 宿主root);
    yyjson_mut_obj_add_bool(文档, root, "su_visible", 有su);
    if (!宿主root) {
        yyjson_mut_obj_add_str(文档, root, "reason",
                               有su ? "su is visible but the host process is not root; grant root in KernelSU/Magisk"
                                    : "su is not visible to the host process; grant root or use ADB");
    }
    yyjson_mut_obj_add_val(文档, 根, "root", root);

    yyjson_mut_obj_add_val(文档, 根, "input",
                           解析输入状态(状态, 文档));

    ag_buf 后台响应;
    初始化缓冲(&后台响应);
    ag_error 后台错误;
    清空错误(&后台错误);
    int 后台结果 = 调用后台(状态, "{\"op\":\"status\"}", &后台响应,
                             &后台错误);
    yyjson_mut_val *后台 = yyjson_mut_obj(文档);
    if (后台结果 == AG_OK && 后台响应.长度 > 0) {
        yyjson_doc *后台文档 = yyjson_read(后台响应.数据, 后台响应.长度, 0);
        if (后台文档) {
            yyjson_val *后台根 = yyjson_doc_get_root(后台文档);
            if (yyjson_is_obj(后台根)) {
                const char *键[] = {"mode", "active", "service",
                                    "enabled", "initialized", "notification",
                                    "ready", "root_ok", "battery_optimized",
                                    "error"};
                for (size_t 索引 = 0;
                     索引 < sizeof(键) / sizeof(键[0]); 索引++) {
                    yyjson_val *值 = yyjson_obj_get(后台根, 键[索引]);
                    if (yyjson_is_bool(值)) {
                        yyjson_mut_obj_add_bool(文档, 后台, 键[索引],
                                                yyjson_get_bool(值));
                    } else if (yyjson_is_str(值)) {
                        if (strcmp(键[索引], "error") == 0) {
                            添加安全文本(文档, 后台, 键[索引],
                                         yyjson_get_str(值));
                        } else {
                            yyjson_mut_obj_add_strcpy(文档, 后台, 键[索引],
                                                      yyjson_get_str(值));
                        }
                    }
                }
            }
            yyjson_doc_free(后台文档);
        }
    } else {
        添加安全文本(文档, 后台, "error",
                     后台错误.消息[0] ? 后台错误.消息
                                     : "background frontend unavailable");
    }
    yyjson_mut_obj_add_val(文档, 根, "background", 后台);
    释放缓冲(&后台响应);

    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    return JSON;
}

/* ------------------------------------------------------------------------- */
/* 工具                                                                       */
/* ------------------------------------------------------------------------- */

static int 权限状态工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    (void)参数JSON;
    (void)执行;
    访问状态 *状态 = (访问状态 *)用户;
    char *JSON = 生成权限状态(状态, 错误);
    if (!JSON) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    输出->文本 = JSON;
    输出->是错误 = false;
    return AG_OK;
}

static int 权限请求工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    (void)执行;
    访问状态 *状态 = (访问状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    const char *能力 = 取字符串参数(文档, "capability", "");
    if (!*能力) {
        yyjson_doc_free(文档);
        return 工具错误(输出,
                       "device_permission_request requires capability: "
                       "accessibility, notifications, adb, background, or root");
    }
    yyjson_mut_doc *请求 = yyjson_mut_doc_new(NULL);
    if (!请求) {
        yyjson_doc_free(文档);
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(请求);
    yyjson_mut_doc_set_root(请求, 根);
    yyjson_mut_obj_add_str(请求, 根, "op", "permissions");
    yyjson_mut_obj_add_str(请求, 根, "action", "open_settings");
    yyjson_mut_obj_add_strcpy(请求, 根, "capability", 能力);
    size_t 长度 = 0;
    char *JSON请求 = yyjson_mut_write(请求, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(请求);
    yyjson_doc_free(文档);
    if (!JSON请求) {
        return AG_ERR_NOMEM;
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    int 结果码 = 调用前端(状态, JSON请求, &响应, 错误);
    free(JSON请求);
    if (结果码 != AG_OK) {
        释放缓冲(&响应);
        return 工具错误(输出, "open permission settings failed: %s",
                       错误 && 错误->消息[0] ? 错误->消息 : "frontend unavailable");
    }
    输出->文本 = 取出缓冲(&响应);
    输出->是错误 = false;
    return AG_OK;
}

static const ag_tool_spec 权限状态规格 = {
    .名称 = "device_permissions",
    .描述 =
        "Report device capability/permission status on this phone: accessibility "
        "service, notification-listener access, root/su visibility, ADB/raw-input "
        "backend, and background mode. Use it to explain what is missing before "
        "asking the user to grant access.",
    .参数JSON = "{\"type\":\"object\",\"properties\":{}}",
    .只读 = true,
    .需要授权 = false,
};

static const ag_tool_spec 权限请求规格 = {
    .名称 = "device_permission_request",
    .描述 =
        "Open the Android settings page for a missing device permission. "
        "capability must be one of accessibility, notifications, adb, "
        "background, device_control, or root. device_control opens this app's "
        "Device control settings where the switch and backend are. Root must "
        "be granted in the KernelSU/Magisk manager; this tool only opens "
        "settings for Android permissions.",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"capability\":{\"type\":\"string\",\"enum\":[\"accessibility\","
        "\"notifications\",\"adb\",\"background\",\"device_control\","
        "\"root\"]}"
        "},\"required\":[\"capability\"],\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
    .破坏性 = false,
};

/* ------------------------------------------------------------------------- */
/* 接口与生命周期                                                             */
/* ------------------------------------------------------------------------- */

static int 接口状态(void *用户, const char *请求JSON, ag_buf *响应,
                    ag_error *错误)
{
    (void)请求JSON;
    访问状态 *状态 = (访问状态 *)用户;
    char *JSON = 生成权限状态(状态, 错误);
    if (!JSON) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    缓冲追加字符串(响应, JSON);
    free(JSON);
    return AG_OK;
}

static int 接口请求(void *用户, const char *请求JSON, ag_buf *响应,
                    ag_error *错误)
{
    访问状态 *状态 = (访问状态 *)用户;
    if (!请求JSON || !*请求JSON) {
        设置错误(错误, AG_ERR_INVALID, "missing access request");
        return AG_ERR_INVALID;
    }
    return 调用前端(状态, 请求JSON, 响应, 错误);
}

static const ag_device_access_ops 访问操作 = {
    .状态 = 接口状态,
    .请求 = 接口请求,
};

static void 访问清理(void *用户)
{
    free(用户);
}

static int 访问插件应用(ag_context 上下文, const char *配置JSON,
                        ag_error *错误)
{
    (void)配置JSON;
    访问状态 *状态 = calloc(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    状态->上下文 = 上下文;
    int 结果码 = 添加上下文清理(上下文, 访问清理, 状态, 错误);
    if (结果码 != AG_OK) {
        free(状态);
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    结果码 = 添加上下文工具(域, &权限状态规格, 权限状态工具, 状态, 错误);
    if (结果码 == AG_OK) {
        结果码 = 添加上下文工具(域, &权限请求规格, 权限请求工具, 状态,
                                  错误);
    }
    释放代理域(域);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    状态->绑定.操作 = &访问操作;
    状态->绑定.状态 = 状态;
    结果码 = 添加上下文接口(上下文, "device.access", &状态->绑定, 错误);
    return 结果码;
}

const ag_plugin_v2 ag_plugin_access = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "device.access",
    .名称 = "Device access",
    .版本 = "1.0.0",
    .描述 = "Single source of device capability/permission status and the "
            "entry point for opening Android permission settings.",
    .依赖 = (const char *const[]){"agent.domain", NULL},
    .可选依赖 = (const char *const[]){"frontend.android", "tools.device", NULL},
    .应用 = 访问插件应用,
};
