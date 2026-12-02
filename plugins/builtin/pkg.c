#include "agent/kernel.h"
#include "agent/path_safety.h"
#include "agent/runtime.h"
#include "agent/tools.h"
#include "agent/workspace.h"

#include "domain.h"
#include "pkg_net.h"
#include "tool_common.h"

#include "yyjson.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PKG_JSON上限 (32u * 1024u * 1024u)
#define PKG_输出上限 (512u * 1024u)

typedef struct 字符串列表 {
    char **项;
    size_t 数量;
    size_t 容量;
} 字符串列表;

typedef struct 仓库项 {
    char *名称;
    char *版本;
    char *架构;
    char *地址;
    char *备用源;
    char *摘要;
    char *描述;
    char *目录;
    long long 大小;
    字符串列表 命令;
    字符串列表 依赖;
    字符串列表 环境;
} 仓库项;

typedef struct 仓库表 {
    仓库项 *项;
    size_t 数量;
} 仓库表;

typedef struct 已安装项 {
    char *名称;
    char *版本;
    char *目录;
    字符串列表 命令;
    字符串列表 文件;
    字符串列表 依赖;
} 已安装项;

typedef struct 已安装表 {
    已安装项 *项;
    size_t 数量;
} 已安装表;

typedef struct pkg状态 {
    char *仓库URL;
    char *根目录;
    char *垫片路径;
} pkg状态;

typedef struct 安装选项 {
    bool 需要;
    bool 打印;
    bool 只下载;
    const char *垫片;
} 安装选项;

typedef struct pkg选项 {
    bool 同步;
    bool 搜索;
    bool 信息;
    bool 安装;
    bool 升级;
    bool 列出;
    bool 文件;
    bool 卸载;
    bool 清理;
    bool 已安装信息;
    bool 只下载;
    bool 打印;
    bool 需要;
    char *仓库源;
    字符串列表 操作数;
} pkg选项;

static const char *当前架构(void)
{
#if defined(__aarch64__)
    return "arm64-v8a";
#elif defined(__x86_64__)
    return "x86_64";
#elif defined(__arm__)
    return "armeabi-v7a";
#elif defined(__i386__)
    return "x86";
#else
    return "unknown";
#endif
}

static bool 合法标识(const char *文本)
{
    if (!文本 || !*文本) {
        return false;
    }
    for (const char *指针 = 文本; *指针; 指针++) {
        unsigned char 字符 = (unsigned char)*指针;
        if (!(isalnum(字符) || 字符 == '.' || 字符 == '_' ||
              字符 == '+' || 字符 == '-' || 字符 == '~')) {
            return false;
        }
    }
    return true;
}

static bool 合法命令路径(const char *路径)
{
    if (!路径 || !*路径 || 路径[0] == '/') {
        return false;
    }
    const char *指针 = 路径;
    while (*指针) {
        const char *斜杠 = strchr(指针, '/');
        size_t 长度 = 斜杠 ? (size_t)(斜杠 - 指针) : strlen(指针);
        if (长度 == 0 ||
            (长度 == 2 && 指针[0] == '.' && 指针[1] == '.')) {
            return false;
        }
        if (!斜杠) {
            break;
        }
        指针 = 斜杠 + 1;
    }
    return true;
}

static bool 列表包含(const 字符串列表 *列表, const char *文本)
{
    for (size_t 索引 = 0; 索引 < 列表->数量; 索引++) {
        if (strcmp(列表->项[索引], 文本) == 0) {
            return true;
        }
    }
    return false;
}

static bool 列表追加(字符串列表 *列表, const char *文本)
{
    if (列表->数量 == 列表->容量) {
        size_t 新容量 = 列表->容量 ? 列表->容量 * 2 : 8;
        char **新项 = 重新分配内存(列表->项, 新容量 * sizeof(char *));
        if (!新项) {
            return false;
        }
        列表->项 = 新项;
        列表->容量 = 新容量;
    }
    列表->项[列表->数量] = 复制文本(文本);
    if (!列表->项[列表->数量]) {
        return false;
    }
    列表->数量++;
    return true;
}

static void 列表释放(字符串列表 *列表)
{
    for (size_t 索引 = 0; 索引 < 列表->数量; 索引++) {
        释放内存(列表->项[索引]);
    }
    释放内存(列表->项);
    memset(列表, 0, sizeof(*列表));
}

static void 追加格式(ag_buf *缓冲, const char *格式, ...)
{
    va_list ap;
    va_start(ap, 格式);
    char 栈[1024];
    int 需要 = vsnprintf(栈, sizeof(栈), 格式, ap);
    va_end(ap);
    if (需要 < 0) {
        return;
    }
    if ((size_t)需要 < sizeof(栈)) {
        缓冲追加字符串(缓冲, 栈);
        return;
    }
    char *文本 = 分配内存((size_t)需要 + 1);
    if (!文本) {
        return;
    }
    va_start(ap, 格式);
    vsnprintf(文本, (size_t)需要 + 1, 格式, ap);
    va_end(ap);
    缓冲追加字符串(缓冲, 文本);
    释放内存(文本);
}

static char *取出文本(ag_buf *缓冲)
{
    char *文本 = 取出缓冲(缓冲);
    if (!文本) {
        文本 = 复制文本("");
    }
    return 文本;
}

static bool 读取JSON文件(const char *路径, yyjson_doc **文档, ag_error *错误)
{
    if (access(路径, F_OK) != 0) {
        设置错误(错误, AG_ERR_IO, "file not found: %s", 路径);
        return false;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    if (!文件读取(路径, &数据, PKG_JSON上限, 错误)) {
        释放缓冲(&数据);
        return false;
    }
    yyjson_doc *结果 = yyjson_read(数据.数据 ? 数据.数据 : "", 数据.长度, 0);
    释放缓冲(&数据);
    if (!结果) {
        设置错误(错误, AG_ERR_INVALID, "invalid JSON: %s", 路径);
        return false;
    }
    *文档 = 结果;
    return true;
}

static bool 读取字符串列表(yyjson_val *数组, 字符串列表 *列表,
                            ag_error *错误)
{
    if (!数组) {
        return true;
    }
    if (!yyjson_is_arr(数组)) {
        设置错误(错误, AG_ERR_INVALID, "expected string array");
        return false;
    }
    size_t 数量 = yyjson_arr_size(数组);
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        yyjson_val *值 = yyjson_arr_get(数组, 索引);
        if (!yyjson_is_str(值) || !列表追加(列表, yyjson_get_str(值))) {
            设置错误(错误, AG_ERR_NOMEM, "cannot store string list");
            return false;
        }
    }
    return true;
}

static bool 载入仓库(const char *路径, 仓库表 *表, ag_error *错误)
{
    memset(表, 0, sizeof(*表));
    yyjson_doc *文档 = NULL;
    if (!读取JSON文件(路径, &文档, 错误)) {
        return false;
    }
    bool 成功 = false;
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *数组 = yyjson_obj_get(根, "packages");
    if (!数组 || !yyjson_is_arr(数组)) {
        设置错误(错误, AG_ERR_INVALID, "repo.json has no packages array");
        goto 结束;
    }
    size_t 数量 = yyjson_arr_size(数组);
    表->项 = 分配清零内存(数量 ? 数量 : 1, sizeof(仓库项));
    if (!表->项) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        goto 结束;
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        yyjson_val *对象 = yyjson_arr_get(数组, 索引);
        if (!yyjson_is_obj(对象)) {
            continue;
        }
        yyjson_val *名称 = yyjson_obj_get(对象, "name");
        yyjson_val *版本 = yyjson_obj_get(对象, "version");
        if (!yyjson_is_str(名称) || !yyjson_is_str(版本)) {
            设置错误(错误, AG_ERR_INVALID,
                    "repo package is missing name or version");
            goto 结束;
        }
        仓库项 *项 = &表->项[表->数量];
        项->名称 = 复制文本(yyjson_get_str(名称));
        项->版本 = 复制文本(yyjson_get_str(版本));
        yyjson_val *架构 = yyjson_obj_get(对象, "arch");
        yyjson_val *地址 = yyjson_obj_get(对象, "url");
        yyjson_val *备用 = yyjson_obj_get(对象, "fallback");
        if (!yyjson_is_str(备用)) {
            备用 = yyjson_obj_get(对象, "mirror");
        }
        yyjson_val *摘要 = yyjson_obj_get(对象, "sha256");
        yyjson_val *描述 = yyjson_obj_get(对象, "description");
        yyjson_val *目录 = yyjson_obj_get(对象, "dir");
        yyjson_val *大小 = yyjson_obj_get(对象, "size");
        项->架构 = yyjson_is_str(架构) ? 复制文本(yyjson_get_str(架构)) : NULL;
        项->地址 = yyjson_is_str(地址) ? 复制文本(yyjson_get_str(地址)) : NULL;
        项->备用源 = yyjson_is_str(备用) ? 复制文本(yyjson_get_str(备用)) : NULL;
        项->摘要 = yyjson_is_str(摘要) ? 复制文本(yyjson_get_str(摘要)) : NULL;
        项->描述 = yyjson_is_str(描述) ? 复制文本(yyjson_get_str(描述)) : NULL;
        项->目录 = yyjson_is_str(目录) ? 复制文本(yyjson_get_str(目录)) : NULL;
        项->大小 = yyjson_is_int(大小) ? yyjson_get_sint(大小) : 0;
        if (!项->名称 || !项->版本 ||
            !读取字符串列表(yyjson_obj_get(对象, "bin"), &项->命令, 错误) ||
            !读取字符串列表(yyjson_obj_get(对象, "deps"), &项->依赖, 错误) ||
            !读取字符串列表(yyjson_obj_get(对象, "env"), &项->环境, 错误)) {
            设置错误(错误, AG_ERR_NOMEM, "cannot load repo package");
            goto 结束;
        }
        表->数量++;
    }
    成功 = true;
结束:
    if (!成功) {
        for (size_t 索引 = 0; 索引 < 表->数量; 索引++) {
            仓库项 *项 = &表->项[索引];
            释放内存(项->名称);
            释放内存(项->版本);
            释放内存(项->架构);
            释放内存(项->地址);
            释放内存(项->备用源);
            释放内存(项->摘要);
            释放内存(项->描述);
            释放内存(项->目录);
            列表释放(&项->命令);
            列表释放(&项->依赖);
            列表释放(&项->环境);
        }
        释放内存(表->项);
        memset(表, 0, sizeof(*表));
    }
    yyjson_doc_free(文档);
    return 成功;
}

static void 释放仓库(仓库表 *表)
{
    for (size_t 索引 = 0; 索引 < 表->数量; 索引++) {
        仓库项 *项 = &表->项[索引];
        释放内存(项->名称);
        释放内存(项->版本);
        释放内存(项->架构);
        释放内存(项->地址);
        释放内存(项->备用源);
        释放内存(项->摘要);
        释放内存(项->描述);
        释放内存(项->目录);
        列表释放(&项->命令);
        列表释放(&项->依赖);
        列表释放(&项->环境);
    }
    释放内存(表->项);
    memset(表, 0, sizeof(*表));
}

static 仓库项 *查找仓库项(仓库表 *表, const char *名称)
{
    for (size_t 索引 = 0; 索引 < 表->数量; 索引++) {
        if (strcmp(表->项[索引].名称, 名称) == 0) {
            return &表->项[索引];
        }
    }
    return NULL;
}

static bool 载入已安装(const char *路径, 已安装表 *表, ag_error *错误)
{
    memset(表, 0, sizeof(*表));
    if (access(路径, F_OK) != 0) {
        return true;
    }
    yyjson_doc *文档 = NULL;
    if (!读取JSON文件(路径, &文档, 错误)) {
        return false;
    }
    bool 成功 = false;
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *数组 = yyjson_obj_get(根, "packages");
    if (数组 && !yyjson_is_arr(数组)) {
        设置错误(错误, AG_ERR_INVALID, "installed.json is invalid");
        goto 结束;
    }
    size_t 数量 = 数组 ? yyjson_arr_size(数组) : 0;
    表->项 = 分配清零内存(数量 ? 数量 : 1, sizeof(已安装项));
    if (!表->项) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        goto 结束;
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        yyjson_val *对象 = yyjson_arr_get(数组, 索引);
        if (!yyjson_is_obj(对象)) {
            continue;
        }
        yyjson_val *名称 = yyjson_obj_get(对象, "name");
        yyjson_val *版本 = yyjson_obj_get(对象, "version");
        yyjson_val *目录 = yyjson_obj_get(对象, "dir");
        if (!yyjson_is_str(名称) || !yyjson_is_str(版本) ||
            !yyjson_is_str(目录)) {
            continue;
        }
        已安装项 *项 = &表->项[表->数量];
        项->名称 = 复制文本(yyjson_get_str(名称));
        项->版本 = 复制文本(yyjson_get_str(版本));
        项->目录 = 复制文本(yyjson_get_str(目录));
        if (!项->名称 || !项->版本 || !项->目录 ||
            !读取字符串列表(yyjson_obj_get(对象, "bin"), &项->命令, 错误) ||
            !读取字符串列表(yyjson_obj_get(对象, "files"), &项->文件,
                           错误) ||
            !读取字符串列表(yyjson_obj_get(对象, "deps"), &项->依赖,
                           错误)) {
            设置错误(错误, AG_ERR_NOMEM, "cannot load installed package");
            goto 结束;
        }
        表->数量++;
    }
    成功 = true;
结束:
    if (!成功) {
        for (size_t 索引 = 0; 索引 < 表->数量; 索引++) {
            已安装项 *项 = &表->项[索引];
            释放内存(项->名称);
            释放内存(项->版本);
            释放内存(项->目录);
            列表释放(&项->命令);
            列表释放(&项->文件);
            列表释放(&项->依赖);
        }
        释放内存(表->项);
        memset(表, 0, sizeof(*表));
    }
    yyjson_doc_free(文档);
    return 成功;
}

static void 释放已安装(已安装表 *表)
{
    for (size_t 索引 = 0; 索引 < 表->数量; 索引++) {
        已安装项 *项 = &表->项[索引];
        释放内存(项->名称);
        释放内存(项->版本);
        释放内存(项->目录);
        列表释放(&项->命令);
        列表释放(&项->文件);
        列表释放(&项->依赖);
    }
    释放内存(表->项);
    memset(表, 0, sizeof(*表));
}

static bool 写已安装(const char *路径, 已安装表 *表, ag_error *错误)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    yyjson_mut_obj_add_val(文档, 根, "packages", 数组);
    for (size_t 索引 = 0; 索引 < 表->数量; 索引++) {
        已安装项 *项 = &表->项[索引];
        yyjson_mut_val *对象 = yyjson_mut_arr_add_obj(文档, 数组);
        yyjson_mut_obj_add_strcpy(文档, 对象, "name", 项->名称);
        yyjson_mut_obj_add_strcpy(文档, 对象, "version", 项->版本);
        yyjson_mut_obj_add_strcpy(文档, 对象, "dir", 项->目录);
        yyjson_mut_val *命令 = yyjson_mut_arr(文档);
        for (size_t 序号 = 0; 序号 < 项->命令.数量; 序号++) {
            yyjson_mut_arr_add_strcpy(文档, 命令, 项->命令.项[序号]);
        }
        yyjson_mut_obj_add_val(文档, 对象, "bin", 命令);
        yyjson_mut_val *文件 = yyjson_mut_arr(文档);
        for (size_t 序号 = 0; 序号 < 项->文件.数量; 序号++) {
            yyjson_mut_arr_add_strcpy(文档, 文件, 项->文件.项[序号]);
        }
        yyjson_mut_obj_add_val(文档, 对象, "files", 文件);
        yyjson_mut_val *依赖 = yyjson_mut_arr(文档);
        for (size_t 序号 = 0; 序号 < 项->依赖.数量; 序号++) {
            yyjson_mut_arr_add_strcpy(文档, 依赖, 项->依赖.项[序号]);
        }
        yyjson_mut_obj_add_val(文档, 对象, "deps", 依赖);
    }
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, 0, &长度);
    bool 成功 = false;
    if (文本) {
        成功 = 原子写文件(路径, 文本, 长度, 错误);
        free(文本);
    } else {
        设置错误(错误, AG_ERR_NOMEM, "cannot serialize installed.json");
    }
    yyjson_mut_doc_free(文档);
    return 成功;
}

static 已安装项 *查找已安装(已安装表 *表, const char *名称)
{
    for (size_t 索引 = 0; 索引 < 表->数量; 索引++) {
        if (strcmp(表->项[索引].名称, 名称) == 0) {
            return &表->项[索引];
        }
    }
    return NULL;
}

static void 清空已安装项(已安装项 *项)
{
    释放内存(项->名称);
    释放内存(项->版本);
    释放内存(项->目录);
    列表释放(&项->命令);
    列表释放(&项->文件);
    列表释放(&项->依赖);
    memset(项, 0, sizeof(*项));
}

static bool 注册已安装(已安装表 *表, const char *名称, const char *版本,
                        const char *目录, const 字符串列表 *命令,
                        const 字符串列表 *文件, const 字符串列表 *依赖,
                        ag_error *错误)
{
    已安装项 *项 = 查找已安装(表, 名称);
    if (项) {
        清空已安装项(项);
    } else {
        已安装项 *新项 = 重新分配内存(表->项,
                (表->数量 + 1) * sizeof(已安装项));
        if (!新项) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return false;
        }
        表->项 = 新项;
        项 = &表->项[表->数量++];
        memset(项, 0, sizeof(*项));
    }
    项->名称 = 复制文本(名称);
    项->版本 = 复制文本(版本);
    项->目录 = 复制文本(目录);
    if (!项->名称 || !项->版本 || !项->目录) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    for (size_t 索引 = 0; 索引 < 命令->数量; 索引++) {
        if (!列表追加(&项->命令, 命令->项[索引])) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return false;
        }
    }
    for (size_t 索引 = 0; 文件 && 索引 < 文件->数量; 索引++) {
        if (!列表追加(&项->文件, 文件->项[索引])) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return false;
        }
    }
    for (size_t 索引 = 0; 依赖 && 索引 < 依赖->数量; 索引++) {
        if (!列表追加(&项->依赖, 依赖->项[索引])) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return false;
        }
    }
    return true;
}

static bool 移除已安装(已安装表 *表, const char *名称)
{
    for (size_t 索引 = 0; 索引 < 表->数量; 索引++) {
        if (strcmp(表->项[索引].名称, 名称) != 0) {
            continue;
        }
        清空已安装项(&表->项[索引]);
        memmove(&表->项[索引], &表->项[索引 + 1],
                (表->数量 - 索引 - 1) * sizeof(已安装项));
        表->数量--;
        return true;
    }
    return false;
}

static bool 取根目录(pkg状态 *状态, const ag_tool_exec *执行,
                      char 根[PATH_MAX], ag_error *错误)
{
    if (状态 && 状态->根目录 && *状态->根目录) {
        int 长度 = snprintf(根, PATH_MAX, "%s", 状态->根目录);
        if (长度 < 0 || 长度 >= PATH_MAX) {
            设置错误(错误, AG_ERR_LIMIT, "toolchain path too long");
            return false;
        }
    } else {
#if defined(__ANDROID__)
        设置错误(错误, AG_ERR_INVALID,
                "tools.pkg root is not configured; the Android app should pass "
                "config.root = <filesDir>/toolchain");
        return false;
#else
        const char *基础 = getenv("XDG_DATA_HOME");
        char 回退[PATH_MAX];
        if (!基础 || !*基础) {
            const char *主目录 = getenv("HOME");
            if (!主目录 || !*主目录) {
                设置错误(错误, AG_ERR_INVALID,
                        "cannot determine toolchain root; set HOME or "
                        "XDG_DATA_HOME");
                return false;
            }
            int 长度 = snprintf(回退, sizeof(回退), "%s/.local/share",
                                主目录);
            if (长度 < 0 || (size_t)长度 >= sizeof(回退)) {
                设置错误(错误, AG_ERR_LIMIT, "toolchain path too long");
                return false;
            }
            基础 = 回退;
        }
        int 长度 = snprintf(根, PATH_MAX, "%s/androidagent/toolchain", 基础);
        if (长度 < 0 || 长度 >= PATH_MAX) {
            设置错误(错误, AG_ERR_LIMIT, "toolchain path too long");
            return false;
        }
#endif
    }
    static const char *子目录[] = {"pkg", "bin", "cache", "home", "tmp"};
    if (!创建目录(根, 错误)) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < AG_ARRAY_LEN(子目录); 索引++) {
        char 路径[PATH_MAX];
        if (!拼接路径(路径, sizeof(路径), 根, 子目录[索引]) ||
            !创建目录(路径, 错误)) {
            设置错误(错误, AG_ERR_LIMIT, "toolchain path too long");
            return false;
        }
    }
    return true;
}

static bool 包相对目录(const 仓库项 *项, char 输出[PATH_MAX],
                        ag_error *错误)
{
    if (项->目录 && *项->目录) {
        if (!合法命令路径(项->目录)) {
            设置错误(错误, AG_ERR_INVALID,
                    "invalid package directory: %s", 项->目录);
            return false;
        }
        int 长度 = snprintf(输出, PATH_MAX, "%s", 项->目录);
        if (长度 < 0 || 长度 >= PATH_MAX) {
            设置错误(错误, AG_ERR_LIMIT, "package path too long");
            return false;
        }
        return true;
    }
    if (!合法标识(项->名称) || !合法标识(项->版本)) {
        设置错误(错误, AG_ERR_INVALID,
                "invalid package name or version: %s/%s", 项->名称,
                项->版本);
        return false;
    }
    int 长度 = snprintf(输出, PATH_MAX, "pkg/%s-%s", 项->名称, 项->版本);
    if (长度 < 0 || 长度 >= PATH_MAX) {
        设置错误(错误, AG_ERR_LIMIT, "package path too long");
        return false;
    }
    return true;
}

static void 追加单引号值(ag_buf *缓冲, const char *值)
{
    缓冲追加字符(缓冲, '\'');
    for (const char *指针 = 值; *指针; 指针++) {
        if (*指针 == '\'') {
            缓冲追加字符串(缓冲, "'\\''");
        } else {
            缓冲追加字符(缓冲, *指针);
        }
    }
    缓冲追加字符(缓冲, '\'');
}

static bool 写包装脚本(const char *根, const char *包目录相对,
                        const char *命令路径, const 字符串列表 *环境,
                        const char *垫片, ag_error *错误)
{
    if (!合法命令路径(命令路径)) {
        设置错误(错误, AG_ERR_INVALID, "invalid bin path: %s", 命令路径);
        return false;
    }
    const char *基名 = strrchr(命令路径, '/');
    基名 = 基名 ? 基名 + 1 : 命令路径;
    if (!*基名 || strchr(基名, '/')) {
        设置错误(错误, AG_ERR_INVALID, "invalid bin name: %s", 命令路径);
        return false;
    }
    char 工具[PATH_MAX];
    int 工具长度 = snprintf(工具, sizeof(工具), "%s/%s/%s", 根,
                            包目录相对, 命令路径);
    if (工具长度 < 0 || (size_t)工具长度 >= sizeof(工具)) {
        设置错误(错误, AG_ERR_LIMIT, "tool path too long");
        return false;
    }
    char 包装[PATH_MAX];
    int 包装长度 = snprintf(包装, sizeof(包装), "%s/bin/%s", 根, 基名);
    if (包装长度 < 0 || (size_t)包装长度 >= sizeof(包装)) {
        设置错误(错误, AG_ERR_LIMIT, "wrapper path too long");
        return false;
    }
    char 包根[PATH_MAX];
    int 包根长度 = snprintf(包根, sizeof(包根), "%s/%s", 根, 包目录相对);
    if (包根长度 < 0 || (size_t)包根长度 >= sizeof(包根)) {
        设置错误(错误, AG_ERR_LIMIT, "package path too long");
        return false;
    }
    char 路径值[PATH_MAX];
    char 主目录[PATH_MAX];
    char 临时[PATH_MAX];
    if (!拼接路径(路径值, sizeof(路径值), 根, "bin") ||
        !拼接路径(主目录, sizeof(主目录), 根, "home") ||
        !拼接路径(临时, sizeof(临时), 根, "tmp")) {
        设置错误(错误, AG_ERR_LIMIT, "toolchain path too long");
        return false;
    }
    char 搜索路径[PATH_MAX];
#if defined(__ANDROID__)
    int 长度 = snprintf(搜索路径, sizeof(搜索路径),
                        "%s:/system/bin:/system/xbin", 路径值);
#else
    int 长度 = snprintf(搜索路径, sizeof(搜索路径),
                        "%s:/usr/local/bin:/usr/bin:/bin", 路径值);
#endif
    if (长度 < 0 || (size_t)长度 >= sizeof(搜索路径)) {
        设置错误(错误, AG_ERR_LIMIT, "PATH too long");
        return false;
    }
    ag_buf 内容;
    初始化缓冲(&内容);
#if defined(__ANDROID__)
    缓冲追加字符串(&内容, "#!/system/bin/sh\n");
#else
    缓冲追加字符串(&内容, "#!/bin/sh\n");
#endif
    缓冲追加字符串(&内容, "export PATH=");
    追加单引号值(&内容, 搜索路径);
    缓冲追加字符串(&内容, "\nexport HOME=");
    追加单引号值(&内容, 主目录);
    缓冲追加字符串(&内容, "\nexport TMPDIR=");
    追加单引号值(&内容, 临时);
    缓冲追加字符串(&内容, "\nexport PREFIX=");
    追加单引号值(&内容, 包根);
    缓冲追加字符串(&内容, "\n");
    for (size_t 索引 = 0; 环境 && 索引 < 环境->数量; 索引++) {
        const char *项 = 环境->项[索引];
        const char *等号 = strchr(项, '=');
        if (!等号 || 等号 == 项) {
            设置错误(错误, AG_ERR_INVALID, "invalid package env: %s", 项);
            释放缓冲(&内容);
            return false;
        }
        for (const char *字符 = 项; 字符 < 等号; 字符++) {
            if (!(isalnum((unsigned char)*字符) || *字符 == '_')) {
                设置错误(错误, AG_ERR_INVALID,
                        "invalid package env name: %s", 项);
                释放缓冲(&内容);
                return false;
            }
        }
        ag_buf 值;
        初始化缓冲(&值);
        for (const char *字符 = 等号 + 1; *字符;) {
            if (strncmp(字符, "@{PREFIX}",
                        sizeof("@{PREFIX}") - 1) == 0) {
                缓冲追加字符串(&值, 包根);
                字符 += sizeof("@{PREFIX}") - 1;
            } else {
                缓冲追加字符(&值, *字符);
                字符++;
            }
        }
        缓冲追加字符串(&内容, "export ");
        缓冲追加(&内容, 项, (size_t)(等号 - 项));
        缓冲追加字符(&内容, '=');
        追加单引号值(&内容, 值.数据 ? 值.数据 : "");
        缓冲追加字符(&内容, '\n');
        释放缓冲(&值);
    }
    if (垫片 && *垫片) {
        /* 子进程（make、编译器 driver、git helper）继承垫片；垫片接管
         * 工具链根目录和 shell 当前工作区，系统命令仍走原来的 exec。 */
        缓冲追加字符串(&内容, "export LD_PRELOAD=");
        追加单引号值(&内容, 垫片);
        缓冲追加字符串(&内容, "\nexport AG_EXEC_ROOT=");
        追加单引号值(&内容, 根);
        缓冲追加字符串(&内容, "\nexport AG_PACKAGE_PREFIX=");
        追加单引号值(&内容, 包根);
        缓冲追加字符(&内容, '\n');
    }
#if defined(__ANDROID__)
    if (垫片 && *垫片) {
        /* 包里的 bin 可能是 ELF，也可能是 pip 这样的脚本。让子 sh 带着
         * 垫片启动，由垫片决定走 linker64 还是 shebang 解释器。 */
        缓冲追加字符串(&内容,
                        "exec /system/bin/sh -c 'exec \"$0\" \"$@\"' ");
        追加单引号值(&内容, 工具);
        缓冲追加字符串(&内容, " \"$@\"\n");
    } else {
        /* 动态 PIE 由系统 linker 加载；App 身份不能直接 exec 自己的数据。 */
        const char *动态链接器 =
#if defined(__LP64__)
            "/system/bin/linker64";
#else
            "/system/bin/linker";
#endif
        缓冲追加字符串(&内容, "exec ");
        缓冲追加字符串(&内容, 动态链接器);
        缓冲追加字符(&内容, ' ');
        追加单引号值(&内容, 工具);
        缓冲追加字符串(&内容, " \"$@\"\n");
    }
#else
    缓冲追加字符串(&内容, "exec ");
    追加单引号值(&内容, 工具);
    缓冲追加字符串(&内容, " \"$@\"\n");
#endif
    bool 成功 = false;
    if (原子写文件(包装, 内容.数据, 内容.长度, 错误)) {
        成功 = chmod(包装, 0755) == 0;
        if (!成功) {
            设置错误(错误, AG_ERR_IO, "cannot chmod %s: %s", 包装,
                    strerror(errno));
        }
    }
    释放缓冲(&内容);
    return 成功;
}

static bool 架构匹配(const char *架构)
{
    if (!架构 || !*架构 || strcmp(架构, "any") == 0) {
        return true;
    }
    return strcmp(架构, 当前架构()) == 0;
}

static bool 解析安装顺序(仓库表 *仓库, const char *名称,
                          字符串列表 *顺序, 字符串列表 *栈,
                          ag_error *错误)
{
    if (列表包含(顺序, 名称)) {
        return true;
    }
    if (列表包含(栈, 名称)) {
        设置错误(错误, AG_ERR_CONFLICT, "dependency cycle at %s", 名称);
        return false;
    }
    仓库项 *项 = 查找仓库项(仓库, 名称);
    if (!项) {
        设置错误(错误, AG_ERR_INVALID, "package not found: %s", 名称);
        return false;
    }
    if (!列表追加(栈, 名称)) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    for (size_t 索引 = 0; 索引 < 项->依赖.数量; 索引++) {
        if (!解析安装顺序(仓库, 项->依赖.项[索引], 顺序, 栈, 错误)) {
            return false;
        }
    }
    栈->数量--;
    释放内存(栈->项[栈->数量]);
    栈->项[栈->数量] = NULL;
    return 列表追加(顺序, 名称);
}

static bool 收集目录文件(const char *目录, const char *相对,
                          字符串列表 *列表, ag_error *错误)
{
    DIR *句柄 = opendir(目录);
    if (!句柄) {
        设置错误(错误, AG_ERR_IO, "cannot open %s: %s", 目录,
                strerror(errno));
        return false;
    }
    bool 成功 = true;
    struct dirent *项;
    while ((项 = readdir(句柄)) != NULL) {
        if (strcmp(项->d_name, ".") == 0 || strcmp(项->d_name, "..") == 0) {
            continue;
        }
        char 路径[PATH_MAX];
        char 子相对[PATH_MAX];
        if (!拼接路径(路径, sizeof(路径), 目录, 项->d_name) ||
            (*相对
                 ? snprintf(子相对, sizeof(子相对), "%s/%s", 相对,
                            项->d_name) < 0
                 : snprintf(子相对, sizeof(子相对), "%s", 项->d_name) < 0)) {
            设置错误(错误, AG_ERR_LIMIT, "path too long");
            成功 = false;
            break;
        }
        struct stat 信息;
        if (lstat(路径, &信息) != 0) {
            continue;
        }
        if (S_ISDIR(信息.st_mode)) {
            if (!收集目录文件(路径, 子相对, 列表, 错误)) {
                成功 = false;
                break;
            }
        } else if (!列表追加(列表, 子相对)) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            成功 = false;
            break;
        }
    }
    closedir(句柄);
    return 成功;
}

static bool 文件被其他包拥有(const 已安装表 *表, const char *当前名称,
                              const char *相对目录, const char *相对)
{
    for (size_t 索引 = 0; 索引 < 表->数量; 索引++) {
        const 已安装项 *项 = &表->项[索引];
        if (strcmp(项->名称, 当前名称) == 0 ||
            strcmp(项->目录, 相对目录) != 0) {
            continue;
        }
        if (列表包含(&项->文件, 相对)) {
            return true;
        }
    }
    return false;
}

static void 删除包文件(const 已安装表 *表, const char *名称,
                        const char *相对目录, const char *目录,
                        const 字符串列表 *文件)
{
    for (size_t 索引 = 0; 索引 < 文件->数量; 索引++) {
        const char *相对 = 文件->项[索引];
        if (文件被其他包拥有(表, 名称, 相对目录, 相对)) {
            continue;
        }
        char 路径[PATH_MAX];
        int 长度 = snprintf(路径, sizeof(路径), "%s/%s", 目录, 相对);
        if (长度 > 0 && (size_t)长度 < sizeof(路径)) {
            unlink(路径);
        }
    }
}

static void 删除旧版本文件(const 已安装表 *表, const char *名称,
                            const char *相对目录, const char *目录,
                            const 字符串列表 *旧文件,
                            const 字符串列表 *新文件)
{
    for (size_t 索引 = 0; 索引 < 旧文件->数量; 索引++) {
        const char *相对 = 旧文件->项[索引];
        if (列表包含(新文件, 相对) ||
            文件被其他包拥有(表, 名称, 相对目录, 相对)) {
            continue;
        }
        char 路径[PATH_MAX];
        int 长度 = snprintf(路径, sizeof(路径), "%s/%s", 目录, 相对);
        if (长度 > 0 && (size_t)长度 < sizeof(路径)) {
            unlink(路径);
        }
    }
}

static bool 安装一项(const char *根, 仓库项 *项, 已安装表 *已安装,
                      const char *已安装文件, const 安装选项 *选项,
                      const ag_tool_exec *执行, ag_buf *输出, ag_error *错误)
{
    if (!架构匹配(项->架构)) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "%s is for %s, not %s",
                项->名称, 项->架构 ? 项->架构 : "any", 当前架构());
        return false;
    }
    if (!项->地址 || !*项->地址) {
        设置错误(错误, AG_ERR_INVALID, "%s has no download URL", 项->名称);
        return false;
    }
    if (!项->摘要 || !*项->摘要) {
        设置错误(错误, AG_ERR_INVALID, "%s has no sha256", 项->名称);
        return false;
    }
    已安装项 *现有 = 查找已安装(已安装, 项->名称);
    if (现有 && strcmp(现有->版本, 项->版本) == 0 && 选项->需要) {
        追加格式(输出, "  %s %s is up to date\n", 项->名称, 项->版本);
        return true;
    }
    char 包目录相对[PATH_MAX];
    if (!包相对目录(项, 包目录相对, 错误)) {
        return false;
    }
    char 缓存目录[PATH_MAX];
    int 缓存长度 = snprintf(缓存目录, sizeof(缓存目录), "%s/cache/%s/%s",
                            根, 项->名称, 项->版本);
    if (缓存长度 < 0 || (size_t)缓存长度 >= sizeof(缓存目录)) {
        设置错误(错误, AG_ERR_LIMIT, "cache path too long");
        return false;
    }
    char 归档[PATH_MAX];
    int 归档长度 = snprintf(归档, sizeof(归档), "%s.tar.gz", 缓存目录);
    if (归档长度 < 0 || (size_t)归档长度 >= sizeof(归档)) {
        设置错误(错误, AG_ERR_LIMIT, "cache path too long");
        return false;
    }
    if (!创建目录(缓存目录, 错误)) {
        return false;
    }
    ag_error 下载错误;
    清空错误(&下载错误);
    bool 下载成功 = pkg下载文件(项->地址, 归档, 项->摘要, 0, 执行,
                                 &下载错误);
    if (!下载成功 && 项->备用源 && *项->备用源) {
        追加格式(输出, "  primary download failed, trying fallback\n");
        清空错误(&下载错误);
        下载成功 = pkg下载文件(项->备用源, 归档, 项->摘要, 0, 执行,
                                 &下载错误);
    }
    if (!下载成功) {
        if (错误) {
            *错误 = 下载错误;
        }
        return false;
    }
    if (选项->只下载) {
        追加格式(输出, "  downloaded %s %s -> %s\n", 项->名称, 项->版本,
                归档);
        return true;
    }
    bool 共享 = 项->目录 && *项->目录;
    char 包目录[PATH_MAX];
    if (!拼接路径(包目录, sizeof(包目录), 根, 包目录相对)) {
        设置错误(错误, AG_ERR_LIMIT, "package path too long");
        return false;
    }
    if (共享) {
        if (!创建目录(包目录, 错误)) {
            return false;
        }
    } else if (!pkg删除目录(包目录, 错误) || !创建目录(包目录, 错误)) {
        return false;
    }
    字符串列表 文件;
    memset(&文件, 0, sizeof(文件));
    char 暂存[PATH_MAX] = {0};
    bool 成功 = true;
    bool 已合并 = false;
    if (共享) {
        int 暂存长 = snprintf(暂存, sizeof(暂存), "%s/tmp/install-%s-%ld",
                              根, 项->名称, (long)getpid());
        if (暂存长 < 0 || (size_t)暂存长 >= sizeof(暂存)) {
            设置错误(错误, AG_ERR_LIMIT, "install path too long");
            成功 = false;
        } else {
            pkg删除目录(暂存, NULL);
            if (!创建目录(暂存, 错误) ||
                !pkg安全解包(归档, 暂存, 错误) ||
                !收集目录文件(暂存, "", &文件, 错误)) {
                成功 = false;
            }
        }
        if (成功) {
            if (现有) {
                char 旧目录[PATH_MAX];
                if (!拼接路径(旧目录, sizeof(旧目录), 根,
                               现有->目录)) {
                    设置错误(错误, AG_ERR_LIMIT, "old package path too long");
                    成功 = false;
                } else if (strcmp(现有->目录, 包目录相对) != 0) {
                    if (现有->文件.数量 > 0) {
                        删除包文件(已安装, 项->名称, 现有->目录, 旧目录,
                                    &现有->文件);
                    } else {
                        pkg删除目录(旧目录, NULL);
                    }
                } else {
                    删除旧版本文件(已安装, 项->名称, 包目录相对, 包目录,
                                    &现有->文件, &文件);
                }
            }
        }
        if (成功 && !pkg合并目录(暂存, 包目录, 错误)) {
            成功 = false;
        }
        if (成功) {
            已合并 = true;
        }
        if (暂存[0]) {
            pkg删除目录(暂存, NULL);
        }
        if (!成功) {
            if (已合并) {
                删除包文件(已安装, 项->名称, 包目录相对, 包目录, &文件);
            }
            列表释放(&文件);
            return false;
        }
    } else if (!pkg安全解包(归档, 包目录, 错误)) {
        pkg删除目录(包目录, NULL);
        return false;
    }
    字符串列表 命令;
    memset(&命令, 0, sizeof(命令));
    if (项->命令.数量 > 0) {
        for (size_t 索引 = 0; 索引 < 项->命令.数量; 索引++) {
            if (!列表追加(&命令, 项->命令.项[索引])) {
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                列表释放(&命令);
                列表释放(&文件);
                return false;
            }
        }
    } else if (!共享 && !列表追加(&命令, 项->名称)) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        列表释放(&文件);
        return false;
    }
    for (size_t 索引 = 0; 索引 < 命令.数量; 索引++) {
        if (!写包装脚本(根, 包目录相对, 命令.项[索引], &项->环境,
                       选项->垫片, 错误)) {
            成功 = false;
            break;
        }
    }
    if (成功 &&
        !注册已安装(已安装, 项->名称, 项->版本, 包目录相对, &命令,
                    共享 ? &文件 : NULL, &项->依赖, 错误)) {
        成功 = false;
    }
    列表释放(&命令);
    if (!成功) {
        if (共享) {
            删除包文件(已安装, 项->名称, 包目录相对, 包目录, &文件);
        } else {
            pkg删除目录(包目录, NULL);
        }
        列表释放(&文件);
        return false;
    }
    列表释放(&文件);
    if (!写已安装(已安装文件, 已安装, 错误)) {
        return false;
    }
    追加格式(输出, "  installed %s %s\n", 项->名称, 项->版本);
    return true;
}

static bool 同步仓库(const char *根, const char *源, const ag_tool_exec *执行,
                      ag_buf *输出, ag_error *错误)
{
    char 仓库文件[PATH_MAX];
    char 源文件[PATH_MAX];
    if (!拼接路径(仓库文件, sizeof(仓库文件), 根, "repo.json") ||
        !拼接路径(源文件, sizeof(源文件), 根, "repo.url")) {
        设置错误(错误, AG_ERR_LIMIT, "repo path too long");
        return false;
    }
    char 实际源[PATH_MAX];
    if (源 && *源) {
        if (strlen(源) >= sizeof(实际源)) {
            设置错误(错误, AG_ERR_LIMIT, "repo URL too long");
            return false;
        }
        strcpy(实际源, 源);
    } else if (access(源文件, F_OK) == 0) {
        ag_buf 数据;
        初始化缓冲(&数据);
        if (!文件读取(源文件, &数据, 4096, 错误)) {
            释放缓冲(&数据);
            return false;
        }
        size_t 长度 = 数据.长度;
        while (长度 > 0 && (数据.数据[长度 - 1] == '\n' ||
                            数据.数据[长度 - 1] == '\r')) {
            长度--;
        }
        if (长度 == 0 || 长度 >= sizeof(实际源)) {
            释放缓冲(&数据);
            设置错误(错误, AG_ERR_INVALID, "repo.url is empty or too long");
            return false;
        }
        memcpy(实际源, 数据.数据, 长度);
        实际源[长度] = '\0';
        释放缓冲(&数据);
    } else {
        设置错误(错误, AG_ERR_INVALID,
                "no repository URL; pass --repo <url-or-path>");
        return false;
    }
    if (strstr(实际源, "://")) {
        char 临时[PATH_MAX];
        int 长度 = snprintf(临时, sizeof(临时), "%s.tmp", 仓库文件);
        if (长度 < 0 || (size_t)长度 >= sizeof(临时)) {
            设置错误(错误, AG_ERR_LIMIT, "repo path too long");
            return false;
        }
        if (!pkg下载文件(实际源, 临时, NULL, 0, 执行, 错误)) {
            return false;
        }
        仓库表 验证;
        if (!载入仓库(临时, &验证, 错误)) {
            unlink(临时);
            return false;
        }
        size_t 数量 = 验证.数量;
        释放仓库(&验证);
        if (rename(临时, 仓库文件) != 0) {
            设置错误(错误, AG_ERR_IO, "cannot replace repo.json: %s",
                    strerror(errno));
            unlink(临时);
            return false;
        }
        追加格式(输出, ":: synced %zu packages from %s\n", 数量, 实际源);
    } else {
        ag_buf 数据;
        初始化缓冲(&数据);
        if (!文件读取(实际源, &数据, PKG_JSON上限, 错误)) {
            释放缓冲(&数据);
            return false;
        }
        仓库表 验证;
        bool 成功 = 载入仓库(实际源, &验证, 错误);
        if (成功) {
            size_t 数量 = 验证.数量;
            释放仓库(&验证);
            if (!原子写文件(仓库文件, 数据.数据, 数据.长度, 错误)) {
                成功 = false;
            } else {
                追加格式(输出, ":: synced %zu packages from %s\n", 数量,
                        实际源);
            }
        }
        释放缓冲(&数据);
        if (!成功) {
            return false;
        }
    }
    if (!原子写文件(源文件, 实际源, strlen(实际源), 错误)) {
        return false;
    }
    return true;
}

static bool 加载仓库(const char *根, const char *源,
                      const ag_tool_exec *执行, 仓库表 *表,
                      ag_buf *输出, ag_error *错误)
{
    char 仓库文件[PATH_MAX];
    if (!拼接路径(仓库文件, sizeof(仓库文件), 根, "repo.json")) {
        设置错误(错误, AG_ERR_LIMIT, "repo path too long");
        return false;
    }
    if (access(仓库文件, F_OK) != 0 && 源 && *源) {
        if (!同步仓库(根, 源, 执行, 输出, 错误)) {
            return false;
        }
    }
    return 载入仓库(仓库文件, 表, 错误);
}

static bool 命令同步(const char *根, const char *源,
                      const ag_tool_exec *执行, ag_buf *输出,
                      ag_error *错误)
{
    return 同步仓库(根, 源, 执行, 输出, 错误);
}

static bool 命令搜索(const char *根, const char *源,
                      const ag_tool_exec *执行, const char *关键字,
                      ag_buf *输出, ag_error *错误)
{
    仓库表 仓库;
    if (!加载仓库(根, 源, 执行, &仓库, 输出, 错误)) {
        return false;
    }
    size_t 数量 = 0;
    for (size_t 索引 = 0; 索引 < 仓库.数量; 索引++) {
        仓库项 *项 = &仓库.项[索引];
        if (关键字 && *关键字 && !strstr(项->名称, 关键字) &&
            (!项->描述 || !strstr(项->描述, 关键字))) {
            continue;
        }
        追加格式(输出, "repo/%s %s%s%s\n", 项->名称, 项->版本,
                项->描述 ? "  " : "", 项->描述 ? 项->描述 : "");
        数量++;
    }
    if (数量 == 0) {
        追加格式(输出, ":: no packages matched '%s'\n",
                关键字 ? 关键字 : "");
    }
    释放仓库(&仓库);
    return true;
}

static bool 命令信息(const char *根, const char *源,
                      const ag_tool_exec *执行, const char *名称,
                      ag_buf *输出, ag_error *错误)
{
    仓库表 仓库;
    if (!加载仓库(根, 源, 执行, &仓库, 输出, 错误)) {
        return false;
    }
    仓库项 *项 = 查找仓库项(&仓库, 名称);
    if (!项) {
        设置错误(错误, AG_ERR_INVALID, "package not found: %s", 名称);
        释放仓库(&仓库);
        return false;
    }
    追加格式(输出, "Name            : %s\nVersion         : %s\n",
            项->名称, 项->版本);
    追加格式(输出, "Architecture    : %s\n",
            项->架构 && *项->架构 ? 项->架构 : "any");
    if (项->描述) {
        追加格式(输出, "Description     : %s\n", 项->描述);
    }
    if (项->大小 > 0) {
        追加格式(输出, "Download Size   : %lld\n", 项->大小);
    }
    if (项->地址) {
        追加格式(输出, "URL             : %s\n", 项->地址);
    }
    if (项->备用源) {
        追加格式(输出, "Fallback        : %s\n", 项->备用源);
    }
    if (项->摘要) {
        追加格式(输出, "SHA-256         : %s\n", 项->摘要);
    }
    if (项->依赖.数量) {
        追加格式(输出, "Depends On      :");
        for (size_t 索引 = 0; 索引 < 项->依赖.数量; 索引++) {
            追加格式(输出, " %s", 项->依赖.项[索引]);
        }
        追加格式(输出, "\n");
    }
    if (项->命令.数量) {
        追加格式(输出, "Binaries        :");
        for (size_t 索引 = 0; 索引 < 项->命令.数量; 索引++) {
            追加格式(输出, " %s", 项->命令.项[索引]);
        }
        追加格式(输出, "\n");
    }
    if (项->环境.数量) {
        追加格式(输出, "Environment     :");
        for (size_t 索引 = 0; 索引 < 项->环境.数量; 索引++) {
            追加格式(输出, " %s", 项->环境.项[索引]);
        }
        追加格式(输出, "\n");
    }
    释放仓库(&仓库);
    return true;
}

static bool 命令安装(const char *根, const char *源,
                      const ag_tool_exec *执行, const pkg选项 *选项,
                      const char *垫片, const char *已安装文件,
                      ag_buf *输出, ag_error *错误)
{
    仓库表 仓库;
    if (!加载仓库(根, 源, 执行, &仓库, 输出, 错误)) {
        return false;
    }
    已安装表 已安装;
    if (!载入已安装(已安装文件, &已安装, 错误)) {
        释放仓库(&仓库);
        return false;
    }
    字符串列表 顺序 = {0};
    字符串列表 栈 = {0};
    bool 成功 = true;
    for (size_t 索引 = 0; 索引 < 选项->操作数.数量; 索引++) {
        if (!解析安装顺序(&仓库, 选项->操作数.项[索引], &顺序, &栈,
                          错误)) {
            成功 = false;
            break;
        }
    }
    if (成功) {
        追加格式(输出, ":: packages (%zu):", 顺序.数量);
        for (size_t 索引 = 0; 索引 < 顺序.数量; 索引++) {
            仓库项 *项 = 查找仓库项(&仓库, 顺序.项[索引]);
            追加格式(输出, " %s-%s", 项->名称, 项->版本);
        }
        追加格式(输出, "\n");
        if (!选项->打印) {
            安装选项 选项值 = {
                .需要 = 选项->需要,
                .打印 = 选项->打印,
                .只下载 = 选项->只下载,
                .垫片 = 垫片,
            };
            for (size_t 索引 = 0; 索引 < 顺序.数量; 索引++) {
                仓库项 *项 = 查找仓库项(&仓库, 顺序.项[索引]);
                if (!安装一项(根, 项, &已安装, 已安装文件, &选项值, 执行,
                              输出, 错误)) {
                    成功 = false;
                    break;
                }
            }
        }
    }
    列表释放(&顺序);
    列表释放(&栈);
    释放已安装(&已安装);
    释放仓库(&仓库);
    return 成功;
}

static bool 命令升级(const char *根, const char *源,
                      const ag_tool_exec *执行, const char *已安装文件,
                      const char *垫片, bool 打印, ag_buf *输出,
                      ag_error *错误)
{
    仓库表 仓库;
    if (!加载仓库(根, 源, 执行, &仓库, 输出, 错误)) {
        return false;
    }
    已安装表 已安装;
    if (!载入已安装(已安装文件, &已安装, 错误)) {
        释放仓库(&仓库);
        return false;
    }
    安装选项 选项值 = {.需要 = true, .打印 = 打印, .只下载 = false,
                       .垫片 = 垫片};
    bool 成功 = true;
    for (size_t 索引 = 0; 索引 < 已安装.数量; 索引++) {
        已安装项 *现有 = &已安装.项[索引];
        仓库项 *项 = 查找仓库项(&仓库, 现有->名称);
        if (!项 || strcmp(项->版本, 现有->版本) == 0) {
            continue;
        }
        追加格式(输出, ":: upgrading %s %s -> %s\n", 现有->名称,
                现有->版本, 项->版本);
        if (打印) {
            continue;
        }
        if (!安装一项(根, 项, &已安装, 已安装文件, &选项值, 执行, 输出,
                      错误)) {
            成功 = false;
            break;
        }
    }
    if (成功 && 已安装.数量 == 0) {
        追加格式(输出, ":: nothing installed\n");
    }
    释放已安装(&已安装);
    释放仓库(&仓库);
    return 成功;
}

static bool 命令列出已安装(const char *已安装文件, ag_buf *输出,
                            ag_error *错误)
{
    已安装表 已安装;
    if (!载入已安装(已安装文件, &已安装, 错误)) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < 已安装.数量; 索引++) {
        追加格式(输出, "%s %s\n", 已安装.项[索引].名称,
                已安装.项[索引].版本);
    }
    if (已安装.数量 == 0) {
        追加格式(输出, ":: no packages installed\n");
    }
    释放已安装(&已安装);
    return true;
}

static bool 命令已安装信息(const char *根, const char *已安装文件,
                            const char *名称, ag_buf *输出,
                            ag_error *错误)
{
    已安装表 已安装;
    if (!载入已安装(已安装文件, &已安装, 错误)) {
        return false;
    }
    if (!名称 || !*名称) {
        for (size_t 索引 = 0; 索引 < 已安装.数量; 索引++) {
            追加格式(输出, "%s %s\n", 已安装.项[索引].名称,
                    已安装.项[索引].版本);
        }
        释放已安装(&已安装);
        return true;
    }
    已安装项 *项 = 查找已安装(&已安装, 名称);
    if (!项) {
        设置错误(错误, AG_ERR_INVALID, "package not installed: %s", 名称);
        释放已安装(&已安装);
        return false;
    }
    char 完整[PATH_MAX];
    拼接路径(完整, sizeof(完整), 根, 项->目录);
    追加格式(输出, "Name            : %s\nVersion         : %s\n",
            项->名称, 项->版本);
    追加格式(输出, "Install Path    : %s\n", 完整);
    if (项->命令.数量) {
        追加格式(输出, "Binaries        :");
        for (size_t 索引 = 0; 索引 < 项->命令.数量; 索引++) {
            追加格式(输出, " %s", 项->命令.项[索引]);
        }
        追加格式(输出, "\n");
    }
    释放已安装(&已安装);
    return true;
}

static bool 遍历文件(const char *根, const char *相对, ag_buf *输出,
                      ag_error *错误)
{
    DIR *目录 = opendir(根);
    if (!目录) {
        设置错误(错误, AG_ERR_IO, "cannot open %s: %s", 根,
                strerror(errno));
        return false;
    }
    bool 成功 = true;
    struct dirent *条目;
    while ((条目 = readdir(目录)) != NULL) {
        if (strcmp(条目->d_name, ".") == 0 ||
            strcmp(条目->d_name, "..") == 0) {
            continue;
        }
        char 子项[PATH_MAX];
        char 子相对[PATH_MAX];
        if (!拼接路径(子项, sizeof(子项), 根, 条目->d_name) ||
            !拼接路径(子相对, sizeof(子相对), 相对, 条目->d_name)) {
            设置错误(错误, AG_ERR_LIMIT, "path too long");
            成功 = false;
            break;
        }
        struct stat 信息;
        if (lstat(子项, &信息) != 0) {
            continue;
        }
        if (S_ISDIR(信息.st_mode)) {
            if (!遍历文件(子项, 子相对, 输出, 错误)) {
                成功 = false;
                break;
            }
        } else if (输出->长度 < PKG_输出上限) {
            追加格式(输出, "%s/%s\n", 相对, 条目->d_name);
        }
    }
    closedir(目录);
    return 成功;
}

static bool 命令已安装文件(const char *根, const char *已安装文件,
                            const char *名称, ag_buf *输出,
                            ag_error *错误)
{
    已安装表 已安装;
    if (!载入已安装(已安装文件, &已安装, 错误)) {
        return false;
    }
    已安装项 *项 = 查找已安装(&已安装, 名称);
    if (!项) {
        设置错误(错误, AG_ERR_INVALID, "package not installed: %s", 名称);
        释放已安装(&已安装);
        return false;
    }
    char 完整[PATH_MAX];
    拼接路径(完整, sizeof(完整), 根, 项->目录);
    追加格式(输出, "%s\n", 完整);
    bool 成功 = true;
    if (项->文件.数量 > 0) {
        for (size_t 索引 = 0; 索引 < 项->文件.数量; 索引++) {
            追加格式(输出, "%s/%s/%s\n", 根, 项->目录,
                     项->文件.项[索引]);
        }
    } else {
        成功 = 遍历文件(完整, 项->目录, 输出, 错误);
    }
    释放已安装(&已安装);
    return 成功;
}

static bool 命令被其他包拥有(const 已安装表 *表, const char *当前名称,
                              const char *基名)
{
    for (size_t 索引 = 0; 索引 < 表->数量; 索引++) {
        const 已安装项 *项 = &表->项[索引];
        if (strcmp(项->名称, 当前名称) == 0) {
            continue;
        }
        for (size_t 序号 = 0; 序号 < 项->命令.数量; 序号++) {
            const char *斜杠 = strrchr(项->命令.项[序号], '/');
            const char *其他 = 斜杠 ? 斜杠 + 1 : 项->命令.项[序号];
            if (strcmp(其他, 基名) == 0) {
                return true;
            }
        }
    }
    return false;
}

static bool 命令卸载(const char *根, const char *已安装文件,
                      const ag_tool_exec *执行, const 字符串列表 *操作数,
                      ag_buf *输出, ag_error *错误)
{
    (void)执行;
    已安装表 已安装;
    if (!载入已安装(已安装文件, &已安装, 错误)) {
        return false;
    }
    bool 成功 = true;
    for (size_t 索引 = 0; 索引 < 操作数->数量; 索引++) {
        已安装项 *项 = 查找已安装(&已安装, 操作数->项[索引]);
        if (!项) {
            追加格式(输出, ":: package not installed: %s\n",
                    操作数->项[索引]);
            成功 = false;
            continue;
        }
        bool 被依赖 = false;
        for (size_t 序号 = 0; 序号 < 已安装.数量; 序号++) {
            已安装项 *其他 = &已安装.项[序号];
            if (strcmp(其他->名称, 项->名称) != 0 &&
                列表包含(&其他->依赖, 项->名称)) {
                追加格式(输出, ":: %s is required by %s\n", 项->名称,
                        其他->名称);
                被依赖 = true;
                break;
            }
        }
        if (被依赖) {
            成功 = false;
            continue;
        }
        for (size_t 序号 = 0; 序号 < 项->命令.数量; 序号++) {
            const char *斜杠 = strrchr(项->命令.项[序号], '/');
            const char *基名 = 斜杠 ? 斜杠 + 1 : 项->命令.项[序号];
            if (命令被其他包拥有(&已安装, 项->名称, 基名)) {
                continue;
            }
            char 包装[PATH_MAX];
            int 长度 = snprintf(包装, sizeof(包装), "%s/bin/%s", 根, 基名);
            if (长度 > 0 && (size_t)长度 < sizeof(包装)) {
                unlink(包装);
            }
        }
        char 目录[PATH_MAX];
        if (!拼接路径(目录, sizeof(目录), 根, 项->目录)) {
            设置错误(错误, AG_ERR_LIMIT, "package path too long");
            成功 = false;
            break;
        }
        if (项->文件.数量 > 0) {
            删除包文件(&已安装, 项->名称, 项->目录, 目录, &项->文件);
        } else if (strncmp(项->目录, "pkg/", 4) == 0) {
            if (!pkg删除目录(目录, 错误)) {
                成功 = false;
                break;
            }
        }
        追加格式(输出, "  removed %s %s\n", 项->名称, 项->版本);
        移除已安装(&已安装, 项->名称);
    }
    if (!写已安装(已安装文件, &已安装, 错误)) {
        成功 = false;
    }
    释放已安装(&已安装);
    return 成功;
}

static bool 命令清理(const char *根, ag_buf *输出, ag_error *错误)
{
    char 缓存[PATH_MAX];
    if (!拼接路径(缓存, sizeof(缓存), 根, "cache")) {
        设置错误(错误, AG_ERR_LIMIT, "cache path too long");
        return false;
    }
    DIR *目录 = opendir(缓存);
    if (!目录) {
        追加格式(输出, ":: cache is empty\n");
        return true;
    }
    size_t 数量 = 0;
    struct dirent *条目;
    while ((条目 = readdir(目录)) != NULL) {
        if (strcmp(条目->d_name, ".") == 0 ||
            strcmp(条目->d_name, "..") == 0) {
            continue;
        }
        char 路径[PATH_MAX];
        if (拼接路径(路径, sizeof(路径), 缓存, 条目->d_name) &&
            pkg删除目录(路径, NULL)) {
            数量++;
        }
    }
    closedir(目录);
    追加格式(输出, ":: removed %zu cached files\n", 数量);
    return true;
}

static bool 拆分参数(const char *文本, 字符串列表 *列表, ag_error *错误)
{
    if (!文本) {
        return true;
    }
    const char *指针 = 文本;
    while (*指针) {
        while (*指针 == ' ' || *指针 == '\t' || *指针 == '\n') {
            指针++;
        }
        if (!*指针) {
            break;
        }
        char 缓冲[4096];
        size_t 长度 = 0;
        char 引号 = 0;
        while (*指针) {
            char 字符 = *指针;
            if (!引号 && (字符 == ' ' || 字符 == '\t' || 字符 == '\n')) {
                break;
            }
            if (!引号 && (字符 == '\'' || 字符 == '"')) {
                引号 = 字符;
                指针++;
                continue;
            }
            if (引号 && 字符 == 引号) {
                引号 = 0;
                指针++;
                continue;
            }
            if (字符 == '\\' && 指针[1]) {
                指针++;
                字符 = *指针;
            }
            if (长度 + 1 >= sizeof(缓冲)) {
                设置错误(错误, AG_ERR_LIMIT, "argument too long");
                return false;
            }
            缓冲[长度++] = 字符;
            指针++;
        }
        缓冲[长度] = '\0';
        if (长度 && !列表追加(列表, 缓冲)) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return false;
        }
    }
    return true;
}

static bool 解析选项(const char *参数文本, pkg选项 *选项, ag_error *错误)
{
    memset(选项, 0, sizeof(*选项));
    字符串列表 单词;
    memset(&单词, 0, sizeof(单词));
    if (!拆分参数(参数文本, &单词, 错误)) {
        列表释放(&单词);
        return false;
    }
    for (size_t 索引 = 0; 索引 < 单词.数量; 索引++) {
        const char *词 = 单词.项[索引];
        if (strcmp(词, "--repo") == 0) {
            if (索引 + 1 >= 单词.数量) {
                设置错误(错误, AG_ERR_INVALID, "--repo needs a value");
                goto 失败;
            }
            选项->仓库源 = 复制文本(单词.项[++索引]);
            if (!选项->仓库源) {
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                goto 失败;
            }
            continue;
        }
        if (strcmp(词, "--needed") == 0) {
            选项->需要 = true;
        } else if (strcmp(词, "--print") == 0) {
            选项->打印 = true;
        } else if (strcmp(词, "--downloadonly") == 0) {
            选项->只下载 = true;
            选项->安装 = true;
        } else if (strcmp(词, "--noconfirm") == 0 ||
                   strcmp(词, "--quiet") == 0 ||
                   strcmp(词, "--aur") == 0) {
            continue;
        } else if (strcmp(词, "update") == 0 || strcmp(词, "sync") == 0) {
            选项->同步 = true;
        } else if (strcmp(词, "search") == 0) {
            选项->搜索 = true;
        } else if (strcmp(词, "info") == 0) {
            选项->信息 = true;
        } else if (strcmp(词, "install") == 0) {
            选项->安装 = true;
        } else if (strcmp(词, "remove") == 0) {
            选项->卸载 = true;
        } else if (strcmp(词, "list") == 0) {
            选项->列出 = true;
        } else if (strcmp(词, "upgrade") == 0) {
            选项->升级 = true;
            选项->安装 = true;
            选项->同步 = true;
        } else if (strcmp(词, "clean") == 0) {
            选项->清理 = true;
        } else if (strcmp(词, "files") == 0) {
            选项->文件 = true;
            选项->列出 = true;
        } else if (词[0] == '-' && 词[1]) {
            for (const char *字符 = 词 + 1; *字符; 字符++) {
                switch (*字符) {
                case 'S': 选项->安装 = true; break;
                case 'y': 选项->同步 = true; break;
                case 'u': 选项->升级 = true; break;
                case 's': 选项->搜索 = true; break;
                case 'i': 选项->信息 = true; break;
                case 'Q': 选项->列出 = true; break;
                case 'l': 选项->文件 = true; break;
                case 'R': 选项->卸载 = true; break;
                case 'c': 选项->清理 = true; break;
                case 'w': 选项->只下载 = true; break;
                case 'n':
                case 'd':
                case 'q':
                    break;
                default:
                    break;
                }
            }
            if (选项->只下载) {
                选项->安装 = true;
            }
        } else {
            if (!列表追加(&选项->操作数, 词)) {
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                goto 失败;
            }
        }
    }
    列表释放(&单词);
    return true;
失败:
    列表释放(&单词);
    列表释放(&选项->操作数);
    释放内存(选项->仓库源);
    选项->仓库源 = NULL;
    return false;
}

static bool 运行包命令(const char *参数文本, pkg状态 *状态,
                      const ag_tool_exec *执行, ag_buf *输出,
                      ag_error *错误)
{
    /* 先复制一份参数，保证 --repo 指向的字符串在解析后仍然有效。 */
    char *参数副本 = 复制文本(参数文本 ? 参数文本 : "");
    if (!参数副本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    pkg选项 选项;
    bool 成功 = false;
    if (!解析选项(参数副本, &选项, 错误)) {
        goto 结束;
    }
    char 根[PATH_MAX];
    if (!取根目录(状态, 执行, 根, 错误)) {
        goto 结束;
    }
    const char *源 = 选项.仓库源 ? 选项.仓库源 : 状态->仓库URL;
    char 已安装文件[PATH_MAX];
    if (!拼接路径(已安装文件, sizeof(已安装文件), 根, "installed.json")) {
        设置错误(错误, AG_ERR_LIMIT, "installed path too long");
        goto 结束;
    }
    if (选项.清理) {
        成功 = 命令清理(根, 输出, 错误);
    } else if (选项.卸载) {
        成功 = 命令卸载(根, 已安装文件, 执行, &选项.操作数, 输出, 错误);
    } else if (选项.列出 && 选项.文件) {
        if (选项.操作数.数量 == 0) {
            设置错误(错误, AG_ERR_INVALID, "-Ql needs a package name");
            goto 结束;
        }
        成功 = true;
        for (size_t 索引 = 0; 索引 < 选项.操作数.数量; 索引++) {
            if (!命令已安装文件(根, 已安装文件, 选项.操作数.项[索引],
                                输出, 错误)) {
                成功 = false;
                break;
            }
        }
    } else if (选项.列出) {
        if (选项.已安装信息 || 选项.信息) {
            成功 = 命令已安装信息(根, 已安装文件,
                    选项.操作数.数量 ? 选项.操作数.项[0] : NULL, 输出,
                    错误);
        } else {
            成功 = 命令列出已安装(已安装文件, 输出, 错误);
        }
    } else if (选项.搜索) {
        const char *关键字 =
            选项.操作数.数量 ? 选项.操作数.项[0] : NULL;
        成功 = 命令搜索(根, 源, 执行, 关键字, 输出, 错误);
    } else if (选项.信息) {
        if (选项.操作数.数量 == 0) {
            设置错误(错误, AG_ERR_INVALID, "-Si needs a package name");
            goto 结束;
        }
        成功 = 命令信息(根, 源, 执行, 选项.操作数.项[0], 输出, 错误);
    } else if (选项.升级) {
        if (选项.同步 && 源) {
            if (!同步仓库(根, 源, 执行, 输出, 错误)) {
                goto 结束;
            }
        }
        成功 = 命令升级(根, 源, 执行, 已安装文件, 状态->垫片路径,
                        选项.打印, 输出, 错误);
    } else if (选项.安装 && 选项.同步 && 选项.操作数.数量 == 0) {
        if (!同步仓库(根, 源, 执行, 输出, 错误)) {
            goto 结束;
        }
        成功 = true;
    } else if (选项.安装) {
        if (选项.同步 && 源) {
            if (!同步仓库(根, 源, 执行, 输出, 错误)) {
                goto 结束;
            }
        }
        if (选项.操作数.数量 == 0) {
            设置错误(错误, AG_ERR_INVALID, "-S needs package names");
            goto 结束;
        }
        成功 = 命令安装(根, 源, 执行, &选项, 状态->垫片路径, 已安装文件,
                        输出, 错误);
    } else if (选项.同步) {
        成功 = 命令同步(根, 源, 执行, 输出, 错误);
    } else {
        追加格式(输出,
                "usage: pkg <command> [args]\n"
                "  -Sy [--repo URL]          sync repository index\n"
                "  -Ss [keyword]             search repository\n"
                "  -Si <name>                package info\n"
                "  -S <name>...              install packages\n"
                "  -Sw <name>...             download only\n"
                "  -Syu                      upgrade all\n"
                "  -Q                        list installed\n"
                "  -Qi [name]                installed info\n"
                "  -Ql <name>                list installed files\n"
                "  -R <name>...              remove packages\n"
                "  -Sc                       clean download cache\n"
                "options: --needed --print --downloadonly --noconfirm\n");
        成功 = true;
    }
结束:
    列表释放(&选项.操作数);
    释放内存(选项.仓库源);
    if (错误 && 错误->代码 && !成功) {
        /* 调用者会把错误消息转成工具错误 */
    }
    释放内存(参数副本);
    return 成功;
}

static int 网络下载工具(void *用户, const char *参数JSON,
                         ag_tool_output *输出, const ag_tool_exec *执行,
                         ag_error *错误)
{
    (void)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 工具错误(输出, "%s", 错误 && 错误->消息[0] ? 错误->消息
                                                          : "invalid args");
    }
    const char *地址 = 取字符串参数(文档, "url", NULL);
    const char *路径 = 取字符串参数(文档, "path", NULL);
    const char *摘要 = 取字符串参数(文档, "sha256", NULL);
    int64_t 上限 = 取整数参数(文档, "max_bytes", 0);
    int 结果 = AG_OK;
    if (!地址 || !路径) {
        结果 = 工具错误(输出, "net_fetch requires url and path");
    } else {
        const char *工作区 = 运行时工作区或插件(执行->插件上下文);
        char 目标[PATH_MAX];
        if (!工作区 || !解析路径(工作区, 路径, 目标, sizeof(目标), 错误)) {
            结果 = 工具错误(输出, "path rejected: %s",
                            错误 && 错误->消息[0] ? 错误->消息 : 路径);
            goto 结束;
        }
        char 目录[PATH_MAX];
        if (!路径目录(目录, sizeof(目录), 目标) || !创建目录(目录, 错误)) {
            结果 = 工具错误(输出, "cannot create directory for %s", 路径);
            goto 结束;
        }
        if (!pkg下载文件(地址, 目标, 摘要, 上限 > 0 ? (size_t)上限 : 0,
                          执行, 错误)) {
            结果 = 工具错误(输出, "download failed: %s",
                            错误 && 错误->消息[0] ? 错误->消息 : 地址);
            goto 结束;
        }
        char 实际[65];
        if (pkg计算SHA256(目标, 实际, 错误)) {
            char *文本 = 格式化输出("saved: %s\nsha256: %s\n", 目标, 实际);
            if (文本) {
                工具文本(输出, 文本);
            } else {
                结果 = 工具错误(输出, "out of memory");
            }
        } else {
            结果 = 工具错误(输出, "downloaded but cannot hash %s", 路径);
        }
    }
结束:
    yyjson_doc_free(文档);
    return 结果;
}

static int 包管理工具(void *用户, const char *参数JSON,
                       ag_tool_output *输出, const ag_tool_exec *执行,
                       ag_error *错误)
{
    pkg状态 *状态 = (pkg状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 工具错误(输出, "%s", 错误 && 错误->消息[0] ? 错误->消息
                                                          : "invalid args");
    }
    const char *参数 = 取字符串参数(文档, "args", "");
    const char *仓库 = 取字符串参数(文档, "repo", NULL);
    int 结果 = AG_OK;
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    pkg状态 临时 = *状态;
    if (仓库 && *仓库) {
        临时.仓库URL = (char *)仓库;
    }
    if (!运行包命令(参数, &临时, 执行, &缓冲, 错误)) {
        结果 = 工具错误(输出, "%s", 错误 && 错误->消息[0] ? 错误->消息
                                                          : "pkg failed");
    } else if (缓冲.长度 > PKG_输出上限) {
        缓冲.长度 = PKG_输出上限;
        缓冲.数据[缓冲.长度] = '\0';
        结果 = 工具错误(输出, "pkg output truncated");
    } else {
        工具文本(输出, 取出文本(&缓冲));
    }
    释放缓冲(&缓冲);
    yyjson_doc_free(文档);
    return 结果;
}

static const ag_tool_spec 网络工具表[] = {
    {
        .名称 = "net_fetch",
        .描述 = "Download an HTTP(S) URL into the workspace; follows redirects "
                "and verifies SHA-256.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"url\":{\"type\":\"string\"},"
            "\"path\":{\"type\":\"string\",\"description\":\"workspace-relative destination\"},"
            "\"sha256\":{\"type\":\"string\"},"
            "\"max_bytes\":{\"type\":\"integer\"}"
            "},\"required\":[\"url\",\"path\"],\"additionalProperties\":false}",
        .只读 = false,
        .需要授权 = true,
        .工作区工具 = true,
        .破坏性 = true,
    },
};

static const ag_tool_spec 包管理工具表[] = {
    {
        .名称 = "pkg",
        .描述 = "yay/pacman-style package manager for on-demand aarch64/x86_64 "
                "tools. Installs into <workspace>/.agent/toolchain and wraps "
                "binaries with /system/bin/linker64.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"args\":{\"type\":\"string\",\"description\":\"e.g. -Sy --repo <url>, -Ss python, -S busybox, -Ql busybox\"},"
            "\"repo\":{\"type\":\"string\",\"description\":\"repository index URL or local path\"}"
            "},\"required\":[\"args\"],\"additionalProperties\":false}",
        .只读 = false,
        .需要授权 = true,
        .工作区工具 = true,
        .破坏性 = true,
    },
};

#ifndef AGENT_PKG_TEST
static void 销毁状态(void *用户)
{
    pkg状态 *状态 = (pkg状态 *)用户;
    if (状态) {
        释放内存(状态->仓库URL);
        释放内存(状态->根目录);
        释放内存(状态->垫片路径);
        释放内存(状态);
    }
}

static int pkg插件应用(ag_context 上下文, const char *配置JSON,
                        ag_error *错误)
{
    应用工具链环境(配置JSON);
    pkg状态 *状态 = 分配清零内存(1, sizeof(pkg状态));
    if (!状态) {
        return AG_ERR_NOMEM;
    }
    if (配置JSON && *配置JSON) {
        yyjson_doc *文档 = yyjson_read(配置JSON, strlen(配置JSON), 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            yyjson_val *仓库 = yyjson_obj_get(根, "repo_url");
            if (yyjson_is_str(仓库)) {
                状态->仓库URL = 复制文本(yyjson_get_str(仓库));
            }
            yyjson_val *根目录 = yyjson_obj_get(根, "root");
            if (yyjson_is_str(根目录)) {
                状态->根目录 = 复制文本(yyjson_get_str(根目录));
            }
            yyjson_val *垫片 = yyjson_obj_get(根, "shim");
            if (yyjson_is_str(垫片)) {
                状态->垫片路径 = 复制文本(yyjson_get_str(垫片));
            }
            yyjson_doc_free(文档);
        }
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        销毁状态(状态);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    int 结果 = 添加上下文工具(域, &网络工具表[0], 网络下载工具, 状态,
                              错误);
    if (结果 == AG_OK) {
        结果 = 添加上下文工具(域, &包管理工具表[0], 包管理工具, 状态,
                              错误);
    }
    释放代理域(域);
    if (结果 != AG_OK) {
        销毁状态(状态);
        return 结果;
    }
    if (添加上下文清理(上下文, 销毁状态, 状态, 错误) != AG_OK) {
        销毁状态(状态);
        return AG_ERR_NOMEM;
    }
    return AG_OK;
}

const ag_plugin_v2 ag_plugin_pkg = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "tools.pkg",
    .名称 = "Package manager",
    .版本 = "1.0.0",
    .描述 = "On-demand toolchain downloads and yay-style package manager.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"repo_url\":{\"type\":\"string\"},"
        "\"root\":{\"type\":\"string\"},"
        "\"shim\":{\"type\":\"string\"}"
        "},\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .应用 = pkg插件应用,
};
#endif

