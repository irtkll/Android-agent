#define _GNU_SOURCE 1
/* Android 前端插件：宿主子进程内的 IPC 端。
 *
 * App 进程只负责 Java UI 和长度前缀 JSON 帧；本插件在通用宿主进程里把
 * run_turn/会话/插件/配置等请求翻译成 agent.domain、agent.config、
 * session.runtime、workspace、jobs 等插件接口调用，并把 Agent 事件、
 * 授权和提问请求写回 App。 */
#include "agent/agent.h"
#include "agent/config.h"
#include "agent/command.h"
#include "agent/domain.h"
#include "agent/host_api.h"
#include "agent/kernel.h"
#include "agent/message.h"
#include "agent/reasoning.h"
#include "agent/session.h"
#include "插件宿主/trace.h"
#include "插件宿主/util.h"
#include "agent/device_control.h"
#include "agent/background_control.h"
#include "agent/checkpoint.h"
#include "agent/jobs.h"
#include "agent/session_runtime.h"
#include "agent/user_input.h"
#include "agent/workspace.h"
#include "frontend_ui_catalog.h"
#include "frontend_internal.h"
#include "yyjson.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifndef AGENT_FRONTEND_ID
#define AGENT_FRONTEND_ID "frontend.android"
#endif
#ifndef AGENT_FRONTEND_SYMBOL
#define AGENT_FRONTEND_SYMBOL ag_plugin_frontend_android
#endif
#ifndef AGENT_FRONTEND_NAME
#define AGENT_FRONTEND_NAME "Android frontend"
#endif

struct 请求节点 {
    char *文本;
    struct 请求节点 *下一个;
};





前端状态 前端;

const char *取字符串(yyjson_val *参数, const char *键);

/* ---------- 帧 ---------- */

/* ---------- 无障碍设备控制 ---------- */

/* ---------- 运行时门 ---------- */

/* 返回 1=读取成功，0=文件不存在，-1=文件存在但解析失败。调用方必须区分
 * 0 和 -1：解析失败时绝不能用默认配置覆盖用户的密钥。 */
/* ---------- 历史 JSON ---------- */

/* ---------- 插件管理与 UI 组件目录 ---------- */

void 处理初始化(uint64_t 标识, yyjson_val *参数)
{
    const char *目录 = 取字符串(参数, "directory");
    const char *工作区 = 取字符串(参数, "workspace");
    if (!目录 || !*目录) {
        回复错误(标识, "missing directory");
        return;
    }
    snprintf(前端.配置路径, sizeof(前端.配置路径), "%s/config.json", 目录);
    if (工作区 && *工作区) {
        snprintf(前端.工作区, sizeof(前端.工作区), "%s", 工作区);
    } else {
        snprintf(前端.工作区, sizeof(前端.工作区), "%s/workspace", 目录);
    }
    ag_error 错误;
    清空错误(&错误);
    if (!创建目录(前端.工作区, &错误)) {
        回复错误(标识, 错误.消息[0] ? 错误.消息
                                      : "cannot create workspace");
        return;
    }
    加载运行配置();
    if (设置代理配置(前端.上下文, &前端.配置, &错误) != AG_OK) {
        回复错误(标识, 错误.消息[0] ? 错误.消息 : "cannot apply config");
        return;
    }
    ag_runtime_callbacks 回调 = {
        .用户 = &前端,
        .事件 = 运行时事件回调,
        .授权 = 运行时授权回调,
        .完成 = 运行时完成回调,
    };
    if (!运行时设置回调(&回调, &错误)) {
        回复错误(标识, 错误.消息[0] ? 错误.消息 : "cannot set callbacks");
        return;
    }
    if (!确保活动会话()) {
        回复错误(标识, "cannot start session");
        return;
    }
    加载工作区动态插件();
    前端.已初始化 = true;
    回复布尔(标识, true);
}

void 处理发送(uint64_t 标识, yyjson_val *参数)
{
    if (!确保活动会话()) {
        fprintf(stderr, "send: no active session\n");
        回复布尔(标识, false);
        return;
    }
    if (atomic_load(&前端.配置待重载) && !运行时任意运行中()) {
        ag_config 新配置;
        int 配置结果 = 读取运行配置(&新配置);
        ag_error 错误;
        清空错误(&错误);
        if (配置结果 != 1) {
            /* 解析失败时 读取配置文件 已填入默认值（空 key）；绝不能
             * 把它当成功配置应用，否则下一次设置保存会永久清空密钥。 */
            fprintf(stderr, "reload config failed: %s; keeping current\n",
                    前端.配置路径);
            释放配置(&新配置);
        } else if (运行时重建空闲(&错误) == AG_OK &&
                   设置代理配置(前端.上下文, &新配置, &错误) == AG_OK) {
            释放配置(&前端.配置);
            前端.配置 = 新配置;
            atomic_store(&前端.配置待重载, false);
            确保活动会话();
        } else {
            释放配置(&新配置);
        }
    }
    bool 已有回合 = 会话运行中(前端.活动会话);
    const char *文本 = 取字符串(参数, "text");
    if (!文本) {
        fprintf(stderr, "send: empty text\n");
        回复布尔(标识, false);
        return;
    }
    ag_attachment *附件 = NULL;
    size_t 附件数量 = 0;
    yyjson_val *附件数组 = yyjson_obj_get(参数, "attachments");
    if (yyjson_is_arr(附件数组)) {
        size_t 数量 = yyjson_arr_size(附件数组);
        if (数量 > 4) {
            数量 = 4;
        }
        if (数量 > 0) {
            附件 = calloc(数量, sizeof(*附件));
            for (size_t 索引 = 0; 附件 && 索引 < 数量; 索引++) {
                yyjson_val *项 = yyjson_arr_get(附件数组, 索引);
                const char *路径 = 取字符串(项, "path");
                const char *MIME = 取字符串(项, "mime");
                if (!路径 || !*路径) {
                    continue;
                }
                附件[附件数量].路径 = 复制文本(路径);
                附件[附件数量].MIME = 复制文本(
                    MIME && *MIME ? MIME : "application/octet-stream");
                if (附件[附件数量].路径 && 附件[附件数量].MIME) {
                    附件数量++;
                } else {
                    free(附件[附件数量].路径);
                    free(附件[附件数量].MIME);
                }
            }
        }
    }
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 运行时启动回合(文本, 附件, 附件数量, &错误);
    if (结果码 != AG_OK) {
        fprintf(stderr, "send: start turn failed %d: %s\n", 结果码,
                错误.消息[0] ? 错误.消息 : "none");
    } else {
        fprintf(stderr, "send: %s %s\n",
                已有回合 ? "steered" : "turn started", 前端.活动会话);
    }
    for (size_t 索引 = 0; 索引 < 附件数量; 索引++) {
        free(附件[索引].路径);
        free(附件[索引].MIME);
    }
    free(附件);
    回复布尔(标识, 结果码 == AG_OK);
}

static void *读线程入口(void *用户)
{
    int 描述符 = (int)(intptr_t)用户;
    while (atomic_load(&前端.运行中) && 描述符 >= 0) {
        char *文本 = 读帧(描述符);
        if (!文本) {
            break;
        }
        yyjson_doc *文档 = yyjson_read(文本, strlen(文本), 0);
        free(文本);
        if (!文档) {
            continue;
        }
        yyjson_val *根 = yyjson_doc_get_root(文档);
        if (yyjson_is_obj(根) && yyjson_obj_get(根, "reply")) {
            处理回包(根);
            yyjson_doc_free(文档);
            continue;
        }
        yyjson_val *标识值 = yyjson_obj_get(根, "id");
        if (!yyjson_is_obj(根) ||
            (!yyjson_is_uint(标识值) && !yyjson_is_int(标识值))) {
            yyjson_doc_free(文档);
            continue;
        }
        /* 请求交给工作线程；读线程保持空闲，授权/签名等待期间仍能收到回包。 */
        size_t 长度 = 0;
        char *请求文本 = yyjson_write(文档, YYJSON_WRITE_NOFLAG, &长度);
        yyjson_doc_free(文档);
        if (!请求文本) {
            continue;
        }
        pthread_mutex_lock(&前端.队列锁);
        请求节点 *节点 = calloc(1, sizeof(*节点));
        if (节点) {
            节点->文本 = 请求文本;
            if (前端.请求队列尾) {
                前端.请求队列尾->下一个 = 节点;
            } else {
                前端.请求队列头 = 节点;
            }
            前端.请求队列尾 = 节点;
            前端.请求数量++;
            pthread_cond_signal(&前端.队列条件);
        } else {
            free(请求文本);
        }
        pthread_mutex_unlock(&前端.队列锁);
    }
    pthread_mutex_lock(&前端.写锁);
    if (前端.套接字 == 描述符) {
        shutdown(前端.套接字, SHUT_RDWR);
        close(前端.套接字);
        前端.套接字 = -1;
    }
    pthread_mutex_unlock(&前端.写锁);
    取消全部等待();
    if (前端.服务模式) {
        /* root 宿主：App UI 被杀了也继续活着，接受线程等下一次 attach。 */
        return NULL;
    }
    pthread_mutex_lock(&前端.队列锁);
    pthread_cond_broadcast(&前端.队列条件);
    pthread_mutex_unlock(&前端.队列锁);
    /* 这个进程是 App 的专用宿主；IPC 对端消失（App 退出/崩溃）后
     * 必须退出，不能留下无人驱动的插件宿主。 */
    _exit(0);
}

static void 设置发送超时(int 描述符)
{
    struct timeval 超时 = {.tv_sec = 5, .tv_usec = 0};
    (void)setsockopt(描述符, SOL_SOCKET, SO_SNDTIMEO, &超时,
                     sizeof(超时));
}

static bool 客户端允许(int 描述符)
{
    if (前端.允许UID == 0) {
        return true;
    }
    struct ucred 凭据;
    socklen_t 长度 = sizeof(凭据);
    if (getsockopt(描述符, SOL_SOCKET, SO_PEERCRED, &凭据, &长度) != 0) {
        return false;
    }
    return 凭据.uid == 前端.允许UID;
}

static void *接受线程入口(void *用户)
{
    (void)用户;
    while (atomic_load(&前端.运行中)) {
        int 客户端 = accept4(前端.监听, NULL, NULL, SOCK_CLOEXEC);
        if (客户端 < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        设置发送超时(客户端);
        if (!客户端允许(客户端)) {
            close(客户端);
            continue;
        }
        pthread_mutex_lock(&前端.写锁);
        if (前端.套接字 >= 0) {
            shutdown(前端.套接字, SHUT_RDWR);
            close(前端.套接字);
            前端.套接字 = -1;
        }
        pthread_mutex_unlock(&前端.写锁);
        if (前端.读线程) {
            pthread_join(前端.读线程, NULL);
            前端.读线程 = 0;
        }
        pthread_mutex_lock(&前端.写锁);
        前端.套接字 = 客户端;
        pthread_mutex_unlock(&前端.写锁);
        if (pthread_create(&前端.读线程, NULL, 读线程入口,
                           (void *)(intptr_t)客户端) != 0) {
            pthread_mutex_lock(&前端.写锁);
            if (前端.套接字 == 客户端) {
                shutdown(客户端, SHUT_RDWR);
                close(客户端);
                前端.套接字 = -1;
            }
            pthread_mutex_unlock(&前端.写锁);
            前端.读线程 = 0;
        }
    }
    return NULL;
}

static void *工作线程入口(void *用户)
{
    (void)用户;
    for (;;) {
        pthread_mutex_lock(&前端.队列锁);
        while (!前端.请求队列头 && atomic_load(&前端.运行中)) {
            pthread_cond_wait(&前端.队列条件, &前端.队列锁);
        }
        if (!前端.请求队列头) {
            pthread_mutex_unlock(&前端.队列锁);
            break;
        }
        请求节点 *节点 = 前端.请求队列头;
        前端.请求队列头 = 节点->下一个;
        if (!前端.请求队列头) {
            前端.请求队列尾 = NULL;
        }
        前端.请求数量--;
        pthread_mutex_unlock(&前端.队列锁);
        if (!节点) {
            continue;
        }
        yyjson_doc *文档 = yyjson_read(节点->文本, strlen(节点->文本), 0);
        free(节点->文本);
        free(节点);
        if (!文档) {
            continue;
        }
        yyjson_val *根 = yyjson_doc_get_root(文档);
        uint64_t 标识 = yyjson_get_uint(yyjson_obj_get(根, "id"));
        const char *方法 = 取字符串(根, "method");
        if (方法 && strcmp(方法, "device_tool") == 0) {
            size_t 长度 = 0;
            char *请求文本 = yyjson_write(
                文档, YYJSON_WRITE_NOFLAG, &长度);
            yyjson_doc_free(文档);
            if (请求文本) {
                pthread_t 线程;
                if (pthread_create(&线程, NULL, 设备工具线程,
                                   请求文本) == 0) {
                    pthread_detach(线程);
                } else {
                    free(请求文本);
                    回复错误(标识, "cannot start device worker");
                }
            }
            continue;
        }
        yyjson_val *参数 = yyjson_obj_get(根, "params");
        处理方法(标识, 方法, 参数);
        yyjson_doc_free(文档);
    }
    return NULL;
}

/* ---------- 插件生命周期 ---------- */

static void 前端清理(void *用户)
{
    前端状态 *状态 = (前端状态 *)用户;
    if (!状态) {
        return;
    }
    atomic_store(&状态->运行中, false);
    if (状态->监听 >= 0) {
        shutdown(状态->监听, SHUT_RDWR);
        close(状态->监听);
        状态->监听 = -1;
    }
    if (状态->锁 >= 0) {
        close(状态->锁);
        状态->锁 = -1;
    }
    pthread_mutex_lock(&状态->写锁);
    int 套接字 = 状态->套接字;
    状态->套接字 = -1;
    pthread_mutex_unlock(&状态->写锁);
    if (套接字 >= 0) {
        shutdown(套接字, SHUT_RDWR);
        close(套接字);
    }
    pthread_mutex_lock(&状态->队列锁);
    pthread_cond_broadcast(&状态->队列条件);
    pthread_mutex_unlock(&状态->队列锁);
    pthread_mutex_lock(&状态->等待锁);
    pthread_cond_broadcast(&状态->等待条件);
    pthread_mutex_unlock(&状态->等待锁);
    if (状态->接受线程) {
        pthread_join(状态->接受线程, NULL);
    }
    if (状态->读线程) {
        pthread_join(状态->读线程, NULL);
    }
    if (状态->工作线程) {
        pthread_join(状态->工作线程, NULL);
    }
    pthread_mutex_lock(&状态->等待锁);
    状态->等待关闭 = true;
    for (等待项 *项 = 状态->等待列表; 项; 项 = 项->下一个) {
        项->完成 = true;
        项->成功 = false;
    }
    pthread_cond_broadcast(&状态->等待条件);
    struct timespec 截止;
    clock_gettime(CLOCK_REALTIME, &截止);
    截止.tv_sec += 10;
    while (状态->活跃等待 > 0) {
        if (pthread_cond_timedwait(&状态->等待条件, &状态->等待锁,
                                      &截止) == ETIMEDOUT) {
            break;
        }
    }
    bool 等待清空 = 状态->活跃等待 == 0;
    等待项 *残余 = 状态->等待列表;
    状态->等待列表 = NULL;
    pthread_mutex_unlock(&状态->等待锁);
    if (等待清空) {
        while (残余) {
            等待项 *下一个 = 残余->下一个;
            free(残余->文本);
            free(残余);
            残余 = 下一个;
        }
    }
    /* 设备工具线程在独立 detached 线程里跑 ADB；释放域/配置前必须等它
     * 退出，否则它会用已释放的上下文。 */
    pthread_mutex_lock(&状态->设备工具锁);
    状态->设备工具关闭 = true;
    pthread_cond_broadcast(&状态->设备工具条件);
    struct timespec 设备截止;
    clock_gettime(CLOCK_REALTIME, &设备截止);
    设备截止.tv_sec += 10;
    while (状态->设备工具活跃 > 0) {
        if (pthread_cond_timedwait(&状态->设备工具条件, &状态->设备工具锁,
                                   &设备截止) == ETIMEDOUT) {
            break;
        }
    }
    bool 设备清空 = 状态->设备工具活跃 == 0;
    pthread_mutex_unlock(&状态->设备工具锁);
    if (!设备清空) {
        /* 线程仍在使用域/配置；宁可在进程退出前泄漏也不能 UAF。 */
        return;
    }
    if (状态->域) {
        释放代理域(状态->域);
        状态->域 = NULL;
    }
    释放配置(&状态->配置);
    pthread_mutex_destroy(&状态->写锁);
    pthread_mutex_destroy(&状态->队列锁);
    pthread_cond_destroy(&状态->队列条件);
    pthread_mutex_destroy(&状态->设备工具锁);
    pthread_cond_destroy(&状态->设备工具条件);
    if (等待清空) {
        pthread_mutex_destroy(&状态->等待锁);
        pthread_cond_destroy(&状态->等待条件);
    }
    状态->上下文 = 0;
}

static int 前端应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    if (!上下文) {
        设置错误(错误, AG_ERR_INVALID, "missing frontend context");
        return AG_ERR_INVALID;
    }
    memset(&前端, 0, sizeof(前端));
    前端.套接字 = -1;
    前端.监听 = -1;
    前端.锁 = -1;
    if (pthread_mutex_init(&前端.设备工具锁, NULL) != 0 ||
        pthread_cond_init(&前端.设备工具条件, NULL) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot initialize device tool lock");
        return AG_ERR_IO;
    }
    int 描述符 = -1;
#if defined(__ANDROID__)
    yyjson_doc *配置文档 = NULL;
    char 路径缓冲[PATH_MAX];
    char 监听缓冲[PATH_MAX];
    char PID缓冲[PATH_MAX];
    char 锁缓冲[PATH_MAX];
    const char *套接字路径 = NULL;
    const char *监听路径 = NULL;
    const char *PID路径 = NULL;
    const char *锁路径 = NULL;
    unsigned 应用UID = 0;
    unsigned 应用GID = 0;
    if (配置JSON && *配置JSON) {
        配置文档 = yyjson_read(配置JSON, strlen(配置JSON), 0);
        if (配置文档) {
            yyjson_val *根 = yyjson_doc_get_root(配置文档);
            yyjson_val *值 = yyjson_obj_get(根, "socket");
            if (yyjson_is_str(值)) {
                复制字符串(路径缓冲, yyjson_get_str(值), sizeof(路径缓冲));
                套接字路径 = 路径缓冲;
            }
            值 = yyjson_obj_get(根, "listen");
            if (yyjson_is_str(值)) {
                复制字符串(监听缓冲, yyjson_get_str(值),
                            sizeof(监听缓冲));
                监听路径 = 监听缓冲;
            }
            值 = yyjson_obj_get(根, "pid_file");
            if (yyjson_is_str(值)) {
                复制字符串(PID缓冲, yyjson_get_str(值), sizeof(PID缓冲));
                PID路径 = PID缓冲;
            }
            值 = yyjson_obj_get(根, "lock_file");
            if (yyjson_is_str(值)) {
                复制字符串(锁缓冲, yyjson_get_str(值), sizeof(锁缓冲));
                锁路径 = 锁缓冲;
            }
            值 = yyjson_obj_get(根, "app_uid");
            if (yyjson_is_uint(值)) {
                应用UID = (unsigned)yyjson_get_uint(值);
            }
            值 = yyjson_obj_get(根, "app_gid");
            if (yyjson_is_uint(值)) {
                应用GID = (unsigned)yyjson_get_uint(值);
            }
        }
    }
    if (!套接字路径) {
        套接字路径 = getenv("AGENT_UI_SOCKET");
    }
    if (监听路径 && *监听路径) {
        if (strlen(监听路径) >= sizeof(((struct sockaddr_un *)0)->sun_path)) {
            if (配置文档) {
                yyjson_doc_free(配置文档);
            }
            设置错误(错误, AG_ERR_INVALID, "frontend listen path too long");
            return AG_ERR_INVALID;
        }
        if (锁路径 && *锁路径) {
            前端.锁 = open(锁路径, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
            if (前端.锁 < 0 ||
                flock(前端.锁, LOCK_EX | LOCK_NB) != 0) {
                if (前端.锁 >= 0) {
                    close(前端.锁);
                    前端.锁 = -1;
                }
                if (配置文档) {
                    yyjson_doc_free(配置文档);
                }
                设置错误(错误, AG_ERR_BUSY,
                        "another root host already owns the frontend socket");
                return AG_ERR_BUSY;
            }
        }
        char 监听地址路径[PATH_MAX];
        复制字符串(监听地址路径, 监听路径, sizeof(监听地址路径));
        unlink(监听地址路径);
        前端.监听 = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (前端.监听 < 0) {
            if (配置文档) {
                yyjson_doc_free(配置文档);
            }
            设置错误(错误, AG_ERR_IO, "cannot create frontend listener");
            return AG_ERR_IO;
        }
        struct sockaddr_un 监听地址;
        memset(&监听地址, 0, sizeof(监听地址));
        监听地址.sun_family = AF_UNIX;
        复制字符串(监听地址.sun_path, 监听地址路径,
                    sizeof(监听地址.sun_path));
        if (bind(前端.监听, (struct sockaddr *)&监听地址,
                 sizeof(监听地址)) != 0 ||
            listen(前端.监听, 4) != 0) {
            close(前端.监听);
            前端.监听 = -1;
            if (配置文档) {
                yyjson_doc_free(配置文档);
            }
            设置错误(错误, AG_ERR_IO, "cannot bind frontend listener");
            return AG_ERR_IO;
        }
        chmod(监听地址路径, 0600);
        if (应用UID != 0) {
            (void)chown(监听地址路径, (uid_t)应用UID, (gid_t)应用GID);
        }
        前端.允许UID = (uid_t)应用UID;
        复制字符串(前端.套接字路径, 监听地址路径,
                    sizeof(前端.套接字路径));
        前端.服务模式 = true;
        if (PID路径 && *PID路径) {
            FILE *PID文件 = fopen(PID路径, "w");
            if (PID文件) {
                fprintf(PID文件, "%ld\n", (long)getppid());
                fclose(PID文件);
                chmod(PID路径, 0600);
                if (应用UID != 0) {
                    (void)chown(PID路径, (uid_t)应用UID, (gid_t)应用GID);
                }
            }
        }
        描述符 = -1;
    } else {
    if (!套接字路径 || !*套接字路径 ||
        strlen(套接字路径) >= sizeof(((struct sockaddr_un *)0)->sun_path)) {
        if (配置文档) {
            yyjson_doc_free(配置文档);
        }
        设置错误(错误, AG_ERR_INVALID, "missing frontend socket");
        return AG_ERR_INVALID;
    }
    复制字符串(前端.套接字路径, 套接字路径, sizeof(前端.套接字路径));
    struct sockaddr_un 地址;
    memset(&地址, 0, sizeof(地址));
    地址.sun_family = AF_UNIX;
    复制字符串(地址.sun_path, 套接字路径, sizeof(地址.sun_path));
    for (int 尝试 = 0; 尝试 < 50; 尝试++) {
        描述符 = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (描述符 < 0) {
            break;
        }
        if (connect(描述符, (struct sockaddr *)&地址, sizeof(地址)) == 0) {
            设置发送超时(描述符);
            break;
        }
        close(描述符);
        描述符 = -1;
        struct timespec 等待 = {.tv_sec = 0, .tv_nsec = 100000000};
        nanosleep(&等待, NULL);
    }
    if (PID路径 && *PID路径) {
        FILE *PID文件 = fopen(PID路径, "w");
        if (PID文件) {
            fprintf(PID文件, "%ld\n", (long)getppid());
            fclose(PID文件);
            chmod(PID路径, 0644);
        }
    }
    }
    if (配置文档) {
        yyjson_doc_free(配置文档);
    }
#else
    yyjson_doc *文档 = yyjson_read(配置JSON ? 配置JSON : "{}",
                                   strlen(配置JSON ? 配置JSON : "{}"), 0);
    if (文档) {
        yyjson_val *根 = yyjson_doc_get_root(文档);
        yyjson_val *值 = yyjson_obj_get(根, "fd");
        if (yyjson_is_int(值)) {
            描述符 = (int)yyjson_get_int(值);
        }
        yyjson_doc_free(文档);
    }
#endif
    if (!前端.服务模式 && 描述符 < 0) {
        设置错误(错误, AG_ERR_INVALID, "frontend requires an IPC endpoint");
        return AG_ERR_INVALID;
    }
    前端.上下文 = 上下文;
    前端.套接字 = 描述符;
    前端.域 = 获取代理域(上下文, 错误);
    if (!前端.域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    初始化配置(&前端.配置);
    if (pthread_mutex_init(&前端.写锁, NULL) != 0 ||
        pthread_mutex_init(&前端.队列锁, NULL) != 0 ||
        pthread_cond_init(&前端.队列条件, NULL) != 0 ||
        pthread_mutex_init(&前端.等待锁, NULL) != 0 ||
        pthread_cond_init(&前端.等待条件, NULL) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot initialize frontend locks");
        return AG_ERR_IO;
    }
    atomic_store(&前端.运行中, true);
    atomic_store(&前端.配置待重载, false);
    int 结果码 = 添加上下文清理(上下文, 前端清理, &前端, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    结果码 = 添加上下文接口(上下文, "user-input", &用户输入绑定, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    前端.设备绑定.操作 = &设备控制操作;
    前端.设备绑定.状态 = &前端;
    结果码 = 添加上下文接口(上下文, "device.control", &前端.设备绑定,
                             错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    前端.后台绑定.操作 = &后台控制操作;
    前端.后台绑定.状态 = &前端;
    结果码 = 添加上下文接口(上下文, "background.control",
                             &前端.后台绑定, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    前端.浏览器绑定.操作 = &浏览器控制操作;
    前端.浏览器绑定.状态 = &前端;
    结果码 = 添加上下文接口(上下文, "browser.control",
                             &前端.浏览器绑定, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    结果码 = 添加上下文钩子(上下文, AG_EVENT_FS_CHANGED,
                            文件变化回调, NULL, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    结果码 = 添加上下文钩子(上下文, AG_EVENT_FS_RESTORED,
                            工作区恢复回调, NULL, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    if (前端.服务模式) {
        if (pthread_create(&前端.接受线程, NULL, 接受线程入口, NULL) != 0) {
            设置错误(错误, AG_ERR_IO, "cannot start frontend acceptor");
            return AG_ERR_IO;
        }
    } else {
        if (pthread_create(&前端.读线程, NULL, 读线程入口,
                           (void *)(intptr_t)描述符) != 0) {
            设置错误(错误, AG_ERR_IO, "cannot start frontend reader");
            return AG_ERR_IO;
        }
    }
    if (pthread_create(&前端.工作线程, NULL, 工作线程入口, NULL) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot start frontend worker");
        return AG_ERR_IO;
    }
    return AG_OK;
}

static const char *const 前端依赖[] = {
    "agent.config", "agent.domain", "workspace", "session.runtime", NULL,
};

static const char *const 前端可选依赖[] = {
    "jobs", "checkpoints", NULL,
};

static const char *const 前端提供[] = {
    "host.android", NULL,
};

const ag_plugin_v2 AGENT_FRONTEND_SYMBOL = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = AGENT_FRONTEND_ID,
    .名称 = AGENT_FRONTEND_NAME,
    .版本 = "1.0.0",
    .描述 = "IPC frontend for the generic host process.",
    .提供 = 前端提供,
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{\"fd\":{\"type\":\"integer\"}},"
        "\"required\":[\"fd\"],\"additionalProperties\":true}",
    .依赖 = 前端依赖,
    .可选依赖 = 前端可选依赖,
    .应用 = 前端应用,
};
