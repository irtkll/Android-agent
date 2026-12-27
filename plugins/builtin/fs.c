#include "插件宿主/util.h"
#include "agent/path_safety.h"
#include "agent/runtime.h"
#include "agent/workspace.h"
#include "tool_common.h"
#include "diff.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct fs_state {
    ag_context 上下文;
} fs_state;

static const ag_tool_spec 文件工具表[] = {
    {
        .名称 = "fs_read",
        .描述 = "Read a UTF-8 text file inside the agent workspace. "
                       "Supports a 1-based line range; defaults to 400 lines.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"path\":{\"type\":\"string\",\"description\":\"Path relative to the workspace\"},"
            "\"start_line\":{\"type\":\"integer\",\"description\":\"1-based first line, default 1\"},"
            "\"max_lines\":{\"type\":\"integer\",\"description\":\"Default 400, max 2000\"},"
            "\"max_bytes\":{\"type\":\"integer\",\"description\":\"Default 262144, max 4194304\"}"
            "},\"required\":[\"path\"],\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "fs_write",
        .描述 = "Create or replace a UTF-8 text file inside the workspace. "
                       "Prefer fs_edit for small changes to existing files.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"path\":{\"type\":\"string\",\"description\":\"Path relative to the workspace\"},"
            "\"content\":{\"type\":\"string\",\"description\":\"Complete new file contents\"}"
            "},\"required\":[\"path\",\"content\"],\"additionalProperties\":false}",
        .只读 = false,
        .需要授权 = true,
        .工作区工具 = true,
    },
    {
        .名称 = "fs_edit",
        .描述 = "Replace an exact text fragment in a UTF-8 file. "
                       "By default old_text must match exactly once.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"path\":{\"type\":\"string\",\"description\":\"Path relative to the workspace\"},"
            "\"old_text\":{\"type\":\"string\",\"description\":\"Exact text to replace\"},"
            "\"new_text\":{\"type\":\"string\",\"description\":\"Replacement text (may be empty)\"},"
            "\"replace_all\":{\"type\":\"boolean\",\"description\":\"Replace every match, default false\"}"
            "},\"required\":[\"path\",\"old_text\",\"new_text\"],\"additionalProperties\":false}",
        .只读 = false,
        .需要授权 = true,
        .工作区工具 = true,
    },
    {
        .名称 = "fs_multi_edit",
        .描述 = "Apply multiple exact replacements to one UTF-8 file atomically. "
                       "Fails without writing if any edit is missing or ambiguous.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"path\":{\"type\":\"string\",\"description\":\"Path relative to the workspace\"},"
            "\"edits\":{\"type\":\"array\",\"maxItems\":32,\"items\":{"
            "\"type\":\"object\",\"properties\":{"
            "\"old_text\":{\"type\":\"string\"},"
            "\"new_text\":{\"type\":\"string\"},"
            "\"replace_all\":{\"type\":\"boolean\"}"
            "},\"required\":[\"old_text\",\"new_text\"],\"additionalProperties\":false}}}"
            ",\"required\":[\"path\",\"edits\"],\"additionalProperties\":false}",
        .只读 = false,
        .需要授权 = true,
        .工作区工具 = true,
    },
    {
        .名称 = "fs_list",
        .描述 = "List files and directories inside the workspace.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"path\":{\"type\":\"string\",\"description\":\"Directory relative to the workspace (default .)\"}"
            "},\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "fs_search",
        .描述 = "Search text files in the workspace for a literal string. "
                       "Returns path, line number, and matched line.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"query\":{\"type\":\"string\",\"description\":\"Literal text to find\"},"
            "\"path\":{\"type\":\"string\",\"description\":\"Directory or file relative to workspace (default .)\"},"
            "\"max_results\":{\"type\":\"integer\",\"description\":\"Default 50, max 200\"}"
            "},\"required\":[\"query\"],\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
    },
};

static bool 完成工具输出(ag_tool_output *输出, ag_buf *缓冲)
{
    char *文本 = 分配内存(缓冲->长度 + 1);
    if (!文本) {
        释放缓冲(缓冲);
        return false;
    }
    if (缓冲->长度) {
        memcpy(文本, 缓冲->数据, 缓冲->长度);
    }
    文本[缓冲->长度] = '\0';
    释放缓冲(缓冲);
    工具文本(输出, 文本);
    return true;
}

static int 读取文件(fs_state *状态, const char *参数, ag_tool_output *输出,
                   ag_error *错误)
{
    yyjson_doc *文档 = 解析参数文档(参数, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    const char *路径 = 取字符串参数(文档, "path", NULL);
    int64_t 最大字节数 = 取整数参数(文档, "max_bytes", 262144);
    int64_t 起始行 = 取整数参数(文档, "start_line", 1);
    int64_t 最大行数 = 取整数参数(文档, "max_lines", 400);
    if (!路径) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "missing required argument: path");
    }
    char 路径副本[PATH_MAX];
    if (复制字符串(路径副本, 路径, sizeof(路径副本)) >= sizeof(路径副本)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "path too long");
    }
    if (最大字节数 <= 0) 最大字节数 = 262144;
    if (最大字节数 > 4194304) 最大字节数 = 4194304;
    /* 防止 起始行 + 最大行数 有符号溢出（模型可传 INT64_MAX）。 */
    if (起始行 < 1) 起始行 = 1;
    if (起始行 > 1000000000) 起始行 = 1000000000;
    if (最大行数 <= 0) 最大行数 = 400;
    if (最大行数 > 2000) 最大行数 = 2000;

    const char *工作区根 = 运行时工作区或插件(状态->上下文);
    if (!工作区根 || !*工作区根) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "workspace is unavailable");
    }
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    bool 字节截断 = false;
    if (!安全读取文件(工作区根, 路径副本, &缓冲, (size_t)最大字节数, &字节截断,
                     错误)) {
        释放缓冲(&缓冲);
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s", 错误->消息);
    }
    yyjson_doc_free(文档);
    if (memchr(缓冲.数据 ? 缓冲.数据 : "", '\0', 缓冲.长度)) {
        释放缓冲(&缓冲);
        return 工具错误(输出, "%s appears to be a binary file", 路径副本);
    }
    size_t 总行数 = 0;
    for (size_t 位置 = 0; 位置 < 缓冲.长度; 位置++) {
        if (缓冲.数据[位置] == '\n') {
            总行数++;
        }
    }
    if (缓冲.长度 && 缓冲.数据[缓冲.长度 - 1] != '\n') {
        总行数++;
    }
    size_t 行 = 1;
    size_t 位置 = 0;
    size_t 输出起 = 缓冲.长度;
    size_t 输出止 = 缓冲.长度;
    while (位置 < 缓冲.长度) {
        if ((int64_t)行 == 起始行) {
            输出起 = 位置;
        }
        if ((int64_t)行 == 起始行 + 最大行数) {
            输出止 = 位置;
            break;
        }
        const char *换行 = memchr(缓冲.数据 + 位置, '\n',
                                   缓冲.长度 - 位置);
        位置 = 换行 ? (size_t)(换行 - 缓冲.数据) + 1 : 缓冲.长度;
        行++;
    }
    if (输出起 < 缓冲.长度 && 输出止 == 缓冲.长度) {
        输出止 = 缓冲.长度;
    }

    ag_buf 结果;
    初始化缓冲(&结果);
    缓冲追加格式(&结果, "[%s: lines %lld-%lld", 路径副本,
                 (long long)起始行,
                 (long long)(起始行 + 最大行数 - 1));
    if (!字节截断) {
        缓冲追加格式(&结果, " of %zu", 总行数);
    }
    缓冲追加字符串(&结果, "]");
    if (字节截断) {
        缓冲追加格式(&结果, " [file truncated at %zu bytes]",
                     缓冲.长度);
    }
    缓冲追加字符(&结果, '\n');
    if (输出起 < 输出止) {
        缓冲追加(&结果, 缓冲.数据 + 输出起, 输出止 - 输出起);
        if (结果.长度 && 结果.数据[结果.长度 - 1] != '\n') {
            缓冲追加字符(&结果, '\n');
        }
    } else {
        缓冲追加字符串(&结果, "(no lines in range)\n");
    }
    释放缓冲(&缓冲);
    if (!完成工具输出(输出, &结果)) {
        return AG_ERR_NOMEM;
    }
    return AG_OK;
}

static int 写入文件(fs_state *状态, const char *参数, ag_tool_output *输出,
                    ag_error *错误)
{
    yyjson_doc *文档 = 解析参数文档(参数, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    const char *路径 = 取字符串参数(文档, "path", NULL);
    yyjson_val *内容值 = yyjson_obj_get(根, "content");
    if (!路径 || !内容值 || !yyjson_is_str(内容值)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "fs_write requires path and content strings");
    }
    const char *内容 = yyjson_get_str(内容值);
    size_t 内容长度 = yyjson_get_len(内容值);
    if (内容长度 > 4u * 1024u * 1024u) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "content exceeds 4 MiB limit");
    }
    char 路径副本[PATH_MAX];
    if (复制字符串(路径副本, 路径, sizeof(路径副本)) >= sizeof(路径副本)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "path too long");
    }
    const char *工作区根 = 运行时工作区或插件(状态->上下文);
    if (!工作区根 || !*工作区根) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "workspace is unavailable");
    }
    ag_buf 旧内容;
    初始化缓冲(&旧内容);
    bool 有旧内容 = false;
    bool 旧内容截断 = false;
    ag_error 读取错误;
    清空错误(&读取错误);
    if (安全读取文件(工作区根, 路径副本, &旧内容, 4u * 1024u * 1024u + 1,
                    &旧内容截断, &读取错误)) {
        有旧内容 = true;
    } else {
        重置缓冲(&旧内容);
    }
    ag_error 本地错误;
    清空错误(&本地错误);
    if (!安全原子写文件(工作区根, 路径副本, 内容, 内容长度, &本地错误)) {
        释放缓冲(&旧内容);
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s", 本地错误.消息);
    }
    char *差异 = NULL;
    if (!有旧内容 || !旧内容截断) {
        差异 = 生成统一差异(有旧内容 ? 旧内容.数据 : "",
                           有旧内容 ? 旧内容.长度 : 0,
                           内容, 内容长度, 路径, 64 * 1024);
    }
    释放缓冲(&旧内容);
    size_t 差异长度 = 差异 ? strlen(差异) : 0;
    size_t 基础长度 = (size_t)snprintf(NULL, 0, "wrote %zu bytes to %s",
                                      内容长度, 路径);
    char *文本 = 分配内存(基础长度 + (差异长度 ? 差异长度 + 2 : 0) + 1);
    if (!文本) {
        free(差异);
        yyjson_doc_free(文档);
        return AG_ERR_NOMEM;
    }
    snprintf(文本, 基础长度 + 1, "wrote %zu bytes to %s", 内容长度, 路径);
    if (差异长度) {
        文本[基础长度] = '\n';
        memcpy(文本 + 基础长度 + 1, 差异, 差异长度 + 1);
    }
    free(差异);
    yyjson_doc_free(文档);
    工具文本(输出, 文本);
    return AG_OK;
}

static size_t 计数出现(const char *文本, size_t 文本长度,
                       const char *片段, size_t 片段长度)
{
    if (!文本 || !片段 || 片段长度 == 0) {
        return 0;
    }
    size_t 数量 = 0;
    size_t 位置 = 0;
    while (位置 + 片段长度 <= 文本长度) {
        const void *命中 = memmem(文本 + 位置, 文本长度 - 位置,
                                  片段, 片段长度);
        if (!命中) {
            break;
        }
        数量++;
        位置 = (size_t)((const char *)命中 - 文本) + 片段长度;
    }
    return 数量;
}

static int 编辑文件(fs_state *状态, const char *参数, ag_tool_output *输出,
                    ag_error *错误)
{
    yyjson_doc *文档 = 解析参数文档(参数, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    const char *路径 = 取字符串参数(文档, "path", NULL);
    yyjson_val *旧值 = yyjson_obj_get(根, "old_text");
    yyjson_val *新值 = yyjson_obj_get(根, "new_text");
    bool 全部替换 = 取布尔参数(文档, "replace_all", false);
    if (!路径 || !旧值 || !yyjson_is_str(旧值) ||
        !新值 || !yyjson_is_str(新值)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "fs_edit requires path, old_text and new_text");
    }
    char 路径副本[PATH_MAX];
    if (复制字符串(路径副本, 路径, sizeof(路径副本)) >= sizeof(路径副本)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "path too long");
    }
    const char *旧文本 = yyjson_get_str(旧值);
    size_t 旧文本长度 = yyjson_get_len(旧值);
    const char *新文本 = yyjson_get_str(新值);
    size_t 新文本长度 = yyjson_get_len(新值);
    if (旧文本长度 == 0) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "old_text must not be empty");
    }
    if (新文本长度 > 4u * 1024u * 1024u) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "new_text exceeds 4 MiB limit");
    }
    const char *工作区根 = 运行时工作区或插件(状态->上下文);
    if (!工作区根 || !*工作区根) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "workspace is unavailable");
    }
    ag_buf 原内容;
    初始化缓冲(&原内容);
    ag_error 读取错误;
    清空错误(&读取错误);
    bool 截断 = false;
    if (!安全读取文件(工作区根, 路径副本, &原内容, 4u * 1024u * 1024u,
                    &截断, &读取错误)) {
        释放缓冲(&原内容);
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s", 读取错误.消息);
    }
    if (截断) {
        释放缓冲(&原内容);
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s exceeds 4 MiB", 路径);
    }
    if (memchr(原内容.数据 ? 原内容.数据 : "", '\0', 原内容.长度)) {
        释放缓冲(&原内容);
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s appears to be a binary file", 路径);
    }
    size_t 匹配数 = 计数出现(原内容.数据, 原内容.长度,
                             旧文本, 旧文本长度);
    if (匹配数 == 0) {
        释放缓冲(&原内容);
        yyjson_doc_free(文档);
        return 工具错误(输出, "old_text not found in %s", 路径);
    }
    if (匹配数 > 1 && !全部替换) {
        size_t 数量 = 匹配数;
        释放缓冲(&原内容);
        yyjson_doc_free(文档);
        return 工具错误(
            输出,
            "old_text matches %zu times in %s; add surrounding context or "
            "set replace_all=true",
            数量, 路径);
    }
    ag_buf 新内容;
    初始化缓冲(&新内容);
    size_t 位置 = 0;
    size_t 已替换 = 0;
    while (位置 < 原内容.长度 &&
           (全部替换 || 已替换 == 0)) {
        const void *命中 = memmem(原内容.数据 + 位置,
                                   原内容.长度 - 位置,
                                   旧文本, 旧文本长度);
        if (!命中) {
            break;
        }
        size_t 命中位置 = (size_t)((const char *)命中 - 原内容.数据);
        if (!缓冲追加(&新内容, 原内容.数据 + 位置,
                      命中位置 - 位置) ||
            !缓冲追加(&新内容, 新文本, 新文本长度)) {
            释放缓冲(&原内容);
            释放缓冲(&新内容);
            yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
        位置 = 命中位置 + 旧文本长度;
        已替换++;
    }
    if (!缓冲追加(&新内容, 原内容.数据 + 位置,
                  原内容.长度 - 位置)) {
        释放缓冲(&原内容);
        释放缓冲(&新内容);
        yyjson_doc_free(文档);
        return AG_ERR_NOMEM;
    }
    bool 无变化 = 新内容.长度 == 原内容.长度 &&
                   (新内容.长度 == 0 ||
                    memcmp(新内容.数据, 原内容.数据,
                           新内容.长度) == 0);
    char *差异 = NULL;
    if (!无变化) {
        差异 = 生成统一差异(原内容.数据, 原内容.长度,
                            新内容.数据, 新内容.长度, 路径, 64 * 1024);
    }
    ag_error 写入错误;
    清空错误(&写入错误);
    bool 写入成功 = 无变化 ||
                    安全原子写文件(工作区根, 路径副本, 新内容.数据,
                                   新内容.长度, &写入错误);
    size_t 替换数 = 已替换;
    释放缓冲(&原内容);
    释放缓冲(&新内容);
    yyjson_doc_free(文档);
    if (!写入成功) {
        free(差异);
        return 工具错误(输出, "%s", 写入错误.消息);
    }
    if (无变化) {
        char *文本 = 格式化输出("no changes to %s", 路径副本);
        if (!文本) {
            return AG_ERR_NOMEM;
        }
        工具文本(输出, 文本);
        return AG_OK;
    }
    size_t 差异长度 = 差异 ? strlen(差异) : 0;
    size_t 基础长度 = (size_t)snprintf(
        NULL, 0, "edited %zu occurrence%s in %s",
        替换数, 替换数 == 1 ? "" : "s", 路径副本);
    char *文本 = 分配内存(基础长度 + (差异长度 ? 差异长度 + 2 : 0) + 1);
    if (!文本) {
        free(差异);
        return AG_ERR_NOMEM;
    }
    snprintf(文本, 基础长度 + 1, "edited %zu occurrence%s in %s",
             替换数, 替换数 == 1 ? "" : "s", 路径副本);
    if (差异长度) {
        文本[基础长度] = '\n';
        memcpy(文本 + 基础长度 + 1, 差异, 差异长度 + 1);
    }
    free(差异);
    工具文本(输出, 文本);
    return AG_OK;
}

static bool 替换缓冲区(ag_buf *源, const char *旧文本, size_t 旧长度,
                       const char *新文本, size_t 新长度, bool 全部,
                       ag_buf *结果)
{
    初始化缓冲(结果);
    size_t 位置 = 0;
    while (位置 < 源->长度) {
        const void *命中 = memmem(源->数据 + 位置, 源->长度 - 位置,
                                   旧文本, 旧长度);
        if (!命中) {
            break;
        }
        size_t 命中位置 = (size_t)((const char *)命中 - 源->数据);
        if (!缓冲追加(结果, 源->数据 + 位置, 命中位置 - 位置) ||
            !缓冲追加(结果, 新文本, 新长度)) {
            释放缓冲(结果);
            return false;
        }
        位置 = 命中位置 + 旧长度;
        if (!全部) {
            break;
        }
    }
    if (!缓冲追加(结果, 源->数据 + 位置, 源->长度 - 位置)) {
        释放缓冲(结果);
        return false;
    }
    return true;
}

static int 多编辑文件(fs_state *状态, const char *参数, ag_tool_output *输出,
                      ag_error *错误)
{
    yyjson_doc *文档 = 解析参数文档(参数, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    const char *路径 = 取字符串参数(文档, "path", NULL);
    yyjson_val *编辑数组 = yyjson_obj_get(根, "edits");
    if (!路径 || !yyjson_is_arr(编辑数组)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "fs_multi_edit requires path and edits array");
    }
    size_t 编辑数量 = yyjson_arr_size(编辑数组);
    if (编辑数量 == 0 || 编辑数量 > 32) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "edits must contain 1-32 items");
    }
    char 路径副本[PATH_MAX];
    if (复制字符串(路径副本, 路径, sizeof(路径副本)) >= sizeof(路径副本)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "path too long");
    }
    const char *工作区根 = 运行时工作区或插件(状态->上下文);
    if (!工作区根 || !*工作区根) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "workspace is unavailable");
    }
    ag_buf 原内容;
    初始化缓冲(&原内容);
    ag_error 读取错误;
    清空错误(&读取错误);
    bool 截断 = false;
    if (!安全读取文件(工作区根, 路径副本, &原内容, 4u * 1024u * 1024u,
                    &截断, &读取错误) ||
        memchr(原内容.数据 ? 原内容.数据 : "", '\0', 原内容.长度)) {
        释放缓冲(&原内容);
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s",
                        读取错误.消息[0] ? 读取错误.消息
                                          : "file appears to be binary");
    }
    if (截断) {
        释放缓冲(&原内容);
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s exceeds 4 MiB", 路径);
    }
    ag_buf 当前;
    初始化缓冲(&当前);
    if (!缓冲追加(&当前, 原内容.数据, 原内容.长度)) {
        释放缓冲(&原内容);
        释放缓冲(&当前);
        yyjson_doc_free(文档);
        return AG_ERR_NOMEM;
    }
    size_t 实际编辑 = 0;
    for (size_t 序号 = 0; 序号 < 编辑数量; 序号++) {
        yyjson_val *项 = yyjson_arr_get(编辑数组, 序号);
        yyjson_val *旧值 = yyjson_is_obj(项)
                               ? yyjson_obj_get(项, "old_text")
                               : NULL;
        yyjson_val *新值 = yyjson_is_obj(项)
                               ? yyjson_obj_get(项, "new_text")
                               : NULL;
        bool 全部 = false;
        if (yyjson_is_obj(项)) {
            yyjson_val *全部值 = yyjson_obj_get(项, "replace_all");
            全部 = yyjson_is_bool(全部值) && yyjson_get_bool(全部值);
        }
        if (!yyjson_is_str(旧值) || !yyjson_is_str(新值)) {
            释放缓冲(&原内容);
            释放缓冲(&当前);
            yyjson_doc_free(文档);
            return 工具错误(输出, "edit %zu requires old_text and new_text",
                            序号 + 1);
        }
        const char *旧文本 = yyjson_get_str(旧值);
        size_t 旧长度 = yyjson_get_len(旧值);
        const char *新文本 = yyjson_get_str(新值);
        size_t 新长度 = yyjson_get_len(新值);
        if (旧长度 == 0 || 新长度 > 4u * 1024u * 1024u) {
            释放缓冲(&原内容);
            释放缓冲(&当前);
            yyjson_doc_free(文档);
            return 工具错误(输出, "edit %zu has invalid text length",
                            序号 + 1);
        }
        size_t 匹配数 = 计数出现(当前.数据, 当前.长度,
                                 旧文本, 旧长度);
        if (匹配数 == 0) {
            释放缓冲(&原内容);
            释放缓冲(&当前);
            yyjson_doc_free(文档);
            return 工具错误(输出, "edit %zu: old_text not found",
                            序号 + 1);
        }
        if (匹配数 > 1 && !全部) {
            size_t 数量 = 匹配数;
            释放缓冲(&原内容);
            释放缓冲(&当前);
            yyjson_doc_free(文档);
            return 工具错误(
                输出,
                "edit %zu: old_text matches %zu times; add context or "
                "set replace_all=true",
                序号 + 1, 数量);
        }
        ag_buf 下一步;
        if (!替换缓冲区(&当前, 旧文本, 旧长度, 新文本, 新长度,
                        全部, &下一步)) {
            释放缓冲(&原内容);
            释放缓冲(&当前);
            yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
        释放缓冲(&当前);
        当前 = 下一步;
        实际编辑++;
    }
    bool 无变化 = 当前.长度 == 原内容.长度 &&
                   (当前.长度 == 0 ||
                    memcmp(当前.数据, 原内容.数据, 当前.长度) == 0);
    char *差异 = NULL;
    if (!无变化) {
        差异 = 生成统一差异(原内容.数据, 原内容.长度,
                            当前.数据, 当前.长度, 路径, 64 * 1024);
    }
    ag_error 写入错误;
    清空错误(&写入错误);
    bool 写入成功 = 无变化 ||
                    安全原子写文件(工作区根, 路径副本, 当前.数据,
                                   当前.长度, &写入错误);
    释放缓冲(&原内容);
    释放缓冲(&当前);
    yyjson_doc_free(文档);
    if (!写入成功) {
        free(差异);
        return 工具错误(输出, "%s", 写入错误.消息);
    }
    if (无变化) {
        char *文本 = 格式化输出("no changes to %s", 路径副本);
        if (!文本) {
            return AG_ERR_NOMEM;
        }
        工具文本(输出, 文本);
        return AG_OK;
    }
    size_t 差异长度 = 差异 ? strlen(差异) : 0;
    size_t 基础长度 = (size_t)snprintf(
        NULL, 0, "edited %zu edit%s in %s", 实际编辑,
        实际编辑 == 1 ? "" : "s", 路径副本);
    char *文本 = 分配内存(基础长度 + (差异长度 ? 差异长度 + 2 : 0) + 1);
    if (!文本) {
        free(差异);
        return AG_ERR_NOMEM;
    }
    snprintf(文本, 基础长度 + 1, "edited %zu edit%s in %s", 实际编辑,
             实际编辑 == 1 ? "" : "s", 路径副本);
    if (差异长度) {
        文本[基础长度] = '\n';
        memcpy(文本 + 基础长度 + 1, 差异, 差异长度 + 1);
    }
    free(差异);
    工具文本(输出, 文本);
    return AG_OK;
}

static int 名称比较(const void *左值, const void *右值)
{
    const char *const *左项 = (const char *const *)左值;
    const char *const *右项 = (const char *const *)右值;
    return strcmp(*左项, *右项);
}

static int 列出目录(fs_state *状态, const char *参数, ag_tool_output *输出,
                   ag_error *错误)
{
    yyjson_doc *文档 = 解析参数文档(参数, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    const char *路径 = 取字符串参数(文档, "path", ".");
    char 路径副本[PATH_MAX];
    if (复制字符串(路径副本, 路径, sizeof(路径副本)) >= sizeof(路径副本)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "path too long");
    }
    const char *工作区根 = 运行时工作区或插件(状态->上下文);
    if (!工作区根 || !*工作区根) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "workspace is unavailable");
    }
    int 描述符 = 安全打开路径(工作区根, 路径副本,
                              O_RDONLY | O_DIRECTORY, 0, 错误);
    if (描述符 < 0) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "cannot open %s: %s", 路径副本,
                        错误->消息);
    }
    yyjson_doc_free(文档);
    int 目录描述符 = dup(描述符);
    DIR *目录 = fdopendir(描述符);
    if (!目录 || 目录描述符 < 0) {
        if (目录) {
            closedir(目录);
        } else {
            close(描述符);
        }
        if (目录描述符 >= 0) {
            close(目录描述符);
        }
        return 工具错误(输出, "cannot open %s: %s", 路径副本,
                        strerror(errno));
    }
    char **名称列表 = NULL;
    size_t 数量 = 0;
    size_t 容量 = 0;
    struct dirent *条目;
    while ((条目 = readdir(目录)) != NULL) {
        if (strcmp(条目->d_name, ".") == 0 || strcmp(条目->d_name, "..") == 0) {
            continue;
        }
        if (数量 == 容量) {
            size_t 下一个 = 容量 ? 容量 * 2 : 32;
            char **grown = 重新分配内存(名称列表, 下一个 * sizeof(char *));
            if (!grown) {
                break;
            }
            名称列表 = grown;
            容量 = 下一个;
        }
        名称列表[数量] = 复制文本(条目->d_name);
        if (!名称列表[数量]) {
            break;
        }
        数量++;
    }
    closedir(目录);
    if (数量) {
        qsort(名称列表, 数量, sizeof(char *), 名称比较);
    }

    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    size_t 已显示 = 0;
    for (size_t 索引 = 0; 索引 < 数量 && 已显示 < 500; 索引++) {
        struct stat 文件状态;
        if (fstatat(目录描述符, 名称列表[索引], &文件状态,
                    AT_SYMLINK_NOFOLLOW) != 0) {
            continue;
        }
        if (S_ISDIR(文件状态.st_mode)) {
            缓冲追加格式(&缓冲, "d %s/\n", 名称列表[索引]);
        } else if (S_ISLNK(文件状态.st_mode)) {
            char 目标[PATH_MAX];
            ssize_t 链接长度 = readlinkat(目录描述符, 名称列表[索引],
                                          目标, sizeof(目标) - 1);
            if (链接长度 >= 0) {
                目标[链接长度] = '\0';
                缓冲追加格式(&缓冲, "l %s -> %s\n", 名称列表[索引], 目标);
            } else {
                缓冲追加格式(&缓冲, "l %s\n", 名称列表[索引]);
            }
        } else {
            缓冲追加格式(&缓冲, "f %s (%lld bytes)\n", 名称列表[索引],
                           (long long)文件状态.st_size);
        }
        已显示++;
    }
    close(目录描述符);
    if (数量 > 已显示) {
        缓冲追加格式(&缓冲, "[truncated: %zu more entries]\n", 数量 - 已显示);
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        free(名称列表[索引]);
    }
    free(名称列表);
    if (缓冲.长度 == 0) {
        缓冲追加字符串(&缓冲, "(empty directory)\n");
    }
    if (!完成工具输出(输出, &缓冲)) {
        return AG_ERR_NOMEM;
    }
    return AG_OK;
}

typedef struct search_ctx {
    fs_state *状态;
    const char *查询;
    size_t 查询长度;
    size_t 最大结果数;
    size_t 已见文件数;
    size_t 已见目录数;
    size_t 结果数;
    ag_buf *输出;
    const ag_tool_exec *执行;
    bool 已停止;
} search_ctx;

static bool 忽略目录(const char *名称)
{
    static const char *忽略列表[] = {
        ".git", ".gradle", ".cxx", "build", "node_modules", "target",
        "dist", "out", ".idea", ".vscode", "__pycache__",
    };
    for (size_t 索引 = 0; 索引 < AG_ARRAY_LEN(忽略列表); 索引++) {
        if (strcmp(名称, 忽略列表[索引]) == 0) {
            return true;
        }
    }
    return false;
}

static bool 搜索已打开文件(search_ctx *上下文, int 描述符,
                            const char *显示路径)
{
    struct stat 信息;
    if (fstat(描述符, &信息) != 0 || !S_ISREG(信息.st_mode) ||
        信息.st_size <= 0 || 信息.st_size > 2 * 1024 * 1024) {
        return true;
    }
    ag_buf 文件;
    初始化缓冲(&文件);
    char 块[64u * 1024u];
    size_t 总数 = 0;
    while (总数 < 2u * 1024u * 1024u) {
        if (上下文->执行 && 上下文->执行->取消检查 &&
            上下文->执行->取消检查(上下文->执行->取消用户)) {
            上下文->已停止 = true;
            break;
        }
        size_t 要读 = 2u * 1024u * 1024u - 总数;
        if (要读 > sizeof(块)) {
            要读 = sizeof(块);
        }
        ssize_t 数量 = read(描述符, 块, 要读);
        if (数量 < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (数量 == 0) {
            break;
        }
        if (!缓冲追加(&文件, 块, (size_t)数量)) {
            break;
        }
        总数 += (size_t)数量;
    }
    if (memchr(文件.数据 ? 文件.数据 : "", '\0', 文件.长度)) {
        释放缓冲(&文件);
        return true;
    }
    size_t 行号 = 1;
    size_t 位置 = 0;
    while (位置 < 文件.长度 && 上下文->结果数 < 上下文->最大结果数) {
        if (上下文->执行 && 上下文->执行->取消检查 && 上下文->执行->取消检查(上下文->执行->取消用户)) {
            上下文->已停止 = true;
            break;
        }
        const char *行 = 文件.数据 + 位置;
        const char *换行位置 = memchr(行, '\n', 文件.长度 - 位置);
        size_t 长度 = 换行位置 ? (size_t)(换行位置 - 行) : 文件.长度 - 位置;
        if (长度 && 行[长度 - 1] == '\r') {
            长度--;
        }
        if (查找内存(行, 长度, 上下文->查询, 上下文->查询长度)) {
            size_t 显示长度 = AG_MIN(长度, 300);
            缓冲追加格式(上下文->输出, "%s:%zu: ", 显示路径, 行号);
            缓冲追加(上下文->输出, 行, 显示长度);
            if (显示长度 < 长度) {
                缓冲追加字符串(上下文->输出, "...");
            }
            缓冲追加字符(上下文->输出, '\n');
            上下文->结果数++;
            if (上下文->输出->长度 > 128 * 1024) {
                上下文->已停止 = true;
                break;
            }
        }
        行号++;
        if (!换行位置) {
            break;
        }
        位置 = (size_t)(换行位置 - 文件.数据) + 1;
    }
    释放缓冲(&文件);
    return !上下文->已停止;
}

/* 目录遍历全程用 dirfd + openat/fstatat，不再把路径字符串交给后续
 * opendir/stat，避免目录在校验后被换成符号链接。 */
static bool 搜索目录fd(search_ctx *上下文, int 目录描述符,
                       const char *相对, int 深度)
{
    if (上下文->已停止 || 深度 > 12 || 上下文->已见文件数 > 4000 ||
        上下文->已见目录数 > 4000) {
        return false;
    }
    int 副本 = dup(目录描述符);
    if (副本 < 0) {
        return true;
    }
    DIR *目录 = fdopendir(副本);
    if (!目录) {
        close(副本);
        return true;
    }
    struct dirent *条目;
    while ((条目 = readdir(目录)) != NULL) {
        if (上下文->已停止) {
            break;
        }
        if (strcmp(条目->d_name, ".") == 0 ||
            strcmp(条目->d_name, "..") == 0 ||
            忽略目录(条目->d_name)) {
            continue;
        }
        if (上下文->执行 && 上下文->执行->取消检查 &&
            上下文->执行->取消检查(上下文->执行->取消用户)) {
            上下文->已停止 = true;
            break;
        }
        char 子相对[PATH_MAX];
        if (!相对 || !*相对) {
            if (复制字符串(子相对, 条目->d_name, sizeof(子相对)) >=
                sizeof(子相对)) {
                continue;
            }
        } else if (snprintf(子相对, sizeof(子相对), "%s/%s", 相对,
                            条目->d_name) >= (int)sizeof(子相对)) {
            continue;
        }
        struct stat 信息;
        if (fstatat(目录描述符, 条目->d_name, &信息,
                    AT_SYMLINK_NOFOLLOW) != 0) {
            continue;
        }
        if (S_ISREG(信息.st_mode)) {
            if (上下文->已见文件数 >= 4000) {
                break;
            }
            上下文->已见文件数++;
            int 文件描述符 = openat(目录描述符, 条目->d_name,
                                    O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
            if (文件描述符 < 0) {
                continue;
            }
            if (!搜索已打开文件(上下文, 文件描述符, 子相对)) {
                close(文件描述符);
                break;
            }
            close(文件描述符);
            continue;
        }
        if (!S_ISDIR(信息.st_mode)) {
            continue;
        }
        if (上下文->已见目录数 >= 4000) {
            break;
        }
        上下文->已见目录数++;
        int 子目录 = openat(目录描述符, 条目->d_name,
                            O_RDONLY | O_DIRECTORY | O_CLOEXEC |
                                O_NOFOLLOW);
        if (子目录 < 0) {
            continue;
        }
        if (!搜索目录fd(上下文, 子目录, 子相对, 深度 + 1)) {
            close(子目录);
            break;
        }
        close(子目录);
    }
    closedir(目录);
    return !上下文->已停止;
}

static int 搜索文件(fs_state *状态, const char *参数, ag_tool_output *输出,
                     const ag_tool_exec *执行, ag_error *错误)
{
    yyjson_doc *文档 = 解析参数文档(参数, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    const char *查询 = 取字符串参数(文档, "query", NULL);
    const char *路径 = 取字符串参数(文档, "path", ".");
    int64_t 最大结果数 = 取整数参数(文档, "max_results", 50);
    if (!查询 || !*查询) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "fs_search requires a non-empty query");
    }
    if (最大结果数 <= 0) 最大结果数 = 50;
    if (最大结果数 > 200) 最大结果数 = 200;

    char 路径副本[PATH_MAX];
    if (复制字符串(路径副本, 路径, sizeof(路径副本)) >= sizeof(路径副本)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "path too long");
    }
    const char *工作区根 = 运行时工作区或插件(状态->上下文);
    if (!工作区根 || !*工作区根) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "workspace is unavailable");
    }
    int 描述符 = 安全打开路径(工作区根, 路径副本, O_RDONLY, 0, 错误);
    if (描述符 < 0) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "cannot open %s: %s", 路径副本,
                        错误->消息);
    }
    char 显示前缀[PATH_MAX] = "";
    if (strcmp(路径副本, ".") != 0 && *路径副本) {
        if (路径副本[0] == '/') {
            size_t 根长度 = strlen(工作区根);
            if (strncmp(路径副本, 工作区根, 根长度) == 0 &&
                路径副本[根长度] == '/') {
                复制字符串(显示前缀, 路径副本 + 根长度 + 1,
                           sizeof(显示前缀));
            }
        } else {
            复制字符串(显示前缀, 路径副本, sizeof(显示前缀));
            if (strncmp(显示前缀, "./", 2) == 0) {
                memmove(显示前缀, 显示前缀 + 2, strlen(显示前缀 + 2) + 1);
            }
        }
    }
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    search_ctx 上下文 = {
        .状态 = 状态,
        .查询 = 查询,
        .查询长度 = strlen(查询),
        .最大结果数 = (size_t)最大结果数,
        .输出 = &缓冲,
        .执行 = 执行,
    };
    struct stat 搜索信息;
    if (fstat(描述符, &搜索信息) != 0) {
        close(描述符);
        yyjson_doc_free(文档);
        return 工具错误(输出, "cannot stat %s", 路径副本);
    }
    if (S_ISDIR(搜索信息.st_mode)) {
        搜索目录fd(&上下文, 描述符, 显示前缀, 0);
    } else if (S_ISREG(搜索信息.st_mode)) {
        上下文.已见文件数 = 1;
        搜索已打开文件(&上下文, 描述符,
                       显示前缀[0] ? 显示前缀 : 路径副本);
    } else {
        close(描述符);
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s is not a regular file or directory",
                        路径副本);
    }
    close(描述符);
    if (缓冲.长度 == 0) {
        缓冲追加字符串(&缓冲, "no matches\n");
    } else if (上下文.结果数 >= 上下文.最大结果数) {
        缓冲追加格式(&缓冲, "[stopped after %zu results]\n", 上下文.结果数);
    }
    yyjson_doc_free(文档);
    if (!完成工具输出(输出, &缓冲)) {
        return AG_ERR_NOMEM;
    }
    return AG_OK;
}

static int 读取文件执行(void *状态, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误)
{
    (void)执行;
    return 读取文件((fs_state *)状态, 参数JSON, 输出, 错误);
}

static int 写入文件执行(void *状态, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误)
{
    (void)执行;
    return 写入文件((fs_state *)状态, 参数JSON, 输出, 错误);
}

static int 编辑文件执行(void *状态, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误)
{
    (void)执行;
    return 编辑文件((fs_state *)状态, 参数JSON, 输出, 错误);
}

static int 多编辑文件执行(void *状态, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误)
{
    (void)执行;
    return 多编辑文件((fs_state *)状态, 参数JSON, 输出, 错误);
}

static int 列出目录执行(void *状态, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误)
{
    (void)执行;
    return 列出目录((fs_state *)状态, 参数JSON, 输出, 错误);
}

static int 搜索文件执行(void *状态, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误)
{
    return 搜索文件((fs_state *)状态, 参数JSON, 输出, 执行, 错误);
}

static void 文件卸载(void *用户)
{
    free(用户);
}

static int 文件插件应用(ag_context 上下文, const char *配置JSON,
                          ag_error *错误)
{
    (void)配置JSON;
    fs_state *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    状态->上下文 = 上下文;
    int 结果码 = 添加上下文清理(上下文, 文件卸载, 状态, 错误);
    if (结果码 != AG_OK) {
        free(状态);
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    if (添加上下文工具(域, &文件工具表[0], 读取文件执行, 状态, 错误) != AG_OK ||
        添加上下文工具(域, &文件工具表[1], 写入文件执行, 状态, 错误) != AG_OK ||
        添加上下文工具(域, &文件工具表[2], 编辑文件执行, 状态, 错误) != AG_OK ||
        添加上下文工具(域, &文件工具表[3], 多编辑文件执行, 状态, 错误) != AG_OK ||
        添加上下文工具(域, &文件工具表[4], 列出目录执行, 状态, 错误) != AG_OK ||
        添加上下文工具(域, &文件工具表[5], 搜索文件执行, 状态, 错误) != AG_OK) {
        释放代理域(域);
        return AGENT_ERR_TOOL;
    }
    释放代理域(域);
    return AG_OK;
}

const ag_plugin_v2 ag_plugin_fs = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "tools.fs",
    .名称 = "Workspace files",
    .版本 = "2.1.0",
    .描述 = "Read, write, edit, list, and search files in the workspace.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .应用 = 文件插件应用,
};
