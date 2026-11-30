#include "agent/http.h"
#include "插件宿主/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct live_sink {
    int 状态;
    ag_buf 正文;
} live_sink;

static void 状态回调(void *用户, int 状态)
{
    ((live_sink *)用户)->状态 = 状态;
}

static bool 正文回调(void *用户, const char *数据, size_t 长度)
{
    return 缓冲追加(&((live_sink *)用户)->正文, 数据, 长度);
}

int main(void)
{
    /* 真实外网测试不放进默认 ctest：断网/代理/DNS 波动会制造假失败。
     * 需要时用 AGENT_TEST_HTTPS_LIVE=1 ./bin/agent_test_https_live 手动跑。 */
    if (!getenv("AGENT_TEST_HTTPS_LIVE")) {
        printf("agent_test_https_live: skipped (set AGENT_TEST_HTTPS_LIVE=1)\n");
        return 0;
    }
    live_sink 接收器;
    memset(&接收器, 0, sizeof(接收器));
    初始化缓冲(&接收器.正文);
    ag_http_sink HTTP接收器 = {
        .用户 = &接收器,
        .状态回调 = 状态回调,
        .正文回调 = 正文回调,
    };
    ag_http_request 请求缓冲 = {
        .方法 = "GET",
        .地址 = "https://example.com/",
    };
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 执行HTTP请求(&请求缓冲, &HTTP接收器, NULL, &错误);
    printf("rc=%d status=%d body=%zu err=%s\n", 结果码, 接收器.状态, 接收器.正文.长度,
           错误.消息);
    int 成功 = 结果码 == AG_OK && 接收器.状态 == 200 &&
             接收器.正文.数据 && strstr(接收器.正文.数据, "Example Domain");
    释放缓冲(&接收器.正文);
    return 成功 ? 0 : 1;
}
