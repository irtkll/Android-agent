/* 插件进程的 host API 客户端。
 *
 * 插件源码只使用 插件宿主/host.h 和 SDK 的接口助手；本文件把这些调用翻译成
 * 通用方法转发（插件 ID/接口/方法/字节）。Agent 域的编解码在
 * remote_codec，宿主不参与。 */
#define _GNU_SOURCE 1

#include "agent/domain.h"
#include "插件宿主/error.h"
#include "插件宿主/export.h"
#include "插件宿主/process_plugin.h"
#include "插件宿主/plugin_sdk.h"
#include "agent/tools.h"
#include "插件宿主/util.h"
#include "agent/host_api.h"
#include "remote_codec.h"
#include "agent/runtime.h"
#include "transport.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

extern const ag_plugin_v2 *ag_plugin_descriptor(void);

typedef struct 客户端工具 {
    uint32_t 标识;
    ag_tool_execute_fn 执行;
    void *用户;
    struct 客户端工具 *下一个;
} 客户端工具;

typedef struct 客户端钩子 {
    char *事件;
    ag_hook_fn 函数;
    void *用户;
    struct 客户端钩子 *下一个;
} 客户端钩子;

typedef struct 客户端观察器 {
    char 标识[128];
    ag_trace_observe_fn 函数;
    void *用户;
    struct 客户端观察器 *下一个;
} 客户端观察器;

typedef struct 客户端清理 {
    ag_effect_fn 函数;
    void *用户;
    struct 客户端清理 *下一个;
} 客户端清理;

typedef struct 客户端接口 {
    char 标识[进程调用_接口最大];
    const void *指针;
    struct 客户端接口 *下一个;
} 客户端接口;

typedef struct 运行器状态 {
    插件传输 *传输;
    const ag_plugin_v2 *插件;
    char 标识[进程调用_标识最大];
    远端调用者 调用者;
    远端服务环境 服务;
    pthread_mutex_t 工具锁;
    客户端工具 *工具表;
    uint32_t 下一工具标识;
    pthread_mutex_t 钩子锁;
    客户端钩子 *钩子表;
    客户端观察器 *观察器表;
    客户端清理 *清理表;
    客户端接口 *接口表;
    pthread_mutex_t 接口锁;
    bool 已应用;
    bool 已清理;
    bool 远端已初始化;
    atomic_size_t 工具进行中;
    atomic_bool 停止中;
} 运行器状态;

static 运行器状态 *取运行器(ag_context 上下文)
{
    return (运行器状态 *)(uintptr_t)上下文;
}

/* 钩子/观察器只在运行期头插、不删除；快照头指针后遍历旧链是安全的，
 * 但读写头指针本身必须加锁。 */
static 客户端钩子 *取钩子表(运行器状态 *运行器)
{
    if (!运行器) {
        return NULL;
    }
    pthread_mutex_lock(&运行器->钩子锁);
    客户端钩子 *钩子 = 运行器->钩子表;
    pthread_mutex_unlock(&运行器->钩子锁);
    return 钩子;
}

static 客户端观察器 *取观察器表(运行器状态 *运行器)
{
    if (!运行器) {
        return NULL;
    }
    pthread_mutex_lock(&运行器->钩子锁);
    客户端观察器 *观察 = 运行器->观察器表;
    pthread_mutex_unlock(&运行器->钩子锁);
    return 观察;
}

static bool 客户端执行工具(运行器状态 *运行器, const char *调用者,
                          const void *主体, size_t 长度, ag_buf *响应,
                          ag_error *错误);

static void 释放工具表(客户端工具 *工具)
{
    while (工具) {
        客户端工具 *下一个 = 工具->下一个;
        free(工具);
        工具 = 下一个;
    }
}

static void 释放钩子表(客户端钩子 *钩子)
{
    while (钩子) {
        客户端钩子 *下一个 = 钩子->下一个;
        free(钩子->事件);
        free(钩子);
        钩子 = 下一个;
    }
}

static void 释放观察器表(客户端观察器 *观察器)
{
    while (观察器) {
        客户端观察器 *下一个 = 观察器->下一个;
        free(观察器);
        观察器 = 下一个;
    }
}

static void 释放接口表(客户端接口 *接口)
{
    while (接口) {
        客户端接口 *下一个 = 接口->下一个;
        free(接口);
        接口 = 下一个;
    }
}

static void 运行器停止(void *用户)
{
    运行器状态 *运行器 = (运行器状态 *)用户;
    if (!运行器) {
        return;
    }
    客户端清理 *清理 = 运行器->清理表;
    while (清理) {
        客户端清理 *下一个 = 清理->下一个;
        if (清理->函数) {
            清理->函数(清理->用户);
        }
        free(清理);
        清理 = 下一个;
    }
    运行器->清理表 = NULL;
}

/* 同步插件调用的默认超时是 120 秒（后台工具正常要跑很久）。但控制面
 * 查询（状态/权限/列表）不能跟着排那么久：调用方可以在当前线程临时压低
 * 超时，被调插件繁忙时快速失败，避免占住自己的分发线程。 */
static _Thread_local int 线程调用超时毫秒;

void 设置插件调用超时(int 超时毫秒)
{
    线程调用超时毫秒 = 超时毫秒 > 0 ? 超时毫秒 : 0;
}

static bool 客户端发送(void *状态, const char *目标, const char *接口,
                       const char *方法, const void *请求, size_t 长度,
                       ag_buf *响应, ag_error *错误)
{
    运行器状态 *运行器 = (运行器状态 *)状态;
    int 超时 = 线程调用超时毫秒 > 0 ? 线程调用超时毫秒 : 120000;
    return 传输_调用(运行器->传输, 目标, 接口, 方法, 请求, 长度, 响应,
                     超时, 错误);
}

static bool 注册工具回调(void *状态, const ag_tool_spec *规格,
                       ag_tool_execute_fn 执行, void *用户,
                       uint32_t *回调标识, ag_error *错误)
{
    (void)规格;
    运行器状态 *运行器 = (运行器状态 *)状态;
    if (!运行器 || !执行 || !回调标识) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote tool callback");
        return false;
    }
    客户端工具 *工具 = calloc(1, sizeof(*工具));
    if (!工具) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    pthread_mutex_lock(&运行器->工具锁);
    工具->标识 = ++运行器->下一工具标识;
    工具->执行 = 执行;
    工具->用户 = 用户;
    工具->下一个 = 运行器->工具表;
    运行器->工具表 = 工具;
    pthread_mutex_unlock(&运行器->工具锁);
    *回调标识 = 工具->标识;
    return true;
}

static 客户端工具 *查找客户端工具(运行器状态 *运行器, uint32_t 标识)
{
    客户端工具 *结果 = NULL;
    pthread_mutex_lock(&运行器->工具锁);
    for (客户端工具 *工具 = 运行器->工具表; 工具; 工具 = 工具->下一个) {
        if (工具->标识 == 标识) {
            结果 = 工具;
            break;
        }
    }
    pthread_mutex_unlock(&运行器->工具锁);
    return 结果;
}

static const void *客户端取接口(void *用户, const char *接口标识)
{
    运行器状态 *运行器 = (运行器状态 *)用户;
    const void *结果 = NULL;
    pthread_mutex_lock(&运行器->接口锁);
    for (客户端接口 *接口 = 运行器->接口表; 接口; 接口 = 接口->下一个) {
        if (strcmp(接口->标识, 接口标识) == 0) {
            结果 = 接口->指针;
            break;
        }
    }
    pthread_mutex_unlock(&运行器->接口锁);
    return 结果;
}

static bool 客户端反向调用(void *用户, const char *调用者,
                          const char *接口, const char *方法,
                          const void *请求, size_t 长度, ag_buf *响应,
                          ag_error *错误)
{
    运行器状态 *运行器 = (运行器状态 *)用户;
    return 传输_调用(运行器->传输, 调用者, 接口, 方法, 请求, 长度, 响应,
                     120000, 错误);
}

static ag_context 客户端取所有者(void *用户, const char *调用者)
{
    (void)用户;
    (void)调用者;
    return 0;
}

static bool 客户端接口处理(void *用户, const char *调用者, const char *接口,
                          const char *方法, const void *主体, size_t 长度,
                          ag_buf *响应, ag_error *错误)
{
    运行器状态 *运行器 = (运行器状态 *)用户;
    return 远端服务_分发(&运行器->服务, 调用者, 接口, 方法, 主体, 长度,
                         响应, 错误) == AG_OK;
}

static bool 客户端工具处理(void *用户, const char *调用者, const char *接口,
                          const char *方法, const void *主体, size_t 长度,
                          ag_buf *响应, ag_error *错误)
{
    (void)接口;
    if (strcmp(方法, "execute") != 0) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "unknown tool callback");
        return false;
    }
    return 客户端执行工具((运行器状态 *)用户, 调用者, 主体, 长度, 响应,
                          错误);
}

static bool 客户端回调处理(void *用户, const char *调用者, const char *接口,
                          const char *方法, const void *主体, size_t 长度,
                          ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    (void)接口;
    运行器状态 *运行器 = (运行器状态 *)用户;
    return 远端会话回调_分发(&运行器->调用者, 方法, 主体, 长度, 响应,
                             错误) == AG_OK;
}

typedef struct 客户端取消查询 {
    运行器状态 *运行器;
    uint64_t 令牌;
} 客户端取消查询;

/* 工具插件在自己的轮询里反向查询 agent.core：函数指针不能跨进程，只能
 * 用短超时的同步 IPC 查令牌。查询失败按“未取消”处理，避免宿主抖动让
 * 正常工具被误杀。 */
static bool 客户端查询取消(void *用户)
{
    客户端取消查询 *查询 = (客户端取消查询 *)用户;
    if (!查询 || !查询->运行器 || !查询->令牌) {
        return false;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_uint(文档, 根, "token", 查询->令牌);
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!文本) {
        return false;
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    bool 成功 = 传输_调用(查询->运行器->传输, "agent.domain",
                          "agent.domain", "tool.cancelled", 文本, 长度,
                          &响应, 500, &错误);
    bool 取消 = !成功 && 错误.代码 == AG_ERR_CANCELLED;
    free(文本);
    释放缓冲(&响应);
    return 取消;
}

static char *构建工具回复(int 结果码, const char *响应文本, bool 是错误,
                          size_t *长度)
{
    yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
    if (!回包) {
        return NULL;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(回包);
    yyjson_mut_doc_set_root(回包, 对象);
    yyjson_mut_obj_add_int(回包, 对象, "status", 结果码);
    yyjson_mut_obj_add_bool(回包, 对象, "is_error", 是错误);
    yyjson_mut_obj_add_strcpy(回包, 对象, "text",
                               响应文本 ? 响应文本 : "");
    char *文本 = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, 长度);
    yyjson_mut_doc_free(回包);
    return 文本;
}

typedef struct 延迟工具任务 {
    运行器状态 *运行器;
    客户端工具 *工具;
    char *参数;
    char *调用标识;
    ag_tool_exec 执行;
    ag_runtime_context 运行时;
    uint64_t 入站标识;
    客户端取消查询 取消查询;
} 延迟工具任务;

#define 工具并发上限 16u

/* 工作线程：恢复该调用的工作区/会话上下文，执行工具，把结果作为方法
 * 结果发回调用方。SDK 分发线程在提交后立即返回，不再被慢工具占住。 */
static void *延迟工具线程(void *用户)
{
    延迟工具任务 *任务 = (延迟工具任务 *)用户;
    ag_error 错误;
    清空错误(&错误);
    (void)设置线程运行时(&任务->运行时, &错误);
    ag_tool_output 输出 = {0};
    int 结果码 = 任务->工具->执行(任务->工具->用户,
                                  任务->参数 ? 任务->参数 : "{}",
                                  &输出, &任务->执行, &错误);
    清除线程运行时();
    /* 插件正在销毁时不能再碰传输/共享区；让宿主/进程退出负责回收。 */
    if (!atomic_load_explicit(&任务->运行器->停止中,
                              memory_order_acquire)) {
        const char *响应文本 = 输出.文本;
        if (!响应文本 && 结果码 != AG_OK && 错误.消息[0]) {
            响应文本 = 错误.消息;
        }
        size_t 长度 = 0;
        char *文本 = 构建工具回复(结果码, 响应文本,
                                   输出.是错误 || 结果码 != AG_OK, &长度);
        if (文本) {
            传输_回复调用(任务->运行器->传输, 任务->入站标识, AG_OK,
                          文本, 长度);
            free(文本);
        }
    }
    释放工具输出(&输出);
    free(任务->参数);
    free(任务->调用标识);
    atomic_fetch_sub_explicit(&任务->运行器->工具进行中, 1,
                              memory_order_acq_rel);
    free(任务);
    return NULL;
}

static bool 客户端执行工具(运行器状态 *运行器, const char *调用者,
                          const void *主体, size_t 长度, ag_buf *响应,
                          ag_error *错误)
{
    (void)调用者;
    yyjson_doc *文档 = yyjson_read(
        主体 ? (const char *)主体 : "{}", 主体 ? 长度 : 2, 0);
    if (!文档) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote tool call");
        return false;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *回调值 = yyjson_obj_get(根, "callback");
    uint32_t 回调标识 = yyjson_is_int(回调值)
                            ? (uint32_t)yyjson_get_sint(回调值) : 0;
    uint64_t 取消令牌 = 0;
    yyjson_val *取消值 = yyjson_obj_get(根, "cancel_token");
    if (yyjson_is_uint(取消值)) {
        取消令牌 = yyjson_get_uint(取消值);
    }
    客户端工具 *工具 = 查找客户端工具(运行器, 回调标识);
    const char *参数 = NULL;
    yyjson_val *参数值 = yyjson_obj_get(根, "args");
    if (yyjson_is_str(参数值)) {
        参数 = yyjson_get_str(参数值);
    }
    ag_tool_output 输出 = {0};
    int 结果码 = AG_OK;
    if (!工具) {
        结果码 = AG_ERR_UNSUPPORTED;
        设置错误(错误, AG_ERR_UNSUPPORTED, "unknown remote tool callback");
    } else {
        const char *工作区 = NULL;
        const char *会话 = NULL;
        const char *会话路径 = NULL;
        yyjson_val *值 = yyjson_obj_get(根, "workspace");
        if (yyjson_is_str(值)) 工作区 = yyjson_get_str(值);
        值 = yyjson_obj_get(根, "session");
        if (yyjson_is_str(值)) 会话 = yyjson_get_str(值);
        值 = yyjson_obj_get(根, "session_path");
        if (yyjson_is_str(值)) 会话路径 = yyjson_get_str(值);
        ag_runtime_context 运行时;
        memset(&运行时, 0, sizeof(运行时));
        复制字符串(运行时.工作区, 工作区 && *工作区 ? 工作区 : ".",
                   sizeof(运行时.工作区));
        复制字符串(运行时.会话标识, 会话 ? 会话 : "",
                   sizeof(运行时.会话标识));
        复制字符串(运行时.会话路径, 会话路径 ? 会话路径 : "",
                   sizeof(运行时.会话路径));
        const ag_config *执行配置 = 远端配置_取(&运行器->调用者);
        客户端取消查询 取消查询 = {
            .运行器 = 运行器,
            .令牌 = 取消令牌,
        };
        yyjson_val *调用标识值 = yyjson_obj_get(根, "call_id");
        const char *调用标识 = yyjson_is_str(调用标识值)
                                   ? yyjson_get_str(调用标识值) : NULL;
        ag_tool_exec 执行 = {
            .配置 = 执行配置,
            .取消检查 = 取消令牌 ? 客户端查询取消 : NULL,
            .取消用户 = 取消令牌 ? &取消查询 : NULL,
            .插件上下文 = (ag_context)(uintptr_t)运行器,
            .工具调用标识 = 调用标识,
        };
        /* 工具执行交给工作线程，SDK 分发线程立刻返回；否则慢工具会把
         * 本插件所有入站调用一起堵住（设备工具连环超时的根因）。并发
         * 达到上限时退回同步执行，避免无限创建线程。 */
        if (atomic_load_explicit(&运行器->工具进行中,
                                 memory_order_acquire) < 工具并发上限) {
            延迟工具任务 *任务 = calloc(1, sizeof(*任务));
            if (任务) {
                任务->运行器 = 运行器;
                任务->工具 = 工具;
                任务->参数 = strdup(参数 ? 参数 : "{}");
                任务->调用标识 =
                    调用标识 ? 复制文本(调用标识) : NULL;
                任务->运行时 = 运行时;
                任务->入站标识 = 传输_当前入站标识(运行器->传输);
                任务->取消查询 = (客户端取消查询){
                    .运行器 = 运行器,
                    .令牌 = 取消令牌,
                };
                任务->执行 = 执行;
                任务->执行.取消检查 =
                    取消令牌 ? 客户端查询取消 : NULL;
                任务->执行.取消用户 =
                    取消令牌 ? &任务->取消查询 : NULL;
                任务->执行.工具调用标识 = 任务->调用标识;
                if (!任务->参数 ||
                    (调用标识 && !任务->调用标识)) {
                    free(任务->参数);
                    free(任务->调用标识);
                    free(任务);
                    任务 = NULL;
                }
            }
            if (任务) {
                if (传输_延迟回复(运行器->传输)) {
                    atomic_fetch_add_explicit(&运行器->工具进行中, 1,
                                              memory_order_acq_rel);
                    pthread_t 线程;
                    if (pthread_create(&线程, NULL, 延迟工具线程,
                                       任务) == 0) {
                        pthread_detach(线程);
                        yyjson_doc_free(文档);
                        return true;
                    }
                    atomic_fetch_sub_explicit(&运行器->工具进行中, 1,
                                              memory_order_acq_rel);
                    传输_取消延迟(运行器->传输, 任务->入站标识);
                }
                free(任务->参数);
                free(任务->调用标识);
                free(任务);
            }
        }
        const ag_runtime_context *旧运行时 = 取线程运行时();
        ag_runtime_context 旧运行时副本;
        bool 有旧运行时 = 旧运行时 != NULL;
        if (有旧运行时) {
            旧运行时副本 = *旧运行时;
        }
        ag_error 运行时错误;
        清空错误(&运行时错误);
        (void)设置线程运行时(&运行时, &运行时错误);
        结果码 = 工具->执行(工具->用户, 参数 ? 参数 : "{}", &输出,
                             &执行, 错误);
        /* 工具执行期间可能嵌套处理同一 runner 的其它会话调用；无条件
         * 清除会把外层调用的工作区/会话上下文一起抹掉。 */
        if (有旧运行时) {
            ag_error 恢复错误;
            清空错误(&恢复错误);
            (void)设置线程运行时(&旧运行时副本, &恢复错误);
        } else {
            清除线程运行时();
        }
    }
    const char *响应文本 = 输出.文本;
    if (!响应文本 && 结果码 != AG_OK && 错误 && 错误->消息[0]) {
        响应文本 = 错误->消息;
    }
    yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
    if (!回包) {
        释放工具输出(&输出);
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(回包);
    yyjson_mut_doc_set_root(回包, 对象);
    yyjson_mut_obj_add_int(回包, 对象, "status", 结果码);
    yyjson_mut_obj_add_bool(回包, 对象, "is_error",
                             输出.是错误 || 结果码 != AG_OK);
    yyjson_mut_obj_add_strcpy(回包, 对象, "text",
                               响应文本 ? 响应文本 : "");
    size_t 写出 = 0;
    char *文本 = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &写出);
    yyjson_mut_doc_free(回包);
    释放工具输出(&输出);
    yyjson_doc_free(文档);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    bool 成功 = 缓冲追加(响应, 文本, 写出);
    free(文本);
    return 成功;
}

static bool 客户端事件处理(void *用户, const char *调用者, const char *事件,
                          const void *主体, size_t 长度, ag_error *错误)
{
    运行器状态 *运行器 = (运行器状态 *)用户;
    if (strcmp(事件, AG_EVENT_PLUGIN_LIFECYCLE) == 0) {
        struct {
            uint32_t 状态;
            char 标识[进程调用_标识最大];
        } 载荷;
        if (!主体 || 长度 < sizeof(uint32_t) ||
            长度 > sizeof(载荷)) {
            return false;
        }
        memset(&载荷, 0, sizeof(载荷));
        memcpy(&载荷, 主体, 长度);
        载荷.标识[sizeof(载荷.标识) - 1] = '\0';
        ag_plugin_lifecycle_event 生命周期 = {
            .标识 = 载荷.标识,
            .状态 = (ag_plugin_lifecycle_state)载荷.状态,
        };
        bool 接受 = true;
        for (客户端钩子 *钩子 = 取钩子表(运行器); 钩子;
             钩子 = 钩子->下一个) {
            if (钩子->函数 && 钩子->事件 &&
                strcmp(钩子->事件, AG_EVENT_PLUGIN_LIFECYCLE) == 0) {
                ag_error 本地;
                清空错误(&本地);
                if (!钩子->函数(钩子->用户, AG_EVENT_PLUGIN_LIFECYCLE,
                                &生命周期, &本地)) {
                    接受 = false;
                }
            }
        }
        return 接受;
    }
    (void)调用者;
    远端钩子载荷 载荷;
    memset(&载荷, 0, sizeof(载荷));
    void *指针 = NULL;
    清空错误(错误);
    if (!远端钩子_解码(事件, 主体, 长度, &载荷, &指针, 错误)) {
        return false;
    }
    bool 接受 = true;
    for (客户端钩子 *钩子 = 取钩子表(运行器); 钩子;
         钩子 = 钩子->下一个) {
        if (strcmp(钩子->事件, 事件) == 0 && 钩子->函数) {
            ag_error 本地错误;
            清空错误(&本地错误);
            if (!钩子->函数(钩子->用户, 事件, 指针, &本地错误)) {
                接受 = false;
            }
        }
    }
    远端钩子载荷_释放(&载荷);
    return 接受;
}

static 运行器状态 *客户端当前运行器;

static void 客户端释放状态(运行器状态 *运行器)
{
    if (!运行器 || 运行器->已清理) {
        return;
    }
    运行器->已清理 = true;
    atomic_store_explicit(&运行器->停止中, true, memory_order_release);
    if (运行器->传输) {
        传输_销毁(运行器->传输);
        运行器->传输 = NULL;
    }
    远端服务_销毁(&运行器->服务);
    if (运行器->远端已初始化) {
        远端调用者_销毁(&运行器->调用者);
        运行器->远端已初始化 = false;
    }
    释放工具表(运行器->工具表);
    释放钩子表(运行器->钩子表);
    释放观察器表(运行器->观察器表);
    释放接口表(运行器->接口表);
    pthread_mutex_destroy(&运行器->工具锁);
    pthread_mutex_destroy(&运行器->接口锁);
    pthread_mutex_destroy(&运行器->钩子锁);
}

static int 客户端初始化通道(运行器状态 *运行器, 插件SDK *sdk,
                          ag_error *错误)
{
    if (运行器->传输) {
        return AG_OK;
    }
    const char *sdk标识 = 插件SDK_标识(sdk);
    if (!sdk标识 || strcmp(sdk标识, 运行器->标识) != 0) {
        设置错误(错误, AG_ERR_INVALID, "plugin id mismatch");
        return AG_ERR_INVALID;
    }
    if (传输_创建(sdk, 运行器->标识, &运行器->传输, 错误) != AG_OK) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    远端调用者_初始化(&运行器->调用者, 运行器,
                       (ag_context)(uintptr_t)运行器, 客户端发送,
                       注册工具回调);
    远端服务_初始化(&运行器->服务, 运行器, 客户端取接口,
                    客户端取所有者, 客户端反向调用);
    运行器->远端已初始化 = true;
    传输_设置事件处理(运行器->传输, 客户端事件处理, 运行器);
    传输_注册接口(运行器->传输, "agent.domain", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "agent.prompt", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "workspace", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "agent.config", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "jobs", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "runtime-tools", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "user-input", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "device.control", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "browser.control", 客户端接口处理,
                  运行器);
    传输_注册接口(运行器->传输, "device.input", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "perception.media", 客户端接口处理,
                  运行器);
    传输_注册接口(运行器->传输, "device.access", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "background.control", 客户端接口处理,
                  运行器);
    传输_注册接口(运行器->传输, "session-runtime", 客户端接口处理, 运行器);
    传输_注册接口(运行器->传输, "agent.tool", 客户端工具处理, 运行器);
    传输_注册接口(运行器->传输, "session-runtime.callback",
                  客户端回调处理, 运行器);
    return AG_OK;
}

static int 客户端SDK应用(插件SDK *sdk, void *用户, const char *配置JSON,
                        size_t 长度, ag_error *错误)
{
    (void)用户;
    (void)长度;
    运行器状态 *运行器 = 客户端当前运行器;
    if (!运行器 || !运行器->插件) {
        设置错误(错误, AG_ERR_INVALID, "missing plugin");
        return AG_ERR_INVALID;
    }
    int 结果码 = 客户端初始化通道(运行器, sdk, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    结果码 = 运行器->插件->应用
                 ? 运行器->插件->应用((ag_context)(uintptr_t)运行器,
                                     配置JSON ? 配置JSON : "{}", 错误)
                 : AG_OK;
    if (结果码 == AG_OK) {
        运行器->已应用 = true;
        传输_设置已启用(运行器->传输, true);
    }
    return 结果码;
}

static int 客户端SDK方法(插件SDK *sdk, void *用户, const 插件SDK调用 *调用,
                        ag_buf *回复, ag_error *错误)
{
    (void)sdk;
    (void)用户;
    运行器状态 *运行器 = 客户端当前运行器;
    if (!运行器 || !运行器->传输) {
        return AG_ERR_UNSUPPORTED;
    }
    bool 是事件 = false;
    return 传输_处理调用(运行器->传输, 调用->调用者, 调用->接口,
                         调用->方法, 调用->主体, 调用->主体长度,
                         回复, &是事件, 错误);
}

static void 客户端SDK钩子(插件SDK *sdk, void *用户, const char *事件,
                         const void *载荷, size_t 长度)
{
    (void)sdk;
    (void)用户;
    运行器状态 *运行器 = 客户端当前运行器;
    if (运行器 && 运行器->传输) {
        传输_分发钩子(运行器->传输, 事件, 载荷, 长度);
    }
}

static void 客户端SDK生命周期(插件SDK *sdk, void *用户, uint32_t 状态,
                             const char *标识)
{
    (void)sdk;
    (void)用户;
    运行器状态 *运行器 = 客户端当前运行器;
    if (运行器 && 运行器->传输) {
        传输_分发生命周期(运行器->传输, 状态, 标识);
    }
}

static void 客户端SDK跟踪(插件SDK *sdk, void *用户,
                         const ag_trace_event *事件)
{
    (void)sdk;
    (void)用户;
    运行器状态 *运行器 = 客户端当前运行器;
    if (!运行器 || !事件) {
        return;
    }
    for (客户端观察器 *观察 = 取观察器表(运行器); 观察;
         观察 = 观察->下一个) {
        if (观察->函数) {
            观察->函数(观察->用户, 事件);
        }
    }
}

static void 客户端SDK空闲(插件SDK *sdk, void *用户)
{
    (void)sdk;
    (void)用户;
    运行器状态 *运行器 = 客户端当前运行器;
    if (运行器 && 运行器->传输) {
        (void)传输_泵边(运行器->传输, 0);
    }
}

static void 客户端SDK停止(插件SDK *sdk, void *用户)
{
    (void)sdk;
    (void)用户;
    运行器状态 *运行器 = 客户端当前运行器;
    if (!运行器) {
        return;
    }
    atomic_store_explicit(&运行器->停止中, true, memory_order_release);
    /* 还有工具在跑时不能执行插件清理（可能释放工具用户数据）；让宿主
     * 杀掉 runner，工作线程看到 停止中 后不再碰传输/共享区。 */
    if (atomic_load_explicit(&运行器->工具进行中,
                             memory_order_acquire) > 0) {
        return;
    }
    运行器停止(运行器);
}

static void 客户端SDK结果(插件SDK *sdk, void *用户, uint64_t 标识,
                         int32_t 状态, const void *主体, size_t 长度)
{
    (void)sdk;
    (void)用户;
    运行器状态 *运行器 = 客户端当前运行器;
    if (运行器 && 运行器->传输) {
        传输_完成宿主结果(运行器->传输, 标识, 状态, 主体, 长度);
    }
}

static const 插件SDK选项 客户端选项 = {
    .应用 = 客户端SDK应用,
    .方法 = 客户端SDK方法,
    .钩子 = 客户端SDK钩子,
    .生命周期 = 客户端SDK生命周期,
    .跟踪 = 客户端SDK跟踪,
    .空闲 = 客户端SDK空闲,
    .停止 = 客户端SDK停止,
    .结果 = 客户端SDK结果,
};

AG_PLUGIN_API int 插件客户端_运行(const ag_process_plugin_host *宿主)
{
    const ag_plugin_v2 *插件 = ag_plugin_descriptor();
    if (!插件 || !插件->标识 || !*插件->标识) {
        fprintf(stderr, "process_client: invalid plugin descriptor\n");
        return 1;
    }
    运行器状态 *运行器 = calloc(1, sizeof(*运行器));
    if (!运行器) {
        fprintf(stderr, "process_client: out of memory\n");
        return 1;
    }
    pthread_mutex_init(&运行器->工具锁, NULL);
    pthread_mutex_init(&运行器->接口锁, NULL);
    pthread_mutex_init(&运行器->钩子锁, NULL);
    atomic_init(&运行器->工具进行中, 0);
    atomic_init(&运行器->停止中, false);
    运行器->插件 = 插件;
    复制字符串(运行器->标识, 插件->标识, sizeof(运行器->标识));
    客户端当前运行器 = 运行器;
    插件SDK选项 选项 = 客户端选项;
    选项.订阅观察者 = 插件->订阅跟踪;
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 插件SDK_运行(宿主, &选项, &错误);
    if (结果码 != 0 && 错误.消息[0]) {
        fprintf(stderr, "process_client: %s\n", 错误.消息);
    }
    bool 有工具在跑 = atomic_load_explicit(&运行器->工具进行中,
                                            memory_order_acquire) > 0;
    if (有工具在跑) {
        /* 工作线程仍持有运行器/传输/工具表。宿主会杀掉本 runner；这里
         * 不能 free，也不能执行插件清理（可能释放工具用户数据）。 */
        atomic_store_explicit(&运行器->停止中, true, memory_order_release);
        fprintf(stderr,
                "process_client: shutdown with %zu tool(s) still running\n",
                (size_t)atomic_load_explicit(&运行器->工具进行中,
                                             memory_order_acquire));
    } else {
        运行器停止(运行器);
        客户端释放状态(运行器);
    }
    客户端当前运行器 = NULL;
    if (!有工具在跑) {
        free(运行器);
    }
    return 结果码;
}

/* ------------------------------------------------------------------ */
/* host API                                                            */
/* ------------------------------------------------------------------ */

void *取上下文插件用户(ag_context 上下文)
{
    运行器状态 *运行器 = 取运行器(上下文);
    return 运行器 && 运行器->插件 ? 运行器->插件->用户 : NULL;
}

const char *取上下文插件标识(ag_context 上下文)
{
    运行器状态 *运行器 = 取运行器(上下文);
    return 运行器 ? 运行器->标识 : NULL;
}

int 添加上下文接口(ag_context 上下文, const char *接口标识,
                   const void *接口, ag_error *错误)
{
    运行器状态 *运行器 = 取运行器(上下文);
    if (!运行器 || !接口标识 || !*接口标识 || !接口) {
        设置错误(错误, AG_ERR_INVALID, "invalid plugin interface");
        return AG_ERR_INVALID;
    }
    客户端接口 *条目 = calloc(1, sizeof(*条目));
    if (!条目) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    复制字符串(条目->标识, 接口标识, sizeof(条目->标识));
    条目->指针 = 接口;
    pthread_mutex_lock(&运行器->接口锁);
    条目->下一个 = 运行器->接口表;
    运行器->接口表 = 条目;
    pthread_mutex_unlock(&运行器->接口锁);
    return AG_OK;
}

int 添加上下文清理(ag_context 上下文, ag_effect_fn 函数,
                   void *用户, ag_error *错误)
{
    运行器状态 *运行器 = 取运行器(上下文);
    if (!运行器 || !函数) {
        设置错误(错误, AG_ERR_INVALID, "invalid plugin cleanup");
        return AG_ERR_INVALID;
    }
    客户端清理 *清理 = calloc(1, sizeof(*清理));
    if (!清理) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    清理->函数 = 函数;
    清理->用户 = 用户;
    清理->下一个 = 运行器->清理表;
    运行器->清理表 = 清理;
    return AG_OK;
}

int 添加上下文钩子(ag_context 上下文, const char *事件, ag_hook_fn 钩子,
                   void *用户, ag_error *错误)
{
    运行器状态 *运行器 = 取运行器(上下文);
    if (!运行器 || !事件 || !钩子) {
        设置错误(错误, AG_ERR_INVALID, "invalid plugin hook");
        return AG_ERR_INVALID;
    }
    客户端钩子 *条目 = calloc(1, sizeof(*条目));
    if (!条目) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    条目->事件 = 复制文本(事件);
    条目->函数 = 钩子;
    条目->用户 = 用户;
    if (!条目->事件) {
        free(条目);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    pthread_mutex_lock(&运行器->钩子锁);
    条目->下一个 = 运行器->钩子表;
    运行器->钩子表 = 条目;
    pthread_mutex_unlock(&运行器->钩子锁);
    return 传输_订阅钩子(运行器->传输, 事件, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

int 添加上下文观察器(ag_context 上下文, const char *标识,
                     ag_trace_observe_fn 函数, void *用户, ag_error *错误)
{
    运行器状态 *运行器 = 取运行器(上下文);
    if (!运行器 || !标识 || !函数) {
        设置错误(错误, AG_ERR_INVALID, "invalid plugin observer");
        return AG_ERR_INVALID;
    }
    客户端观察器 *条目 = calloc(1, sizeof(*条目));
    if (!条目) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    复制字符串(条目->标识, 标识, sizeof(条目->标识));
    条目->函数 = 函数;
    条目->用户 = 用户;
    pthread_mutex_lock(&运行器->钩子锁);
    条目->下一个 = 运行器->观察器表;
    运行器->观察器表 = 条目;
    pthread_mutex_unlock(&运行器->钩子锁);
    /* 实际的 observer.add 由官方 SDK 在所有应用成功后统一发送，见
     * ag_plugin_v2.订阅跟踪 / 插件SDK选项.订阅观察者。 */
    return AG_OK;
}

int 发出事件(ag_context 调用者, const char *事件, void *载荷,
             ag_error *错误)
{
    运行器状态 *运行器 = 取运行器(调用者);
    if (!运行器 || !事件 || !*事件) {
        设置错误(错误, AG_ERR_INVALID, "invalid plugin event");
        return AG_ERR_INVALID;
    }
    ag_buf 编码;
    初始化缓冲(&编码);
    if (!远端钩子_编码(事件, 载荷, &编码, 错误)) {
        释放缓冲(&编码);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    /* 宿主把方法名当事件名广播；这里必须传真实事件名，不能传 "event.emit"。 */
    bool 成功 = 传输_通知宿主(运行器->传输, 进程接口_钩子, 事件,
                              编码.数据, 编码.长度, 错误);
    释放缓冲(&编码);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

int 调用插件管理(ag_context 调用者, const char *方法, const char *参数JSON,
                 ag_buf *输出, ag_error *错误)
{
    运行器状态 *运行器 = 取运行器(调用者);
    if (!运行器 || !方法 || !*方法) {
        设置错误(错误, AG_ERR_INVALID, "invalid plugin management call");
        return AG_ERR_INVALID;
    }
    const char *参数 = 参数JSON && *参数JSON ? 参数JSON : "{}";
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 传输_管理调用(运行器->传输, 方法, 参数, &响应, 错误);
    if (成功 && 输出) {
        if (响应.数据 && 响应.长度) {
            缓冲追加(输出, 响应.数据, 响应.长度);
        } else {
            缓冲追加(输出, "null", 4);
        }
    }
    释放缓冲(&响应);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

int 调用插件接口(ag_context 调用者, const char *需求ID, const char *接口标识,
                 ag_plugin_interface_call_fn 调用, void *用户,
                 ag_error *错误)
{
    运行器状态 *运行器 = 取运行器(调用者);
    if (!运行器 || !需求ID || !接口标识 || !调用) {
        设置错误(错误, AG_ERR_INVALID, "invalid plugin interface call");
        return AG_ERR_INVALID;
    }
    /* 本进程注册的接口优先（例如前端自己的 user-input）。 */
    const void *本地 = 客户端取接口(运行器, 接口标识);
    if (本地) {
        return 调用(本地, 用户, 错误);
    }
    return 远端接口_调用(&运行器->调用者, 需求ID, 接口标识, 调用, 用户,
                          错误);
}
