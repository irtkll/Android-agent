/* 设备感知插件：把手机上的人类活动变成模型可读的上下文。
 *
 * Android App 进程负责采集（无障碍事件、root getevent 原始输入、
 * NotificationListener、屏幕状态），本插件通过 frontend.android 的
 * device.control 接口轮询事件，维护一个有界活动日志，并暴露：
 *
 *   - device_activity 工具：按序号/类型读取最近活动，可等待下一次变化；
 *   - 动态系统提示段：每个回合自动带上当前前台应用、最近触摸/按键/
 *     通知/屏幕变化，让模型不必显式调用工具也能知道用户在做什么。
 *
 * 采集不到的平台（例如桌面宿主没有 frontend.android）保持静默，工具会
 * 返回明确的不可用说明。 */
#include "agent/agent.h"
#include "agent/device_access.h"
#include "agent/device_control.h"
#include "agent/device_input.h"
#include "agent/domain.h"
#include "agent/host_api.h"
#include "agent/kernel.h"
#include "agent/perception_media.h"
#include "agent/prompt.h"
#include "agent/tools.h"

#include "domain.h"
#include "tool_common.h"
#include "yyjson.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define 感知默认事件上限 2000
#define 感知最大事件上限 4000
#define 感知工具事件上限 300
#define 感知工具字节上限 (96u * 1024u)
#define 感知提示默认字符 12000
#define 感知提示最大字符 24000
#define 感知提示默认保留步数 2
#define 感知提示最大保留步数 10
#define 感知等待上限毫秒 120000
/* 提示窗口只约束“多久以前的事件还值得重复展示”，不是采集窗口。ADB
 * RecentQueue 的输入事件最多 120 秒，模型回合之间也常有几十秒间隔；窗口
 * 太短会让用户刚做过的触摸在模型看到提示前就被丢掉。 */
#define 感知提示窗口毫秒 (10 * 60 * 1000LL)

typedef struct 感知事件 {
    uint64_t 序号;
    int64_t 时间毫秒;
    char *类型;
    char *应用;
    char *标签;
    char *文本;
    /* 第一次被写进系统提示的请求序号；0 表示尚未展示。 */
    int 首次提示步;
} 感知事件;

typedef struct 感知状态 {
    pthread_mutex_t 锁;
    pthread_mutex_t 刷新锁;
    bool 刷新中;
    bool 已配置;
    size_t 引用;
    ag_context 上下文;

    int 最大事件;
    int 提示最大字符;
    int 提示步;
    int 提示保留步数;
    bool 启用;
    bool 提示启用;
    bool 根输入;

    uint64_t 最后序号;
    uint64_t 总事件;
    感知事件 *事件;
    size_t 事件数量;

    bool 已连接;
    bool 有状态;
    int64_t 最后同步毫秒;
    int64_t 下次重试毫秒;
    int64_t 最后输入时间毫秒;
    int64_t 下次输入拉取毫秒;
    int64_t 下次权限刷新毫秒;
    int64_t 最近事件毫秒;
    int64_t 最后触摸毫秒;
    int64_t 最后按键毫秒;
    int64_t 最后鼠标毫秒;
    char 前台应用[160];
    char 前台标签[96];
    char 前台窗口[256];
    bool 屏幕亮;
    bool 无障碍可用;
    bool 通知可用;
    bool 原始输入可用;
    bool 界面采集启用;
    bool 文本采集启用;
    char 上次输入框文本[2048];
    int64_t 下次输入框拉取毫秒;
    bool 视觉采集启用;
    bool 听觉采集启用;
    bool 麦克风听觉启用;
    bool 系统听觉启用;
    double 声音级别;
    int64_t 最后声音毫秒;
    int64_t 最后麦克风声音毫秒;
    int64_t 最后系统声音毫秒;
    uint64_t 声音事件数;
    char 上次视觉哈希[65];
    int64_t 下次视觉检查毫秒;
    uint64_t 视觉变化次数;
    int64_t 最近视觉变化毫秒;
    char 原始输入错误[256];
    char 最后错误[256];
    bool 运动采集启用;
    bool 环境采集启用;
    char 运动摘要[320];
    char 环境摘要[320];
    char 输入摘要[640];
    char 传感器清单[512];
    size_t 输入设备数量;
    long long 步数;
    bool 步数可用;
    long long 步数基线;
    bool 步数基线有效;
    ag_perception_media_binding 媒体绑定;
} 感知状态;

static const char *const 感知依赖[] = {
    "agent.domain",
    NULL,
};

static const char *const 感知可选依赖[] = {
    "frontend.android",
    "tools.device",
    NULL,
};

/* ------------------------------------------------------------------------- */
/* 状态与事件                                                                 */
/* ------------------------------------------------------------------------- */

static bool 刷新事件(感知状态 *状态, ag_error *错误);

static void 释放事件字段(感知事件 *事件)
{
    if (!事件) {
        return;
    }
    free(事件->类型);
    free(事件->应用);
    free(事件->标签);
    free(事件->文本);
    memset(事件, 0, sizeof(*事件));
}

static void 销毁感知状态(感知状态 *状态)
{
    if (!状态) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 状态->事件数量; 索引++) {
        释放事件字段(&状态->事件[索引]);
    }
    free(状态->事件);
    pthread_mutex_destroy(&状态->刷新锁);
    pthread_mutex_destroy(&状态->锁);
    free(状态);
}

static void 感知状态_引用(感知状态 *状态)
{
    if (!状态) {
        return;
    }
    pthread_mutex_lock(&状态->锁);
    状态->引用++;
    pthread_mutex_unlock(&状态->锁);
}

static void 感知状态_释放(感知状态 *状态)
{
    if (!状态) {
        return;
    }
    pthread_mutex_lock(&状态->锁);
    if (状态->引用 > 0) {
        状态->引用--;
    }
    bool 释放 = 状态->引用 == 0;
    pthread_mutex_unlock(&状态->锁);
    if (释放) {
        销毁感知状态(状态);
    }
}

static void 感知状态_释放回调(void *用户)
{
    感知状态_释放((感知状态 *)用户);
}

static char *复制有界文本(const char *文本, size_t 上限)
{
    if (!文本) {
        return 复制文本("");
    }
    size_t 长度 = strlen(文本);
    if (长度 > 上限) {
        长度 = 上限;
        /* 不切断 UTF-8 序列。 */
        while (长度 > 0 &&
               ((unsigned char)文本[长度] & 0xC0) == 0x80) {
            长度--;
        }
    }
    char *结果 = malloc(长度 + 1);
    if (!结果) {
        return NULL;
    }
    memcpy(结果, 文本, 长度);
    结果[长度] = '\0';
    return 结果;
}

static void 复制UTF8有界(char *目标, size_t 容量, const char *源)
{
    if (!目标 || 容量 == 0) {
        return;
    }
    if (!源) {
        目标[0] = '\0';
        return;
    }
    size_t 长度 = strlen(源);
    if (长度 >= 容量) {
        长度 = 容量 - 1;
        while (长度 > 0 &&
               ((unsigned char)源[长度] & 0xC0) == 0x80) {
            长度--;
        }
    }
    memcpy(目标, 源, 长度);
    目标[长度] = '\0';
}

static const char *JSON字符串(yyjson_val *对象, const char *键)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    return yyjson_is_str(值) ? yyjson_get_str(值) : NULL;
}

static bool JSON实数(yyjson_val *对象, const char *键, double *输出)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    if (yyjson_is_real(值)) {
        *输出 = yyjson_get_real(值);
        return true;
    }
    if (yyjson_is_int(值)) {
        *输出 = (double)yyjson_get_sint(值);
        return true;
    }
    if (yyjson_is_uint(值)) {
        *输出 = (double)yyjson_get_uint(值);
        return true;
    }
    return false;
}

static bool JSON整数(yyjson_val *对象, const char *键, long long *输出)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    if (yyjson_is_int(值)) {
        *输出 = (long long)yyjson_get_sint(值);
        return true;
    }
    if (yyjson_is_uint(值)) {
        *输出 = (long long)yyjson_get_uint(值);
        return true;
    }
    return false;
}

static void 摘要追加(ag_buf *缓冲, const char *文本)
{
    if (!文本 || !*文本) {
        return;
    }
    if (缓冲->长度 > 0) {
        缓冲追加字符串(缓冲, "; ");
    }
    缓冲追加字符串(缓冲, 文本);
}

static void 清洗事件文本(char *文本)
{
    if (!文本) {
        return;
    }
    for (char *游标 = 文本; *游标; 游标++) {
        if (*游标 == '\n' || *游标 == '\r' || *游标 == '\t') {
            *游标 = ' ';
        }
    }
}

static void 追加事件(感知状态 *状态, yyjson_val *根)
{
    if (!状态 || !状态->事件 || 状态->最大事件 <= 0 ||
        !yyjson_is_obj(根)) {
        return;
    }
    uint64_t 序号 = 0;
    yyjson_val *序号值 = yyjson_obj_get(根, "seq");
    if (yyjson_is_uint(序号值)) {
        序号 = yyjson_get_uint(序号值);
    } else if (yyjson_is_int(序号值) && yyjson_get_sint(序号值) > 0) {
        序号 = (uint64_t)yyjson_get_sint(序号值);
    }
    if (序号 == 0 || 序号 <= 状态->最后序号) {
        return;
    }
    const char *类型 = yyjson_get_str(yyjson_obj_get(根, "kind"));
    const char *应用 = yyjson_get_str(yyjson_obj_get(根, "app"));
    const char *标签 = yyjson_get_str(yyjson_obj_get(根, "label"));
    const char *文本 = yyjson_get_str(yyjson_obj_get(根, "text"));
    int64_t 时间 = 当前毫秒();
    yyjson_val *时间值 = yyjson_obj_get(根, "t");
    if (yyjson_is_int(时间值)) {
        时间 = yyjson_get_sint(时间值);
    } else if (yyjson_is_uint(时间值)) {
        时间 = (int64_t)yyjson_get_uint(时间值);
    }
    if (!类型 || !*类型) {
        return;
    }
    if (状态->事件数量 >= (size_t)状态->最大事件) {
        size_t 移除 = 状态->事件数量 - (size_t)状态->最大事件 + 1;
        for (size_t 索引 = 0; 索引 < 移除; 索引++) {
            释放事件字段(&状态->事件[索引]);
        }
        memmove(状态->事件, 状态->事件 + 移除,
                (状态->事件数量 - 移除) * sizeof(*状态->事件));
        状态->事件数量 -= 移除;
    }
    感知事件 事件 = {
        .序号 = 序号,
        .时间毫秒 = 时间,
        .类型 = 复制有界文本(类型, 32),
        .应用 = 复制有界文本(应用, 160),
        .标签 = 复制有界文本(标签, 96),
        .文本 = 复制有界文本(文本, 240),
    };
    if (!事件.类型 || !事件.应用 || !事件.标签 || !事件.文本) {
        释放事件字段(&事件);
        return;
    }
    清洗事件文本(事件.类型);
    清洗事件文本(事件.应用);
    清洗事件文本(事件.标签);
    清洗事件文本(事件.文本);
    状态->事件[状态->事件数量++] = 事件;
    状态->最后序号 = 序号;
    状态->总事件++;
    bool 是人类输入 = strcmp(事件.类型, "touch") == 0 ||
                      strcmp(事件.类型, "key") == 0 ||
                      strcmp(事件.类型, "mouse") == 0 ||
                      strcmp(事件.类型, "type") == 0;
    if (是人类输入) {
        状态->最近事件毫秒 = 时间 > 状态->最近事件毫秒
                                 ? 时间 : 状态->最近事件毫秒;
    }
    if (strcmp(事件.类型, "touch") == 0) {
        状态->最后触摸毫秒 = 时间;
    } else if (strcmp(事件.类型, "key") == 0 ||
               strcmp(事件.类型, "type") == 0) {
        状态->最后按键毫秒 = 时间;
    } else if (strcmp(事件.类型, "mouse") == 0) {
        状态->最后鼠标毫秒 = 时间;
    } else if (strcmp(事件.类型, "sound") == 0 && 事件.文本) {
        if (strstr(事件.文本, "source=system")) {
            状态->最后系统声音毫秒 = 时间;
        } else {
            状态->最后麦克风声音毫秒 = 时间;
        }
    }
}

static void 构建运动摘要(感知状态 *状态, yyjson_val *传感器)
{
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    const char *运动 = JSON字符串(传感器, "motion");
    const char *姿态 = JSON字符串(传感器, "posture");
    const char *朝向 = JSON字符串(传感器, "orientation");
    double 数值;
    if (运动 && *运动 && strcmp(运动, "unknown") != 0) {
        摘要追加(&缓冲, 运动);
    }
    if (姿态 && *姿态 && strcmp(姿态, "unknown") != 0) {
        摘要追加(&缓冲, 姿态);
    }
    if (朝向 && *朝向 && strcmp(朝向, "unknown") != 0) {
        摘要追加(&缓冲, 朝向);
    }
    if (JSON实数(传感器, "tilt_deg", &数值)) {
        char 项[64];
        snprintf(项, sizeof(项), "tilt=%.0fdeg", 数值);
        摘要追加(&缓冲, 项);
    }
    if (JSON实数(传感器, "accel_g", &数值)) {
        char 项[64];
        snprintf(项, sizeof(项), "accel=%.2fg", 数值);
        摘要追加(&缓冲, 项);
    }
    if (JSON实数(传感器, "gyro_dps", &数值)) {
        char 项[64];
        snprintf(项, sizeof(项), "gyro=%.1fdps", 数值);
        摘要追加(&缓冲, 项);
    }
    if (JSON实数(传感器, "heading_deg", &数值)) {
        char 项[64];
        snprintf(项, sizeof(项), "heading=%.0fdeg", 数值);
        摘要追加(&缓冲, 项);
    }
    复制UTF8有界(状态->运动摘要, sizeof(状态->运动摘要),
                 缓冲.数据 ? 缓冲.数据 : "");
    释放缓冲(&缓冲);
}

static void 构建环境摘要(感知状态 *状态, yyjson_val *传感器)
{
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    double 数值;
    long long 整数;
    if (JSON实数(传感器, "light_lux", &数值)) {
        char 项[64];
        snprintf(项, sizeof(项), "light=%.0flx", 数值);
        摘要追加(&缓冲, 项);
    }
    const char *距离 = JSON字符串(传感器, "proximity");
    if (距离 && *距离) {
        char 项[80];
        if (JSON实数(传感器, "proximity_cm", &数值)) {
            snprintf(项, sizeof(项), "proximity=%s(%.0fcm)", 距离, 数值);
        } else {
            snprintf(项, sizeof(项), "proximity=%s", 距离);
        }
        摘要追加(&缓冲, 项);
    }
    if (JSON实数(传感器, "pressure_hpa", &数值)) {
        char 项[64];
        snprintf(项, sizeof(项), "pressure=%.1fhPa", 数值);
        摘要追加(&缓冲, 项);
    }
    if (JSON实数(传感器, "ambient_c", &数值)) {
        char 项[64];
        snprintf(项, sizeof(项), "temperature=%.1fC", 数值);
        摘要追加(&缓冲, 项);
    }
    if (JSON实数(传感器, "humidity_pct", &数值)) {
        char 项[64];
        snprintf(项, sizeof(项), "humidity=%.0f%%", 数值);
        摘要追加(&缓冲, 项);
    }
    if (JSON整数(传感器, "heart_bpm", &整数) && 整数 > 0) {
        char 项[64];
        snprintf(项, sizeof(项), "heart=%lldbpm", 整数);
        摘要追加(&缓冲, 项);
    }
    复制UTF8有界(状态->环境摘要, sizeof(状态->环境摘要),
                 缓冲.数据 ? 缓冲.数据 : "");
    释放缓冲(&缓冲);
}

static void 构建输入摘要(感知状态 *状态, yyjson_val *输入)
{
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    size_t 数量 = yyjson_is_arr(输入) ? yyjson_arr_size(输入) : 0;
    状态->输入设备数量 = 数量;
    size_t 已列 = 0;
    for (size_t 索引 = 0; 索引 < 数量 && 已列 < 8; 索引++) {
        yyjson_val *项 = yyjson_arr_get(输入, 索引);
        const char *名称 = JSON字符串(项, "name");
        const char *类型 = JSON字符串(项, "kind");
        if (!名称 || !*名称) {
            continue;
        }
        yyjson_val *虚拟 = yyjson_obj_get(项, "virtual");
        char 段[240];
        snprintf(段, sizeof(段), "%s \"%s\"%s",
                 类型 && *类型 ? 类型 : "device", 名称,
                 yyjson_is_bool(虚拟) && yyjson_get_bool(虚拟)
                         ? " (virtual)" : "");
        if (缓冲.长度 > 0) {
            缓冲追加字符串(&缓冲, "; ");
        }
        缓冲追加字符串(&缓冲, 段);
        已列++;
        if (缓冲.长度 > 560) {
            break;
        }
    }
    if (已列 < 数量) {
        缓冲追加格式(&缓冲, "; +%zu more", 数量 - 已列);
    }
    复制UTF8有界(状态->输入摘要, sizeof(状态->输入摘要),
                 缓冲.数据 ? 缓冲.数据 : "");
    释放缓冲(&缓冲);
}

static void 构建传感器清单(感知状态 *状态, yyjson_val *数组)
{
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    if (yyjson_is_arr(数组)) {
        size_t 数量 = yyjson_arr_size(数组);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_val *值 = yyjson_arr_get(数组, 索引);
            if (!yyjson_is_str(值) || !*yyjson_get_str(值)) {
                continue;
            }
            if (缓冲.长度 > 0) {
                缓冲追加字符串(&缓冲, ", ");
            }
            缓冲追加字符串(&缓冲, yyjson_get_str(值));
            if (缓冲.长度 > 420) {
                break;
            }
        }
    }
    复制UTF8有界(状态->传感器清单, sizeof(状态->传感器清单),
                 缓冲.数据 ? 缓冲.数据 : "");
    释放缓冲(&缓冲);
}

static long long 取步数增量(感知状态 *状态, bool 更新)
{
    if (!状态 || !状态->步数可用) {
        return -1;
    }
    long long 增量 = -1;
    if (状态->步数基线有效 && 状态->步数 >= 状态->步数基线) {
        增量 = 状态->步数 - 状态->步数基线;
    }
    if (更新) {
        状态->步数基线 = 状态->步数;
        状态->步数基线有效 = true;
    }
    return 增量;
}

static void 应用状态对象(感知状态 *状态, yyjson_val *状态值)
{
    if (!状态 || !yyjson_is_obj(状态值)) {
        return;
    }
    状态->有状态 = true;
    yyjson_val *前台 = yyjson_obj_get(状态值, "foreground");
    yyjson_val *标签 = yyjson_obj_get(状态值, "foreground_label");
    yyjson_val *窗口 = yyjson_obj_get(状态值, "window");
    yyjson_val *屏幕 = yyjson_obj_get(状态值, "screen_on");
    yyjson_val *无障碍 = yyjson_obj_get(状态值, "accessibility");
    yyjson_val *通知 = yyjson_obj_get(状态值, "notifications");
    yyjson_val *原始 = yyjson_obj_get(状态值, "raw_input");
    yyjson_val *原始错误 = yyjson_obj_get(状态值, "raw_input_error");
    if (yyjson_is_str(前台)) {
        复制字符串(状态->前台应用, yyjson_get_str(前台),
                    sizeof(状态->前台应用));
    }
    if (yyjson_is_str(标签)) {
        复制字符串(状态->前台标签, yyjson_get_str(标签),
                    sizeof(状态->前台标签));
    }
    if (yyjson_is_str(窗口)) {
        复制字符串(状态->前台窗口, yyjson_get_str(窗口),
                    sizeof(状态->前台窗口));
    }
    if (yyjson_is_bool(屏幕)) {
        状态->屏幕亮 = yyjson_get_bool(屏幕);
    }
    if (yyjson_is_bool(无障碍)) {
        状态->无障碍可用 = yyjson_get_bool(无障碍);
    }
    if (yyjson_is_bool(通知)) {
        状态->通知可用 = yyjson_get_bool(通知);
    }
    if (yyjson_is_bool(原始)) {
        状态->原始输入可用 = yyjson_get_bool(原始);
    }
    if (yyjson_is_str(原始错误)) {
        复制字符串(状态->原始输入错误, yyjson_get_str(原始错误),
                    sizeof(状态->原始输入错误));
    }
    yyjson_val *界面采集 = yyjson_obj_get(状态值, "capture_interface");
    if (yyjson_is_bool(界面采集)) {
        状态->界面采集启用 = yyjson_get_bool(界面采集);
    }
    yyjson_val *文本采集 = yyjson_obj_get(状态值, "capture_text");
    if (yyjson_is_bool(文本采集)) {
        状态->文本采集启用 = yyjson_get_bool(文本采集);
    }
    yyjson_val *视觉采集 = yyjson_obj_get(状态值, "capture_visual");
    if (yyjson_is_bool(视觉采集)) {
        状态->视觉采集启用 = yyjson_get_bool(视觉采集);
    }
    yyjson_val *听觉采集 = yyjson_obj_get(状态值, "capture_audio");
    if (yyjson_is_bool(听觉采集)) {
        状态->麦克风听觉启用 = yyjson_get_bool(听觉采集);
    }
    yyjson_val *系统听觉 = yyjson_obj_get(状态值, "capture_audio_system");
    if (yyjson_is_bool(系统听觉)) {
        状态->系统听觉启用 = yyjson_get_bool(系统听觉);
    }
    状态->听觉采集启用 = 状态->麦克风听觉启用 || 状态->系统听觉启用;
    yyjson_val *声音级别 = yyjson_obj_get(状态值, "sound_level");
    if (yyjson_is_real(声音级别)) {
        状态->声音级别 = yyjson_get_real(声音级别);
    } else if (yyjson_is_int(声音级别)) {
        状态->声音级别 = (double)yyjson_get_sint(声音级别);
    }
    yyjson_val *最后声音 = yyjson_obj_get(状态值, "last_sound_ms");
    if (yyjson_is_int(最后声音)) {
        状态->最后声音毫秒 = yyjson_get_sint(最后声音);
    }
    yyjson_val *声音数量 = yyjson_obj_get(状态值, "sound_events");
    if (yyjson_is_int(声音数量) && yyjson_get_sint(声音数量) > 0) {
        状态->声音事件数 = (uint64_t)yyjson_get_sint(声音数量);
    }
    yyjson_val *触摸 = yyjson_obj_get(状态值, "last_touch_ms");
    yyjson_val *按键 = yyjson_obj_get(状态值, "last_key_ms");
    yyjson_val *鼠标 = yyjson_obj_get(状态值, "last_mouse_ms");
    yyjson_val *最近 = yyjson_obj_get(状态值, "last_activity_ms");
    if (yyjson_is_int(触摸)) {
        状态->最后触摸毫秒 = yyjson_get_sint(触摸);
    }
    if (yyjson_is_int(按键)) {
        状态->最后按键毫秒 = yyjson_get_sint(按键);
    }
    if (yyjson_is_int(鼠标)) {
        状态->最后鼠标毫秒 = yyjson_get_sint(鼠标);
    }
    if (yyjson_is_int(最近) && yyjson_get_sint(最近) >
                               状态->最近事件毫秒) {
        状态->最近事件毫秒 = yyjson_get_sint(最近);
    }
    yyjson_val *运动采集 = yyjson_obj_get(状态值, "capture_motion");
    if (yyjson_is_bool(运动采集)) {
        状态->运动采集启用 = yyjson_get_bool(运动采集);
    }
    yyjson_val *环境采集 = yyjson_obj_get(状态值, "capture_environment");
    if (yyjson_is_bool(环境采集)) {
        状态->环境采集启用 = yyjson_get_bool(环境采集);
    }
    yyjson_val *传感器 = yyjson_obj_get(状态值, "sensors");
    if (yyjson_is_obj(传感器)) {
        yyjson_val *值 = yyjson_obj_get(传感器, "motion_enabled");
        if (yyjson_is_bool(值)) {
            状态->运动采集启用 = yyjson_get_bool(值);
        }
        值 = yyjson_obj_get(传感器, "environment_enabled");
        if (yyjson_is_bool(值)) {
            状态->环境采集启用 = yyjson_get_bool(值);
        }
        if (状态->运动采集启用) {
            构建运动摘要(状态, 传感器);
        } else {
            状态->运动摘要[0] = '\0';
        }
        if (状态->环境采集启用) {
            构建环境摘要(状态, 传感器);
        } else {
            状态->环境摘要[0] = '\0';
        }
        long long 步数 = 0;
        状态->步数可用 = JSON整数(传感器, "steps_total", &步数);
        if (状态->步数可用) {
            状态->步数 = 步数;
        }
        值 = yyjson_obj_get(传感器, "steps_available");
        if (yyjson_is_bool(值) && !yyjson_get_bool(值)) {
            状态->步数可用 = false;
        }
        构建传感器清单(状态, yyjson_obj_get(传感器, "sensors"));
    } else {
        状态->运动摘要[0] = '\0';
        状态->环境摘要[0] = '\0';
        状态->传感器清单[0] = '\0';
        状态->步数可用 = false;
    }
    yyjson_val *输入 = yyjson_obj_get(状态值, "inputs");
    if (yyjson_is_arr(输入)) {
        构建输入摘要(状态, 输入);
    } else {
        状态->输入摘要[0] = '\0';
        状态->输入设备数量 = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* 平台轮询                                                                   */
/* ------------------------------------------------------------------------- */

typedef struct 控制调用参数 {
    const char *请求;
    ag_buf *响应;
} 控制调用参数;

static int 设备控制回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_device_control_binding *绑定 =
        (const ag_device_control_binding *)接口;
    控制调用参数 *参数 = (控制调用参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->请求 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "device.control interface is unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->请求(绑定->状态, 参数->请求, 参数->响应, 错误);
}

static int 调用设备控制(感知状态 *状态, const char *请求, ag_buf *响应,
                        ag_error *错误)
{
    if (!状态 || !状态->上下文) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "sense plugin has no context");
        return AG_ERR_UNSUPPORTED;
    }
    控制调用参数 参数 = {.请求 = 请求, .响应 = 响应};
    return 调用插件接口(状态->上下文, "frontend.android",
                         "device.control", 设备控制回调, &参数, 错误);
}

static int 设备输入回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_device_input_binding *绑定 =
        (const ag_device_input_binding *)接口;
    控制调用参数 *参数 = (控制调用参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->请求 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "device.input interface is unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->请求(绑定->状态, 参数->请求, 参数->响应, 错误);
}

static int 调用设备输入(感知状态 *状态, const char *请求, ag_buf *响应,
                        ag_error *错误)
{
    if (!状态 || !状态->上下文) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "sense plugin has no context");
        return AG_ERR_UNSUPPORTED;
    }
    控制调用参数 参数 = {.请求 = 请求, .响应 = 响应};
    return 调用插件接口(状态->上下文, "tools.device", "device.input",
                        设备输入回调, &参数, 错误);
}

/* 把 since_ms 之后的声音段导出成 WAV，作为自动媒体返回给 Agent 循环。
 * 只在 Agent 发起新模型请求时调用；模型主动调用 device_audio 用于回忆
 * 更早的区间。 */
static int 取感知媒体(void *用户, const char *请求JSON, ag_buf *响应,
                      ag_error *错误)
{
    感知状态 *状态 = (感知状态 *)用户;
    if (!状态 || !响应) {
        设置错误(错误, AG_ERR_INVALID, "invalid perception media request");
        return AG_ERR_INVALID;
    }
    yyjson_doc *请求文档 = yyjson_read(请求JSON ? 请求JSON : "{}",
                                     请求JSON ? strlen(请求JSON) : 2, 0);
    if (!请求文档) {
        设置错误(错误, AG_ERR_INVALID, "invalid perception media JSON");
        return AG_ERR_INVALID;
    }
    yyjson_val *请求根 = yyjson_doc_get_root(请求文档);
    const char *操作 = yyjson_get_str(yyjson_obj_get(请求根, "op"));
    int64_t since = 0;
    yyjson_val *since值 = yyjson_obj_get(请求根, "since_ms");
    if (yyjson_is_int(since值)) {
        since = yyjson_get_sint(since值);
    } else if (yyjson_is_uint(since值)) {
        since = (int64_t)yyjson_get_uint(since值);
    }
    yyjson_doc_free(请求文档);
    if (!操作 || strcmp(操作, "take_audio") != 0) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "unsupported perception media operation");
        return AG_ERR_UNSUPPORTED;
    }

    ag_error 刷新错误;
    清空错误(&刷新错误);
    /* 动态提示段通常刚在同一个请求前刷新过；250ms 内复用结果，避免一次
     * 模型请求对 App 做两遍轮询。提示关闭时才由这里负责刷新。 */
    int64_t 刷新时刻 = 当前毫秒();
    pthread_mutex_lock(&状态->锁);
    bool 需要刷新 = 状态->最后同步毫秒 <= 0 ||
                    刷新时刻 - 状态->最后同步毫秒 > 250;
    pthread_mutex_unlock(&状态->锁);
    if (需要刷新) {
        (void)刷新事件(状态, &刷新错误);
    }
    int64_t 现在 = 当前毫秒();
    if (since <= 0) {
        since = 现在 - 10000;
    }
    /* AudioSense 只保留最近 120 秒；比这更早的区间已经无法导出。 */
    if (since < 现在 - 120000) {
        since = 现在 - 120000;
    }
    bool 麦克风 = false;
    bool 系统 = false;
    bool 有麦克风 = false;
    bool 有系统 = false;
    pthread_mutex_lock(&状态->锁);
    麦克风 = 状态->麦克风听觉启用;
    系统 = 状态->系统听觉启用;
    有麦克风 = 状态->最后麦克风声音毫秒 >= since;
    有系统 = 状态->最后系统声音毫秒 >= since;
    /* 旧版本/刚启动的状态可能只有聚合时间；此时两个来源都问一次，由
     * 平台侧判断是否有新片段。 */
    if (!有麦克风 && !有系统 && 状态->最后声音毫秒 >= since) {
        有麦克风 = 麦克风;
        有系统 = 系统;
    }
    pthread_mutex_unlock(&状态->锁);

    yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
    if (!回包) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *回根 = yyjson_mut_obj(回包);
    yyjson_mut_doc_set_root(回包, 回根);
    yyjson_mut_obj_add_bool(回包, 回根, "ok", true);
    yyjson_mut_val *片段 = yyjson_mut_arr(回包);
    yyjson_mut_obj_add_val(回包, 回根, "clips", 片段);

    static const char *const 来源名[2] = {"mic", "system"};
    bool 来源启用[2] = {麦克风 && 有麦克风, 系统 && 有系统};
    for (size_t 索引 = 0; 索引 < 2; 索引++) {
        if (!来源启用[索引]) {
            continue;
        }
        yyjson_mut_doc *调用 = yyjson_mut_doc_new(NULL);
        if (!调用) {
            continue;
        }
        yyjson_mut_val *调用根 = yyjson_mut_obj(调用);
        yyjson_mut_doc_set_root(调用, 调用根);
        yyjson_mut_obj_add_str(调用, 调用根, "op", "audio_clip");
        yyjson_mut_obj_add_str(调用, 调用根, "source", 来源名[索引]);
        yyjson_mut_obj_add_int(调用, 调用根, "since_ms", since);
        yyjson_mut_obj_add_int(调用, 调用根, "timeout_ms", 5000);
        size_t 请求长度 = 0;
        char *调用请求 = yyjson_mut_write(调用, YYJSON_WRITE_NOFLAG,
                                           &请求长度);
        yyjson_mut_doc_free(调用);
        if (!调用请求) {
            continue;
        }
        ag_buf 片段响应;
        初始化缓冲(&片段响应);
        ag_error 调用错误;
        清空错误(&调用错误);
        int 结果码 = 调用设备控制(状态, 调用请求, &片段响应, &调用错误);
        free(调用请求);
        if (结果码 == AG_OK && 片段响应.长度 > 0) {
            yyjson_doc *片段文档 = yyjson_read(片段响应.数据,
                                              片段响应.长度, 0);
            if (片段文档) {
                yyjson_val *片段根 = yyjson_doc_get_root(片段文档);
                const char *路径 =
                    yyjson_get_str(yyjson_obj_get(片段根, "path"));
                const char *MIME =
                    yyjson_get_str(yyjson_obj_get(片段根, "mime"));
                if (yyjson_is_obj(片段根) &&
                    yyjson_get_bool(yyjson_obj_get(片段根, "ok")) &&
                    路径 && *路径) {
                    yyjson_mut_val *项 = yyjson_mut_obj(回包);
                    yyjson_mut_obj_add_strcpy(回包, 项, "path", 路径);
                    yyjson_mut_obj_add_strcpy(
                        回包, 项, "mime",
                        MIME && *MIME ? MIME : "audio/wav");
                    yyjson_mut_obj_add_str(回包, 项, "source",
                                           来源名[索引]);
                    yyjson_mut_arr_add_val(片段, 项);
                }
                yyjson_doc_free(片段文档);
            }
        }
        释放缓冲(&片段响应);
    }

    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(回包);
    if (!JSON) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    缓冲追加字符串(响应, JSON);
    free(JSON);
    return AG_OK;
}

static const ag_perception_media_ops 媒体操作 = {
    .取媒体 = 取感知媒体,
};

/* 调用方必须持有 状态->锁。 */
static bool 解析轮询响应锁定(感知状态 *状态, const char *JSON, size_t 长度)
{
    yyjson_doc *文档 = yyjson_read(JSON ? JSON : "{}", JSON ? 长度 : 2, 0);
    if (!文档) {
        return false;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    bool 成功 = yyjson_is_obj(根) &&
                yyjson_get_bool(yyjson_obj_get(根, "ok"));
    yyjson_val *错误值 = yyjson_obj_get(根, "error");
    if (yyjson_is_str(错误值) && yyjson_get_str(错误值)[0]) {
        复制字符串(状态->最后错误, yyjson_get_str(错误值),
                    sizeof(状态->最后错误));
    }
    if (!成功) {
        yyjson_doc_free(文档);
        return false;
    }
    yyjson_val *最后值 = yyjson_obj_get(根, "last_seq");
    uint64_t App最后 = yyjson_is_uint(最后值)
                          ? yyjson_get_uint(最后值) : 0;
    /* App 进程重启后事件序号从 1 重新开始；游标必须跟着回退，否则之后
     * 所有事件都会被当成旧事件丢掉。 */
    if (yyjson_is_uint(最后值) && App最后 < 状态->最后序号) {
        for (size_t 索引 = 0; 索引 < 状态->事件数量; 索引++) {
            释放事件字段(&状态->事件[索引]);
        }
        状态->事件数量 = 0;
        状态->最后序号 = 0;
        状态->最近事件毫秒 = 0;
        状态->最后触摸毫秒 = 0;
        状态->最后按键毫秒 = 0;
        状态->最后鼠标毫秒 = 0;
    }
    uint64_t 旧总数 = 状态->总事件;
    yyjson_val *事件数组 = yyjson_obj_get(根, "events");
    if (yyjson_is_arr(事件数组)) {
        size_t 数量 = yyjson_arr_size(事件数组);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            追加事件(状态, yyjson_arr_get(事件数组, 索引));
        }
    }
    /* 有事件时游标停在最后一条已取事件；只有这一批为空（或全被环形
     * 缓冲挤掉）才前进到 App 的 last_seq，否则突发超过 limit 会丢中间段。 */
    if (状态->总事件 == 旧总数 &&
        yyjson_is_uint(最后值) && App最后 > 状态->最后序号) {
        状态->最后序号 = App最后;
    }
    应用状态对象(状态, yyjson_obj_get(根, "state"));
    状态->已连接 = true;
    状态->最后错误[0] = '\0';
    状态->最后同步毫秒 = 当前毫秒();
    yyjson_doc_free(文档);
    return true;
}

static bool 发送配置(感知状态 *状态)
{
    pthread_mutex_lock(&状态->锁);
    bool 根输入 = 状态->根输入;
    int 最大事件 = 状态->最大事件;
    pthread_mutex_unlock(&状态->锁);

    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "op", "sense_control");
    yyjson_mut_obj_add_str(文档, 根, "action", "configure");
    yyjson_mut_obj_add_bool(文档, 根, "root_input", 根输入);
    yyjson_mut_obj_add_int(文档, 根, "max_events", 最大事件);
    yyjson_mut_obj_add_int(文档, 根, "timeout_ms", 5000);
    size_t 长度 = 0;
    char *请求 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!请求) {
        return false;
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    int 结果 = 调用设备控制(状态, 请求, &响应, &错误);
    free(请求);
    bool 成功 = 结果 == AG_OK && 响应.长度 > 0 &&
                strstr(响应.数据, "\"ok\":true") != NULL;
    if (!成功) {
        pthread_mutex_lock(&状态->锁);
        复制字符串(状态->最后错误,
                    错误.消息[0] ? 错误.消息 : "sense configuration failed",
                    sizeof(状态->最后错误));
        pthread_mutex_unlock(&状态->锁);
    }
    释放缓冲(&响应);
    return 成功;
}

/* 从 tools.device 的 ADB/root 后端取最近输入，并注入 App 事件环。 */
static void 拉取原始输入(感知状态 *状态)
{
    if (!状态) {
        return;
    }
    pthread_mutex_lock(&状态->锁);
    bool 启用 = 状态->根输入;
    bool App流已启用 = 状态->原始输入可用;
    int64_t 下次 = 状态->下次输入拉取毫秒;
    int64_t 上次时间 = 状态->最后输入时间毫秒;
    pthread_mutex_unlock(&状态->锁);
    if (!启用 || App流已启用 || 当前毫秒() < 下次) {
        return;
    }

    char 请求[192];
    snprintf(请求, sizeof(请求),
             "{\"op\":\"recent\",\"since_ms\":%lld,\"limit\":200,"
             "\"max_age_ms\":120000}",
             (long long)上次时间);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    int 结果 = 调用设备输入(状态, 请求, &响应, &错误);
    bool 成功 = false;
    bool 后端未就绪 = false;
    int64_t 新时间 = 上次时间;
    if (结果 == AG_OK && 响应.长度 > 0) {
        后端未就绪 = strstr(响应.数据, "\"backend_not_ready\"") != NULL;
        yyjson_doc *文档 = yyjson_read(响应.数据, 响应.长度, 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            if (yyjson_is_obj(根) &&
                yyjson_get_bool(yyjson_obj_get(根, "ok"))) {
                成功 = true;
                yyjson_val *事件数组 = yyjson_obj_get(根, "events");
                yyjson_val *下一值 = yyjson_obj_get(根, "next_since");
                if (yyjson_is_int(下一值)) {
                    新时间 = yyjson_get_sint(下一值);
                }
                if (yyjson_is_arr(事件数组) &&
                    yyjson_arr_size(事件数组) > 0) {
                    yyjson_mut_doc *注入 = yyjson_mut_doc_new(NULL);
                    if (注入) {
                        yyjson_mut_val *注入根 = yyjson_mut_obj(注入);
                        yyjson_mut_doc_set_root(注入, 注入根);
                        yyjson_mut_obj_add_str(注入, 注入根, "op",
                                               "sense_inject");
                        yyjson_mut_obj_add_int(注入, 注入根, "timeout_ms",
                                               5000);
                        yyjson_mut_val *副本 =
                            yyjson_val_mut_copy(注入, 事件数组);
                        if (副本) {
                            yyjson_mut_obj_add_val(注入, 注入根, "events",
                                                    副本);
                        }
                        size_t 长度 = 0;
                        char *JSON请求 = 副本
                                             ? yyjson_mut_write(
                                                   注入, YYJSON_WRITE_NOFLAG,
                                                   &长度)
                                             : NULL;
                        yyjson_mut_doc_free(注入);
                        if (JSON请求) {
                            ag_buf 注入响应;
                            初始化缓冲(&注入响应);
                            ag_error 注入错误;
                            清空错误(&注入错误);
                            int 注入结果 = 调用设备控制(
                                状态, JSON请求, &注入响应, &注入错误);
                            bool 注入成功 =
                                注入结果 == AG_OK && 注入响应.长度 > 0 &&
                                strstr(注入响应.数据, "\"ok\":true") != NULL;
                            if (!注入成功) {
                                成功 = false;
                            }
                            释放缓冲(&注入响应);
                            free(JSON请求);
                        } else {
                            成功 = false;
                        }
                    }
                }
            }
            yyjson_doc_free(文档);
        }
    }
    pthread_mutex_lock(&状态->锁);
    if (成功) {
        状态->最后输入时间毫秒 = 新时间;
        状态->下次输入拉取毫秒 = 当前毫秒() + 500;
    } else {
        /* 后端刚连接/刚断开时不要退避 30 秒：模型下一次请求就会再试，
         * 否则用户刚做的触摸会整段错过。失败重试本身不触发 ADB 连接。 */
        状态->下次输入拉取毫秒 = 当前毫秒() + (后端未就绪 ? 2000 : 5000);
    }
    pthread_mutex_unlock(&状态->锁);
    释放缓冲(&响应);
}

/* 输入框文本也可以从 ADB 的 uiautomator 树里读：聚焦的 editable 节点
 * 就是当前输入框。它不是事件流，但在模型请求/工具调用时轮询一次就能拿到
 * 最终文本，不需要无障碍；App 侧仍按 capture_text 开关过滤。 */
static void 拉取输入框文本(感知状态 *状态)
{
    if (!状态) {
        return;
    }
    pthread_mutex_lock(&状态->锁);
    bool 启用 = 状态->文本采集启用;
    int64_t 下次 = 状态->下次输入框拉取毫秒;
    char 上次[2048];
    复制字符串(上次, 状态->上次输入框文本, sizeof(上次));
    pthread_mutex_unlock(&状态->锁);
    int64_t 现在 = 当前毫秒();
    if (!启用 || 现在 < 下次) {
        return;
    }

    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    int 结果 = 调用设备输入(状态, "{\"op\":\"focused_text\"}",
                            &响应, &错误);
    char 新文本[2048] = {0};
    bool 有输入框 = false;
    if (结果 == AG_OK && 响应.长度 > 0) {
        yyjson_doc *文档 = yyjson_read(响应.数据, 响应.长度, 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            if (yyjson_is_obj(根) &&
                yyjson_get_bool(yyjson_obj_get(根, "ok")) &&
                yyjson_get_bool(yyjson_obj_get(根, "found"))) {
                有输入框 = true;
                const char *文本 = yyjson_get_str(
                    yyjson_obj_get(根, "text"));
                if (文本) {
                    复制字符串(新文本, 文本, sizeof(新文本));
                }
            }
            yyjson_doc_free(文档);
        }
    }
    释放缓冲(&响应);
    if (!有输入框) {
        pthread_mutex_lock(&状态->锁);
        状态->下次输入框拉取毫秒 = 现在 + 2000;
        pthread_mutex_unlock(&状态->锁);
        return;
    }
    if (strcmp(新文本, 上次) == 0) {
        pthread_mutex_lock(&状态->锁);
        状态->下次输入框拉取毫秒 = 现在 + 1000;
        pthread_mutex_unlock(&状态->锁);
        return;
    }

    /* 文本变化才注入；清空输入框只更新基线，不产生事件。 */
    bool 注入成功 = false;
    if (新文本[0]) {
        yyjson_mut_doc *注入 = yyjson_mut_doc_new(NULL);
        if (注入) {
            yyjson_mut_val *根 = yyjson_mut_obj(注入);
            yyjson_mut_doc_set_root(注入, 根);
            yyjson_mut_obj_add_str(注入, 根, "op", "sense_inject");
            yyjson_mut_obj_add_int(注入, 根, "timeout_ms", 5000);
            yyjson_mut_val *事件 = yyjson_mut_arr_add_obj(注入, 根);
            yyjson_mut_obj_add_str(注入, 事件, "kind", "type");
            yyjson_mut_obj_add_strcpy(注入, 事件, "text", 新文本);
            yyjson_mut_obj_add_int(注入, 事件, "time_ms", 现在);
            size_t 长度 = 0;
            char *请求 = yyjson_mut_write(注入, YYJSON_WRITE_NOFLAG,
                                           &长度);
            yyjson_mut_doc_free(注入);
            if (请求) {
                ag_buf 注入响应;
                初始化缓冲(&注入响应);
                ag_error 注入错误;
                清空错误(&注入错误);
                注入成功 = 调用设备控制(状态, 请求, &注入响应,
                                        &注入错误) == AG_OK &&
                           strstr(注入响应.数据, "\"ok\":true") != NULL;
                释放缓冲(&注入响应);
                free(请求);
            }
        }
    } else {
        注入成功 = true;
    }
    if (注入成功) {
        pthread_mutex_lock(&状态->锁);
        复制字符串(状态->上次输入框文本, 新文本,
                    sizeof(状态->上次输入框文本));
        状态->下次输入框拉取毫秒 = 现在 + 1000;
        pthread_mutex_unlock(&状态->锁);
    }
}

/* 从 App 拉取增量事件。必须在插件 SDK 主线程调用：官方 SDK 是单线程的，
 * 自建线程并发调用会把依赖边和反向调用卡住。 */
typedef struct 权限状态参数 {
    ag_buf *响应;
} 权限状态参数;

static int 权限状态回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_device_access_binding *绑定 =
        (const ag_device_access_binding *)接口;
    权限状态参数 *参数 = (权限状态参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->状态 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "device.access interface is unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->状态(绑定->状态, "{}", 参数->响应, 错误);
}

/* 权限状态只向 device.access 查询；device.sense 不自己判断系统授权。 */
static void 刷新权限状态(感知状态 *状态)
{
    if (!状态 || !状态->上下文) {
        return;
    }
    int64_t 现在 = 当前毫秒();
    pthread_mutex_lock(&状态->锁);
    if (现在 < 状态->下次权限刷新毫秒) {
        pthread_mutex_unlock(&状态->锁);
        return;
    }
    状态->下次权限刷新毫秒 = 现在 + 5000;
    pthread_mutex_unlock(&状态->锁);

    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    权限状态参数 参数 = {.响应 = &响应};
    int 结果 = 调用插件接口(状态->上下文, "device.access",
                            "device.access", 权限状态回调, &参数, &错误);
    if (结果 == AG_OK && 响应.长度 > 0) {
        yyjson_doc *文档 = yyjson_read(响应.数据, 响应.长度, 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            yyjson_val *设备 = yyjson_obj_get(根, "device");
            if (yyjson_is_obj(设备)) {
                yyjson_val *无障碍 = yyjson_obj_get(设备, "accessibility");
                yyjson_val *通知 = yyjson_obj_get(设备, "notifications");
                /* raw_input 表示 App 侧 root getevent 流是否真的在采集，
                 * 不是 ADB 后端是否可用。曾经把 input.available 当成它，
                 * 结果 ADB 后端一就绪就跳过 dumpsys 拉取，没有 root 的
                 * 设备反而永远收不到触摸。 */
                yyjson_val *原始 = yyjson_obj_get(设备, "raw_input");
                pthread_mutex_lock(&状态->锁);
                if (yyjson_is_bool(无障碍)) {
                    状态->无障碍可用 = yyjson_get_bool(无障碍);
                }
                if (yyjson_is_bool(通知)) {
                    状态->通知可用 = yyjson_get_bool(通知);
                }
                if (yyjson_is_bool(原始)) {
                    状态->原始输入可用 = yyjson_get_bool(原始);
                }
                pthread_mutex_unlock(&状态->锁);
            }
            yyjson_doc_free(文档);
        }
    }
    释放缓冲(&响应);
}

/* 视觉变化：不传图，只定期比较屏幕帧哈希；静止时什么都不产生。
 * 变化时注入一条 visual 事件，模型需要细节再调用 device_screenshot。 */
static void 刷新视觉变化(感知状态 *状态)
{
    if (!状态 || !状态->上下文) {
        return;
    }
    int64_t 现在 = 当前毫秒();
    pthread_mutex_lock(&状态->锁);
    bool 启用 = 状态->视觉采集启用;
    bool 该检查 = 现在 >= 状态->下次视觉检查毫秒;
    pthread_mutex_unlock(&状态->锁);
    if (!启用 || !该检查) {
        return;
    }
    pthread_mutex_lock(&状态->锁);
    状态->下次视觉检查毫秒 = 现在 + 1500;
    pthread_mutex_unlock(&状态->锁);

    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    int 结果 = 调用设备输入(状态, "{\"op\":\"hash\"}", &响应, &错误);
    char 新哈希[65] = {0};
    if (结果 == AG_OK && 响应.长度 > 0) {
        yyjson_doc *文档 = yyjson_read(响应.数据, 响应.长度, 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            if (yyjson_is_obj(根) &&
                yyjson_get_bool(yyjson_obj_get(根, "ok"))) {
                const char *哈希 = yyjson_get_str(
                    yyjson_obj_get(根, "hash"));
                if (哈希) {
                    复制字符串(新哈希, 哈希, sizeof(新哈希));
                }
            }
            yyjson_doc_free(文档);
        }
    }
    释放缓冲(&响应);
    if (!新哈希[0]) {
        return;
    }

    char 旧哈希[65];
    pthread_mutex_lock(&状态->锁);
    复制字符串(旧哈希, 状态->上次视觉哈希, sizeof(旧哈希));
    复制字符串(状态->上次视觉哈希, 新哈希, sizeof(状态->上次视觉哈希));
    pthread_mutex_unlock(&状态->锁);
    if (!旧哈希[0] || strcmp(旧哈希, 新哈希) == 0) {
        return;
    }
    /* 模型延迟是秒级，不能把每次帧变化都塞成事件；只更新“屏幕变了”
     * 的摘要/计数。模型下次组装提示或调用工具时看到最新状态，需要细节
     * 再截图。 */
    pthread_mutex_lock(&状态->锁);
    状态->视觉变化次数++;
    状态->最近视觉变化毫秒 = 当前毫秒();
    pthread_mutex_unlock(&状态->锁);
}

static bool 刷新事件(感知状态 *状态, ag_error *错误)
{
    if (!状态) {
        设置错误(错误, AG_ERR_INVALID, "sense plugin state is missing");
        return false;
    }
    pthread_mutex_lock(&状态->刷新锁);
    if (状态->刷新中) {
        /* 嵌套调用：当前线程已经等待在一次边调用里，直接使用已有缓存，
         * 避免在同一个主线程上递归拉取。 */
        pthread_mutex_unlock(&状态->刷新锁);
        return true;
    }
    状态->刷新中 = true;
    pthread_mutex_unlock(&状态->刷新锁);

    bool 成功 = false;
    pthread_mutex_lock(&状态->锁);
    bool 已配置 = 状态->已配置;
    uint64_t 游标 = 状态->最后序号;
    bool 退避 = !状态->已连接 && 状态->下次重试毫秒 > 当前毫秒();
    pthread_mutex_unlock(&状态->锁);
    if (退避) {
        pthread_mutex_lock(&状态->刷新锁);
        状态->刷新中 = false;
        pthread_mutex_unlock(&状态->刷新锁);
        return false;
    }

    if (!已配置 && 发送配置(状态)) {
        pthread_mutex_lock(&状态->锁);
        状态->已配置 = true;
        pthread_mutex_unlock(&状态->锁);
    }
    /* 先注入 ADB/root 原始输入，让随后的 sense_poll 一起返回。 */
    拉取原始输入(状态);
    拉取输入框文本(状态);
    刷新权限状态(状态);
    刷新视觉变化(状态);

    char 请求[128];
    snprintf(请求, sizeof(请求),
             "{\"op\":\"sense_poll\",\"after\":%llu,\"limit\":256,"
             "\"timeout_ms\":5000}",
             (unsigned long long)游标);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 本地错误;
    清空错误(&本地错误);
    int 结果 = 调用设备控制(状态, 请求, &响应, &本地错误);
    pthread_mutex_lock(&状态->锁);
    if (结果 == AG_OK && 响应.长度 > 0) {
        成功 = 解析轮询响应锁定(状态, 响应.数据, 响应.长度);
    }
    if (!成功) {
        状态->已连接 = false;
        状态->下次重试毫秒 = 当前毫秒() + 5000;
        const char *消息 = 本地错误.消息[0]
                               ? 本地错误.消息
                               : "sense poll failed";
        复制字符串(状态->最后错误, 消息, sizeof(状态->最后错误));
        if (错误 && !错误->消息[0]) {
            设置错误(错误, 本地错误.代码 ? 本地错误.代码 : AG_ERR_IO,
                    "%s", 消息);
        }
    } else {
        状态->下次重试毫秒 = 0;
    }
    pthread_mutex_unlock(&状态->锁);
    释放缓冲(&响应);

    pthread_mutex_lock(&状态->刷新锁);
    状态->刷新中 = false;
    pthread_mutex_unlock(&状态->刷新锁);
    return 成功;
}

/* ------------------------------------------------------------------------- */
/* 格式化                                                                    */
/* ------------------------------------------------------------------------- */

static void 格式化年龄(int64_t 年龄毫秒, char *输出, size_t 容量)
{
    if (年龄毫秒 < 0) {
        年龄毫秒 = 0;
    }
    int64_t 秒 = 年龄毫秒 / 1000;
    if (秒 < 1) {
        snprintf(输出, 容量, "now");
    } else if (秒 < 60) {
        snprintf(输出, 容量, "%llds ago", (long long)秒);
    } else if (秒 < 3600) {
        snprintf(输出, 容量, "%lldm%llds ago", (long long)(秒 / 60),
                 (long long)(秒 % 60));
    } else {
        snprintf(输出, 容量, "%lldh%lldm ago", (long long)(秒 / 3600),
                 (long long)((秒 % 3600) / 60));
    }
}

static bool 类型匹配(const 感知事件 *事件, yyjson_val *类型数组)
{
    if (!类型数组 || !yyjson_is_arr(类型数组) ||
        yyjson_arr_size(类型数组) == 0) {
        return true;
    }
    size_t 数量 = yyjson_arr_size(类型数组);
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        yyjson_val *值 = yyjson_arr_get(类型数组, 索引);
        if (yyjson_is_str(值) &&
            strcmp(yyjson_get_str(值), 事件->类型) == 0) {
            return true;
        }
    }
    return false;
}

static void 追加应用名(ag_buf *输出, const 感知事件 *事件)
{
    if (!事件->应用 || !事件->应用[0]) {
        缓冲追加字符串(输出, "-");
        return;
    }
    缓冲追加字符串(输出, 事件->应用);
    if (事件->标签 && 事件->标签[0] &&
        strcmp(事件->标签, 事件->应用) != 0) {
        缓冲追加格式(输出, "(%s)", 事件->标签);
    }
}

static void 追加事件行(ag_buf *输出, const 感知事件 *事件, int64_t 现在)
{
    char 年龄[48];
    格式化年龄(现在 - 事件->时间毫秒, 年龄, sizeof(年龄));
    缓冲追加格式(输出, "[%llu] %s %s", (unsigned long long)事件->序号,
                 事件->类型 ? 事件->类型 : "-", 年龄);
    if (事件->应用 && 事件->应用[0]) {
        缓冲追加字符(输出, ' ');
        追加应用名(输出, 事件);
    }
    if (事件->文本 && 事件->文本[0]) {
        缓冲追加格式(输出, " | %s", 事件->文本);
    }
    缓冲追加字符(输出, '\n');
}

static void 追加状态行(ag_buf *输出, 感知状态 *状态, int64_t 现在)
{
    if (!状态->有状态) {
        缓冲追加字符串(输出, "platform: sensing backend is not connected\n");
        return;
    }
    缓冲追加字符串(输出, "state: ");
    缓冲追加格式(输出, "foreground=%s",
                状态->前台应用[0] ? 状态->前台应用 : "-");
    if (状态->前台标签[0]) {
        缓冲追加格式(输出, "(%s)", 状态->前台标签);
    }
    if (状态->前台窗口[0]) {
        缓冲追加格式(输出, " window=%s", 状态->前台窗口);
    }
    缓冲追加字符串(输出, 状态->屏幕亮 ? " screen=on" : " screen=off");
    缓冲追加字符串(输出,
                  状态->无障碍可用 ? " accessibility=on"
                                    : " accessibility=off");
    缓冲追加字符串(输出,
                  状态->通知可用 ? " notifications=on"
                                  : " notifications=off");
    缓冲追加字符串(输出,
                  状态->原始输入可用 ? " raw_input=on" : " raw_input=off");
    缓冲追加字符(输出, '\n');
    缓冲追加字符串(输出, "last: ");
    if (状态->最后触摸毫秒) {
        char 年龄[48];
        格式化年龄(现在 - 状态->最后触摸毫秒, 年龄, sizeof(年龄));
        缓冲追加格式(输出, "touch=%s ", 年龄);
    }
    if (状态->最后按键毫秒) {
        char 年龄[48];
        格式化年龄(现在 - 状态->最后按键毫秒, 年龄, sizeof(年龄));
        缓冲追加格式(输出, "key=%s ", 年龄);
    }
    if (状态->最后鼠标毫秒) {
        char 年龄[48];
        格式化年龄(现在 - 状态->最后鼠标毫秒, 年龄, sizeof(年龄));
        缓冲追加格式(输出, "mouse=%s ", 年龄);
    }
    if (状态->最近事件毫秒) {
        char 年龄[48];
        格式化年龄(现在 - 状态->最近事件毫秒, 年龄, sizeof(年龄));
        缓冲追加格式(输出, "activity=%s", 年龄);
    }
    缓冲追加字符(输出, '\n');
    if (状态->视觉采集启用) {
        if (状态->最近视觉变化毫秒) {
            char 年龄[48];
            格式化年龄(现在 - 状态->最近视觉变化毫秒, 年龄,
                       sizeof(年龄));
            缓冲追加格式(输出, "visual: changes=%llu last=%s\n",
                         (unsigned long long)状态->视觉变化次数, 年龄);
        } else {
            缓冲追加字符串(输出, "visual: no changes yet\n");
        }
    }
    if (状态->听觉采集启用) {
        if (状态->最后声音毫秒) {
            char 年龄[48];
            格式化年龄(现在 - 状态->最后声音毫秒, 年龄, sizeof(年龄));
            缓冲追加格式(输出,
                         "sound: level=%.0f dBFS last=%s events=%llu "
                         "(new intervals are attached automatically to the "
                         "next model request)\n",
                         状态->声音级别, 年龄,
                         (unsigned long long)状态->声音事件数);
        } else {
            缓冲追加字符串(输出, "sound: no sound events yet\n");
        }
    }
    if (状态->运动采集启用 && 状态->运动摘要[0]) {
        缓冲追加格式(输出, "motion: %s\n", 状态->运动摘要);
    }
    if (状态->环境采集启用 && 状态->环境摘要[0]) {
        缓冲追加格式(输出, "environment: %s\n", 状态->环境摘要);
    }
    if (状态->步数可用) {
        缓冲追加格式(输出, "steps: %lld total\n", 状态->步数);
    }
    if (状态->输入摘要[0]) {
        缓冲追加格式(输出, "inputs: %s\n", 状态->输入摘要);
    }
    if (状态->原始输入错误[0]) {
        缓冲追加格式(输出, "raw_input_error: %s\n", 状态->原始输入错误);
    }
    if (状态->最后错误[0]) {
        缓冲追加格式(输出, "last_error: %s\n", 状态->最后错误);
    }
}

/* ------------------------------------------------------------------------- */
/* 工具                                                                       */
/* ------------------------------------------------------------------------- */

static bool 工具已取消(const ag_tool_exec *执行)
{
    return 执行 && 执行->取消检查 && 执行->取消检查(执行->取消用户);
}

static bool 有新匹配事件锁定(感知状态 *状态, uint64_t 游标,
                             yyjson_val *类型数组)
{
    for (size_t 索引 = 状态->事件数量; 索引 > 0; 索引--) {
        感知事件 *事件 = &状态->事件[索引 - 1];
        if (事件->序号 <= 游标) {
            break;
        }
        if (类型匹配(事件, 类型数组)) {
            return true;
        }
    }
    return false;
}

static bool 连续事件类型(const char *类型);

static int 设备活动工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    感知状态 *状态 = (感知状态 *)用户;
    if (!状态) {
        设置错误(错误, AG_ERR_INVALID, "sense plugin state is missing");
        return AG_ERR_INVALID;
    }
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    bool 有游标 = yyjson_obj_get(根, "after_seq") != NULL;
    uint64_t 游标 = 0;
    yyjson_val *游标值 = yyjson_obj_get(根, "after_seq");
    if (yyjson_is_uint(游标值)) {
        游标 = yyjson_get_uint(游标值);
    } else if (yyjson_is_int(游标值) && yyjson_get_sint(游标值) > 0) {
        游标 = (uint64_t)yyjson_get_sint(游标值);
    }
    int64_t 限制 = 取整数参数(文档, "limit", 100);
    if (限制 < 1) {
        限制 = 1;
    }
    if (限制 > 感知工具事件上限) {
        限制 = 感知工具事件上限;
    }
    int64_t 等待毫秒 = 取整数参数(文档, "wait_ms", 0);
    if (等待毫秒 < 0) {
        等待毫秒 = 0;
    }
    if (等待毫秒 > 感知等待上限毫秒) {
        等待毫秒 = 感知等待上限毫秒;
    }
    yyjson_val *类型数组 = yyjson_obj_get(根, "kinds");
    bool 包含界面 = yyjson_get_bool(yyjson_obj_get(根, "include_ui"));

    感知状态_引用(状态);
    int 结果码 = AG_OK;
    int64_t 截止 = 当前毫秒() + 等待毫秒;
    ag_buf 结果;
    初始化缓冲(&结果);
    ag_error 刷新错误;
    清空错误(&刷新错误);
    (void)刷新事件(状态, &刷新错误);
    pthread_mutex_lock(&状态->锁);
    if (!有游标) {
        游标 = 状态->最后序号;
    }
    /* 没有游标时是“看最近活动”：已有内容就立即返回；只有完全空白时
     * 才等第一条事件。想等下一条请带 after_seq。 */
    bool 立即返回 = !有游标 && 状态->事件数量 > 0;
    while (等待毫秒 > 0 && !立即返回) {
        if (有新匹配事件锁定(状态, 游标, 类型数组)) {
            break;
        }
        if (工具已取消(执行)) {
            结果码 = AG_ERR_CANCELLED;
            break;
        }
        int64_t 剩余 = 截止 - 当前毫秒();
        if (剩余 <= 0) {
            break;
        }
        if (剩余 > 250) {
            剩余 = 250;
        }
        pthread_mutex_unlock(&状态->锁);
        struct timespec 睡眠 = {
            .tv_sec = 剩余 / 1000,
            .tv_nsec = (long)(剩余 % 1000) * 1000000L,
        };
        nanosleep(&睡眠, NULL);
        (void)刷新事件(状态, &刷新错误);
        pthread_mutex_lock(&状态->锁);
    }
    if (结果码 == AG_OK) {
        if (!状态->已连接 && !状态->有状态) {
            工具错误(输出,
                    "Device sensing is unavailable. The Android frontend "
                    "(frontend.android) is not connected; sensing works in "
                    "the Android app, not on a desktop host.");
            结果码 = AG_OK;
            pthread_mutex_unlock(&状态->锁);
            释放缓冲(&结果);
            感知状态_释放(状态);
            yyjson_doc_free(文档);
            return 结果码;
        }
        int64_t 现在 = 当前毫秒();
        缓冲追加格式(&结果,
                     "Device activity (newest seq=%llu, total=%llu)\n",
                     (unsigned long long)状态->最后序号,
                     (unsigned long long)状态->总事件);
        追加状态行(&结果, 状态, 现在);
        size_t 起始 = 0;
        if (有游标) {
            while (起始 < 状态->事件数量 &&
                   状态->事件[起始].序号 <= 游标) {
                起始++;
            }
        } else {
            /* 从最新往回选满 limit 条匹配事件，再从最旧的一条正向输出。
             * 不能直接取最后 limit 条原始事件：连续传感器/声音会占满
             * 预算，触摸/按键被挤出窗口。 */
            起始 = 状态->事件数量;
            size_t 选中 = 0;
            for (size_t 索引 = 状态->事件数量;
                 索引 > 0 && 选中 < (size_t)限制; 索引--) {
                感知事件 *事件 = &状态->事件[索引 - 1];
                if (!类型匹配(事件, 类型数组)) {
                    continue;
                }
                if (!类型数组 && 连续事件类型(事件->类型)) {
                    continue;
                }
                起始 = 索引 - 1;
                选中++;
            }
        }
        size_t 已输出 = 0;
        uint64_t 最新输出 = 游标;
        for (size_t 索引 = 起始;
             索引 < 状态->事件数量 && 已输出 < (size_t)限制; 索引++) {
            感知事件 *事件 = &状态->事件[索引];
            if (有游标 && 事件->序号 <= 游标) {
                continue;
            }
            if (!类型匹配(事件, 类型数组)) {
                continue;
            }
            /* 没有显式 kinds 时默认不展开连续传感器/声音事件：它们每秒
             * 产生一条，会把 100 条默认预算占满，触摸/按键反而看不到。
             * 需要它们时显式传 kinds，例如 ["sensor","sound"]。 */
            if (!类型数组 && 连续事件类型(事件->类型)) {
                continue;
            }
            if (结果.长度 >= 感知工具字节上限) {
                break;
            }
            size_t 旧长度 = 结果.长度;
            追加事件行(&结果, 事件, 现在);
            if (结果.长度 > 感知工具字节上限) {
                结果.长度 = 旧长度;
                break;
            }
            已输出++;
            最新输出 = 事件->序号;
        }
        if (已输出 == 0) {
            缓冲追加字符串(&结果, "(no matching events)\n");
            if (!有游标 && 状态->事件数量 > 0) {
                最新输出 = 状态->最后序号;
            }
        }
        缓冲追加格式(&结果, "next_after=%llu\n",
                     (unsigned long long)(已输出 ? 最新输出
                                                 : (有游标 ? 游标
                                                           : 状态->最后序号)));
    }
    pthread_mutex_unlock(&状态->锁);
    if (结果码 == AG_OK && 包含界面 && !状态->界面采集启用) {
        缓冲追加字符串(&结果, "ui: disabled by sensing switch\n");
    }
    if (结果码 == AG_OK && 包含界面 && 状态->界面采集启用) {
        ag_buf 界面响应;
        初始化缓冲(&界面响应);
        ag_error 界面错误;
        清空错误(&界面错误);
        int 界面码 = 调用设备输入(
            状态, "{\"op\":\"ui\",\"limit\":30}", &界面响应, &界面错误);
        if (界面码 == AG_OK && 界面响应.长度 > 0) {
            yyjson_doc *界面文档 = yyjson_read(界面响应.数据,
                                              界面响应.长度, 0);
            if (界面文档) {
                yyjson_val *界面根 = yyjson_doc_get_root(界面文档);
                if (yyjson_is_obj(界面根) &&
                    yyjson_get_bool(yyjson_obj_get(界面根, "ok"))) {
                    const char *焦点 = yyjson_get_str(
                        yyjson_obj_get(界面根, "focus"));
                    缓冲追加格式(&结果, "ui: focus=%s\n",
                                焦点 && *焦点 ? 焦点 : "-");
                    yyjson_val *节点数组 = yyjson_obj_get(界面根, "nodes");
                    size_t 界面数量 = yyjson_is_arr(节点数组)
                                          ? yyjson_arr_size(节点数组) : 0;
                    size_t 输出节点 = 0;
                    for (size_t 索引 = 0;
                         索引 < 界面数量 && 输出节点 < 20; 索引++) {
                        yyjson_val *节点 = yyjson_arr_get(节点数组, 索引);
                        const char *类名 = yyjson_get_str(
                            yyjson_obj_get(节点, "class"));
                        const char *文本 = yyjson_get_str(
                            yyjson_obj_get(节点, "text"));
                        const char *描述 = yyjson_get_str(
                            yyjson_obj_get(节点, "desc"));
                        const char *标识 = yyjson_get_str(
                            yyjson_obj_get(节点, "resource_id"));
                        yyjson_val *边界 = yyjson_obj_get(节点, "bounds");
                        if ((!文本 || !*文本) && (!描述 || !*描述) &&
                            (!标识 || !*标识)) {
                            continue;
                        }
                        size_t 旧长度 = 结果.长度;
                        缓冲追加格式(&结果, "- ui %s",
                                    类名 && *类名 ? 类名 : "node");
                        if (文本 && *文本) {
                            缓冲追加格式(&结果, " \"%s\"", 文本);
                        } else if (描述 && *描述) {
                            缓冲追加格式(&结果, " \"%s\"", 描述);
                        } else if (标识 && *标识) {
                            缓冲追加格式(&结果, " id=%s", 标识);
                        }
                        if (yyjson_is_arr(边界) &&
                            yyjson_arr_size(边界) >= 4) {
                            缓冲追加格式(
                                &结果, " [%lld,%lld][%lld,%lld]",
                                (long long)yyjson_get_int(
                                    yyjson_arr_get(边界, 0)),
                                (long long)yyjson_get_int(
                                    yyjson_arr_get(边界, 1)),
                                (long long)yyjson_get_int(
                                    yyjson_arr_get(边界, 2)),
                                (long long)yyjson_get_int(
                                    yyjson_arr_get(边界, 3)));
                        }
                        缓冲追加字符(&结果, '\n');
                        if (结果.长度 > 感知工具字节上限) {
                            结果.长度 = 旧长度;
                            break;
                        }
                        输出节点++;
                    }
                    if (输出节点 == 0) {
                        缓冲追加字符串(&结果, "- ui (no readable nodes)\n");
                    }
                } else {
                    缓冲追加字符串(&结果, "ui: unavailable\n");
                }
                yyjson_doc_free(界面文档);
            }
        } else {
            缓冲追加字符串(&结果, "ui: unavailable\n");
        }
        释放缓冲(&界面响应);
    }
    if (结果码 == AG_OK && 输出->文本 == NULL) {
        输出->文本 = 取出缓冲(&结果);
        输出->是错误 = false;
    } else {
        释放缓冲(&结果);
    }
    感知状态_释放(状态);
    yyjson_doc_free(文档);
    return 结果码;
}

/* ------------------------------------------------------------------------- */
/* 动态提示                                                                   */
/* ------------------------------------------------------------------------- */

static bool 连续事件类型(const char *类型)
{
    return 类型 && (strcmp(类型, "sound") == 0 ||
                   strcmp(类型, "motion") == 0 ||
                   strcmp(类型, "sensor") == 0 ||
                   strcmp(类型, "input") == 0);
}

static bool 提示类型(const char *类型)
{
    if (!类型) {
        return false;
    }
    /* 连续传感器/声音事件在状态行里已经有摘要；把它们塞进事件列表会
     * 按秒刷屏，占满提示预算并把真正的人类触摸挤掉。 */
    return strcmp(类型, "touch") == 0 || strcmp(类型, "key") == 0 ||
           strcmp(类型, "type") == 0 || strcmp(类型, "scroll") == 0 ||
           strcmp(类型, "window") == 0 ||
           strcmp(类型, "notification") == 0 ||
           strcmp(类型, "screen") == 0 || strcmp(类型, "mouse") == 0 ||
           strcmp(类型, "visual") == 0;
}

static void 追加提示行(ag_buf *输出, 感知状态 *状态, size_t 索引,
                        int64_t 现在, size_t 上限)
{
    感知事件 *事件 = &状态->事件[索引];
    char 年龄[48];
    格式化年龄(现在 - 事件->时间毫秒, 年龄, sizeof(年龄));
    size_t 旧长度 = 输出->长度;
    if (事件->应用 && 事件->应用[0]) {
        缓冲追加格式(输出, "- %s %s ", 事件->类型, 年龄);
        追加应用名(输出, 事件);
    } else {
        缓冲追加格式(输出, "- %s %s", 事件->类型, 年龄);
    }
    if (事件->文本 && 事件->文本[0]) {
        缓冲追加格式(输出, ": %s", 事件->文本);
    }
    缓冲追加字符(输出, '\n');
    if (输出->长度 > 上限) {
        输出->长度 = 旧长度;
    }
}

static char *感知提示提供(void *用户, ag_error *错误)
{
    (void)错误;
    感知状态 *状态 = (感知状态 *)用户;
    if (!状态) {
        return NULL;
    }
    感知状态_引用(状态);
    ag_error 刷新错误;
    清空错误(&刷新错误);
    (void)刷新事件(状态, &刷新错误);
    /* 每次模型请求开始时切音频区间：下一次 device_audio 默认取上一次
     * 请求边界到本次边界之间的所有声音段。 */
    {
        ag_buf 边界响应;
        初始化缓冲(&边界响应);
        ag_error 边界错误;
        清空错误(&边界错误);
        (void)调用设备控制(状态, "{\"op\":\"audio_boundary\"}",
                             &边界响应, &边界错误);
        释放缓冲(&边界响应);
    }
    pthread_mutex_lock(&状态->锁);
    if (!状态->已连接 && !状态->有状态) {
        pthread_mutex_unlock(&状态->锁);
        感知状态_释放(状态);
        return NULL;
    }
    /* 每次组装系统提示算一步。事件只在这几步里重复出现，之后从提示中
     * 遗忘；模型需要历史时用 device_activity 按 after_seq 取。 */
    if (状态->提示步 >= 1000000000) {
        for (size_t 索引 = 0; 索引 < 状态->事件数量; 索引++) {
            状态->事件[索引].首次提示步 = 0;
        }
        状态->提示步 = 1;
    } else {
        状态->提示步++;
    }
    int 当前步 = 状态->提示步;
    int 保留步数 = 状态->提示保留步数;
    int64_t 现在 = 当前毫秒();
    {
        size_t 上限 = 状态->提示最大字符 > 0
                          ? (size_t)状态->提示最大字符
                          : 感知提示默认字符;
        ag_buf 输出;
        初始化缓冲(&输出);
        缓冲追加字符串(
            &输出,
            "Live device context for the phone this agent is running on "
            "(collected automatically; the user is a human sharing this "
            "device):\n");
        if (状态->有状态) {
            缓冲追加字符串(&输出, "- foreground: ");
            if (状态->前台应用[0]) {
                缓冲追加字符串(&输出, 状态->前台应用);
                if (状态->前台标签[0] &&
                    strcmp(状态->前台标签, 状态->前台应用) != 0) {
                    缓冲追加格式(&输出, " (%s)", 状态->前台标签);
                }
            } else {
                缓冲追加字符串(&输出, "unknown");
            }
            if (状态->前台窗口[0]) {
                缓冲追加格式(&输出, " window=%s", 状态->前台窗口);
            }
            缓冲追加字符(&输出, '\n');
            缓冲追加格式(&输出, "- screen: %s; touch input: %s; "
                                 "notifications: %s; raw key/mouse input: "
                                 "%s\n",
                         状态->屏幕亮 ? "on" : "off",
                         状态->无障碍可用 ? "observable" : "not observable",
                         状态->通知可用 ? "observable" : "not observable",
                         状态->原始输入可用 ? "observable" : "not observable");
        }
        if (状态->最近事件毫秒) {
            char 年龄[48];
            格式化年龄(现在 - 状态->最近事件毫秒, 年龄, sizeof(年龄));
            缓冲追加格式(&输出, "- last user activity: %s\n", 年龄);
        }
        if (状态->运动采集启用 && 状态->运动摘要[0]) {
            缓冲追加格式(&输出, "- motion/posture: %s\n",
                         状态->运动摘要);
        }
        if (状态->环境采集启用 && 状态->环境摘要[0]) {
            缓冲追加格式(&输出, "- environment: %s\n",
                         状态->环境摘要);
        }
        if (状态->步数可用) {
            long long 增量 = 取步数增量(状态, true);
            if (增量 >= 0) {
                缓冲追加格式(&输出,
                             "- steps: %lld total (+%lld since the last "
                             "request)\n", 状态->步数, 增量);
            } else {
                缓冲追加格式(&输出, "- steps: %lld total\n", 状态->步数);
            }
        }
        if (状态->输入摘要[0]) {
            缓冲追加格式(&输出, "- input devices (%zu): %s\n",
                         状态->输入设备数量, 状态->输入摘要);
        }
        if (状态->视觉采集启用) {
            if (状态->最近视觉变化毫秒) {
                char 年龄[48];
                格式化年龄(现在 - 状态->最近视觉变化毫秒, 年龄,
                           sizeof(年龄));
                缓冲追加格式(
                    &输出,
                    "- screen changed %llu times; last change %s ago; "
                    "use device_screenshot attach=true when the details "
                    "matter\n",
                    (unsigned long long)状态->视觉变化次数, 年龄);
            } else {
                缓冲追加字符串(
                    &输出,
                    "- screen is unchanged since visual sensing started\n");
            }
        }
        if (状态->听觉采集启用) {
            if (状态->最后声音毫秒) {
                char 年龄[48];
                格式化年龄(现在 - 状态->最后声音毫秒, 年龄,
                           sizeof(年龄));
                缓冲追加格式(
                    &输出,
                    "- sound events: %llu; last %.0f dBFS %s ago; each new "
                    "interval is attached to the next model request "
                    "automatically; use device_audio with since_ms only to "
                    "recall older audio\n",
                    (unsigned long long)状态->声音事件数,
                    状态->声音级别, 年龄);
            } else {
                缓冲追加字符串(&输出, "- no sound events since audio sensing started\n");
            }
        }
        size_t 已输出 = 0;
        bool 窗口内有事件 = false;
        for (size_t 索引 = 状态->事件数量;
             索引 > 0; 索引--) {
            感知事件 *事件 = &状态->事件[索引 - 1];
            if (现在 - 事件->时间毫秒 > 感知提示窗口毫秒) {
                break;
            }
            if (!提示类型(事件->类型)) {
                continue;
            }
            窗口内有事件 = true;
            bool 未展示 = 事件->首次提示步 == 0;
            bool 保留期内 = !未展示 &&
                            当前步 - 事件->首次提示步 < 保留步数;
            if (!未展示 && !保留期内) {
                continue;
            }
            size_t 旧长度 = 输出.长度;
            追加提示行(&输出, 状态, 索引 - 1, 现在, 上限);
            if (输出.长度 > 上限) {
                输出.长度 = 旧长度;
                break;
            }
            if (未展示) {
                事件->首次提示步 = 当前步;
            }
            已输出++;
        }
        if (已输出 == 0) {
            if (窗口内有事件) {
                缓冲追加字符串(
                    &输出,
                    "- no new user activity since the last request; older "
                    "events are intentionally omitted from the prompt\n");
            } else {
                缓冲追加字符串(&输出, "- no touch, key, mouse, window, "
                                        "notification, or screen events in "
                                        "the last 10 minutes\n");
            }
        }
        缓冲追加字符串(
            &输出,
            "The live prompt keeps user activity from the last 10 minutes; "
            "older events stay in the activity log. Use device_activity "
            "with after_seq to recall them, or wait_ms to wait for the "
            "next user action.\n");
        if (输出.长度 > 上限) {
            输出.长度 = 上限;
            while (输出.长度 > 0 &&
                   ((unsigned char)输出.数据[输出.长度] & 0xC0) == 0x80) {
                输出.长度--;
            }
            缓冲追加字符(&输出, '\n');
        }
        pthread_mutex_unlock(&状态->锁);
        感知状态_释放(状态);
        return 取出缓冲(&输出);
    }
}

/* ------------------------------------------------------------------------- */
/* 配置与生命周期                                                             */
/* ------------------------------------------------------------------------- */

static int 解析感知配置(感知状态 *状态, const char *配置JSON)
{
    if (!配置JSON || !*配置JSON) {
        return AG_OK;
    }
    yyjson_doc *文档 = yyjson_read(配置JSON, strlen(配置JSON), 0);
    if (!文档) {
        return AG_OK;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (!yyjson_is_obj(根)) {
        yyjson_doc_free(文档);
        return AG_OK;
    }
    yyjson_val *值;
    if ((值 = yyjson_obj_get(根, "enabled")) && yyjson_is_bool(值)) {
        状态->启用 = yyjson_get_bool(值);
    }
    if ((值 = yyjson_obj_get(根, "prompt")) && yyjson_is_bool(值)) {
        状态->提示启用 = yyjson_get_bool(值);
    }
    if ((值 = yyjson_obj_get(根, "root_input")) && yyjson_is_bool(值)) {
        状态->根输入 = yyjson_get_bool(值);
    }
    if ((值 = yyjson_obj_get(根, "max_events")) && yyjson_is_int(值)) {
        int64_t 上限 = yyjson_get_sint(值);
        if (上限 < 50) {
            上限 = 50;
        }
        if (上限 > 感知最大事件上限) {
            上限 = 感知最大事件上限;
        }
        状态->最大事件 = (int)上限;
    }
    if ((值 = yyjson_obj_get(根, "prompt_max_chars")) &&
        yyjson_is_int(值)) {
        int64_t 上限 = yyjson_get_sint(值);
        if (上限 < 200) {
            上限 = 200;
        }
        if (上限 > 感知提示最大字符) {
            上限 = 感知提示最大字符;
        }
        状态->提示最大字符 = (int)上限;
    }
    if ((值 = yyjson_obj_get(根, "prompt_repeat_steps")) &&
        yyjson_is_int(值)) {
        int64_t 步数 = yyjson_get_sint(值);
        if (步数 < 0) {
            步数 = 0;
        }
        if (步数 > 感知提示最大保留步数) {
            步数 = 感知提示最大保留步数;
        }
        状态->提示保留步数 = (int)步数;
    }
    yyjson_doc_free(文档);
    return AG_OK;
}

static void 感知清理(void *用户)
{
    感知状态_释放((感知状态 *)用户);
}

static const ag_tool_spec 设备活动规格 = {
    .名称 = "device_activity",
    .描述 =
        "Read what the human user is doing on this phone right now: touches, "
        "physical keyboard key presses, mouse movement and clicks, text typed "
        "through the keyboard/IME, foreground app and window changes, "
        "notifications that popped up, and screen on/off/rotation/content "
        "changes, plus motion/posture, environment sensor changes, and input "
        "device events (gamepad, stylus, headset, keyboard). Also returns "
        "foreground app, screen state, sensor/posture summary, and which "
        "sensors currently have permission. The system prompt includes every "
        "activity event retained for the last few requests; this tool returns "
        "the same log on demand (default 100 events, max 300). Page with "
        "after_seq from next_after when you need older events; "
        "set wait_ms to block until the user does something: with after_seq it "
        "waits for events newer than that cursor, without after_seq it waits "
        "only when there is no recent activity yet. Set include_ui=true to "
        "also attach the current UI tree (class/text/bounds) read over the "
        "ADB/root backend; this works without accessibility and lets you map "
        "touch coordinates to controls. This is passive sensing: it does not "
        "control the device.",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"after_seq\":{\"type\":\"integer\",\"minimum\":0,"
        "\"description\":\"Only return events newer than this sequence.\"},"
        "\"limit\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":300,"
        "\"default\":100},"
        "\"kinds\":{\"type\":\"array\",\"items\":{\"type\":\"string\","
        "\"enum\":[\"touch\",\"key\",\"mouse\",\"type\",\"scroll\","
        "\"window\",\"content\",\"notification\",\"screen\",\"visual\","
        "\"sound\",\"motion\",\"sensor\",\"input\"]},"
        "\"description\":\"Optional event kind filter.\"},"
        "\"wait_ms\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":120000,"
        "\"default\":0,\"description\":\"Wait up to this many milliseconds "
        "for a new matching event (use after_seq to wait for events newer "
        "than a cursor).\"},"
        "\"include_ui\":{\"type\":\"boolean\",\"default\":false,"
        "\"description\":\"Attach current UI nodes with text, class, "
        "resource-id, bounds, and clickable/editable flags. ADB/root backend "
        "works without accessibility.\"}"
        "},\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
};

static const ag_tool_spec 设备摄像规格 = {
    .名称 = "device_camera",
    .描述 =
        "拍一张摄像头照片（back/front），保存为 JPEG 并返回路径。"
        "attach=true 会把照片作为内部 user 消息附加到下一次模型请求，"
        "让支持视觉的模型真正看到画面。需要设备感知开启、设置里打开"
        "“摄像头”类别并授予相机权限；不依赖无障碍、ADB 或 root。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"lens\":{\"type\":\"string\",\"enum\":[\"back\",\"front\"],"
        "\"default\":\"back\"},"
        "\"max_dim\":{\"type\":\"integer\",\"minimum\":320,"
        "\"maximum\":4096,\"default\":1280},"
        "\"attach\":{\"type\":\"boolean\",\"default\":true,"
        "\"description\":\"把 JPEG 附加到下一次模型请求。\"}},"
        "\"additionalProperties\":false}",
    /* 每次拍摄都会新增 JPEG 并清理旧文件，不是纯只读。 */
    .只读 = false,
    .需要授权 = false,
    .可附加媒体 = true,
};

static int 设备摄像工具(void *用户, const char *参数JSON,
                      ag_tool_output *输出, const ag_tool_exec *执行,
                      ag_error *错误)
{
    感知状态 *状态 = (感知状态 *)用户;
    (void)执行;
    if (!状态 || !状态->启用) {
        return 工具错误(输出, "device sensing is disabled");
    }
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    char 镜头[16];
    复制字符串(镜头, 取字符串参数(文档, "lens", "back"), sizeof(镜头));
    int64_t 最大边长 = 取整数参数(文档, "max_dim", 1280);
    bool 附加 = 取布尔参数(文档, "attach", true);
    yyjson_mut_doc *调用文档 = yyjson_mut_doc_new(NULL);
    if (!调用文档) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *调用根 = yyjson_mut_obj(调用文档);
    yyjson_mut_doc_set_root(调用文档, 调用根);
    yyjson_mut_obj_add_str(调用文档, 调用根, "op", "sense_camera");
    yyjson_mut_obj_add_strcpy(调用文档, 调用根, "lens", 镜头);
    yyjson_mut_obj_add_int(调用文档, 调用根, "max_dim", 最大边长);
    yyjson_mut_obj_add_int(调用文档, 调用根, "timeout_ms", 20000);
    yyjson_doc_free(文档);
    size_t 请求长度 = 0;
    char *请求 = yyjson_mut_write(调用文档, YYJSON_WRITE_NOFLAG,
                                   &请求长度);
    yyjson_mut_doc_free(调用文档);
    if (!请求) {
        return 工具错误(输出, "out of memory");
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 调用错误;
    清空错误(&调用错误);
    int 结果码 = 调用设备控制(状态, 请求, &响应, &调用错误);
    free(请求);
    if (结果码 != AG_OK || 响应.长度 == 0) {
        释放缓冲(&响应);
        return 工具错误(输出, 调用错误.消息[0]
                                  ? 调用错误.消息
                                  : "camera capture failed");
    }
    yyjson_doc *响应文档 = yyjson_read(响应.数据, 响应.长度, 0);
    释放缓冲(&响应);
    if (!响应文档) {
        return 工具错误(输出, "invalid camera response");
    }
    yyjson_val *根 = yyjson_doc_get_root(响应文档);
    bool 成功 = yyjson_is_obj(根) &&
                yyjson_get_bool(yyjson_obj_get(根, "ok"));
    const char *路径 = yyjson_get_str(yyjson_obj_get(根, "path"));
    const char *MIME = yyjson_get_str(yyjson_obj_get(根, "mime"));
    if (!成功 || !路径 || !*路径) {
        const char *消息 = yyjson_get_str(yyjson_obj_get(根, "error"));
        设置错误(错误, AG_ERR_IO, "%s",
                 消息 && *消息 ? 消息 : "camera capture failed");
        yyjson_doc_free(响应文档);
        return 工具错误(输出, "%s",
                        错误 && 错误->消息[0] ? 错误->消息
                                              : "camera capture failed");
    }
    yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
    if (!回包) {
        yyjson_doc_free(响应文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *回根 = yyjson_mut_obj(回包);
    yyjson_mut_doc_set_root(回包, 回根);
    yyjson_mut_obj_add_bool(回包, 回根, "ok", true);
    yyjson_mut_obj_add_strcpy(回包, 回根, "path", 路径);
    yyjson_mut_obj_add_strcpy(回包, 回根, "mime",
                              MIME && *MIME ? MIME : "image/jpeg");
    const char *实际镜头 = yyjson_get_str(yyjson_obj_get(根, "lens"));
    yyjson_mut_obj_add_strcpy(回包, 回根, "lens",
                              实际镜头 && *实际镜头 ? 实际镜头 : 镜头);
    yyjson_val *宽度 = yyjson_obj_get(根, "width");
    yyjson_val *高度 = yyjson_obj_get(根, "height");
    yyjson_val *字节 = yyjson_obj_get(根, "bytes");
    if (yyjson_is_int(宽度)) {
        yyjson_mut_obj_add_int(回包, 回根, "width", yyjson_get_sint(宽度));
    }
    if (yyjson_is_int(高度)) {
        yyjson_mut_obj_add_int(回包, 回根, "height", yyjson_get_sint(高度));
    }
    if (yyjson_is_int(字节)) {
        yyjson_mut_obj_add_int(回包, 回根, "bytes", yyjson_get_sint(字节));
    }
    yyjson_mut_obj_add_bool(回包, 回根, "attach", 附加);
    yyjson_doc_free(响应文档);
    size_t 回包长度 = 0;
    char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &回包长度);
    yyjson_mut_doc_free(回包);
    if (!JSON) {
        return 工具错误(输出, "out of memory");
    }
    工具文本(输出, JSON);
    return AG_OK;
}

static const ag_tool_spec 传感器规格 = {
    .名称 = "device_sensors",
    .描述 =
        "读取手机传感器与输入设备的当前快照：运动状态/姿态/朝向、加速度、"
        "角速度、光照、距离、气压、温湿度、步数、心率，以及已连接的键盘/"
        "鼠标/手柄/触控笔等输入设备。连续变化也会自动出现在系统提示和 "
        "device_activity 的 motion/sensor/input 事件里。运动和环境数据需要"
        "在设置里打开对应感知类别；输入设备列表始终可读。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"kinds\":{\"type\":\"array\",\"items\":{\"type\":\"string\","
        "\"enum\":[\"motion\",\"environment\",\"steps\",\"input\","
        "\"available\",\"all\"]},"
        "\"description\":\"只输出指定部分；省略或 all 返回全部。\"}},"
        "\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
};

static int 设备传感器工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    感知状态 *状态 = (感知状态 *)用户;
    (void)执行;
    if (!状态 || !状态->启用) {
        return 工具错误(输出, "device sensing is disabled");
    }
    bool 要运动 = true;
    bool 要环境 = true;
    bool 要步数 = true;
    bool 要输入 = true;
    bool 要清单 = true;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    yyjson_val *种类 = yyjson_obj_get(yyjson_doc_get_root(文档), "kinds");
    if (yyjson_is_arr(种类) && yyjson_arr_size(种类) > 0) {
        要运动 = false;
        要环境 = false;
        要步数 = false;
        要输入 = false;
        要清单 = false;
        size_t 数量 = yyjson_arr_size(种类);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_val *值 = yyjson_arr_get(种类, 索引);
            if (!yyjson_is_str(值)) {
                continue;
            }
            const char *名称 = yyjson_get_str(值);
            if (strcmp(名称, "all") == 0) {
                要运动 = 要环境 = 要步数 = 要输入 = 要清单 = true;
            } else if (strcmp(名称, "motion") == 0) {
                要运动 = true;
            } else if (strcmp(名称, "environment") == 0) {
                要环境 = true;
            } else if (strcmp(名称, "steps") == 0) {
                要步数 = true;
            } else if (strcmp(名称, "input") == 0) {
                要输入 = true;
            } else if (strcmp(名称, "available") == 0) {
                要清单 = true;
            }
        }
    }
    yyjson_doc_free(文档);

    ag_error 刷新错误;
    清空错误(&刷新错误);
    (void)刷新事件(状态, &刷新错误);

    pthread_mutex_lock(&状态->锁);
    if (!状态->有状态) {
        pthread_mutex_unlock(&状态->锁);
        return 工具错误(输出,
                       "device sensing is not connected; open the Android "
                       "app and enable device sensing");
    }
    ag_buf 结果;
    初始化缓冲(&结果);
    缓冲追加字符串(&结果, "device sensor snapshot:\n");
    if (要运动) {
        if (状态->运动摘要[0]) {
            缓冲追加格式(&结果, "- motion: %s\n", 状态->运动摘要);
        } else {
            缓冲追加字符串(
                &结果,
                "- motion: not available (enable the motion sensor "
                "category in Device sense settings)\n");
        }
    }
    if (要环境) {
        if (状态->环境摘要[0]) {
            缓冲追加格式(&结果, "- environment: %s\n",
                         状态->环境摘要);
        } else {
            缓冲追加字符串(
                &结果,
                "- environment: not available (enable the environment "
                "sensor category in Device sense settings)\n");
        }
    }
    if (要步数) {
        if (状态->步数可用) {
            long long 增量 = 取步数增量(状态, true);
            if (增量 >= 0) {
                缓冲追加格式(&结果,
                             "- steps: %lld total (+%lld since the last "
                             "check)\n", 状态->步数, 增量);
            } else {
                缓冲追加格式(&结果, "- steps: %lld total\n",
                             状态->步数);
            }
        } else {
            缓冲追加字符串(
                &结果,
                "- steps: not available (enable the motion sensor category "
                "and grant activity recognition to read the step counter)\n");
        }
    }
    if (要输入) {
        if (状态->输入摘要[0]) {
            缓冲追加格式(&结果, "- inputs (%zu): %s\n",
                         状态->输入设备数量, 状态->输入摘要);
        } else {
            缓冲追加字符串(&结果, "- inputs: none\n");
        }
    }
    if (要清单 && 状态->传感器清单[0]) {
        缓冲追加格式(&结果, "- available sensors: %s\n",
                     状态->传感器清单);
    }
    pthread_mutex_unlock(&状态->锁);
    缓冲追加字符串(
        &结果,
        "Continuous changes also appear as motion/sensor/input events in "
        "device_activity and the system prompt; gamepad, stylus, headset, "
        "and switch events require root getevent capture.\n");
    char *文本 = 取出缓冲(&结果);
    if (!文本) {
        return 工具错误(输出, "out of memory");
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static int 感知插件应用(ag_context 上下文, const char *配置JSON,
                        ag_error *错误)
{
    感知状态 *状态 = calloc(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    pthread_mutex_init(&状态->锁, NULL);
    pthread_mutex_init(&状态->刷新锁, NULL);
    状态->引用 = 1;
    状态->上下文 = 上下文;
    状态->启用 = true;
    状态->提示启用 = true;
    状态->根输入 = true;
    状态->界面采集启用 = true;
    状态->文本采集启用 = true;
    状态->最大事件 = 感知默认事件上限;
    状态->提示最大字符 = 感知提示默认字符;
    状态->提示保留步数 = 感知提示默认保留步数;
    解析感知配置(状态, 配置JSON);
    if (状态->最大事件 < 1) {
        状态->最大事件 = 感知默认事件上限;
    }
    状态->事件 = calloc((size_t)状态->最大事件, sizeof(*状态->事件));
    if (!状态->事件) {
        pthread_mutex_destroy(&状态->刷新锁);
        pthread_mutex_destroy(&状态->锁);
        free(状态);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (!状态->启用) {
        /* 禁用时不注册工具和提示；状态只作为清理器载体。 */
        int 结果码 = 添加上下文清理(上下文, 感知清理, 状态, 错误);
        if (结果码 != AG_OK) {
            free(状态->事件);
            pthread_mutex_destroy(&状态->刷新锁);
            pthread_mutex_destroy(&状态->锁);
            free(状态);
        }
        return 结果码;
    }

    int 结果码 = 添加上下文清理(上下文, 感知清理, 状态, 错误);
    if (结果码 != AG_OK) {
        free(状态->事件);
        pthread_mutex_destroy(&状态->刷新锁);
        pthread_mutex_destroy(&状态->锁);
        free(状态);
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    结果码 = 添加上下文工具(域, &设备活动规格, 设备活动工具, 状态, 错误);
    if (结果码 == AG_OK) {
        结果码 = 添加上下文工具(域, &设备摄像规格, 设备摄像工具, 状态,
                                 错误);
    }
    if (结果码 == AG_OK) {
        结果码 = 添加上下文工具(域, &传感器规格, 设备传感器工具, 状态,
                                 错误);
    }
    if (结果码 == AG_OK && 状态->提示启用) {
        /* 提示绑定持有自己的引用；域清理时会回调释放。 */
        感知状态_引用(状态);
        结果码 = 添加上下文动态提示段(
            域, "device.activity", 40, 感知提示提供, 状态,
            感知状态_释放回调, 错误);
        if (结果码 != AG_OK) {
            感知状态_释放(状态);
            fprintf(stderr,
                    "sense: dynamic prompt registration failed %d: %s\n",
                    结果码, 错误 && 错误->消息[0] ? 错误->消息 : "-");
            结果码 = AG_OK;
        }
    }
    释放代理域(域);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    状态->媒体绑定.操作 = &媒体操作;
    状态->媒体绑定.状态 = 状态;
    结果码 = 添加上下文接口(上下文, "perception.media",
                             &状态->媒体绑定, 错误);
    return 结果码;
}

static const char *const 感知提供[] = {
    "perception.media",
    NULL,
};

const ag_plugin_v2 ag_plugin_sense = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "device.sense",
    .名称 = "Device sense",
    .版本 = "1.0.0",
    .描述 = "Passive awareness of human activity and the device state: "
            "touches, keys, mouse, gamepad, stylus, switches, typed text, "
            "foreground windows, notifications, screen changes, motion and "
            "environment sensors, step count, input devices, and on-demand "
            "camera stills.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"enabled\":{\"type\":\"boolean\",\"default\":true},"
        "\"prompt\":{\"type\":\"boolean\",\"default\":true,"
        "\"description\":\"Include a live activity briefing in the system "
        "prompt.\"},"
        "\"root_input\":{\"type\":\"boolean\",\"default\":true,"
        "\"description\":\"Pull exact touch/key/mouse events from the ADB or "
        "root device.input backend.\"},"
        "\"max_events\":{\"type\":\"integer\",\"default\":600},"
        "\"prompt_max_chars\":{\"type\":\"integer\",\"default\":12000},"
        "\"prompt_repeat_steps\":{\"type\":\"integer\",\"default\":2,"
        "\"minimum\":0,\"maximum\":10,\"description\":\"How many consecutive "
        "model requests may repeat an activity event in the system prompt "
        "before it is forgotten; the model can recall it with "
        "device_activity.\"}"
        "},\"additionalProperties\":true}",
    .依赖 = 感知依赖,
    .可选依赖 = 感知可选依赖,
    .提供 = 感知提供,
    .应用 = 感知插件应用,
};
