/* frontend.android 的设备域：device.control / background.control 的 App
 * 回调，以及不占控制工作线程的设备工具 detached worker。 */
#include "frontend_internal.h"

#include "agent/tools.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int 设备控制请求(void *状态, const char *请求JSON, ag_buf *响应,
                         ag_error *错误)
{
    (void)状态;
    if (!响应) {
        设置错误(错误, AG_ERR_INVALID, "missing device response buffer");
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
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    bool 发送成功 = false;
    if (文档) {
        yyjson_mut_val *根 = yyjson_mut_obj(文档);
        yyjson_mut_doc_set_root(文档, 根);
        yyjson_mut_obj_add_str(文档, 根, "event", "device");
        yyjson_mut_obj_add_uint(文档, 根, "id", 标识);
        yyjson_mut_obj_add_str(文档, 根, "params",
                                请求JSON && *请求JSON ? 请求JSON : "{}");
        发送成功 = 发送文档(文档);
    }
    /* 设备感知轮询可以带 timeout_ms，避免 App 失联时把系统提示组装
     * 卡住完整的 120 秒。 */
    int64_t 超时毫秒 = 120000;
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
        设置错误(错误, AG_ERR_IO, "device control failed: %s",
                项->文本 && *项->文本 ? 项->文本
                                       : (完成 ? "empty response"
                                               : "app did not respond"));
    }
    注销等待(项);
    return 成功 ? AG_OK : AG_ERR_IO;
}

const ag_device_control_ops 设备控制操作 = {
    .请求 = 设备控制请求,
};

static int 后台控制请求(void *状态, const char *请求JSON, ag_buf *响应,
                         ag_error *错误)
{
    (void)状态;
    if (!响应) {
        设置错误(错误, AG_ERR_INVALID, "missing background response buffer");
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
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    bool 发送成功 = false;
    if (文档) {
        yyjson_mut_val *根 = yyjson_mut_obj(文档);
        yyjson_mut_doc_set_root(文档, 根);
        yyjson_mut_obj_add_str(文档, 根, "event", "background");
        yyjson_mut_obj_add_uint(文档, 根, "id", 标识);
        yyjson_mut_obj_add_str(文档, 根, "params",
                                请求JSON && *请求JSON ? 请求JSON : "{}");
        发送成功 = 发送文档(文档);
    }
    struct timespec 截止;
    clock_gettime(CLOCK_REALTIME, &截止);
    截止.tv_sec += 15;
    bool 完成 = 发送成功 && 等待回复(项, &截止);
    bool 成功 = 完成 && 项->成功 && 项->文本 && *项->文本;
    if (成功) {
        缓冲追加字符串(响应, 项->文本);
    } else {
        设置错误(错误, AG_ERR_IO, "background control failed: %s",
                项->文本 && *项->文本 ? 项->文本
                                       : (完成 ? "empty response"
                                               : "app did not respond"));
    }
    注销等待(项);
    return 成功 ? AG_OK : AG_ERR_IO;
}

const ag_background_control_ops 后台控制操作 = {
    .请求 = 后台控制请求,
};


void 处理设备工具(uint64_t 标识, yyjson_val *参数)
{
    const char *工具 = 取字符串(参数, "tool");
    const char *参数JSON = 取字符串(参数, "args");
    if (!工具 || !*工具) {
        回复错误(标识, "missing tool");
        return;
    }
    ag_tool_output 输出;
    memset(&输出, 0, sizeof(输出));
    ag_error 错误;
    清空错误(&错误);
    ag_tool_exec 执行 = {
        .配置 = 取代理配置(前端.上下文),
        .插件上下文 = 前端.上下文,
    };
    int 结果码 = 调用工具(前端.域, 工具,
                          参数JSON && *参数JSON ? 参数JSON : "{}",
                          &执行, &输出, &错误);
    if (结果码 != AG_OK) {
        fprintf(stderr, "frontend: device tool %s failed %d: %s\n",
                工具, 结果码, 错误.消息[0] ? 错误.消息 : "-");
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        释放工具输出(&输出);
        回复错误(标识, "out of memory");
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_int(文档, 根, "status", 结果码);
    yyjson_mut_obj_add_strcpy(文档, 根, "text",
                              输出.文本 ? 输出.文本 : "");
    yyjson_mut_obj_add_bool(文档, 根, "is_error",
                            输出.是错误 || 结果码 != AG_OK);
    yyjson_mut_obj_add_strcpy(文档, 根, "error", 错误.消息);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    释放工具输出(&输出);
    if (JSON) {
        回复字符串(标识, JSON);
        free(JSON);
    } else {
        回复错误(标识, "out of memory");
    }
}

/* 设备工具可能跑 ADB 探测/助手部署几十秒；不能占住唯一的控制工作
 * 线程，否则设置页、会话列表和历史查询会排队到 Android 输入超时。 */
void *设备工具线程(void *用户)
{
    char *文本 = (char *)用户;
    if (!文本) {
        return NULL;
    }
    yyjson_doc *文档 = yyjson_read(文本, strlen(文本), 0);
    free(文本);
    if (!文档) {
        return NULL;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    uint64_t 标识 = yyjson_get_uint(yyjson_obj_get(根, "id"));
    yyjson_val *参数 = yyjson_obj_get(根, "params");
    pthread_mutex_lock(&前端.设备工具锁);
    if (前端.设备工具关闭) {
        pthread_mutex_unlock(&前端.设备工具锁);
        yyjson_doc_free(文档);
        return NULL;
    }
    前端.设备工具活跃++;
    pthread_mutex_unlock(&前端.设备工具锁);
    处理设备工具(标识, 参数);
    pthread_mutex_lock(&前端.设备工具锁);
    if (前端.设备工具活跃 > 0) {
        前端.设备工具活跃--;
    }
    pthread_cond_broadcast(&前端.设备工具条件);
    pthread_mutex_unlock(&前端.设备工具锁);
    yyjson_doc_free(文档);
    return NULL;
}

