#ifndef AGENT_BUILTIN_WORKSPACE_H
#define AGENT_BUILTIN_WORKSPACE_H

#include "agent/kernel.h"
#include "插件宿主/util.h"

#include <limits.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ag_workspace_ops {
    const char *(*路径)(void *状态);
    int (*设置路径)(void *状态, const char *路径, ag_error *错误);
} ag_workspace_ops;

typedef struct ag_workspace_binding {
    const ag_workspace_ops *操作;
    void *状态;
} ag_workspace_binding;

/* Plugins that cannot work without a workspace declare this dependency.
 * 依赖数组放在头里，插件模块各自持有只读副本。 */
static const char *const 工作区依赖[] = {
    "workspace", "agent.domain", "agent.config", NULL,
};

typedef struct 工作区路径参数 {
    char *输出;
    size_t 容量;
} 工作区路径参数;

typedef struct 工作区更新参数 {
    const char *路径;
} 工作区更新参数;

static inline int 工作区路径调用(const void *接口, void *用户,
                                  ag_error *错误)
{
    const ag_workspace_binding *绑定 = (const ag_workspace_binding *)接口;
    工作区路径参数 *参数 = (工作区路径参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->路径 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "workspace interface unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    const char *路径 = 绑定->操作->路径(绑定->状态);
    if (!路径 || !*路径) {
        路径 = ".";
    }
    if (复制字符串(参数->输出, 路径, 参数->容量) >= 参数->容量) {
        设置错误(错误, AG_ERR_LIMIT, "workspace path too long");
        return AG_ERR_LIMIT;
    }
    return AG_OK;
}

static inline int 工作区更新调用(const void *接口, void *用户,
                                  ag_error *错误)
{
    const ag_workspace_binding *绑定 = (const ag_workspace_binding *)接口;
    工作区更新参数 *参数 = (工作区更新参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->设置路径 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "workspace interface does not support path updates");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->设置路径(绑定->状态, 参数->路径, 错误);
}

static inline const char *内置工作区(ag_context 调用者)
{
    static _Thread_local char 缓冲[PATH_MAX];
    if (!调用者) {
        return ".";
    }
    工作区路径参数 参数 = {.输出 = 缓冲, .容量 = sizeof(缓冲)};
    ag_error 错误;
    清空错误(&错误);
    if (调用插件接口(调用者, "workspace", "workspace",
                     工作区路径调用, &参数, &错误) != AG_OK) {
        复制字符串(缓冲, ".", sizeof(缓冲));
    }
    return 缓冲;
}

static inline int 更新工作区(ag_context 调用者, const char *路径,
                             ag_error *错误)
{
    if (!调用者) {
        设置错误(错误, AG_ERR_INVALID, "missing workspace caller");
        return AG_ERR_INVALID;
    }
    工作区更新参数 参数 = {.路径 = 路径};
    return 调用插件接口(调用者, "workspace", "workspace",
                        工作区更新调用, &参数, 错误);
}

#ifdef __cplusplus
}
#endif

#endif
