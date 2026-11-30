/* 工作区服务：把运行时工作区作为普通服务提供给其他插件。 */
#include "agent/kernel.h"

#include "插件宿主/util.h"
#include "agent/workspace.h"
#include "yyjson.h"

#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef struct workspace_state {
    pthread_mutex_t 锁;
    bool 锁已就绪;
    char *路径;
    ag_workspace_binding 接口;
} workspace_state;

static const char *服务路径(void *用户)
{
    static _Thread_local char 缓冲[PATH_MAX];
    workspace_state *状态 = (workspace_state *)用户;
    if (!状态) {
        复制字符串(缓冲, ".", sizeof(缓冲));
        return 缓冲;
    }
    if (状态->锁已就绪) {
        pthread_mutex_lock(&状态->锁);
    }
    if (状态->路径 && *状态->路径) {
        复制字符串(缓冲, 状态->路径, sizeof(缓冲));
    } else {
        复制字符串(缓冲, ".", sizeof(缓冲));
    }
    if (状态->锁已就绪) {
        pthread_mutex_unlock(&状态->锁);
    }
    return 缓冲;
}

static int 设置路径(void *用户, const char *路径, ag_error *错误)
{
    workspace_state *状态 = (workspace_state *)用户;
    if (!状态 || !路径 || !*路径) {
        设置错误(错误, AG_ERR_INVALID, "invalid workspace path");
        return AG_ERR_INVALID;
    }
    char 真实[PATH_MAX];
    if (!realpath(路径, 真实)) {
        设置错误(错误, AG_ERR_IO, "workspace unavailable: %s", 路径);
        return AG_ERR_IO;
    }
    char *副本 = 复制文本(真实);
    if (!副本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (状态->锁已就绪) {
        pthread_mutex_lock(&状态->锁);
    }
    char *旧路径 = 状态->路径;
    状态->路径 = 副本;
    if (状态->锁已就绪) {
        pthread_mutex_unlock(&状态->锁);
    }
    free(旧路径);
    return AG_OK;
}

static void 销毁工作区(void *用户)
{
    workspace_state *状态 = (workspace_state *)用户;
    if (!状态) {
        return;
    }
    if (状态->锁已就绪) {
        pthread_mutex_lock(&状态->锁);
    }
    char *路径 = 状态->路径;
    状态->路径 = NULL;
    if (状态->锁已就绪) {
        pthread_mutex_unlock(&状态->锁);
        pthread_mutex_destroy(&状态->锁);
    }
    free(路径);
    free(状态);
}

static int 工作区插件应用(ag_context 上下文, const char *配置JSON,
                           ag_error *错误)
{
    const char *来源 = ".";
    yyjson_doc *文档 = NULL;
    if (配置JSON && *配置JSON) {
        文档 = yyjson_read(配置JSON, strlen(配置JSON), 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            yyjson_val *路径 = yyjson_obj_get(根, "path");
            if (yyjson_is_str(路径) && *yyjson_get_str(路径)) {
                来源 = yyjson_get_str(路径);
            }
        }
    }
    workspace_state *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        if (文档) {
            yyjson_doc_free(文档);
        }
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (pthread_mutex_init(&状态->锁, NULL) != 0) {
        free(状态);
        if (文档) {
            yyjson_doc_free(文档);
        }
        设置错误(错误, AG_ERR_IO, "cannot initialize workspace lock");
        return AG_ERR_IO;
    }
    状态->锁已就绪 = true;
    状态->路径 = 复制文本(来源);
    if (!状态->路径) {
        pthread_mutex_destroy(&状态->锁);
        free(状态);
        if (文档) {
            yyjson_doc_free(文档);
        }
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (文档) {
        yyjson_doc_free(文档);
    }
    static const ag_workspace_ops 操作 = {
        .路径 = 服务路径,
        .设置路径 = 设置路径,
    };
    状态->接口.操作 = &操作;
    状态->接口.状态 = 状态;
    int 结果码 = 添加上下文清理(上下文, 销毁工作区, 状态, 错误);
    if (结果码 != AG_OK) {
        销毁工作区(状态);
        return 结果码;
    }
    return 添加上下文接口(上下文, "workspace", &状态->接口, 错误);
}

const ag_plugin_v2 ag_plugin_workspace = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "workspace",
    .名称 = "Workspace service",
    .版本 = "1.0.0",
    .描述 = "Provides the runtime workspace path as a generic service.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},"
        "\"additionalProperties\":true}",
    .依赖 = NULL,
    .应用 = 工作区插件应用,
};
