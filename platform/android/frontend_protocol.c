/* frontend.android 的帧协议：4 字节大端长度 + JSON、等待 App 回包、
 * 授权/提问请求。所有跨模块的发送/等待都走这里。 */
#include "frontend_internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#define 前端帧上限 (64u * 1024u * 1024u)

static bool 写全部(int 描述符, const void *数据, size_t 长度)
{
    const unsigned char *游标 = (const unsigned char *)数据;
    while (长度 > 0) {
        ssize_t 写入 = send(描述符, 游标, 长度, MSG_NOSIGNAL);
        if (写入 <= 0) {
            if (写入 < 0 && (errno == EINTR || errno == EAGAIN)) {
                continue;
            }
            return false;
        }
        游标 += (size_t)写入;
        长度 -= (size_t)写入;
    }
    return true;
}

static bool 发送文本(const char *文本)
{
    if (!文本) {
        return false;
    }
    size_t 长度 = strlen(文本);
    if (长度 > 前端帧上限) {
        return false;
    }
    unsigned char 头[4] = {
        (unsigned char)((长度 >> 24) & 0xff),
        (unsigned char)((长度 >> 16) & 0xff),
        (unsigned char)((长度 >> 8) & 0xff),
        (unsigned char)(长度 & 0xff),
    };
    pthread_mutex_lock(&前端.写锁);
    int 套接字 = 前端.套接字;
    bool 成功 = 套接字 >= 0 &&
                写全部(套接字, 头, sizeof(头)) &&
                写全部(套接字, 文本, 长度);
    pthread_mutex_unlock(&前端.写锁);
    return 成功;
}

bool 发送文档(yyjson_mut_doc *文档)
{
    if (!文档) {
        return false;
    }
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!文本) {
        return false;
    }
    bool 成功 = 发送文本(文本);
    free(文本);
    return 成功;
}

char *读帧(int 描述符)
{
    unsigned char 头[4];
    size_t 已读 = 0;
    while (已读 < sizeof(头)) {
        ssize_t 数量 = recv(描述符, 头 + 已读, sizeof(头) - 已读, 0);
        if (数量 == 0) {
            return NULL;
        }
        if (数量 < 0) {
            if (errno == EINTR) {
                continue;
            }
            return NULL;
        }
        已读 += (size_t)数量;
    }
    size_t 长度 = ((size_t)头[0] << 24) | ((size_t)头[1] << 16) |
                  ((size_t)头[2] << 8) | (size_t)头[3];
    if (长度 == 0 || 长度 > 前端帧上限) {
        return NULL;
    }
    char *文本 = malloc(长度 + 1);
    if (!文本) {
        return NULL;
    }
    size_t 收到 = 0;
    while (收到 < 长度) {
        ssize_t 数量 = recv(描述符, 文本 + 收到, 长度 - 收到, 0);
        if (数量 <= 0) {
            if (数量 < 0 && errno == EINTR) {
                continue;
            }
            free(文本);
            return NULL;
        }
        收到 += (size_t)数量;
    }
    文本[长度] = '\0';
    return 文本;
}

/* ---------- 等待 App 回包 ---------- */

等待项 *注册等待(uint64_t *标识)
{
    等待项 *项 = calloc(1, sizeof(*项));
    if (!项) {
        return NULL;
    }
    pthread_mutex_lock(&前端.等待锁);
    if (前端.等待关闭) {
        pthread_mutex_unlock(&前端.等待锁);
        free(项);
        return NULL;
    }
    项->标识 = ++前端.下一等待;
    *标识 = 项->标识;
    项->下一个 = 前端.等待列表;
    前端.等待列表 = 项;
    前端.活跃等待++;
    pthread_mutex_unlock(&前端.等待锁);
    return 项;
}

void 注销等待(等待项 *项)
{
    if (!项) {
        return;
    }
    pthread_mutex_lock(&前端.等待锁);
    等待项 **游标 = &前端.等待列表;
    while (*游标 && *游标 != 项) {
        游标 = &(*游标)->下一个;
    }
    if (*游标 == 项) {
        *游标 = 项->下一个;
        if (前端.活跃等待 > 0) {
            前端.活跃等待--;
        }
    }
    pthread_cond_broadcast(&前端.等待条件);
    pthread_mutex_unlock(&前端.等待锁);
    free(项->文本);
    free(项);
}

static void 完成等待(uint64_t 标识, yyjson_val *结果)
{
    等待项 *目标 = NULL;
    pthread_mutex_lock(&前端.等待锁);
    for (等待项 *项 = 前端.等待列表; 项; 项 = 项->下一个) {
        if (项->标识 == 标识) {
            目标 = 项;
            break;
        }
    }
    if (目标) {
        目标->完成 = true;
        目标->成功 = !yyjson_is_null(结果);
        if (yyjson_is_bool(结果)) {
            目标->布尔值 = yyjson_get_bool(结果);
        } else if (yyjson_is_str(结果)) {
            free(目标->文本);
            目标->文本 = 复制文本(yyjson_get_str(结果));
        } else if (yyjson_is_obj(结果) || yyjson_is_arr(结果)) {
            /* 授权/提问回包是 JSON 对象，必须序列化后交给 请求权限 解析；
             * 之前只处理 bool/string，导致 allow=true 被丢弃成拒绝。 */
            size_t 长度 = 0;
            char *文本 = yyjson_val_write(结果, YYJSON_WRITE_NOFLAG,
                                           &长度);
            if (文本) {
                free(目标->文本);
                目标->文本 = 文本;
            }
        }
        pthread_cond_broadcast(&前端.等待条件);
    }
    pthread_mutex_unlock(&前端.等待锁);
}

bool 等待回复(等待项 *项, struct timespec *截止)
{
    if (!项) {
        return false;
    }
    pthread_mutex_lock(&前端.等待锁);
    while (!项->完成 && atomic_load(&前端.运行中)) {
        if (截止) {
            if (pthread_cond_timedwait(&前端.等待条件, &前端.等待锁,
                                        截止) == ETIMEDOUT) {
                break;
            }
        } else {
            pthread_cond_wait(&前端.等待条件, &前端.等待锁);
        }
    }
    bool 完成 = 项->完成;
    pthread_mutex_unlock(&前端.等待锁);
    return 完成;
}

void 取消全部等待(void)
{
    pthread_mutex_lock(&前端.等待锁);
    for (等待项 *项 = 前端.等待列表; 项; 项 = 项->下一个) {
        项->完成 = true;
        项->成功 = false;
    }
    pthread_cond_broadcast(&前端.等待条件);
    pthread_mutex_unlock(&前端.等待锁);
}

bool 请求权限(const char *会话, const ag_tool_spec *工具,
                     const char *参数JSON, char *用户消息, size_t 容量)
{
    if (用户消息 && 容量) {
        用户消息[0] = '\0';
    }
    uint64_t 标识 = 0;
    等待项 *项 = 注册等待(&标识);
    if (!项) {
        return false;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (文档) {
        yyjson_mut_val *根 = yyjson_mut_obj(文档);
        yyjson_mut_doc_set_root(文档, 根);
        yyjson_mut_obj_add_str(文档, 根, "event", "permission");
        yyjson_mut_obj_add_uint(文档, 根, "id", 标识);
        yyjson_mut_obj_add_str(文档, 根, "session", 会话 ? 会话 : "");
        yyjson_mut_obj_add_str(文档, 根, "tool",
                                工具 && 工具->名称 ? 工具->名称 : "tool");
        yyjson_mut_obj_add_str(文档, 根, "args",
                                参数JSON ? 参数JSON : "{}");
        if (!发送文档(文档)) {
            注销等待(项);
            return false;
        }
    } else {
        注销等待(项);
        return false;
    }
    struct timespec 截止;
    clock_gettime(CLOCK_REALTIME, &截止);
    截止.tv_sec += 600;
    bool 完成 = 等待回复(项, &截止);
    bool 允许 = false;
    if (完成 && 项->成功) {
        const char *JSON = 项->文本;
        if (JSON) {
            yyjson_doc *解析 = yyjson_read(JSON, strlen(JSON), 0);
            if (解析) {
                yyjson_val *根 = yyjson_doc_get_root(解析);
                yyjson_val *允许值 = yyjson_obj_get(根, "allow");
                if (yyjson_is_bool(允许值)) {
                    允许 = yyjson_get_bool(允许值);
                }
                yyjson_val *消息值 = yyjson_obj_get(根, "message");
                if (yyjson_is_str(消息值) && 用户消息 && 容量) {
                    复制字符串(用户消息, yyjson_get_str(消息值), 容量);
                }
                yyjson_doc_free(解析);
            }
        }
    }
    注销等待(项);
    return 允许;
}

bool 请求提问(const char *会话, const char *提示, const char *占位,
                     const char *选项JSON, bool 多选, char *输出,
                     size_t 容量, ag_error *错误)
{
    if (输出 && 容量) {
        输出[0] = '\0';
    }
    uint64_t 标识 = 0;
    等待项 *项 = 注册等待(&标识);
    if (!项) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (文档) {
        yyjson_mut_val *根 = yyjson_mut_obj(文档);
        yyjson_mut_doc_set_root(文档, 根);
        yyjson_mut_obj_add_str(文档, 根, "event", "ask_user");
        yyjson_mut_obj_add_uint(文档, 根, "id", 标识);
        yyjson_mut_obj_add_str(文档, 根, "session", 会话 ? 会话 : "");
        yyjson_mut_obj_add_str(文档, 根, "question", 提示 ? 提示 : "");
        yyjson_mut_obj_add_str(文档, 根, "placeholder", 占位 ? 占位 : "");
        yyjson_mut_obj_add_str(文档, 根, "options",
                                选项JSON && *选项JSON ? 选项JSON : "[]");
        yyjson_mut_obj_add_bool(文档, 根, "multiple", 多选);
        if (!发送文档(文档)) {
            注销等待(项);
            设置错误(错误, AG_ERR_IO, "cannot send ask_user request");
            return false;
        }
    } else {
        注销等待(项);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    struct timespec 截止;
    clock_gettime(CLOCK_REALTIME, &截止);
    截止.tv_sec += 1800;
    bool 完成 = 等待回复(项, &截止);
    bool 成功 = 完成 && 项->成功 && 项->文本 && *项->文本;
    if (成功 && 输出 && 容量) {
        复制字符串(输出, 项->文本, 容量);
    }
    注销等待(项);
    if (!成功) {
        设置错误(错误, AG_ERR_CANCELLED, "User cancelled the question.");
        return false;
    }
    return true;
}


void 处理回包(yyjson_val *根)
{
    yyjson_val *标识值 = yyjson_obj_get(根, "reply");
    if (!yyjson_is_uint(标识值) && !yyjson_is_int(标识值)) {
        return;
    }
    uint64_t 标识 = yyjson_get_uint(标识值);
    yyjson_val *结果 = yyjson_obj_get(根, "result");
    完成等待(标识, 结果);
}

