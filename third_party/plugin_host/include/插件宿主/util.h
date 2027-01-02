#ifndef PLUGIN_HOST_UTIL_H
#define PLUGIN_HOST_UTIL_H

#include "插件宿主/error.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ag_log_level {
    AG_LOG_DEBUG = 0,
    AG_LOG_INFO,
    AG_LOG_WARN,
    AG_LOG_ERROR
} ag_log_level;

#if defined(__GNUC__) || defined(__clang__)
#define AG_PRINTF(格式位置, 参数位置) __attribute__((format(printf, 格式位置, 参数位置)))
#else
#define AG_PRINTF(格式位置, 参数位置)
#endif

void *分配内存(size_t 大小);
void *分配清零内存(size_t 数量, size_t 大小);
void *重新分配内存(void *指针, size_t 大小);
void 释放内存(void *指针);
char *复制文本(const char *字符串);

typedef struct ag_buf {
    char *数据;
    size_t 长度;
    size_t 容量;
} ag_buf;

void 初始化缓冲(ag_buf *缓冲);
void 释放缓冲(ag_buf *缓冲);
void 重置缓冲(ag_buf *缓冲);
bool 缓冲预留(ag_buf *缓冲, size_t 额外);
bool 缓冲追加(ag_buf *缓冲, const void *数据, size_t 长度);
bool 缓冲追加字符串(ag_buf *缓冲, const char *字符串);
bool 缓冲追加字符(ag_buf *缓冲, char 字符);
/* 追加一个带引号的 JSON 字符串（转义 " \ 和所有控制字符）。 */
bool 缓冲追加JSON字符串(ag_buf *缓冲, const char *字符串);
char *取出缓冲(ag_buf *缓冲);

#define AG_ARRAY_LEN(数组) (sizeof(数组) / sizeof((数组)[0]))
#define AG_MIN(左, 右) ((左) < (右) ? (左) : (右))
#define AG_MAX(左, 右) ((左) > (右) ? (左) : (右))

size_t 复制字符串(char *目标, const char *源, size_t 容量);
bool 创建目录(const char *路径, ag_error *错误);
bool 文件读取(const char *路径, ag_buf *输出, size_t 最大字节数, ag_error *错误);
bool 原子写文件(const char *路径, const void *数据, size_t 长度, ag_error *错误);
/* 两个 stat 是否描述同一份未变化的文件（dev/ino/size/mtime/ctime）。 */
bool 文件身份相同(const struct stat *甲, const struct stat *乙);

bool 拼接路径(char *输出, size_t 容量, const char *基准, const char *子项);
bool 路径目录(char *输出, size_t 容量, const char *路径);

int64_t 当前毫秒(void);
/* 单调时钟毫秒，用于超时/空闲计时；不受系统时间调整影响。 */
int64_t 当前单调毫秒(void);

bool UTF8有效(const char *字符串, size_t 长度);

void 设置日志级别(int 级别);
void 写日志(int 级别, const char *格式, ...) AG_PRINTF(2, 3);

/* 字节查找：返回第一个目标字节的下标；找不到返回 长度。实现走 memchr。 */
size_t 扫描字节(const char *数据, size_t 长度, unsigned char 目标字节);

#ifdef __cplusplus
}
#endif

#endif
