#ifndef AGENT_BUILTIN_DIFF_H
#define AGENT_BUILTIN_DIFF_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Generate a bounded unified diff. Returns a newly allocated string, or NULL
 * when the contents are equal or the input cannot be diffed safely.
 */
char *生成统一差异(const char *旧文本, size_t 旧长度,
                   const char *新文本, size_t 新长度,
                   const char *路径, size_t 最大输出);

/*
 * Count the added/deleted lines using the same prefix/suffix boundary as the
 * unified diff, without constructing or truncating the diff text.
 */
bool 统计统一差异行(const char *旧文本, size_t 旧长度,
                    const char *新文本, size_t 新长度,
                    size_t *增加, size_t *删除);

#ifdef __cplusplus
}
#endif

#endif
