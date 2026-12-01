#ifndef AGENT_BUILTIN_COMMON_H
#define AGENT_BUILTIN_COMMON_H

#include "agent/kernel.h"
#include "agent/tools.h"
#include "插件宿主/util.h"
#include "yyjson.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

/* 插件 runner 由宿主以空环境启动；shell/jobs 等需要为子进程准备工具链
 * 环境。root/shim 由 App 注入，桌面配置没有这两个键时保持原样。 */
static inline void 应用工具链环境(const char *配置JSON)
{
    if (!配置JSON || !*配置JSON) {
        return;
    }
    yyjson_doc *文档 = yyjson_read(配置JSON, strlen(配置JSON), 0);
    if (!文档) {
        return;
    }
    yyjson_val *根值 = yyjson_obj_get(yyjson_doc_get_root(文档), "root");
    yyjson_val *垫片值 = yyjson_obj_get(yyjson_doc_get_root(文档), "shim");
    const char *根 = yyjson_is_str(根值) ? yyjson_get_str(根值) : NULL;
    const char *垫片 = yyjson_is_str(垫片值) ? yyjson_get_str(垫片值) : NULL;
    if (根 && *根) {
        char 路径[PATH_MAX];
        char 主目录[PATH_MAX];
        char 临时[PATH_MAX];
#if defined(__ANDROID__)
        int 长度 = snprintf(路径, sizeof(路径),
                            "%s/bin:/system/bin:/system/xbin", 根);
        int 主长度 = snprintf(主目录, sizeof(主目录), "%s/home", 根);
        int 临长度 = snprintf(临时, sizeof(临时), "%s/tmp", 根);
#else
        int 长度 = snprintf(路径, sizeof(路径),
                            "%s/bin:/usr/local/bin:/usr/bin:/bin", 根);
        int 主长度 = snprintf(主目录, sizeof(主目录), "%s/home", 根);
        int 临长度 = snprintf(临时, sizeof(临时), "%s/tmp", 根);
#endif
        if (长度 > 0 && (size_t)长度 < sizeof(路径)) {
            setenv("PATH", 路径, 1);
        }
        if (主长度 > 0 && (size_t)主长度 < sizeof(主目录)) {
            setenv("HOME", 主目录, 1);
        }
        if (临长度 > 0 && (size_t)临长度 < sizeof(临时)) {
            setenv("TMPDIR", 临时, 1);
        }
        setenv("AG_EXEC_ROOT", 根, 1);
    }
    if (垫片 && *垫片) {
        setenv("LD_PRELOAD", 垫片, 1);
    }
    yyjson_doc_free(文档);
}

static inline yyjson_doc *解析参数文档(const char *JSON, ag_error *错误)
{
    const char *文本 = (JSON && *JSON) ? JSON : "{}";
    yyjson_doc *文档 = yyjson_read(文本, strlen(文本), 0);
    if (!文档) {
        设置错误(错误, AG_ERR_INVALID, "tool arguments are not valid JSON");
        return NULL;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (!yyjson_is_obj(根)) {
        设置错误(错误, AG_ERR_INVALID, "tool arguments must be a JSON object");
        yyjson_doc_free(文档);
        return NULL;
    }
    return 文档;
}

static inline const char *取字符串参数(yyjson_doc *文档, const char *键,
                                  const char *默认值)
{
    yyjson_val *值 = yyjson_obj_get(yyjson_doc_get_root(文档), 键);
    return (值 && yyjson_is_str(值)) ? yyjson_get_str(值) : 默认值;
}

static inline int64_t 取整数参数(yyjson_doc *文档, const char *键, int64_t 默认值)
{
    yyjson_val *值 = yyjson_obj_get(yyjson_doc_get_root(文档), 键);
    return (值 && yyjson_is_int(值)) ? yyjson_get_sint(值) : 默认值;
}

static inline bool 取布尔参数(yyjson_doc *文档, const char *键, bool 默认值)
{
    yyjson_val *值 = yyjson_obj_get(yyjson_doc_get_root(文档), 键);
    return (值 && yyjson_is_bool(值)) ? yyjson_get_bool(值) : 默认值;
}

static inline char *格式化输出(const char *格式, ...)
{
    va_list ap;
    va_start(ap, 格式);
    va_list 副本;
    va_copy(副本, ap);
    int 需要 = vsnprintf(NULL, 0, 格式, 副本);
    va_end(副本);
    if (需要 < 0) {
        va_end(ap);
        return NULL;
    }
    char *输出 = 分配内存((size_t)需要 + 1);
    if (输出) {
        vsnprintf(输出, (size_t)需要 + 1, 格式, ap);
    }
    va_end(ap);
    return 输出;
}

static inline int 工具错误(ag_tool_output *输出, const char *格式, ...)
{
    va_list ap;
    va_start(ap, 格式);
    va_list 副本;
    va_copy(副本, ap);
    int 需要 = vsnprintf(NULL, 0, 格式, 副本);
    va_end(副本);
    if (需要 < 0) {
        va_end(ap);
        return AG_ERR_INVALID;
    }
    char *文本 = 分配内存((size_t)需要 + 1);
    if (!文本) {
        va_end(ap);
        return AG_ERR_NOMEM;
    }
    vsnprintf(文本, (size_t)需要 + 1, 格式, ap);
    va_end(ap);
    输出->文本 = 文本;
    输出->是错误 = true;
    return AG_OK;
}

static inline void 工具文本(ag_tool_output *输出, char *文本)
{
    输出->文本 = 文本;
    输出->是错误 = false;
}

/* fork/exec 前调用：关闭 runner 继承下来的 IPC memfd/完成 pipe。否则被
 * 执行的 sh/adb/后台脚本可以读写宿主控制通道，守护进程还会一直持有。 */
static inline void 关闭继承描述符(void)
{
#if defined(__linux__) && defined(__NR_close_range)
    if (syscall(__NR_close_range, 3u, ~0u, 0) == 0) {
        return;
    }
#endif
    long 上限 = sysconf(_SC_OPEN_MAX);
    if (上限 < 0 || 上限 > 65536) {
        上限 = 65536;
    }
    for (int 描述符 = 3; 描述符 < 上限; 描述符++) {
        close(描述符);
    }
}

#endif
