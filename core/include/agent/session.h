#ifndef AGENT_SESSION_H
#define AGENT_SESSION_H

#include "agent/config.h"
#include "agent/domain_type.h"
#include "插件宿主/error.h"
#include "agent/plugin.h"
#include "agent/message.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AG_SESSION_ID_MAX 128
#define AG_SESSION_TITLE_MAX 256
#define AG_SESSION_TIME_MAX 64
#define AG_SESSION_FINGERPRINT_MAX 32

typedef struct ag_session_info {
    char 标识[AG_SESSION_ID_MAX];
    char 标题[AG_SESSION_TITLE_MAX];
    char 创建时间[AG_SESSION_TIME_MAX];
    char 指纹[AG_SESSION_FINGERPRINT_MAX];
    uint64_t 字节数;
    bool 当前;
} ag_session_info;

typedef struct ag_session_manager_ops {
    /* Allocates 列表 with 分配清零内存; 释放列表 frees it. */
    int (*列出)(void *状态, ag_session_info **列表, size_t *数量,
                ag_error *错误);
    /* Read-only session catalog for an explicit directory. */
    int (*列出目录)(void *状态, const char *目录,
                    ag_session_info **列表, size_t *数量,
                    ag_error *错误);
    void (*释放列表)(void *状态, ag_session_info *列表, size_t 数量);
    /* Creates a new empty active session; caller must rebuild the agent. */
    int (*创建)(void *状态, char *标识, size_t 容量, ag_error *错误);
    /* Switches the active session; caller must rebuild the agent. */
    int (*打开)(void *状态, const char *标识, ag_error *错误);
    /* Deletes a session; current selection is repaired by the plugin. */
    int (*删除)(void *状态, const char *标识, ag_error *错误);
    int (*重命名)(void *状态, const char *标识, const char *标题,
                  ag_error *错误);
    int (*当前)(void *状态, ag_session_info *信息, ag_error *错误);
    /* Active storage path used by checkpoint/branch plugins. */
    int (*当前会话路径)(void *状态, char *路径, size_t 容量,
                        ag_error *错误);
    /* Creates a new session in the same workspace from an existing JSONL
     * file, writes its title, and makes it current. */
    int (*从文件创建)(void *状态, const char *源文件, const char *标题,
                      char *标识, size_t 容量, ag_error *错误);
    /* Removes the last user turn; caller must rebuild the agent. */
    int (*截断最后一轮)(void *状态, const char *跳过内容, ag_error *错误);
    /* Renders the on-disk session log as {"messages":[...]} for UI clients.
     * 工作区 selects the store; 会话标识 may be empty to use the active log.
     * The returned string is allocated with malloc and freed by the caller. */
    char *(*历史JSON)(void *状态, const char *工作区, const char *会话标识,
                     ag_error *错误);
} ag_session_manager_ops;

typedef struct ag_session_manager {
    const ag_session_manager_ops *操作;
    void *状态;
} ag_session_manager;

typedef struct ag_session_ops {
    ag_message_list *(*消息列表)(void *状态);
    void (*重置)(void *状态);
    void (*同步)(void *状态);
    /* 已落盘消息的内容/元数据被修改，下一次同步必须整文件重写。 */
    void (*标记重写)(void *状态);
    int (*压缩)(void *状态, ag_error *错误);
    int (*分叉)(void *状态, const char *名称, char *输出, size_t 容量,
               ag_error *错误);
    void (*销毁)(void *状态);
    /* 可选：配置发布新快照后刷新会话内阈值。 */
    void (*设置配置)(void *状态, const ag_config *配置);
    /* 追加一条只进历史投影、不进模型上下文的界面事件（如 diff）。 */
    int (*追加界面事件)(void *状态, const char *JSON, ag_error *错误);
} ag_session_ops;

typedef struct ag_session {
    const ag_session_ops *操作;
    void *状态;
} ag_session;

typedef ag_session *(*ag_session_factory_fn)(const ag_config *配置,
                                               ag_error *错误);

#ifndef AGENT_DOMAIN_IMPL
int 添加上下文会话工厂(ag_agent_domain *域, const char *名称,
                                    ag_session_factory_fn 工厂,
                                    ag_error *错误);
int 添加上下文会话管理器(ag_agent_domain *域, const char *名称,
                                    const ag_session_manager_ops *操作,
                                    void *状态, ag_error *错误);
ag_session_manager *取会话管理器(ag_agent_domain *域, const char *名称);
/* Uses cfg->会话名称 when it names a manager, otherwise the first one. */
ag_session_manager *查找会话管理器(ag_agent_domain *域);
ag_session *创建会话(ag_agent_domain *域, const char *名称,
                                     ag_error *错误);
ag_session *创建会话带配置(ag_agent_domain *域, const char *名称,
                           const ag_config *配置, ag_error *错误);
const char *取会话插件标识(ag_agent_domain *域, const char *名称);
#endif

ag_message_list *取会话消息(ag_session *会话);
void 重置会话(ag_session *会话);
void 同步会话(ag_session *会话);
int 压缩会话(ag_session *会话, ag_error *错误);
int 分叉会话(ag_session *会话, const char *名称, char *输出,
             size_t 容量, ag_error *错误);
void 销毁会话(ag_session *会话);
void 设置会话配置(ag_session *会话, const ag_config *配置);

#ifdef __cplusplus
}
#endif

#endif
