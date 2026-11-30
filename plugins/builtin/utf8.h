#ifndef AGENT_BUILTIN_UTF8_H
#define AGENT_BUILTIN_UTF8_H

#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 返回从 字节 开始的合法 UTF-8 序列长度；0 表示非法序列。 */
static inline size_t UTF8序列长度(const unsigned char *字节, size_t 剩余)
{
    if (!字节 || 剩余 == 0) {
        return 0;
    }
    unsigned char 首 = 字节[0];
    if (首 < 0x80) {
        /* NUL 会截断 C 字符串，按非法处理。 */
        return 首 == 0 ? 0 : 1;
    }
    if (首 >= 0xC2 && 首 <= 0xDF) {
        if (剩余 < 2 || (字节[1] & 0xC0) != 0x80) {
            return 0;
        }
        return 2;
    }
    if (首 == 0xE0) {
        if (剩余 < 3 || 字节[1] < 0xA0 || 字节[1] > 0xBF ||
            (字节[2] & 0xC0) != 0x80) {
            return 0;
        }
        return 3;
    }
    if ((首 >= 0xE1 && 首 <= 0xEC) || 首 == 0xEE || 首 == 0xEF) {
        if (剩余 < 3 || (字节[1] & 0xC0) != 0x80 ||
            (字节[2] & 0xC0) != 0x80) {
            return 0;
        }
        return 3;
    }
    if (首 == 0xED) {
        if (剩余 < 3 || 字节[1] < 0x80 || 字节[1] > 0x9F ||
            (字节[2] & 0xC0) != 0x80) {
            return 0;
        }
        return 3;
    }
    if (首 == 0xF0) {
        if (剩余 < 4 || 字节[1] < 0x90 || 字节[1] > 0xBF ||
            (字节[2] & 0xC0) != 0x80 || (字节[3] & 0xC0) != 0x80) {
            return 0;
        }
        return 4;
    }
    if (首 >= 0xF1 && 首 <= 0xF3) {
        if (剩余 < 4 || (字节[1] & 0xC0) != 0x80 ||
            (字节[2] & 0xC0) != 0x80 || (字节[3] & 0xC0) != 0x80) {
            return 0;
        }
        return 4;
    }
    if (首 == 0xF4) {
        if (剩余 < 4 || 字节[1] < 0x80 || 字节[1] > 0x8F ||
            (字节[2] & 0xC0) != 0x80 || (字节[3] & 0xC0) != 0x80) {
            return 0;
        }
        return 4;
    }
    return 0;
}

/* 返回 文本 中不超过 长度 的最长合法 UTF-8 前缀长度。 */
static inline size_t UTF8有效前缀(const char *文本, size_t 长度)
{
    if (!文本) {
        return 0;
    }
    const unsigned char *字节 = (const unsigned char *)文本;
    size_t 位置 = 0;
    while (位置 < 长度) {
        size_t 步长 = UTF8序列长度(字节 + 位置, 长度 - 位置);
        if (步长 == 0) {
            break;
        }
        位置 += 步长;
    }
    return 位置;
}

/* 把非法字节替换成 U+FFFD，返回新分配的合法 UTF-8 字符串。
 * 每个非法字节最多扩展成 3 字节。 */
static inline char *清洗UTF8(const char *文本, size_t 长度)
{
    if (!文本) {
        长度 = 0;
    }
    if (长度 > (SIZE_MAX - 1) / 3) {
        return NULL;
    }
    char *输出 = 分配内存(长度 * 3 + 1);
    if (!输出) {
        return NULL;
    }
    const unsigned char *字节 = (const unsigned char *)文本;
    size_t 位置 = 0;
    size_t 写入 = 0;
    while (位置 < 长度) {
        size_t 步长 = UTF8序列长度(字节 + 位置, 长度 - 位置);
        if (步长 == 0) {
            输出[写入++] = (char)0xEF;
            输出[写入++] = (char)0xBF;
            输出[写入++] = (char)0xBD;
            位置++;
            continue;
        }
        memcpy(输出 + 写入, 字节 + 位置, 步长);
        写入 += 步长;
        位置 += 步长;
    }
    输出[写入] = '\0';
    return 输出;
}

#endif
