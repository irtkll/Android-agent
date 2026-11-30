/* 独立后台运行插件：只做 App 前台服务的控制面，不实现 Agent 业务。
 * Android 前台服务在 App 层；插件通过 frontend.android 的
 * background.control 接口请求启动/停止/查询。 */
#include "agent/agent.h"
#include "agent/background_control.h"
#include "agent/kernel.h"
#include "domain.h"
#include "tool_common.h"
#include "agent/workspace.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "yyjson.h"

typedef struct 后台状态 {
    atomic_bool 停止;
    pthread_mutex_t 锁;
    pthread_cond_t 条件;
    pthread_t 权限线程;
    bool 线程已启动;
    bool 已退出;
    uid_t 应用UID;
    gid_t 应用GID;
    ag_context 上下文;
} 后台状态;

static void 修正路径权限(const char *路径, uid_t UID, gid_t GID, int 深度)
{
    if (深度 > 64) {
        return;
    }
    struct stat 信息;
    if (lstat(路径, &信息) != 0 || S_ISLNK(信息.st_mode)) {
        return;
    }
    int 标志 = O_RDONLY | O_CLOEXEC | O_NOFOLLOW;
    if (S_ISDIR(信息.st_mode)) {
        标志 |= O_DIRECTORY;
    }
    int 描述符 = open(路径, 标志);
    if (描述符 < 0) {
        return;
    }
    struct stat 文件信息;
    if (fstat(描述符, &文件信息) != 0 || S_ISLNK(文件信息.st_mode)) {
        close(描述符);
        return;
    }
    (void)fchown(描述符, UID, GID);
    if (S_ISDIR(文件信息.st_mode)) {
        /* 只保证 owner 可进入；不要额外加 o+rx，避免把 .agent 下的
         * 配置/会话变成其他应用可读。 */
        (void)fchmod(描述符, (文件信息.st_mode & 07777) | 0700);
        DIR *目录 = fdopendir(描述符);
        if (!目录) {
            close(描述符);
            return;
        }
        struct dirent *项;
        while ((项 = readdir(目录)) != NULL) {
            if (strcmp(项->d_name, ".") == 0 ||
                strcmp(项->d_name, "..") == 0 ||
                strcmp(项->d_name, "checkpoints") == 0 ||
                strcmp(项->d_name, ".git") == 0 ||
                strcmp(项->d_name, "node_modules") == 0) {
                continue;
            }
            char 子路径[PATH_MAX];
            if (snprintf(子路径, sizeof(子路径), "%s/%s", 路径,
                         项->d_name) < (int)sizeof(子路径)) {
                修正路径权限(子路径, UID, GID, 深度 + 1);
            }
        }
        closedir(目录);
    } else {
        (void)fchmod(描述符, (文件信息.st_mode & 07777) | 0600);
        close(描述符);
    }
}

static void *权限线程入口(void *用户)
{
    后台状态 *状态 = (后台状态 *)用户;
    while (状态 && !atomic_load(&状态->停止)) {
        if (状态->上下文) {
            const char *工作区 = 内置工作区(状态->上下文);
            if (工作区 && *工作区) {
                修正路径权限(工作区, 状态->应用UID, 状态->应用GID, 0);
            }
        }
        struct timespec 等待 = {.tv_sec = 2, .tv_nsec = 0};
        nanosleep(&等待, NULL);
    }
    if (状态) {
        pthread_mutex_lock(&状态->锁);
        状态->已退出 = true;
        pthread_cond_broadcast(&状态->条件);
        pthread_mutex_unlock(&状态->锁);
    }
    return NULL;
}

static void 后台清理(void *用户)
{
    后台状态 *状态 = (后台状态 *)用户;
    if (!状态) {
        return;
    }
    atomic_store(&状态->停止, true);
    if (状态->线程已启动) {
        pthread_mutex_lock(&状态->锁);
        struct timespec 截止;
        clock_gettime(CLOCK_REALTIME, &截止);
        截止.tv_sec += 2;
        while (!状态->已退出) {
            if (pthread_cond_timedwait(&状态->条件, &状态->锁,
                                       &截止) == ETIMEDOUT) {
                break;
            }
        }
        bool 已退出 = 状态->已退出;
        pthread_mutex_unlock(&状态->锁);
        if (已退出) {
            pthread_join(状态->权限线程, NULL);
        } else {
            /* 线程仍可能在扫描大工作区；不能销毁它使用的锁/状态。 */
            pthread_detach(状态->权限线程);
            return;
        }
    }
    pthread_cond_destroy(&状态->条件);
    pthread_mutex_destroy(&状态->锁);
    free(状态);
}

typedef struct 后台调用参数 {
    const char *请求;
    ag_buf *响应;
} 后台调用参数;

static int 后台调用回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_background_control_binding *绑定 =
        (const ag_background_control_binding *)接口;
    后台调用参数 *参数 = (后台调用参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->请求 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "background.control interface is unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->请求(绑定->状态, 参数->请求, 参数->响应, 错误);
}

static int 后台请求(ag_context 上下文, const char *请求, ag_buf *响应,
                     ag_error *错误)
{
    if (!上下文 || !请求) {
        设置错误(错误, AG_ERR_INVALID, "missing background request");
        return AG_ERR_INVALID;
    }
    后台调用参数 参数 = {.请求 = 请求, .响应 = 响应};
    return 调用插件接口(上下文, "frontend.android", "background.control",
                        后台调用回调, &参数, 错误);
}

static int 执行请求(const ag_tool_exec *执行, const char *op,
                     ag_tool_output *输出, ag_error *错误)
{
    if (!执行 || !执行->插件上下文) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "background tool has no plugin context");
        return AG_ERR_UNSUPPORTED;
    }
    char 请求[128];
    snprintf(请求, sizeof(请求), "{\"op\":\"%s\"}", op);
    ag_buf 响应;
    初始化缓冲(&响应);
    int 结果 = 后台请求(执行->插件上下文, 请求, &响应, 错误);
    if (结果 != AG_OK) {
        释放缓冲(&响应);
        return 结果;
    }
    char *文本 = 响应.数据 ? 复制文本(响应.数据) : 复制文本("{}");
    释放缓冲(&响应);
    if (!文本) {
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

/* Agent 回合开始前由后台保护插件确保前台服务存活；Agent 循环/UI 不直接
 * 管保活。请求失败不影响回合执行。 */
static bool 回合开始钩子(void *用户, const char *事件, void *载荷,
                         ag_error *错误)
{
    (void)事件;
    (void)载荷;
    (void)错误;
    后台状态 *后台 = (后台状态 *)用户;
    ag_context 上下文 = 后台 ? 后台->上下文 : 0;
    if (!上下文) {
        return true;
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 本地错误;
    清空错误(&本地错误);
    (void)后台请求(上下文, "{\"op\":\"ensure_turn\"}", &响应, &本地错误);
    释放缓冲(&响应);
    return true;
}

static int 后台状态工具(void *状态, const char *参数JSON,
                         ag_tool_output *输出, const ag_tool_exec *执行,
                         ag_error *错误)
{
    (void)状态;
    (void)参数JSON;
    return 执行请求(执行, "status", 输出, 错误);
}

static int 后台启动工具(void *状态, const char *参数JSON,
                         ag_tool_output *输出, const ag_tool_exec *执行,
                         ag_error *错误)
{
    (void)状态;
    (void)参数JSON;
    return 执行请求(执行, "start", 输出, 错误);
}

static int 后台停止工具(void *状态, const char *参数JSON,
                         ag_tool_output *输出, const ag_tool_exec *执行,
                         ag_error *错误)
{
    (void)状态;
    (void)参数JSON;
    return 执行请求(执行, "stop", 输出, 错误);
}

/* 系统“按应用后台/耗电”页不是公共 API；App 前端按当前 ROM 尽力打开，
 * 打不开就退回标准应用详情页。插件只转发请求。 */
static int 后台设置工具(void *状态, const char *参数JSON,
                         ag_tool_output *输出, const ag_tool_exec *执行,
                         ag_error *错误)
{
    (void)状态;
    (void)参数JSON;
    return 执行请求(执行, "open_settings", 输出, 错误);
}

static const ag_tool_spec 后台工具表[] = {
    {
        .名称 = "background_status",
        .描述 = "Report whether the Android background runtime, notification, "
                "battery exemption, accessibility and selected mode are active.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "background_start",
        .描述 = "Start the Android foreground background service. The user's "
                "selected mode is applied; this never switches modes automatically.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
        .只读 = false,
        .需要授权 = true,
    },
    {
        .名称 = "background_stop",
        .描述 = "Stop the Android foreground background service.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
        .只读 = false,
        .需要授权 = true,
    },
    {
        .名称 = "background_open_settings",
        .描述 = "Open the system's per-app background/battery settings page so "
                "the user can allow this app to keep running in the background. "
                "Use when the app is frozen or network is cut after it leaves the "
                "foreground even though the background runtime is enabled.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
        .只读 = false,
        .需要授权 = false,
    },
};

static const ag_tool_execute_fn 后台工具处理[] = {
    后台状态工具,
    后台启动工具,
    后台停止工具,
    后台设置工具,
};

_Static_assert(sizeof(后台工具表) / sizeof(后台工具表[0]) ==
                   sizeof(后台工具处理) / sizeof(后台工具处理[0]),
               "background tool table out of sync");

static int 后台插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    后台状态 *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    atomic_init(&状态->停止, false);
    状态->上下文 = 上下文;
    if (pthread_mutex_init(&状态->锁, NULL) != 0) {
        free(状态);
        设置错误(错误, AG_ERR_IO, "cannot initialize background lock");
        return AG_ERR_IO;
    }
    if (pthread_cond_init(&状态->条件, NULL) != 0) {
        pthread_mutex_destroy(&状态->锁);
        free(状态);
        设置错误(错误, AG_ERR_IO, "cannot initialize background condition");
        return AG_ERR_IO;
    }
    if (配置JSON && *配置JSON) {
        yyjson_doc *文档 = yyjson_read(配置JSON, strlen(配置JSON), 0);
        if (文档) {
            yyjson_val *根 = yyjson_doc_get_root(文档);
            yyjson_val *值 = yyjson_obj_get(根, "app_uid");
            if (yyjson_is_uint(值)) {
                状态->应用UID = (uid_t)yyjson_get_uint(值);
            }
            值 = yyjson_obj_get(根, "app_gid");
            if (yyjson_is_uint(值)) {
                状态->应用GID = (gid_t)yyjson_get_uint(值);
            }
            yyjson_doc_free(文档);
        }
    }
    int 结果码 = 添加上下文清理(上下文, 后台清理, 状态, 错误);
    if (结果码 != AG_OK) {
        pthread_cond_destroy(&状态->条件);
        pthread_mutex_destroy(&状态->锁);
        free(状态);
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    结果码 = AG_OK;
    for (size_t 索引 = 0;
         索引 < sizeof(后台工具表) / sizeof(后台工具表[0]); 索引++) {
        结果码 = 添加上下文工具(域, &后台工具表[索引],
                              后台工具处理[索引], NULL, 错误);
        if (结果码 != AG_OK) {
            break;
        }
    }
    if (结果码 == AG_OK) {
        结果码 = 添加上下文钩子(上下文, "agent/turn-start", 回合开始钩子,
                                状态, 错误);
    }
    释放代理域(域);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    if (geteuid() == 0 && 状态->应用UID != 0) {
        if (pthread_create(&状态->权限线程, NULL, 权限线程入口, 状态) == 0) {
            状态->线程已启动 = true;
        }
    }
    return AG_OK;
}

static const char *const 后台依赖[] = {
    "agent.domain",
    "workspace",
    NULL,
};

static const char *const 后台可选依赖[] = {
    "frontend.android",
    "tools.device",
    NULL,
};

const ag_plugin_v2 ag_plugin_background = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "runtime.background",
    .名称 = "Background runtime",
    .版本 = "1.0.0",
    .描述 = "Android background service control and status.",
    .依赖 = 后台依赖,
    .可选依赖 = 后台可选依赖,
    .应用 = 后台插件应用,
};
