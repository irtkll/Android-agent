/* 插件端文本/文件辅助函数的声明补齐。
 *
 * 最新宿主把 `源码/支撑/util.c` 的职责收窄到宿主内核自己使用的子集，
 * 公开的 `插件宿主/util.h` 不再声明这些函数；但官方插件 SDK 的客户端
 * 运行时（`sdk/源码/客户端_基础.c`）仍然实现它们，插件进程和进程内
 * 测试都依赖这些实现。这里只补声明，不复制实现：插件 .so 从
 * libplugin_host_sdk.a 解析符号，纯库测试链接同一个 SDK。 */
#ifndef AGENT_UTIL_COMPAT_H
#define AGENT_UTIL_COMPAT_H

#include "插件宿主/util.h"

#ifdef __cplusplus
extern "C" {
#endif

char *复制文本长度(const char *字符串, size_t 数量);
bool 以开头(const char *字符串, const char *前缀);
bool 以结尾(const char *字符串, const char *后缀);
char *去空白(char *字符串);
const void *查找内存(const void *查找范围, size_t 查找长度,
                      const void *目标字节, size_t 目标长度);

bool 缓冲追加格式(ag_buf *缓冲, const char *格式, ...) AG_PRINTF(2, 3);

bool 文件存在(const char *路径);
bool 是目录(const char *路径);
int64_t 文件大小(const char *路径);

void 当前ISO时间(char *输出, size_t 容量);
const char *平台名称(void);

int UTF8解码(const char *字符串, size_t 长度, uint32_t *码点);
int UTF8前一个(const char *字符串, size_t 位置);
size_t UTF8计数(const char *字符串, size_t 长度);

#ifdef __cplusplus
}
#endif

#endif
