/* 工作区/全局 Skill：skills 目录下 Markdown 的发现与读取。 */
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

typedef struct skills_state {
    char *全局目录;
} skills_state;

typedef struct 名称集 {
    char **项;
    size_t 数量;
} 名称集;

static const ag_tool_spec 技能工具表[] = {
    {
        .名称 = "skill_list",
        .描述 = "List Markdown skills from workspace skills/ and the app-wide "
                "skill directory. Read one with skill_read.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
        .只读 = true,
    },
    {
        .名称 = "skill_read",
        .描述 = "Read a skill Markdown file by relative path. Workspace "
                "skills override app-wide skills with the same path.",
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

static bool 名称集包含(const 名称集 *集, const char *名称)
{
    for (size_t 索引 = 0; 索引 < 集->数量; 索引++) {
        if (strcmp(集->项[索引], 名称) == 0) {
            return true;
        }
    }
    return false;
}

static bool 名称集添加(名称集 *集, const char *名称)
{
    char **新项 = realloc(集->项, (集->数量 + 1) * sizeof(char *));
    if (!新项) {
        return false;
    }
    集->项 = 新项;
    char *副本 = 复制文本(名称);
    if (!副本) {
        return false;
    }
    集->项[集->数量++] = 副本;
    return true;
}

static void 名称集释放(名称集 *集)
{
    for (size_t 索引 = 0; 索引 < 集->数量; 索引++) {
        释放内存(集->项[索引]);
    }
    释放内存(集->项);
    memset(集, 0, sizeof(*集));
}

static void 收集目录(ag_buf *结果, 名称集 *已见, const char *目录)
{
    DIR *dir = opendir(目录);
    if (!dir) {
        return;
    }
    struct dirent *项;
    while ((项 = readdir(dir)) != NULL) {
        if (项->d_name[0] == '.') {
            continue;
        }
        size_t 长度 = strlen(项->d_name);
        if (长度 < 4 || strcmp(项->d_name + 长度 - 3, ".md") != 0) {
            continue;
        }
        if (名称集包含(已见, 项->d_name)) {
            continue;
        }
        if (名称集添加(已见, 项->d_name)) {
            缓冲追加格式(结果, "- %s\n", 项->d_name);
        }
    }
    closedir(dir);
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

    const char *工作区 = 当前工作区(执行);
    char 目录[4096];
    if (!拼接路径(目录, sizeof(目录), 工作区, "skills")) {
        设置错误(错误, AG_ERR_IO, "path too long");
        return AG_ERR_IO;
    }
    ag_buf 结果;
    初始化缓冲(&结果);
    缓冲追加字符串(&结果, "skills:\n");
    名称集 已见 = {0};
    收集目录(&结果, &已见, 目录);
    skills_state *状态 = (skills_state *)用户;
    if (状态 && 状态->全局目录 && *状态->全局目录 &&
        strcmp(状态->全局目录, 目录) != 0) {
        收集目录(&结果, &已见, 状态->全局目录);
    }
    名称集释放(&已见);
    char *文本 = 取出缓冲(&结果);
    if (!文本) {
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static bool 读取根目录(const char *根, const char *名称, ag_buf *内容,
                        ag_error *错误)
{
    初始化缓冲(内容);
    ag_error 读取错误;
    清空错误(&读取错误);
    bool 截断 = false;
    if (!安全读取文件(根, 名称, 内容, 256 * 1024, &截断, &读取错误)) {
        释放缓冲(内容);
        if (错误) {
            *错误 = 读取错误;
        }
        return false;
    }
    if (memchr(内容->数据 ? 内容->数据 : "", '\0', 内容->长度)) {
        释放缓冲(内容);
        设置错误(错误, AG_ERR_INVALID, "%s appears to be a binary file",
                名称);
        return false;
    }
    (void)截断;
    return true;
}

static int 读取技能(void *用户, const char *参数, ag_tool_output *输出,
                     const ag_tool_exec *执行, ag_error *错误)
{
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
    bool 工作区有效 = 解析路径(当前工作区(执行), "skills", 技能根,
                               sizeof(技能根), 错误);
    yyjson_doc_free(文档);

    ag_buf 内容;
    ag_error 读取错误;
    清空错误(&读取错误);
    bool 成功 = false;
    if (工作区有效) {
        成功 = 读取根目录(技能根, 名称, &内容, &读取错误);
    }
    skills_state *状态 = (skills_state *)用户;
    if (!成功 && 状态 && 状态->全局目录 && *状态->全局目录) {
        成功 = 读取根目录(状态->全局目录, 名称, &内容, &读取错误);
    }
    if (!成功) {
        return 工具错误(输出, "%s", 读取错误.消息[0]
                                       ? 读取错误.消息
                                       : "skill not found");
    }
    char *文本 = 取出缓冲(&内容);
    if (!文本) {
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static void 技能卸载(void *用户)
{
    skills_state *状态 = (skills_state *)用户;
    if (!状态) {
        return;
    }
    释放内存(状态->全局目录);
    释放内存(状态);
}

static int 技能插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    skills_state *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (配置JSON && *配置JSON) {
        yyjson_doc *文档 = yyjson_read(配置JSON, strlen(配置JSON), 0);
        if (文档) {
            yyjson_val *全局 = yyjson_obj_get(
                yyjson_doc_get_root(文档), "global");
            if (yyjson_is_str(全局)) {
                状态->全局目录 = 复制文本(yyjson_get_str(全局));
            }
            yyjson_doc_free(文档);
        }
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        技能卸载(状态);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    int 结果码 = AG_OK;
    if (添加上下文工具(域, &技能工具表[0], 列出技能, 状态, 错误) != AG_OK ||
        添加上下文工具(域, &技能工具表[1], 读取技能, 状态, 错误) != AG_OK) {
        结果码 = AGENT_ERR_TOOL;
    }
    释放代理域(域);
    if (结果码 != AG_OK) {
        技能卸载(状态);
        return 结果码;
    }
    if (添加上下文清理(上下文, 技能卸载, 状态, 错误) != AG_OK) {
        /* 清理注册失败时上下文不会回收状态，这里自行释放；工具注册
         * 失败已在上面处理。 */
        技能卸载(状态);
        return AG_ERR_NOMEM;
    }
    return AG_OK;
}

const ag_plugin_v2 ag_plugin_skills = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "skills",
    .名称 = "Workspace skills",
    .版本 = "1.0.0",
    .描述 = "Discover and read Markdown skills in workspace/skills and a "
            "configured app-wide skill directory.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"global\":{\"type\":\"string\"}"
        "},\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .应用 = 技能插件应用,
};
