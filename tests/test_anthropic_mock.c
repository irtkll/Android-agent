#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "agent/config.h"
#include "agent/provider.h"
#include "插件宿主/util.h"
#include "test_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

ag_provider *创建Anthropic提供者(const ag_config *配置, ag_error *错误);

typedef struct sink_state {
    ag_buf 文本;
    ag_buf 推理;
    int 工具开始数;
    int 参数片段数;
    char 工具名称[64];
    char 工具标识[64];
    int 文本回调次数;
    bool 启用取消;
    bool 取消后置;
    ag_usage 用量;
    bool 收到用量;
} sink_state;

static void 文本回调(void *用户, const char *文本)
{
    sink_state *接收器 = (sink_state *)用户;
    接收器->文本回调次数++;
    缓冲追加字符串(&接收器->文本, 文本);
    if (接收器->启用取消) {
        接收器->取消后置 = true;
    }
}

static void 推理回调(void *用户, const char *文本)
{
    缓冲追加字符串(&((sink_state *)用户)->推理, 文本);
}

static void 工具开始回调(void *用户, size_t 序号, const char *标识,
                          const char *名称)
{
    (void)序号;
    sink_state *接收器 = (sink_state *)用户;
    接收器->工具开始数++;
    snprintf(接收器->工具标识, sizeof(接收器->工具标识), "%s",
             标识 ? 标识 : "");
    snprintf(接收器->工具名称, sizeof(接收器->工具名称), "%s",
             名称 ? 名称 : "");
}

static void 工具参数回调(void *用户, size_t 序号, const char *片段)
{
    (void)序号;
    (void)片段;
    ((sink_state *)用户)->参数片段数++;
}

static bool 取消检查(void *用户)
{
    return ((sink_state *)用户)->取消后置;
}

static void 用量回调(void *用户, const ag_usage *用量)
{
    sink_state *接收器 = (sink_state *)用户;
    接收器->用量 = *用量;
    接收器->收到用量 = true;
}

static int 创建监听器(int *端口输出)
{
    int 文件描述符 = socket(AF_INET, SOCK_STREAM, 0);
    if (文件描述符 < 0) {
        return -1;
    }
    int 启用 = 1;
    setsockopt(文件描述符, SOL_SOCKET, SO_REUSEADDR, &启用, sizeof(启用));
    struct sockaddr_in 地址;
    memset(&地址, 0, sizeof(地址));
    地址.sin_family = AF_INET;
    地址.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(文件描述符, (struct sockaddr *)&地址, sizeof(地址)) != 0 ||
        listen(文件描述符, 1) != 0) {
        close(文件描述符);
        return -1;
    }
    socklen_t 长度 = sizeof(地址);
    if (getsockname(文件描述符, (struct sockaddr *)&地址, &长度) != 0) {
        close(文件描述符);
        return -1;
    }
    *端口输出 = ntohs(地址.sin_port);
    return 文件描述符;
}

static bool 发送全部(int 文件描述符, const void *数据, size_t 长度)
{
    const char *字节 = (const char *)数据;
    size_t 已写 = 0;
    while (已写 < 长度) {
        ssize_t 数量 = send(文件描述符, 字节 + 已写, 长度 - 已写,
                            MSG_NOSIGNAL);
        if (数量 <= 0) {
            return false;
        }
        已写 += (size_t)数量;
    }
    return true;
}

static bool 写全部(int 文件描述符, const void *数据, size_t 长度)
{
    const char *字节 = (const char *)数据;
    size_t 已写 = 0;
    while (已写 < 长度) {
        ssize_t 数量 = write(文件描述符, 字节 + 已写, 长度 - 已写);
        if (数量 <= 0) {
            return false;
        }
        已写 += (size_t)数量;
    }
    return true;
}

static bool 读取HTTP请求(int 客户端, ag_buf *缓冲)
{
    char 块[8192];
    size_t 头结束 = 0;
    for (;;) {
        ssize_t 数量 = recv(客户端, 块, sizeof(块), 0);
        if (数量 <= 0) {
            return false;
        }
        if (!缓冲追加(缓冲, 块, (size_t)数量)) {
            return false;
        }
        const char *结束 = 查找内存(缓冲->数据, 缓冲->长度, "\r\n\r\n", 4);
        if (结束) {
            头结束 = (size_t)(结束 - 缓冲->数据) + 4;
            break;
        }
        if (缓冲->长度 > 65536) {
            return false;
        }
    }
    long long 内容长度 = 0;
    char *头列表 = 复制文本长度(缓冲->数据, 头结束);
    if (!头列表) {
        return false;
    }
    char *保存指针 = NULL;
    for (char *行 = strtok_r(头列表, "\r\n", &保存指针); 行;
         行 = strtok_r(NULL, "\r\n", &保存指针)) {
        if (strncasecmp(行, "Content-Length:", 15) == 0) {
            内容长度 = strtoll(行 + 15, NULL, 10);
        }
    }
    free(头列表);
    while ((long long)(缓冲->长度 - 头结束) < 内容长度) {
        ssize_t 数量 = recv(客户端, 块, sizeof(块), 0);
        if (数量 <= 0) {
            break;
        }
        if (!缓冲追加(缓冲, 块, (size_t)数量)) {
            return false;
        }
    }
    return true;
}

static void 转发请求(int 请求管道, const ag_buf *请求)
{
    if (请求管道 < 0) {
        return;
    }
    uint32_t 长度 = (uint32_t)请求->长度;
    if (!写全部(请求管道, &长度, sizeof(长度))) {
        return;
    }
    写全部(请求管道, 请求->数据, 请求->长度);
}

static void 发送响应头(int 客户端, int 状态, const char *原因,
                       const char *内容类型, size_t 长度)
{
    char 头[512];
    int 数量 = snprintf(头, sizeof(头),
                        "HTTP/1.1 %d %s\r\n"
                        "Content-Type: %s\r\n"
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n\r\n",
                        状态, 原因, 内容类型, 长度);
    if (数量 > 0 && (size_t)数量 < sizeof(头)) {
        发送全部(客户端, 头, (size_t)数量);
    }
}

static const char 正常响应[] =
    "event: message_start\n"
    "data: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\","
    "\"type\":\"message\",\"role\":\"assistant\",\"content\":[],"
    "\"model\":\"test-model\",\"stop_reason\":null,"
    "\"usage\":{\"input_tokens\":1,\"cache_read_input_tokens\":3,"
    "\"cache_creation_input_tokens\":2,\"output_tokens\":0}}}\n\n"
    "event: content_block_start\n"
    "data: {\"type\":\"content_block_start\",\"index\":0,"
    "\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":0,"
    "\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"think \"}}\n\n"
    "event: content_block_stop\n"
    "data: {\"type\":\"content_block_stop\",\"index\":0}\n\n"
    "event: content_block_start\n"
    "data: {\"type\":\"content_block_start\",\"index\":1,"
    "\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":1,"
    "\"delta\":{\"type\":\"text_delta\",\"text\":\"Hel\"}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":1,"
    "\"delta\":{\"type\":\"text_delta\",\"text\":\"lo\"}}\n\n"
    "event: content_block_stop\n"
    "data: {\"type\":\"content_block_stop\",\"index\":1}\n\n"
    "event: content_block_start\n"
    "data: {\"type\":\"content_block_start\",\"index\":2,"
    "\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_1\","
    "\"name\":\"fs_read\",\"input\":{}}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":2,"
    "\"delta\":{\"type\":\"input_json_delta\","
    "\"partial_json\":\"{\\\"path\\\":\"}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":2,"
    "\"delta\":{\"type\":\"input_json_delta\","
    "\"partial_json\":\"\\\"b\\\"}\"}}\n\n"
    "event: content_block_stop\n"
    "data: {\"type\":\"content_block_stop\",\"index\":2}\n\n"
    "event: message_delta\n"
    "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":"
    "\"tool_use\",\"stop_sequence\":null},\"usage\":{\"output_tokens\":12}}\n\n"
    "event: message_stop\n"
    "data: {\"type\":\"message_stop\"}\n\n";

static const char 错误响应[] =
    "event: error\n"
    "data: {\"type\":\"error\",\"error\":{\"type\":\"overloaded_error\","
    "\"message\":\"overloaded\"}}\n\n";

static const char 取消响应[] =
    "event: message_start\n"
    "data: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_c\","
    "\"type\":\"message\",\"role\":\"assistant\",\"content\":[],"
    "\"model\":\"test-model\",\"stop_reason\":null,"
    "\"usage\":{\"input_tokens\":1,\"output_tokens\":0}}}\n\n"
    "event: content_block_start\n"
    "data: {\"type\":\"content_block_start\",\"index\":0,"
    "\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":0,"
    "\"delta\":{\"type\":\"text_delta\",\"text\":\"one\"}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":0,"
    "\"delta\":{\"type\":\"text_delta\",\"text\":\"two\"}}\n\n"
    "event: message_stop\n"
    "data: {\"type\":\"message_stop\"}\n\n";

/* 断流响应：带缓存用量和一段正文，然后直接结束，没有 message_delta /
 * message_stop。客户端应判成 AG_ERR_IO 并把部分消息交给 Agent 续写。 */
static const char 截断响应[] =
    "event: message_start\n"
    "data: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_t\","
    "\"type\":\"message\",\"role\":\"assistant\",\"content\":[],"
    "\"model\":\"test-model\",\"stop_reason\":null,"
    "\"usage\":{\"input_tokens\":1,\"cache_read_input_tokens\":3,"
    "\"cache_creation_input_tokens\":2,\"output_tokens\":0}}}\n\n"
    "event: content_block_start\n"
    "data: {\"type\":\"content_block_start\",\"index\":0,"
    "\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":0,"
    "\"delta\":{\"type\":\"text_delta\",\"text\":\"half\"}}\n\n";

static void 发送截断响应(int 客户端)
{
    size_t 长度 = strlen(截断响应);
    发送响应头(客户端, 200, "OK", "text/event-stream", 长度);
    发送全部(客户端, 截断响应, 长度);
}

static void 发送正常响应(int 客户端)
{
    size_t 长度 = strlen(正常响应);
    发送响应头(客户端, 200, "OK", "text/event-stream", 长度);
    /* 故意在 "data: " 之后切块，让下一块以 JSON 的 '{' 开始。
     * 这能覆盖真实的网络分块边界，避免把合法 SSE 误判成非 SSE。 */
    const char *分界点 = strstr(正常响应, "data: {");
    size_t 部分 = 分界点
                       ? (size_t)(分界点 - 正常响应) + strlen("data: ")
                       : 长度 / 3;
    if (部分 == 0 || 部分 >= 长度) {
        部分 = 长度 / 3;
    }
    if (!发送全部(客户端, 正常响应, 部分)) {
        return;
    }
    usleep(2000);
    if (!发送全部(客户端, 正常响应 + 部分, 长度 - 部分)) {
        return;
    }
}

static void 发送HTTP错误(int 客户端)
{
    static const char 正文[] =
        "{\"type\":\"error\",\"error\":{\"type\":\"invalid_request_error\","
        "\"message\":\"bad request\"}}";
    发送响应头(客户端, 400, "Bad Request", "application/json",
                strlen(正文));
    发送全部(客户端, 正文, strlen(正文));
}

static void 发送空响应(int 客户端)
{
    发送响应头(客户端, 200, "OK", "text/event-stream", 0);
}

static void 发送SSE错误(int 客户端)
{
    size_t 长度 = strlen(错误响应);
    发送响应头(客户端, 200, "OK", "text/event-stream", 长度);
    发送全部(客户端, 错误响应, 长度);
}

static void 发送取消响应(int 客户端)
{
    size_t 长度 = strlen(取消响应);
    const char *分界 = strstr(取消响应, "\"text\":\"two\"");
    size_t 前半 = 分界 ? (size_t)(分界 - 取消响应) : 长度 / 2;
    发送响应头(客户端, 200, "OK", "text/event-stream", 长度);
    if (!发送全部(客户端, 取消响应, 前半)) {
        return;
    }
    usleep(200000);
    发送全部(客户端, 取消响应 + 前半, 长度 - 前半);
}

static void 服务子进程(int 监听器, int 请求管道)
{
    alarm(20);
    for (int 轮次 = 1; 轮次 <= 6; 轮次++) {
        int 客户端 = accept(监听器, NULL, NULL);
        if (客户端 < 0) {
            _exit(1);
        }
        ag_buf 请求;
        初始化缓冲(&请求);
        if (读取HTTP请求(客户端, &请求)) {
            转发请求(请求管道, &请求);
        }
        释放缓冲(&请求);

        if (轮次 == 1) {
            发送正常响应(客户端);
        } else if (轮次 == 2) {
            发送HTTP错误(客户端);
        } else if (轮次 == 3) {
            发送空响应(客户端);
        } else if (轮次 == 4) {
            发送SSE错误(客户端);
        } else if (轮次 == 5) {
            发送取消响应(客户端);
        } else {
            发送截断响应(客户端);
        }
        close(客户端);
    }
    if (请求管道 >= 0) {
        close(请求管道);
    }
    _exit(0);
}

static ssize_t 读父进程请求(int 文件描述符, char *输出, size_t 容量)
{
    uint32_t 长度 = 0;
    size_t 已读 = 0;
    while (已读 < sizeof(长度)) {
        ssize_t 数量 = read(文件描述符, (char *)&长度 + 已读,
                            sizeof(长度) - 已读);
        if (数量 <= 0) {
            return -1;
        }
        已读 += (size_t)数量;
    }
    if ((size_t)长度 + 1 > 容量) {
        size_t 剩余 = 长度;
        char 丢弃[512];
        while (剩余 > 0) {
            ssize_t 数量 = read(文件描述符, 丢弃,
                                AG_MIN(剩余, sizeof(丢弃)));
            if (数量 <= 0) {
                return -1;
            }
            剩余 -= (size_t)数量;
        }
        return -1;
    }
    已读 = 0;
    while (已读 < 长度) {
        ssize_t 数量 = read(文件描述符, 输出 + 已读, 长度 - 已读);
        if (数量 <= 0) {
            return -1;
        }
        已读 += (size_t)数量;
    }
    输出[长度] = '\0';
    return (ssize_t)长度;
}

static void 重置接收器(sink_state *接收器)
{
    重置缓冲(&接收器->文本);
    重置缓冲(&接收器->推理);
    接收器->工具开始数 = 0;
    接收器->参数片段数 = 0;
    接收器->文本回调次数 = 0;
    接收器->工具名称[0] = '\0';
    接收器->工具标识[0] = '\0';
    接收器->启用取消 = false;
    接收器->取消后置 = false;
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);

    int 端口 = 0;
    int 监听器 = 创建监听器(&端口);
    CHECK(监听器 >= 0);
    int 请求管道[2];
    CHECK(pipe(请求管道) == 0);
    pid_t 进程 = fork();
    CHECK(进程 >= 0);
    if (进程 == 0) {
        close(请求管道[0]);
        服务子进程(监听器, 请求管道[1]);
        _exit(1);
    }
    close(请求管道[1]);
    close(监听器);

    char 基准地址[160];
    snprintf(基准地址, sizeof(基准地址), "http://127.0.0.1:%d", 端口);

    ag_config 配置;
    初始化配置(&配置);
    配置默认值(&配置);
    free(配置.基础地址);
    配置.基础地址 = 复制文本(基准地址);
    free(配置.接口密钥);
    配置.接口密钥 = 复制文本("secret");
    free(配置.模型);
    配置.模型 = 复制文本("deepseek-v4.1-flash");
    free(配置.思考强度);
    配置.思考强度 = 复制文本("none");
    配置.最大令牌 = 128;
    配置.温度 = 0.5;
    CHECK(配置.基础地址 && 配置.接口密钥 && 配置.模型);

    ag_message_list 消息列表;
    初始化消息列表(&消息列表);
    CHECK(消息列表追加(&消息列表, AG_ROLE_SYSTEM, "sys1"));
    CHECK(消息列表追加(&消息列表, AG_ROLE_SYSTEM, "sys2"));
    CHECK(消息列表追加(&消息列表, AG_ROLE_USER, "hi"));
    ag_message *历史助手 = 消息列表追加(&消息列表, AG_ROLE_ASSISTANT,
                                           "previous");
    CHECK(历史助手);
    CHECK(消息添加工具调用(历史助手, "toolu_prev", "fs_read",
                                 "{\"path\":\"a\"}"));
    ag_message *历史工具 = 消息列表追加(&消息列表, AG_ROLE_TOOL, "file-a");
    CHECK(历史工具);
    CHECK(消息设置工具调用ID(历史工具, "toolu_prev"));

    const ag_tool_spec 工具 = {
        .名称 = "fs_read",
        .描述 = "read",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{\"path\":"
            "{\"type\":\"string\"}},\"required\":[\"path\"]}",
        .只读 = true,
    };

    sink_state 接收器;
    memset(&接收器, 0, sizeof(接收器));
    初始化缓冲(&接收器.文本);
    初始化缓冲(&接收器.推理);
    ag_stream_sink 流 = {
        .用户 = &接收器,
        .文本回调 = 文本回调,
        .推理回调 = 推理回调,
        .工具开始回调 = 工具开始回调,
        .工具参数回调 = 工具参数回调,
        .用量回调 = 用量回调,
        .取消检查 = 取消检查,
    };

    ag_error 错误;
    清空错误(&错误);
    ag_provider *提供者 = 创建Anthropic提供者(&配置, &错误);
    CHECK(提供者);

    char 请求文本[32768];

    /* 第 1 轮：完整 Anthropic SSE 流。 */
    ag_message *助手 = NULL;
    int 结果码 = 执行提供者请求(提供者, &消息列表, &工具, 1, &流,
                                  &助手, &错误);
    if (结果码 != AG_OK) {
        fprintf(stderr, "round 1 failed: %s\n", 错误.消息);
        return 1;
    }
    CHECK(助手);
    CHECK_STR_EQ(助手->内容, "Hello");
    CHECK_STR_EQ(助手->推理, "think ");
    CHECK(助手->工具调用数量 == 1);
    CHECK_STR_EQ(助手->工具调用[0].标识, "toolu_1");
    CHECK_STR_EQ(助手->工具调用[0].名称, "fs_read");
    CHECK_STR_EQ(助手->工具调用[0].参数, "{\"path\":\"b\"}");
    CHECK_STR_EQ(接收器.文本.数据, "Hello");
    CHECK_STR_EQ(接收器.推理.数据, "think ");
    CHECK(接收器.工具开始数 == 1);
    CHECK(接收器.参数片段数 == 2);
    CHECK(接收器.文本回调次数 == 2);
    CHECK_STR_EQ(接收器.工具名称, "fs_read");
    CHECK_STR_EQ(接收器.工具标识, "toolu_1");
    CHECK(接收器.收到用量);
    CHECK(接收器.用量.输入精确);
    CHECK(接收器.用量.输出精确);
    CHECK(接收器.用量.输入令牌 == 6);
    CHECK(接收器.用量.输出令牌 == 12);
    CHECK(接收器.用量.缓存命中率有效);
    CHECK(接收器.用量.缓存命中率 == 50.0);
    CHECK(接收器.用量.生成毫秒 >= 0);

    ssize_t 请求长度 = 读父进程请求(请求管道[0], 请求文本,
                                          sizeof(请求文本));
    CHECK(请求长度 > 0);
    CHECK(strstr(请求文本, "POST /v1/messages HTTP/1.1") != NULL);
    CHECK(strstr(请求文本, "x-api-key: secret") != NULL);
    CHECK(strstr(请求文本, "Authorization: Bearer secret") != NULL);
    CHECK(strstr(请求文本, "anthropic-version: 2023-06-01") != NULL);
    CHECK(strstr(请求文本, "content-type: application/json") != NULL);
    CHECK(strstr(请求文本, "accept: text/event-stream") != NULL);
    CHECK(strstr(请求文本, "\"model\":\"deepseek-v4.1-flash\"") != NULL);
    CHECK(strstr(请求文本, "\"max_tokens\":128") != NULL);
    CHECK(strstr(请求文本, "\"stream\":true") != NULL);
    CHECK(strstr(请求文本, "\"thinking\":{\"type\":\"disabled\"}") != NULL);
    CHECK(strstr(请求文本, "\"reasoning_effort\"") == NULL);
    CHECK(strstr(请求文本, "\"output_config\"") == NULL);
    /* 新版 Claude 已弃用 temperature；Anthropic 请求不再携带该字段。 */
    CHECK(strstr(请求文本, "\"temperature\"") == NULL);
    CHECK(strstr(请求文本, "\"system\":\"sys1\\n\\nsys2\"") != NULL);
    CHECK(strstr(请求文本, "\"text\":\"hi\"") != NULL);
    CHECK(strstr(请求文本, "\"text\":\"previous\"") != NULL);
    CHECK(strstr(请求文本, "\"type\":\"tool_use\"") != NULL);
    CHECK(strstr(请求文本, "\"id\":\"toolu_prev\"") != NULL);
    CHECK(strstr(请求文本, "\"input\":{\"path\":\"a\"}") != NULL);
    CHECK(strstr(请求文本, "\"type\":\"tool_result\"") != NULL);
    CHECK(strstr(请求文本, "\"tool_use_id\":\"toolu_prev\"") != NULL);
    CHECK(strstr(请求文本, "\"content\":\"file-a\"") != NULL);
    CHECK(strstr(请求文本, "\"input_schema\":{\"type\":\"object\"") != NULL);

    释放消息(助手);
    free(助手);
    助手 = NULL;

    /* 第 2 轮：base_url 以 /v1/ 结尾，max_tokens<=0 回退 1024，HTTP 400。 */
    free(配置.思考强度);
    配置.思考强度 = 复制文本("high");
    char 带版本地址[192];
    snprintf(带版本地址, sizeof(带版本地址), "%s/v1/", 基准地址);
    free(配置.基础地址);
    配置.基础地址 = 复制文本(带版本地址);
    配置.最大令牌 = 0;
    重置接收器(&接收器);
    清空错误(&错误);
    助手 = NULL;
    结果码 = 执行提供者请求(提供者, &消息列表, &工具, 1, &流,
                                  &助手, &错误);
    CHECK(结果码 == AGENT_ERR_HTTP);
    CHECK(助手 == NULL);
    CHECK(strstr(错误.消息, "HTTP 400") != NULL);
    CHECK(strstr(错误.消息, "bad request") != NULL);
    ssize_t 请求长度二 = 读父进程请求(请求管道[0], 请求文本,
                                            sizeof(请求文本));
    CHECK(请求长度二 > 0);
    CHECK(strstr(请求文本, "POST /v1/messages HTTP/1.1") != NULL);
    CHECK(strstr(请求文本, "\"max_tokens\":1024") != NULL);
    CHECK(strstr(请求文本, "\"thinking\":{\"type\":\"enabled\"}") != NULL);
    CHECK(strstr(请求文本, "\"output_config\":{\"effort\":\"high\"}") != NULL);

    /* 第 3 轮：base_url 已含 /v1/messages，空 200 响应。 */
    char 完整地址[192];
    snprintf(完整地址, sizeof(完整地址), "%s/v1/messages", 基准地址);
    free(配置.基础地址);
    配置.基础地址 = 复制文本(完整地址);
    配置.最大令牌 = 128;
    重置接收器(&接收器);
    清空错误(&错误);
    助手 = NULL;
    结果码 = 执行提供者请求(提供者, &消息列表, &工具, 1, &流,
                                  &助手, &错误);
    /* 空 200 响应按连接级中断处理，交给 Agent 重试/续写。 */
    CHECK(结果码 == AG_ERR_IO);
    CHECK(助手 == NULL);
    CHECK(strstr(错误.消息, "event stream ended unexpectedly") != NULL);
    ssize_t 请求长度三 = 读父进程请求(请求管道[0], 请求文本,
                                            sizeof(请求文本));
    CHECK(请求长度三 > 0);
    CHECK(strstr(请求文本, "POST /v1/messages HTTP/1.1") != NULL);

    /* 第 4 轮：SSE error 事件。 */
    重置接收器(&接收器);
    清空错误(&错误);
    助手 = NULL;
    结果码 = 执行提供者请求(提供者, &消息列表, &工具, 1, &流,
                                  &助手, &错误);
    CHECK(结果码 == AGENT_ERR_PROVIDER);
    CHECK(助手 == NULL);
    CHECK(strstr(错误.消息, "overloaded") != NULL);
    读父进程请求(请求管道[0], 请求文本, sizeof(请求文本));

    /* 第 5 轮：流式过程中取消。 */
    重置接收器(&接收器);
    接收器.启用取消 = true;
    清空错误(&错误);
    助手 = NULL;
    结果码 = 执行提供者请求(提供者, &消息列表, &工具, 1, &流,
                                  &助手, &错误);
    CHECK(结果码 == AG_ERR_CANCELLED);
    CHECK(助手 == NULL);
    读父进程请求(请求管道[0], 请求文本, sizeof(请求文本));

    /* 第 6 轮：流在 message_stop 之前结束（回到纯 IO 错误路径）。
     * 部分内容要保留给 Agent 续写；用量里的缓存令牌只能合并进输入令牌
     * 一次，重复合并会让上下文占用虚高。 */
    重置接收器(&接收器);
    清空错误(&错误);
    助手 = NULL;
    结果码 = 执行提供者请求(提供者, &消息列表, &工具, 1, &流,
                                  &助手, &错误);
    CHECK(结果码 == AG_ERR_IO);
    CHECK(strstr(错误.消息, "event stream ended unexpectedly") != NULL);
    CHECK(助手 != NULL);
    CHECK_STR_EQ(助手->内容, "half");
    CHECK(接收器.收到用量);
    if (接收器.用量.输入令牌 != 6) {
        fprintf(stderr, "truncated usage input_tokens=%lld (expect 6)\n",
                (long long)接收器.用量.输入令牌);
    }
    CHECK(接收器.用量.输入令牌 == 6);
    CHECK(接收器.用量.缓存读取令牌 == 3);
    CHECK(接收器.用量.缓存写入令牌 == 2);
    CHECK(接收器.用量.缓存命中率有效);
    CHECK(接收器.用量.缓存命中率 == 50.0);
    读父进程请求(请求管道[0], 请求文本, sizeof(请求文本));
    释放消息(助手);
    free(助手);
    助手 = NULL;

    close(请求管道[0]);
    waitpid(进程, NULL, 0);
    释放缓冲(&接收器.文本);
    释放缓冲(&接收器.推理);
    释放消息列表(&消息列表);
    销毁提供者(提供者);
    释放配置(&配置);
    printf("test_anthropic_mock: ok\n");
    return 0;
}
