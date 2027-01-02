/* agent.core：Agent 侧的聚合插件/进程。
 *
 * 一个 .so、一个子进程，内部组合 config/domain/workspace/prompt/session/
 * provider/react/command/checkpoints/context.recall。对内使用本文件的
 * 插件上下文 shim（接口表、清理链、钩子、事件），对外只通过通用方法
 * 转发与宿主和其它进程插件通讯。Agent 域的 JSON 编解码在 remote_codec；
 * 宿主不认识任何 Agent 类型。 */
#define _GNU_SOURCE 1

#include "agent/config.h"
#include "agent/domain.h"
#include "插件宿主/export.h"
#include "插件宿主/plugin_sdk.h"
#include "插件宿主/process_plugin.h"
#include "agent/kernel.h"
#include "agent/session.h"
#include "agent/tools.h"
#include "插件宿主/trace.h"
#include "插件宿主/util.h"
#include "remote_codec.h"
#include "agent/runtime.h"
#include "agent/session_runtime.h"
#include "agent_steer.h"
#include "transport.h"
#include "agent/workspace.h"
#include "插件宿主/process_protocol.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const ag_plugin_v2 *ag_plugin_descriptor(void);

extern const ag_plugin_v2 ag_plugin_agent_config;
extern const ag_plugin_v2 ag_plugin_agent_domain;
extern const ag_plugin_v2 ag_plugin_workspace;
extern const ag_plugin_v2 ag_plugin_prompt_default;
extern const ag_plugin_v2 ag_plugin_session_memory;
extern const ag_plugin_v2 ag_plugin_session_jsonl;
extern const ag_plugin_v2 ag_plugin_context_recall;
extern const ag_plugin_v2 ag_plugin_provider_openai;
extern const ag_plugin_v2 ag_plugin_provider_anthropic;
extern const ag_plugin_v2 ag_plugin_agent_react;
extern const ag_plugin_v2 ag_plugin_command_core;
extern const ag_plugin_v2 ag_plugin_checkpoints;
extern const ag_plugin_v2 ag_plugin_session_runtime;

typedef struct 核心环境 核心环境;

typedef struct 核心接口 {
    char 标识[64];
    const void *指针;
    struct 核心接口 *下一个;
} 核心接口;

typedef struct 核心清理 {
    ag_effect_fn 函数;
    void *用户;
    struct 核心清理 *下一个;
} 核心清理;

typedef struct 核心钩子 {
    char *事件;
    ag_hook_fn 函数;
    void *用户;
    struct 核心钩子 *下一个;
} 核心钩子;

typedef struct 核心子插件 {
    核心环境 *环境;
    const ag_plugin_v2 *插件;
    char 标识[进程调用_标识最大];
    核心接口 *接口表;
    核心清理 *清理表;
    核心钩子 *钩子表;
    bool 已应用;
    bool 外部;
    struct 核心子插件 *下一个;
} 核心子插件;

struct 核心环境 {
    pthread_mutex_t 锁;
    核心子插件 *插件表;
    核心子插件 **应用顺序;
    size_t 应用数量;
    远端调用者 调用者;
    远端服务环境 服务;
    插件传输 *传输;
    bool 远端已初始化;
    bool 已订阅生命周期;
    bool 正在停止;
};

static const ag_plugin_v2 *const 内置插件顺序[] = {
    &ag_plugin_agent_config,
    &ag_plugin_agent_domain,
    &ag_plugin_workspace,
    &ag_plugin_prompt_default,
    &ag_plugin_session_memory,
    &ag_plugin_session_jsonl,
    &ag_plugin_context_recall,
    &ag_plugin_provider_openai,
    &ag_plugin_provider_anthropic,
    &ag_plugin_agent_react,
    &ag_plugin_command_core,
    &ag_plugin_checkpoints,
    &ag_plugin_session_runtime,
};

/* ------------------------------------------------------------------ */
/* 上下文 shim                                                         */
/* ------------------------------------------------------------------ */

static 核心子插件 *取子插件(ag_context 上下文)
{
    return (核心子插件 *)(uintptr_t)上下文;
}

static 核心子插件 *查找子插件(核心环境 *环境, const char *标识)
{
    核心子插件 *结果 = NULL;
    if (!环境 || !标识) {
        return NULL;
    }
    pthread_mutex_lock(&环境->锁);
    for (核心子插件 *子 = 环境->插件表; 子; 子 = 子->下一个) {
        if (strcmp(子->标识, 标识) == 0) {
            结果 = 子;
            break;
        }
    }
    pthread_mutex_unlock(&环境->锁);
    return 结果;
}

static 核心子插件 *创建子插件(核心环境 *环境, const ag_plugin_v2 *插件,
                             const char *标识, bool 外部)
{
    核心子插件 *子 = calloc(1, sizeof(*子));
    if (!子) {
        return NULL;
    }
    子->环境 = 环境;
    子->插件 = 插件;
    复制字符串(子->标识, 标识, sizeof(子->标识));
    子->外部 = 外部;
    pthread_mutex_lock(&环境->锁);
    子->下一个 = 环境->插件表;
    环境->插件表 = 子;
    pthread_mutex_unlock(&环境->锁);
    return 子;
}

static const void *核心取接口(void *用户, const char *接口标识)
{
    核心环境 *环境 = (核心环境 *)用户;
    const void *结果 = NULL;
    if (!环境 || !接口标识) {
        return NULL;
    }
    pthread_mutex_lock(&环境->锁);
    for (核心子插件 *子 = 环境->插件表; 子 && !结果; 子 = 子->下一个) {
        for (核心接口 *接口 = 子->接口表; 接口; 接口 = 接口->下一个) {
            if (strcmp(接口->标识, 接口标识) == 0) {
                结果 = 接口->指针;
                break;
            }
        }
    }
    pthread_mutex_unlock(&环境->锁);
    return 结果;
}

static ag_context 核心取所有者(void *用户, const char *调用者)
{
    核心环境 *环境 = (核心环境 *)用户;
    if (!环境 || !调用者 || !*调用者) {
        return 0;
    }
    核心子插件 *子 = 查找子插件(环境, 调用者);
    if (!子) {
        子 = 创建子插件(环境, NULL, 调用者, true);
    }
    return (ag_context)(uintptr_t)子;
}

static bool 核心反向调用(void *用户, const char *调用者, const char *接口,
                         const char *方法, const void *请求, size_t 长度,
                         ag_buf *响应, ag_error *错误)
{
    核心环境 *环境 = (核心环境 *)用户;
    if (!环境 || !环境->传输) {
        设置错误(错误, AG_ERR_IO, "agent core transport is closed");
        return false;
    }
    /* 工具执行可能包含 ask_user 这种等待用户输入的调用，不能套用
     * 控制面 120 秒超时。这里在调用方线程等待，不占 SDK 分发线程。 */
    int 超时 = 120000;
    if (接口 && 方法 && strcmp(接口, "agent.tool") == 0 &&
        strcmp(方法, "execute") == 0) {
        超时 = 30 * 60 * 1000;
    }
    return 传输_调用(环境->传输, 调用者, 接口, 方法, 请求, 长度, 响应,
                     超时, 错误);
}

static bool 核心发送(void *状态, const char *目标, const char *接口,
                     const char *方法, const void *请求, size_t 长度,
                     ag_buf *响应, ag_error *错误)
{
    核心环境 *环境 = (核心环境 *)状态;
    if (!环境 || !环境->传输) {
        设置错误(错误, AG_ERR_IO, "agent core transport is closed");
        return false;
    }
    return 传输_调用(环境->传输, 目标, 接口, 方法, 请求, 长度, 响应,
                     120000, 错误);
}

void *取上下文插件用户(ag_context 上下文)
{
    核心子插件 *子 = 取子插件(上下文);
    return 子 && 子->插件 ? 子->插件->用户 : NULL;
}

const char *取上下文插件标识(ag_context 上下文)
{
    核心子插件 *子 = 取子插件(上下文);
    return 子 ? 子->标识 : NULL;
}

int 添加上下文接口(ag_context 上下文, const char *接口标识,
                   const void *接口, ag_error *错误)
{
    核心子插件 *子 = 取子插件(上下文);
    if (!子 || !接口标识 || !*接口标识 || !接口) {
        设置错误(错误, AG_ERR_INVALID, "invalid core interface");
        return AG_ERR_INVALID;
    }
    核心接口 *条目 = calloc(1, sizeof(*条目));
    if (!条目) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    复制字符串(条目->标识, 接口标识, sizeof(条目->标识));
    条目->指针 = 接口;
    pthread_mutex_lock(&子->环境->锁);
    条目->下一个 = 子->接口表;
    子->接口表 = 条目;
    pthread_mutex_unlock(&子->环境->锁);
    return AG_OK;
}

int 添加上下文清理(ag_context 上下文, ag_effect_fn 函数, void *用户,
                   ag_error *错误)
{
    核心子插件 *子 = 取子插件(上下文);
    if (!子 || !函数) {
        设置错误(错误, AG_ERR_INVALID, "invalid core cleanup");
        return AG_ERR_INVALID;
    }
    核心清理 *清理 = calloc(1, sizeof(*清理));
    if (!清理) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    清理->函数 = 函数;
    清理->用户 = 用户;
    pthread_mutex_lock(&子->环境->锁);
    清理->下一个 = 子->清理表;
    子->清理表 = 清理;
    pthread_mutex_unlock(&子->环境->锁);
    return AG_OK;
}

int 添加上下文钩子(ag_context 上下文, const char *事件, ag_hook_fn 钩子,
                   void *用户, ag_error *错误)
{
    核心子插件 *子 = 取子插件(上下文);
    if (!子 || !事件 || !钩子) {
        设置错误(错误, AG_ERR_INVALID, "invalid core hook");
        return AG_ERR_INVALID;
    }
    核心钩子 *条目 = calloc(1, sizeof(*条目));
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
    pthread_mutex_lock(&子->环境->锁);
    条目->下一个 = 子->钩子表;
    子->钩子表 = 条目;
    pthread_mutex_unlock(&子->环境->锁);
    return AG_OK;
}

int 添加上下文观察器(ag_context 上下文, const char *标识,
                     ag_trace_observe_fn 函数, void *用户, ag_error *错误)
{
    (void)上下文;
    (void)标识;
    (void)函数;
    (void)用户;
    设置错误(错误, AG_ERR_UNSUPPORTED,
             "core plugins do not register trace observers");
    return AG_ERR_UNSUPPORTED;
}

int 调用插件接口(ag_context 调用者, const char *需求ID, const char *接口标识,
                 ag_plugin_interface_call_fn 调用, void *用户,
                 ag_error *错误)
{
    核心子插件 *子 = 取子插件(调用者);
    if (!子 || !需求ID || !接口标识 || !调用) {
        设置错误(错误, AG_ERR_INVALID, "invalid core interface call");
        return AG_ERR_INVALID;
    }
    /* exact → 提供 解析。 */
    核心子插件 *提供者 = 查找子插件(子->环境, 需求ID);
    if (!提供者) {
        pthread_mutex_lock(&子->环境->锁);
        for (核心子插件 *候选 = 子->环境->插件表; 候选 && !提供者;
             候选 = 候选->下一个) {
            if (!候选->插件 || !候选->插件->提供) {
                continue;
            }
            for (size_t 索引 = 0; 候选->插件->提供[索引]; 索引++) {
                if (strcmp(候选->插件->提供[索引], 需求ID) == 0) {
                    提供者 = 候选;
                    break;
                }
            }
        }
        pthread_mutex_unlock(&子->环境->锁);
    }
    if (提供者) {
        const void *接口 = NULL;
        pthread_mutex_lock(&子->环境->锁);
        for (核心接口 *项 = 提供者->接口表; 项; 项 = 项->下一个) {
            if (strcmp(项->标识, 接口标识) == 0) {
                接口 = 项->指针;
                break;
            }
        }
        pthread_mutex_unlock(&子->环境->锁);
        if (接口) {
            return 调用(接口, 用户, 错误);
        }
    }
    /* 外部接口（mcp/runtime-tools 等）走通用方法转发。 */
    return 远端接口_调用(&子->环境->调用者, 需求ID, 接口标识, 调用, 用户,
                          错误);
}

static bool 事件需要外部(const char *事件)
{
    return strcmp(事件, AG_EVENT_FS_CHANGED) == 0 ||
           strcmp(事件, AG_EVENT_FS_RESTORED) == 0 ||
           strcmp(事件, AG_RUNTIME_SESSION_START_EVENT) == 0 ||
           strcmp(事件, AG_RUNTIME_SESSION_END_EVENT) == 0 ||
           strcmp(事件, AG_RUNTIME_SESSION_TURN_END_EVENT) == 0;
}

int 发出事件(ag_context 调用者, const char *事件, void *载荷,
             ag_error *错误)
{
    核心子插件 *子 = 取子插件(调用者);
    if (!子 || !事件 || !*事件) {
        设置错误(错误, AG_ERR_INVALID, "invalid core event");
        return AG_ERR_INVALID;
    }
    /* 先在本进程内分发钩子。 */
    核心环境 *环境 = 子->环境;
    核心钩子 *快照[64];
    size_t 数量 = 0;
    pthread_mutex_lock(&环境->锁);
    for (核心子插件 *插件 = 环境->插件表;
         插件 && 数量 < sizeof(快照) / sizeof(快照[0]);
         插件 = 插件->下一个) {
        for (核心钩子 *钩子 = 插件->钩子表;
             钩子 && 数量 < sizeof(快照) / sizeof(快照[0]);
             钩子 = 钩子->下一个) {
            if (strcmp(钩子->事件, 事件) == 0) {
                快照[数量++] = 钩子;
            }
        }
    }
    pthread_mutex_unlock(&环境->锁);
    bool 接受 = true;
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        ag_error 本地错误;
        清空错误(&本地错误);
        if (!快照[索引]->函数(快照[索引]->用户, 事件, 载荷, &本地错误)) {
            接受 = false;
        }
    }
    if (!事件需要外部(事件) || !环境->传输) {
        return 接受 ? AG_OK : AG_ERR_INVALID;
    }
    ag_buf 编码;
    初始化缓冲(&编码);
    ag_error 编码错误;
    清空错误(&编码错误);
    if (!远端钩子_编码(事件, 载荷, &编码, &编码错误)) {
        释放缓冲(&编码);
        return 编码错误.代码 ? 编码错误.代码 : AG_OK;
    }
    (void)传输_通知宿主(环境->传输, "plugin.host", 事件, 编码.数据,
                        编码.长度, &编码错误);
    释放缓冲(&编码);
    return 接受 ? AG_OK : AG_ERR_INVALID;
}

/* ------------------------------------------------------------------ */
/* 生命周期                                                            */
/* ------------------------------------------------------------------ */

static void 运行清理(核心子插件 *子)
{
    if (!子) {
        return;
    }
    for (;;) {
        核心清理 *清理 = NULL;
        pthread_mutex_lock(&子->环境->锁);
        清理 = 子->清理表;
        if (清理) {
            子->清理表 = 清理->下一个;
        }
        pthread_mutex_unlock(&子->环境->锁);
        if (!清理) {
            break;
        }
        if (清理->函数) {
            清理->函数(清理->用户);
        }
        free(清理);
    }
}

static void 释放子插件(核心子插件 *子)
{
    if (!子) {
        return;
    }
    核心接口 *接口 = 子->接口表;
    while (接口) {
        核心接口 *下一个 = 接口->下一个;
        free(接口);
        接口 = 下一个;
    }
    核心钩子 *钩子 = 子->钩子表;
    while (钩子) {
        核心钩子 *下一个 = 钩子->下一个;
        free(钩子->事件);
        free(钩子);
        钩子 = 下一个;
    }
    free(子);
}

static void 移除应用顺序项(核心环境 *环境, 核心子插件 *子)
{
    if (!环境 || !环境->应用顺序 || !子) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 环境->应用数量; 索引++) {
        if (环境->应用顺序[索引] == 子) {
            环境->应用顺序[索引] = NULL;
        }
    }
}

static void 从插件表摘除(核心环境 *环境, 核心子插件 *子)
{
    if (!环境 || !子) {
        return;
    }
    pthread_mutex_lock(&环境->锁);
    核心子插件 **游标 = &环境->插件表;
    while (*游标 && *游标 != 子) {
        游标 = &(*游标)->下一个;
    }
    if (*游标 == 子) {
        *游标 = 子->下一个;
    }
    pthread_mutex_unlock(&环境->锁);
}

static void 回滚应用(核心环境 *环境)
{
    if (!环境 || !环境->应用顺序) {
        return;
    }
    for (size_t 索引 = 环境->应用数量; 索引 > 0; 索引--) {
        核心子插件 *子 = 环境->应用顺序[索引 - 1];
        if (!子) {
            continue;
        }
        运行清理(子);
        从插件表摘除(环境, 子);
        释放子插件(子);
        环境->应用顺序[索引 - 1] = NULL;
    }
    free(环境->应用顺序);
    环境->应用顺序 = NULL;
    环境->应用数量 = 0;
}

static void 核心销毁(核心环境 *环境)
{
    if (!环境) {
        return;
    }
    for (size_t 索引 = 环境->应用数量; 索引 > 0; 索引--) {
        核心子插件 *子 = 环境->应用顺序[索引 - 1];
        if (子) {
            运行清理(子);
        }
    }
    free(环境->应用顺序);
    远端服务_销毁(&环境->服务);
    if (环境->远端已初始化) {
        远端调用者_销毁(&环境->调用者);
        环境->远端已初始化 = false;
    }
    pthread_mutex_lock(&环境->锁);
    核心子插件 *子 = 环境->插件表;
    环境->插件表 = NULL;
    pthread_mutex_unlock(&环境->锁);
    while (子) {
        核心子插件 *下一个 = 子->下一个;
        释放子插件(子);
        子 = 下一个;
    }
    pthread_mutex_destroy(&环境->锁);
    free(环境);
}

static int 核心应用(核心环境 *环境, const char *配置JSON, ag_error *错误)
{
    if (!环境) {
        设置错误(错误, AG_ERR_INVALID, "missing core environment");
        return AG_ERR_INVALID;
    }
    if (环境->应用顺序) {
        设置错误(错误, AG_ERR_BUSY, "core is already applied");
        return AG_ERR_BUSY;
    }
    size_t 总数 = sizeof(内置插件顺序) / sizeof(内置插件顺序[0]);
    环境->应用顺序 = calloc(总数, sizeof(*环境->应用顺序));
    if (!环境->应用顺序) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    for (size_t 索引 = 0; 索引 < 总数; 索引++) {
        const ag_plugin_v2 *插件 = 内置插件顺序[索引];
        核心子插件 *子 = 创建子插件(环境, 插件, 插件->标识, false);
        if (!子) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            回滚应用(环境);
            return AG_ERR_NOMEM;
        }
        环境->应用顺序[环境->应用数量++] = 子;
        const char *子配置 = "{}";
        if (strcmp(插件->标识, "workspace") == 0 &&
            配置JSON && *配置JSON) {
            子配置 = 配置JSON;
        }
        ag_error 子错误;
        清空错误(&子错误);
        int 结果码 = 插件->应用
                         ? 插件->应用((ag_context)(uintptr_t)子, 子配置,
                                      &子错误)
                         : AG_OK;
        if (结果码 != AG_OK) {
            if (错误) {
                *错误 = 子错误;
            }
            回滚应用(环境);
            return 结果码;
        }
        子->已应用 = true;
    }
    return AG_OK;
}

static void 核心插件停止(核心环境 *环境)
{
    if (!环境 || 环境->正在停止) {
        return;
    }
    环境->正在停止 = true;
    for (size_t 索引 = 环境->应用数量; 索引 > 0; 索引--) {
        运行清理(环境->应用顺序[索引 - 1]);
    }
}

/* ------------------------------------------------------------------ */
/* 进程入口                                                            */
/* ------------------------------------------------------------------ */

static bool 核心服务处理(void *用户, const char *调用者, const char *接口,
                        const char *方法, const void *主体, size_t 长度,
                        ag_buf *响应, ag_error *错误)
{
    核心环境 *环境 = (核心环境 *)用户;
    return 远端服务_分发(&环境->服务, 调用者, 接口, 方法, 主体, 长度,
                         响应, 错误) == AG_OK;
}

/* 宿主广播的插件停止事件：回收该插件注册的工具和清理链。 */
static bool 核心事件处理(void *用户, const char *调用者, const char *事件,
                        const void *主体, size_t 长度, ag_error *错误)
{
    (void)调用者;
    核心环境 *环境 = (核心环境 *)用户;
    if (!环境 || !事件) {
        return true;
    }
    /* trace：把工具进程的中途输出（process.output，且带 call_id）转发给
     * 对应 Agent 的增量缓冲。core 子插件不能直接注册观察器，由聚合插件这
     * 一层订阅观察器并转发。 */
    if (strcmp(事件, 进程方法_跟踪) == 0) {
        char *存储[5] = {0};
        ag_trace_event 跟踪;
        memset(&跟踪, 0, sizeof(跟踪));
        ag_error 解码错误;
        清空错误(&解码错误);
        if (进程跟踪_解码(主体, 长度, &跟踪, 存储, &解码错误) &&
            跟踪.类型 == AG_TRACE_PROCESS_OUTPUT && 跟踪.说明 &&
            *跟踪.说明 && 跟踪.数据 && 跟踪.数据长度) {
            ReAct追加工具输出(跟踪.说明, 跟踪.数据, 跟踪.数据长度);
        }
        for (size_t 索引 = 0; 索引 < 5; 索引++) {
            释放内存(存储[索引]);
        }
        return true;
    }
    if (strcmp(事件, AG_EVENT_PLUGIN_LIFECYCLE) != 0 ||
        !主体 || 长度 < sizeof(uint32_t)) {
        return true;
    }
    struct {
        uint32_t 状态;
        char 标识[进程调用_标识最大];
    } 载荷;
    if (长度 > sizeof(载荷)) {
        return true;
    }
    memset(&载荷, 0, sizeof(载荷));
    memcpy(&载荷, 主体, 长度);
    载荷.标识[sizeof(载荷.标识) - 1] = '\0';
    if (载荷.状态 != AG_PLUGIN_LIFECYCLE_UNLOADED &&
        载荷.状态 != AG_PLUGIN_LIFECYCLE_DISABLED) {
        return true;
    }
    核心子插件 *子 = 查找子插件(环境, 载荷.标识);
    if (!子) {
        return true;
    }
    pthread_mutex_lock(&环境->锁);
    核心子插件 **游标 = &环境->插件表;
    while (*游标 && *游标 != 子) {
        游标 = &(*游标)->下一个;
    }
    if (*游标 == 子) {
        *游标 = 子->下一个;
    }
    pthread_mutex_unlock(&环境->锁);
    移除应用顺序项(环境, 子);
    运行清理(子);
    释放子插件(子);
    (void)错误;
    return true;
}

static 核心环境 *核心当前环境;

static int 核心初始化通道(核心环境 *环境, 插件SDK *sdk, ag_error *错误)
{
    if (环境->传输) {
        return AG_OK;
    }
    const ag_plugin_v2 *插件 = ag_plugin_descriptor();
    const char *sdk标识 = 插件SDK_标识(sdk);
    if (!插件 || !插件->标识 || !sdk标识 ||
        strcmp(sdk标识, 插件->标识) != 0) {
        设置错误(错误, AG_ERR_INVALID, "agent core plugin id mismatch");
        return AG_ERR_INVALID;
    }
    if (传输_创建(sdk, 插件->标识, &环境->传输, 错误) != AG_OK) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    远端调用者_初始化(&环境->调用者, 环境,
                       (ag_context)(uintptr_t)环境, 核心发送, NULL);
    远端服务_初始化(&环境->服务, 环境, 核心取接口, 核心取所有者,
                    核心反向调用);
    环境->远端已初始化 = true;
    传输_设置事件处理(环境->传输, 核心事件处理, 环境);
    传输_注册接口(环境->传输, "agent.domain", 核心服务处理, 环境);
    传输_注册接口(环境->传输, "workspace", 核心服务处理, 环境);
    传输_注册接口(环境->传输, "agent.config", 核心服务处理, 环境);
    传输_注册接口(环境->传输, "session-runtime", 核心服务处理, 环境);
    /* 这些接口由 agent.core 内部子插件提供（checkpoints/jobs 等），
     * 但外部插件按接口标识调用时必须先经过传输表分发。 */
    传输_注册接口(环境->传输, "checkpoints", 核心服务处理, 环境);
    传输_注册接口(环境->传输, "jobs", 核心服务处理, 环境);
    传输_注册接口(环境->传输, "runtime-tools", 核心服务处理, 环境);
    传输_注册接口(环境->传输, "user-input", 核心服务处理, 环境);
    传输_注册接口(环境->传输, "device.control", 核心服务处理, 环境);
    传输_注册接口(环境->传输, "background.control", 核心服务处理, 环境);
    return AG_OK;
}

static int 核心SDK应用(插件SDK *sdk, void *用户, const char *配置JSON,
                      size_t 长度, ag_error *错误)
{
    (void)用户;
    (void)长度;
    核心环境 *环境 = 核心当前环境;
    if (!环境) {
        设置错误(错误, AG_ERR_INVALID, "missing core environment");
        return AG_ERR_INVALID;
    }
    int 结果码 = 核心初始化通道(环境, sdk, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    结果码 = 核心应用(环境, 配置JSON, 错误);
    if (结果码 == AG_OK) {
        传输_设置事件处理(环境->传输, 核心事件处理, 环境);
        传输_设置已启用(环境->传输, true);
    }
    return 结果码;
}

static int 核心SDK方法(插件SDK *sdk, void *用户, const 插件SDK调用 *调用,
                       ag_buf *回复, ag_error *错误)
{
    (void)sdk;
    (void)用户;
    核心环境 *环境 = 核心当前环境;
    if (!环境 || !环境->传输) {
        return AG_ERR_UNSUPPORTED;
    }
    bool 是事件 = false;
    return 传输_处理调用(环境->传输, 调用->调用者, 调用->接口,
                         调用->方法, 调用->主体, 调用->主体长度,
                         回复, &是事件, 错误);
}

static void 核心SDK钩子(插件SDK *sdk, void *用户, const char *事件,
                        const void *载荷, size_t 长度)
{
    (void)sdk;
    (void)用户;
    核心环境 *环境 = 核心当前环境;
    if (环境 && 环境->传输) {
        传输_分发钩子(环境->传输, 事件, 载荷, 长度);
    }
}

static void 核心SDK生命周期(插件SDK *sdk, void *用户, uint32_t 状态,
                            const char *标识)
{
    (void)sdk;
    (void)用户;
    核心环境 *环境 = 核心当前环境;
    if (环境 && 环境->传输) {
        传输_分发生命周期(环境->传输, 状态, 标识);
    }
}

static void 核心SDK空闲(插件SDK *sdk, void *用户)
{
    (void)用户;
    核心环境 *环境 = 核心当前环境;
    if (环境 && 环境->传输) {
        /* 宿主 ABI 47 起，插件自己的 ENABLED 不再自动投递；agent.core
         * 需要所有插件的生命周期来回收外部插件的工具/提示段/接口。
         * apply 期间条目尚未启用，订阅会被拒绝并在 3 次重试后放弃，
         * 所以等 ready 发出后的空闲回调里再订阅。 */
        if (传输_已启用(环境->传输) && !环境->已订阅生命周期) {
            环境->已订阅生命周期 = true;
            ag_error 错误;
            清空错误(&错误);
            (void)插件SDK_订阅生命周期(sdk, &错误);
        }
        (void)传输_泵边(环境->传输, 0);
    }
}

static void 核心SDK停止(插件SDK *sdk, void *用户)
{
    (void)sdk;
    (void)用户;
    核心环境 *环境 = 核心当前环境;
    if (环境) {
        核心插件停止(环境);
    }
}

static const 插件SDK选项 核心选项 = {
    .应用 = 核心SDK应用,
    .方法 = 核心SDK方法,
    .钩子 = 核心SDK钩子,
    .生命周期 = 核心SDK生命周期,
    .空闲 = 核心SDK空闲,
    .停止 = 核心SDK停止,
    .订阅观察者 = true,
};

AG_PLUGIN_API int 插件客户端_运行(const ag_process_plugin_host *宿主)
{
    const ag_plugin_v2 *插件 = ag_plugin_descriptor();
    if (!插件 || !插件->标识 || !*插件->标识) {
        fprintf(stderr, "agent_core: invalid plugin descriptor\n");
        return 1;
    }
    核心环境 *环境 = calloc(1, sizeof(*环境));
    if (!环境) {
        return 1;
    }
    pthread_mutex_init(&环境->锁, NULL);
    核心当前环境 = 环境;
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 插件SDK_运行(宿主, &核心选项, &错误);
    if (结果码 != 0 && 错误.消息[0]) {
        fprintf(stderr, "agent_core: %s\n", 错误.消息);
    }
    核心插件停止(环境);
    if (环境->传输) {
        传输_销毁(环境->传输);
        环境->传输 = NULL;
    }
    核心销毁(环境);
    核心当前环境 = NULL;
    return 结果码;
}

static int 聚合应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    (void)上下文;
    (void)配置JSON;
    (void)错误;
    return AG_ERR_UNSUPPORTED;
}

static const char *const 提供列表[] = {
    "agent.config",
    "agent.domain",
    "workspace",
    "prompt.default",
    "session.memory",
    "session.jsonl",
    "session.runtime",
    "provider.openai",
    "provider.anthropic",
    "agent.react",
    "command.core",
    "checkpoints",
    "context.recall",
    NULL,
};

static const char *const 可选依赖列表[] = {
    "mcp",
    "runtime-tools",
    "jobs",
    "skills",
    "user-input",
    NULL,
};

const ag_plugin_v2 ag_plugin_agent_core = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "agent.core",
    .名称 = "Agent core",
    .版本 = "1.0.0",
    .描述 = "Aggregate Agent domain process: config, domain, workspace, "
            "prompt, sessions, providers, loop, commands, checkpoints and "
            "context recall.",
    .配置模式JSON = "{\"type\":\"object\",\"properties\":{}}",
    .可选依赖 = 可选依赖列表,
    .提供 = 提供列表,
    .应用 = 聚合应用,
};
