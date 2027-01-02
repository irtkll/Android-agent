#include "agent/tools.h"

#include "插件宿主/util.h"
#include "yyjson.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* ---------- 自主模式：只有实际删除文件才确认 ---------- */

/* 工具名/命令词用下划线、连字符、点分隔，都算边界；只有字母数字算词内。 */
static bool 词边界字符(char 字符)
{
    return isalnum((unsigned char)字符);
}

/* 在 shell 命令里查找独立命令词。会跳过引号内的参数，但命令名、重定向
 * 目标和简单参数都按词切分，rm -rf dir / find . -delete 都能识别。 */
static bool 命令含删除操作(const char *命令)
{
    if (!命令 || !*命令) {
        return false;
    }
    const char *词 = NULL;
    size_t 词长度 = 0;
    bool 有词 = false;
    const char *游标 = 命令;
    while (*游标) {
        while (*游标 && (isspace((unsigned char)*游标) ||
                         *游标 == ';' || *游标 == '&' || *游标 == '|' ||
                         *游标 == '(' || *游标 == ')' || *游标 == '`')) {
            游标++;
        }
        if (!*游标) {
            break;
        }
        /* 引号片段不视为命令名，但内容仍参与检测（如 sh -c "rm -rf x"）。 */
        if (*游标 == '"' || *游标 == '\'') {
            char 引号 = *游标++;
            const char *起 = 游标;
            while (*游标 && *游标 != 引号) {
                if (*游标 == '\\' && 游标[1]) {
                    游标 += 2;
                } else {
                    游标++;
                }
            }
            if (命令含删除操作(起)) {
                return true;
            }
            if (*游标 == 引号) {
                游标++;
            }
            continue;
        }
        词 = 游标;
        while (*游标 && !isspace((unsigned char)*游标) &&
               *游标 != ';' && *游标 != '&' && *游标 != '|' &&
               *游标 != '(' && *游标 != ')' && *游标 != '`' &&
               *游标 != '>' && *游标 != '<') {
            游标++;
        }
        词长度 = (size_t)(游标 - 词);
        有词 = 词长度 > 0;
        if (!有词) {
            continue;
        }
        /* 环境赋值前缀 FOO=bar rm ... 跳过赋值词。 */
        bool 赋值 = false;
        for (size_t 索引 = 0; 索引 < 词长度; 索引++) {
            if (词[索引] == '=') {
                赋值 = 索引 > 0;
                break;
            }
        }
        if (赋值) {
            continue;
        }
        /* 命令名可能带路径：/bin/rm、/system/bin/rm。 */
        const char *基名 = 词;
        for (size_t 索引 = 0; 索引 < 词长度; 索引++) {
            if (词[索引] == '/') {
                基名 = 词 + 索引 + 1;
            }
        }
        size_t 基长度 = 词长度 - (size_t)(基名 - 词);
        static const char *const 删除命令[] = {
            "rm", "rmdir", "unlink", "shred", "truncate", "wipe",
            "del", "erase", "remove", "rmtree", NULL,
        };
        for (size_t 索引 = 0; 删除命令[索引]; 索引++) {
            if (strlen(删除命令[索引]) == 基长度 &&
                strncmp(基名, 删除命令[索引], 基长度) == 0) {
                return true;
            }
        }
        /* find ... -delete / -exec rm。 */
        if (基长度 == 4 && strncmp(基名, "find", 4) == 0) {
            const char *后续 = 游标;
            while (*后续) {
                if (strncmp(后续, "-delete", 7) == 0 &&
                    (后续[7] == '\0' ||
                     !词边界字符(后续[7]))) {
                    return true;
                }
                if (strncmp(后续, "-exec", 5) == 0 &&
                    (后续[5] == '\0' || isspace((unsigned char)后续[5]))) {
                    if (命令含删除操作(后续 + 5)) {
                        return true;
                    }
                }
                后续++;
            }
        }
        /* 重定向到 /dev/null 之外不删文件；这里只认显式删除命令。
         * sed -i / mv / cp 覆盖不在此列，避免把正常开发操作都拦下来。 */
    }
    return false;
}

static bool 参数含删除命令(yyjson_val *根)
{
    if (!yyjson_is_obj(根)) {
        return false;
    }
    const char *命令 = NULL;
    yyjson_val *值 = yyjson_obj_get(根, "command");
    if (yyjson_is_str(值)) {
        命令 = yyjson_get_str(值);
    }
    if (!命令) {
        值 = yyjson_obj_get(根, "cmd");
        if (yyjson_is_str(值)) {
            命令 = yyjson_get_str(值);
        }
    }
    return 命令含删除操作(命令);
}

static bool 参数含pkg删除(yyjson_val *根)
{
    if (!yyjson_is_obj(根)) {
        return false;
    }
    yyjson_val *值 = yyjson_obj_get(根, "args");
    if (!yyjson_is_str(值)) {
        return false;
    }
    const char *参数 = yyjson_get_str(值);
    if (!参数) {
        return false;
    }
    /* pkg remove/-R/clean/-Sc 会删除包目录或缓存。 */
    const char *游标 = 参数;
    while (*游标) {
        while (*游标 && isspace((unsigned char)*游标)) {
            游标++;
        }
        const char *起 = 游标;
        while (*游标 && !isspace((unsigned char)*游标)) {
            游标++;
        }
        size_t 长度 = (size_t)(游标 - 起);
        if (长度 == 6 && strncmp(起, "remove", 6) == 0) {
            return true;
        }
        if (长度 == 5 && strncmp(起, "clean", 5) == 0) {
            return true;
        }
        if (长度 >= 2 && 起[0] == '-' && 起[1] != '-') {
            for (size_t 索引 = 1; 索引 < 长度; 索引++) {
                if (起[索引] == 'R' || 起[索引] == 'c') {
                    return true;
                }
            }
        }
    }
    return false;
}

static bool 工具名像删除(const char *名称)
{
    if (!名称 || !*名称) {
        return false;
    }
    char 小写[128];
    size_t 索引 = 0;
    for (; 名称[索引] && 索引 + 1 < sizeof(小写); 索引++) {
        小写[索引] = (char)tolower((unsigned char)名称[索引]);
    }
    小写[索引] = '\0';
    static const char *const 删除词[] = {
        "delete", "remove", "unlink", "rmdir", "shred", "wipe",
        "destroy", "drop", "clear", "purge", "truncate", NULL,
    };
    for (size_t 词索引 = 0; 删除词[词索引]; 词索引++) {
        const char *词 = 删除词[词索引];
        size_t 词长度 = strlen(词);
        for (size_t 位置 = 0; 位置 + 词长度 <= 索引; 位置++) {
            bool 左边界 = 位置 == 0 || !词边界字符(小写[位置 - 1]);
            bool 右边界 = 位置 + 词长度 == 索引 ||
                           !词边界字符(小写[位置 + 词长度]);
            if (左边界 && 右边界 &&
                strncmp(小写 + 位置, 词, 词长度) == 0) {
                return true;
            }
        }
    }
    return false;
}

bool 工具调用会删除文件(const ag_tool_spec *规格, const char *参数JSON)
{
    if (!规格 || !规格->破坏性) {
        return false;
    }
    yyjson_doc *文档 = NULL;
    yyjson_val *根 = NULL;
    if (参数JSON && *参数JSON) {
        文档 = yyjson_read(参数JSON, strlen(参数JSON), 0);
        根 = 文档 ? yyjson_doc_get_root(文档) : NULL;
    }
    bool 删除 = false;
    const char *名称 = 规格->名称 ? 规格->名称 : "";
    if (strcmp(名称, "shell_run") == 0 || strcmp(名称, "device_shell") == 0) {
        删除 = 参数含删除命令(根);
    } else if (strcmp(名称, "pkg") == 0) {
        删除 = 参数含pkg删除(根);
    } else if (strcmp(名称, "job_kill") == 0) {
        /* 终止后台进程不是文件删除。 */
        删除 = false;
    } else if (strcmp(名称, "net_fetch") == 0 ||
               strcmp(名称, "device_backend") == 0) {
        /* 覆盖单个下载目标/切换后端不算删除；保留破坏性标记仅用于显式
         * 删除类工具的扩展。 */
        删除 = false;
    } else {
        删除 = 工具名像删除(名称);
    }
    if (文档) {
        yyjson_doc_free(文档);
    }
    return 删除;
}

bool 设置工具输出(ag_tool_hook_info *信息, const char *文本, bool 是错误)
{
    if (!信息 || !信息->输出) {
        return false;
    }
    char *副本 = 复制文本(文本 ? 文本 : "");
    if (!副本) {
        return false;
    }
    free(信息->输出->文本);
    信息->输出->文本 = 副本;
    信息->输出->是错误 = 是错误;
    return true;
}

void 释放工具输出(ag_tool_output *输出)
{
    if (输出) {
        free(输出->文本);
        输出->文本 = NULL;
        输出->是错误 = false;
    }
}
