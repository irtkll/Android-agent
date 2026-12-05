#include "agent/config.h"
#include "agent/provider.h"
#include "插件宿主/util.h"
#include "test_common.h"

ag_provider *创建OpenAI提供者(const ag_config *配置, ag_error *错误);

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct sink_state {
    ag_buf 文本;
    ag_buf 推理;
    int 工具开始数;
    int 参数片段数;
    char 工具名称[64];
    char 工具标识[64];
    ag_usage 用量;
    bool 收到用量;
} sink_state;

static void 文本回调(void *用户, const char *文本)
{
    缓冲追加字符串(&((sink_state *)用户)->文本, 文本);
}

static void 推理回调(void *用户, const char *文本)
{
    缓冲追加字符串(&((sink_state *)用户)->推理, 文本);
}

static void 工具开始回调(void *用户, size_t 序号, const char *标识, const char *名称)
{
    (void)序号;
    sink_state *字符串 = (sink_state *)用户;
    字符串->工具开始数++;
    snprintf(字符串->工具标识, sizeof(字符串->工具标识), "%s", 标识 ? 标识 : "");
    snprintf(字符串->工具名称, sizeof(字符串->工具名称), "%s", 名称 ? 名称 : "");
}

static void 工具参数回调(void *用户, size_t 序号, const char *片段)
{
    (void)序号;
    (void)片段;
    ((sink_state *)用户)->参数片段数++;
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
    if (文件描述符 < 0) return -1;
    int 启用 = 1;
    setsockopt(文件描述符, SOL_SOCKET, SO_REUSEADDR, &启用, sizeof(启用));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(文件描述符, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(文件描述符, 1) != 0) {
        close(文件描述符);
        return -1;
    }
    socklen_t 长度 = sizeof(addr);
    if (getsockname(文件描述符, (struct sockaddr *)&addr, &长度) != 0) {
        close(文件描述符);
        return -1;
    }
    *端口输出 = ntohs(addr.sin_port);
    return 文件描述符;
}

static const char *SSE响应体 =
    "data: {\"choices\":[{\"index\":0,\"delta\":{\"reasoning_content\":\"think \"}}]}\n\n"
    "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Hel\"}}]}\n\n"
    "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"lo\"}}]}\n\n"
    "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_1\",\"type\":\"function\",\"function\":{\"name\":\"fs_read\",\"arguments\":\"{\\\"path\\\":\"}}]}}]}\n\n"
    "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"\\\"a\\\"}\"}}]}}]}\n\n"
    "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n"
    "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":20,"
    "\"completion_tokens\":8,\"prompt_tokens_details\":{\"cached_tokens\":5}}}\n\n"
    "data: [DONE]\n\n";

static void 写全部(int 文件描述符, const void *数据, size_t 长度)
{
    const char *字节 = (const char *)数据;
    size_t 已写 = 0;
    while (已写 < 长度) {
        ssize_t 数量 = write(文件描述符, 字节 + 已写, 长度 - 已写);
        if (数量 <= 0) _exit(1);
        已写 += (size_t)数量;
    }
}

static ssize_t 读管道请求(int 文件描述符, char *输出, size_t 容量)
{
    uint32_t 长度 = 0;
    size_t 已读 = 0;
    while (已读 < sizeof(长度)) {
        ssize_t 数量 = read(文件描述符, (char *)&长度 + 已读,
                            sizeof(长度) - 已读);
        if (数量 <= 0) return -1;
        已读 += (size_t)数量;
    }
    if (长度 + 1 > 容量) return -1;
    已读 = 0;
    while (已读 < 长度) {
        ssize_t 数量 = read(文件描述符, 输出 + 已读, 长度 - 已读);
        if (数量 <= 0) return -1;
        已读 += (size_t)数量;
    }
    输出[长度] = '\0';
    return (ssize_t)长度;
}

static void 子进程服务(int 监听器, int 请求描述符)
{
    for (int 轮次 = 0; 轮次 < 2; 轮次++) {
    int 客户端 = accept(监听器, NULL, NULL);
    if (客户端 < 0) _exit(1);

    ag_buf 请求缓冲;
    初始化缓冲(&请求缓冲);
    char 缓冲[8192];
    size_t 头结束 = 0;
    for (;;) {
        ssize_t 数量 = read(客户端, 缓冲, sizeof(缓冲));
        if (数量 <= 0) break;
        缓冲追加(&请求缓冲, 缓冲, (size_t)数量);
        const char *结束 = 查找内存(请求缓冲.数据, 请求缓冲.长度, "\r\n\r\n", 4);
        if (结束) {
            头结束 = (size_t)(结束 - 请求缓冲.数据) + 4;
            break;
        }
    }
    long long 内容长度 = 0;
    if (头结束) {
        char *头列表 = 复制文本长度(请求缓冲.数据, 头结束);
        char *保存指针 = NULL;
        for (char *行 = strtok_r(头列表, "\r\n", &保存指针); 行;
             行 = strtok_r(NULL, "\r\n", &保存指针)) {
            if (strncasecmp(行, "Content-Length:", 15) == 0) {
                内容长度 = strtoll(行 + 15, NULL, 10);
            }
        }
        free(头列表);
        while ((long long)(请求缓冲.长度 - 头结束) < 内容长度) {
            ssize_t 数量 = read(客户端, 缓冲, sizeof(缓冲));
            if (数量 <= 0) break;
            缓冲追加(&请求缓冲, 缓冲, (size_t)数量);
        }
    }
    if (请求描述符 >= 0) {
        uint32_t 长度 = (uint32_t)请求缓冲.长度;
        写全部(请求描述符, &长度, sizeof(长度));
        写全部(请求描述符, 请求缓冲.数据, 请求缓冲.长度);
    }
    释放缓冲(&请求缓冲);

    char 头缓冲[256];
    int 头长度 = snprintf(头缓冲, sizeof(头缓冲),
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: text/event-stream\r\n"
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n\r\n",
                        strlen(SSE响应体));
    send(客户端, 头缓冲, (size_t)头长度, MSG_NOSIGNAL);
    size_t 偏移 = 0;
    while (偏移 < strlen(SSE响应体)) {
        ssize_t 数量 = send(客户端, SSE响应体 + 偏移, strlen(SSE响应体) - 偏移,
                         MSG_NOSIGNAL);
        if (数量 <= 0) break;
        偏移 += (size_t)数量;
        usleep(500);
    }
    close(客户端);
    }
    close(请求描述符);
    _exit(0);
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    char *工作区 = 创建测试临时目录();
    CHECK(工作区);

    int 端口 = 0;
    int 监听器 = 创建监听器(&端口);
    CHECK(监听器 >= 0);
    int 请求管道[2];
    CHECK(pipe(请求管道) == 0);
    pid_t 进程 = fork();
    CHECK(进程 >= 0);
    if (进程 == 0) {
        close(请求管道[0]);
        子进程服务(监听器, 请求管道[1]);
        _exit(1);
    }
    close(请求管道[1]);

    ag_config 配置;
    初始化配置(&配置);
    配置默认值(&配置);
    char 基准[128];
    snprintf(基准, sizeof(基准), "http://127.0.0.1:%d", 端口);
    free(配置.基础地址);
    配置.基础地址 = 复制文本(基准);
    free(配置.接口密钥);
    配置.接口密钥 = 复制文本("secret");
    free(配置.模型);
    配置.模型 = 复制文本("test-model");
    配置.最大令牌 = 128;
    配置.温度 = 0.5;

    ag_error 错误;
    清空错误(&错误);
    ag_provider *提供者 = 创建OpenAI提供者(&配置, &错误);
    CHECK(提供者);

    ag_message_list 消息列表;
    初始化消息列表(&消息列表);
    CHECK(消息列表追加(&消息列表, AG_ROLE_SYSTEM, "sys"));
    ag_message *用户消息 = 消息列表追加(&消息列表, AG_ROLE_USER, "hi");
    CHECK(用户消息);
    char 音频路径[1024];
    snprintf(音频路径, sizeof(音频路径), "%s/sense-auto.wav", 工作区);
    FILE *音频文件 = fopen(音频路径, "wb");
    CHECK(音频文件 != NULL);
    if (音频文件) {
        static const unsigned char WAV样本[] = {
            'R', 'I', 'F', 'F', 36, 0, 0, 0, 'W', 'A', 'V', 'E',
            'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
            0x80, 0x3e, 0, 0, 0, 0x7d, 0, 0, 2, 0, 16, 0,
            'd', 'a', 't', 'a', 0, 0, 0, 0,
        };
        CHECK(fwrite(WAV样本, 1, sizeof(WAV样本), 音频文件) ==
              sizeof(WAV样本));
        fclose(音频文件);
    }
    CHECK(消息添加附件(用户消息, 音频路径, "audio/wav") != NULL);

    const ag_tool_spec 工具 = {
        .名称 = "fs_read",
        .描述 = "read",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},"
            "\"required\":[\"path\"]}",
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
    };
    ag_message *助手 = NULL;
    int 结果码 = 执行提供者请求(提供者, &消息列表, &工具, 1, &流,
                                  &助手, &错误);
    if (结果码 != AG_OK) {
        fprintf(stderr, "provider: %s\n", 错误.消息);
        return 1;
    }
    CHECK(助手);
    CHECK_STR_EQ(助手->内容, "Hello");
    CHECK_STR_EQ(助手->推理, "think ");
    CHECK(助手->工具调用数量 == 1);
    /* finish_reason=tool_calls 不是自然收尾；UI 必须保留“继续生成”。 */
    CHECK(!助手->模型结束);
    CHECK_STR_EQ(助手->工具调用[0].标识, "call_1");
    CHECK_STR_EQ(助手->工具调用[0].名称, "fs_read");
    CHECK_STR_EQ(助手->工具调用[0].参数, "{\"path\":\"a\"}");
    CHECK_STR_EQ(接收器.文本.数据, "Hello");
    CHECK_STR_EQ(接收器.推理.数据, "think ");
    CHECK(接收器.工具开始数 == 1);
    CHECK(接收器.参数片段数 == 2);
    CHECK_STR_EQ(接收器.工具名称, "fs_read");
    CHECK_STR_EQ(接收器.工具标识, "call_1");
    CHECK(接收器.收到用量);
    CHECK(接收器.用量.输入令牌 == 20);
    CHECK(接收器.用量.输出令牌 == 8);
    CHECK(接收器.用量.缓存读取令牌 == 5);
    CHECK(接收器.用量.缓存命中率有效);
    CHECK(接收器.用量.缓存命中率 > 24.9 &&
          接收器.用量.缓存命中率 < 25.1);

    char 请求文本[8192];
    ssize_t 请求长度 = 读管道请求(请求管道[0], 请求文本,
                                          sizeof(请求文本));
    CHECK(请求长度 > 0);
    CHECK(strstr(请求文本, "Authorization: Bearer secret") != NULL);
    CHECK(strstr(请求文本, "\"model\":\"test-model\"") != NULL);
    CHECK(strstr(请求文本, "\"stream\":true") != NULL);
    CHECK(strstr(请求文本, "\"name\":\"fs_read\"") != NULL);
    CHECK(strstr(请求文本, "\"max_tokens\":128") != NULL);
    CHECK(strstr(请求文本, "\"temperature\":0.5") != NULL);
    CHECK(strstr(请求文本, "\"type\":\"input_audio\"") != NULL);
    CHECK(strstr(请求文本, "\"format\":\"wav\"") != NULL);
    CHECK(strstr(请求文本, "\"input_audio\"") != NULL);

    ag_config *在线配置 = 复制配置(&配置);
    CHECK(在线配置);
    free(在线配置->模型);
    在线配置->模型 = 复制文本("live-model");
    free(在线配置->接口密钥);
    在线配置->接口密钥 = 复制文本("live-key");
    设置提供者配置(提供者, 在线配置);

    /* 断点续传：只把已生成的 assistant 正文送回模型；turn_state 里的
     * Provider 错误是给用户看的，绝不能出现在请求 JSON 里。 */
    ag_message *续写消息 = 消息列表追加(&消息列表, AG_ROLE_ASSISTANT,
                                       "Partial. ");
    CHECK(续写消息);
    if (续写消息) {
        续写消息->回合错误 = 复制文本(
            "HTTP 402: {\"error\":{\"message\":\"Insufficient Balance\"}}");
        续写消息->有回合状态 = true;
        续写消息->可继续 = true;
    }

    ag_message *助手二 = NULL;
    结果码 = 执行提供者请求(提供者, &消息列表, &工具, 1, &流,
                            &助手二, &错误);
    CHECK(结果码 == AG_OK);
    CHECK(助手二);
    char 请求文本二[8192];
    ssize_t 请求长度二 = 读管道请求(请求管道[0], 请求文本二,
                                            sizeof(请求文本二));
    CHECK(请求长度二 > 0);
    CHECK(strstr(请求文本二, "Authorization: Bearer live-key") != NULL);
    CHECK(strstr(请求文本二, "\"model\":\"live-model\"") != NULL);
    CHECK(strstr(请求文本二, "Partial. ") != NULL);
    CHECK(strstr(请求文本二, "HTTP 402") == NULL);
    CHECK(strstr(请求文本二, "Insufficient Balance") == NULL);
    CHECK(strstr(请求文本二, "余额不足") == NULL);

    close(请求管道[0]);
    close(监听器);
    waitpid(进程, NULL, 0);
    释放消息(助手);
    free(助手);
    释放消息(助手二);
    free(助手二);
    释放缓冲(&接收器.文本);
    释放缓冲(&接收器.推理);
    释放消息列表(&消息列表);
    销毁提供者(提供者);
    释放配置(在线配置);
    free(在线配置);
    释放配置(&配置);
    递归删除测试目录(工作区);
    free(工作区);
    printf("test_openai: ok\n");
    return 0;
}
