/* Android App 侧 AgentBridge 实现：只做 IPC 客户端和 Java 回调。
 *
 * App 进程不持有内核、不加载 Agent 能力插件；宿主
 * libagent_host_exec.so 作为独立子进程运行，本文件通过命名 Unix socket
 * 上的长度前缀 JSON 帧与 frontend.android 插件通信。 */
#define _GNU_SOURCE 1

#include <jni.h>

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "插件宿主/util.h"
#include "yyjson.h"

#ifndef AGENT_BUILD_ID
#define AGENT_BUILD_ID "0"
#endif

#define 帧上限 (64u * 1024u * 1024u)

typedef struct 待响应 {
    uint64_t 标识;
    bool 完成;
    bool 成功;
    bool 是布尔;
    bool 布尔值;
    char *结果;
    char *错误;
    pthread_cond_t 条件;
    struct 待响应 *下一个;
} 待响应;

typedef enum 回调类型 {
    回调_权限,
    回调_提问,
    回调_设备,
    回调_后台,
    回调_浏览器,
} 回调类型;

typedef struct 回调任务 {
    回调类型 类型;
    uint64_t 标识;
    char *会话;
    char *甲;
    char *乙;
    char *丙;
    bool 多选;
    struct 回调任务 *下一个;
} 回调任务;

/* 回调线程按阻塞性质分通道：授权/提问会等用户操作（最长 5 分钟），
 * 设备/后台/浏览器回调必须独立推进，否则一个待授权的工具弹窗会把
 * device.sense 的提示组装全部堵到超时。 */
typedef enum 回调通道类型 {
    通道_交互 = 0,
    通道_设备 = 1,
    通道_浏览器 = 2,
    回调通道数量 = 3,
} 回调通道类型;

typedef struct 回调通道 {
    pthread_mutex_t 锁;
    pthread_cond_t 条件;
    回调任务 *头;
    回调任务 *尾;
    pthread_t 线程;
} 回调通道;

typedef struct 事件节点 {
    char *JSON;
    struct 事件节点 *下一个;
} 事件节点;

typedef struct 原生状态 {
    JavaVM *虚拟机;
    jobject 回调;
    jmethodID 事件方法;
    jmethodID 授权方法;
    jmethodID 提问方法;
    jclass 界面宿主类;
    jmethodID 界面注册方法;
    jclass 设备控制类;
    jmethodID 设备控制方法;
    jclass 后台控制类;
    jmethodID 后台控制方法;
    jclass 浏览器控制类;
    jmethodID 浏览器控制方法;
    jclass 字符串类;
    jmethodID 字符串构造;
    jstring UTF8字符集;
    char 运行日志路径[PATH_MAX];
    int 套接字;
    pid_t 子进程;
    bool 根模式;
    pthread_t 读线程;
    atomic_bool 运行中;
    atomic_bool 已初始化;
    pthread_mutex_t 写锁;
    pthread_mutex_t 响应锁;
    pthread_cond_t 响应条件;
    uint64_t 下一标识;
    待响应 *响应列表;
    pthread_mutex_t 事件锁;
    事件节点 *事件头;
    事件节点 *事件尾;
    回调通道 通道[回调通道数量];
} 原生状态;

static 原生状态 状态;

/* nativeInit/nativeShutdown/nativePump 的生命周期串行化。锁本身只初始化
 * 一次、永不销毁，避免 shutdown 与仍在执行的 JNI 入口在已销毁的 mutex
 * 上操作。 */
static pthread_mutex_t 生命周期锁 = PTHREAD_MUTEX_INITIALIZER;
static bool 锁已就绪;
static atomic_int 活动响应;

static void 重置状态字段(void)
{
    状态.虚拟机 = NULL;
    状态.回调 = NULL;
    状态.事件方法 = NULL;
    状态.授权方法 = NULL;
    状态.提问方法 = NULL;
    状态.界面宿主类 = NULL;
    状态.界面注册方法 = NULL;
    状态.设备控制类 = NULL;
    状态.设备控制方法 = NULL;
    状态.后台控制类 = NULL;
    状态.后台控制方法 = NULL;
    状态.浏览器控制类 = NULL;
    状态.浏览器控制方法 = NULL;
    状态.字符串类 = NULL;
    状态.字符串构造 = NULL;
    状态.UTF8字符集 = NULL;
    状态.套接字 = -1;
    状态.子进程 = 0;
    状态.根模式 = false;
    状态.读线程 = 0;
    atomic_store(&状态.运行中, false);
    atomic_store(&状态.已初始化, false);
    atomic_store(&活动响应, 0);
    状态.下一标识 = 0;
    状态.响应列表 = NULL;
    状态.事件头 = NULL;
    状态.事件尾 = NULL;
    for (size_t 索引 = 0; 索引 < 回调通道数量; 索引++) {
        状态.通道[索引].头 = NULL;
        状态.通道[索引].尾 = NULL;
        状态.通道[索引].线程 = 0;
    }
}

static char *取Java字符串(JNIEnv *环境, jstring 值);
static jstring 新建Java字符串(JNIEnv *环境, const char *文本);

/* ---------- 帧 ---------- */

static bool 写全部(int 描述符, const void *数据, size_t 长度)
{
    const unsigned char *游标 = (const unsigned char *)数据;
    while (长度 > 0) {
        ssize_t 写入 = send(描述符, 游标, 长度, MSG_NOSIGNAL);
        if (写入 <= 0) {
            if (写入 < 0 && errno == EINTR) {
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
    if (长度 > 帧上限) {
        return false;
    }
    unsigned char 头[4] = {
        (unsigned char)((长度 >> 24) & 0xff),
        (unsigned char)((长度 >> 16) & 0xff),
        (unsigned char)((长度 >> 8) & 0xff),
        (unsigned char)(长度 & 0xff),
    };
    pthread_mutex_lock(&状态.写锁);
    bool 成功 = 写全部(状态.套接字, 头, sizeof(头)) &&
                写全部(状态.套接字, 文本, 长度);
    pthread_mutex_unlock(&状态.写锁);
    return 成功;
}

static char *读帧(void)
{
    unsigned char 头[4];
    size_t 已读 = 0;
    while (已读 < sizeof(头)) {
        ssize_t 数量 = recv(状态.套接字, 头 + 已读, sizeof(头) - 已读, 0);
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
    if (长度 == 0 || 长度 > 帧上限) {
        return NULL;
    }
    char *文本 = malloc(长度 + 1);
    if (!文本) {
        return NULL;
    }
    size_t 收到 = 0;
    while (收到 < 长度) {
        ssize_t 数量 = recv(状态.套接字, 文本 + 收到, 长度 - 收到, 0);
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

/* ---------- 响应 ---------- */

static 待响应 *注册响应(uint64_t *标识)
{
    待响应 *项 = calloc(1, sizeof(*项));
    if (!项) {
        return NULL;
    }
    pthread_mutex_lock(&状态.响应锁);
    项->标识 = ++状态.下一标识;
    *标识 = 项->标识;
    项->下一个 = 状态.响应列表;
    状态.响应列表 = 项;
    atomic_fetch_add(&活动响应, 1);
    pthread_mutex_unlock(&状态.响应锁);
    return 项;
}

static void 注销响应(待响应 *项)
{
    if (!项) {
        return;
    }
    bool 已移除 = false;
    pthread_mutex_lock(&状态.响应锁);
    待响应 **游标 = &状态.响应列表;
    while (*游标 && *游标 != 项) {
        游标 = &(*游标)->下一个;
    }
    if (*游标 == 项) {
        *游标 = 项->下一个;
        已移除 = true;
    }
    pthread_mutex_unlock(&状态.响应锁);
    if (已移除) {
        atomic_fetch_sub(&活动响应, 1);
    }
    free(项->结果);
    free(项->错误);
    free(项);
}

static char *复制JSON值(yyjson_val *结果)
{
    if (!结果) {
        return NULL;
    }
    if (yyjson_is_str(结果)) {
        return strdup(yyjson_get_str(结果));
    }
    if (yyjson_is_null(结果)) {
        return NULL;
    }
    size_t 长度 = 0;
    return yyjson_val_write(结果, YYJSON_WRITE_NOFLAG, &长度);
}

static void 完成响应(yyjson_val *根)
{
    yyjson_val *标识值 = yyjson_obj_get(根, "reply");
    if (!标识值) {
        标识值 = yyjson_obj_get(根, "id");
    }
    if (!yyjson_is_uint(标识值) && !yyjson_is_int(标识值)) {
        return;
    }
    uint64_t 标识 = yyjson_get_uint(标识值);
    pthread_mutex_lock(&状态.响应锁);
    待响应 *目标 = NULL;
    for (待响应 *项 = 状态.响应列表; 项; 项 = 项->下一个) {
        if (项->标识 == 标识) {
            目标 = 项;
            break;
        }
    }
    if (目标) {
        yyjson_val *成功值 = yyjson_obj_get(根, "ok");
        目标->成功 = !yyjson_is_bool(成功值) || yyjson_get_bool(成功值);
        yyjson_val *错误值 = yyjson_obj_get(根, "error");
        if (yyjson_is_str(错误值)) {
            free(目标->错误);
            目标->错误 = strdup(yyjson_get_str(错误值));
        }
        yyjson_val *结果 = yyjson_obj_get(根, "result");
        if (yyjson_is_bool(结果)) {
            目标->是布尔 = true;
            目标->布尔值 = yyjson_get_bool(结果);
        } else {
            目标->结果 = 复制JSON值(结果);
        }
        目标->完成 = true;
        pthread_cond_broadcast(&状态.响应条件);
    }
    pthread_mutex_unlock(&状态.响应锁);
}

static bool 等待响应(待响应 *项, int 超时秒)
{
    if (!项) {
        return false;
    }
    pthread_mutex_lock(&状态.响应锁);
    struct timespec 截止;
    clock_gettime(CLOCK_REALTIME, &截止);
    截止.tv_sec += 超时秒 > 0 ? 超时秒 : 1;
    while (!项->完成 && atomic_load(&状态.运行中)) {
        if (pthread_cond_timedwait(&状态.响应条件, &状态.响应锁,
                                     &截止) == ETIMEDOUT) {
            break;
        }
    }
    bool 完成 = 项->完成;
    pthread_mutex_unlock(&状态.响应锁);
    return 完成;
}

static bool 调用请求超时(const char *方法, const char *参数JSON,
                          char **输出结果, bool *输出布尔,
                          char **输出错误, int 超时秒)
{
    if (输出结果) *输出结果 = NULL;
    if (输出布尔) *输出布尔 = false;
    if (输出错误) *输出错误 = NULL;
    if (!atomic_load(&状态.运行中) || !方法) {
        return false;
    }
    uint64_t 标识 = 0;
    待响应 *项 = 注册响应(&标识);
    if (!项) {
        return false;
    }
    size_t 容量 = strlen(方法) + (参数JSON ? strlen(参数JSON) : 2) + 96;
    char *请求 = malloc(容量);
    if (!请求) {
        注销响应(项);
        return false;
    }
    snprintf(请求, 容量,
             "{\"id\":%llu,\"method\":\"%s\",\"params\":%s}",
             (unsigned long long)标识, 方法,
             参数JSON && *参数JSON ? 参数JSON : "{}");
    bool 发送成功 = 发送文本(请求);
    free(请求);
    bool 完成 = 发送成功 && 等待响应(项, 超时秒);
    bool 成功 = 完成 && 项->成功;
    if (输出结果 && 成功) {
        *输出结果 = 项->结果 ? strdup(项->结果) : NULL;
    }
    if (输出布尔 && 成功) {
        *输出布尔 = 项->布尔值;
    }
    if (输出错误 && !成功) {
        *输出错误 = strdup(项->错误 ? 项->错误
                                      : (完成 ? "request rejected"
                                              : "host unavailable"));
    }
    注销响应(项);
    return 成功;
}

static bool 调用请求(const char *方法, const char *参数JSON,
                      char **输出结果, bool *输出布尔, char **输出错误)
{
    return 调用请求超时(方法, 参数JSON, 输出结果, 输出布尔, 输出错误,
                        120);
}

static bool 请求布尔(const char *方法, const char *参数JSON)
{
    bool 值 = false;
    return 调用请求(方法, 参数JSON, NULL, &值, NULL) && 值;
}

static bool 请求布尔超时(const char *方法, const char *参数JSON,
                          int 超时秒)
{
    bool 值 = false;
    return 调用请求超时(方法, 参数JSON, NULL, &值, NULL, 超时秒) && 值;
}

static char *请求字符串超时(const char *方法, const char *参数JSON,
                            int 超时秒)
{
    char *结果 = NULL;
    if (!调用请求超时(方法, 参数JSON, &结果, NULL, NULL, 超时秒)) {
        free(结果);
        return NULL;
    }
    return 结果;
}

static char *请求字符串(const char *方法, const char *参数JSON)
{
    return 请求字符串超时(方法, 参数JSON, 120);
}

/* ---------- Java 回调 ---------- */

static JNIEnv *取环境(bool *需要分离)
{
    *需要分离 = false;
    if (!状态.虚拟机) {
        return NULL;
    }
    JNIEnv *环境 = NULL;
    jint 结果 = (*状态.虚拟机)->GetEnv(状态.虚拟机, (void **)&环境,
                                       JNI_VERSION_1_6);
    if (结果 == JNI_EDETACHED) {
        if ((*状态.虚拟机)->AttachCurrentThread(状态.虚拟机, &环境,
                                                NULL) != JNI_OK) {
            return NULL;
        }
        *需要分离 = true;
    } else if (结果 != JNI_OK) {
        return NULL;
    }
    return 环境;
}

static void 发送回调结果(uint64_t 标识, const char *结果JSON)
{
    size_t 容量 = (结果JSON ? strlen(结果JSON) : 4) + 96;
    char *请求 = malloc(容量);
    if (!请求) {
        return;
    }
    snprintf(请求, 容量, "{\"reply\":%llu,\"result\":%s}",
             (unsigned long long)标识,
             结果JSON ? 结果JSON : "null");
    发送文本(请求);
    free(请求);
}

static void 入队事件(const char *JSON)
{
    if (!JSON || !*JSON) {
        return;
    }
    事件节点 *节点 = calloc(1, sizeof(*节点));
    if (!节点 || !(节点->JSON = strdup(JSON))) {
        free(节点);
        return;
    }
    pthread_mutex_lock(&状态.事件锁);
    if (状态.事件尾) {
        状态.事件尾->下一个 = 节点;
    } else {
        状态.事件头 = 节点;
    }
    状态.事件尾 = 节点;
    pthread_mutex_unlock(&状态.事件锁);
}

static 回调通道类型 回调类型通道(回调类型 类型)
{
    if (类型 == 回调_设备 || 类型 == 回调_后台) {
        return 通道_设备;
    }
    if (类型 == 回调_浏览器) {
        return 通道_浏览器;
    }
    return 通道_交互;
}

static void 入队回调(回调任务 *任务)
{
    if (!任务) {
        return;
    }
    回调通道 *通道 = &状态.通道[回调类型通道(任务->类型)];
    pthread_mutex_lock(&通道->锁);
    if (通道->尾) {
        通道->尾->下一个 = 任务;
    } else {
        通道->头 = 任务;
    }
    通道->尾 = 任务;
    pthread_cond_signal(&通道->条件);
    pthread_mutex_unlock(&通道->锁);
}

static char *取字段(yyjson_val *根, const char *键)
{
    yyjson_val *值 = yyjson_obj_get(根, 键);
    return yyjson_is_str(值) ? strdup(yyjson_get_str(值)) : NULL;
}

static void *读线程入口(void *用户)
{
    (void)用户;
    while (atomic_load(&状态.运行中)) {
        char *文本 = 读帧();
        if (!文本) {
            break;
        }
        yyjson_doc *文档 = yyjson_read(文本, strlen(文本), 0);
        free(文本);
        if (!文档) {
            continue;
        }
        yyjson_val *根 = yyjson_doc_get_root(文档);
        bool 是回包 = yyjson_obj_get(根, "reply") != NULL ||
                      (yyjson_obj_get(根, "id") != NULL &&
                       yyjson_obj_get(根, "event") == NULL);
        if (是回包) {
            完成响应(根);
            yyjson_doc_free(文档);
            continue;
        }
        yyjson_val *事件值 = yyjson_obj_get(根, "event");
        if (yyjson_is_str(事件值)) {
            const char *事件 = yyjson_get_str(事件值);
            if (strcmp(事件, "permission") == 0 ||
                strcmp(事件, "ask_user") == 0) {
                yyjson_val *标识值 = yyjson_obj_get(根, "id");
                回调任务 *任务 = calloc(1, sizeof(*任务));
                if (任务 && (yyjson_is_uint(标识值) ||
                             yyjson_is_int(标识值))) {
                    任务->标识 = yyjson_get_uint(标识值);
                    if (strcmp(事件, "permission") == 0) {
                        任务->类型 = 回调_权限;
                        任务->会话 = 取字段(根, "session");
                        任务->甲 = 取字段(根, "tool");
                        任务->乙 = 取字段(根, "args");
                    } else {
                        任务->类型 = 回调_提问;
                        任务->会话 = 取字段(根, "session");
                        任务->甲 = 取字段(根, "question");
                        任务->乙 = 取字段(根, "placeholder");
                        任务->丙 = 取字段(根, "options");
                        任务->多选 = yyjson_get_bool(
                            yyjson_obj_get(根, "multiple"));
                    }
                    入队回调(任务);
                } else {
                    free(任务);
                }
                yyjson_doc_free(文档);
                continue;
            }
            if (strcmp(事件, "device") == 0 ||
                strcmp(事件, "background") == 0 ||
                strcmp(事件, "browser") == 0) {
                yyjson_val *标识值 = yyjson_obj_get(根, "id");
                回调任务 *任务 = calloc(1, sizeof(*任务));
                if (任务 && (yyjson_is_uint(标识值) ||
                             yyjson_is_int(标识值))) {
                    任务->类型 = strcmp(事件, "device") == 0
                                     ? 回调_设备
                                     : (strcmp(事件, "browser") == 0
                                            ? 回调_浏览器
                                            : 回调_后台);
                    任务->标识 = yyjson_get_uint(标识值);
                    yyjson_val *参数 = yyjson_obj_get(根, "params");
                    if (yyjson_is_str(参数)) {
                        任务->甲 = strdup(yyjson_get_str(参数));
                    } else if (yyjson_is_obj(参数) || yyjson_is_arr(参数)) {
                        size_t 长度 = 0;
                        任务->甲 = yyjson_val_write(
                            参数, YYJSON_WRITE_NOFLAG, &长度);
                    }
                    if (!任务->甲) {
                        任务->甲 = strdup("{}");
                    }
                    入队回调(任务);
                } else {
                    free(任务);
                }
                yyjson_doc_free(文档);
                continue;
            }
            size_t 长度 = 0;
            char *事件JSON = yyjson_write(文档, YYJSON_WRITE_NOFLAG, &长度);
            if (事件JSON) {
                入队事件(事件JSON);
                free(事件JSON);
            }
            yyjson_doc_free(文档);
            continue;
        }
        yyjson_doc_free(文档);
    }
    atomic_store(&状态.运行中, false);
    if (状态.子进程 > 0) {
        int 状态码 = 0;
        pid_t 回收 = waitpid(状态.子进程, &状态码, WNOHANG);
        if (回收 == 状态.子进程) {
            if (WIFEXITED(状态码)) {
                fprintf(stderr, "agent host exited: status=%d\n",
                        WEXITSTATUS(状态码));
            } else if (WIFSIGNALED(状态码)) {
                fprintf(stderr, "agent host killed: signal=%d\n",
                        WTERMSIG(状态码));
            }
            状态.子进程 = -1;
        }
    }
    pthread_mutex_lock(&状态.响应锁);
    for (待响应 *项 = 状态.响应列表; 项; 项 = 项->下一个) {
        项->完成 = true;
    }
    pthread_cond_broadcast(&状态.响应条件);
    pthread_mutex_unlock(&状态.响应锁);
    for (size_t 索引 = 0; 索引 < 回调通道数量; 索引++) {
        pthread_mutex_lock(&状态.通道[索引].锁);
        pthread_cond_broadcast(&状态.通道[索引].条件);
        pthread_mutex_unlock(&状态.通道[索引].锁);
    }
    return NULL;
}

static void *回调线程入口(void *用户)
{
    回调通道 *通道 = (回调通道 *)用户;
    for (;;) {
        pthread_mutex_lock(&通道->锁);
        while (!通道->头 && atomic_load(&状态.运行中)) {
            pthread_cond_wait(&通道->条件, &通道->锁);
        }
        回调任务 *任务 = 通道->头;
        if (!任务) {
            pthread_mutex_unlock(&通道->锁);
            break;
        }
        通道->头 = 任务->下一个;
        if (!通道->头) {
            通道->尾 = NULL;
        }
        pthread_mutex_unlock(&通道->锁);

        bool 需要分离 = false;
        JNIEnv *环境 = 取环境(&需要分离);
        if (环境 && 状态.回调) {
            if (任务->类型 == 回调_权限 && 状态.授权方法) {
                jstring 会话 = 新建Java字符串(
                    环境, 任务->会话 ? 任务->会话 : "");
                jstring 工具 = 新建Java字符串(
                    环境, 任务->甲 ? 任务->甲 : "tool");
                jstring 参数 = 新建Java字符串(
                    环境, 任务->乙 ? 任务->乙 : "{}");
                jstring 结果 = NULL;
                if (会话 && 工具 && 参数) {
                    结果 = (jstring)(*环境)->CallObjectMethod(
                        环境, 状态.回调, 状态.授权方法, 会话, 工具, 参数);
                }
                char *文本 = 结果 ? 取Java字符串(环境, 结果) : NULL;
                发送回调结果(任务->标识,
                             文本 ? 文本 : "{\"allow\":false,\"message\":\"\"}");
                free(文本);
                if (结果) (*环境)->DeleteLocalRef(环境, 结果);
                if (会话) (*环境)->DeleteLocalRef(环境, 会话);
                if (工具) (*环境)->DeleteLocalRef(环境, 工具);
                if (参数) (*环境)->DeleteLocalRef(环境, 参数);
            } else if (任务->类型 == 回调_提问 && 状态.提问方法) {
                jstring 会话 = 新建Java字符串(
                    环境, 任务->会话 ? 任务->会话 : "");
                jstring 问题 = 新建Java字符串(
                    环境, 任务->甲 ? 任务->甲 : "");
                jstring 占位 = 新建Java字符串(
                    环境, 任务->乙 ? 任务->乙 : "");
                jstring 选项 = 新建Java字符串(
                    环境, 任务->丙 ? 任务->丙 : "[]");
                jstring 结果 = NULL;
                if (会话 && 问题 && 占位 && 选项) {
                    结果 = (jstring)(*环境)->CallObjectMethod(
                        环境, 状态.回调, 状态.提问方法, 会话, 问题, 占位,
                        选项, 任务->多选 ? JNI_TRUE : JNI_FALSE);
                }
                char *文本 = 结果 ? 取Java字符串(环境, 结果) : NULL;
                if (文本) {
                    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
                    if (文档) {
                        yyjson_mut_val *根 = yyjson_mut_obj(文档);
                        yyjson_mut_doc_set_root(文档, 根);
                        yyjson_mut_obj_add_uint(文档, 根, "reply",
                                                 任务->标识);
                        yyjson_mut_obj_add_str(文档, 根, "result", 文本);
                        size_t 长度 = 0;
                        char *JSON = yyjson_mut_write(
                            文档, YYJSON_WRITE_NOFLAG, &长度);
                        yyjson_mut_doc_free(文档);
                        if (JSON) {
                            发送文本(JSON);
                            free(JSON);
                        }
                    }
                    free(文本);
                } else {
                    发送回调结果(任务->标识, NULL);
                }
                if (结果) (*环境)->DeleteLocalRef(环境, 结果);
                if (会话) (*环境)->DeleteLocalRef(环境, 会话);
                if (问题) (*环境)->DeleteLocalRef(环境, 问题);
                if (占位) (*环境)->DeleteLocalRef(环境, 占位);
                if (选项) (*环境)->DeleteLocalRef(环境, 选项);
            } else if (任务->类型 == 回调_设备 ||
                       任务->类型 == 回调_后台 ||
                       任务->类型 == 回调_浏览器) {
                jstring 请求 = 新建Java字符串(
                    环境, 任务->甲 ? 任务->甲 : "{}");
                jstring 结果 = NULL;
                jclass 目标类 = 任务->类型 == 回调_设备
                                    ? 状态.设备控制类
                                    : (任务->类型 == 回调_浏览器
                                           ? 状态.浏览器控制类
                                           : 状态.后台控制类);
                jmethodID 目标方法 = 任务->类型 == 回调_设备
                                        ? 状态.设备控制方法
                                        : (任务->类型 == 回调_浏览器
                                               ? 状态.浏览器控制方法
                                               : 状态.后台控制方法);
                if (请求 && 目标类 && 目标方法) {
                    结果 = (jstring)(*环境)->CallStaticObjectMethod(
                        环境, 目标类, 目标方法, 请求);
                }
                char *文本 = 结果 ? 取Java字符串(环境, 结果) : NULL;
                yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
                if (文档) {
                    yyjson_mut_val *根 = yyjson_mut_obj(文档);
                    yyjson_mut_doc_set_root(文档, 根);
                    yyjson_mut_obj_add_uint(文档, 根, "reply", 任务->标识);
                    if (文本) {
                        yyjson_mut_obj_add_str(文档, 根, "result", 文本);
                    } else {
                        yyjson_mut_obj_add_str(
                            文档, 根, "result",
                            任务->类型 == 回调_浏览器
                                ? "{\"ok\":false,\"code\":\"unsupported\","
                                  "\"error\":\"browser control bridge is "
                                  "unavailable\"}"
                                : "{\"ok\":false,\"code\":\"unsupported\","
                                  "\"error\":\"device accessibility bridge is "
                                  "unavailable\"}");
                    }
                    size_t 长度 = 0;
                    char *JSON = yyjson_mut_write(
                        文档, YYJSON_WRITE_NOFLAG, &长度);
                    yyjson_mut_doc_free(文档);
                    if (JSON) {
                        发送文本(JSON);
                        free(JSON);
                    }
                }
                free(文本);
                if (结果) (*环境)->DeleteLocalRef(环境, 结果);
                if (请求) (*环境)->DeleteLocalRef(环境, 请求);
            }
            if ((*环境)->ExceptionCheck(环境)) {
                (*环境)->ExceptionClear(环境);
            }
        }
        if (需要分离) {
            (*状态.虚拟机)->DetachCurrentThread(状态.虚拟机);
        }
        free(任务->会话);
        free(任务->甲);
        free(任务->乙);
        free(任务->丙);
        free(任务);
    }
    return NULL;
}

/* ---------- JSON 构造 ---------- */

static bool 禁用数组含(yyjson_mut_val *数组, const char *值)
{
    size_t 数量 = yyjson_mut_arr_size(数组);
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        yyjson_mut_val *项 = yyjson_mut_arr_get(数组, 索引);
        const char *文本 = yyjson_mut_get_str(项);
        if (文本 && strcmp(文本, 值) == 0) {
            return true;
        }
    }
    return false;
}

static void 追加禁用列表(yyjson_mut_doc *文档, yyjson_mut_val *目标,
                         yyjson_val *源)
{
    if (!源 || !yyjson_is_arr(源)) {
        return;
    }
    size_t 数量 = yyjson_arr_size(源);
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        const char *值 = yyjson_get_str(yyjson_arr_get(源, 索引));
        if (!值 || !*值 || 禁用数组含(目标, 值)) {
            continue;
        }
        /* frontend.android 是 App 与宿主之间的协议桥。App 退出/Activity
         * 销毁时它的 runner 正常断开，宿主会把它标成停用并写回配置；
         * 这个状态不能带进下一次启动，否则 App 永远等不到前端连接，
         * nativeInit 超时失败。每次构造启动配置都强制重新启用它。 */
        if (strcmp(值, "frontend.android") == 0) {
            continue;
        }
        yyjson_mut_arr_add_strcpy(文档, 目标, 值);
    }
}

static bool 插件列表一致(yyjson_val *旧列表, yyjson_val *新列表)
{
    if (!yyjson_is_arr(旧列表) || !yyjson_is_arr(新列表) ||
        yyjson_arr_size(旧列表) != yyjson_arr_size(新列表)) {
        return false;
    }
    size_t 数量 = yyjson_arr_size(新列表);
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        yyjson_val *新项 = yyjson_arr_get(新列表, 索引);
        const char *标识 = yyjson_get_str(yyjson_obj_get(新项, "id"));
        if (!标识 || !*标识) {
            return false;
        }
        yyjson_val *旧项 = NULL;
        for (size_t 旧索引 = 0; 旧索引 < 数量; 旧索引++) {
            yyjson_val *候选 = yyjson_arr_get(旧列表, 旧索引);
            const char *候选标识 =
                yyjson_get_str(yyjson_obj_get(候选, "id"));
            if (候选标识 && strcmp(候选标识, 标识) == 0) {
                旧项 = 候选;
                break;
            }
        }
        if (!旧项) {
            return false;
        }
        const char *新路径 = yyjson_get_str(yyjson_obj_get(新项, "path"));
        const char *旧路径 = yyjson_get_str(yyjson_obj_get(旧项, "path"));
        const char *新SHA = yyjson_get_str(yyjson_obj_get(新项, "sha256"));
        const char *旧SHA = yyjson_get_str(yyjson_obj_get(旧项, "sha256"));
        if (!新路径 || !旧路径 || strcmp(新路径, 旧路径) != 0) {
            return false;
        }
        if (!新SHA || !旧SHA || strcmp(新SHA, 旧SHA) != 0) {
            return false;
        }
    }
    return true;
}

/* 冷启动时 host.json 会被按 plugins.json 重建。宿主 reload 写回在
 * plugins[].config 里的值不能因此丢失：manifest 没有显式给出的键，
 * 从旧 host.json 的同名插件配置合并回来。 */
static bool 是进程生成配置键(const char *标识, const char *名称)
{
    if (strcmp(标识, "frontend.android") != 0 &&
        strcmp(标识, "runtime.background") != 0) {
        return false;
    }
    static const char *生成键[] = {
        "listen", "lock_file", "socket", "pid_file",
        "workspace", "app_uid", "app_gid", "root_host",
    };
    for (size_t 索引 = 0;
         索引 < sizeof(生成键) / sizeof(生成键[0]); 索引++) {
        if (strcmp(生成键[索引], 名称) == 0) {
            return true;
        }
    }
    return false;
}

static bool 合并旧插件配置(yyjson_mut_doc *文档, yyjson_mut_val *新项,
                          yyjson_doc *旧, const char *标识)
{
    if (!旧 || !标识 || !*标识) {
        return true;
    }
    yyjson_val *旧根 = yyjson_doc_get_root(旧);
    yyjson_val *旧插件 = yyjson_obj_get(旧根, "plugins");
    if (!yyjson_is_arr(旧插件)) {
        return true;
    }
    yyjson_val *旧配置 = NULL;
    size_t 数量 = yyjson_arr_size(旧插件);
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        yyjson_val *项 = yyjson_arr_get(旧插件, 索引);
        const char *旧标识 = yyjson_get_str(yyjson_obj_get(项, "id"));
        if (旧标识 && strcmp(旧标识, 标识) == 0) {
            旧配置 = yyjson_obj_get(项, "config");
            break;
        }
    }
    if (!yyjson_is_obj(旧配置)) {
        return true;
    }
    yyjson_mut_val *新配置 = yyjson_mut_obj_get(新项, "config");
    if (!yyjson_is_obj(新配置)) {
        新配置 = yyjson_mut_obj(文档);
        if (!新配置 ||
            !yyjson_mut_obj_put(新项, yyjson_mut_strcpy(文档, "config"),
                                新配置)) {
            return false;
        }
    }
    yyjson_obj_iter 迭代;
    yyjson_obj_iter_init(旧配置, &迭代);
    yyjson_val *键;
    while ((键 = yyjson_obj_iter_next(&迭代)) != NULL) {
        const char *名称 = yyjson_get_str(键);
        if (!名称 || yyjson_mut_obj_get(新配置, 名称) != NULL) {
            continue;
        }
        /* 传输模式切换时旧配置里的 socket/listen 等键会互相矛盾，
         * 这些键由本次启动重新生成，不能从旧 host.json 继承。 */
        if (是进程生成配置键(标识, 名称)) {
            continue;
        }
        yyjson_val *值 = yyjson_obj_iter_get_val(键);
        yyjson_mut_val *键副本 = yyjson_mut_strcpy(文档, 名称);
        yyjson_mut_val *值副本 = yyjson_val_mut_copy(文档, 值);
        if (!键副本 || !值副本 ||
            !yyjson_mut_obj_put(新配置, 键副本, 值副本)) {
            return false;
        }
    }
    return true;
}

static char *构造主机配置(const char *文件目录, const char *库目录,
                          bool 根模式)
{
    char 清单路径[PATH_MAX];
    snprintf(清单路径, sizeof(清单路径), "%s/plugins.json", 文件目录);
    ag_buf 内容;
    初始化缓冲(&内容);
    ag_error 错误;
    清空错误(&错误);
    if (!文件读取(清单路径, &内容, 4u * 1024u * 1024u, &错误)) {
        释放缓冲(&内容);
        return NULL;
    }
    yyjson_doc *源 = yyjson_read(内容.数据, 内容.长度, 0);
    释放缓冲(&内容);
    if (!源) {
        return NULL;
    }
    yyjson_val *源根 = yyjson_doc_get_root(源);
    yyjson_val *源插件 = yyjson_obj_get(源根, "plugins");
    if (!yyjson_is_arr(源插件)) {
        yyjson_doc_free(源);
        return NULL;
    }
    char 旧路径[PATH_MAX];
    snprintf(旧路径, sizeof(旧路径), "%s/host.json", 文件目录);
    yyjson_doc *旧 = NULL;
    ag_buf 旧内容;
    初始化缓冲(&旧内容);
    ag_error 旧错误;
    清空错误(&旧错误);
    if (文件读取(旧路径, &旧内容, 4u * 1024u * 1024u, &旧错误)) {
        旧 = yyjson_read(旧内容.数据, 旧内容.长度, 0);
    }
    释放缓冲(&旧内容);

    /* 宿主会在插件启动失败时把插件写进 disabled_plugins。换构建后旧列表
     * 可能来自已经修复的旧版本（或坏版本），不能继续沿用；只保留同一
     * build id 下的运行时启停状态。 */
    bool 保留禁用 = false;
    if (旧) {
        yyjson_val *旧根 = yyjson_doc_get_root(旧);
        yyjson_val *旧构建 = yyjson_obj_get(旧根, "build_id");
        const char *构建 = yyjson_is_str(旧构建)
                               ? yyjson_get_str(旧构建) : NULL;
        保留禁用 = 构建 && strcmp(构建, AGENT_BUILD_ID) == 0;
        /* debug 与 release 共用 versionCode，单看 build_id 会把上次构建
         * 因 SHA/路径不匹配自动禁用的插件带进新构建。插件列表（路径和
         * SHA-256）变了就丢弃旧的 disabled_plugins。 */
        if (保留禁用) {
            保留禁用 = 插件列表一致(
                yyjson_obj_get(旧根, "plugins"), 源插件);
        }
    }

    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        yyjson_doc_free(旧);
        yyjson_doc_free(源);
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "log_level", "warn");
    yyjson_mut_obj_add_strcpy(文档, 根, "build_id", AGENT_BUILD_ID);
    char 控制套接字[PATH_MAX];
    snprintf(控制套接字, sizeof(控制套接字), "%s/host.sock", 文件目录);
    yyjson_mut_obj_add_strcpy(文档, 根, "control_socket", 控制套接字);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    size_t 数量 = yyjson_arr_size(源插件);
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        yyjson_val *条目 = yyjson_arr_get(源插件, 索引);
        yyjson_mut_val *副本 = yyjson_val_mut_copy(文档, 条目);
        if (!副本 || !yyjson_mut_arr_add_val(数组, 副本)) {
            yyjson_mut_doc_free(文档);
            yyjson_doc_free(旧);
            yyjson_doc_free(源);
            return NULL;
        }
        /* settings 是 App 的声明式设置描述，不属于宿主插件配置；宿主
         * 配置解析器会拒绝未知 plugins[] 字段。 */
        (void)yyjson_mut_obj_remove_key(副本, "settings");
        /* 配置文件里的插件路径按配置目录解析；Android 的 .so 在 APK
         * native 库目录，必须在这里改写成绝对路径，否则宿主找不到。 */
        yyjson_mut_val *路径值 = yyjson_mut_obj_get(副本, "path");
        const char *相对路径 = yyjson_mut_is_str(路径值)
                                   ? yyjson_mut_get_str(路径值) : NULL;
        if (相对路径 && 相对路径[0] != '/') {
            char 绝对路径[PATH_MAX];
            snprintf(绝对路径, sizeof(绝对路径), "%s/%s", 库目录,
                     相对路径);
            yyjson_mut_val *新键 = yyjson_mut_strcpy(文档, "path");
            yyjson_mut_val *新值 = yyjson_mut_strcpy(文档, 绝对路径);
            if (!新键 || !新值 ||
                !yyjson_mut_obj_put(副本, 新键, 新值)) {
                yyjson_mut_doc_free(文档);
                yyjson_doc_free(旧);
                yyjson_doc_free(源);
                return NULL;
            }
        }
        /* 插件 runner 会 clearenv()，不能依赖 AGENT_UI_SOCKET/
         * AGENT_APP_DATA_DIR；把 App 私有路径通过插件配置传进去。 */
        yyjson_mut_val *标识值 = yyjson_mut_obj_get(副本, "id");
        const char *标识 = yyjson_mut_is_str(标识值)
                               ? yyjson_mut_get_str(标识值) : NULL;
        if (!标识) {
            continue;
        }
        /* 先写入本进程生成的键，再合入旧配置；否则旧配置里已有的
         * socket/workspace 等键会被重复追加，宿主的 JSON 解析器拒绝
         * 重复键。 */
        bool 注入配置 = strcmp(标识, "frontend.android") == 0 ||
                      strcmp(标识, "tools.device") == 0 ||
                      strcmp(标识, "runtime.background") == 0;
        if (注入配置) {
        yyjson_mut_val *配置 = yyjson_mut_obj_get(副本, "config");
        if (!配置 || !yyjson_mut_is_obj(配置)) {
            配置 = yyjson_mut_obj(文档);
            if (!配置 ||
                !yyjson_mut_obj_put(副本, yyjson_mut_strcpy(文档, "config"),
                                    配置)) {
                yyjson_mut_doc_free(文档);
                yyjson_doc_free(旧);
                yyjson_doc_free(源);
                return NULL;
            }
        }
        if (strcmp(标识, "frontend.android") == 0 && 根模式) {
            char 监听路径[PATH_MAX];
            char PID路径[PATH_MAX];
            char 锁路径[PATH_MAX];
            snprintf(监听路径, sizeof(监听路径), "%s/host-ui.sock",
                     文件目录);
            snprintf(PID路径, sizeof(PID路径), "%s/host.pid", 文件目录);
            snprintf(锁路径, sizeof(锁路径), "%s/host.lock", 文件目录);
            yyjson_mut_obj_add_strcpy(文档, 配置, "listen", 监听路径);
            yyjson_mut_obj_add_strcpy(文档, 配置, "pid_file", PID路径);
            yyjson_mut_obj_add_strcpy(文档, 配置, "lock_file", 锁路径);
            yyjson_mut_obj_add_uint(文档, 配置, "app_uid", getuid());
            yyjson_mut_obj_add_uint(文档, 配置, "app_gid", getgid());
        } else if (strcmp(标识, "frontend.android") == 0) {
            char 界面路径[PATH_MAX];
            char PID路径[PATH_MAX];
            snprintf(界面路径, sizeof(界面路径), "%s/agent-ui.sock", 文件目录);
            snprintf(PID路径, sizeof(PID路径), "%s/host.pid", 文件目录);
            yyjson_mut_obj_add_strcpy(文档, 配置, "socket", 界面路径);
            yyjson_mut_obj_add_strcpy(文档, 配置, "pid_file", PID路径);
        } else if (strcmp(标识, "tools.device") == 0) {
            char 密钥路径[PATH_MAX];
            snprintf(密钥路径, sizeof(密钥路径), "%s/adbkey.der", 文件目录);
            if (!yyjson_mut_obj_get(配置, "adb_key")) {
                yyjson_mut_obj_add_strcpy(文档, 配置, "adb_key", 密钥路径);
            }
        } else {
            char 界面路径[PATH_MAX];
            char 工作区路径[PATH_MAX];
            snprintf(界面路径, sizeof(界面路径), "%s/host-ui.sock",
                     文件目录);
            snprintf(工作区路径, sizeof(工作区路径), "%s/workspace",
                     文件目录);
            yyjson_mut_obj_add_strcpy(文档, 配置, "socket", 界面路径);
            yyjson_mut_obj_add_strcpy(文档, 配置, "workspace", 工作区路径);
            yyjson_mut_obj_add_uint(文档, 配置, "app_uid", getuid());
            yyjson_mut_obj_add_uint(文档, 配置, "app_gid", getgid());
            yyjson_mut_obj_add_bool(文档, 配置, "root_host", 根模式);
        }
        }
        if (!合并旧插件配置(文档, 副本, 旧, 标识)) {
            yyjson_mut_doc_free(文档);
            yyjson_doc_free(旧);
            yyjson_doc_free(源);
            return NULL;
        }
    }
    yyjson_mut_obj_add_val(文档, 根, "plugins", 数组);
    yyjson_mut_val *禁用 = yyjson_mut_arr(文档);
    追加禁用列表(文档, 禁用,
                 yyjson_obj_get(源根, "disabled_plugins"));
    if (旧 && 保留禁用) {
        追加禁用列表(文档, 禁用,
                     yyjson_obj_get(yyjson_doc_get_root(旧),
                                   "disabled_plugins"));
    }
    yyjson_mut_obj_add_val(文档, 根, "disabled_plugins", 禁用);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_PRETTY, &长度);
    yyjson_mut_doc_free(文档);
    yyjson_doc_free(旧);
    yyjson_doc_free(源);
    return JSON;
}

static char *构造参数文本(const char *键, const char *值)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, 键, 值 ? 值 : "");
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    return JSON;
}

static char *构造两键参数(const char *键甲, const char *值甲,
                           const char *键乙, const char *值乙)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    if (值甲) {
        yyjson_mut_obj_add_strcpy(文档, 根, 键甲, 值甲);
    } else {
        yyjson_mut_obj_add_null(文档, 根, 键甲);
    }
    if (值乙) {
        yyjson_mut_obj_add_strcpy(文档, 根, 键乙, 值乙);
    } else {
        yyjson_mut_obj_add_null(文档, 根, 键乙);
    }
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    return JSON;
}

static size_t UTF8编码长度(uint32_t 码点)
{
    if (码点 < 0x80) {
        return 1;
    }
    if (码点 < 0x800) {
        return 2;
    }
    if (码点 < 0x10000) {
        return 3;
    }
    return 4;
}

static size_t UTF8写入(char *输出, size_t 偏移, uint32_t 码点)
{
    if (码点 < 0x80) {
        输出[偏移++] = (char)码点;
    } else if (码点 < 0x800) {
        输出[偏移++] = (char)(0xC0 | (码点 >> 6));
        输出[偏移++] = (char)(0x80 | (码点 & 0x3F));
    } else if (码点 < 0x10000) {
        输出[偏移++] = (char)(0xE0 | (码点 >> 12));
        输出[偏移++] = (char)(0x80 | ((码点 >> 6) & 0x3F));
        输出[偏移++] = (char)(0x80 | (码点 & 0x3F));
    } else {
        输出[偏移++] = (char)(0xF0 | (码点 >> 18));
        输出[偏移++] = (char)(0x80 | ((码点 >> 12) & 0x3F));
        输出[偏移++] = (char)(0x80 | ((码点 >> 6) & 0x3F));
        输出[偏移++] = (char)(0x80 | (码点 & 0x3F));
    }
    return 偏移;
}

static char *取Java字符串(JNIEnv *环境, jstring 值)
{
    if (!环境 || !值) {
        return NULL;
    }
    jsize 长度 = (*环境)->GetStringLength(环境, 值);
    const jchar *字符 = (*环境)->GetStringChars(环境, 值, NULL);
    if (!字符) {
        return NULL;
    }
    size_t 需要 = 1;
    for (jsize 索引 = 0; 索引 < 长度; 索引++) {
        uint32_t 码点 = 字符[索引];
        if (码点 >= 0xD800 && 码点 <= 0xDBFF && 索引 + 1 < 长度 &&
            字符[索引 + 1] >= 0xDC00 && 字符[索引 + 1] <= 0xDFFF) {
            码点 = 0x10000 + ((码点 - 0xD800) << 10) +
                    (字符[索引 + 1] - 0xDC00);
            索引++;
        } else if (码点 >= 0xD800 && 码点 <= 0xDFFF) {
            码点 = 0xFFFD;
        }
        需要 += UTF8编码长度(码点);
    }
    char *输出 = malloc(需要);
    if (!输出) {
        (*环境)->ReleaseStringChars(环境, 值, 字符);
        return NULL;
    }
    size_t 偏移 = 0;
    for (jsize 索引 = 0; 索引 < 长度; 索引++) {
        uint32_t 码点 = 字符[索引];
        if (码点 >= 0xD800 && 码点 <= 0xDBFF && 索引 + 1 < 长度 &&
            字符[索引 + 1] >= 0xDC00 && 字符[索引 + 1] <= 0xDFFF) {
            码点 = 0x10000 + ((码点 - 0xD800) << 10) +
                    (字符[索引 + 1] - 0xDC00);
            索引++;
        } else if (码点 >= 0xD800 && 码点 <= 0xDFFF) {
            码点 = 0xFFFD;
        }
        偏移 = UTF8写入(输出, 偏移, 码点);
    }
    输出[偏移] = '\0';
    (*环境)->ReleaseStringChars(环境, 值, 字符);
    return 输出;
}

static jstring 新建Java字符串(JNIEnv *环境, const char *文本)
{
    if (!环境) {
        return NULL;
    }
    if (!文本) {
        文本 = "";
    }
    size_t 长度 = strlen(文本);
    /* 只有 4 字节 UTF-8（emoji 等）不兼容 NewStringUTF 的 Modified UTF-8；
     * 其余文本走 NewStringUTF 保持流式事件的低开销。 */
    bool 有四位序列 = false;
    for (const unsigned char *游标 = (const unsigned char *)文本;
         游标 && *游标; 游标++) {
        if ((*游标 & 0xF8) == 0xF0) {
            有四位序列 = true;
            break;
        }
    }
    if (有四位序列 && 状态.字符串类 && 状态.字符串构造 &&
        状态.UTF8字符集 && 长度 <= (size_t)INT_MAX) {
        jbyteArray 数组 = (*环境)->NewByteArray(环境, (jsize)长度);
        if (数组) {
            (*环境)->SetByteArrayRegion(环境, 数组, 0, (jsize)长度,
                                          (const jbyte *)文本);
            jstring 结果 = (jstring)(*环境)->NewObject(
                环境, 状态.字符串类, 状态.字符串构造, 数组,
                状态.UTF8字符集);
            if ((*环境)->ExceptionCheck(环境)) {
                (*环境)->ExceptionClear(环境);
                结果 = NULL;
            }
            (*环境)->DeleteLocalRef(环境, 数组);
            if (结果) {
                return 结果;
            }
        }
    }
    return (*环境)->NewStringUTF(环境, 文本);
}

/* ---------- 子进程 ---------- */

static void 停止子进程(void)
{
    /* 在写锁内摘掉 fd 并 shutdown，保证持有 fd 的发送者先结束；close 放到
     * 锁外，避免关闭后 fd 号被复用又被在途 send 写入。 */
    pthread_mutex_lock(&状态.写锁);
    int 套接字 = 状态.套接字;
    状态.套接字 = -1;
    if (套接字 >= 0) {
        shutdown(套接字, SHUT_RDWR);
    }
    pthread_mutex_unlock(&状态.写锁);
    if (套接字 >= 0) {
        close(套接字);
    }
    atomic_store(&状态.运行中, false);
    /* 唤醒所有等待响应的调用线程；它们会在 注销响应 里自行摘链。 */
    pthread_mutex_lock(&状态.响应锁);
    for (待响应 *项 = 状态.响应列表; 项; 项 = 项->下一个) {
        项->完成 = true;
    }
    pthread_cond_broadcast(&状态.响应条件);
    pthread_mutex_unlock(&状态.响应锁);
    for (size_t 索引 = 0; 索引 < 回调通道数量; 索引++) {
        pthread_mutex_lock(&状态.通道[索引].锁);
        pthread_cond_broadcast(&状态.通道[索引].条件);
        pthread_mutex_unlock(&状态.通道[索引].锁);
    }
    if (状态.读线程) {
        pthread_join(状态.读线程, NULL);
        状态.读线程 = 0;
    }
    for (size_t 索引 = 0; 索引 < 回调通道数量; 索引++) {
        if (状态.通道[索引].线程) {
            pthread_join(状态.通道[索引].线程, NULL);
            状态.通道[索引].线程 = 0;
        }
    }
    /* 等调用线程读完结果并自行注销；超时则宁可留下这几个小对象，也不能
     * 在调用方仍持有指针时 free。 */
    for (int 次数 = 0; 次数 < 200; 次数++) {
        if (atomic_load(&活动响应) == 0) {
            break;
        }
        usleep(10 * 1000);
    }
    if (状态.子进程 > 0) {
        int 状态码 = 0;
        bool 已退出 = false;
        for (int 次数 = 0; 次数 < 40; 次数++) {
            pid_t 结果 = waitpid(状态.子进程, &状态码, WNOHANG);
            if (结果 == 状态.子进程 || (结果 < 0 && errno == ECHILD)) {
                已退出 = true;
                break;
            }
            usleep(50000);
        }
        if (!已退出) {
            kill(状态.子进程, SIGKILL);
            waitpid(状态.子进程, &状态码, 0);
        }
        状态.子进程 = 0;
    }
}

static bool 读取宿主PID(const char *文件目录, pid_t *输出)
{
    if (!文件目录 || !输出) {
        return false;
    }
    char 路径[PATH_MAX];
    if (snprintf(路径, sizeof(路径), "%s/host.pid", 文件目录) >=
        (int)sizeof(路径)) {
        return false;
    }
    FILE *文件 = fopen(路径, "r");
    if (!文件) {
        return false;
    }
    long 值 = 0;
    bool 成功 = fscanf(文件, "%ld", &值) == 1 && 值 > 1;
    fclose(文件);
    if (成功) {
        *输出 = (pid_t)值;
    }
    return 成功;
}

static bool 进程存在(pid_t 进程)
{
    if (进程 <= 1) {
        return false;
    }
    if (kill(进程, 0) == 0) {
        return true;
    }
    return errno == EPERM;
}

/* host.pid 可能陈旧或被复用；杀进程前确认 cmdline 确实是 Agent 宿主，
 * 避免 PID 复用时 SIGKILL 无关进程。 */
static bool 是Agent宿主进程(pid_t 进程)
{
    if (!进程存在(进程)) {
        return false;
    }
    char 路径[64];
    snprintf(路径, sizeof(路径), "/proc/%d/cmdline", (int)进程);
    int 描述符 = open(路径, O_RDONLY | O_CLOEXEC);
    if (描述符 < 0) {
        return false;
    }
    char 缓冲[512];
    ssize_t 数量 = read(描述符, 缓冲, sizeof(缓冲) - 1);
    close(描述符);
    if (数量 <= 0) {
        return false;
    }
    缓冲[数量] = '\0';
    return memmem(缓冲, (size_t)数量, "agent_host_exec", 15) != NULL ||
           memmem(缓冲, (size_t)数量, "plugin_host", 11) != NULL;
}

/* root 宿主 socket 的 peer 就是宿主进程本身，比 host.pid 可靠。 */
static pid_t 获取对端进程(int 描述符)
{
    struct ucred 凭据;
    socklen_t 长度 = sizeof(凭据);
    if (getsockopt(描述符, SOL_SOCKET, SO_PEERCRED, &凭据, &长度) != 0) {
        return 0;
    }
    return 凭据.pid;
}

/* 普通模式启动新宿主前回收遗留宿主。App 被 LMK/强杀时 frontend runner
 * 可能先退出而宿主还活着；不回收会两个宿主共用同一工作区和会话文件。 */
static void 回收旧宿主进程(const char *文件目录)
{
    pid_t 进程 = 0;
    if (!读取宿主PID(文件目录, &进程) || !是Agent宿主进程(进程)) {
        return;
    }
    fprintf(stderr, "reclaim stale host pid %d\n", (int)进程);
    kill(进程, SIGTERM);
    for (int 次数 = 0; 次数 < 20 && 进程存在(进程); 次数++) {
        usleep(100 * 1000);
    }
    if (进程存在(进程)) {
        kill(进程, SIGKILL);
    }
}

/* 对端不读时 send 会无限阻塞；关闭路径又要拿写锁 shutdown，双方互等。
 * 给共享 socket 一个发送上限，超时后发送失败并让上层关闭连接。 */
static void 设置发送超时(int 描述符)
{
    struct timeval 超时 = {.tv_sec = 5, .tv_usec = 0};
    (void)setsockopt(描述符, SOL_SOCKET, SO_SNDTIMEO, &超时,
                     sizeof(超时));
}

static int 连接界面套接字(const char *路径, int 超时毫秒)
{
    if (!路径 || !*路径) {
        return -1;
    }
    struct sockaddr_un 地址;
    memset(&地址, 0, sizeof(地址));
    地址.sun_family = AF_UNIX;
    if (strlen(路径) >= sizeof(地址.sun_path)) {
        return -1;
    }
    复制字符串(地址.sun_path, 路径, sizeof(地址.sun_path));
    struct timespec 等待 = {.tv_sec = 0, .tv_nsec = 100000000};
    int 剩余 = 超时毫秒;
    while (剩余 > 0) {
        int 描述符 = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (描述符 >= 0) {
            if (connect(描述符, (struct sockaddr *)&地址, sizeof(地址)) == 0) {
                设置发送超时(描述符);
                return 描述符;
            }
            close(描述符);
        }
        nanosleep(&等待, NULL);
        剩余 -= 100;
    }
    return -1;
}

static bool 请求宿主初始化(const char *方法, const char *参数)
{
    bool 值 = false;
    char *错误文本 = NULL;
    bool 成功 = 调用请求超时(方法, 参数, NULL, &值, &错误文本, 30);
    if (!成功) {
        fprintf(stderr, "host %s failed: %s\n", 方法,
                错误文本 && *错误文本 ? 错误文本 : "no response");
    }
    free(错误文本);
    return 成功 && 值;
}

static bool shell追加引用(ag_buf *命令, const char *值)
{
    if (!缓冲追加字符(命令, '\'')) {
        return false;
    }
    for (const char *游标 = 值; 游标 && *游标; 游标++) {
        if (*游标 == '\'') {
            if (!缓冲追加字符串(命令, "'\\''")) {
                return false;
            }
        } else if (!缓冲追加字符(命令, *游标)) {
            return false;
        }
    }
    return 缓冲追加字符(命令, '\'');
}

/* 一次软件运行一份日志：宿主重启也追加到同一个运行日志，不新建文件。 */
static int 打开宿主日志(const char *日志路径)
{
    int 描述符 = open(日志路径, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (描述符 >= 0) {
        char 时间[64] = {0};
        time_t 现在 = time(NULL);
        struct tm 本地;
        if (localtime_r(&现在, &本地)) {
            strftime(时间, sizeof(时间), "%Y-%m-%d %H:%M:%S", &本地);
        }
        dprintf(描述符, "===== host start %s build=%s parent=%d =====\n",
                时间, AGENT_BUILD_ID, (int)getpid());
    }
    return 描述符;
}

static char *构建宿主启动命令(const char *工作区, const char *主机路径,
                              const char *主机配置路径,
                              const char *控制路径, const char *日志路径)
{
    ag_buf 命令;
    初始化缓冲(&命令);
    bool 成功 =
        缓冲追加字符串(&命令, "cd ") &&
        shell追加引用(&命令, 工作区) &&
        缓冲追加字符串(&命令, "; PLUGIN_HOST_RUNNER=") &&
        shell追加引用(&命令, 主机路径) &&
        缓冲追加字符串(&命令, " /system/bin/setsid ") &&
        shell追加引用(&命令, 主机路径) &&
        缓冲追加字符串(&命令, " --config ") &&
        shell追加引用(&命令, 主机配置路径) &&
        缓冲追加字符串(&命令, " --control ") &&
        shell追加引用(&命令, 控制路径) &&
        缓冲追加字符串(&命令, " >> ") &&
        shell追加引用(&命令, 日志路径) &&
        缓冲追加字符串(&命令, " 2>&1 < /dev/null &");
    if (!成功) {
        释放缓冲(&命令);
        return NULL;
    }
    return 取出缓冲(&命令);
}

static int 通过SU启动root宿主(const char *文件目录, const char *工作区,
                             const char *主机路径,
                             const char *主机配置路径, const char *控制路径,
                             const char *日志路径)
{
    char *命令 = 构建宿主启动命令(工作区, 主机路径, 主机配置路径,
                                  控制路径, 日志路径);
    if (!命令) {
        return -1;
    }
    int 日志描述符 = 打开宿主日志(日志路径);
    pid_t 父进程 = getpid();
    pid_t 子进程 = fork();
    if (子进程 < 0) {
        if (日志描述符 >= 0) close(日志描述符);
        free(命令);
        return -1;
    }
    if (子进程 == 0) {
        (void)setsid();
        if (getppid() != 父进程) {
            _exit(127);
        }
        if (日志描述符 >= 0) {
            dup2(日志描述符, STDOUT_FILENO);
            dup2(日志描述符, STDERR_FILENO);
            if (日志描述符 > 2) close(日志描述符);
        }
        long 最大 = sysconf(_SC_OPEN_MAX);
        if (最大 < 0 || 最大 > 65536) 最大 = 65536;
        for (int 描述符 = 3; 描述符 < 最大; 描述符++) {
            close(描述符);
        }
        chdir(工作区);
        /* AOSP/userdebug 的 su 只接受 `su 0 sh -c`，KernelSU/Magisk 则
         * 接受 `su -c`。用 shell 顺序尝试两种语法，root 宿主在模拟器
         * 和真机上都能启动；$0 作为单个参数传入，避免二次引用。 */
        execl("/system/bin/sh", "sh", "-c",
              "su -c \"$0\" || su 0 sh -c \"$0\"", 命令, (char *)NULL);
        execlp("sh", "sh", "-c",
               "su -c \"$0\" || su 0 sh -c \"$0\"", 命令, (char *)NULL);
        _exit(127);
    }
    if (日志描述符 >= 0) close(日志描述符);
    free(命令);
    char 界面路径[PATH_MAX];
    snprintf(界面路径, sizeof(界面路径), "%s/host-ui.sock", 文件目录);
    (void)子进程;
    return 连接界面套接字(界面路径, 12000);
}

static bool 读取帧描述符(int 描述符, char **输出)
{
    if (!输出) {
        return false;
    }
    *输出 = NULL;
    unsigned char 头[4];
    size_t 已读 = 0;
    while (已读 < sizeof(头)) {
        ssize_t 数量 = recv(描述符, 头 + 已读, sizeof(头) - 已读, 0);
        if (数量 == 0) {
            return false;
        }
        if (数量 < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        已读 += (size_t)数量;
    }
    size_t 长度 = ((size_t)头[0] << 24) | ((size_t)头[1] << 16) |
                  ((size_t)头[2] << 8) | (size_t)头[3];
    if (长度 == 0 || 长度 > 64u * 1024u * 1024u) {
        return false;
    }
    char *文本 = malloc(长度 + 1);
    if (!文本) {
        return false;
    }
    size_t 收到 = 0;
    while (收到 < 长度) {
        ssize_t 数量 = recv(描述符, 文本 + 收到, 长度 - 收到, 0);
        if (数量 <= 0) {
            if (数量 < 0 && errno == EINTR) {
                continue;
            }
            free(文本);
            return false;
        }
        收到 += (size_t)数量;
    }
    文本[长度] = '\0';
    *输出 = 文本;
    return true;
}

/* root 模式 attach 前查询宿主 build id。宿主可能正在跑后台回合，事件帧
 * 会先于 version 回包到达：必须按 id 跳过事件帧，不能把第一帧当回包，
 * 也不能把“没读到回包”当成 build mismatch 去杀宿主。 */
static bool 查询宿主版本(int 描述符, char *输出, size_t 容量)
{
    static atomic_uint_fast64_t 下一请求 = 1;
    uint64_t 标识 = atomic_fetch_add(&下一请求, 1);
    char 请求[160];
    int 请求长度 = snprintf(
        请求, sizeof(请求),
        "{\"id\":%llu,\"method\":\"version\",\"params\":{}}",
        (unsigned long long)标识);
    if (请求长度 <= 0 || (size_t)请求长度 >= sizeof(请求)) {
        return false;
    }
    size_t 长度 = (size_t)请求长度;
    unsigned char 头[4] = {
        (unsigned char)((长度 >> 24) & 0xff),
        (unsigned char)((长度 >> 16) & 0xff),
        (unsigned char)((长度 >> 8) & 0xff),
        (unsigned char)(长度 & 0xff),
    };
    if (!写全部(描述符, 头, sizeof(头)) ||
        !写全部(描述符, 请求, 长度)) {
        return false;
    }
    struct timespec 截止;
    clock_gettime(CLOCK_MONOTONIC, &截止);
    截止.tv_sec += 5;
    for (;;) {
        struct timespec 现在;
        clock_gettime(CLOCK_MONOTONIC, &现在);
        long long 剩余 = (long long)(截止.tv_sec - 现在.tv_sec) * 1000 +
                         (截止.tv_nsec - 现在.tv_nsec) / 1000000;
        if (剩余 <= 0) {
            return false;
        }
        struct pollfd 等待 = {.fd = 描述符, .events = POLLIN};
        if (poll(&等待, 1, (int)剩余) <= 0) {
            return false;
        }
        char *帧 = NULL;
        if (!读取帧描述符(描述符, &帧)) {
            return false;
        }
        yyjson_doc *文档 = yyjson_read(帧, strlen(帧), 0);
        free(帧);
        if (!文档) {
            continue;
        }
        yyjson_val *根 = yyjson_doc_get_root(文档);
        yyjson_val *标识值 = yyjson_obj_get(根, "id");
        uint64_t 回包标识 = 0;
        if (yyjson_is_uint(标识值)) {
            回包标识 = yyjson_get_uint(标识值);
        } else if (yyjson_is_int(标识值)) {
            回包标识 = (uint64_t)yyjson_get_sint(标识值);
        }
        if (回包标识 != 标识) {
            /* 后台 turn 的事件帧/其它响应，继续等本次请求的回复。 */
            yyjson_doc_free(文档);
            continue;
        }
        yyjson_val *版本值 = yyjson_obj_get(根, "result");
        bool 成功 = yyjson_is_str(版本值) && yyjson_get_str(版本值);
        if (成功) {
            复制字符串(输出, yyjson_get_str(版本值), 容量);
        }
        yyjson_doc_free(文档);
        return 成功;
    }
}

static bool 启动子进程(const char *文件目录, const char *库目录,
                        bool 根模式)
{
    char 工作区[PATH_MAX];
    char 主机配置路径[PATH_MAX];
    char 主机路径[PATH_MAX];
    char 日志路径[PATH_MAX];
    char 控制路径[PATH_MAX];
    snprintf(工作区, sizeof(工作区), "%s/workspace", 文件目录);
    snprintf(主机配置路径, sizeof(主机配置路径), "%s/host.json", 文件目录);
    snprintf(主机路径, sizeof(主机路径), "%s/libagent_host_exec.so", 库目录);
    if (状态.运行日志路径[0]) {
        snprintf(日志路径, sizeof(日志路径), "%s", 状态.运行日志路径);
    } else {
        snprintf(日志路径, sizeof(日志路径), "%s/host.log", 文件目录);
    }
    snprintf(控制路径, sizeof(控制路径), "%s/host.sock", 文件目录);
    mkdir(工作区, 0700);

    char *主机配置 = 构造主机配置(文件目录, 库目录, 根模式);
    if (!主机配置) {
        return false;
    }
    ag_error 配置错误;
    清空错误(&配置错误);
    bool 写入成功 = 原子写文件(主机配置路径, 主机配置,
                               strlen(主机配置), &配置错误);
    free(主机配置);
    if (!写入成功) {
        return false;
    }

    if (根模式) {
        char 界面路径[PATH_MAX];
        snprintf(界面路径, sizeof(界面路径), "%s/host-ui.sock", 文件目录);
        int 客户端 = 连接界面套接字(界面路径, 1500);
        bool 已有宿主 = 客户端 >= 0;
        bool 强制重启 = false;
        if (已有宿主) {
            char 版本[64] = {0};
            bool 版本已知 = 查询宿主版本(客户端, 版本, sizeof(版本));
            if (版本已知 && strcmp(版本, AGENT_BUILD_ID) != 0) {
                /* root 宿主跨 APK 更新存活：旧宿主可能加载上一版插件和
                 * UI 组件。只有确认版本不一致才杀掉，且必须先校验 pid
                 * 确实是 Agent 宿主。 */
                fprintf(stderr, "root host build mismatch: got '%s' want '%s'\n",
                        版本, AGENT_BUILD_ID);
                pid_t 旧进程 = 获取对端进程(客户端);
                if (!是Agent宿主进程(旧进程)) {
                    pid_t 文件进程 = 0;
                    旧进程 = 读取宿主PID(文件目录, &文件进程)
                                 ? 文件进程 : 0;
                }
                if (是Agent宿主进程(旧进程)) {
                    kill(旧进程, SIGKILL);
                    for (int 次数 = 0; 次数 < 50 && 进程存在(旧进程);
                         次数++) {
                        usleep(100 * 1000);
                    }
                }
                close(客户端);
                客户端 = -1;
                已有宿主 = false;
                强制重启 = true;
                unlink(界面路径);
            } else if (!版本已知) {
                /* 版本查询超时/被后台事件挤占：不能据此认定宿主损坏。
                 * 保留现有宿主继续 attach，避免误杀正在跑回合的实例。 */
                fprintf(stderr,
                        "root host version probe timed out; keeping existing host\n");
            }
        }
        if (!已有宿主) {
            pid_t 已有进程 = 0;
            bool 进程仍在 = !强制重启 &&
                            读取宿主PID(文件目录, &已有进程) &&
                            进程存在(已有进程);
            if (!进程仍在) {
                客户端 = 通过SU启动root宿主(文件目录, 工作区, 主机路径,
                                             主机配置路径, 控制路径,
                                             日志路径);
                if (客户端 < 0) {
                    return false;
                }
            }
            if (客户端 < 0) {
                客户端 = 连接界面套接字(界面路径, 30000);
            }
        }
        if (客户端 < 0) {
            return false;
        }
        状态.套接字 = 客户端;
        状态.子进程 = 0;
        状态.根模式 = true;
        atomic_store(&状态.运行中, true);
        if (pthread_create(&状态.读线程, NULL, 读线程入口, NULL) != 0) {
            停止子进程();
            return false;
        }
        for (size_t 索引 = 0; 索引 < 回调通道数量; 索引++) {
            if (pthread_create(&状态.通道[索引].线程, NULL, 回调线程入口,
                               &状态.通道[索引]) != 0) {
                停止子进程();
                return false;
            }
        }
        char *参数 = 构造两键参数("directory", 文件目录,
                                  "workspace", 工作区);
        bool 成功 = 参数 &&
                    请求宿主初始化(已有宿主 ? "attach" : "init", 参数);
        free(参数);
        if (!成功) {
            停止子进程();
            return false;
        }
        return true;
    }

    char 界面路径[PATH_MAX];
    snprintf(界面路径, sizeof(界面路径), "%s/agent-ui.sock", 文件目录);
    回收旧宿主进程(文件目录);
    unlink(界面路径);
    /* 上一次前台服务/宿主被强制停止时可能留下控制套接字，新宿主
     * bind 会失败；普通模式的宿主随 App 进程退出，这里可以安全清理。 */
    unlink(控制路径);
    int 监听 = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (监听 < 0) {
        return false;
    }
    struct sockaddr_un 界面地址;
    memset(&界面地址, 0, sizeof(界面地址));
    界面地址.sun_family = AF_UNIX;
    if (strlen(界面路径) >= sizeof(界面地址.sun_path)) {
        close(监听);
        return false;
    }
    复制字符串(界面地址.sun_path, 界面路径, sizeof(界面地址.sun_path));
    if (bind(监听, (struct sockaddr *)&界面地址, sizeof(界面地址)) != 0 ||
        listen(监听, 1) != 0) {
        close(监听);
        unlink(界面路径);
        return false;
    }
    chmod(界面路径, 0600);
    setenv("AGENT_UI_SOCKET", 界面路径, 1);
    setenv("AGENT_APP_DATA_DIR", 文件目录, 1);
    /* 新宿主用 --plugin-runner 启动独立 runner；Android 上宿主可执行文件
     * 名为 libagent_host_exec.so，不是 plugin_host，必须显式指向自身。 */
    setenv("PLUGIN_HOST_RUNNER", 主机路径, 1);

    int 日志描述符 = 打开宿主日志(日志路径);
    pid_t 父进程 = getpid();
    pid_t 子进程 = fork();
    if (子进程 < 0) {
        close(监听);
        unlink(界面路径);
        if (日志描述符 >= 0) close(日志描述符);
        return false;
    }
    if (子进程 == 0) {
        /* 不要用 PR_SET_PDEATHSIG：它是按“创建子进程的线程”算的，
         * nativeInit 现在跑在临时后台线程里，线程退出会把宿主 SIGKILL。
         * 非 root 宿主在 App 退出时由 UI socket EOF 自然结束。 */
        if (getppid() != 父进程) {
            _exit(127);
        }
        close(监听);
        if (日志描述符 >= 0) {
            dup2(日志描述符, STDOUT_FILENO);
            dup2(日志描述符, STDERR_FILENO);
            if (日志描述符 > 2) {
                close(日志描述符);
            }
        }
        long 最大 = sysconf(_SC_OPEN_MAX);
        if (最大 < 0 || 最大 > 65536) {
            最大 = 65536;
        }
        for (int 描述符 = 3; 描述符 < 最大; 描述符++) {
            close(描述符);
        }
        chdir(工作区);
        execl(主机路径, 主机路径, "--config", 主机配置路径,
              "--control", 控制路径, (char *)NULL);
        _exit(127);
    }
    if (日志描述符 >= 0) {
        close(日志描述符);
    }
    struct pollfd 等待 = {.fd = 监听, .events = POLLIN};
    int 就绪 = poll(&等待, 1, 30000);
    int 客户端 = -1;
    if (就绪 > 0 && (等待.revents & POLLIN)) {
        客户端 = accept4(监听, NULL, NULL, SOCK_CLOEXEC);
    }
    close(监听);
    unlink(界面路径);
    if (客户端 < 0) {
        int 状态码 = 0;
        kill(子进程, SIGKILL);
        waitpid(子进程, &状态码, 0);
        return false;
    }
    状态.套接字 = 客户端;
    设置发送超时(客户端);
    状态.子进程 = 子进程;
    atomic_store(&状态.运行中, true);
    if (pthread_create(&状态.读线程, NULL, 读线程入口, NULL) != 0) {
        停止子进程();
        return false;
    }
    for (size_t 索引 = 0; 索引 < 回调通道数量; 索引++) {
        if (pthread_create(&状态.通道[索引].线程, NULL, 回调线程入口,
                           &状态.通道[索引]) != 0) {
            停止子进程();
            return false;
        }
    }
    char *参数 = 构造两键参数("directory", 文件目录,
                              "workspace", 工作区);
    bool 成功 = 参数 && 请求宿主初始化("init", 参数);
    free(参数);
    if (!成功) {
        停止子进程();
        return false;
    }
    return true;
}

static void 注册界面插件(void)
{
    if (!状态.界面宿主类 || !状态.界面注册方法) {
        return;
    }
    char *JSON = 请求字符串超时("ui_components", "{}", 3);
    if (!JSON) {
        return;
    }
    yyjson_doc *文档 = yyjson_read(JSON, strlen(JSON), 0);
    free(JSON);
    if (!文档) {
        return;
    }
    bool 需要分离 = false;
    JNIEnv *环境 = 取环境(&需要分离);
    if (!环境) {
        yyjson_doc_free(文档);
        return;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (yyjson_is_arr(根)) {
        size_t 数量 = yyjson_arr_size(根);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_val *项 = yyjson_arr_get(根, 索引);
            const char *标识 = yyjson_get_str(yyjson_obj_get(项, "id"));
            const char *类名 = yyjson_get_str(yyjson_obj_get(项, "class"));
            const char *槽位 = yyjson_get_str(yyjson_obj_get(项, "slot"));
            if (!标识 || !类名 || !槽位) {
                continue;
            }
            jstring 标识文本 = (*环境)->NewStringUTF(环境, 标识);
            jstring 类名文本 = (*环境)->NewStringUTF(环境, 类名);
            jstring 槽位文本 = (*环境)->NewStringUTF(环境, 槽位);
            if (标识文本 && 类名文本 && 槽位文本) {
                (*环境)->CallStaticVoidMethod(
                    环境, 状态.界面宿主类, 状态.界面注册方法,
                    标识文本, 类名文本, 槽位文本);
            }
            if ((*环境)->ExceptionCheck(环境)) {
                (*环境)->ExceptionClear(环境);
            }
            if (标识文本) (*环境)->DeleteLocalRef(环境, 标识文本);
            if (类名文本) (*环境)->DeleteLocalRef(环境, 类名文本);
            if (槽位文本) (*环境)->DeleteLocalRef(环境, 槽位文本);
        }
    }
    yyjson_doc_free(文档);
    if (需要分离) {
        (*状态.虚拟机)->DetachCurrentThread(状态.虚拟机);
    }
}

/* ---------- JNI 方法 ---------- */

static void 关闭内部(JNIEnv *环境, jclass 类);

static jboolean 初始化内部(JNIEnv *环境, jclass 类,
                          jstring 目录参数, jobject 回调,
                          jboolean 根模式)
{
    (void)类;
    if (atomic_load(&状态.已初始化)) {
        if (atomic_load(&状态.运行中)) {
            return JNI_TRUE;
        }
        /* 宿主进程已退出：清掉旧 JNI 引用和残留状态，走重新初始化。 */
        关闭内部(环境, 类);
    }
    if (!环境 || !目录参数 || !回调) {
        return JNI_FALSE;
    }
    重置状态字段();
    if (!锁已就绪) {
        if (pthread_mutex_init(&状态.写锁, NULL) != 0 ||
            pthread_mutex_init(&状态.响应锁, NULL) != 0 ||
            pthread_cond_init(&状态.响应条件, NULL) != 0 ||
            pthread_mutex_init(&状态.事件锁, NULL) != 0) {
            return JNI_FALSE;
        }
        for (size_t 索引 = 0; 索引 < 回调通道数量; 索引++) {
            if (pthread_mutex_init(&状态.通道[索引].锁, NULL) != 0 ||
                pthread_cond_init(&状态.通道[索引].条件, NULL) != 0) {
                return JNI_FALSE;
            }
        }
        锁已就绪 = true;
    }
    if ((*环境)->GetJavaVM(环境, &状态.虚拟机) != JNI_OK) {
        return JNI_FALSE;
    }
    状态.回调 = (*环境)->NewGlobalRef(环境, 回调);
    if (!状态.回调) {
        return JNI_FALSE;
    }
    jclass 回调类 = (*环境)->GetObjectClass(环境, 回调);
    状态.事件方法 = (*环境)->GetMethodID(
        环境, 回调类, "onEvent", "(Ljava/lang/String;)V");
    状态.授权方法 = (*环境)->GetMethodID(
        环境, 回调类, "onPermission",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)"
        "Ljava/lang/String;");
    状态.提问方法 = (*环境)->GetMethodID(
        环境, 回调类, "onAskUser",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;"
        "Ljava/lang/String;Z)Ljava/lang/String;");
    (*环境)->DeleteLocalRef(环境, 回调类);
    if (!状态.事件方法 || !状态.授权方法) {
        return JNI_FALSE;
    }
    jclass 字符串类 = (*环境)->FindClass(环境, "java/lang/String");
    if (字符串类) {
        jmethodID 构造 = (*环境)->GetMethodID(
            环境, 字符串类, "<init>", "([BLjava/lang/String;)V");
        jstring 字符集 = (*环境)->NewStringUTF(环境, "UTF-8");
        if (构造 && 字符集) {
            状态.字符串类 =
                (jclass)(*环境)->NewGlobalRef(环境, 字符串类);
            状态.UTF8字符集 =
                (jstring)(*环境)->NewGlobalRef(环境, 字符集);
            状态.字符串构造 = 构造;
        }
        if (字符集) {
            (*环境)->DeleteLocalRef(环境, 字符集);
        }
        (*环境)->DeleteLocalRef(环境, 字符串类);
    }
    if ((*环境)->ExceptionCheck(环境)) {
        (*环境)->ExceptionClear(环境);
    }
    jclass 界面类 = (*环境)->FindClass(
        环境, "dev/androidagent/AndroidUiHost");
    if (界面类) {
        状态.界面注册方法 = (*环境)->GetStaticMethodID(
            环境, 界面类, "register",
            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V");
        if (状态.界面注册方法) {
            状态.界面宿主类 = (*环境)->NewGlobalRef(环境, 界面类);
        }
        (*环境)->DeleteLocalRef(环境, 界面类);
    }
    if ((*环境)->ExceptionCheck(环境)) {
        (*环境)->ExceptionClear(环境);
    }
    jclass 设备类 = (*环境)->FindClass(
        环境, "dev/androidagent/DeviceControl");
    if (设备类) {
        状态.设备控制方法 = (*环境)->GetStaticMethodID(
            环境, 设备类, "handle",
            "(Ljava/lang/String;)Ljava/lang/String;");
        if (状态.设备控制方法) {
            状态.设备控制类 = (*环境)->NewGlobalRef(环境, 设备类);
        }
        (*环境)->DeleteLocalRef(环境, 设备类);
    }
    if ((*环境)->ExceptionCheck(环境)) {
        (*环境)->ExceptionClear(环境);
    }
    jclass 后控类 = (*环境)->FindClass(
        环境, "dev/androidagent/BackgroundControl");
    if (后控类) {
        状态.后台控制方法 = (*环境)->GetStaticMethodID(
            环境, 后控类, "handle",
            "(Ljava/lang/String;)Ljava/lang/String;");
        if (状态.后台控制方法) {
            状态.后台控制类 = (*环境)->NewGlobalRef(环境, 后控类);
        }
        (*环境)->DeleteLocalRef(环境, 后控类);
    }
    if ((*环境)->ExceptionCheck(环境)) {
        (*环境)->ExceptionClear(环境);
    }
    jclass 浏览类 = (*环境)->FindClass(
        环境, "dev/androidagent/BrowserControl");
    if (浏览类) {
        状态.浏览器控制方法 = (*环境)->GetStaticMethodID(
            环境, 浏览类, "handle",
            "(Ljava/lang/String;)Ljava/lang/String;");
        if (状态.浏览器控制方法) {
            状态.浏览器控制类 = (*环境)->NewGlobalRef(环境, 浏览类);
        }
        (*环境)->DeleteLocalRef(环境, 浏览类);
    }
    if ((*环境)->ExceptionCheck(环境)) {
        (*环境)->ExceptionClear(环境);
    }
    char *文件目录 = 取Java字符串(环境, 目录参数);
    if (!文件目录) {
        return JNI_FALSE;
    }
    Dl_info 自身信息;
    char 库目录[PATH_MAX];
    库目录[0] = '\0';
    if (dladdr((void *)&初始化内部, &自身信息) &&
        自身信息.dli_fname) {
        snprintf(库目录, sizeof(库目录), "%s", 自身信息.dli_fname);
        char *斜杠 = strrchr(库目录, '/');
        if (斜杠) {
            *斜杠 = '\0';
        }
    }
    bool 成功 = 库目录[0] &&
                启动子进程(文件目录, 库目录, 根模式 == JNI_TRUE);
    free(文件目录);
    if (!成功) {
        停止子进程();
        return JNI_FALSE;
    }
    注册界面插件();
    atomic_store(&状态.已初始化, true);
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeInit(JNIEnv *环境, jclass 类,
                                              jstring 目录参数,
                                              jobject 回调,
                                              jboolean 根模式)
{
    pthread_mutex_lock(&生命周期锁);
    jboolean 结果 = 初始化内部(环境, 类, 目录参数, 回调, 根模式);
    pthread_mutex_unlock(&生命周期锁);
    return 结果;
}

JNIEXPORT void JNICALL
Java_dev_androidagent_AgentBridge_nativeSetRunLogPath(JNIEnv *环境, jclass 类,
                                                       jstring 路径参数)
{
    (void)类;
    char *路径 = 取Java字符串(环境, 路径参数);
    if (!路径) {
        return;
    }
    复制字符串(状态.运行日志路径, 路径, sizeof(状态.运行日志路径));
    free(路径);
}

JNIEXPORT void JNICALL
Java_dev_androidagent_AgentBridge_nativePump(JNIEnv *环境, jclass 类)
{
    (void)类;
    pthread_mutex_lock(&生命周期锁);
    if (!环境 || !状态.回调 || !状态.事件方法 ||
        !atomic_load(&状态.已初始化)) {
        pthread_mutex_unlock(&生命周期锁);
        return;
    }
    for (;;) {
        事件节点 *节点 = NULL;
        pthread_mutex_lock(&状态.事件锁);
        节点 = 状态.事件头;
        if (节点) {
            状态.事件头 = 节点->下一个;
            if (!状态.事件头) {
                状态.事件尾 = NULL;
            }
        }
        pthread_mutex_unlock(&状态.事件锁);
        if (!节点) {
            break;
        }
        jstring 文本 = 新建Java字符串(环境,
                                     节点->JSON ? 节点->JSON : "");
        if (文本) {
            (*环境)->CallVoidMethod(环境, 状态.回调, 状态.事件方法, 文本);
            (*环境)->DeleteLocalRef(环境, 文本);
        }
        if ((*环境)->ExceptionCheck(环境)) {
            (*环境)->ExceptionClear(环境);
        }
        free(节点->JSON);
        free(节点);
    }
    pthread_mutex_unlock(&生命周期锁);
}

static jboolean 启动回合(JNIEnv *环境, jstring 文本参数,
                          jstring 附件参数)
{
    if (!环境 || !文本参数) {
        return JNI_FALSE;
    }
    char *文本 = 取Java字符串(环境, 文本参数);
    if (!文本) {
        return JNI_FALSE;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        free(文本);
        return JNI_FALSE;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "text", 文本);
    free(文本);
    if (附件参数) {
        char *附件JSON = 取Java字符串(环境, 附件参数);
        if (附件JSON) {
            yyjson_doc *附件文档 = yyjson_read(
                附件JSON, strlen(附件JSON), 0);
            if (附件文档) {
                yyjson_val *附件根 = yyjson_doc_get_root(附件文档);
                yyjson_val *数组 = yyjson_is_arr(附件根)
                                       ? 附件根
                                       : yyjson_obj_get(附件根, "items");
                if (yyjson_is_arr(数组)) {
                    yyjson_mut_val *副本 = yyjson_val_mut_copy(文档, 数组);
                    if (副本) {
                        yyjson_mut_obj_add_val(文档, 根, "attachments", 副本);
                    }
                }
                yyjson_doc_free(附件文档);
            }
            free(附件JSON);
        }
    }
    size_t 长度 = 0;
    char *参数 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!参数) {
        return JNI_FALSE;
    }
    bool 成功 = 请求布尔("send", 参数);
    free(参数);
    return 成功 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeSend(JNIEnv *环境, jclass 类,
                                              jstring 文本参数)
{
    (void)类;
    return 启动回合(环境, 文本参数, NULL);
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeSendWithAttachments(
    JNIEnv *环境, jclass 类, jstring 文本参数, jstring 附件参数)
{
    (void)类;
    return 启动回合(环境, 文本参数, 附件参数);
}

JNIEXPORT void JNICALL
Java_dev_androidagent_AgentBridge_nativeCancel(JNIEnv *环境, jclass 类)
{
    (void)环境;
    (void)类;
    /* 取消/状态查询在 UI 线程上调用，宿主忙时不能等满 120 秒。 */
    (void)请求布尔超时("cancel", "{}", 2);
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeBusy(JNIEnv *环境, jclass 类)
{
    (void)环境;
    (void)类;
    return 请求布尔超时("busy", "{}", 2) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeSessionRunning(JNIEnv *环境,
                                                        jclass 类,
                                                        jstring 标识参数)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    if (!标识) {
        return JNI_FALSE;
    }
    char *参数 = 构造参数文本("id", 标识);
    free(标识);
    bool 运行 = 参数 && 请求布尔超时("session_running", 参数, 2);
    free(参数);
    return 运行 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeSetWorkspace(JNIEnv *环境, jclass 类,
                                                      jstring 路径参数)
{
    (void)类;
    char *路径 = 取Java字符串(环境, 路径参数);
    if (!路径) {
        return JNI_FALSE;
    }
    char *参数 = 构造参数文本("path", 路径);
    free(路径);
    bool 成功 = 参数 && 请求布尔超时("set_workspace", 参数, 3);
    free(参数);
    return 成功 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeWorkspaceInfo(JNIEnv *环境, jclass 类)
{
    (void)类;
    char *JSON = 请求字符串超时("workspace_info", "{}", 3);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeNewChat(JNIEnv *环境, jclass 类)
{
    (void)环境;
    (void)类;
    return 请求布尔超时("new_chat", "{}", 3) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeDropLastTurn(JNIEnv *环境, jclass 类,
                                                     jstring 跳过参数)
{
    (void)类;
    char *跳过 = 取Java字符串(环境, 跳过参数);
    char *参数 = 构造参数文本("skip", 跳过 ? 跳过 : "");
    free(跳过);
    bool 成功 = 参数 && 请求布尔超时("drop_last_turn", 参数, 4);
    free(参数);
    return 成功 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeOpenSession(JNIEnv *环境, jclass 类,
                                                     jstring 标识参数)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    char *参数 = 构造参数文本("id", 标识 ? 标识 : "");
    free(标识);
    bool 成功 = 参数 && 请求布尔超时("open_session", 参数, 3);
    free(参数);
    return 成功 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeDeleteSession(JNIEnv *环境, jclass 类,
                                                      jstring 标识参数)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    char *参数 = 构造参数文本("id", 标识 ? 标识 : "");
    free(标识);
    bool 成功 = 参数 && 请求布尔超时("delete_session", 参数, 3);
    free(参数);
    return 成功 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeRenameSession(JNIEnv *环境, jclass 类,
                                                      jstring 标识参数,
                                                      jstring 标题参数)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    char *标题 = 取Java字符串(环境, 标题参数);
    char *参数 = 构造两键参数("id", 标识 ? 标识 : "",
                              "title", 标题 ? 标题 : "");
    free(标识);
    free(标题);
    bool 成功 = 参数 && 请求布尔超时("rename_session", 参数, 3);
    free(参数);
    return 成功 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeCurrentSession(JNIEnv *环境,
                                                       jclass 类)
{
    (void)类;
    char *JSON = 请求字符串超时("current_session", "{}", 3);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeHistory(JNIEnv *环境, jclass 类)
{
    (void)类;
    char *JSON = 请求字符串超时("history", "{}", 30);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeConfig(JNIEnv *环境, jclass 类)
{
    (void)类;
    char *JSON = 请求字符串超时("config", "{}", 10);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeReasoningOptions(
    JNIEnv *环境, jclass 类, jstring 提供者参数, jstring 模型参数,
    jstring 地址参数)
{
    (void)类;
    char *提供者 = 取Java字符串(环境, 提供者参数);
    char *模型 = 取Java字符串(环境, 模型参数);
    char *地址 = 取Java字符串(环境, 地址参数);
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    char *参数 = NULL;
    if (文档) {
        yyjson_mut_val *根 = yyjson_mut_obj(文档);
        yyjson_mut_doc_set_root(文档, 根);
        if (提供者) {
            yyjson_mut_obj_add_strcpy(文档, 根, "provider", 提供者);
        }
        if (模型) {
            yyjson_mut_obj_add_strcpy(文档, 根, "model", 模型);
        }
        if (地址) {
            yyjson_mut_obj_add_strcpy(文档, 根, "base_url", 地址);
        }
        size_t 长度 = 0;
        参数 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
        yyjson_mut_doc_free(文档);
    }
    free(提供者);
    free(模型);
    free(地址);
    if (!参数) {
        return NULL;
    }
    char *JSON = 请求字符串超时("reasoning_options", 参数, 3);
    free(参数);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativePlugins(JNIEnv *环境, jclass 类)
{
    (void)类;
    char *JSON = 请求字符串超时("plugins", "{}", 10);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

static char *构造控制错误JSON(const char *消息)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_bool(文档, 根, "ok", false);
    yyjson_mut_obj_add_strcpy(
        文档, 根, "error",
        消息 && *消息 ? 消息 : "host control request failed");
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    return JSON;
}

/* 插件变更通过 frontend.android 的 Agent 适配层调用宿主管理扩展点；
 * 最新宿主把管理方法提交到独立管理协程，因此可以等待 runner 启停。 */
static char *请求插件开关结果(const char *标识, bool 启用)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return 构造控制错误JSON("out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "id", 标识);
    yyjson_mut_obj_add_bool(文档, 根, "enabled", 启用);
    size_t 长度 = 0;
    char *参数 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!参数) {
        return 构造控制错误JSON("out of memory");
    }
    char *JSON = 请求字符串超时("set_plugin_enabled_result", 参数, 15);
    free(参数);
    if (!JSON) {
        return 构造控制错误JSON("plugin management request failed");
    }
    return JSON;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeSetPluginEnabled(
    JNIEnv *环境, jclass 类, jstring 标识参数, jboolean 启用)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    if (!标识) {
        return JNI_FALSE;
    }
    char *JSON = 请求插件开关结果(标识, 启用 == JNI_TRUE);
    bool 成功 = false;
    if (JSON) {
        yyjson_doc *文档 = yyjson_read(JSON, strlen(JSON), 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            yyjson_val *值 = yyjson_obj_get(根, "ok");
            成功 = yyjson_is_bool(值) && yyjson_get_bool(值);
            yyjson_doc_free(文档);
        }
        free(JSON);
    }
    free(标识);
    return 成功 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativePluginSetEnabledResult(
    JNIEnv *环境, jclass 类, jstring 标识参数, jboolean 启用)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    if (!标识) {
        return NULL;
    }
    char *JSON = 请求插件开关结果(标识, 启用 == JNI_TRUE);
    free(标识);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativePluginConfig(
    JNIEnv *环境, jclass 类, jstring 标识参数, jstring 配置参数)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    char *配置文本 = 取Java字符串(环境, 配置参数);
    if (!标识) {
        free(配置文本);
        return NULL;
    }
    const char *文本 = 配置文本 && *配置文本 ? 配置文本 : "{}";
    yyjson_doc *配置文档 = yyjson_read(文本, strlen(文本), 0);
    yyjson_val *配置根 = 配置文档 ? yyjson_doc_get_root(配置文档) : NULL;
    char *JSON = NULL;
    if (配置文档 && yyjson_is_obj(配置根)) {
        yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *根 = 文档 ? yyjson_mut_obj(文档) : NULL;
        yyjson_mut_val *副本 = 文档
            ? yyjson_val_mut_copy(文档, 配置根) : NULL;
        if (文档 && 根 && 副本 &&
            yyjson_mut_obj_add_strcpy(文档, 根, "id", 标识) &&
            yyjson_mut_obj_add_val(文档, 根, "config", 副本)) {
            yyjson_mut_doc_set_root(文档, 根);
            size_t 长度 = 0;
            char *参数 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG,
                                          &长度);
            if (参数) {
                JSON = 请求字符串超时("reload_plugin_result", 参数, 15);
                free(参数);
            }
        }
        if (文档) {
            yyjson_mut_doc_free(文档);
        }
    }
    if (配置文档) {
        yyjson_doc_free(配置文档);
    }
    free(配置文本);
    free(标识);
    if (!JSON) {
        JSON = 构造控制错误JSON("plugin config request failed");
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativePluginConfigGet(
    JNIEnv *环境, jclass 类, jstring 标识参数)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    if (!标识) {
        return NULL;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *根 = 文档 ? yyjson_mut_obj(文档) : NULL;
    char *JSON = NULL;
    if (文档 && 根 && yyjson_mut_obj_add_strcpy(文档, 根, "id", 标识)) {
        yyjson_mut_doc_set_root(文档, 根);
        size_t 长度 = 0;
        char *参数 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
        if (参数) {
            JSON = 请求字符串超时("plugin_config_result", 参数, 10);
            free(参数);
        }
    }
    if (文档) {
        yyjson_mut_doc_free(文档);
    }
    free(标识);
    if (!JSON) {
        JSON = 构造控制错误JSON("plugin config query failed");
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeSessionModel(JNIEnv *环境, jclass 类,
                                                     jstring 标识参数)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    if (!标识) {
        return NULL;
    }
    char *参数 = 构造参数文本("id", 标识);
    free(标识);
    char *JSON = 参数 ? 请求字符串超时("session_model", 参数, 3) : NULL;
    free(参数);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeSetSessionModel(
    JNIEnv *环境, jclass 类, jstring 标识参数, jstring 档案参数,
    jstring 思考参数)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    char *档案 = 取Java字符串(环境, 档案参数);
    char *思考 = 取Java字符串(环境, 思考参数);
    if (!标识 || !档案) {
        free(标识);
        free(档案);
        free(思考);
        return JNI_FALSE;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        free(标识);
        free(档案);
        free(思考);
        return JNI_FALSE;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "id", 标识);
    yyjson_mut_obj_add_strcpy(文档, 根, "profile", 档案);
    if (思考 && *思考) {
        yyjson_mut_obj_add_strcpy(文档, 根, "reasoning_effort", 思考);
    }
    free(标识);
    free(档案);
    free(思考);
    size_t 长度 = 0;
    char *参数 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!参数) {
        return JNI_FALSE;
    }
    bool 成功 = 请求布尔超时("set_session_model", 参数, 3);
    free(参数);
    return 成功 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeJobs(JNIEnv *环境, jclass 类)
{
    (void)类;
    char *JSON = 请求字符串超时("jobs", "{}", 3);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeToolTasks(JNIEnv *环境, jclass 类)
{
    (void)类;
    char *JSON = 请求字符串超时("tool_tasks", "{}", 3);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeJobOutput(JNIEnv *环境, jclass 类,
                                                  jstring 标识参数,
                                                  jlong 偏移参数)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    if (!标识) {
        return NULL;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        free(标识);
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "id", 标识);
    yyjson_mut_obj_add_int(文档, 根, "offset", 偏移参数);
    free(标识);
    size_t 长度 = 0;
    char *参数 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!参数) {
        return NULL;
    }
    char *JSON = 请求字符串超时("job_output", 参数, 3);
    free(参数);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeJobKill(JNIEnv *环境, jclass 类,
                                                jstring 标识参数)
{
    (void)类;
    char *标识 = 取Java字符串(环境, 标识参数);
    char *参数 = 构造参数文本("id", 标识 ? 标识 : "");
    free(标识);
    bool 成功 = 参数 && 请求布尔超时("job_kill", 参数, 3);
    free(参数);
    return 成功 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeCommand(JNIEnv *环境, jclass 类,
                                                 jstring 名称参数,
                                                 jstring 参数参数)
{
    (void)类;
    char *名称 = 取Java字符串(环境, 名称参数);
    char *参数文本 = 取Java字符串(环境, 参数参数);
    if (!名称) {
        free(参数文本);
        return NULL;
    }
    char *参数 = 构造两键参数("name", 名称, "args", 参数文本);
    free(名称);
    free(参数文本);
    char *JSON = 参数 ? 请求字符串超时("command", 参数, 3) : NULL;
    free(参数);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativePidAlive(JNIEnv *环境, jclass 类,
                                                  jlong 进程)
{
    (void)环境;
    (void)类;
    if (进程 <= 1) {
        return JNI_FALSE;
    }
    if (kill((pid_t)进程, 0) == 0) {
        return JNI_TRUE;
    }
    return errno == EPERM ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeInitialized(JNIEnv *环境, jclass 类)
{
    (void)环境;
    (void)类;
    return (atomic_load(&状态.已初始化) &&
            atomic_load(&状态.运行中))
               ? JNI_TRUE : JNI_FALSE;
}

static jstring 设备工具请求(JNIEnv *环境, jstring 工具参数,
                           jstring 参数参数, int 超时秒)
{
    char *工具 = 取Java字符串(环境, 工具参数);
    char *参数文本 = 取Java字符串(环境, 参数参数);
    if (!工具) {
        free(参数文本);
        return NULL;
    }
    char *参数 = 构造两键参数("tool", 工具, "args", 参数文本);
    free(工具);
    free(参数文本);
    char *JSON = 参数 ? 请求字符串超时("device_tool", 参数, 超时秒) : NULL;
    free(参数);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeDeviceTool(JNIEnv *环境, jclass 类,
                                                    jstring 工具参数,
                                                    jstring 参数参数)
{
    (void)类;
    return 设备工具请求(环境, 工具参数, 参数参数, 120);
}

/* 设置页的状态查询（device_permissions/device_adb_status 等）只需要读缓存，
 * 不能因为某个长工具占住 tools.device 就把设置页卡到 120 秒。 */
JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeDeviceToolTimeout(
    JNIEnv *环境, jclass 类, jstring 工具参数, jstring 参数参数,
    jint 超时秒)
{
    (void)类;
    int 秒 = 超时秒 > 0 ? (int)超时秒 : 120;
    if (秒 > 120) {
        秒 = 120;
    }
    return 设备工具请求(环境, 工具参数, 参数参数, 秒);
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeList(JNIEnv *环境, jclass 类,
                                              jstring 类型参数)
{
    (void)类;
    char *类型 = 取Java字符串(环境, 类型参数);
    char *参数 = 构造参数文本("kind", 类型 ? 类型 : "sessions");
    free(类型);
    char *JSON = 参数 ? 请求字符串超时("list", 参数, 30) : NULL;
    free(参数);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jstring JNICALL
Java_dev_androidagent_AgentBridge_nativeWorkspaceSessions(JNIEnv *环境,
                                                          jclass 类,
                                                          jstring 路径参数)
{
    (void)类;
    char *路径 = 取Java字符串(环境, 路径参数);
    char *参数 = 构造参数文本("path", 路径 ? 路径 : "");
    free(路径);
    char *JSON = 参数 ? 请求字符串超时("workspace_sessions", 参数, 30) : NULL;
    free(参数);
    if (!JSON) {
        return NULL;
    }
    jstring 结果 = 新建Java字符串(环境, JSON);
    free(JSON);
    return 结果;
}

JNIEXPORT jboolean JNICALL
Java_dev_androidagent_AgentBridge_nativeApplyConfig(JNIEnv *环境, jclass 类,
                                                     jstring JSON参数)
{
    (void)类;
    char *JSON = 取Java字符串(环境, JSON参数);
    if (!JSON) {
        return JNI_FALSE;
    }
    char *参数 = 构造参数文本("json", JSON);
    free(JSON);
    bool 成功 = 参数 && 请求布尔超时("apply_config", 参数, 4);
    free(参数);
    return 成功 ? JNI_TRUE : JNI_FALSE;
}

static void 关闭内部(JNIEnv *环境, jclass 类)
{
    (void)类;
    if (!atomic_load(&状态.已初始化)) {
        return;
    }
    (void)发送文本("{\"id\":0,\"method\":\"shutdown\",\"params\":{}}");
    停止子进程();
    pthread_mutex_lock(&状态.事件锁);
    for (事件节点 *节点 = 状态.事件头; 节点;) {
        事件节点 *下一个 = 节点->下一个;
        free(节点->JSON);
        free(节点);
        节点 = 下一个;
    }
    状态.事件头 = NULL;
    状态.事件尾 = NULL;
    pthread_mutex_unlock(&状态.事件锁);
    for (size_t 索引 = 0; 索引 < 回调通道数量; 索引++) {
        回调通道 *通道 = &状态.通道[索引];
        pthread_mutex_lock(&通道->锁);
        for (回调任务 *任务 = 通道->头; 任务;) {
            回调任务 *下一个 = 任务->下一个;
            free(任务->会话);
            free(任务->甲);
            free(任务->乙);
            free(任务->丙);
            free(任务);
            任务 = 下一个;
        }
        通道->头 = NULL;
        通道->尾 = NULL;
        pthread_mutex_unlock(&通道->锁);
    }
    pthread_mutex_lock(&状态.响应锁);
    if (atomic_load(&活动响应) == 0) {
        for (待响应 *项 = 状态.响应列表; 项;) {
            待响应 *下一个 = 项->下一个;
            free(项->结果);
            free(项->错误);
            free(项);
            项 = 下一个;
        }
        状态.响应列表 = NULL;
    } else {
        /* 仍有调用线程没有完成注销。宁可泄漏几个小对象，也不能 free
         * 它们正在读的 待响应。 */
        fprintf(stderr, "agent bridge shutdown: %d response(s) still active\n",
                atomic_load(&活动响应));
    }
    pthread_mutex_unlock(&状态.响应锁);
    if (状态.界面宿主类) {
        (*环境)->DeleteGlobalRef(环境, 状态.界面宿主类);
        状态.界面宿主类 = NULL;
    }
    if (状态.设备控制类) {
        (*环境)->DeleteGlobalRef(环境, 状态.设备控制类);
        状态.设备控制类 = NULL;
        状态.设备控制方法 = NULL;
    }
    if (状态.后台控制类) {
        (*环境)->DeleteGlobalRef(环境, 状态.后台控制类);
        状态.后台控制类 = NULL;
        状态.后台控制方法 = NULL;
    }
    if (状态.浏览器控制类) {
        (*环境)->DeleteGlobalRef(环境, 状态.浏览器控制类);
        状态.浏览器控制类 = NULL;
        状态.浏览器控制方法 = NULL;
    }
    if (状态.字符串类) {
        (*环境)->DeleteGlobalRef(环境, 状态.字符串类);
        状态.字符串类 = NULL;
        状态.字符串构造 = NULL;
    }
    if (状态.UTF8字符集) {
        (*环境)->DeleteGlobalRef(环境, 状态.UTF8字符集);
        状态.UTF8字符集 = NULL;
    }
    if (状态.回调) {
        (*环境)->DeleteGlobalRef(环境, 状态.回调);
        状态.回调 = NULL;
    }
    /* 锁只初始化一次、进程内复用，不在这里销毁：nativePump/nativeSend
     * 可能仍在别的线程上，销毁会造成 use-after-destroy。 */
    atomic_store(&状态.已初始化, false);
}

JNIEXPORT void JNICALL
Java_dev_androidagent_AgentBridge_nativeShutdown(JNIEnv *环境, jclass 类)
{
    pthread_mutex_lock(&生命周期锁);
    关闭内部(环境, 类);
    pthread_mutex_unlock(&生命周期锁);
}
