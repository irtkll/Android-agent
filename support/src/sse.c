#include "sse.h"

#include <string.h>

#define AG_SSE_MAX_EVENT (16u * 1024u * 1024u)

void 初始化SSE(ag_sse *SSE)
{
    if (!SSE) {
        return;
    }
    初始化缓冲(&SSE->行);
    初始化缓冲(&SSE->数据);
    SSE->有数据 = false;
}

void 释放SSE(ag_sse *SSE)
{
    if (!SSE) {
        return;
    }
    释放缓冲(&SSE->行);
    释放缓冲(&SSE->数据);
    SSE->有数据 = false;
}

static bool 发出SSE事件(ag_sse *SSE, ag_sse_event_cb 事件回调, void *用户)
{
    if (!SSE->有数据) {
        重置缓冲(&SSE->数据);
        return true;
    }
    SSE->有数据 = false;
    if (事件回调) {
        事件回调(用户, SSE->数据.数据, SSE->数据.长度);
    }
    重置缓冲(&SSE->数据);
    return true;
}

static bool 处理SSE行(ag_sse *SSE, char *行, size_t 长度,
                         ag_sse_event_cb 事件回调, void *用户)
{
    if (长度 && 行[长度 - 1] == '\r') {
        长度--;
        行[长度] = '\0';
    }
    if (长度 == 0) {
        return 发出SSE事件(SSE, 事件回调, 用户);
    }
    if (行[0] == ':') {
        return true;
    }
    if (长度 >= 5 && memcmp(行, "data:", 5) == 0) {
        size_t 开始 = 5;
        if (开始 < 长度 && 行[开始] == ' ') {
            开始++;
        }
        size_t 追加 = 长度 - 开始;
        size_t 额外 = (SSE->有数据 ? 1 : 0) + 追加 + 1;
        if (额外 > AG_SSE_MAX_EVENT ||
            SSE->数据.长度 > AG_SSE_MAX_EVENT - 额外) {
            return false;
        }
        if (SSE->有数据 && !缓冲追加字符(&SSE->数据, '\n')) {
            return false;
        }
        if (!缓冲追加(&SSE->数据, 行 + 开始, 追加)) {
            return false;
        }
        SSE->有数据 = true;
    }
    return true;
}

/* HTTP 流结束时可能没有结尾空行；把最后一行和 pending 事件 flush 掉，
 * 否则 Provider 会误判流中断并触发自动续写，产生重复内容。 */
void 完成SSE(ag_sse *SSE, ag_sse_event_cb 事件回调, void *用户)
{
    if (!SSE) {
        return;
    }
    if (SSE->行.长度) {
        处理SSE行(SSE, SSE->行.数据, SSE->行.长度, 事件回调, 用户);
        重置缓冲(&SSE->行);
    }
    发出SSE事件(SSE, 事件回调, 用户);
}

bool SSE输入(ag_sse *SSE, const char *字节, size_t 长度,
                 ag_sse_event_cb 事件回调, void *用户)
{
    if (!SSE || (!字节 && 长度)) {
        return false;
    }
    size_t 偏移 = 0;
    while (偏移 < 长度) {
        const char *开始 = 字节 + 偏移;
        size_t 剩余 = 长度 - 偏移;
        size_t 取用 = 扫描字节(开始, 剩余, '\n');
        bool 有换行 = 取用 < 剩余;
        if (SSE->行.长度 + 取用 > AG_SSE_MAX_EVENT) {
            return false;
        }
        if (取用 && !缓冲追加(&SSE->行, 开始, 取用)) {
            return false;
        }
        偏移 += 取用;
        if (!有换行) {
            break;
        }
        偏移++; /* consume '\n' */
        bool 成功 = 处理SSE行(SSE, SSE->行.数据, SSE->行.长度, 事件回调, 用户);
        重置缓冲(&SSE->行);
        if (!成功) {
            return false;
        }
    }
    return true;
}
