#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

static int 请求序号 = 0;
static const char *模式 = "write";

static int 全部发送(int 文件描述符, const char *数据, size_t 长度)
{
    size_t 偏移 = 0;
    while (偏移 < 长度) {
        ssize_t 数量 = send(文件描述符, 数据 + 偏移, 长度 - 偏移, MSG_NOSIGNAL);
        if (数量 <= 0) {
            return -1;
        }
        偏移 += (size_t)数量;
    }
    return 0;
}

static int 发送块(int 文件描述符, const char *数据, size_t 长度)
{
    char 头[32];
    int 数量 = snprintf(头, sizeof(头), "%zx\r\n", 长度);
    if (全部发送(文件描述符, 头, (size_t)数量) != 0 ||
        全部发送(文件描述符, 数据, 长度) != 0 ||
        全部发送(文件描述符, "\r\n", 2) != 0) {
        return -1;
    }
    return 0;
}

static int 发送事件(int 文件描述符, const char *JSON)
{
    char 数据[8192];
    int 数量 = snprintf(数据, sizeof(数据), "data: %s\n\n", JSON);
    return 发送块(文件描述符, 数据, (size_t)数量);
}

static void 延迟(int 毫秒)
{
    usleep((useconds_t)毫秒 * 1000);
}

static int 读请求(int 文件描述符)
{
    char 缓冲[16384];
    size_t 已用 = 0;
    size_t 头结束 = 0;
    while (已用 < sizeof(缓冲) - 1) {
        ssize_t 数量 = recv(文件描述符, 缓冲 + 已用, sizeof(缓冲) - 1 - 已用, 0);
        if (数量 <= 0) {
            return -1;
        }
        已用 += (size_t)数量;
        缓冲[已用] = '\0';
        const char *标记 = strstr(缓冲, "\r\n\r\n");
        if (标记) {
            头结束 = (size_t)(标记 - 缓冲) + 4;
            break;
        }
    }
    if (!头结束) {
        return -1;
    }
    long long 内容长 = 0;
    char *头 = strdup(缓冲);
    if (头) {
        char *保存 = NULL;
        for (char *行 = strtok_r(头, "\r\n", &保存); 行;
            行 = strtok_r(NULL, "\r\n", &保存)) {
            if (strncasecmp(行, "Content-Length:", 15) == 0) {
                内容长 = strtoll(行 + 15, NULL, 10);
            }
        }
        free(头);
    }
    while ((long long)(已用 - 头结束) < 内容长) {
        ssize_t 数量 = recv(文件描述符, 缓冲, sizeof(缓冲), 0);
        if (数量 <= 0) {
            break;
        }
        已用 += (size_t)数量;
    }
    return 0;
}

static void 处理请求(int 客户端)
{
    if (读请求(客户端) != 0) {
        close(客户端);
        return;
    }
    请求序号++;
    int 轮次 = 请求序号;

    const char *响应头 =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/event-stream\r\n"
        "Cache-Control: no-cache\r\n"
        "Transfer-Encoding: chunked\r\n"
        "Connection: close\r\n\r\n";
    全部发送(客户端, 响应头, strlen(响应头));

    if (轮次 == 1) {
        if (strcmp(模式, "ask") == 0) {
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"content\":\"我需要你确认一下。\"}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_ask\",\"type\":\"function\",\"function\":{\"name\":\"ask_user\",\"arguments\":\"{\\\"question\\\":\\\"请回答 OK\\\",\\\"placeholder\\\":\\\"输入 OK\\\"}\"}}]}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}");
        } else if (strcmp(模式, "slow") == 0) {
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"content\":\"启动慢工具。\"}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_slow\",\"type\":\"function\",\"function\":{\"name\":\"shell_run\",\"arguments\":\"{\\\"command\\\":\\\"sleep 8; printf slow-done\\\"}\"}}]}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}");
        } else if (strcmp(模式, "fail") == 0) {
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"content\":\"读取一个不存在的文件。\"}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_fail\",\"type\":\"function\",\"function\":{\"name\":\"fs_read\",\"arguments\":\"{\\\"path\\\":\\\"missing-file.txt\\\"}\"}}]}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}");
        } else if (strcmp(模式, "shell") == 0) {
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"content\":\"执行 shell 测试。\"}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_shell\",\"type\":\"function\",\"function\":{\"name\":\"shell_run\",\"arguments\":\"{\\\"command\\\":\\\"printf shell-out; printf shell-err >&2\\\"}\"}}]}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}");
        } else {
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"reasoning_content\":\"先在工作区创建一个文件。\"}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"content\":\"我来创建 hello.txt。\"}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_1\",\"type\":\"function\",\"function\":{\"name\":\"fs_write\",\"arguments\":\"{\\\"path\\\":\\\"hello.txt\\\",\"}}]}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"\\\"content\\\":\\\"hello from android agent\\\"}\"}}]}}]}");
            延迟(120);
            发送事件(客户端,
                     "{\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}");
        }
    } else {
        const char *回复 = "完成：已经在工作区写入 hello.txt。";
        if (strcmp(模式, "ask") == 0) {
            回复 = "已收到你的回答。";
        } else if (strcmp(模式, "slow") == 0) {
            回复 = "慢工具已完成。";
        } else if (strcmp(模式, "fail") == 0) {
            回复 = "工具失败结果已经显示。";
        } else if (strcmp(模式, "shell") == 0) {
            回复 = "完成：shell 命令已执行。";
        }
        char 事件[512];
        snprintf(事件, sizeof(事件),
                 "{\"choices\":[{\"index\":0,\"delta\":{\"content\":\"%s\"}}]}",
                 回复);
        发送事件(客户端, 事件);
        延迟(120);
        发送事件(客户端,
                 "{\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}");
    }
    全部发送(客户端, "0\r\n\r\n", 5);
    close(客户端);
}

int main(int 参数数量, char **参数列表)
{
    signal(SIGPIPE, SIG_IGN);
    int 端口 = 参数数量 > 1 ? atoi(参数列表[1]) : 18080;
    模式 = 参数数量 > 2 ? 参数列表[2] : "write";
    int 监听 = socket(AF_INET, SOCK_STREAM, 0);
    if (监听 < 0) {
        perror("socket");
        return 1;
    }
    int 一 = 1;
    setsockopt(监听, SOL_SOCKET, SO_REUSEADDR, &一, sizeof(一));
    struct sockaddr_in 地址;
    memset(&地址, 0, sizeof(地址));
    地址.sin_family = AF_INET;
    地址.sin_addr.s_addr = htonl(INADDR_ANY);
    地址.sin_port = htons((uint16_t)端口);
    if (bind(监听, (struct sockaddr *)&地址, sizeof(地址)) != 0 ||
        listen(监听, 8) != 0) {
        perror("bind/listen");
        close(监听);
        return 1;
    }
    printf("mock OpenAI server listening on 0.0.0.0:%d\n", 端口);
    fflush(stdout);
    for (;;) {
        int 客户端 = accept(监听, NULL, NULL);
        if (客户端 < 0) {
            if (errno == EINTR) continue;
            break;
        }
        处理请求(客户端);
    }
    close(监听);
    return 0;
}
