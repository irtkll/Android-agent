#include "agent/kernel.h"
#include "tool_common.h"
#include "context_archive.h"
#include "agent/runtime.h"
#include "agent/workspace.h"

#include <stdlib.h>
#include <string.h>

typedef struct 归档调用参数 {
    const char *工作区;
    const char *会话路径;
    const char *查询;
    size_t 限制;
    ag_buf *输出;
} 归档调用参数;

static int 归档调用(const void *接口, void *用户, ag_error *错误)
{
    const ag_context_archive_ops *操作 =
        (const ag_context_archive_ops *)接口;
    归档调用参数 *参数 = (归档调用参数 *)用户;
    if (!操作 || !操作->搜索 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "memory archive is unavailable in this session");
        return AG_ERR_UNSUPPORTED;
    }
    return 操作->搜索(NULL, 参数->工作区, 参数->会话路径, 参数->查询,
                      参数->限制, 参数->输出, 错误);
}

static const ag_tool_spec 回忆工具表[] = {
    {
        .名称 = "memory_recall",
        .描述 =
            "Recall details from earlier conversation turns, including tool "
            "outputs and tool arguments omitted from the active context. Use "
            "this on your own initiative when you need information that is no "
            "longer in the active context; do not wait for the user to ask.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"query\":{\"type\":\"string\",\"description\":\"Text to search for in earlier messages\"},"
            "\"limit\":{\"type\":\"integer\",\"description\":\"Maximum messages, default 6, max 20\"}"
            "},\"required\":[\"query\"],\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
    },
};

static int 回忆工具(void *状态, const char *参数JSON, ag_tool_output *输出,
                    const ag_tool_exec *执行, ag_error *错误)
{
    (void)状态;
    if (!执行 || !执行->插件上下文) {
        设置错误(错误, AG_ERR_INVALID, "memory_recall requires a kernel");
        return AG_ERR_INVALID;
    }
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    const char *查询字段 = 取字符串参数(文档, "query", "");
    int64_t 限制 = 取整数参数(文档, "limit", 6);
    char *查询 = 复制文本(查询字段 ? 查询字段 : "");
    yyjson_doc_free(文档);
    if (!查询) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (限制 <= 0) {
        限制 = 6;
    }
    if (限制 > 20) {
        限制 = 20;
    }

    ag_buf 结果;
    初始化缓冲(&结果);
    归档调用参数 参数 = {
        .工作区 = 运行时工作区或插件(执行->插件上下文),
        .会话路径 = 运行时会话路径(),
        .查询 = 查询,
        .限制 = (size_t)限制,
        .输出 = &结果,
    };
    int 结果码 = 调用插件接口(
        执行->插件上下文, "session.jsonl",
        "context-archive", 归档调用, &参数, 错误);
    if (结果码 != AG_OK) {
        free(查询);
        释放缓冲(&结果);
        return 工具错误(输出,
                       "memory archive is unavailable in this session");
    }
    if (结果.长度 == 0) {
        释放缓冲(&结果);
        char *文本 = 格式化输出(
            "No archived memory matches \"%s\".", 查询);
        free(查询);
        if (!文本) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        工具文本(输出, 文本);
        return AG_OK;
    }
    free(查询);
    char *文本 = 取出缓冲(&结果);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static int 回忆插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    (void)配置JSON;
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    int 结果码 = 添加上下文工具(域, &回忆工具表[0], 回忆工具,
                                NULL, 错误);
    释放代理域(域);
    return 结果码;
}

static const char *const 可选依赖列表[] = {
    "session.jsonl", NULL,
};

const ag_plugin_v2 ag_plugin_context_recall = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "context.recall",
    .名称 = "Context memory",
    .版本 = "1.3.0",
    .描述 = "Let the model recall archived conversation when it decides to.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .可选依赖 = 可选依赖列表,
    .应用 = 回忆插件应用,
};
