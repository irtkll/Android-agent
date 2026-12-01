#include "agent/util_compat.h"
#include "插件宿主/util.h"
#include "sse.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double 现在秒(void)
{
    struct timespec 时间;
    clock_gettime(CLOCK_MONOTONIC, &时间);
    return (double)时间.tv_sec + (double)时间.tv_nsec / 1e9;
}

static void 跑扫描基准(void)
{
    const size_t 大小 = 64u * 1024u * 1024u;
    char *数据 = malloc(大小);
    if (!数据) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 大小; 索引++) {
        数据[索引] = (索引 % 97 == 0) ? '\n' : (char)(索引 * 31u);
    }
    数据[大小 - 1] = '\n';

    volatile size_t 累加 = 0;
    double 开始 = 现在秒();
    for (int 轮 = 0; 轮 < 8; 轮++) {
        size_t 偏移 = 0;
        while (偏移 < 大小) {
            size_t 命中 = 扫描字节(数据 + 偏移, 大小 - 偏移, '\n');
            累加 += 命中;
            偏移 += 命中 + 1;
        }
    }
    double 汇编耗时 = 现在秒() - 开始;

    开始 = 现在秒();
    for (int 轮 = 0; 轮 < 8; 轮++) {
        size_t 偏移 = 0;
        while (偏移 < 大小) {
            const char *命中 = memchr(数据 + 偏移, '\n', 大小 - 偏移);
            size_t 距离 = 命中 ? (size_t)(命中 - (数据 + 偏移)) : 大小 - 偏移;
            累加 += 距离;
            偏移 += 距离 + 1;
        }
    }
    double libc耗时 = 现在秒() - 开始;

    double 字节数 = (double)大小 * 8.0;
    printf("scan: asm=%6.1f MB/s libc=%6.1f MB/s (accum=%zu)\n",
           字节数 / 汇编耗时 / 1e6, 字节数 / libc耗时 / 1e6,
           (size_t)累加);
    free(数据);
}

static size_t 事件数 = 0;

static void 计数事件(void *用户, char *数据, size_t 长度)
{
    (void)用户;
    (void)数据;
    (void)长度;
    事件数++;
}

static void 跑SSE基准(void)
{
    const char *事件 =
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"}}]}\n\n";
    const size_t 事件长 = strlen(事件);
    const int 次数 = 250000;
    ag_sse 解析器;
    初始化SSE(&解析器);
    double 开始 = 现在秒();
    for (int 索引 = 0; 索引 < 次数; 索引++) {
        SSE输入(&解析器, 事件, 事件长, 计数事件, NULL);
    }
    double 耗时 = 现在秒() - 开始;
    printf("sse: %.2f M events/s (%.1f MB/s, %zu events)\n",
           次数 / 耗时 / 1e6, 次数 * 事件长 / 耗时 / 1e6, 事件数);
    释放SSE(&解析器);
}

int main(void)
{
    printf("AndroidAgent core benchmark\n");
    printf("platform=%s\n", 平台名称());
    跑扫描基准();
    跑SSE基准();
    return 0;
}
