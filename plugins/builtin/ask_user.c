#include "agent/kernel.h"
#include "domain.h"
#include "tool_common.h"
#include "agent/runtime.h"
#include "agent/user_input.h"

#include <stdlib.h>
#include <string.h>

typedef struct 提问调用参数 {
    const char *会话标识;
    const char *问题;
    const char *占位;
    const char *选项JSON;
    bool 多选;
    char *回答;
    size_t 容量;
    bool 成功;
} 提问调用参数;

static int 提问调用(const void *接口, void *用户, ag_error *错误)
{
    const ag_user_input_binding *绑定 =
        (const ag_user_input_binding *)接口;
    提问调用参数 *参数 = (提问调用参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->询问 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "User input is not available in this frontend.");
        return AG_ERR_UNSUPPORTED;
    }
    参数->成功 = 绑定->操作->询问(
        绑定->状态, 参数->会话标识, 参数->问题, 参数->占位,
        参数->选项JSON, 参数->多选, 参数->回答, 参数->容量, 错误);
    return 参数->成功 ? AG_OK
                      : (错误 && 错误->代码 ? 错误->代码 : AGENT_ERR_TOOL);
}

static const ag_tool_spec 提问工具表[] = {
    {
        .名称 = "ask_user",
        .描述 =
            "Ask the user a question and wait for their answer. Use when you "
            "need clarification, missing information, or a decision that "
            "cannot be inferred from the workspace.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"question\":{\"type\":\"string\",\"description\":\"Question to ask the user\"},"
            "\"placeholder\":{\"type\":\"string\",\"description\":\"Optional input hint\"},"
            "\"options\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},"
            "\"description\":\"Optional list of answer options\"},"
            "\"multiple\":{\"type\":\"boolean\","
            "\"description\":\"Allow selecting more than one option\"}"
            "},\"required\":[\"question\"],\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
        /* 用户回答可能超过 2 秒；必须保持回合运行，不能转后台。 */
        .始终同步 = true,
    },
};

static int 询问用户工具(void *状态, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    (void)状态;
    if (!执行 || !执行->插件上下文) {
        设置错误(错误, AG_ERR_INVALID, "ask_user requires a kernel");
        return AG_ERR_INVALID;
    }
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    const char *问题 = 取字符串参数(文档, "question", "");
    const char *占位 = 取字符串参数(文档, "placeholder", "");
    if (!问题 || !*问题) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "question is required");
    }
    bool 多选 = 取布尔参数(文档, "multiple", false);
    char *选项JSON = NULL;
    yyjson_val *选项值 = yyjson_obj_get(yyjson_doc_get_root(文档),
                                        "options");
    if (yyjson_is_arr(选项值) && yyjson_arr_size(选项值) > 0) {
        size_t 数量 = yyjson_arr_size(选项值);
        if (数量 > 12) {
            数量 = 12;
        }
        yyjson_mut_doc *选项文档 = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *选项数组 = 选项文档
            ? yyjson_mut_arr(选项文档) : NULL;
        if (选项文档 && 选项数组) {
            for (size_t 索引 = 0; 索引 < 数量; 索引++) {
                yyjson_val *项 = yyjson_arr_get(选项值, 索引);
                if (yyjson_is_str(项) && *yyjson_get_str(项)) {
                    yyjson_mut_arr_add_str(选项文档, 选项数组,
                                           yyjson_get_str(项));
                }
            }
            if (yyjson_mut_arr_size(选项数组) > 0) {
                yyjson_mut_doc_set_root(选项文档, 选项数组);
                size_t 选项长度 = 0;
                选项JSON = yyjson_mut_write(选项文档, 0, &选项长度);
                if (!选项JSON) {
                    yyjson_mut_doc_free(选项文档);
                    yyjson_doc_free(文档);
                    设置错误(错误, AG_ERR_NOMEM, "out of memory");
                    return AG_ERR_NOMEM;
                }
            }
        }
        if (选项文档) {
            yyjson_mut_doc_free(选项文档);
        }
    }
    char *问题副本 = 复制文本(问题);
    char *占位副本 = 复制文本(占位 ? 占位 : "");
    yyjson_doc_free(文档);
    if (!问题副本 || !占位副本) {
        free(问题副本);
        free(占位副本);
        free(选项JSON);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }

    char 回答[4096];
    回答[0] = '\0';
    提问调用参数 参数 = {
        .会话标识 = 运行时会话标识(),
        .问题 = 问题副本,
        .占位 = 占位副本,
        .选项JSON = 选项JSON,
        .多选 = 多选,
        .回答 = 回答,
        .容量 = sizeof(回答),
        .成功 = false,
    };
    ag_error 询问错误;
    清空错误(&询问错误);
    /* 用户回答可能很久；默认 120 秒会先失败。这里只影响本线程的同步
     * 插件调用，返回后恢复默认。 */
    设置插件调用超时(30 * 60 * 1000);
    int 结果码 = 调用插件接口(
        执行->插件上下文, "frontend.android",
        "user-input", 提问调用, &参数, &询问错误);
    if (结果码 != AG_OK) {
        清空错误(&询问错误);
        参数.成功 = false;
        回答[0] = '\0';
        结果码 = 调用插件接口(
            执行->插件上下文, "frontend.desktop",
            "user-input", 提问调用, &参数, &询问错误);
    }
    设置插件调用超时(0);
    free(问题副本);
    free(占位副本);
    free(选项JSON);
    bool 成功 = 结果码 == AG_OK && 参数.成功;
    if (!成功 || !回答[0]) {
        return 工具错误(输出, "%s",
                       询问错误.消息[0] ? 询问错误.消息
                                        : "User cancelled the question.");
    }
    char *文本 = 复制文本(回答);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static int 提问插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    (void)配置JSON;
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    int 结果码 = 添加上下文工具(域, &提问工具表[0], 询问用户工具,
                                NULL, 错误);
    释放代理域(域);
    return 结果码;
}

static const char *const 提问可选依赖[] = {
    "frontend.android", "frontend.desktop", NULL,
};

const ag_plugin_v2 ag_plugin_ask_user = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "tools.ask_user",
    .名称 = "User questions",
    .版本 = "1.0.0",
    .描述 = "Ask the user a question through the frontend.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 代理域依赖,
    .可选依赖 = 提问可选依赖,
    .应用 = 提问插件应用,
};
