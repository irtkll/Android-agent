/* 测试插件：返回 agent.domain 当前组装出的完整提示文本。
 * 用来验证外部插件注册的动态提示段能跨进程出现在系统提示里。 */
#include "agent/domain.h"
#include "agent/host_api.h"
#include "agent/plugin.h"
#include "agent/prompt.h"
#include "agent/runtime.h"
#include "agent/tools.h"
#include "插件宿主/plugin_metadata.h"
#include "插件宿主/util.h"
#include "yyjson.h"

#include <stdlib.h>
#include <string.h>

static int 提示探针执行(void *用户, const char *参数JSON,
                       ag_tool_output *输出, const ag_tool_exec *执行,
                       ag_error *错误)
{
    (void)用户;
    if (!执行 || !执行->插件上下文) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "missing plugin context");
        return AG_ERR_UNSUPPORTED;
    }
    /* 可选 workspace/session 参数用于在测试里模拟某个会话线程的运行时
     * 上下文，验证带上下文动态提示段按会话装配。 */
    ag_runtime_context 旧运行时;
    bool 有旧运行时 = 取线程运行时() != NULL;
    if (有旧运行时) {
        旧运行时 = *取线程运行时();
    }
    bool 已设置 = false;
    if (参数JSON && *参数JSON) {
        yyjson_doc *文档 = yyjson_read(参数JSON, strlen(参数JSON), 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            yyjson_val *工作区值 = yyjson_obj_get(根, "workspace");
            yyjson_val *会话值 = yyjson_obj_get(根, "session");
            const char *工作区 =
                yyjson_is_str(工作区值) ? yyjson_get_str(工作区值) : NULL;
            const char *会话 =
                yyjson_is_str(会话值) ? yyjson_get_str(会话值) : NULL;
            if (工作区 && *工作区) {
                ag_runtime_context 运行时;
                memset(&运行时, 0, sizeof(运行时));
                复制字符串(运行时.工作区, 工作区, sizeof(运行时.工作区));
                复制字符串(运行时.会话标识, 会话 ? 会话 : "",
                           sizeof(运行时.会话标识));
                ag_error 设置错误信息;
                清空错误(&设置错误信息);
                已设置 = 设置线程运行时(&运行时, &设置错误信息) == AG_OK;
            }
            yyjson_doc_free(文档);
        }
    }
    ag_agent_domain *域 = 获取代理域(执行->插件上下文, 错误);
    if (!域) {
        if (已设置) {
            清除线程运行时();
        }
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    char *文本 = 生成提示文本(域, 错误);
    释放代理域(域);
    if (已设置) {
        if (有旧运行时) {
            (void)设置线程运行时(&旧运行时, NULL);
        } else {
            清除线程运行时();
        }
    }
    if (!文本) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    输出->文本 = 文本;
    输出->是错误 = false;
    return AG_OK;
}

static const ag_tool_spec 提示探针规格 = {
    .名称 = "prompt_probe",
    .描述 = "Return the current agent system prompt.",
    .参数JSON = "{\"type\":\"object\",\"properties\":{}}",
    .只读 = true,
    .需要授权 = false,
};

static int 提示探针应用(ag_context 上下文, const char *配置JSON,
                        ag_error *错误)
{
    (void)配置JSON;
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    int 结果码 = 添加上下文工具(域, &提示探针规格, 提示探针执行, NULL,
                                 错误);
    释放代理域(域);
    return 结果码;
}

const ag_plugin_v2 ag_plugin_test_prompt_probe = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "test.prompt_probe",
    .名称 = "Prompt probe",
    .版本 = "1.0.0",
    .描述 = "Test plugin that returns the assembled agent prompt.",
    .依赖 = (const char *const[]){"agent.domain", NULL},
    .应用 = 提示探针应用,
};

const ag_plugin_v2 *ag_plugin_descriptor(void)
{
    return &ag_plugin_test_prompt_probe;
}

AG_PLUGIN_METADATA_FULL("test.prompt_probe", "", "", "",
                        "agent.domain", "", "", "")
