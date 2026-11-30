/* Agent 配置插件：把进程配置服务以插件接口暴露给能力插件和前端。
 *
 * 配置存储属于进程配置服务（core/src/config_service.c），不属于插件运行时；
 * 插件负责注册接口、在应用时补一份默认配置、维护配置检查，并在卸载时清理。 */
#include "agent/kernel.h"

#include "agent/config_service.h"
#include "插件宿主/util.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef struct 配置检查 {
    ag_agent_config_check_fn 函数;
    void *用户;
    struct 配置检查 *下一个;
} 配置检查;

typedef struct 代理配置状态 {
    ag_agent_config_binding 接口;
    pthread_mutex_t 锁;
    配置检查 *检查列表;
} 代理配置状态;

static const ag_config *代理配置读取(void *用户)
{
    (void)用户;
    return (const ag_config *)取进程配置();
}

static int 代理配置写入(void *用户, const ag_config *配置, ag_error *错误)
{
    代理配置状态 *状态 = (代理配置状态 *)用户;
    if (!状态 || !配置) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent config");
        return AG_ERR_INVALID;
    }
    const ag_config *旧配置 = (const ag_config *)取进程配置();
    pthread_mutex_lock(&状态->锁);
    for (配置检查 *检查 = 状态->检查列表; 检查; 检查 = 检查->下一个) {
        char 原因[256] = {0};
        if (!检查->函数(旧配置, 配置, 原因, sizeof(原因), 检查->用户)) {
            pthread_mutex_unlock(&状态->锁);
            设置错误(错误, AG_ERR_BUSY, "%s",
                     原因[0] ? 原因 : "config rejected");
            return AG_ERR_BUSY;
        }
    }
    pthread_mutex_unlock(&状态->锁);
    return 设置进程配置(配置, &代理配置操作, 错误);
}

static int 代理配置添加检查(void *用户, ag_agent_config_check_fn 检查,
                            void *检查用户, ag_error *错误)
{
    代理配置状态 *状态 = (代理配置状态 *)用户;
    if (!状态 || !检查) {
        设置错误(错误, AG_ERR_INVALID, "invalid config check");
        return AG_ERR_INVALID;
    }
    配置检查 *条目 = 分配清零内存(1, sizeof(*条目));
    if (!条目) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    条目->函数 = 检查;
    条目->用户 = 检查用户;
    pthread_mutex_lock(&状态->锁);
    条目->下一个 = 状态->检查列表;
    状态->检查列表 = 条目;
    pthread_mutex_unlock(&状态->锁);
    return AG_OK;
}

static void 代理配置移除检查(void *用户, void *检查用户)
{
    代理配置状态 *状态 = (代理配置状态 *)用户;
    if (!状态) {
        return;
    }
    pthread_mutex_lock(&状态->锁);
    配置检查 *前一个 = NULL;
    配置检查 *当前 = 状态->检查列表;
    while (当前) {
        配置检查 *下一个 = 当前->下一个;
        if (当前->用户 == 检查用户) {
            if (前一个) {
                前一个->下一个 = 下一个;
            } else {
                状态->检查列表 = 下一个;
            }
            free(当前);
        } else {
            前一个 = 当前;
        }
        当前 = 下一个;
    }
    pthread_mutex_unlock(&状态->锁);
}

static void 销毁代理配置状态(void *用户)
{
    代理配置状态 *状态 = (代理配置状态 *)用户;
    if (!状态) {
        return;
    }
    清除进程配置();
    配置检查 *检查 = 状态->检查列表;
    while (检查) {
        配置检查 *下一个 = 检查->下一个;
        free(检查);
        检查 = 下一个;
    }
    pthread_mutex_destroy(&状态->锁);
    free(状态);
}

static int 代理配置插件应用(ag_context 上下文, const char *配置JSON,
                             ag_error *错误)
{
    (void)配置JSON;
    if (!上下文) {
        设置错误(错误, AG_ERR_INVALID, "missing agent config context");
        return AG_ERR_INVALID;
    }
    if (!取进程配置()) {
        ag_config 配置;
        初始化配置(&配置);
        配置默认值(&配置);
        int 结果码 = 设置进程配置(&配置, &代理配置操作, 错误);
        释放配置(&配置);
        if (结果码 != AG_OK) {
            return 结果码;
        }
    }

    static const ag_agent_config_ops 操作 = {
        .取 = 代理配置读取,
        .设置 = 代理配置写入,
        .添加检查 = 代理配置添加检查,
        .移除检查 = 代理配置移除检查,
    };
    代理配置状态 *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (pthread_mutex_init(&状态->锁, NULL) != 0) {
        free(状态);
        设置错误(错误, AG_ERR_IO, "cannot initialize config lock");
        return AG_ERR_IO;
    }
    状态->接口.操作 = &操作;
    状态->接口.状态 = 状态;

    int 结果码 = 添加上下文清理(上下文, 销毁代理配置状态, 状态, 错误);
    if (结果码 != AG_OK) {
        pthread_mutex_destroy(&状态->锁);
        free(状态);
        return 结果码;
    }
    return 添加上下文接口(上下文, 代理配置接口标识, &状态->接口, 错误);
}

const ag_plugin_v2 ag_plugin_agent_config = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "agent.config",
    .名称 = "Agent config",
    .版本 = "1.0.0",
    .描述 = "Exposes the process-level Agent config through a plugin "
            "interface.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .应用 = 代理配置插件应用,
};
