/* frontend.android 的方法分发。保持一个入口，具体域由各自模块实现。 */
#include "frontend_internal.h"

#include "agent/workspace.h"
#include "frontend_ui_catalog.h"

#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef AGENT_BUILD_ID
#define AGENT_BUILD_ID "0"
#endif

void 处理初始化(uint64_t 标识, yyjson_val *参数);
void 处理发送(uint64_t 标识, yyjson_val *参数);

static char *生成列表JSON(const char *类型)
{
    if (strcmp(类型, "sessions") == 0) {
        return 生成会话列表JSON();
    }
    if (strcmp(类型, "branches") == 0 ||
        strcmp(类型, "checkpoints") == 0) {
        return 前端检查点列表JSON(类型);
    }
    return 从会话列表生成JSON(NULL, 0);
}

/* ---------- 工作区与插件加载 ---------- */


void 处理方法(uint64_t 标识, const char *方法,
                      yyjson_val *参数)
{
    if (!方法) {
        回复错误(标识, "missing method");
        return;
    }
    if (strcmp(方法, "version") == 0) {
        回复字符串(标识, AGENT_BUILD_ID);
        return;
    }
    if (strcmp(方法, "reasoning_options") == 0) {
        char *JSON = 生成思考档位JSON(参数);
        if (JSON) {
            回复字符串(标识, JSON);
            free(JSON);
        } else {
            回复错误(标识, "out of memory");
        }
        return;
    }
    if (strcmp(方法, "init") == 0) {
        处理初始化(标识, 参数);
    } else if (strcmp(方法, "attach") == 0) {
        if (!前端.已初始化) {
            处理初始化(标识, 参数);
            return;
        }
        const char *目录 = 取字符串(参数, "directory");
        const char *工作区 = 取字符串(参数, "workspace");
        if (目录 && *目录) {
            snprintf(前端.配置路径, sizeof(前端.配置路径),
                     "%s/config.json", 目录);
        }
        if (工作区 && *工作区) {
            snprintf(前端.工作区, sizeof(前端.工作区), "%s", 工作区);
        }
        ag_error 附着错误;
        清空错误(&附着错误);
        if (!前端.工作区[0] || !创建目录(前端.工作区, &附着错误)) {
            回复布尔(标识, false);
            return;
        }
        /* attach 到已存活的宿主时必须做与 init 相同的重载：否则 UI 按新
         * 工作区读历史，而工具/Session 仍写旧目录。 */
        释放配置(&前端.配置);
        加载运行配置();
        if (设置代理配置(前端.上下文, &前端.配置, &附着错误) != AG_OK) {
            /* 有回合在跑时延迟到回合结束再应用，但工作区仍要更新。 */
            atomic_store(&前端.配置待重载, true);
        }
        bool 附着 = 更新工作区(前端.上下文, 前端.工作区,
                               &附着错误) == AG_OK;
        if (附着) {
            确保活动会话();
        }
        回复布尔(标识, 附着);
    } else if (strcmp(方法, "send") == 0) {
        处理发送(标识, 参数);
    } else if (strcmp(方法, "cancel") == 0) {
        if (前端.活动会话[0]) {
            运行时取消(前端.工作区, 前端.活动会话);
        }
        回复布尔(标识, true);
    } else if (strcmp(方法, "busy") == 0) {
        回复布尔(标识, 会话运行中(前端.活动会话));
    } else if (strcmp(方法, "session_running") == 0) {
        回复布尔(标识, 会话运行中(取字符串(参数, "id")));
    } else if (strcmp(方法, "config") == 0) {
        处理配置(标识);
    } else if (strcmp(方法, "apply_config") == 0) {
        处理应用配置(标识, 参数);
    } else if (strcmp(方法, "plugins") == 0) {
        char *JSON = 生成插件JSON();
        回复字符串(标识, JSON);
        free(JSON);
    } else if (strcmp(方法, "ui_components") == 0) {
        char *JSON = 前端界面组件JSON();
        回复字符串(标识, JSON);
        free(JSON);
    } else if (strcmp(方法, "device_tool") == 0) {
        处理设备工具(标识, 参数);
    } else if (strcmp(方法, "set_plugin_enabled_result") == 0) {
        处理插件开关结果(标识, 参数);
    } else if (strcmp(方法, "reload_plugin_result") == 0) {
        处理插件配置结果(标识, 参数);
    } else if (strcmp(方法, "plugin_config_result") == 0) {
        处理插件配置查询(标识, 参数);
    } else if (strcmp(方法, "session_model") == 0) {
        处理模型(标识, 参数);
    } else if (strcmp(方法, "set_session_model") == 0) {
        const char *会话 = 取字符串(参数, "id");
        const char *档案 = 取字符串(参数, "profile");
        const char *思考 = 取字符串(参数, "reasoning_effort");
        if (!会话 || !档案) {
            回复布尔(标识, false);
            return;
        }
        ag_error 错误;
        清空错误(&错误);
        回复布尔(标识, 运行时设置模型配置(
                          前端.工作区, 会话, 档案,
                          思考 && *思考 ? 思考 : NULL,
                          &错误) == AG_OK);
    } else if (strcmp(方法, "history") == 0) {
        if (!确保活动会话()) {
            回复错误(标识, "session unavailable");
            return;
        }
        char *JSON = 生成历史JSON();
        回复字符串(标识, JSON);
        free(JSON);
    } else if (strcmp(方法, "current_session") == 0) {
        处理当前会话(标识);
    } else if (strcmp(方法, "new_chat") == 0 ||
               strcmp(方法, "open_session") == 0 ||
               strcmp(方法, "delete_session") == 0 ||
               strcmp(方法, "rename_session") == 0) {
        处理会话操作(标识, 方法, 参数);
    } else if (strcmp(方法, "set_workspace") == 0) {
        处理工作区(标识, 参数);
    } else if (strcmp(方法, "workspace_info") == 0) {
        回复工作区信息(标识);
    } else if (strcmp(方法, "drop_last_turn") == 0) {
        处理丢弃回合(标识, 参数);
    } else if (strcmp(方法, "workspace_sessions") == 0) {
        处理会话目录(标识, 参数);
    } else if (strcmp(方法, "list") == 0) {
        const char *类型 = 取字符串(参数, "kind");
        char *JSON = 生成列表JSON(类型 ? 类型 : "sessions");
        回复字符串(标识, JSON);
        free(JSON);
    } else if (strcmp(方法, "jobs") == 0 ||
               strcmp(方法, "job_output") == 0 ||
               strcmp(方法, "job_kill") == 0) {
        前端处理作业(标识, 方法, 参数);
    } else if (strcmp(方法, "tool_tasks") == 0) {
        ag_error 任务错误;
        清空错误(&任务错误);
        char *JSON = 运行时工具任务列表(前端.工作区, 前端.活动会话,
                                        &任务错误);
        if (JSON) {
            回复字符串(标识, JSON);
            free(JSON);
        } else {
            回复字符串(标识, "[]");
        }
    } else if (strcmp(方法, "command") == 0) {
        处理命令(标识, 参数);
    } else if (strcmp(方法, "shutdown") == 0) {
        回复布尔(标识, true);
        atomic_store(&前端.运行中, false);
        shutdown(前端.套接字, SHUT_RDWR);
        /* 只退出 runner 会留下父宿主和插件；App 要求关闭时通知宿主优雅
         * 收尾。SIGKILL 会跳过会话落盘/子进程回收，这里只用 SIGTERM；
         * App 侧 nativeShutdown 会在等待超时后兜底强杀。 */
        pid_t 宿主 = getppid();
        if (宿主 > 1) {
            kill(宿主, SIGTERM);
        }
        _exit(0);
    } else {
        回复错误(标识, "unknown method");
    }
}

/* ---------- 线程 ---------- */

