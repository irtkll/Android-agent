#ifndef AGENT_PKG_NET_H
#define AGENT_PKG_NET_H

#include "agent/tools.h"
#include "插件宿主/error.h"
#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 下载到 目标（先写 .part 临时文件，校验后原子替换）。
 * 期望SHA256 非空时必须匹配。上限 为字节数，0 表示默认 256 MiB。 */
bool pkg下载文件(const char *地址, const char *目标,
                  const char *期望SHA256, size_t 上限,
                  const ag_tool_exec *执行, ag_error *错误);

bool pkg计算SHA256(const char *路径, char 输出[65], ag_error *错误);

/* 先用 tar -tzf 检查条目（拒绝绝对路径和 ..），再解包到 目标。 */
bool pkg安全解包(const char *压缩包, const char *目标, ag_error *错误);

bool pkg删除目录(const char *路径, ag_error *错误);

/* 递归合并目录（覆盖同名文件，保留符号链接）。 */
bool pkg合并目录(const char *源, const char *目标, ag_error *错误);

/* 运行外部程序；捕获时把 stdout/stderr 合并进 输出。 */
bool pkg运行程序(const char *程序, const char *const 参数[], bool 捕获,
                  ag_buf *输出, ag_error *错误);

#ifdef __cplusplus
}
#endif

#endif
