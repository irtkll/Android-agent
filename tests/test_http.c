#include "agent/http.h"
#include "插件宿主/util.h"
#include "test_common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

typedef enum 服务模式 {
    MODE_CHUNKED = 0,
    MODE_LENGTH,
    MODE_ERROR,
} 服务模式;

typedef struct body_sink {
    int 状态;
    ag_buf 正文;
} body_sink;

static void 状态回调(void *用户, int 状态)
{
    body_sink *接收器 = (body_sink *)用户;
    接收器->状态 = 状态;
}

static bool 正文回调(void *用户, const char *数据, size_t 长度)
{
    body_sink *接收器 = (body_sink *)用户;
    return 缓冲追加(&接收器->正文, 数据, 长度);
}

static int 创建监听器(int *端口输出)
{
    int 文件描述符 = socket(AF_INET, SOCK_STREAM, 0);
    if (文件描述符 < 0) {
        return -1;
    }
    int 启用 = 1;
    setsockopt(文件描述符, SOL_SOCKET, SO_REUSEADDR, &启用, sizeof(启用));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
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

static void 写入字节(int 文件描述符, const char *数据, size_t 长度, bool 慢速)
{
    for (size_t 索引 = 0; 索引 < 长度; 索引++) {
        ssize_t 数量 = send(文件描述符, 数据 + 索引, 1, MSG_NOSIGNAL);
        if (数量 <= 0) {
            return;
        }
        if (慢速) {
            usleep(500);
        }
    }
}

static void 子进程服务(int 监听器, 服务模式 模式)
{
    int 客户端 = accept(监听器, NULL, NULL);
    if (客户端 < 0) {
        _exit(1);
    }
    char 缓冲[4096];
    size_t 已用长度 = 0;
    while (已用长度 < sizeof(缓冲)) {
        ssize_t 数量 = read(客户端, 缓冲 + 已用长度, sizeof(缓冲) - 已用长度);
        if (数量 <= 0) {
            break;
        }
        已用长度 += (size_t)数量;
        缓冲[已用长度 < sizeof(缓冲) ? 已用长度 : sizeof(缓冲) - 1] = '\0';
        if (strstr(缓冲, "\r\n\r\n")) {
            break;
        }
    }

    if (模式 == MODE_CHUNKED) {
        const char *响应 =
            "HTTP/1.1 200 OK\r\n"
            "Transfer-Encoding: chunked\r\n"
            "Content-Type: text/plain\r\n"
            "\r\n"
            "5\r\nhello\r\n"
            "6\r\n world\r\n"
            "0\r\n\r\n";
        写入字节(客户端, 响应, strlen(响应), true);
    } else if (模式 == MODE_LENGTH) {
        const char *响应 =
            "HTTP/1.1 200 OK\r\n"
            "Content-Length: 11\r\n"
            "Content-Type: text/plain\r\n"
            "\r\n"
            "hello world";
        写入字节(客户端, 响应, strlen(响应), false);
    } else {
        const char *响应 =
            "HTTP/1.1 500 Internal Server Error\r\n"
            "Content-Length: 4\r\n"
            "\r\n"
            "nope";
        写入字节(客户端, 响应, strlen(响应), false);
    }
    close(客户端);
    _exit(0);
}

static int 运行单项测试(服务模式 模式, int 预期状态, const char *预期正文)
{
    int 端口 = 0;
    int 监听器 = 创建监听器(&端口);
    CHECK(监听器 >= 0);
    pid_t 进程 = fork();
    CHECK(进程 >= 0);
    if (进程 == 0) {
        子进程服务(监听器, 模式);
        _exit(1);
    }

    char 地址[128];
    snprintf(地址, sizeof(地址), "http://127.0.0.1:%d/test", 端口);
    body_sink 接收器;
    memset(&接收器, 0, sizeof(接收器));
    初始化缓冲(&接收器.正文);
    ag_http_sink HTTP接收器 = {
        .用户 = &接收器,
        .状态回调 = 状态回调,
        .正文回调 = 正文回调,
        .取消检查 = NULL,
    };
    ag_http_request 请求 = {
        .方法 = "GET",
        .地址 = 地址,
    };
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 执行HTTP请求(&请求, &HTTP接收器, NULL, &错误);
    close(监听器);
    int 状态 = 0;
    waitpid(进程, &状态, 0);
    if (结果码 != AG_OK) {
        fprintf(stderr, "http failed: %s\n", 错误.消息);
        释放缓冲(&接收器.正文);
        return 1;
    }
    if (接收器.状态 != 预期状态) {
        fprintf(stderr, "status %d != %d\n", 接收器.状态, 预期状态);
        释放缓冲(&接收器.正文);
        return 1;
    }
    if (!接收器.正文.数据 || strcmp(接收器.正文.数据, 预期正文) != 0) {
        fprintf(stderr, "body '%s' != '%s'\n",
                接收器.正文.数据 ? 接收器.正文.数据 : "(null)", 预期正文);
        释放缓冲(&接收器.正文);
        return 1;
    }
    释放缓冲(&接收器.正文);
    return 0;
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    if (运行单项测试(MODE_CHUNKED, 200, "hello world")) return 1;
    if (运行单项测试(MODE_LENGTH, 200, "hello world")) return 1;
    if (运行单项测试(MODE_ERROR, 500, "nope")) return 1;
    printf("test_http: ok\n");
    return 0;
}
