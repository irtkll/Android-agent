#ifndef AGENT_BUILTIN_SESSION_RUNTIME_H
#define AGENT_BUILTIN_SESSION_RUNTIME_H

#include "agent/agent.h"
#include "agent/host_api.h"
#include "插件宿主/error.h"
#include "agent/plugin.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AG_RUNTIME_SESSION_START_EVENT "session/runtime-start"
#define AG_RUNTIME_SESSION_END_EVENT "session/runtime-end"
#define AG_RUNTIME_SESSION_TURN_END_EVENT "session/turn-complete"

/* 会话槽创建/丢弃后广播；MCP/observe 等按工作区或会话懒加载的资源
 * 监听它，在会话结束事件里释放对应子进程和工具表。 */
typedef struct ag_runtime_session_event {
    const char *工作区;
    const char *会话标识;
} ag_runtime_session_event;

/* 每一轮正式回合结束后广播给外部事件订阅者；团队等多个会话编排插件
 * 用它事件驱动地处理收件箱和任务流转，不轮询会话状态。 */
typedef struct ag_runtime_session_turn_event {
    const char *工作区;
    const char *会话标识;
    int 结果码;
    bool 模型结束;
    const char *错误消息;
} ag_runtime_session_turn_event;

/* 每个会话槽一套 Agent/Session 的并发运行时。
 *
 * 插件只管理“会话槽”的生命周期和线程，不关心 UI、JNI 或事件格式；
 * 组合根通过回调接收带会话标识的事件、授权请求和回合完成通知。
 * 工作区与会话路径随槽保存，因此同一进程内不同工作区可以并行运行。 */
typedef struct ag_runtime_callbacks {
    void *用户;
    void (*事件)(void *用户, const char *会话标识, const ag_event *事件);
    bool (*授权)(void *用户, const char *会话标识,
                 const ag_tool_spec *工具, const char *参数JSON,
                 char *用户消息, size_t 消息容量);
    void (*完成)(void *用户, const char *会话标识, int 结果码,
                 const char *错误消息, bool 模型结束);
} ag_runtime_callbacks;

typedef struct ag_session_runtime_ops {
    int (*设置回调)(void *状态, const ag_runtime_callbacks *回调,
                    ag_error *错误);
    /* 解析工作区和会话文件路径，确保槽内已经创建 Agent。重复调用不重建。 */
    int (*确保会话)(void *状态, const char *工作区, const char *会话标识,
                    const char *会话路径, ag_error *错误);
    /* 异步启动一轮；同一槽同时只允许一轮。 */
    int (*启动回合)(void *状态, const char *工作区, const char *会话标识,
                    const char *文本, const ag_attachment *附件,
                    size_t 附件数量, ag_error *错误);
    void (*取消)(void *状态, const char *工作区, const char *会话标识);
    bool (*运行中)(void *状态, const char *工作区, const char *会话标识);
    bool (*任意运行中)(void *状态);
    ag_agent *(*代理)(void *状态, const char *工作区,
                      const char *会话标识);
    /* 与 代理() 成对调用；借用期间 丢弃会话 只标记，不释放槽。 */
    void (*释放代理)(void *状态, const char *工作区,
                     const char *会话标识);
    int (*丢弃会话)(void *状态, const char *工作区, const char *会话标识,
                    ag_error *错误);
    /* 会话级模型档案：每个会话独立选择全局模型档案，可选思考强度覆盖。 */
    int (*读取模型配置)(void *状态, const char *工作区,
                        const char *会话标识, char *档案, size_t 档案容量,
                        char *思考强度, size_t 思考容量, ag_error *错误);
    int (*设置模型配置)(void *状态, const char *工作区,
                        const char *会话标识, const char *档案,
                        const char *思考强度, ag_error *错误);
    int (*删除模型配置)(void *状态, const char *工作区,
                        const char *会话标识, ag_error *错误);
    /* 配置变化后丢弃所有空闲 Agent；有任务运行中时返回 AG_ERR_BUSY。 */
    int (*重建空闲)(void *状态, ag_error *错误);
    size_t (*槽数量)(void *状态);
    /* 内部/团队会话：跳过 UI 聊天流事件与完成回调，但仍保留授权回调，
     * 回合结束通过 AG_RUNTIME_SESSION_TURN_END_EVENT 通知编排插件。 */
    int (*设置内部)(void *状态, const char *工作区, const char *会话标识,
                    bool 内部, ag_error *错误);

    /* 进程归属：Shell/MCP 子进程登记根 PID，文件监听按父进程链反查会话。 */
    int (*注册进程)(void *状态, const char *工作区, const char *会话标识,
                    int 进程);
    void (*注销进程)(void *状态, const char *工作区, int 进程);
    bool (*查找进程会话)(void *状态, const char *工作区, int 进程,
                         char *会话标识, size_t 容量);

    /* 把 diff 等界面事件追加到指定会话日志（不进入模型上下文）。 */
    int (*追加界面事件)(void *状态, const char *工作区, const char *会话标识,
                        const char *JSON, ag_error *错误);

    /* 列出本会话的后台工具调用，供 UI 后台任务面板展示。返回 JSON 数组
     * 字符串，调用方 free。 */
    char *(*工具任务列表)(void *状态, const char *工作区,
                          const char *会话标识, ag_error *错误);
} ag_session_runtime_ops;

typedef struct ag_session_runtime_binding {
    const ag_session_runtime_ops *操作;
    void *状态;
} ag_session_runtime_binding;

/* 在调用方插件的定向使用门内执行一次运行时操作；回调返回后绑定失效。 */
typedef int (*ag_session_runtime_call_fn)(
    const ag_session_runtime_ops *操作, void *状态, void *用户,
    ag_error *错误);

typedef struct 会话运行时调用参数 {
    ag_session_runtime_call_fn 调用;
    void *用户;
} 会话运行时调用参数;

static inline int 会话运行时转发(const void *接口, void *用户,
                                 ag_error *错误)
{
    const ag_session_runtime_binding *绑定 =
        (const ag_session_runtime_binding *)接口;
    会话运行时调用参数 *参数 = (会话运行时调用参数 *)用户;
    if (!绑定 || !绑定->操作 || !参数 || !参数->调用) {
        设置错误(错误, AG_ERR_INVALID, "invalid session runtime interface");
        return AG_ERR_INVALID;
    }
    return 参数->调用(绑定->操作, 绑定->状态, 参数->用户, 错误);
}

static inline int 调用会话运行时(ag_context 调用者,
                                 ag_session_runtime_call_fn 调用, void *用户,
                                 ag_error *错误)
{
    if (!调用者 || !调用) {
        设置错误(错误, AG_ERR_INVALID, "session runtime requires a plugin");
        return AG_ERR_INVALID;
    }
    会话运行时调用参数 参数 = {.调用 = 调用, .用户 = 用户};
    return 调用插件接口(调用者, "session.runtime",
                         "session-runtime", 会话运行时转发, &参数, 错误);
}

extern const ag_plugin_v2 ag_plugin_session_runtime;

#ifdef __cplusplus
}
#endif

#endif
