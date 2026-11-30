#include "agent/kernel.h"
#include "domain.h"

#include "插件宿主/util.h"

#include <stdlib.h>
#include <string.h>

typedef struct memory_session {
    ag_message_list 消息列表;
} memory_session;

static ag_message_list *内存会话消息(void *状态)
{
    return &((memory_session *)状态)->消息列表;
}

static void 内存会话重置(void *状态)
{
    memory_session *会话 = (memory_session *)状态;
    重置消息列表(&会话->消息列表);
}

static void 内存会话销毁(void *状态)
{
    memory_session *会话 = (memory_session *)状态;
    if (会话) {
        释放消息列表(&会话->消息列表);
        free(会话);
    }
}

static ag_session *内存会话工厂(const ag_config *配置, ag_error *错误)
{
    (void)配置;
    memory_session *状态 = 分配清零内存(1, sizeof(*状态));
    ag_session *会话 = 分配清零内存(1, sizeof(*会话));
    if (!状态 || !会话) {
        free(状态);
        free(会话);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    初始化消息列表(&状态->消息列表);
    static const ag_session_ops 会话操作 = {
        .消息列表 = 内存会话消息,
        .重置 = 内存会话重置,
        .同步 = NULL,
        .销毁 = 内存会话销毁,
    };
    会话->操作 = &会话操作;
    会话->状态 = 状态;
    return 会话;
}

static int 内存会话插件应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    (void)配置JSON;
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    int 结果码 = 添加上下文会话工厂(域, "memory", 内存会话工厂, 错误);
    释放代理域(域);
    return 结果码;
}

const ag_plugin_v2 ag_plugin_session_memory = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "session.memory",
    .名称 = "In-memory session",
    .版本 = "2.0.0",
    .描述 = "Volatile message store for one agent session.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 代理域依赖,
    .应用 = 内存会话插件应用,
};
