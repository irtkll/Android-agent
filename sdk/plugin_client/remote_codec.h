/* 进程间接口编解码。
 *
 * 宿主只转发 (插件 ID, 接口, 方法, 字节)；Agent 域、工具、工作区、配置、
 * 会话和会话运行时的 JSON 编码只存在于这里和 agent.core/插件客户端。
 * 同一个分发器同时用于 SDK 客户端进程和 agent.core 聚合进程：前者把
 * 编解码结果送过宿主，后者直接调用本进程的接口绑定。 */
#ifndef AGENT_PLUGIN_REMOTE_CODEC_H
#define AGENT_PLUGIN_REMOTE_CODEC_H

#include "agent/agent.h"
#include "agent/config.h"
#include "agent/domain.h"
#include "agent/events.h"
#include "agent/host_api.h"
#include "插件宿主/error.h"
#include "插件宿主/process_protocol.h"
#include "agent/tools.h"
#include "插件宿主/util.h"
#include "agent/jobs.h"
#include "agent/runtime_tools.h"
#include "agent/session_runtime.h"
#include "agent/user_input.h"
#include "agent/workspace.h"

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 客户端调用通道：由插件客户端或 agent.core 聚合插件提供。 */
typedef struct 远端调用者 {
    void *状态;
    ag_context 上下文;
    bool (*发送)(void *状态, const char *目标, const char *接口,
                 const char *方法, const void *请求, size_t 长度,
                 ag_buf *响应, ag_error *错误);
    /* 注册远端工具回调；由插件客户端实现。聚合插件不调用远端添加工具。 */
    bool (*注册工具回调)(void *状态, const ag_tool_spec *规格,
                       ag_tool_execute_fn 执行, void *用户,
                       uint32_t *回调标识, ag_error *错误);
    pthread_mutex_t 配置锁;
    ag_config *配置;
    void *配置回收;
    char *配置快照;
    size_t 配置快照长度;
    void *代理表;
    bool 有运行时回调;
    ag_runtime_callbacks 运行时回调;
    /* 动态提示段：回调函数只存在于插件进程，agent.core 通过
     * "agent.prompt" 反向调用按标识取文本。 */
    void *动态提示表;
    uint64_t 下一动态提示;
    pthread_mutex_t 动态提示锁;
    bool 动态提示接口已注册;
} 远端调用者;

void 远端调用者_初始化(远端调用者 *调用者, void *状态, ag_context 上下文,
                       bool (*发送)(void *, const char *, const char *,
                                    const char *, const void *, size_t,
                                    ag_buf *, ag_error *),
                       bool (*注册工具回调)(void *, const ag_tool_spec *,
                                          ag_tool_execute_fn, void *,
                                          uint32_t *, ag_error *));
void 远端调用者_销毁(远端调用者 *调用者);
/* 构造接口绑定并执行一次 调用回调；绑定只在回调期间有效。 */
int 远端接口_调用(远端调用者 *调用者, const char *需求ID,
                  const char *接口标识,
                  ag_plugin_interface_call_fn 调用, void *用户,
                  ag_error *错误);
/* 远端配置的本地缓存；配置更新时旧对象延迟回收。 */
const ag_config *远端配置_取(远端调用者 *调用者);

/* 服务端：处理一次入站调用。主体/长度为 NULL 时视为空对象。 */
typedef struct 远端服务环境 {
    void *用户;
    const void *(*取接口)(void *用户, const char *接口标识);
    /* 为外部插件创建一个可长期使用的所有者上下文（工具归属/配置读取）。 */
    ag_context (*取所有者)(void *用户, const char *调用者标识);
    /* 向发起调用的插件发送反向调用（会话事件、授权、工具执行）。 */
    bool (*反向调用)(void *用户, const char *调用者, const char *接口,
                     const char *方法, const void *请求, size_t 长度,
                     ag_buf *响应, ag_error *错误);
    char 回调调用者[进程调用_标识最大];
    uint64_t 下一代理;
    void *代理表;
    void *工具列表;
} 远端服务环境;

void 远端服务_初始化(远端服务环境 *环境, void *用户,
                    const void *(*取接口)(void *, const char *),
                    ag_context (*取所有者)(void *, const char *),
                    bool (*反向调用)(void *, const char *, const char *,
                                     const char *, const void *, size_t,
                                     ag_buf *, ag_error *));
void 远端服务_销毁(远端服务环境 *环境);
int 远端服务_分发(远端服务环境 *环境, const char *调用者, const char *接口,
                  const char *方法, const void *主体, size_t 长度,
                  ag_buf *响应, ag_error *错误);

/* 反向会话回调（客户端侧解码后调用本地 ag_runtime_callbacks）。 */
int 远端会话回调_分发(远端调用者 *调用者, const char *方法,
                     const void *主体, size_t 长度, ag_buf *响应,
                     ag_error *错误);

/* agent.core 组装系统提示时反向调用插件注册的动态提示段。 */
int 远端提示_分发(远端调用者 *调用者, const char *方法,
                 const void *主体, size_t 长度, ag_buf *响应,
                 ag_error *错误);

/* 钩子事件载荷编码/解码；未知事件按 NULL 载荷处理。 */
typedef struct 远端钩子载荷 {
    ag_runtime_session_event 会话;
    ag_runtime_session_turn_event 回合完成;
    ag_fs_change_event 变化;
    ag_restore_event 恢复;
    char *字段[8];
} 远端钩子载荷;

bool 远端钩子_编码(const char *事件, const void *载荷, ag_buf *输出,
                   ag_error *错误);
bool 远端钩子_解码(const char *事件, const void *主体, size_t 长度,
                   void *载荷存储, void **载荷, ag_error *错误);
void 远端钩子载荷_释放(远端钩子载荷 *载荷);

#ifdef __cplusplus
}
#endif

#endif
