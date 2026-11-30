/* 工作区 Skill：skills 目录下 Markdown 的发现与读取。 */
#include "agent/kernel.h"
#include "tool_common.h"
#include "agent/path_safety.h"
#include "agent/runtime.h"
#include "agent/workspace.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const ag_tool_spec 技能工具表[] = {
    {
        .名称 = "skill_list",
        .描述 = "List Markdown skill files in the workspace skills/ directory.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
        .只读 = true,
    },
    {
        .名称 = "skill_read",
        .描述 = "Read a skill Markdown file from the workspace skills/ directory.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"name\":{\"type\":\"string\",\"description\":\"Relative path under skills/\"}"
            "},\"required\":[\"name\"],\"additionalProperties\":false}",
        .只读 = true,
    },
};

static const char *当前工作区(const ag_tool_exec *执行)
{
    return 运行时工作区或插件(执行 ? 执行->插件上下文 : 0);
}

static int 列出技能(void *用户, const char *参数, ag_tool_output *输出,
                     const ag_tool_exec *执行, ag_error *错误)
{
    (void)用户;
    yyjson_doc *文档 = 解析参数文档(参数, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_doc_free(文档);

    char 目录[4096];
    if (!拼接路径(目录, sizeof(目录), 当前工作区(执行), "skills")) {
        设置错误(错误, AG_ERR_IO, "path too long");
        return AG_ERR_IO;
    }
    DIR *dir = opendir(目录);
    if (!dir) {
        工具文本(输出, 格式化输出("no skills directory: %s", 目录));
        return AG_OK;
    }
    ag_buf 结果;
    初始化缓冲(&结果);
    缓冲追加字符串(&结果, "skills:\n");
    struct dirent *项;
    while ((项 = readdir(dir)) != NULL) {
        if (项->d_name[0] == '.') {
            continue;
        }
        size_t 长度 = strlen(项->d_name);
        if (长度 < 4 || strcmp(项->d_name + 长度 - 3, ".md") != 0) {
            continue;
        }
        char 路径[4096];
        if (拼接路径(路径, sizeof(路径), 目录, 项->d_name)) {
            缓冲追加格式(&结果, "- %s\n", 项->d_name);
        }
    }
    closedir(dir);
    char *文本 = 取出缓冲(&结果);
    if (!文本) {
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static int 读取技能(void *用户, const char *参数, ag_tool_output *输出,
                     const ag_tool_exec *执行, ag_error *错误)
{
    (void)用户;
    yyjson_doc *文档 = 解析参数文档(参数, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    const char *名称 = 取字符串参数(文档, "name", NULL);
    if (!名称 || !*名称) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "skill_read requires name");
    }
    /* 直接以解析后的 skills 目录为根做 openat2 安全读取；不要先校验
     * 字符串路径再按路径打开，否则两步之间可被符号链接替换（TOCTOU）。 */
    char 技能根[4096];
    if (!解析路径(当前工作区(执行), "skills", 技能根, sizeof(技能根),
                   错误)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s", 错误 && 错误->消息[0]
                                       ? 错误->消息
                                       : "invalid skills directory");
    }
    yyjson_doc_free(文档);
    ag_buf 内容;
    初始化缓冲(&内容);
    ag_error 读取错误;
    清空错误(&读取错误);
    bool 截断 = false;
    if (!安全读取文件(技能根, 名称, &内容, 256 * 1024, &截断,
                      &读取错误)) {
        释放缓冲(&内容);
        return 工具错误(输出, "%s", 读取错误.消息);
    }
    if (memchr(内容.数据 ? 内容.数据 : "", '\0', 内容.长度)) {
        释放缓冲(&内容);
        return 工具错误(输出, "%s appears to be a binary file", 名称);
    }
    (void)截断;
    char *文本 = 取出缓冲(&内容);
    if (!文本) {
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static int 技能插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    (void)配置JSON;
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    int 结果码 = AG_OK;
    if (添加上下文工具(域, &技能工具表[0], 列出技能, NULL, 错误) != AG_OK ||
        添加上下文工具(域, &技能工具表[1], 读取技能, NULL, 错误) != AG_OK) {
        结果码 = AGENT_ERR_TOOL;
    }
    释放代理域(域);
    return 结果码;
}

const ag_plugin_v2 ag_plugin_skills = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "skills",
    .名称 = "Workspace skills",
    .版本 = "1.0.0",
    .描述 = "Discover and read Markdown skills in workspace/skills.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .应用 = 技能插件应用,
};
