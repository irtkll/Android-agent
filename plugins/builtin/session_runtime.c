#include "agent/session_runtime.h"

#include "agent/kernel.h"
#include "插件宿主/util.h"
#include "domain.h"
#include "agent/runtime.h"
#include "agent/workspace.h"
#include "agent_steer.h"
#include "yyjson.h"

#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define 会话待运行上限 32

typedef struct 会话槽 会话槽;
typedef struct 运行时状态 运行时状态;
typedef struct 回合任务 回合任务;

typedef struct 进程归属 {
    char *工作区;
    char *会话标识;
    int 进程;
    struct 进程归属 *下一个;
} 进程归属;

struct 会话槽 {
    运行时状态 *管理器;
    char *标识;
    char *工作区;
    char *会话路径;
    char *模型档案;
    char *思考强度;
    ag_config *配置;
    ag_agent *代理;
    bool 运行中;
    bool 需要重建;
    bool 已通知;
    /* 内部/团队会话：不向 UI 聊天流发事件和完成回调，保留授权回调；
     * 回合结束走外部 session/turn-complete 事件给编排插件。 */
    bool 内部;
    int 借用;
    bool 待丢弃;
    atomic_bool 取消请求;
    回合任务 *待运行头;
    回合任务 *待运行尾;
    size_t 待运行数量;
    会话槽 *下一个;
};

struct 运行时状态 {
    ag_context 上下文;
    ag_agent_domain *域;
    pthread_mutex_t 锁;
    pthread_cond_t 空闲条件;
    pthread_mutex_t 进程锁;
    进程归属 *进程列表;
    ag_runtime_callbacks 回调;
    ag_session_runtime_binding 接口;
    bool 有回调;
    bool 关闭;
    size_t 运行数量;
    会话槽 *列表;
};

struct 回合任务 {
    char *文本;
    ag_attachment *附件;
    size_t 附件数量;
    会话槽 *槽;
    回合任务 *下一个;
};

static void 释放回合任务(回合任务 *任务);
static 会话槽 *摘除待丢弃槽锁定(运行时状态 *管理器, 会话槽 *槽);

typedef struct 待销毁槽代理 待销毁槽代理;
struct 待销毁槽代理 {
    ag_agent *代理;
    ag_config *配置;
};
static void 摘除槽代理锁定(会话槽 *槽, 待销毁槽代理 *输出);
static void 销毁摘除槽代理(待销毁槽代理 *项);

static void 释放槽(会话槽 *槽)
{
    if (!槽) {
        return;
    }
    while (槽->待运行头) {
        回合任务 *下一个 = 槽->待运行头->下一个;
        释放回合任务(槽->待运行头);
        槽->待运行头 = 下一个;
    }
    槽->待运行尾 = NULL;
    槽->待运行数量 = 0;
    if (槽->代理) {
        销毁代理(槽->代理);
        槽->代理 = NULL;
    }
    if (槽->配置) {
        释放配置(槽->配置);
        free(槽->配置);
        槽->配置 = NULL;
    }
    free(槽->标识);
    free(槽->工作区);
    free(槽->会话路径);
    free(槽->模型档案);
    free(槽->思考强度);
    free(槽);
}

static bool 合法标识(const char *标识)
{
    if (!标识 || !*标识) {
        return false;
    }
    size_t 长度 = strlen(标识);
    if (长度 < 7 || 长度 >= AG_SESSION_ID_MAX ||
        strcmp(标识 + 长度 - 6, ".jsonl") != 0) {
        return false;
    }
    for (const char *指针 = 标识; *指针; 指针++) {
        char 字符 = *指针;
        if (!((字符 >= 'a' && 字符 <= 'z') ||
              (字符 >= 'A' && 字符 <= 'Z') ||
              (字符 >= '0' && 字符 <= '9') ||
              字符 == '.' || 字符 == '-' || 字符 == '_')) {
            return false;
        }
    }
    return true;
}

static bool 解析工作区(const char *候选, char *输出, size_t 容量)
{
    const char *工作区 = 候选 && *候选 ? 候选 : 运行时工作区();
    char 绝对[PATH_MAX];
    if (!工作区 || !*工作区) {
        return false;
    }
    if (realpath(工作区, 绝对)) {
        工作区 = 绝对;
    }
    return 复制字符串(输出, 工作区, 容量) < 容量;
}

static bool 解析会话路径(const char *工作区, const char *标识,
                          const char *显式路径, char *输出, size_t 容量)
{
    if (显式路径 && *显式路径) {
        return 复制字符串(输出, 显式路径, 容量) < 容量;
    }
    if (!合法标识(标识)) {
        return false;
    }
    int 长度 = snprintf(输出, 容量, "%s/.agent/sessions/%s", 工作区, 标识);
    return 长度 > 0 && (size_t)长度 < 容量;
}

static bool 模型配置路径(const char *会话路径, char *输出, size_t 容量)
{
    int 长度 = snprintf(输出, 容量, "%s.model.json", 会话路径);
    return 长度 > 0 && (size_t)长度 < 容量;
}

static bool 读取模型配置文件(const char *路径, char *档案, size_t 档案容量,
                              char *思考强度, size_t 思考容量)
{
    if (!路径 || !文件存在(路径)) {
        return false;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 错误;
    清空错误(&错误);
    if (!文件读取(路径, &数据, 64 * 1024, &错误)) {
        释放缓冲(&数据);
        return false;
    }
    yyjson_doc *文档 = yyjson_read(数据.数据, 数据.长度, 0);
    bool 成功 = false;
    if (文档) {
        yyjson_val *根 = yyjson_doc_get_root(文档);
        yyjson_val *档案值 = yyjson_obj_get(根, "profile");
        if (yyjson_is_str(档案值)) {
            const char *名称 = yyjson_get_str(档案值);
            if (名称 && *名称 && 复制字符串(档案, 名称, 档案容量) < 档案容量) {
                if (思考强度 && 思考容量) {
                    yyjson_val *思考值 =
                        yyjson_obj_get(根, "reasoning_effort");
                    思考强度[0] = '\0';
                    if (yyjson_is_str(思考值)) {
                        复制字符串(思考强度, yyjson_get_str(思考值),
                                   思考容量);
                    }
                }
                成功 = true;
            }
        }
        yyjson_doc_free(文档);
    }
    释放缓冲(&数据);
    return 成功;
}

static bool 写入模型配置文件(const char *路径, const char *档案,
                              const char *思考强度, ag_error *错误)
{
    if (!路径 || !档案 || !*档案) {
        设置错误(错误, AG_ERR_INVALID, "invalid session model profile");
        return false;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "profile", 档案);
    if (思考强度 && *思考强度) {
        yyjson_mut_obj_add_str(文档, 根, "reasoning_effort", 思考强度);
    }
    yyjson_write_err 写入错误;
    char *JSON = yyjson_mut_write_opts(
        文档, YYJSON_WRITE_PRETTY | YYJSON_WRITE_NEWLINE_AT_END, NULL, NULL,
        &写入错误);
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        设置错误(错误, AG_ERR_INVALID, "cannot serialize session model: %s",
                     写入错误.msg);
        return false;
    }
    bool 成功 = 原子写文件(路径, JSON, strlen(JSON), 错误);
    free(JSON);
    return 成功;
}

static bool 确保槽模型配置(会话槽 *槽, ag_error *错误)
{
    if (!槽 || !槽->管理器) {
        return false;
    }
    if (槽->模型档案 && *槽->模型档案) {
        return true;
    }
    char 路径[PATH_MAX];
    char 档案[128] = {0};
    char 思考强度[32] = {0};
    bool 有文件 = 槽->会话路径 &&
                  模型配置路径(槽->会话路径, 路径, sizeof(路径)) &&
                  读取模型配置文件(路径, 档案, sizeof(档案), 思考强度,
                                    sizeof(思考强度));
    const ag_config *全局 =
        取代理配置(槽->管理器 ? 槽->管理器->上下文 : 0);
    if (!全局 || !有文件 || !按名称取模型档案(全局, 档案)) {
        const char *默认 = 全局 && 全局->当前模型档案 &&
                                    *全局->当前模型档案
                               ? 全局->当前模型档案
                               : (全局 && 全局->模型档案数量 > 0
                                      ? 全局->模型档案[0].名称
                                      : NULL);
        if (!默认 || !*默认) {
            设置错误(错误, AG_ERR_INVALID, "no model profile configured");
            return false;
        }
        复制字符串(档案, 默认, sizeof(档案));
        思考强度[0] = '\0';
        写入模型配置文件(路径, 档案, NULL, 错误);
    }
    槽->模型档案 = 复制文本(档案);
    if (!槽->模型档案) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    if (思考强度[0]) {
        槽->思考强度 = 复制文本(思考强度);
        if (!槽->思考强度) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return false;
        }
    }
    return true;
}

static bool 构建槽配置(会话槽 *槽, ag_error *错误)
{
    if (槽->配置) {
        return true;
    }
    if (!确保槽模型配置(槽, 错误)) {
        return false;
    }
    const ag_config *全局 =
        取代理配置(槽->管理器 ? 槽->管理器->上下文 : 0);
    ag_config *副本 = 复制配置(全局);
    if (!副本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    const ag_model_profile *档案 =
        按名称取模型档案(副本, 槽->模型档案);
    if (!档案 || 应用模型档案(副本, 档案, 错误) != AG_OK) {
        释放配置(副本);
        free(副本);
        if (!档案) {
            设置错误(错误, AG_ERR_INVALID,
                     "session model profile not found: %s", 槽->模型档案);
        }
        return false;
    }
    if (槽->思考强度 && *槽->思考强度) {
        char *强度 = 复制文本(槽->思考强度);
        if (!强度) {
            释放配置(副本);
            free(副本);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return false;
        }
        free(副本->思考强度);
        副本->思考强度 = 强度;
    }
    槽->配置 = 副本;
    return true;
}

static int 应用运行时(会话槽 *槽, ag_runtime_context *旧,
                       bool *有旧, ag_error *错误)
{
    const ag_runtime_context *当前 = 取线程运行时();
    *有旧 = 当前 != NULL;
    if (*有旧) {
        *旧 = *当前;
    }
    ag_runtime_context 上下文;
    memset(&上下文, 0, sizeof(上下文));
    复制字符串(上下文.工作区, 槽->工作区, sizeof(上下文.工作区));
    复制字符串(上下文.会话标识, 槽->标识, sizeof(上下文.会话标识));
    复制字符串(上下文.会话路径, 槽->会话路径, sizeof(上下文.会话路径));
    return 设置线程运行时(&上下文, 错误);
}

static void 恢复运行时(const ag_runtime_context *旧, bool 有旧)
{
    if (有旧) {
        设置线程运行时(旧, NULL);
    } else {
        清除线程运行时();
    }
}

static bool 读取进程信息(int 进程, int *父进程, int *进程组)
{
    char 路径[64];
    if (snprintf(路径, sizeof(路径), "/proc/%d/stat", 进程) >=
        (int)sizeof(路径)) {
        return false;
    }
    FILE *文件 = fopen(路径, "r");
    if (!文件) {
        return false;
    }
    char 缓冲[4096];
    bool 成功 = false;
    if (fgets(缓冲, sizeof(缓冲), 文件)) {
        char *右括号 = strrchr(缓冲, ')');
        if (右括号) {
            char 状态字符 = 0;
            int 父 = 0;
            int 组 = 0;
            if (sscanf(右括号 + 1, " %c %d %d", &状态字符, &父, &组) == 3) {
                *父进程 = 父;
                *进程组 = 组;
                成功 = true;
            }
        }
    }
    fclose(文件);
    return 成功;
}

static bool 进程属于根(int 进程, int 根进程)
{
    if (进程 == 根进程) {
        return true;
    }
    /* Shell/MCP 根进程是进程组组长，普通 make/cc 子进程继承同一 pgid，
     * 这条快速路径不需要读 /proc。 */
    pid_t 进程组 = getpgid((pid_t)进程);
    if (进程组 == (pid_t)根进程) {
        return true;
    }
    int 当前 = 进程;
    for (int 深度 = 0; 深度 < 64 && 当前 > 1; 深度++) {
        if (当前 == 根进程) {
            return true;
        }
        int 父进程 = 0;
        int 组 = 0;
        if (!读取进程信息(当前, &父进程, &组)) {
            return false;
        }
        if (组 == 根进程) {
            return true;
        }
        if (父进程 <= 1) {
            return false;
        }
        当前 = 父进程;
    }
    return false;
}

static int 运行时注册进程(void *用户, const char *工作区,
                           const char *标识, int 进程)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !工作区 || !标识 || !*标识 || 进程 <= 0) {
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&管理器->进程锁);
    for (进程归属 *当前 = 管理器->进程列表; 当前; 当前 = 当前->下一个) {
        if (当前->进程 == 进程 && strcmp(当前->工作区, 工作区) == 0) {
            char *副本 = 复制文本(标识);
            if (副本) {
                free(当前->会话标识);
                当前->会话标识 = 副本;
            }
            pthread_mutex_unlock(&管理器->进程锁);
            return AG_OK;
        }
    }
    进程归属 *条目 = 分配清零内存(1, sizeof(*条目));
    if (!条目) {
        pthread_mutex_unlock(&管理器->进程锁);
        return AG_ERR_NOMEM;
    }
    条目->工作区 = 复制文本(工作区);
    条目->会话标识 = 复制文本(标识);
    条目->进程 = 进程;
    if (!条目->工作区 || !条目->会话标识) {
        free(条目->工作区);
        free(条目->会话标识);
        free(条目);
        pthread_mutex_unlock(&管理器->进程锁);
        return AG_ERR_NOMEM;
    }
    条目->下一个 = 管理器->进程列表;
    管理器->进程列表 = 条目;
    pthread_mutex_unlock(&管理器->进程锁);
    return AG_OK;
}

static void 运行时注销进程(void *用户, const char *工作区, int 进程)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !工作区) {
        return;
    }
    pthread_mutex_lock(&管理器->进程锁);
    进程归属 **当前 = &管理器->进程列表;
    while (*当前) {
        进程归属 *条目 = *当前;
        if (条目->进程 == 进程 && strcmp(条目->工作区, 工作区) == 0) {
            *当前 = 条目->下一个;
            free(条目->工作区);
            free(条目->会话标识);
            free(条目);
            continue;
        }
        当前 = &条目->下一个;
    }
    pthread_mutex_unlock(&管理器->进程锁);
}

static bool 运行时查找进程会话(void *用户, const char *工作区, int 进程,
                                char *会话标识, size_t 容量)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !工作区 || !会话标识 || 容量 == 0 || 进程 <= 0) {
        return false;
    }
    bool 找到 = false;
    pthread_mutex_lock(&管理器->进程锁);
    for (进程归属 *当前 = 管理器->进程列表; 当前; 当前 = 当前->下一个) {
        if (strcmp(当前->工作区, 工作区) != 0) {
            continue;
        }
        if (进程属于根(进程, 当前->进程)) {
            复制字符串(会话标识, 当前->会话标识, 容量);
            找到 = true;
            break;
        }
    }
    pthread_mutex_unlock(&管理器->进程锁);
    return 找到;
}

static void 通知槽启动(会话槽 *槽)
{
    if (!槽 || !槽->管理器 || !槽->管理器->上下文) {
        return;
    }
    ag_runtime_session_event 载荷 = {
        .工作区 = 槽->工作区,
        .会话标识 = 槽->标识,
    };
    ag_error 错误;
    清空错误(&错误);
    if (发出事件(槽->管理器->上下文, AG_RUNTIME_SESSION_START_EVENT,
                 &载荷, &错误) != AG_OK) {
        写日志(AG_LOG_WARN, "session runtime start event: %s",
              错误.消息[0] ? 错误.消息 : "failed");
    }
}

static void 通知槽结束(会话槽 *槽)
{
    if (!槽 || !槽->管理器 || !槽->管理器->上下文) {
        return;
    }
    ag_runtime_session_event 载荷 = {
        .工作区 = 槽->工作区,
        .会话标识 = 槽->标识,
    };
    ag_error 错误;
    清空错误(&错误);
    if (发出事件(槽->管理器->上下文, AG_RUNTIME_SESSION_END_EVENT,
                 &载荷, &错误) != AG_OK) {
        写日志(AG_LOG_WARN, "session runtime end event: %s",
              错误.消息[0] ? 错误.消息 : "failed");
    }
}

static void 通知槽回合完成(会话槽 *槽, int 结果码, const char *错误消息,
                            bool 模型结束)
{
    if (!槽 || !槽->管理器 || !槽->管理器->上下文) {
        return;
    }
    ag_runtime_session_turn_event 载荷 = {
        .工作区 = 槽->工作区,
        .会话标识 = 槽->标识,
        .结果码 = 结果码,
        .模型结束 = 模型结束,
        .错误消息 = 错误消息 && *错误消息 ? 错误消息 : "",
    };
    ag_error 错误;
    清空错误(&错误);
    if (发出事件(槽->管理器->上下文, AG_RUNTIME_SESSION_TURN_END_EVENT,
                 &载荷, &错误) != AG_OK) {
        写日志(AG_LOG_WARN, "session runtime turn-complete event: %s",
              错误.消息[0] ? 错误.消息 : "failed");
    }
}

static void 槽事件回调(void *用户, const ag_event *事件);
static bool 槽授权回调(void *用户, const ag_tool_spec *工具,
                        const char *参数JSON, char *用户消息,
                        size_t 消息容量);

static int 创建槽代理(会话槽 *槽, ag_error *错误)
{
    if (!构建槽配置(槽, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    ag_runtime_context 旧;
    bool 有旧 = false;
    int 结果码 = 应用运行时(槽, &旧, &有旧, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    槽->代理 = 创建代理带配置(槽->管理器->域, 槽->配置, 槽事件回调, 槽,
                            槽授权回调, 槽, 错误);
    恢复运行时(&旧, 有旧);
    if (!槽->代理) {
        fprintf(stderr, "session_runtime: create agent failed: %s\n",
                错误 && 错误->消息[0] ? 错误->消息 : "unknown");
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    return AG_OK;
}

/* 事件和授权回调由 Worker 线程调用，回调用户始终是槽本身。 */
static void 槽事件回调(void *用户, const ag_event *事件)
{
    会话槽 *槽 = (会话槽 *)用户;
    if (!槽 || !槽->管理器) {
        return;
    }
    运行时状态 *管理器 = 槽->管理器;
    pthread_mutex_lock(&管理器->锁);
    ag_runtime_callbacks 回调 = 管理器->有回调 ? 管理器->回调
                                               : (ag_runtime_callbacks){0};
    bool 内部 = 槽->内部;
    pthread_mutex_unlock(&管理器->锁);
    if (!内部 && 回调.事件) {
        回调.事件(回调.用户, 槽->标识, 事件);
    }
}

static bool 槽授权回调(void *用户, const ag_tool_spec *工具,
                        const char *参数JSON, char *用户消息,
                        size_t 消息容量)
{
    会话槽 *槽 = (会话槽 *)用户;
    if (!槽 || !槽->管理器) {
        return false;
    }
    运行时状态 *管理器 = 槽->管理器;
    pthread_mutex_lock(&管理器->锁);
    ag_runtime_callbacks 回调 = 管理器->有回调 ? 管理器->回调
                                               : (ag_runtime_callbacks){0};
    pthread_mutex_unlock(&管理器->锁);
    return 回调.授权
               ? 回调.授权(回调.用户, 槽->标识, 工具, 参数JSON,
                           用户消息, 消息容量)
               : false;
}

static void 释放回合任务(回合任务 *任务)
{
    if (!任务) {
        return;
    }
    free(任务->文本);
    for (size_t 索引 = 0; 索引 < 任务->附件数量; 索引++) {
        free(任务->附件[索引].路径);
        free(任务->附件[索引].MIME);
    }
    free(任务->附件);
    free(任务);
}

static ag_attachment *复制附件(const ag_attachment *附件, size_t 数量,
                               size_t *复制数量)
{
    *复制数量 = 0;
    if (!附件 || 数量 == 0) {
        return NULL;
    }
    ag_attachment *副本 = 分配清零内存(数量, sizeof(*副本));
    if (!副本) {
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        副本[索引].路径 = 复制文本(附件[索引].路径 ? 附件[索引].路径 : "");
        副本[索引].MIME = 复制文本(附件[索引].MIME ? 附件[索引].MIME : "");
        if (!副本[索引].路径 || !副本[索引].MIME) {
            for (size_t 清理 = 0; 清理 <= 索引; 清理++) {
                free(副本[清理].路径);
                free(副本[清理].MIME);
            }
            free(副本);
            return NULL;
        }
    }
    *复制数量 = 数量;
    return 副本;
}

static void *回合线程(void *参数)
{
    回合任务 *任务 = (回合任务 *)参数;
    for (;;) {
        会话槽 *槽 = 任务->槽;
        运行时状态 *管理器 = 槽->管理器;
        ag_error 错误;
        清空错误(&错误);
        int 结果码 = AG_OK;

        if (atomic_load(&槽->取消请求)) {
            设置错误(&错误, AG_ERR_CANCELLED, "cancelled");
            结果码 = AG_ERR_CANCELLED;
        } else {
            ag_runtime_context 旧;
            bool 有旧 = false;
            应用运行时(槽, &旧, &有旧, &错误);
            if (错误.代码 != AG_OK) {
                结果码 = 错误.代码;
            } else if (槽->代理) {
                /* 后台续跑可能刚好抢到 agent（CAS 失败返回 AG_ERR_LIMIT）。
                 * 排队消息绝不能因此被丢掉：短等后重试，续跑只是一轮模型
                 * 请求，通常几秒内结束。 */
                for (int 重试 = 0;; 重试++) {
                    结果码 = 任务->附件数量 > 0
                                 ? 运行代理带附件(槽->代理, 任务->文本,
                                                 任务->附件, 任务->附件数量,
                                                  &错误)
                                 : 运行代理(槽->代理, 任务->文本, &错误);
                    if (结果码 != AG_ERR_LIMIT || 重试 >= 50 ||
                        atomic_load(&槽->取消请求)) {
                        break;
                    }
                    usleep(100 * 1000);
                    清空错误(&错误);
                }
            } else {
                设置错误(&错误, AG_ERR_INVALID, "agent is unavailable");
                结果码 = AG_ERR_INVALID;
            }
            恢复运行时(&旧, 有旧);
        }

        管理器 = 槽->管理器;
        bool 模型结束 = false;
        if (槽->代理 && 槽->代理->操作 &&
            槽->代理->操作->消息列表) {
            const ag_message_list *列表 =
                槽->代理->操作->消息列表(槽->代理);
            /* 回合收尾会追加后台结果/截图这类 user 消息，尾部不一定是
             * 模型消息；模型是否自然结束只能看最后一条 assistant/tool。 */
            for (size_t 索引 = 列表 ? 列表->长度 : 0; 索引 > 0; 索引--) {
                const ag_message *项 = &列表->项目[索引 - 1];
                if (项->角色 != AG_ROLE_ASSISTANT &&
                    项->角色 != AG_ROLE_TOOL) {
                    continue;
                }
                模型结束 = 项->模型结束;
                break;
            }
        }
        pthread_mutex_lock(&管理器->锁);
        ag_runtime_callbacks 回调 =
            管理器->有回调 ? 管理器->回调 : (ag_runtime_callbacks){0};
        bool 内部 = 槽->内部;
        pthread_mutex_unlock(&管理器->锁);
        if (!内部 && 回调.完成) {
            回调.完成(回调.用户, 槽->标识, 结果码,
                     错误.消息[0] ? 错误.消息 : "", 模型结束);
        }
        通知槽回合完成(槽, 结果码, 错误.消息, 模型结束);

        pthread_mutex_lock(&管理器->锁);
        槽->运行中 = false;
        if (管理器->运行数量 > 0) {
            管理器->运行数量--;
        }
        回合任务 *下一个 = NULL;
        会话槽 *待释放槽 = NULL;
        待销毁槽代理 待销毁 = {0};
        if (!管理器->关闭 && 槽->待运行头) {
            下一个 = 槽->待运行头;
            槽->待运行头 = 下一个->下一个;
            if (!槽->待运行头) {
                槽->待运行尾 = NULL;
            }
            槽->待运行数量--;
            下一个->下一个 = NULL;
            /* 上一轮的取消标记不能传染给排队消息。 */
            atomic_store(&槽->取消请求, false);
            槽->运行中 = true;
            管理器->运行数量++;
        } else if (!管理器->关闭) {
            /* 回合结束后才允许销毁“待丢弃”槽；若还有借用者则保留。 */
            待释放槽 = 摘除待丢弃槽锁定(管理器, 槽);
        }
        /* 没有后续回合时，把待重建的旧代理摘下，销毁放到解锁后。 */
        if (!管理器->关闭 && !下一个 && 槽->需要重建 &&
            槽->借用 == 0) {
            摘除槽代理锁定(槽, &待销毁);
        }
        pthread_cond_broadcast(&管理器->空闲条件);
        pthread_mutex_unlock(&管理器->锁);

        销毁摘除槽代理(&待销毁);
        释放回合任务(任务);
        if (待释放槽) {
            通知槽结束(待释放槽);
            释放槽(待释放槽);
        }
        if (!下一个) {
            break;
        }
        任务 = 下一个;
    }
    return NULL;
}

static 会话槽 *查找槽锁定(运行时状态 *管理器, const char *工作区,
                           const char *标识)
{
    for (会话槽 *槽 = 管理器->列表; 槽; 槽 = 槽->下一个) {
        if (strcmp(槽->标识, 标识) == 0 &&
            strcmp(槽->工作区, 工作区) == 0) {
            return 槽;
        }
    }
    return NULL;
}

/* 待丢弃槽只有在没有借用者、没有运行/排队回合时才能真正销毁。返回非
 * NULL 表示已从列表摘除，调用方必须在解锁后调用 释放槽。 */
static 会话槽 *摘除待丢弃槽锁定(运行时状态 *管理器, 会话槽 *槽)
{
    if (!管理器 || !槽 || !槽->待丢弃 || 槽->借用 > 0 ||
        槽->运行中 || 槽->待运行数量 > 0) {
        return NULL;
    }
    会话槽 **游标 = &管理器->列表;
    while (*游标 && *游标 != 槽) {
        游标 = &(*游标)->下一个;
    }
    if (*游标 != 槽) {
        return NULL;
    }
    *游标 = 槽->下一个;
    槽->下一个 = NULL;
    return 槽;
}

/* 在持锁期间只摘下旧代理，不 join 工作线程。销毁代理会 join 工作线程，
 * 而工作线程的续跑路径要拿同一把管理器锁；持锁 join 会死锁。 */
static void 摘除槽代理锁定(会话槽 *槽, 待销毁槽代理 *输出)
{
    if (!输出) {
        return;
    }
    memset(输出, 0, sizeof(*输出));
    if (!槽) {
        return;
    }
    输出->代理 = 槽->代理;
    输出->配置 = 槽->配置;
    槽->代理 = NULL;
    槽->配置 = NULL;
    槽->需要重建 = true;
}

static void 销毁摘除槽代理(待销毁槽代理 *项)
{
    if (!项) {
        return;
    }
    if (项->代理) {
        销毁代理(项->代理);
        项->代理 = NULL;
    }
    if (项->配置) {
        释放配置(项->配置);
        free(项->配置);
        项->配置 = NULL;
    }
}

static int 重建槽代理锁定(会话槽 *槽, ag_error *错误)
{
    if (!槽) {
        设置错误(错误, AG_ERR_INVALID, "invalid session slot");
        return AG_ERR_INVALID;
    }
    if (槽->借用 > 0 || 槽->运行中) {
        /* 还有调用方持有 ag_agent*，或回合正在使用代理：保留旧代理，
         * 把重建推迟到 释放代理/回合线程结束时。 */
        return AG_OK;
    }
    if (槽->代理 || 槽->配置) {
        /* 调用方必须先 摘除槽代理锁定；这里不能持锁 join。 */
        return AG_OK;
    }
    槽->需要重建 = false;
    return 创建槽代理(槽, 错误);
}

static 会话槽 *确保槽锁定(运行时状态 *管理器, const char *工作区,
                           const char *标识, const char *会话路径,
                           ag_error *错误)
{
    会话槽 *槽 = 查找槽锁定(管理器, 工作区, 标识);
    if (槽) {
        if (槽->待丢弃) {
            设置错误(错误, AG_ERR_BUSY, "session is being discarded");
            return NULL;
        }
        if (槽->需要重建) {
            if (重建槽代理锁定(槽, 错误) != AG_OK) {
                return NULL;
            }
        } else if (!槽->代理 && 创建槽代理(槽, 错误) != AG_OK) {
            return NULL;
        }
        return 槽;
    }
    槽 = 分配清零内存(1, sizeof(*槽));
    if (!槽) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    槽->管理器 = 管理器;
    槽->标识 = 复制文本(标识);
    槽->工作区 = 复制文本(工作区);
    槽->会话路径 = 复制文本(会话路径);
    atomic_init(&槽->取消请求, false);
    if (!槽->标识 || !槽->工作区 || !槽->会话路径) {
        释放槽(槽);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    槽->下一个 = 管理器->列表;
    管理器->列表 = 槽;
    if (创建槽代理(槽, 错误) != AG_OK) {
        if (管理器->列表 == 槽) {
            管理器->列表 = 槽->下一个;
        } else {
            会话槽 *前一个 = 管理器->列表;
            while (前一个 && 前一个->下一个 != 槽) {
                前一个 = 前一个->下一个;
            }
            if (前一个) {
                前一个->下一个 = 槽->下一个;
            }
        }
        槽->下一个 = NULL;
        释放槽(槽);
        return NULL;
    }
    if (!槽->已通知) {
        槽->已通知 = true;
        通知槽启动(槽);
    }
    return 槽;
}

static int 运行时设置回调(void *用户, const ag_runtime_callbacks *回调,
                          ag_error *错误)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !回调) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime callbacks");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&管理器->锁);
    管理器->回调 = *回调;
    管理器->有回调 = true;
    pthread_mutex_unlock(&管理器->锁);
    return AG_OK;
}

static int 运行时确保会话(void *用户, const char *工作区,
                          const char *标识, const char *会话路径,
                          ag_error *错误)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器) {
        设置错误(错误, AG_ERR_INVALID, "invalid session runtime");
        return AG_ERR_INVALID;
    }
    if (!合法标识(标识)) {
        设置错误(错误, AG_ERR_INVALID, "invalid session id");
        return AG_ERR_INVALID;
    }
    char 绝对工作区[PATH_MAX];
    char 绝对会话[PATH_MAX];
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !解析会话路径(绝对工作区, 标识, 会话路径, 绝对会话,
                    sizeof(绝对会话))) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime path");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&管理器->锁);
    if (管理器->关闭) {
        pthread_mutex_unlock(&管理器->锁);
        设置错误(错误, AG_ERR_BUSY, "session runtime is shutting down");
        return AG_ERR_BUSY;
    }
    会话槽 *槽 = 确保槽锁定(管理器, 绝对工作区, 标识, 绝对会话, 错误);
    pthread_mutex_unlock(&管理器->锁);
    return 槽 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 运行时启动回合(void *用户, const char *工作区,
                          const char *标识, const char *文本,
                          const ag_attachment *附件, size_t 附件数量,
                          ag_error *错误)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识)) {
        设置错误(错误, AG_ERR_INVALID, "invalid session run request");
        return AG_ERR_INVALID;
    }
    char 绝对工作区[PATH_MAX];
    char 绝对会话[PATH_MAX];
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !解析会话路径(绝对工作区, 标识, NULL, 绝对会话,
                    sizeof(绝对会话))) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime path");
        return AG_ERR_INVALID;
    }

    pthread_mutex_lock(&管理器->锁);
    if (管理器->关闭) {
        pthread_mutex_unlock(&管理器->锁);
        设置错误(错误, AG_ERR_BUSY, "session runtime is shutting down");
        return AG_ERR_BUSY;
    }
    会话槽 *槽 = 确保槽锁定(管理器, 绝对工作区, 标识, 绝对会话, 错误);
    if (!槽) {
        pthread_mutex_unlock(&管理器->锁);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    bool 排队 = 槽->运行中;
    bool 是续写 = 文本 && strcmp(文本, AGENT_CONTINUE_TEXT) == 0;
    /* 正在取消的回合不能再注入，否则新消息会被取消清理逻辑一起丢掉；
     * 直接排队，等旧线程真正退出后立即开始新一轮。 */
    bool 正在取消 = atomic_load(&槽->取消请求);
    if (排队 && 槽->待运行数量 >= 会话待运行上限) {
        pthread_mutex_unlock(&管理器->锁);
        设置错误(错误, AG_ERR_BUSY, "session queue is full");
        return AG_ERR_BUSY;
    }
    /* 续写不能被当成步骤级注入塞进当前回合；它必须等当前回合真正
     * 停止后再作为新一轮运行，才能续写最后一条可继续 assistant。 */
    if (!是续写 && !正在取消) {
        /* ReAct 支持步骤级注入：不打断当前请求/工具，等本步骤完成后的
         * 下一次模型请求前插入。这里不依赖 槽->运行中：后台工具完成时
         * ReAct 会自己续跑一轮，此时槽可能已标记空闲，但 agent 仍在运行，
         * 注入才是正确去处。非 ReAct 循环/已空闲则退回排队。 */
        ag_error 注入错误;
        清空错误(&注入错误);
        int 注入 = ReAct注入用户消息(槽->代理, 文本, 附件, 附件数量,
                                  &注入错误);
        if (注入 == AG_OK) {
            pthread_mutex_unlock(&管理器->锁);
            return AG_OK;
        }
        if (注入 != AG_ERR_UNSUPPORTED && 注入 != AG_ERR_INVALID &&
            注入 != AG_ERR_CANCELLED) {
            if (错误) {
                *错误 = 注入错误;
            }
            pthread_mutex_unlock(&管理器->锁);
            return 注入;
        }
    }
    回合任务 *任务 = 分配清零内存(1, sizeof(*任务));
    if (!任务) {
        pthread_mutex_unlock(&管理器->锁);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    任务->文本 = 复制文本(文本 ? 文本 : "");
    任务->槽 = 槽;
    任务->附件 = 复制附件(附件, 附件数量, &任务->附件数量);
    if (!任务->文本 || (附件数量 > 0 && !任务->附件)) {
        释放回合任务(任务);
        pthread_mutex_unlock(&管理器->锁);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (排队) {
        if (是续写 && 槽->待运行数量 > 0) {
            /* 队列里已经有真实回合：它开头就会消费后台结果，再排一轮续写
             * 只会得到一次“没有可续写内容”的空回合。 */
            释放回合任务(任务);
            pthread_mutex_unlock(&管理器->锁);
            return AG_OK;
        }
        if (槽->待运行尾) {
            槽->待运行尾->下一个 = 任务;
        } else {
            槽->待运行头 = 任务;
        }
        槽->待运行尾 = 任务;
        槽->待运行数量++;
        /* 非 ReAct 循环只能等当前回合结束后再处理。 */
        pthread_mutex_unlock(&管理器->锁);
        return AG_OK;
    }
    atomic_store(&槽->取消请求, false);
    槽->运行中 = true;
    管理器->运行数量++;
    pthread_t 线程;
    int 创建结果 = pthread_create(&线程, NULL, 回合线程, 任务);
    if (创建结果 != 0) {
        槽->运行中 = false;
        管理器->运行数量--;
        释放回合任务(任务);
        pthread_mutex_unlock(&管理器->锁);
        设置错误(错误, AG_ERR_IO, "cannot start session worker");
        return AG_ERR_IO;
    }
    pthread_detach(线程);
    pthread_mutex_unlock(&管理器->锁);
    return AG_OK;
}

static void 运行时取消(void *用户, const char *工作区,
                        const char *标识)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识)) {
        return;
    }
    char 绝对工作区[PATH_MAX];
    char 绝对会话[PATH_MAX];
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !解析会话路径(绝对工作区, 标识, NULL, 绝对会话,
                    sizeof(绝对会话))) {
        return;
    }
    (void)绝对会话;
    pthread_mutex_lock(&管理器->锁);
    会话槽 *槽 = 查找槽锁定(管理器, 绝对工作区, 标识);
    回合任务 *清理 = NULL;
    if (槽) {
        /* 用户停止 = 停止当前回合并丢弃排队消息，避免停止后又被排队
         * 消息重新拉起。 */
        清理 = 槽->待运行头;
        槽->待运行头 = NULL;
        槽->待运行尾 = NULL;
        槽->待运行数量 = 0;
        if (槽->运行中) {
            atomic_store(&槽->取消请求, true);
        }
        /* 后台续跑可能正跑在回合线程之外，取消不能只看槽的运行标志。 */
        if (槽->代理) {
            取消代理(槽->代理);
        }
    }
    pthread_mutex_unlock(&管理器->锁);
    while (清理) {
        回合任务 *下一个 = 清理->下一个;
        释放回合任务(清理);
        清理 = 下一个;
    }
}

static bool 运行时运行中(void *用户, const char *工作区,
                          const char *标识)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识)) {
        return false;
    }
    char 绝对工作区[PATH_MAX];
    char 绝对会话[PATH_MAX];
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !解析会话路径(绝对工作区, 标识, NULL, 绝对会话,
                    sizeof(绝对会话))) {
        return false;
    }
    (void)绝对会话;
    pthread_mutex_lock(&管理器->锁);
    会话槽 *槽 = 查找槽锁定(管理器, 绝对工作区, 标识);
    bool 运行 = 槽 && 槽->运行中;
    pthread_mutex_unlock(&管理器->锁);
    return 运行;
}

static bool 运行时任意运行中(void *用户)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器) {
        return false;
    }
    pthread_mutex_lock(&管理器->锁);
    bool 运行 = 管理器->运行数量 > 0;
    pthread_mutex_unlock(&管理器->锁);
    return 运行;
}

static ag_agent *运行时取代理(void *用户, const char *工作区,
                               const char *标识)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识)) {
        return NULL;
    }
    char 绝对工作区[PATH_MAX];
    char 绝对会话[PATH_MAX];
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !解析会话路径(绝对工作区, 标识, NULL, 绝对会话,
                    sizeof(绝对会话))) {
        return NULL;
    }
    ag_error 错误;
    清空错误(&错误);
    pthread_mutex_lock(&管理器->锁);
    会话槽 *槽 = 确保槽锁定(管理器, 绝对工作区, 标识, 绝对会话, &错误);
    ag_agent *代理 = NULL;
    if (槽 && 槽->代理) {
        槽->借用++;
        代理 = 槽->代理;
    }
    pthread_mutex_unlock(&管理器->锁);
    return 代理;
}

static void 运行时释放代理(void *用户, const char *工作区,
                           const char *标识)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识)) {
        return;
    }
    char 绝对工作区[PATH_MAX];
    char 绝对会话[PATH_MAX];
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !解析会话路径(绝对工作区, 标识, NULL, 绝对会话,
                    sizeof(绝对会话))) {
        return;
    }
    (void)绝对会话;
    会话槽 *待释放 = NULL;
    待销毁槽代理 待销毁 = {0};
    pthread_mutex_lock(&管理器->锁);
    for (会话槽 *槽 = 管理器->列表; 槽; 槽 = 槽->下一个) {
        if (strcmp(槽->标识, 标识) != 0 ||
            strcmp(槽->工作区, 绝对工作区) != 0) {
            continue;
        }
        if (槽->借用 > 0) {
            槽->借用--;
        }
        if (槽->借用 == 0) {
            if (槽->待丢弃) {
                待释放 = 摘除待丢弃槽锁定(管理器, 槽);
            } else if (槽->需要重建 && !槽->运行中) {
                /* 借用者已全部归还；只摘除代理，销毁放到解锁后。 */
                摘除槽代理锁定(槽, &待销毁);
            }
        }
        break;
    }
    pthread_mutex_unlock(&管理器->锁);
    销毁摘除槽代理(&待销毁);
    if (待释放) {
        待释放->下一个 = NULL;
        通知槽结束(待释放);
        释放槽(待释放);
    }
}

static int 运行时丢弃会话(void *用户, const char *工作区,
                           const char *标识, ag_error *错误)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识)) {
        设置错误(错误, AG_ERR_INVALID, "invalid session id");
        return AG_ERR_INVALID;
    }
    char 绝对工作区[PATH_MAX];
    char 绝对会话[PATH_MAX];
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !解析会话路径(绝对工作区, 标识, NULL, 绝对会话,
                    sizeof(绝对会话))) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime path");
        return AG_ERR_INVALID;
    }
    (void)绝对会话;
    pthread_mutex_lock(&管理器->锁);
    会话槽 *前一个 = NULL;
    会话槽 *槽 = 管理器->列表;
    while (槽) {
        if (strcmp(槽->标识, 标识) == 0 &&
            strcmp(槽->工作区, 绝对工作区) == 0) {
            break;
        }
        前一个 = 槽;
        槽 = 槽->下一个;
    }
    if (!槽) {
        pthread_mutex_unlock(&管理器->锁);
        return AG_OK;
    }
    if (槽->运行中) {
        pthread_mutex_unlock(&管理器->锁);
        设置错误(错误, AG_ERR_BUSY, "session is running");
        return AG_ERR_BUSY;
    }
    (void)前一个;
    /* 调用方可能还持有 ag_agent*，或回合线程还在使用槽；统一置待丢弃，
     * 由 释放代理/回合线程 在最后一个使用者退出后销毁。 */
    槽->待丢弃 = true;
    会话槽 *待释放 = 摘除待丢弃槽锁定(管理器, 槽);
    pthread_mutex_unlock(&管理器->锁);
    if (待释放) {
        通知槽结束(待释放);
        释放槽(待释放);
    }
    return AG_OK;
}

/* 调用方已持有 管理器->锁；查找槽的显式会话路径，找不到时退回默认路径。 */
static bool 槽模型路径锁定(运行时状态 *管理器, const char *绝对工作区,
                          const char *标识, char *路径, size_t 容量)
{
    char 默认会话[PATH_MAX];
    会话槽 *槽 = 查找槽锁定(管理器, 绝对工作区, 标识);
    if (槽 && 槽->会话路径 && *槽->会话路径 &&
        模型配置路径(槽->会话路径, 路径, 容量)) {
        return true;
    }
    if (!解析会话路径(绝对工作区, 标识, NULL, 默认会话,
                    sizeof(默认会话))) {
        return false;
    }
    return 模型配置路径(默认会话, 路径, 容量);
}

static bool 槽模型路径(运行时状态 *管理器, const char *绝对工作区,
                        const char *标识, char *路径, size_t 容量)
{
    pthread_mutex_lock(&管理器->锁);
    bool 成功 = 槽模型路径锁定(管理器, 绝对工作区, 标识, 路径, 容量);
    pthread_mutex_unlock(&管理器->锁);
    return 成功;
}

static int 运行时读取模型配置(void *用户, const char *工作区,
                              const char *标识, char *档案,
                              size_t 档案容量, char *思考强度,
                              size_t 思考容量, ag_error *错误)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识) || !档案 || 档案容量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid session model read");
        return AG_ERR_INVALID;
    }
    char 绝对工作区[PATH_MAX];
    char 路径[PATH_MAX];
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !槽模型路径(管理器, 绝对工作区, 标识, 路径, sizeof(路径))) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime path");
        return AG_ERR_INVALID;
    }
    档案[0] = '\0';
    if (思考强度 && 思考容量) {
        思考强度[0] = '\0';
    }
    const ag_config *全局 = 取代理配置(管理器->上下文);
    if (读取模型配置文件(路径, 档案, 档案容量, 思考强度, 思考容量) &&
        按名称取模型档案(全局, 档案)) {
        return AG_OK;
    }
    const char *默认 = 全局 && 全局->当前模型档案 && *全局->当前模型档案
                           ? 全局->当前模型档案
                           : (全局 && 全局->模型档案数量 > 0
                                  ? 全局->模型档案[0].名称
                                  : NULL);
    if (!默认 || !*默认 || 复制字符串(档案, 默认, 档案容量) >= 档案容量) {
        档案[0] = '\0';
        设置错误(错误, AG_ERR_INVALID, "no model profile configured");
        return AG_ERR_INVALID;
    }
    if (思考强度 && 思考容量) {
        思考强度[0] = '\0';
    }
    return AG_OK;
}

static int 运行时设置模型配置(void *用户, const char *工作区,
                              const char *标识, const char *档案,
                              const char *思考强度, ag_error *错误)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识) || !档案 || !*档案) {
        设置错误(错误, AG_ERR_INVALID, "invalid session model update");
        return AG_ERR_INVALID;
    }
    const ag_config *全局 = 取代理配置(管理器->上下文);
    if (!按名称取模型档案(全局, 档案)) {
        设置错误(错误, AG_ERR_INVALID, "model profile not found: %s", 档案);
        return AG_ERR_INVALID;
    }
    char 绝对工作区[PATH_MAX];
    char 路径[PATH_MAX];
    待销毁槽代理 待销毁 = {0};
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !槽模型路径(管理器, 绝对工作区, 标识, 路径, sizeof(路径))) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime path");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&管理器->锁);
    会话槽 *槽 = 查找槽锁定(管理器, 绝对工作区, 标识);
    if (槽 && 槽->运行中) {
        pthread_mutex_unlock(&管理器->锁);
        设置错误(错误, AG_ERR_BUSY, "session is running");
        return AG_ERR_BUSY;
    }
    char *档案副本 = NULL;
    char *强度副本 = NULL;
    if (槽) {
        档案副本 = 复制文本(档案);
        强度副本 = 思考强度 && *思考强度
                       ? 复制文本(思考强度) : NULL;
        if (!档案副本 || (思考强度 && *思考强度 && !强度副本)) {
            free(档案副本);
            free(强度副本);
            pthread_mutex_unlock(&管理器->锁);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
    }
    if (!写入模型配置文件(路径, 档案, 思考强度, 错误)) {
        free(档案副本);
        free(强度副本);
        pthread_mutex_unlock(&管理器->锁);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    if (槽) {
        free(槽->模型档案);
        free(槽->思考强度);
        槽->模型档案 = 档案副本;
        槽->思考强度 = 强度副本;
        /* 运行中已在上方拒绝；没有借用者时立刻摘除旧代理，销毁放到解锁后，
         * 避免持锁 join 工作线程。 */
        槽->需要重建 = true;
        if (槽->借用 == 0) {
            摘除槽代理锁定(槽, &待销毁);
        }
    }
    pthread_mutex_unlock(&管理器->锁);
    销毁摘除槽代理(&待销毁);
    return AG_OK;
}

static int 运行时删除模型配置(void *用户, const char *工作区,
                              const char *标识, ag_error *错误)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识)) {
        设置错误(错误, AG_ERR_INVALID, "invalid session model delete");
        return AG_ERR_INVALID;
    }
    char 绝对工作区[PATH_MAX];
    char 路径[PATH_MAX];
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !槽模型路径(管理器, 绝对工作区, 标识, 路径, sizeof(路径))) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime path");
        return AG_ERR_INVALID;
    }
    unlink(路径);
    return AG_OK;
}

/* 配置变更前丢弃空闲 Agent：不立即重建，否则 agent.domain 的配置检查
 * 仍会看到“存在活动 Agent”。下一次确保会话时用新配置创建。 */
static int 运行时重建空闲(void *用户, ag_error *错误)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器) {
        设置错误(错误, AG_ERR_INVALID, "invalid session runtime");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&管理器->锁);
    if (管理器->运行数量 > 0) {
        pthread_mutex_unlock(&管理器->锁);
        设置错误(错误, AG_ERR_BUSY, "sessions are running");
        return AG_ERR_BUSY;
    }
    size_t 数量 = 0;
    for (会话槽 *槽 = 管理器->列表; 槽; 槽 = 槽->下一个) {
        if (槽->待运行数量 > 0) {
            pthread_mutex_unlock(&管理器->锁);
            设置错误(错误, AG_ERR_BUSY, "sessions have queued turns");
            return AG_ERR_BUSY;
        }
        数量++;
    }
    待销毁槽代理 *待销毁 =
        数量 ? calloc(数量, sizeof(*待销毁)) : NULL;
    if (数量 && !待销毁) {
        pthread_mutex_unlock(&管理器->锁);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    size_t 已摘除 = 0;
    for (会话槽 *槽 = 管理器->列表; 槽; 槽 = 槽->下一个) {
        槽->需要重建 = true;
        if (槽->借用 == 0) {
            摘除槽代理锁定(槽, &待销毁[已摘除++]);
        }
    }
    pthread_mutex_unlock(&管理器->锁);
    for (size_t 索引 = 0; 索引 < 已摘除; 索引++) {
        销毁摘除槽代理(&待销毁[索引]);
    }
    free(待销毁);
    return AG_OK;
}

static size_t 运行时槽数量(void *用户)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器) {
        return 0;
    }
    pthread_mutex_lock(&管理器->锁);
    size_t 数量 = 0;
    for (会话槽 *槽 = 管理器->列表; 槽; 槽 = 槽->下一个) {
        数量++;
    }
    pthread_mutex_unlock(&管理器->锁);
    return 数量;
}

static int 运行时设置内部(void *用户, const char *工作区,
                         const char *标识, bool 内部, ag_error *错误)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识)) {
        设置错误(错误, AG_ERR_INVALID, "invalid internal session request");
        return AG_ERR_INVALID;
    }
    char 绝对工作区[PATH_MAX];
    char 绝对会话[PATH_MAX];
    if (!解析工作区(工作区, 绝对工作区, sizeof(绝对工作区)) ||
        !解析会话路径(绝对工作区, 标识, NULL, 绝对会话,
                    sizeof(绝对会话))) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime path");
        return AG_ERR_INVALID;
    }
    (void)绝对会话;
    pthread_mutex_lock(&管理器->锁);
    会话槽 *槽 = 查找槽锁定(管理器, 绝对工作区, 标识);
    if (!槽) {
        槽 = 确保槽锁定(管理器, 绝对工作区, 标识, 绝对会话, 错误);
    }
    if (!槽) {
        pthread_mutex_unlock(&管理器->锁);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    槽->内部 = 内部;
    pthread_mutex_unlock(&管理器->锁);
    return AG_OK;
}

static int 运行时追加界面事件(void *用户, const char *工作区,
                            const char *标识, const char *JSON,
                            ag_error *错误)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器 || !合法标识(标识) || !JSON || !*JSON) {
        设置错误(错误, AG_ERR_INVALID, "invalid UI event request");
        return AG_ERR_INVALID;
    }
    ag_agent *代理 = 运行时取代理(用户, 工作区, 标识);
    if (!代理) {
        设置错误(错误, AG_ERR_INVALID, "session agent unavailable");
        return AG_ERR_INVALID;
    }
    int 结果码 = 代理->操作 && 代理->操作->追加界面事件
                     ? 代理->操作->追加界面事件(代理, JSON, 错误)
                     : AG_ERR_UNSUPPORTED;
    运行时释放代理(用户, 工作区, 标识);
    return 结果码;
}

static char *运行时工具任务列表(void *用户, const char *工作区,
                              const char *标识, ag_error *错误)
{
    (void)用户;
    if (标识 && *标识 && !合法标识(标识)) {
        设置错误(错误, AG_ERR_INVALID, "invalid session id");
        return NULL;
    }
    return ReAct列出工具输出(工作区, 标识, 错误);
}

static const ag_session_runtime_ops 运行时操作 = {
    .设置回调 = 运行时设置回调,
    .确保会话 = 运行时确保会话,
    .启动回合 = 运行时启动回合,
    .取消 = 运行时取消,
    .运行中 = 运行时运行中,
    .任意运行中 = 运行时任意运行中,
    .代理 = 运行时取代理,
    .释放代理 = 运行时释放代理,
    .丢弃会话 = 运行时丢弃会话,
    .读取模型配置 = 运行时读取模型配置,
    .设置模型配置 = 运行时设置模型配置,
    .删除模型配置 = 运行时删除模型配置,
    .重建空闲 = 运行时重建空闲,
    .槽数量 = 运行时槽数量,
    .设置内部 = 运行时设置内部,
    .注册进程 = 运行时注册进程,
    .注销进程 = 运行时注销进程,
    .查找进程会话 = 运行时查找进程会话,
    .追加界面事件 = 运行时追加界面事件,
    .工具任务列表 = 运行时工具任务列表,
};

static void 销毁运行时(void *用户)
{
    运行时状态 *管理器 = (运行时状态 *)用户;
    if (!管理器) {
        return;
    }
    pthread_mutex_lock(&管理器->锁);
    管理器->关闭 = true;
    for (会话槽 *槽 = 管理器->列表; 槽; 槽 = 槽->下一个) {
        if (槽->运行中 && 槽->代理) {
            atomic_store(&槽->取消请求, true);
            取消代理(槽->代理);
        }
    }
    while (管理器->运行数量 > 0) {
        pthread_cond_wait(&管理器->空闲条件, &管理器->锁);
    }
    pthread_mutex_unlock(&管理器->锁);
    会话槽 *槽 = 管理器->列表;
    while (槽) {
        会话槽 *下一个 = 槽->下一个;
        槽->下一个 = NULL;
        释放槽(槽);
        槽 = 下一个;
    }
    进程归属 *进程 = 管理器->进程列表;
    while (进程) {
        进程归属 *下一个 = 进程->下一个;
        free(进程->工作区);
        free(进程->会话标识);
        free(进程);
        进程 = 下一个;
    }
    pthread_mutex_destroy(&管理器->进程锁);
    pthread_cond_destroy(&管理器->空闲条件);
    pthread_mutex_destroy(&管理器->锁);
    释放代理域(管理器->域);
    free(管理器);
}

static int 运行时插件应用(ag_context 上下文, const char *配置JSON,
                          ag_error *错误)
{
    (void)配置JSON;
    运行时状态 *管理器 = 分配清零内存(1, sizeof(*管理器));
    if (!管理器) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    管理器->上下文 = 上下文;
    管理器->域 = 获取代理域(上下文, 错误);
    if (!管理器->域) {
        free(管理器);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    if (pthread_mutex_init(&管理器->锁, NULL) != 0) {
        free(管理器);
        设置错误(错误, AG_ERR_IO, "cannot initialize session runtime");
        return AG_ERR_IO;
    }
    if (pthread_cond_init(&管理器->空闲条件, NULL) != 0) {
        pthread_mutex_destroy(&管理器->锁);
        free(管理器);
        设置错误(错误, AG_ERR_IO, "cannot initialize session runtime");
        return AG_ERR_IO;
    }
    if (pthread_mutex_init(&管理器->进程锁, NULL) != 0) {
        pthread_cond_destroy(&管理器->空闲条件);
        pthread_mutex_destroy(&管理器->锁);
        free(管理器);
        设置错误(错误, AG_ERR_IO, "cannot initialize process registry");
        return AG_ERR_IO;
    }
    int 结果码 = 添加上下文清理(上下文, 销毁运行时, 管理器, 错误);
    if (结果码 != AG_OK) {
        销毁运行时(管理器);
        return 结果码;
    }
    管理器->接口.操作 = &运行时操作;
    管理器->接口.状态 = 管理器;
    结果码 = 添加上下文接口(上下文, "session-runtime", &管理器->接口, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    return AG_OK;
}

const ag_plugin_v2 ag_plugin_session_runtime = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "session.runtime",
    .名称 = "Concurrent session runtime",
    .版本 = "1.0.0",
    .描述 = "Runs one agent per session, with independent workspace and "
            "session file, so foreground and background sessions can run "
            "at the same time.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 代理域依赖,
    .应用 = 运行时插件应用,
};
