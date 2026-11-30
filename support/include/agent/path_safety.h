#ifndef AGENT_PATH_SAFETY_H
#define AGENT_PATH_SAFETY_H

#include "插件宿主/error.h"
#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

bool 解析路径(const char *根目录, const char *路径,
                char *输出, size_t 容量, ag_error *错误);

/* 在根目录下打开路径，Linux 用 openat2(RESOLVE_BENEATH) 把“校验”和
 * “打开”合并成一步，消除 realpath→open 的 TOCTOU。失败返回 -1。 */
int 安全打开路径(const char *根目录, const char *路径, int 标志,
                  mode_t 模式, ag_error *错误);

/* 安全打开并读取常规文件的前 上限 字节；截断 输出是否还有剩余内容。 */
bool 安全读取文件(const char *根目录, const char *路径, ag_buf *输出,
                  size_t 上限, bool *截断, ag_error *错误);

/* 在根目录内原子写：父目录用 openat2 固定，临时文件用 openat 创建，
 * renameat 替换目标，不跟随目标符号链接。 */
bool 安全原子写文件(const char *根目录, const char *路径,
                    const void *数据, size_t 长度, ag_error *错误);

#endif
