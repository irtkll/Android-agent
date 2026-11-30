#include "agent/kernel.h"
#include "插件宿主/plugin_metadata.h"
#include "插件宿主/util.h"
#include "yyjson.h"

#include <string.h>

static const ag_tool_spec 回声工具表[] = {
    {
        .名称 = "echo_text",
        .描述 = "Return the given text unchanged. Example external plugin.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"text\":{\"type\":\"string\"}"
            "},\"required\":[\"text\"],\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
    },
};

static int 回声工具执行(void *状态, const char *参数, ag_tool_output *输出,
                        const ag_tool_exec *执行, ag_error *错误)
{
    (void)状态;
    (void)执行;
    yyjson_doc *文档 = yyjson_read(参数 ? 参数 : "{}", strlen(参数 ? 参数 : "{}"), 0);
    if (!文档 || !yyjson_is_obj(yyjson_doc_get_root(文档))) {
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_INVALID, "invalid arguments");
        return AG_ERR_INVALID;
    }
    yyjson_val *文本 = yyjson_obj_get(yyjson_doc_get_root(文档), "text");
    if (!文本 || !yyjson_is_str(文本)) {
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_INVALID, "missing text");
        return AG_ERR_INVALID;
    }
    const char *字符串 = yyjson_get_str(文本);
    size_t 长度 = yyjson_get_len(文本);
    char *副本 = 分配内存(长度 + 1);
    if (!副本) {
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    memcpy(副本, 字符串, 长度);
    副本[长度] = '\0';
    yyjson_doc_free(文档);
    输出->文本 = 副本;
    输出->是错误 = false;
    return AG_OK;
}

static int 回声插件应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    (void)配置JSON;
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    int 结果码 = 添加上下文工具(域, &回声工具表[0], 回声工具执行, NULL,
                               错误);
    释放代理域(域);
    return 结果码;
}

static const char *const 回声依赖[] = {"agent.domain", NULL};

static const ag_plugin_v2 ECHO_PLUGIN = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "example.echo",
    .名称 = "Echo",
    .版本 = "2.0.0",
    .描述 = "Example dynamically loaded plugin.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 回声依赖,
    .应用 = 回声插件应用,
};

const ag_plugin_v2 *ag_plugin_descriptor(void)
{
    return &ECHO_PLUGIN;
}

AG_PLUGIN_METADATA("example.echo")
