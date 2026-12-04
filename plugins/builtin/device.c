/* 手机控制工具插件。
 *
 * 桌面宿主通过 adb 操作已连接的 Android 设备；Android 宿主通过 root su
 * 直接操作本机。两种后端共用同一套“执行远程 shell 命令 + 截图 + UI 层级”
 * 逻辑，不在 Java/App 进程里放任何业务分支。
 *
 * 设计目标与 ZCode 的 computer use 对齐：先看 UI（uiautomator 层级），
 * 再用坐标或文本定位点击；截图写入工作区供人查看或由支持视觉的模型以
 * @path 附加。 */
#include "agent/kernel.h"
#include "agent/path_safety.h"

#include "domain.h"
#include "agent/runtime.h"
#include "tool_common.h"
#include "agent/workspace.h"
#include "adb_client.h"
#include "adb_pairing.h"
#include "agent/device_control.h"
#include "agent/device_input.h"

#include "sha256.h"
#include "插件宿主/util.h"
#include "yyjson.h"
#include "uiauto_jar_data.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define 设备命令输出上限 (1u * 1024u * 1024u)
#define 设备截屏输出上限 (32u * 1024u * 1024u)
#define 设备界面输出上限 (8u * 1024u * 1024u)
#define 设备界面文本上限 (256u * 1024u)
#define 设备界面节点上限 2000
#define 设备文本输入上限 4096
#define 设备命令长度上限 16384
#define 原始输入缓存数量 256

typedef struct 原始输入事件 {
    int64_t 时间毫秒;
    char 动作[16];
    int 屏幕x;
    int 屏幕y;
} 原始输入事件;

typedef enum 设备后端 {
    设备后端_自动 = 0,
    设备后端_ADB,
    设备后端_SU,
    设备后端_无障碍,
    设备后端_本地外壳,
} 设备后端;

typedef struct 设备状态 {
    ag_context 上下文;
    ag_device_input_binding 输入绑定;
    设备后端 后端;
    设备后端 解析后端;
    bool 已准备;
    bool 已启用; /* 设备控制开关；关闭后普通设备工具直接报错 */
    char 实际后端[32];
    char ADB路径[PATH_MAX];
    char SU路径[PATH_MAX];
    char 序列号[128];
    bool 允许外壳;
    int64_t 命令超时毫秒;
    char 截图目录[128];
    int 界面助手状态; /* 0 未知，1 可用，-1 不可用 */
    int 界面助手策略; /* 0 未知，>0 已验证的启动方式，-1 全部失败 */
    int64_t 界面助手重试时间; /* 全部失败后的退避截止时间 */
    int 浮窗支持状态; /* 0 未知，1 ColorOS 小窗，-1 不支持 */
    char 界面助手路径[160];
    char 界面助手摘要[65];
    char 界面助手最后错误[1024];
    int ADB键盘状态; /* 0 未知，1 可用，-1 不可用 */
    int IME状态; /* 0 未知，1 AndroidAgent 输入桥可用，-1 不可用 */
    bool 已尝试安全设置授权;
    char ADB模式[16];
    char ADB主机[128];
    int ADB端口;
    char ADB密钥[PATH_MAX];
    char ADB认证[16]; /* classic / wireless */
    char ADB无线主机[128];
    int ADB无线端口;
    char ADB设备GUID[128];
    bool ADB无线已配对;
    bool ADB内部;
    int 缓存屏宽;
    int 缓存屏高;
    int64_t 缓存屏幕时间;
    int 虚拟屏幕号; /* 0 表示未知/未创建 */
    int 虚拟屏幕宽;
    int 虚拟屏幕高;
    int 虚拟屏幕密度;
    adb客户端 内置ADB;
    /* ADB getevent 被动输入流；独立 adb 客户端，不能和工具命令抢同一
     * transport 的锁。线程只做 socket I/O，不调用插件接口。 */
    adb客户端 原始输入ADB;
    pthread_t 原始输入线程;
    atomic_bool 原始输入运行;
    pthread_mutex_t 原始输入锁;
    原始输入事件 原始输入事件[原始输入缓存数量];
    size_t 原始输入数量;
    int 原始输入X最大;
    int 原始输入Y最大;
    int 原始输入屏宽;
    int 原始输入屏高;
} 设备状态;

static void 启动原始输入线程(设备状态 *状态);
static void 停止原始输入线程(设备状态 *状态);

static int 设备虚拟屏幕工具(void *用户, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误);

/* 现有设备工具在 display>0 时转交给虚拟屏实现；display=0/省略走物理屏。 */
static bool 取显示号参数(yyjson_doc *文档, int *显示号)
{
    if (!文档 || !显示号) {
        return false;
    }
    yyjson_val *值 = yyjson_obj_get(yyjson_doc_get_root(文档), "display");
    if (yyjson_is_int(值) && yyjson_get_sint(值) > 0) {
        *显示号 = (int)yyjson_get_sint(值);
        return true;
    }
    return false;
}

static int 分派虚拟工具(设备状态 *状态, const ag_tool_exec *执行,
                      const char *动作, yyjson_doc *参数文档,
                      ag_tool_output *输出, ag_error *错误)
{
    yyjson_mut_doc *新 = yyjson_mut_doc_new(NULL);
    if (!新) {
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_val_mut_copy(新,
                                            yyjson_doc_get_root(参数文档));
    if (!根) {
        yyjson_mut_doc_free(新);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_doc_set_root(新, 根);
    yyjson_mut_obj_add_str(新, 根, "action", 动作);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(新, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(新);
    if (!JSON) {
        return 工具错误(输出, "out of memory");
    }
    int 结果 = 设备虚拟屏幕工具(状态, JSON, 输出, 执行, 错误);
    free(JSON);
    return 结果;
}

static bool 读取代理窗口矩形(设备状态 *状态, const ag_tool_exec *执行,
                           int *左, int *上, int *右, int *下);


typedef struct 命令结果 {
    ag_buf 标准输出;
    ag_buf 标准错误;
    int 退出码;
    bool 超时;
    bool 已取消;
    bool 输出截断;
    bool 错误截断;
} 命令结果;

static void 初始化命令结果(命令结果 *结果)
{
    memset(结果, 0, sizeof(*结果));
    初始化缓冲(&结果->标准输出);
    初始化缓冲(&结果->标准错误);
    结果->退出码 = -1;
}

static void 释放命令结果(命令结果 *结果)
{
    if (!结果) {
        return;
    }
    释放缓冲(&结果->标准输出);
    释放缓冲(&结果->标准错误);
}

static bool 工具已取消(const ag_tool_exec *执行)
{
    return 执行 && 执行->取消检查 &&
           执行->取消检查(执行->取消用户);
}

static bool 等待毫秒(int64_t 毫秒, const ag_tool_exec *执行)
{
    if (毫秒 <= 0) {
        return true;
    }
    int64_t 截止 = 当前毫秒() + 毫秒;
    for (;;) {
        if (工具已取消(执行)) {
            return false;
        }
        int64_t 剩余 = 截止 - 当前毫秒();
        if (剩余 <= 0) {
            return true;
        }
        struct timespec 睡眠 = {
            .tv_sec = 0,
            .tv_nsec = (long)((剩余 > 50 ? 50 : 剩余) * 1000000LL),
        };
        nanosleep(&睡眠, NULL);
    }
}

static void 追加有限(ag_buf *缓冲, const char *数据, size_t 长度,
                     size_t 上限, bool *已截断)
{
    if (缓冲->长度 >= 上限) {
        *已截断 = true;
        return;
    }
    size_t 剩余 = 上限 - 缓冲->长度;
    if (长度 > 剩余) {
        *已截断 = true;
        长度 = 剩余;
    }
    缓冲追加(缓冲, 数据, 长度);
}

/* dumpsys 等工具会输出 NUL 字节，JSON 字符串和 grep 都会被截断。 */
static void 清洗NUL(ag_buf *缓冲)
{
    if (!缓冲 || !缓冲->数据 || 缓冲->长度 == 0) {
        return;
    }
    size_t 写入 = 0;
    for (size_t 索引 = 0; 索引 < 缓冲->长度; 索引++) {
        if (缓冲->数据[索引] != '\0') {
            缓冲->数据[写入++] = 缓冲->数据[索引];
        }
    }
    缓冲->数据[写入] = '\0';
    缓冲->长度 = 写入;
}

/* 运行一个程序并分别捕获 stdout/stderr；支持超时、取消和输出上限。
 * 子进程放进独立进程组，超时/取消时整组 SIGKILL。 */
static int 运行程序(char *const 参数[], int64_t 超时毫秒,
                    size_t 输出上限, const ag_tool_exec *执行,
                    命令结果 *结果, ag_error *错误)
{
    if (!参数 || !参数[0] || !*参数[0] || !结果) {
        设置错误(错误, AG_ERR_INVALID, "missing device command");
        return AG_ERR_INVALID;
    }
    int 输出管[2] = {-1, -1};
    int 错误管[2] = {-1, -1};
    if (pipe(输出管) != 0) {
        设置错误(错误, AG_ERR_IO, "pipe: %s", strerror(errno));
        return AG_ERR_IO;
    }
    if (pipe(错误管) != 0) {
        设置错误(错误, AG_ERR_IO, "pipe: %s", strerror(errno));
        close(输出管[0]);
        close(输出管[1]);
        return AG_ERR_IO;
    }
    pid_t 子进程 = fork();
    if (子进程 < 0) {
        设置错误(错误, AG_ERR_IO, "fork: %s", strerror(errno));
        close(输出管[0]);
        close(输出管[1]);
        close(错误管[0]);
        close(错误管[1]);
        return AG_ERR_IO;
    }
    if (子进程 == 0) {
        setpgid(0, 0);
        close(输出管[0]);
        close(错误管[0]);
        if (dup2(输出管[1], STDOUT_FILENO) < 0 ||
            dup2(错误管[1], STDERR_FILENO) < 0) {
            _exit(127);
        }
        close(输出管[1]);
        close(错误管[1]);
        int 空 = open("/dev/null", O_RDONLY);
        if (空 >= 0) {
            (void)dup2(空, STDIN_FILENO);
            close(空);
        }
        signal(SIGPIPE, SIG_DFL);
        关闭继承描述符();
        execvp(参数[0], 参数);
        _exit(127);
    }
    close(输出管[1]);
    close(错误管[1]);
    int 描述符[2] = {输出管[0], 错误管[0]};
    for (size_t 索引 = 0; 索引 < 2; 索引++) {
        int 标志 = fcntl(描述符[索引], F_GETFL, 0);
        if (标志 >= 0) {
            (void)fcntl(描述符[索引], F_SETFL, 标志 | O_NONBLOCK);
        }
    }
    bool 打开[2] = {true, true};
    int64_t 截止 = 当前毫秒() + (超时毫秒 > 0 ? 超时毫秒 : 20000);
    bool 强制结束 = false;
    while (打开[0] || 打开[1]) {
        if (工具已取消(执行)) {
            结果->已取消 = true;
            强制结束 = true;
            break;
        }
        int64_t 剩余 = 截止 - 当前毫秒();
        if (剩余 <= 0) {
            结果->超时 = true;
            强制结束 = true;
            break;
        }
        struct pollfd 轮询[2] = {
            {.fd = 打开[0] ? 描述符[0] : -1, .events = POLLIN},
            {.fd = 打开[1] ? 描述符[1] : -1, .events = POLLIN},
        };
        int 轮询结果 = poll(轮询, 2, (int)(剩余 > 100 ? 100 : 剩余));
        if (轮询结果 < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (轮询结果 == 0) {
            continue;
        }
        for (int 索引 = 0; 索引 < 2; 索引++) {
            if (!打开[索引] || 轮询[索引].revents == 0) {
                continue;
            }
            char 块[8192];
            for (;;) {
                ssize_t 数量 = read(描述符[索引], 块, sizeof(块));
                if (数量 > 0) {
                    if (索引 == 0) {
                        追加有限(&结果->标准输出, 块, (size_t)数量,
                                 输出上限, &结果->输出截断);
                    } else {
                        追加有限(&结果->标准错误, 块, (size_t)数量,
                                 输出上限, &结果->错误截断);
                    }
                    continue;
                }
                if (数量 < 0 && errno == EINTR) {
                    continue;
                }
                if (数量 < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    break;
                }
                打开[索引] = false;
                close(描述符[索引]);
                break;
            }
        }
    }
    if (强制结束) {
        (void)kill(-子进程, SIGKILL);
        (void)kill(子进程, SIGKILL);
        /* 给管道一个短暂的排空窗口，避免把已写出的错误丢掉。 */
        int64_t 排空截止 = 当前毫秒() + 200;
        while ((打开[0] || 打开[1]) && 当前毫秒() < 排空截止) {
            struct pollfd 轮询[2] = {
                {.fd = 打开[0] ? 描述符[0] : -1, .events = POLLIN},
                {.fd = 打开[1] ? 描述符[1] : -1, .events = POLLIN},
            };
            if (poll(轮询, 2, 50) <= 0) {
                continue;
            }
            for (int 索引 = 0; 索引 < 2; 索引++) {
                if (!打开[索引] || 轮询[索引].revents == 0) {
                    continue;
                }
                char 块[8192];
                ssize_t 数量 = read(描述符[索引], 块, sizeof(块));
                if (数量 > 0) {
                    if (索引 == 0) {
                        追加有限(&结果->标准输出, 块, (size_t)数量,
                                 输出上限, &结果->输出截断);
                    } else {
                        追加有限(&结果->标准错误, 块, (size_t)数量,
                                 输出上限, &结果->错误截断);
                    }
                } else if (数量 == 0 ||
                           (数量 < 0 && errno != EINTR && errno != EAGAIN &&
                            errno != EWOULDBLOCK)) {
                    打开[索引] = false;
                    close(描述符[索引]);
                }
            }
        }
    }
    for (int 索引 = 0; 索引 < 2; 索引++) {
        if (打开[索引]) {
            close(描述符[索引]);
        }
    }
    int 状态 = 0;
    for (;;) {
        pid_t 等待 = waitpid(子进程, &状态, 0);
        if (等待 == 子进程) {
            break;
        }
        if (等待 < 0 && errno == EINTR) {
            continue;
        }
        break;
    }
    if (WIFEXITED(状态)) {
        结果->退出码 = WEXITSTATUS(状态);
    } else if (WIFSIGNALED(状态)) {
        结果->退出码 = 128 + WTERMSIG(状态);
    }
    return AG_OK;
}

static bool 是普通文件命令(const char *路径)
{
    return 路径 && *路径 && access(路径, X_OK) == 0;
}

static bool 解析可执行(const char *名称, char *输出, size_t 容量)
{
    if (!名称 || !*名称 || !输出 || 容量 == 0) {
        return false;
    }
    if (strchr(名称, '/')) {
        if (access(名称, X_OK) == 0) {
            复制字符串(输出, 名称, 容量);
            return true;
        }
        return false;
    }
    const char *路径 = getenv("PATH");
    if (路径 && *路径) {
        const char *起点 = 路径;
        while (*起点) {
            const char *终点 = strchr(起点, ':');
            size_t 长度 = 终点 ? (size_t)(终点 - 起点) : strlen(起点);
            if (长度 > 0) {
                char 候选[PATH_MAX];
                int 写出 = snprintf(候选, sizeof(候选), "%.*s/%s",
                                    (int)长度, 起点, 名称);
                if (写出 > 0 && (size_t)写出 < sizeof(候选) &&
                    access(候选, X_OK) == 0) {
                    复制字符串(输出, 候选, 容量);
                    return true;
                }
            }
            if (!终点) {
                break;
            }
            起点 = 终点 + 1;
        }
    }
    /* runner 进程可能被 clearenv()，没有 PATH；再查常见目录。 */
    static const char *const 常见目录[] = {
        "/usr/bin", "/usr/sbin", "/bin", "/sbin",
        "/system/bin", "/system/xbin",
        "/data/data/com.termux/files/usr/bin",
        "/data/user/0/com.termux/files/usr/bin",
    };
    for (size_t 索引 = 0;
         索引 < sizeof(常见目录) / sizeof(常见目录[0]); 索引++) {
        char 候选[PATH_MAX];
        int 写出 = snprintf(候选, sizeof(候选), "%s/%s",
                            常见目录[索引], 名称);
        if (写出 > 0 && (size_t)写出 < sizeof(候选) &&
            access(候选, X_OK) == 0) {
            复制字符串(输出, 候选, 容量);
            return true;
        }
    }
    return false;
}

typedef struct 无障碍调用参数 {
    const char *请求;
    ag_buf *响应;
} 无障碍调用参数;

static int 无障碍调用回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_device_control_binding *绑定 =
        (const ag_device_control_binding *)接口;
    无障碍调用参数 *参数 = (无障碍调用参数 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->请求 || !参数) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "device.control interface is unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 绑定->操作->请求(绑定->状态, 参数->请求, 参数->响应, 错误);
}

static int 调用无障碍(设备状态 *状态, const ag_tool_exec *执行,
                     const char *请求, ag_buf *响应, ag_error *错误)
{
    (void)状态;
    if (!执行 || !执行->插件上下文) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "device tool has no plugin context");
        return AG_ERR_UNSUPPORTED;
    }
    无障碍调用参数 参数 = {.请求 = 请求, .响应 = 响应};
    int 结果 = 调用插件接口(执行->插件上下文, "frontend.android",
                            "device.control", 无障碍调用回调, &参数, 错误);
    if (结果 != AG_OK && getenv("AGENT_DEVICE_DEBUG")) {
        fprintf(stderr, "device: device.control call failed: %d %s\n",
                结果, 错误 && 错误->消息[0] ? 错误->消息 : "");
    }
    return 结果;
}

static int 准备后端(设备状态 *状态, const ag_tool_exec *执行,
                    ag_error *错误);

/* ADB/root 是纯 adb 模式：界面读写只用 uiautomator + input，不探测也不
 * 调用无障碍。只有显式选择/自动解析到无障碍后端时才走 device.control。 */
static bool 界面可走无障碍(设备状态 *状态, const ag_tool_exec *执行)
{
    if (!状态) {
        return false;
    }
    if (!状态->已准备) {
        ag_error 错误;
        清空错误(&错误);
        if (准备后端(状态, 执行, &错误) != AG_OK) {
            return false;
        }
    }
    return 状态->解析后端 == 设备后端_无障碍;
}

static yyjson_mut_doc *新无障碍请求(const char *操作)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    if (!根) {
        yyjson_mut_doc_free(文档);
        return NULL;
    }
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "op", 操作);
    return 文档;
}

/* 发送请求并解析响应；响应 ok=false 时把 App 的错误转成 ag_error。 */
static int 无障碍执行(设备状态 *状态, const ag_tool_exec *执行,
                     yyjson_mut_doc *请求, yyjson_doc **响应,
                     ag_error *错误)
{
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(请求, 0, &长度);
    yyjson_mut_doc_free(请求);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    int 结果码 = 调用无障碍(状态, 执行, 文本, &缓冲, 错误);
    free(文本);
    if (结果码 != AG_OK) {
        释放缓冲(&缓冲);
        return 结果码;
    }
    yyjson_doc *文档 = yyjson_read(缓冲.数据, 缓冲.长度, 0);
    释放缓冲(&缓冲);
    if (!文档) {
        设置错误(错误, AG_ERR_INVALID, "device response is not valid JSON");
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *成功 = yyjson_obj_get(根, "ok");
    if (!yyjson_is_bool(成功) || !yyjson_get_bool(成功)) {
        yyjson_val *错误值 = yyjson_obj_get(根, "error");
        yyjson_val *错误码 = yyjson_obj_get(根, "code");
        if (yyjson_is_str(错误值)) {
            设置错误(错误, AG_ERR_IO, "%s", yyjson_get_str(错误值));
        } else if (yyjson_is_str(错误码)) {
            设置错误(错误, AG_ERR_IO, "device error: %s",
                    yyjson_get_str(错误码));
        } else {
            设置错误(错误, AG_ERR_IO, "device request failed");
        }
        yyjson_doc_free(文档);
        return AG_ERR_IO;
    }
    *响应 = 文档;
    return AG_OK;
}

static int 返回无障碍文档(ag_tool_output *输出, yyjson_doc *文档)
{
    if (!文档) {
        return 工具错误(输出, "out of memory");
    }
    size_t 长度 = 0;
    char *文本 = yyjson_write(文档, 0, &长度);
    yyjson_doc_free(文档);
    if (!文本) {
        return 工具错误(输出, "cannot encode device response");
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static bool 是无障碍(const 设备状态 *状态)
{
    return 状态 && 状态->解析后端 == 设备后端_无障碍;
}

static int 无障碍动作(设备状态 *状态, const ag_tool_exec *执行,
                     yyjson_mut_doc *请求, int64_t 等待,
                     ag_tool_output *输出, ag_error *错误)
{
    yyjson_doc *响应 = NULL;
    int 结果码 = 无障碍执行(状态, 执行, 请求, &响应, 错误);
    if (结果码 != AG_OK) {
        const char *消息 = 错误 && 错误->消息[0]
                               ? 错误->消息 : "device action failed";
        return 工具错误(输出, "%s", 消息);
    }
    if (等待 > 0 && !等待毫秒(等待, 执行)) {
        yyjson_doc_free(响应);
        return 工具错误(输出, "cancelled");
    }
    return 返回无障碍文档(输出, 响应);
}

static const char *JSON字符串(yyjson_val *根, const char *键,
                             const char *默认值)
{
    yyjson_val *值 = yyjson_obj_get(根, 键);
    return yyjson_is_str(值) ? yyjson_get_str(值) : 默认值;
}

static int64_t JSON整数(yyjson_val *根, const char *键, int64_t 默认值)
{
    yyjson_val *值 = yyjson_obj_get(根, 键);
    return yyjson_is_int(值) ? yyjson_get_sint(值) : 默认值;
}

static const char *默认外壳(void)
{
#ifdef __ANDROID__
    return 是普通文件命令("/system/bin/sh") ? "/system/bin/sh" : "sh";
#else
    return "/bin/sh";
#endif
}

static const char *系统命令(const char *名称)
{
#ifdef __ANDROID__
    static _Thread_local char 缓冲[PATH_MAX];
    int 长度 = snprintf(缓冲, sizeof(缓冲), "/system/bin/%s", 名称);
    if (长度 > 0 && (size_t)长度 < sizeof(缓冲) &&
        是普通文件命令(缓冲)) {
        return 缓冲;
    }
#else
    (void)名称;
#endif
    return 名称;
}

static int 解析ADB序列号(设备状态 *状态, const ag_tool_exec *执行,
                         ag_error *错误)
{
    if (状态->序列号[0]) {
        return AG_OK;
    }
    char *参数[] = {状态->ADB路径, "devices", NULL};
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 运行程序(参数, 15000, 256 * 1024, 执行, &结果, 错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        return 结果码;
    }
    if (结果.退出码 != 0) {
        设置错误(错误, AG_ERR_IO, "adb devices failed: %s",
                结果.标准错误.长度
                    ? 结果.标准错误.数据
                    : (结果.标准输出.长度 ? 结果.标准输出.数据
                                          : "no output"));
        释放命令结果(&结果);
        return AG_ERR_IO;
    }
    char 首选[128] = {0};
    char 备选[128] = {0};
    char *游标 = 结果.标准输出.数据;
    while (游标 && *游标) {
        char *行尾 = strchr(游标, '\n');
        if (行尾) {
            *行尾 = '\0';
        }
        char 序列[128] = {0};
        char 状态文本[64] = {0};
        if (sscanf(游标, "%127s %63s", 序列, 状态文本) == 2 &&
            strcmp(状态文本, "device") == 0) {
            if (strncmp(序列, "emulator-", 9) != 0 && !首选[0]) {
                复制字符串(首选, 序列, sizeof(首选));
            } else if (!备选[0]) {
                复制字符串(备选, 序列, sizeof(备选));
            }
        }
        if (!行尾) {
            break;
        }
        游标 = 行尾 + 1;
    }
    if (首选[0]) {
        复制字符串(状态->序列号, 首选, sizeof(状态->序列号));
    } else if (备选[0]) {
        复制字符串(状态->序列号, 备选, sizeof(状态->序列号));
    } else {
        设置错误(错误, AG_ERR_IO,
                "no adb device is connected; connect the phone or set "
                "{\"serial\":\"...\"} in the tools.device config");
        释放命令结果(&结果);
        return AG_ERR_IO;
    }
    释放命令结果(&结果);
    return AG_OK;
}

/* Android 上 adbd 会把当前 TLS 端口写到 service.adb.tls.port。无线调试
 * 关闭再打开后端口会变化，这里优先用属性同步，避免 mDNS 缓存旧端口。 */
static bool 同步无线端口(设备状态 *状态)
{
    if (!状态 || strcmp(状态->ADB认证, "wireless") != 0 ||
        !状态->ADB无线已配对) {
        return false;
    }
    const char *主机 = 状态->ADB无线主机[0] ? 状态->ADB无线主机
                                            : "127.0.0.1";
    if (strcmp(主机, "127.0.0.1") != 0 &&
        strcmp(主机, "localhost") != 0) {
        return false;
    }
    int 端口 = adb系统无线端口();
    if (端口 <= 0 || 端口 == 状态->ADB无线端口) {
        return false;
    }
    状态->ADB无线端口 = 端口;
    if (状态->内置ADB.使用TLS) {
        状态->内置ADB.端口 = 端口;
        snprintf(状态->序列号, sizeof(状态->序列号), "127.0.0.1:%d",
                 端口);
    }
    adb无线配置 无线配置;
    ag_error 错误;
    清空错误(&错误);
    if (adb读取无线配置(状态->ADB密钥, &无线配置, &错误) == AG_OK &&
        无线配置.已配置) {
        无线配置.端口 = 端口;
        (void)adb写入无线配置(状态->ADB密钥, &无线配置, &错误);
    }
    return true;
}

/* 判断主机是否是本机某个网络接口地址。旧版本 NsdManager 会把手机
 * 的 Wi-Fi IP 写进配对文件；Wi-Fi 变化后连 LAN IP 会长时间失败。本机
 * 控制统一收回 loopback，但仍保留用户显式配置的远程主机。 */
static bool 是本机网络地址(const char *主机)
{
    if (!主机 || !*主机) {
        return true;
    }
    if (strcmp(主机, "127.0.0.1") == 0 ||
        strcmp(主机, "localhost") == 0 ||
        strcmp(主机, "::1") == 0) {
        return true;
    }
    struct ifaddrs *列表 = NULL;
    if (getifaddrs(&列表) != 0) {
        return false;
    }
    bool 匹配 = false;
    char 文本[INET6_ADDRSTRLEN];
    for (struct ifaddrs *项 = 列表; 项 && !匹配; 项 = 项->ifa_next) {
        if (!项->ifa_addr) {
            continue;
        }
        int 族 = 项->ifa_addr->sa_family;
        const void *地址 = NULL;
        if (族 == AF_INET) {
            地址 = &((const struct sockaddr_in *)项->ifa_addr)->sin_addr;
        } else if (族 == AF_INET6) {
            地址 = &((const struct sockaddr_in6 *)项->ifa_addr)->sin6_addr;
        } else {
            continue;
        }
        if (inet_ntop(族, 地址, 文本, sizeof(文本)) &&
            strcmp(文本, 主机) == 0) {
            匹配 = true;
        }
    }
    freeifaddrs(列表);
    return 匹配;
}

static bool 是私有IPv4(const char *主机)
{
    if (!主机) {
        return false;
    }
    if (strncmp(主机, "10.", 3) == 0 ||
        strncmp(主机, "192.168.", 8) == 0) {
        return true;
    }
    if (strncmp(主机, "172.", 4) == 0) {
        int 第二段 = atoi(主机 + 4);
        return 第二段 >= 16 && 第二段 <= 31;
    }
    return false;
}

/* Tailscale 使用 100.64.0.0/10。手机上的自配对如果保存的是自己的
 * Tailscale IP，从 tun0 回连自己会经过 VPN 用户态转发，部分 ROM 上会
 * 长时间无响应或直接超时。无线调试是“控制本机”，统一收回 loopback。 */
static bool 是TailscaleIPv4(const char *主机)
{
    if (!主机 || strncmp(主机, "100.", 4) != 0) {
        return false;
    }
    int 第二段 = atoi(主机 + 4);
    return 第二段 >= 64 && 第二段 <= 127;
}

/* 无线自配对里可以安全改写成 loopback 的主机：本机网卡地址、私有网段
 * 或 Tailscale CGNAT 地址。显式的经典 ADB 远程主机不走这里。 */
static bool 是无线本机主机(const char *主机)
{
    return 是本机网络地址(主机) || 是私有IPv4(主机) ||
           是TailscaleIPv4(主机);
}

/* 从保存的 adb_wireless.json 刷新运行态；设备状态工具必须用它，不能
 * 依赖插件启动时的旧值。 */
static void 刷新无线配对状态(设备状态 *状态)
{
    if (!状态 || strcmp(状态->ADB认证, "wireless") != 0) {
        return;
    }
    adb无线配置 无线;
    ag_error 错误;
    清空错误(&错误);
    if (adb读取无线配置(状态->ADB密钥, &无线, &错误) != AG_OK) {
        return;
    }
    bool 已配对 = 无线.已配置 && 无线.端口 > 0 &&
                  strcmp(无线.授权, "wireless") == 0;
    if (已配对 && 无线.主机[0] &&
        strcmp(无线.主机, "127.0.0.1") != 0 &&
        是无线本机主机(无线.主机)) {
        复制字符串(无线.主机, "127.0.0.1", sizeof(无线.主机));
        ag_error 写错误;
        清空错误(&写错误);
        (void)adb写入无线配置(状态->ADB密钥, &无线, &写错误);
    }
    bool 原来已配对 = 状态->ADB无线已配对;
    状态->ADB无线已配对 = 已配对;
    if (已配对) {
        状态->ADB无线端口 = 无线.端口;
        复制字符串(状态->ADB无线主机,
                    无线.主机[0] ? 无线.主机 : "127.0.0.1",
                    sizeof(状态->ADB无线主机));
        复制字符串(状态->ADB设备GUID, 无线.设备GUID,
                    sizeof(状态->ADB设备GUID));
    } else {
        状态->ADB无线端口 = 0;
        状态->ADB设备GUID[0] = '\0';
        if (原来已配对) {
            状态->已准备 = false;
            adb客户端关闭连接(&状态->内置ADB);
        }
    }
}

static void 清理无线运行态(设备状态 *状态)
{
    if (!状态) {
        return;
    }
    停止原始输入线程(状态);
    状态->已准备 = false;
    状态->ADB无线已配对 = false;
    状态->ADB无线端口 = 0;
    adb客户端关闭连接(&状态->内置ADB);
}

/* 配对被删除/系统撤销：清掉运行态和保存的 paired 标记，保留 wireless
 * 认证方式，让设置页直接进入“重新配对”而不是反复重连旧端口。 */
static void 标记无线配对失效(设备状态 *状态, ag_error *错误)
{
    清理无线运行态(状态);
    adb无线配置 无线;
    ag_error 忽略;
    清空错误(&忽略);
    if (adb读取无线配置(状态->ADB密钥, &无线, &忽略) == AG_OK) {
        无线.已配置 = false;
        无线.端口 = 0;
        无线.设备GUID[0] = '\0';
        if (strcmp(无线.授权, "wireless") != 0) {
            复制字符串(无线.授权, "wireless", sizeof(无线.授权));
        }
        (void)adb写入无线配置(状态->ADB密钥, &无线, &忽略);
    } else {
        复制字符串(状态->ADB认证, "wireless", sizeof(状态->ADB认证));
    }
    设置错误(错误, AG_ERR_UNSUPPORTED,
            "wireless adb pairing is missing or was revoked; open Device "
            "control settings and re-pair Wireless debugging");
}

static int 准备后端(设备状态 *状态, const ag_tool_exec *执行,
                    ag_error *错误)
{
    if (!状态->已启用) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "device control is disabled; turn on the switch in "
                "Device control settings");
        return AG_ERR_UNSUPPORTED;
    }
    if (strcmp(状态->ADB认证, "wireless") == 0) {
        刷新无线配对状态(状态);
    }
    if (状态->已准备) {
        /* 无线配对文件可能被用户删除/系统清理；不要让缓存的 已准备 继续
         * 使用旧 TLS 连接。 */
        if (状态->解析后端 == 设备后端_ADB && 状态->ADB内部 &&
            strcmp(状态->ADB认证, "wireless") == 0) {
            adb无线配置 无线;
            ag_error 检查错误;
            清空错误(&检查错误);
            if (adb读取无线配置(状态->ADB密钥, &无线, &检查错误) ==
                    AG_OK &&
                (!无线.已配置 || 无线.端口 <= 0)) {
                清理无线运行态(状态);
                设置错误(错误, AG_ERR_UNSUPPORTED,
                        "wireless adb pairing was removed; open Device "
                        "control settings and re-pair Wireless debugging");
                return AG_ERR_UNSUPPORTED;
            }
        }
        return AG_OK;
    }
    if (状态->后端 == 设备后端_自动) {
        /* 设备控制只走 ADB/root；无障碍服务只保留给 device.sense。 */
        状态->解析后端 = 设备后端_ADB;
    } else {
        状态->解析后端 = 状态->后端;
    }
    switch (状态->解析后端) {
    case 设备后端_无障碍:
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "accessibility backend is no longer used for device control; "
                "switch to adb or root");
        return AG_ERR_UNSUPPORTED;
    case 设备后端_ADB: {
        bool 无线 = strcmp(状态->ADB认证, "wireless") == 0;
        char 解析路径[PATH_MAX];
        bool 有二进制 = 解析可执行(状态->ADB路径, 解析路径,
                                   sizeof(解析路径));
        if (有二进制) {
            复制字符串(状态->ADB路径, 解析路径, sizeof(状态->ADB路径));
        }
        状态->ADB内部 = 无线 || strcmp(状态->ADB模式, "tcp") == 0 ||
                        (strcmp(状态->ADB模式, "binary") != 0 &&
                         !有二进制);
        if (strcmp(状态->ADB模式, "binary") == 0 && !有二进制 && !无线) {
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "adb executable '%s' was not found; install adb, use "
                    "{\"adb_mode\":\"tcp\"} for wireless adb, or use the "
                    "accessibility backend",
                    状态->ADB路径);
            return AG_ERR_UNSUPPORTED;
        }
        if (无线) {
            char 主机[128];
            复制字符串(主机,
                        状态->ADB无线主机[0] ? 状态->ADB无线主机
                                            : "127.0.0.1",
                        sizeof(主机));
            bool 本机 = strcmp(主机, "127.0.0.1") == 0 ||
                        strcmp(主机, "localhost") == 0;
            if (本机) {
                同步无线端口(状态);
            }
            if (!状态->ADB无线已配对 || 状态->ADB无线端口 <= 0 ||
                状态->ADB无线端口 > 65535) {
                设置错误(错误, AG_ERR_UNSUPPORTED,
                        "wireless adb is not paired yet; open Wireless "
                        "debugging > Pair device with pairing code and pair "
                        "it in Device control settings");
                return AG_ERR_UNSUPPORTED;
            }
            复制字符串(状态->内置ADB.主机, 主机,
                        sizeof(状态->内置ADB.主机));
            状态->内置ADB.端口 = 状态->ADB无线端口;
            复制字符串(状态->内置ADB.密钥路径, 状态->ADB密钥,
                        sizeof(状态->内置ADB.密钥路径));
            状态->内置ADB.使用TLS = true;
            snprintf(状态->序列号, sizeof(状态->序列号), "%.100s:%d",
                     主机, 状态->内置ADB.端口);
            复制字符串(状态->实际后端, "adb-wireless",
                        sizeof(状态->实际后端));
        } else if (状态->ADB内部) {
            char 主机[128];
            复制字符串(主机, 状态->ADB主机, sizeof(主机));
            int 端口 = 状态->ADB端口;
            const char *冒号 = 状态->序列号[0]
                                   ? strrchr(状态->序列号, ':') : NULL;
            if (冒号 && 冒号 != 状态->序列号) {
                size_t 主机长 = (size_t)(冒号 - 状态->序列号);
                if (主机长 >= sizeof(主机)) {
                    设置错误(错误, AG_ERR_INVALID,
                            "adb host is too long");
                    return AG_ERR_INVALID;
                }
                memcpy(主机, 状态->序列号, 主机长);
                主机[主机长] = '\0';
                端口 = atoi(冒号 + 1);
            }
            if (!主机[0] || 端口 <= 0 || 端口 > 65535) {
                设置错误(错误, AG_ERR_INVALID,
                        "invalid adb endpoint; set adb_host/adb_port or "
                        "serial=host:port");
                return AG_ERR_INVALID;
            }
            复制字符串(状态->内置ADB.主机, 主机,
                        sizeof(状态->内置ADB.主机));
            状态->内置ADB.端口 = 端口;
           复制字符串(状态->内置ADB.密钥路径, 状态->ADB密钥,
                        sizeof(状态->内置ADB.密钥路径));
            状态->内置ADB.使用TLS = false;
            snprintf(状态->序列号, sizeof(状态->序列号), "%.100s:%d",
                     主机, 端口);
            复制字符串(状态->实际后端, "adb-tcp",
                        sizeof(状态->实际后端));
        } else {
            复制字符串(状态->实际后端, "adb", sizeof(状态->实际后端));
            if (解析ADB序列号(状态, 执行, 错误) != AG_OK) {
                return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
            }
        }
        break;
    }
    case 设备后端_SU:
        复制字符串(状态->实际后端, "su", sizeof(状态->实际后端));
        if (!是普通文件命令(状态->SU路径)) {
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "root su is not available at %s; grant root to the app "
                    "or configure the accessibility/adb backend",
                    状态->SU路径);
            return AG_ERR_UNSUPPORTED;
        }
        break;
    case 设备后端_本地外壳:
        复制字符串(状态->实际后端, "shell", sizeof(状态->实际后端));
        break;
    default:
        设置错误(错误, AG_ERR_INVALID, "invalid device backend");
        return AG_ERR_INVALID;
    }
    状态->已准备 = true;
    启动原始输入线程(状态);
    return AG_OK;
}

/* 无线调试端口会在 adbd 重启后变化；连接失败时用 mDNS 刷新一次并落盘，
 * 让 App 重启/无线调试重开后能自愈，不需要重新配对。 */

/* mDNS 可能返回旧端口；只有用已配对密钥真正打开一次 ADB shell，
 * 才能确认它仍是当前无线调试连接端口。 */
static bool 验证无线端口(设备状态 *状态, int 端口)
{
    if (!状态 || 端口 <= 0 || 端口 > 65535) {
        return false;
    }
    adb客户端 临时;
    memset(&临时, 0, sizeof(临时));
    复制字符串(临时.主机, "127.0.0.1", sizeof(临时.主机));
    临时.端口 = 端口;
    临时.使用TLS = true;
    复制字符串(临时.密钥路径, 状态->ADB密钥,
                sizeof(临时.密钥路径));
    ag_buf 输出;
    初始化缓冲(&输出);
    ag_error 错误;
    清空错误(&错误);
    int 退出码 = -1;
    int 结果码 = adb执行(&临时, "echo androidagent-adb-ok", 3000,
                          4096, &输出, &退出码, &错误);
    adb客户端关闭连接(&临时);
    释放缓冲(&输出);
    fprintf(stderr, "device: probe 127.0.0.1:%d rc=%d exit=%d\n",
            端口, 结果码, 退出码);
    return 结果码 == AG_OK && 退出码 == 0;
}

/* 端口变化后重新落盘，同时关闭旧 TLS transport，避免继续用死连接。 */
static bool 采用无线端口(设备状态 *状态, int 端口, const char *来源)
{
    if (!状态 || 端口 <= 0 || 端口 > 65535) {
        return false;
    }
    if (状态->ADB无线端口 == 端口 &&
        strcmp(状态->ADB无线主机, "127.0.0.1") == 0) {
        return false;
    }
    if (!验证无线端口(状态, 端口)) {
        return false;
    }
    停止原始输入线程(状态);
    adb客户端关闭连接(&状态->内置ADB);
    状态->ADB无线端口 = 端口;
    复制字符串(状态->ADB无线主机, "127.0.0.1",
                sizeof(状态->ADB无线主机));
    复制字符串(状态->内置ADB.主机, "127.0.0.1",
                sizeof(状态->内置ADB.主机));
    状态->内置ADB.端口 = 端口;
    状态->内置ADB.使用TLS = true;
    snprintf(状态->序列号, sizeof(状态->序列号), "127.0.0.1:%d", 端口);
    状态->已准备 = false;
    adb无线配置 无线;
    ag_error 错误;
    清空错误(&错误);
    if (adb读取无线配置(状态->ADB密钥, &无线, &错误) == AG_OK &&
        无线.已配置) {
        复制字符串(无线.授权, "wireless", sizeof(无线.授权));
        复制字符串(无线.主机, "127.0.0.1", sizeof(无线.主机));
        无线.端口 = 端口;
        (void)adb写入无线配置(状态->ADB密钥, &无线, &错误);
    }
    fprintf(stderr, "device: wireless endpoint -> 127.0.0.1:%d (%s)\n",
            端口, 来源 ? 来源 : "probe");
    return true;
}

static bool 刷新无线端点(设备状态 *状态)
{
    if (strcmp(状态->ADB认证, "wireless") != 0 ||
        状态->解析后端 != 设备后端_ADB || !状态->ADB内部 ||
        !状态->ADB无线已配对) {
        return false;
    }
    bool 本机 = strcmp(状态->内置ADB.主机, "127.0.0.1") == 0 ||
                strcmp(状态->内置ADB.主机, "localhost") == 0;
    int 属性端口 = 本机 ? adb系统无线端口() : 0;
    int 端口 = 属性端口;
    char 实例[256];
    ag_error 错误;
    清空错误(&错误);
    int 发现码 = AG_OK;
    /* service.adb.tls.port 已经是系统当前的连接端口时不必再等 mDNS；
     * 否则无线调试刚打开/端口变化时每次都要白等 4 秒。 */
    if (端口 <= 0 || 端口 > 65535) {
        发现码 = 本机
                     ? adb发现本机端口(adb连接服务类型, 4000, &端口,
                                      实例, sizeof(实例), &错误)
                     : adb发现端口(adb连接服务类型, 4000, &端口,
                                  实例, sizeof(实例), &错误);
    }
    /* mDNS 发现入口会把端口清零；发现失败时回退到系统属性里的端口。 */
    if (端口 <= 0 && 属性端口 > 0 && 属性端口 <= 65535) {
        端口 = 属性端口;
    }
    if (端口 <= 0 && 发现码 != AG_OK) {
        return false;
    }
    if (端口 > 0 && 端口 <= 65535 && 端口 != 状态->ADB无线端口) {
        return 采用无线端口(状态, 端口, "mDNS");
    }
    return false;
}

/* 切换后端时做一次真实连通性探测，避免设置页保存一个不可用的 ADB 端点。 */
static int 验证后端连接(设备状态 *状态, ag_error *错误)
{
    if (状态->解析后端 != 设备后端_ADB || !状态->ADB内部) {
        return AG_OK;
    }
    ag_buf 输出;
    初始化缓冲(&输出);
    int 退出码 = -1;
    int 结果码 = adb执行(&状态->内置ADB, "echo androidagent-adb-ok",
                          5000, 4096, &输出, &退出码, 错误);
    释放缓冲(&输出);
    if (结果码 != AG_OK && 状态->ADB认证[0] &&
        strcmp(状态->ADB认证, "wireless") == 0) {
        const char *消息 = 错误 && 错误->消息[0] ? 错误->消息 : "";
        if (strstr(消息, "authenticate") || strstr(消息, "unauthorized") ||
            strstr(消息, "permission") || strstr(消息, "handshake") ||
            strstr(消息, "protocol fault") || strstr(消息, "TLS") ||
            strstr(消息, "closed")) {
            标记无线配对失效(状态, 错误);
            return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
        }
        状态->已准备 = false;
        /* 无线调试是独立后端，连接失败只报告无线端点问题，绝不回退到
         * 经典 5555；经典 ADB 必须由用户显式选择。 */
        设置错误(错误, AG_ERR_IO,
                "wireless adb is not reachable (%s); turn on Wireless "
                "debugging and retry, or re-pair if the pairing was removed",
                消息[0] ? 消息 : "no response");
        return AG_ERR_IO;
    }
    if (结果码 != AG_OK) {
        if (!错误 || !错误->消息[0]) {
            设置错误(错误, AG_ERR_IO, "adb connection failed");
        }
        return 结果码;
    }
    if (退出码 != 0) {
        设置错误(错误, AG_ERR_IO, "adb shell probe exited with %d", 退出码);
        return AG_ERR_IO;
    }
    /* 权限变更必须由用户显式触发；这里只做连接探测，不能静默 pm grant。 */
    return AG_OK;
}

/* ADB 模式只连接已有的 adbd；有 su 时直接使用 root 后端，不再用 su
 * 去启动 adbd 或写 adb_keys。 */

static int 执行设备命令(设备状态 *状态, const char *命令, int64_t 超时毫秒,
                        size_t 输出上限, const ag_tool_exec *执行,
                        命令结果 *结果, ag_error *错误)
{
    int 准备 = 准备后端(状态, 执行, 错误);
    if (准备 != AG_OK) {
        return 准备;
    }
    if (状态->解析后端 == 设备后端_ADB && 状态->ADB内部) {
        int 退出码 = -1;
        adb设置取消检查(执行 && 执行->取消检查 ? 执行->取消检查 : NULL,
                        执行 ? 执行->取消用户 : NULL);
        int 结果码 = adb执行(&状态->内置ADB, 命令,
                             超时毫秒 > 0 ? 超时毫秒 : 20000,
                             输出上限, &结果->标准输出, &退出码, 错误);
        adb设置取消检查(NULL, NULL);
        if (结果码 == AG_OK) {
            结果->退出码 = 退出码;
            清洗NUL(&结果->标准输出);
            return AG_OK;
        }
        if (状态->ADB认证[0] &&
            strcmp(状态->ADB认证, "wireless") == 0) {
            const char *消息 = 错误 && 错误->消息[0] ? 错误->消息 : "";
            if (strstr(消息, "authenticate") ||
                strstr(消息, "unauthorized") ||
                strstr(消息, "permission") ||
                strstr(消息, "handshake") ||
                strstr(消息, "protocol fault") ||
                strstr(消息, "closed")) {
                标记无线配对失效(状态, 错误);
                return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
            }
            状态->已准备 = false;
            if (!消息[0]) {
                设置错误(错误, AG_ERR_IO,
                        "wireless adb connection failed; turn on Wireless "
                        "debugging and retry, or re-pair if needed");
            }
        } else if (!错误 || !错误->消息[0]) {
            设置错误(错误, AG_ERR_IO, "adb connection failed");
        }
        return 结果码;
    }
    if (状态->解析后端 == 设备后端_无障碍) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "shell commands are not available through accessibility");
        return AG_ERR_UNSUPPORTED;
    }
    char 完整命令[设备命令长度上限 + 128];
    int 长度;
    if (状态->解析后端 == 设备后端_ADB) {
        长度 = snprintf(完整命令, sizeof(完整命令), "%s", 命令);
    } else {
        长度 = snprintf(完整命令, sizeof(完整命令),
                        "PATH=/system/bin:/system/xbin:$PATH; %s", 命令);
    }
    if (长度 < 0 || (size_t)长度 >= sizeof(完整命令)) {
        设置错误(错误, AG_ERR_LIMIT, "device command is too long");
        return AG_ERR_LIMIT;
    }
    if (状态->解析后端 == 设备后端_ADB) {
        char *参数[] = {
            状态->ADB路径, "-s", 状态->序列号, "shell", 完整命令, NULL,
        };
        int 结果码 = 运行程序(参数, 超时毫秒, 输出上限, 执行, 结果, 错误);
        if (结果码 == AG_OK) {
            清洗NUL(&结果->标准输出);
            清洗NUL(&结果->标准错误);
        }
        return 结果码;
    }
    if (状态->解析后端 == 设备后端_SU) {
        char *参数[] = {状态->SU路径, "-c", 完整命令, NULL};
        int 结果码 = 运行程序(参数, 超时毫秒, 输出上限, 执行, 结果, 错误);
        if (结果码 == AG_OK) {
            清洗NUL(&结果->标准输出);
            清洗NUL(&结果->标准错误);
        }
        return 结果码;
    }
    char *参数[] = {(char *)默认外壳(), "-c", 完整命令, NULL};
    int 结果码 = 运行程序(参数, 超时毫秒, 输出上限, 执行, 结果, 错误);
    if (结果码 == AG_OK) {
        清洗NUL(&结果->标准输出);
        清洗NUL(&结果->标准错误);
    }
    return 结果码;
}

static int 执行截屏命令(设备状态 *状态, const ag_tool_exec *执行,
                        命令结果 *结果, ag_error *错误)
{
    int 准备 = 准备后端(状态, 执行, 错误);
    if (准备 != AG_OK) {
        return 准备;
    }
    if (状态->解析后端 == 设备后端_ADB && 状态->ADB内部) {
        adb设置取消检查(执行 && 执行->取消检查 ? 执行->取消检查 : NULL,
                        执行 ? 执行->取消用户 : NULL);
        int 结果码 = adb原始服务(&状态->内置ADB, "exec:screencap -p",
                                  30000, 设备截屏输出上限,
                                  &结果->标准输出, 错误);
        adb设置取消检查(NULL, NULL);
        if (结果码 == AG_OK) {
            结果->退出码 = 0;
        }
        return 结果码;
    }
    if (状态->解析后端 == 设备后端_无障碍) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "screencap command is not available through accessibility");
        return AG_ERR_UNSUPPORTED;
    }
    if (状态->解析后端 == 设备后端_ADB) {
        char *参数[] = {
            状态->ADB路径, "-s", 状态->序列号, "exec-out", "screencap", "-p",
            NULL,
        };
        return 运行程序(参数, 30000, 设备截屏输出上限, 执行, 结果, 错误);
    }
    char 命令[PATH_MAX + 32];
    snprintf(命令, sizeof(命令), "%s -p", 系统命令("screencap"));
    if (状态->解析后端 == 设备后端_SU) {
        char *参数[] = {状态->SU路径, "-c", 命令, NULL};
        return 运行程序(参数, 30000, 设备截屏输出上限, 执行, 结果, 错误);
    }
    char *参数[] = {(char *)默认外壳(), "-c", 命令, NULL};
    return 运行程序(参数, 30000, 设备截屏输出上限, 执行, 结果, 错误);
}

static const char *命令错误文本(const 命令结果 *结果)
{
    if (结果->标准错误.长度) {
        return 结果->标准错误.数据;
    }
    if (结果->标准输出.长度) {
        return 结果->标准输出.数据;
    }
    return "no output";
}

static bool 包含字符串(const char *文本, const char *目标)
{
    return 文本 && strstr(文本, 目标) != NULL;
}

static bool 追加引用文本(ag_buf *缓冲, const char *文本, bool 空格转义);

static bool 是ADB界面后端(const 设备状态 *状态)
{
    if (!状态) {
        return false;
    }
    if (状态->解析后端 == 设备后端_ADB ||
        状态->解析后端 == 设备后端_SU) {
        return true;
    }
    /* 显式切换后 解析后端 可能落后于实际连接；以回执里的实际后端为准。 */
    return strncmp(状态->实际后端, "adb", 3) == 0 ||
           strcmp(状态->实际后端, "su") == 0;
}


/* UiAutomation 助手 JAR 由 App 从 assets 复制到私有目录；shell 用 run-as
 * 读取并复制到 /data/local/tmp，只需一条命令，避免逐块写 JAR。 */
static bool 计算文件摘要(const char *路径, char *输出, size_t 容量)
{
    if (!路径 || !输出 || 容量 < 65) {
        return false;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 错误;
    清空错误(&错误);
    if (!文件读取(路径, &数据, 32u * 1024u * 1024u, &错误)) {
        释放缓冲(&数据);
        return false;
    }
    unsigned char 摘要[32];
    计算SHA256(数据.数据 ? 数据.数据 : "", 数据.长度, 摘要);
    释放缓冲(&数据);
    for (size_t 索引 = 0; 索引 < sizeof(摘要); 索引++) {
        snprintf(输出 + 索引 * 2, 容量 - 索引 * 2, "%02x", 摘要[索引]);
    }
    输出[64] = '\0';
    return true;
}

/* 内嵌部署路径：有些 ROM 的 release 包既不能 run-as，shell 也读不到
 * /sdcard/Android/data/<pkg>。内嵌 JAR 的 base64 通过 shell 分块写入
 * /data/local/tmp；每块控制在 6KB，避开设备 shell 的命令行长度限制。 */
static bool 部署内嵌界面助手(设备状态 *状态, const ag_tool_exec *执行,
                           ag_error *错误)
{
    const char *数据 = 界面助手BASE64;
    const size_t 总长 = strlen(数据);
    const size_t 块大小 = 6000;
    const char *临时 = "/data/local/tmp/aa-uiauto.b64";
    const char *目标 = "/data/local/tmp/aa-uiauto.jar";
    if (总长 < 1024) {
        设置错误(错误, AG_ERR_INVALID,
                "embedded uiauto helper data is missing");
        return false;
    }
    命令结果 清理;
    初始化命令结果(&清理);
    int 结果码 = 执行设备命令(状态, "rm -f /data/local/tmp/aa-uiauto.b64",
                              5000, 4096, 执行, &清理, 错误);
    释放命令结果(&清理);
    if (结果码 != AG_OK) {
        return false;
    }
    for (size_t 偏移 = 0; 偏移 < 总长; 偏移 += 块大小) {
        size_t 长度 = 总长 - 偏移;
        if (长度 > 块大小) {
            长度 = 块大小;
        }
        char *块 = malloc(长度 + 1);
        if (!块) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return false;
        }
        memcpy(块, 数据 + 偏移, 长度);
        块[长度] = '\0';
        ag_buf 命令;
        初始化缓冲(&命令);
        bool 组装 = 缓冲追加字符串(&命令, "printf '%s' ") &&
                    追加引用文本(&命令, 块, false) &&
                    缓冲追加字符串(
                        &命令,
                        " >> /data/local/tmp/aa-uiauto.b64");
        free(块);
        if (!组装) {
            释放缓冲(&命令);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return false;
        }
        命令结果 块结果;
        初始化命令结果(&块结果);
        结果码 = 执行设备命令(状态, 命令.数据, 10000, 4096, 执行,
                              &块结果, 错误);
        释放缓冲(&命令);
        bool 块成功 = 结果码 == AG_OK && 块结果.退出码 == 0;
        if (!块成功) {
            设置错误(错误, AG_ERR_IO,
                    "cannot write embedded uiauto helper chunk: %.300s",
                    命令错误文本(&块结果));
        }
        释放命令结果(&块结果);
        if (!块成功) {
            return false;
        }
    }
    ag_buf 解码命令;
    初始化缓冲(&解码命令);
    bool 组装 = 缓冲追加格式(
        &解码命令,
        "(base64 -d %s > %s 2>/dev/null || "
        "toybox base64 -d %s > %s 2>/dev/null || "
        "busybox base64 -d %s > %s 2>/dev/null) && "
        "rm -f %s && chmod 644 %s && wc -c < %s",
        临时, 目标, 临时, 目标, 临时, 目标, 临时, 目标, 目标);
    if (!组装) {
        释放缓冲(&解码命令);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    命令结果 解码结果;
    初始化命令结果(&解码结果);
    结果码 = 执行设备命令(状态, 解码命令.数据, 20000, 4096, 执行,
                          &解码结果, 错误);
    释放缓冲(&解码命令);
    if (结果码 != AG_OK || 解码结果.退出码 != 0) {
        设置错误(错误, AG_ERR_IO,
                "cannot decode embedded uiauto helper: %.300s",
                命令错误文本(&解码结果));
        释放命令结果(&解码结果);
        return false;
    }
    size_t 期望 = (总长 / 4) * 3;
    if (总长 >= 1 && 数据[总长 - 1] == '=') {
        期望--;
    }
    if (总长 >= 2 && 数据[总长 - 2] == '=') {
        期望--;
    }
    long long 大小 = 解码结果.标准输出.数据
                         ? atoll(解码结果.标准输出.数据)
                         : 0;
    if (大小 != (long long)期望) {
        设置错误(错误, AG_ERR_IO,
                "embedded uiauto helper size mismatch: got %lld, want %zu",
                大小, 期望);
        释放命令结果(&解码结果);
        return false;
    }
    释放命令结果(&解码结果);
    return true;
}

static bool 确保界面助手(设备状态 *状态, const ag_tool_exec *执行,
                       ag_error *错误)
{
    if (!状态) {
        return false;
    }
    if (状态->界面助手状态 > 0) {
        char 当前摘要[65];
        if (计算文件摘要(状态->界面助手路径, 当前摘要,
                       sizeof(当前摘要)) &&
            strcmp(当前摘要, 状态->界面助手摘要) == 0) {
            return true;
        }
        /* /data/local/tmp 可被同机进程替换；摘要不符就重新部署。 */
        状态->界面助手状态 = 0;
    }
    if (状态->界面助手状态 < 0 || !是ADB界面后端(状态)) {
        return false;
    }
    const char *数据目录 = "/data/data/dev.androidagent/files";
    if (!数据目录 || !*数据目录) {
        状态->界面助手状态 = -1;
        设置错误(错误, AG_ERR_UNSUPPORTED, "missing App data directory");
        return false;
    }
    char 内部[PATH_MAX];
    snprintf(状态->界面助手路径, sizeof(状态->界面助手路径),
             "/data/local/tmp/aa-uiauto.jar");
    int 长度 = snprintf(内部, sizeof(内部), "%s/aa-uiauto.jar", 数据目录);
    if (长度 <= 0 || (size_t)长度 >= sizeof(内部)) {
        状态->界面助手状态 = -1;
        设置错误(错误, AG_ERR_INVALID, "uiauto path is too long");
        return false;
    }
    const char *拷贝来源 = 内部;
    char 命令[PATH_MAX * 2];
    长度 = snprintf(
        命令, sizeof(命令),
        "run-as dev.androidagent cat '%s' > '%s' && chmod 644 '%s' "
        "&& wc -c < '%s'",
        内部, 状态->界面助手路径, 状态->界面助手路径,
        状态->界面助手路径);
    if (长度 <= 0 || (size_t)长度 >= sizeof(命令)) {
        状态->界面助手状态 = -1;
        设置错误(错误, AG_ERR_INVALID, "uiauto command is too long");
        return false;
    }
    ag_error 本地错误;
    清空错误(&本地错误);
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, 命令, 15000, 4096, 执行, &结果,
                              &本地错误);
    bool 成功 = 结果码 == AG_OK && 结果.退出码 == 0;
    long long 大小 = 0;
    if (成功 && 结果.标准输出.数据) {
        大小 = atoll(结果.标准输出.数据);
    }
    if (成功 && 大小 < 1024) {
        成功 = false;
    }
    释放命令结果(&结果);
    if (!成功) {
        /* release 版不可 run-as；App 会把同一 JAR 复制到外部私有目录，
         * shell 可直接读取并复制到 /data/local/tmp。 */
        const char *外部 =
            "/sdcard/Android/data/dev.androidagent/files/aa-uiauto.jar";
        拷贝来源 = 外部;
        长度 = snprintf(
            命令, sizeof(命令),
            "cp '%s' '%s' && chmod 644 '%s' && wc -c < '%s'",
            外部, 状态->界面助手路径, 状态->界面助手路径,
            状态->界面助手路径);
        if (长度 > 0 && (size_t)长度 < sizeof(命令)) {
            清空错误(&本地错误);
            初始化命令结果(&结果);
            结果码 = 执行设备命令(状态, 命令, 15000, 4096, 执行, &结果,
                                  &本地错误);
            成功 = 结果码 == AG_OK && 结果.退出码 == 0;
            大小 = 0;
            if (成功 && 结果.标准输出.数据) {
                大小 = atoll(结果.标准输出.数据);
            }
            if (成功 && 大小 < 1024) {
                成功 = false;
            }
            释放命令结果(&结果);
        }
    }
    bool 内嵌部署 = false;
    if (!成功) {
        /* 两个文件路径都不可读时，用内嵌 base64 直接写入。 */
        清空错误(&本地错误);
        内嵌部署 = 部署内嵌界面助手(状态, 执行, &本地错误);
        成功 = 内嵌部署;
    }
    if (成功) {
        char 源摘要[65] = {0};
        char 目标摘要[65] = {0};
        bool 有源 = 计算文件摘要(拷贝来源, 源摘要, sizeof(源摘要));
        bool 有目标 = 计算文件摘要(状态->界面助手路径, 目标摘要,
                                  sizeof(目标摘要));
        if (有源 && 有目标) {
            if (strcmp(源摘要, 目标摘要) != 0) {
                /* 目标 JAR 被替换，或复制不完整；不能执行。 */
                成功 = false;
            } else {
                复制字符串(状态->界面助手摘要, 源摘要,
                            sizeof(状态->界面助手摘要));
            }
        } else if (内嵌部署 && 有目标) {
            /* 内嵌数据的长度已在部署函数里核对；源文件不可读时用目标
             * 摘要作为下次复用的校验值。 */
            复制字符串(状态->界面助手摘要, 目标摘要,
                        sizeof(状态->界面助手摘要));
        } else if (!内嵌部署) {
            成功 = false;
        }
    }
    if (!成功) {
        状态->界面助手状态 = -1;
        if (getenv("AGENT_DEVICE_DEBUG")) {
            fprintf(stderr, "device: uiauto asset copy failed: %s\n",
                    本地错误.消息[0] ? 本地错误.消息 : "run-as failed");
        }
        设置错误(错误, AG_ERR_IO,
                "cannot deploy uiauto helper (run-as, external private dir, "
                "and embedded fallback all failed)");
        return false;
    }
    状态->界面助手状态 = 1;
    return true;
}

/* 通过 shell 启动 UiAutomation 助手；返回原始 JSON（响应缓冲里）。
 * 不同 ROM 对 app_process 的启动方式不一致：有的认 CLASSPATH 环境变量，
 * 有的要 -Djava.class.path，有的要 -e class 而不是 -c。这里逐个探测并
 * 缓存可用方式；全部失败时把每种方式的 stderr 一起带回。
 *
 * 不调用 /system/bin/uiautomator：AOSP 14/15 的 wrapper 把 CLASSPATH
 * 固定成 android.test.runner.jar:uiautomator.jar，缺 android.test.base.jar，
 * 在 Android 15 上会 ClassNotFound android.test.RepetitiveTest；直接
 * app_process 带完整 CLASSPATH 才是可靠的。 */
#define 界面助手策略数 4

static bool 构建界面助手命令(int 策略, const char *JAR, const char *操作,
                          const char *参数, ag_buf *命令)
{
    static const char 类路径[] =
        "/system/framework/uiautomator.jar:"
        "/system/framework/android.test.base.jar:"
        "/system/framework/android.test.runner.jar:";
    static const char 类名[] = "dev.androidagent.uiauto.DeviceAutomation";
    bool 用类参数 = (策略 == 2 || 策略 == 4);
    bool 用D参数 = (策略 == 3 || 策略 == 4);
    if (!缓冲追加字符串(命令,
                        "rm -f /data/local/tmp/aa-uiauto-out.json "
                        "/data/local/tmp/aa-uiauto.err; ")) {
        return false;
    }
    if (用D参数) {
        if (!缓冲追加格式(命令,
                          "app_process -Djava.class.path=%s%s "
                          "/system/bin "
                          "com.android.commands.uiautomator.Launcher "
                          "runtest -e jars ",
                          类路径, JAR)) {
            return false;
        }
    } else {
        if (!缓冲追加格式(命令,
                          "CLASSPATH=%s%s app_process /system/bin "
                          "com.android.commands.uiautomator.Launcher "
                          "runtest -e jars ",
                          类路径, JAR)) {
            return false;
        }
    }
    if (!追加引用文本(命令, JAR, false)) {
        return false;
    }
    if (用类参数) {
        if (!缓冲追加格式(命令, " -e class %s -e op %s -e args ",
                          类名, 操作)) {
            return false;
        }
    } else {
        if (!缓冲追加格式(命令, " -c %s -e op %s -e args ",
                          类名, 操作)) {
            return false;
        }
    }
    if (!追加引用文本(命令, 参数, false)) {
        return false;
    }
    return 缓冲追加字符串(
        命令,
        " >/dev/null 2>/data/local/tmp/aa-uiauto.err; "
        "cat /data/local/tmp/aa-uiauto-out.json");
}

static void 追加助手诊断(char *诊断, size_t 容量, size_t *长度,
                       int 策略, const char *片段)
{
    if (!诊断 || !长度 || *长度 + 1 >= 容量) {
        return;
    }
    int 写出 = snprintf(诊断 + *长度, 容量 - *长度,
                        "strategy %d: %s | ", 策略,
                        片段 && *片段 ? 片段 : "failed");
    if (写出 > 0) {
        *长度 += (size_t)写出;
        if (*长度 >= 容量) {
            *长度 = 容量 - 1;
        }
    }
}

static int 调用界面助手(设备状态 *状态, const ag_tool_exec *执行,
                       const char *操作, const char *参数JSON,
                       ag_buf *响应, ag_error *错误)
{
    if (!响应) {
        设置错误(错误, AG_ERR_INVALID, "missing response buffer");
        return AG_ERR_INVALID;
    }
    if (!确保界面助手(状态, 执行, 错误)) {
        return AG_ERR_UNSUPPORTED;
    }
    if (状态->界面助手策略 < 0 &&
        当前毫秒() < 状态->界面助手重试时间) {
        设置错误(错误, AG_ERR_IO, "%s",
                状态->界面助手最后错误[0]
                    ? 状态->界面助手最后错误
                    : "uiautomator helper unavailable");
        return AG_ERR_IO;
    }
    const char *参数 = 参数JSON && *参数JSON ? 参数JSON : "{}";
    int 起始策略 = 状态->界面助手策略 > 0 ? 状态->界面助手策略 : 1;
    const char *强制策略 = getenv("AGENT_DEVICE_UIAUTO_STRATEGY");
    if (强制策略 && *强制策略) {
        int 值 = atoi(强制策略);
        if (值 >= 1 && 值 <= 界面助手策略数) {
            起始策略 = 值;
        }
    }
    char 诊断[1024] = {0};
    size_t 诊断长 = 0;
    bool 传输失败 = false;
    for (int 序号 = 0; 序号 < 界面助手策略数; 序号++) {
        int 策略 = 起始策略 + 序号;
        if (策略 > 界面助手策略数) {
            策略 -= 界面助手策略数;
        }
        ag_buf 命令;
        初始化缓冲(&命令);
        if (!构建界面助手命令(策略, 状态->界面助手路径, 操作, 参数,
                              &命令)) {
            释放缓冲(&命令);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        命令结果 结果;
        初始化命令结果(&结果);
        int64_t 单次超时 = 状态->界面助手策略 == 策略 ? 60000 : 20000;
        int 结果码 = 执行设备命令(状态, 命令.数据, 单次超时,
                                  4u * 1024u * 1024u, 执行, &结果, 错误);
        释放缓冲(&命令);
        bool 成功 = false;
        if (结果码 == AG_OK && 结果.退出码 == 0 &&
            结果.标准输出.长度 > 0) {
            yyjson_doc *文档 = yyjson_read(结果.标准输出.数据,
                                           结果.标准输出.长度, 0);
            if (文档) {
                yyjson_doc_free(文档);
                成功 = true;
            }
        }
        if (成功) {
            状态->界面助手策略 = 策略;
            状态->界面助手重试时间 = 0;
            状态->界面助手最后错误[0] = '\0';
            缓冲追加(响应, 结果.标准输出.数据, 结果.标准输出.长度);
            释放命令结果(&结果);
            return AG_OK;
        }
        if (结果码 == AG_ERR_CANCELLED) {
            释放命令结果(&结果);
            return 结果码;
        }
        char 片段[360] = {0};
        if (结果码 != AG_OK) {
            snprintf(片段, sizeof(片段), "transport: %.280s",
                     错误 && 错误->消息[0] ? 错误->消息 : "adb error");
            追加助手诊断(诊断, sizeof(诊断), &诊断长, 策略, 片段);
            传输失败 = true;
            释放命令结果(&结果);
            /* ADB transport 本身失败时，换启动方式没有意义。 */
            break;
        }
        char 日志[260] = {0};
        命令结果 日志结果;
        初始化命令结果(&日志结果);
        ag_error 日志错误;
        清空错误(&日志错误);
        int 日志码 = 执行设备命令(
            状态, "tail -c 200 /data/local/tmp/aa-uiauto.err 2>/dev/null",
            5000, 2048, 执行, &日志结果, &日志错误);
        if (日志码 == AG_OK && 日志结果.标准输出.数据) {
            复制字符串(日志, 日志结果.标准输出.数据, sizeof(日志));
        }
        释放命令结果(&日志结果);
        size_t 日志长 = strlen(日志);
        while (日志长 > 0 &&
               (日志[日志长 - 1] == '\n' || 日志[日志长 - 1] == '\r')) {
            日志[--日志长] = '\0';
        }
        if (结果.退出码 != 0) {
            snprintf(片段, sizeof(片段), "exit=%d %.280s",
                     结果.退出码, 日志[0] ? 日志 : "no stderr");
        } else if (结果.标准输出.长度 == 0) {
            snprintf(片段, sizeof(片段), "no JSON, exit=0 %.280s",
                     日志[0] ? 日志 : "no stderr");
        } else {
            snprintf(片段, sizeof(片段), "invalid JSON %.280s",
                     日志[0] ? 日志 : "");
        }
        追加助手诊断(诊断, sizeof(诊断), &诊断长, 策略, 片段);
        释放命令结果(&结果);
    }
    if (传输失败) {
        /* 不清空策略缓存：ADB 恢复后下一次调用继续从已验证方式开始。 */
        复制字符串(状态->界面助手最后错误,
                    诊断[0] ? 诊断 : "uiautomator helper transport failed",
                    sizeof(状态->界面助手最后错误));
    } else {
        状态->界面助手策略 = -1;
        状态->界面助手重试时间 = 当前毫秒() + 60000;
        复制字符串(状态->界面助手最后错误,
                    诊断[0] ? 诊断 : "uiautomator helper failed",
                    sizeof(状态->界面助手最后错误));
    }
    设置错误(错误, AG_ERR_IO, "uiautomator helper failed: %.900s",
            状态->界面助手最后错误);
    fprintf(stderr, "device: uiauto helper op=%s failed: %s\n",
            操作, 状态->界面助手最后错误);
    return AG_ERR_IO;
}

/* 把助手 JSON 原样作为工具回执；ok=false 时标记为错误但保留字段。 */
static int 转发界面助手结果(ag_tool_output *输出, const ag_buf *响应)
{
    if (!响应 || !响应->数据) {
        return 工具错误(输出, "empty uiautomator helper result");
    }
    yyjson_doc *文档 = yyjson_read(响应->数据, 响应->长度, 0);
    if (!文档) {
        return 工具错误(输出, "invalid uiautomator helper result");
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *ok值 = yyjson_obj_get(根, "ok");
    bool 成功 = yyjson_is_bool(ok值) && yyjson_get_bool(ok值);
    yyjson_doc_free(文档);
    char *文本 = 复制文本(响应->数据);
    if (!文本) {
        return 工具错误(输出, "out of memory");
    }
    输出->文本 = 文本;
    输出->是错误 = !成功;
    return AG_OK;
}

static bool 解析PNG尺寸(const unsigned char *数据, size_t 长度,
                        int *宽度, int *高度)
{
    static const unsigned char 签名[8] = {
        0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n',
    };
    if (!数据 || 长度 < 24 || memcmp(数据, 签名, sizeof(签名)) != 0) {
        return false;
    }
    if (memcmp(数据 + 12, "IHDR", 4) != 0) {
        return false;
    }
    uint32_t 宽 = ((uint32_t)数据[16] << 24) | ((uint32_t)数据[17] << 16) |
                  ((uint32_t)数据[18] << 8) | (uint32_t)数据[19];
    uint32_t 高 = ((uint32_t)数据[20] << 24) | ((uint32_t)数据[21] << 16) |
                  ((uint32_t)数据[22] << 8) | (uint32_t)数据[23];
    if (宽 == 0 || 高 == 0 || 宽 > 20000 || 高 > 20000) {
        return false;
    }
    *宽度 = (int)宽;
    *高度 = (int)高;
    return true;
}

static void 生成时间戳(char *输出, size_t 容量)
{
    struct timespec 时间;
    clock_gettime(CLOCK_REALTIME, &时间);
    struct tm 本地;
    localtime_r(&时间.tv_sec, &本地);
    snprintf(输出, 容量, "%04d%02d%02d-%02d%02d%02d-%03ld",
             本地.tm_year + 1900, 本地.tm_mon + 1, 本地.tm_mday,
             本地.tm_hour, 本地.tm_min, 本地.tm_sec,
             时间.tv_nsec / 1000000L);
}

static void 清理文件名前缀(const char *来源, char *输出, size_t 容量)
{
    const char *基准 = 来源 ? strrchr(来源, '/') : NULL;
    基准 = 基准 ? 基准 + 1 : 来源;
    if (!基准 || !*基准) {
        复制字符串(输出, "screen", 容量);
        return;
    }
    size_t 写出 = 0;
    for (const unsigned char *游标 = (const unsigned char *)基准;
         *游标 && 写出 + 1 < 容量 && 写出 < 48; 游标++) {
        if (isalnum(*游标) || *游标 == '-' || *游标 == '_' || *游标 == '.') {
            输出[写出++] = (char)*游标;
        }
    }
    while (写出 > 0 && 输出[写出 - 1] == '.') {
        写出--;
    }
    输出[写出] = '\0';
    if (写出 == 0) {
        复制字符串(输出, "screen", 容量);
    }
}

static bool 匹配字面量(const char *源, size_t 剩余, const char *字面量)
{
    size_t 长度 = strlen(字面量);
    return 剩余 >= 长度 && memcmp(源, 字面量, 长度) == 0;
}

static size_t 码点转UTF8(uint32_t 码点, char *输出, size_t 容量)
{
    if (码点 <= 0x7F) {
        if (容量 < 1) return 0;
        输出[0] = (char)码点;
        return 1;
    }
    if (码点 <= 0x7FF) {
        if (容量 < 2) return 0;
        输出[0] = (char)(0xC0 | (码点 >> 6));
        输出[1] = (char)(0x80 | (码点 & 0x3F));
        return 2;
    }
    if (码点 <= 0xFFFF) {
        if (容量 < 3) return 0;
        输出[0] = (char)(0xE0 | (码点 >> 12));
        输出[1] = (char)(0x80 | ((码点 >> 6) & 0x3F));
        输出[2] = (char)(0x80 | (码点 & 0x3F));
        return 3;
    }
    if (码点 <= 0x10FFFF) {
        if (容量 < 4) return 0;
        输出[0] = (char)(0xF0 | (码点 >> 18));
        输出[1] = (char)(0x80 | ((码点 >> 12) & 0x3F));
        输出[2] = (char)(0x80 | ((码点 >> 6) & 0x3F));
        输出[3] = (char)(0x80 | (码点 & 0x3F));
        return 4;
    }
    return 0;
}

static void 解码实体(const char *源, size_t 长度, char *输出, size_t 容量)
{
    if (!输出 || 容量 == 0) {
        return;
    }
    size_t 写出 = 0;
    for (size_t 位置 = 0; 位置 < 长度 && 写出 + 1 < 容量;) {
        if (源[位置] != '&') {
            输出[写出++] = 源[位置++];
            continue;
        }
        size_t 剩余 = 长度 - 位置;
        if (匹配字面量(源 + 位置, 剩余, "&amp;")) {
            输出[写出++] = '&';
            位置 += 5;
        } else if (匹配字面量(源 + 位置, 剩余, "&lt;")) {
            输出[写出++] = '<';
            位置 += 4;
        } else if (匹配字面量(源 + 位置, 剩余, "&gt;")) {
            输出[写出++] = '>';
            位置 += 4;
        } else if (匹配字面量(源 + 位置, 剩余, "&quot;")) {
            输出[写出++] = '"';
            位置 += 6;
        } else if (匹配字面量(源 + 位置, 剩余, "&apos;")) {
            输出[写出++] = '\'';
            位置 += 6;
        } else if (剩余 > 2 && 源[位置 + 1] == '#') {
            size_t 游标 = 位置 + 2;
            int 进制 = 10;
            if (游标 < 长度 && (源[游标] == 'x' || 源[游标] == 'X')) {
                进制 = 16;
                游标++;
            }
            uint32_t 码点 = 0;
            bool 有数字 = false;
            while (游标 < 长度 && 源[游标] != ';') {
                int 数字;
                unsigned char 字符 = (unsigned char)源[游标];
                if (字符 >= '0' && 字符 <= '9') {
                    数字 = 字符 - '0';
                } else if (进制 == 16 && 字符 >= 'a' && 字符 <= 'f') {
                    数字 = 字符 - 'a' + 10;
                } else if (进制 == 16 && 字符 >= 'A' && 字符 <= 'F') {
                    数字 = 字符 - 'A' + 10;
                } else {
                    break;
                }
                码点 = 码点 * (uint32_t)进制 + (uint32_t)数字;
                有数字 = true;
                游标++;
            }
            if (有数字 && 游标 < 长度 && 源[游标] == ';') {
                char 编码[4];
                size_t 字节 = 码点转UTF8(码点, 编码, sizeof(编码));
                for (size_t 索引 = 0; 索引 < 字节 && 写出 + 1 < 容量;
                     索引++) {
                    输出[写出++] = 编码[索引];
                }
                位置 = 游标 + 1;
            } else {
                输出[写出++] = 源[位置++];
            }
        } else {
            输出[写出++] = 源[位置++];
        }
    }
    输出[写出] = '\0';
}

static bool 取属性(const char *标签, size_t 长度, const char *键,
                   char *输出, size_t 容量)
{
    size_t 键长 = strlen(键);
    if (!标签 || !输出 || 容量 == 0 || 键长 == 0) {
        return false;
    }
    输出[0] = '\0';
    for (size_t 位置 = 0; 位置 + 键长 + 2 < 长度; 位置++) {
        if (位置 > 0 && 标签[位置 - 1] != ' ') {
            continue;
        }
        if (memcmp(标签 + 位置, 键, 键长) != 0 ||
            标签[位置 + 键长] != '=' ||
            标签[位置 + 键长 + 1] != '"') {
            continue;
        }
        size_t 起点 = 位置 + 键长 + 2;
        size_t 终点 = 起点;
        while (终点 < 长度 && 标签[终点] != '"') {
            终点++;
        }
        解码实体(标签 + 起点, 终点 - 起点, 输出, 容量);
        return true;
    }
    return false;
}

typedef struct 界面节点 {
    int 父;
    int 深度;
    int 左;
    int 上;
    int 右;
    int 下;
    bool 可点击;
    bool 长按;
    bool 可滚动;
    bool 可编辑;
    bool 已聚焦;
    bool 已选中;
    bool 已勾选;
    bool 密码;
    bool 启用;
    char 类名[96];
    char 文本[256];
    char 描述[160];
    char 标识[192];
    char 包名[96];
} 界面节点;

typedef struct 界面树 {
    界面节点 *节点;
    size_t 数量;
    size_t 容量;
    int 旋转;
    int 宽度;
    int 高度;
    bool 截断;
} 界面树;

static void 释放界面树(界面树 *树)
{
    if (!树) {
        return;
    }
    free(树->节点);
    树->节点 = NULL;
    树->数量 = 0;
    树->容量 = 0;
}

static bool 追加界面节点(界面树 *树, const 界面节点 *节点)
{
    if (树->数量 >= 设备界面节点上限) {
        树->截断 = true;
        return false;
    }
    if (树->数量 == 树->容量) {
        size_t 新容量 = 树->容量 ? 树->容量 * 2 : 64;
        if (新容量 > 设备界面节点上限) {
            新容量 = 设备界面节点上限;
        }
        界面节点 *新节点 = realloc(树->节点, 新容量 * sizeof(*新节点));
        if (!新节点) {
            return false;
        }
        树->节点 = 新节点;
        树->容量 = 新容量;
    }
    树->节点[树->数量++] = *节点;
    return true;
}

static bool 属性为真(const char *标签, size_t 长度, const char *键)
{
    char 值[16];
    return 取属性(标签, 长度, 键, 值, sizeof(值)) &&
           strcmp(值, "true") == 0;
}

static void 解析边界(const char *标签, size_t 长度, 界面节点 *节点)
{
    char 值[96];
    if (!取属性(标签, 长度, "bounds", 值, sizeof(值))) {
        return;
    }
    int 左 = 0, 上 = 0, 右 = 0, 下 = 0;
    if (sscanf(值, "[%d,%d][%d,%d]", &左, &上, &右, &下) == 4) {
        节点->左 = 左;
        节点->上 = 上;
        节点->右 = 右;
        节点->下 = 下;
    }
}

static bool 解析界面树(const char *XML, size_t 长度, 界面树 *树)
{
    if (!XML || 长度 == 0 || !树) {
        return false;
    }
    int 栈[512];
    int 栈顶 = 0;
    const char *游标 = XML;
    const char *结束 = XML + 长度;
    while (游标 < 结束) {
        const char *尖括号 = memchr(游标, '<', (size_t)(结束 - 游标));
        if (!尖括号) {
            break;
        }
        size_t 剩余 = (size_t)(结束 - 尖括号);
        if (匹配字面量(尖括号, 剩余, "</node>")) {
            if (栈顶 > 0) {
                栈顶--;
            }
            游标 = 尖括号 + 7;
            continue;
        }
        if (匹配字面量(尖括号, 剩余, "<hierarchy")) {
            const char *标签尾 = memchr(尖括号, '>', 剩余);
            if (标签尾) {
                char 值[16];
                if (取属性(尖括号, (size_t)(标签尾 - 尖括号), "rotation",
                           值, sizeof(值))) {
                    树->旋转 = atoi(值);
                }
                游标 = 标签尾 + 1;
            } else {
                break;
            }
            continue;
        }
        if (匹配字面量(尖括号, 剩余, "<node") &&
            (剩余 > 5 && (尖括号[5] == ' ' || 尖括号[5] == '>'))) {
            const char *标签尾 = memchr(尖括号, '>', 剩余);
            if (!标签尾) {
                树->截断 = true;
                break;
            }
            size_t 标签长 = (size_t)(标签尾 - 尖括号);
            界面节点 节点;
            memset(&节点, 0, sizeof(节点));
            节点.父 = 栈顶 > 0 ? 栈[栈顶 - 1] : -1;
            节点.深度 = 栈顶;
            取属性(尖括号, 标签长, "class", 节点.类名, sizeof(节点.类名));
            取属性(尖括号, 标签长, "text", 节点.文本, sizeof(节点.文本));
            取属性(尖括号, 标签长, "content-desc", 节点.描述,
                   sizeof(节点.描述));
            取属性(尖括号, 标签长, "resource-id", 节点.标识,
                   sizeof(节点.标识));
            取属性(尖括号, 标签长, "package", 节点.包名, sizeof(节点.包名));
            节点.可点击 = 属性为真(尖括号, 标签长, "clickable");
            节点.长按 = 属性为真(尖括号, 标签长, "long-clickable");
            节点.可滚动 = 属性为真(尖括号, 标签长, "scrollable");
            节点.已聚焦 = 属性为真(尖括号, 标签长, "focused");
            节点.已选中 = 属性为真(尖括号, 标签长, "selected");
            节点.已勾选 = 属性为真(尖括号, 标签长, "checked");
            节点.密码 = 属性为真(尖括号, 标签长, "password");
            char 启用值[16];
            节点.启用 = !取属性(尖括号, 标签长, "enabled", 启用值,
                                sizeof(启用值)) ||
                        strcmp(启用值, "false") != 0;
            char 可见值[16];
            bool 可见 = !取属性(尖括号, 标签长, "visible-to-user", 可见值,
                                sizeof(可见值)) ||
                        strcmp(可见值, "true") == 0;
            节点.可编辑 = strstr(节点.类名, "EditText") != NULL ||
                          strstr(节点.类名, "AutoCompleteTextView") != NULL ||
                          strstr(节点.类名, "SearchView") != NULL;
            解析边界(尖括号, 标签长, &节点);
            /* 回收/虚拟化视图会给出负宽高或荒谬坐标，直接丢弃，避免
             * all=true 把不可点击的坐标暴露给模型。 */
            bool 边界有效 = 节点.右 > 节点.左 && 节点.下 > 节点.上 &&
                            节点.右 <= 20000 && 节点.下 <= 20000 &&
                            节点.左 >= -20000 && 节点.上 >= -20000;
            int 索引 = -1;
            bool 有趣 = 可见 && 边界有效 &&
                        (节点.文本[0] || 节点.描述[0] || 节点.标识[0] ||
                         节点.可点击 || 节点.长按 || 节点.可滚动 ||
                         节点.可编辑 || 节点.已聚焦 || 节点.已选中 ||
                         节点.已勾选);
            if (有趣 &&
                追加界面节点(树, &节点)) {
                索引 = (int)(树->数量 - 1);
                if (节点.右 > 树->宽度) 树->宽度 = 节点.右;
                if (节点.下 > 树->高度) 树->高度 = 节点.下;
            }
            /* uiautomator 的叶子节点是自闭合的 <node ... />，它没有
             * </node>；如果不判断自闭合，每遇到一个兄弟节点就会把
             * 栈顶继续压深，整棵树的层级和缩进都会错乱。 */
            bool 自闭合 = 标签长 > 0 && 尖括号[标签长 - 1] == '/';
            if (!自闭合) {
                if (栈顶 < (int)(sizeof(栈) / sizeof(栈[0]))) {
                    栈[栈顶++] = 索引 >= 0 ? 索引 : 节点.父;
                } else {
                    树->截断 = true;
                }
            }
            游标 = 标签尾 + 1;
            continue;
        }
        游标 = 尖括号 + 1;
    }
    return 树->数量 > 0;
}

static void 转义输出文本(ag_buf *输出, const char *文本)
{
    if (!文本) {
        return;
    }
    for (const unsigned char *游标 = (const unsigned char *)文本; *游标;
         游标++) {
        switch (*游标) {
        case '\n':
            缓冲追加字符串(输出, "\\n");
            break;
        case '\r':
            缓冲追加字符串(输出, "\\r");
            break;
        case '\t':
            缓冲追加字符串(输出, "\\t");
            break;
        case '"':
            缓冲追加字符串(输出, "\\\"");
            break;
        case '\\':
            缓冲追加字符串(输出, "\\\\");
            break;
        default:
            缓冲追加字符(输出, (char)*游标);
            break;
        }
    }
}

static bool 节点有趣(const 界面节点 *节点)
{
    return 节点->文本[0] || 节点->描述[0] || 节点->标识[0] ||
           节点->可点击 || 节点->长按 || 节点->可滚动 ||
           节点->可编辑 || 节点->已聚焦 || 节点->已选中 ||
           节点->已勾选;
}

static void 输出界面节点(ag_buf *输出, size_t 序号,
                        const 界面节点 *节点,
                        const char **上一个包名)
{
    int 缩进 = 节点->深度;
    if (缩进 > 12) 缩进 = 12;
    for (int 索引 = 0; 索引 < 缩进; 索引++) {
        缓冲追加字符串(输出, "  ");
    }
    缓冲追加格式(输出, "[%zu] %s", 序号,
                   节点->类名[0] ? 节点->类名 : "node");
    if (节点->密码) {
        /* 密码框的 text 在多数 uiautomator 实现里是明文；不能发给模型。 */
        if (节点->文本[0]) {
            缓冲追加字符串(输出, " text=\"***\"");
        }
    } else if (节点->文本[0]) {
        缓冲追加字符串(输出, " text=\"");
        转义输出文本(输出, 节点->文本);
        缓冲追加字符(输出, '"');
    }
    if (节点->描述[0]) {
        缓冲追加字符串(输出, " desc=\"");
        转义输出文本(输出, 节点->描述);
        缓冲追加字符(输出, '"');
    }
    if (节点->标识[0]) {
        缓冲追加字符串(输出, " id=\"");
        转义输出文本(输出, 节点->标识);
        缓冲追加字符(输出, '"');
    }
    if (节点->包名[0] &&
        (!*上一个包名 || strcmp(*上一个包名, 节点->包名) != 0)) {
        缓冲追加字符串(输出, " pkg=\"");
        转义输出文本(输出, 节点->包名);
        缓冲追加字符(输出, '"');
        *上一个包名 = 节点->包名;
    }
    缓冲追加格式(输出, " bounds=%d,%d,%d,%d",
                   节点->左, 节点->上, 节点->右, 节点->下);
    if (节点->可点击) 缓冲追加字符串(输出, " clickable");
    if (节点->长按) 缓冲追加字符串(输出, " long-clickable");
    if (节点->可滚动) 缓冲追加字符串(输出, " scrollable");
    if (节点->可编辑) 缓冲追加字符串(输出, " editable");
    if (节点->已聚焦) 缓冲追加字符串(输出, " focused");
    if (节点->已选中) 缓冲追加字符串(输出, " selected");
    if (节点->已勾选) 缓冲追加字符串(输出, " checked");
    if (节点->密码) 缓冲追加字符串(输出, " password");
    if (!节点->启用) 缓冲追加字符串(输出, " disabled");
    缓冲追加字符(输出, '\n');
}

static int 获取界面树(设备状态 *状态, const ag_tool_exec *执行,
                      界面树 *树, char *焦点, size_t 焦点容量,
                      ag_buf *原始XML, ag_error *错误)
{
    memset(树, 0, sizeof(*树));
    if (原始XML) {
        重置缓冲(原始XML);
    }
    if (焦点 && 焦点容量) {
        焦点[0] = '\0';
    }
    char 临时路径[PATH_MAX];
    snprintf(临时路径, sizeof(临时路径),
             "/data/local/tmp/agent-ui-%lld-%lld.xml",
             (long long)getpid(), (long long)当前毫秒());
    char 命令[PATH_MAX * 4 + 1024];
    snprintf(命令, sizeof(命令),
             "uiautomator dump --compressed '%s' >/dev/null 2>&1; "
             "if [ -s '%s' ]; then cat '%s'; else echo '__AGENT_UI_FAILED__'; fi; "
             "rm -f '%s'; echo; echo '__AGENT_FOCUS__'; "
             "dumpsys window 2>/dev/null | "
             "grep -E 'mCurrentFocus|mFocusedApp' | head -4",
             临时路径, 临时路径, 临时路径, 临时路径);
    命令结果 结果;
    int 结果码 = AG_ERR_IO;
    for (int 尝试 = 0; 尝试 < 2; 尝试++) {
        初始化命令结果(&结果);
        清空错误(错误);
        结果码 = 执行设备命令(状态, 命令, 30000, 设备界面输出上限,
                              执行, &结果, 错误);
        /* uiautomator 偶发 "remote call failed: execute"，重试一次即可；
         * 不要把一次瞬时失败直接抛给模型。 */
        bool 可重试 = 结果码 == AG_OK &&
                      (!结果.标准输出.数据 ||
                       !包含字符串(结果.标准输出.数据, "<hierarchy"));
        if (结果码 != AG_OK && 结果码 != AG_ERR_CANCELLED) {
            可重试 = true;
        }
        if (!可重试 || 尝试 == 1) {
            break;
        }
        释放命令结果(&结果);
        if (!等待毫秒(300, 执行)) {
            设置错误(错误, AG_ERR_CANCELLED, "cancelled");
            return AG_ERR_CANCELLED;
        }
    }
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        return 结果码;
    }
    清洗NUL(&结果.标准输出);
    清洗NUL(&结果.标准错误);
    char *标记 = 结果.标准输出.数据
                     ? strstr(结果.标准输出.数据, "__AGENT_FOCUS__")
                     : NULL;
    size_t XML长度 = 结果.标准输出.长度;
    if (标记) {
        XML长度 = (size_t)(标记 - 结果.标准输出.数据);
        if (焦点 && 焦点容量) {
            char *来源 = 标记 + strlen("__AGENT_FOCUS__");
            while (*来源 == '\n' || *来源 == '\r' || *来源 == ' ') {
                来源++;
            }
            size_t 写出 = 0;
            while (*来源 && 写出 + 1 < 焦点容量 &&
                    *来源 != '\n' && *来源 != '\r') {
                焦点[写出++] = *来源++;
            }
            焦点[写出] = '\0';
        }
    }
    bool 失败 = XML长度 == 0 ||
                包含字符串(结果.标准输出.数据, "__AGENT_UI_FAILED__") ||
                !包含字符串(结果.标准输出.数据, "<hierarchy");
    if (失败) {
        设置错误(错误, AG_ERR_IO,
                "uiautomator dump failed; unlock the screen and retry: %.400s",
                命令错误文本(&结果));
        释放命令结果(&结果);
        return AG_ERR_IO;
    }
    if (原始XML) {
        缓冲追加(原始XML, 结果.标准输出.数据, XML长度);
    }
    if (!解析界面树(结果.标准输出.数据, XML长度, 树)) {
        设置错误(错误, AG_ERR_IO,
                "uiautomator returned no usable nodes: %.400s",
                命令错误文本(&结果));
        释放命令结果(&结果);
        return AG_ERR_IO;
    }
    释放命令结果(&结果);
    return AG_OK;
}

static bool 包含忽略大小写(const char *文本, const char *目标)
{
    if (!文本 || !目标) {
        return false;
    }
    size_t 目标长 = strlen(目标);
    if (目标长 == 0) {
        return true;
    }
    for (const unsigned char *游标 = (const unsigned char *)文本; *游标;
         游标++) {
        size_t 索引 = 0;
        while (索引 < 目标长 && 游标[索引] &&
               tolower(游标[索引]) ==
                   tolower((unsigned char)目标[索引])) {
            索引++;
        }
        if (索引 == 目标长) {
            return true;
        }
    }
    return false;
}

static bool 文本匹配(const char *值, const char *目标, bool 精确)
{
    if (!值 || !目标 || !*目标) {
        return false;
    }
    if (精确) {
        return strcmp(值, 目标) == 0;
    }
    return 包含忽略大小写(值, 目标);
}

static bool 标识匹配(const char *值, const char *目标)
{
    if (!值 || !目标 || !*目标) {
        return false;
    }
    size_t 值长 = strlen(值);
    size_t 目标长 = strlen(目标);
    if (strcmp(值, 目标) == 0) {
        return true;
    }
    return 目标长 <= 值长 && strcmp(值 + 值长 - 目标长, 目标) == 0;
}

static bool 节点匹配(const 界面节点 *节点, const char *文本,
                     const char *标识, const char *描述,
                     const char *包名, bool 精确)
{
    if (包名 && *包名 && 节点->包名[0] &&
        strcmp(节点->包名, 包名) != 0) {
        return false;
    }
    if (文本 && *文本) {
        if (!文本匹配(节点->文本, 文本, 精确) &&
            !文本匹配(节点->描述, 文本, 精确)) {
            return false;
        }
    }
    if (标识 && *标识) {
        if (!标识匹配(节点->标识, 标识)) {
            return false;
        }
    }
    if (描述 && *描述) {
        if (!文本匹配(节点->描述, 描述, 精确)) {
            return false;
        }
    }
    return (文本 && *文本) || (标识 && *标识) || (描述 && *描述);
}

static int 可点击祖先(const 界面树 *树, int 索引)
{
    int 当前 = 索引;
    while (当前 >= 0 && (size_t)当前 < 树->数量) {
        const 界面节点 *节点 = &树->节点[当前];
        if ((节点->可点击 || 节点->长按) &&
            节点->右 > 节点->左 && 节点->下 > 节点->上) {
            return 当前;
        }
        当前 = 节点->父;
    }
    return -1;
}

static int 查找界面节点(const 界面树 *树, const char *文本,
                        const char *标识, const char *描述,
                        const char *包名, bool 精确, int64_t 序号,
                        int64_t *已匹配)
{
    if (!树 || !已匹配) {
        return -1;
    }
    for (size_t 索引 = 0; 索引 < 树->数量; 索引++) {
        if (!节点匹配(&树->节点[索引], 文本, 标识, 描述, 包名, 精确)) {
            continue;
        }
        if (*已匹配 == 序号) {
            return (int)索引;
        }
        (*已匹配)++;
    }
    return -1;
}

static bool 解析屏幕尺寸(const char *文本, int *宽度, int *高度)
{
    if (!文本) {
        return false;
    }
    *宽度 = 0;
    *高度 = 0;
    for (const char *游标 = 文本; *游标; 游标++) {
        if (!isdigit((unsigned char)*游标)) {
            continue;
        }
        char *宽尾 = NULL;
        long 宽 = strtol(游标, &宽尾, 10);
        if (!宽尾 || *宽尾 != 'x') {
            continue;
        }
        char *高尾 = NULL;
        long 高 = strtol(宽尾 + 1, &高尾, 10);
        if (高尾 != 宽尾 + 1 && 宽 > 0 && 高 > 0) {
            *宽度 = (int)宽;
            *高度 = (int)高;
            return true;
        }
    }
    return false;
}

static int 读取屏幕尺寸(设备状态 *状态, const ag_tool_exec *执行,
                        int *宽度, int *高度, ag_error *错误)
{
    if (状态 && 状态->缓存屏宽 > 0 && 状态->缓存屏高 > 0 &&
        当前毫秒() - 状态->缓存屏幕时间 < 60000) {
        *宽度 = 状态->缓存屏宽;
        *高度 = 状态->缓存屏高;
        return AG_OK;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, "wm size", 15000, 64 * 1024, 执行,
                              &结果, 错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        return 结果码;
    }
    if (结果.退出码 != 0 ||
        !解析屏幕尺寸(结果.标准输出.数据, 宽度, 高度)) {
        设置错误(错误, AG_ERR_IO, "cannot read screen size: %.300s",
                命令错误文本(&结果));
        释放命令结果(&结果);
        return AG_ERR_IO;
    }
    if (状态) {
        状态->缓存屏宽 = *宽度;
        状态->缓存屏高 = *高度;
        状态->缓存屏幕时间 = 当前毫秒();
    }
    释放命令结果(&结果);
    return AG_OK;
}

static int 返回JSON(ag_tool_output *输出, yyjson_mut_doc *文档)
{
    if (!文档) {
        return 工具错误(输出, "out of memory");
    }
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, 0, &长度);
    yyjson_mut_doc_free(文档);
    if (!文本) {
        return 工具错误(输出, "cannot encode tool result");
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static yyjson_mut_doc *新结果文档(const 设备状态 *状态)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    if (!根) {
        yyjson_mut_doc_free(文档);
        return NULL;
    }
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_bool(文档, 根, "ok", true);
    if (状态 && 状态->实际后端[0]) {
        yyjson_mut_obj_add_str(文档, 根, "backend", 状态->实际后端);
    }
    if (状态 && 状态->序列号[0]) {
        yyjson_mut_obj_add_str(文档, 根, "serial", 状态->序列号);
    }
    return 文档;
}

/* adb/root 模式的界面操作是纯 adb：读 UI 用 uiautomator，输入用
 * input/ADBKeyboard，不调用无障碍。回执显式标注 ui_backend。 */
static yyjson_mut_doc *新界面结果文档(const 设备状态 *状态)
{
    yyjson_mut_doc *回包 = 新结果文档(状态);
    if (!回包) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "ui_backend", "uiautomator");
    yyjson_mut_obj_add_str(
        回包, 根, "ui_note",
        "adb/root mode uses the embedded UiAutomation helper for multi-window "
        "dumps, ACTION_SET_TEXT and gesture paths; if the helper is "
        "unavailable it falls back to uiautomator dump/input");
    return 回包;
}

/* ---------------------------- 工具实现 ---------------------------- */

static int 设备信息工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    (void)参数JSON;
    设备状态 *状态 = (设备状态 *)用户;
    int 准备 = 准备后端(状态, 执行, 错误);
    if (准备 != AG_OK) {
        return 准备;
    }
    if (是无障碍(状态)) {
        yyjson_doc *响应 = NULL;
        int 结果码 = 无障碍执行(状态, 执行, 新无障碍请求("info"),
                                  &响应, 错误);
        if (结果码 != AG_OK) {
            const char *消息 = 错误 && 错误->消息[0]
                                   ? 错误->消息 : "device info failed";
            return 工具错误(输出, "%s", 消息);
        }
        yyjson_val *根 = yyjson_doc_get_root(响应);
        ag_buf 文本;
        初始化缓冲(&文本);
        缓冲追加格式(
            &文本,
            "backend: accessibility\nui: accessibility\nmodel: %s\n"
            "brand: %s\n"
            "android: %s (sdk %lld)\nsize: %lldx%lld\ndensity: %lld\n"
            "rotation: %lld\npackage: %s\nwindow_class: %s\nactivity: %s\n",
            JSON字符串(根, "model", ""), JSON字符串(根, "brand", ""),
            JSON字符串(根, "android", ""),
            (long long)JSON整数(根, "sdk", 0),
            (long long)JSON整数(根, "width", 0),
            (long long)JSON整数(根, "height", 0),
            (long long)JSON整数(根, "density", 0),
            (long long)JSON整数(根, "rotation", 0),
            JSON字符串(根, "package", ""),
            JSON字符串(根, "window_class", ""),
            JSON字符串(根, "activity", ""));
        yyjson_doc_free(响应);
        工具文本(输出, 取出缓冲(&文本));
        return AG_OK;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    const char *命令 =
        "echo model=$(getprop ro.product.model);"
        "echo brand=$(getprop ro.product.brand);"
        "echo android=$(getprop ro.build.version.release);"
        "echo sdk=$(getprop ro.build.version.sdk);"
        "echo size=$(wm size 2>/dev/null | tr '\\n' ';');"
        "echo density=$(wm density 2>/dev/null | tr '\\n' ';');"
        "echo focus=$(dumpsys window 2>/dev/null | "
        "grep -E 'mCurrentFocus|mFocusedApp' | head -4 | tr '\\n' ';');"
        "echo activity=$(dumpsys activity activities 2>/dev/null | "
        "grep -E 'mResumedActivity|topResumedActivity' | head -2 | "
        "tr '\\n' ';');"
        "echo battery=$(dumpsys battery 2>/dev/null | "
        "grep -E 'level:|status:' | tr '\\n' ';')";
    int 结果码 = 执行设备命令(状态, 命令, 20000, 128 * 1024, 执行,
                              &结果, 错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        return 结果码;
    }
    if (结果.退出码 != 0 && 结果.标准输出.长度 == 0) {
        int 返回 = 工具错误(输出, "device_info failed (exit %d): %s",
                            结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        return 返回;
    }
    清洗NUL(&结果.标准输出);
    清洗NUL(&结果.标准错误);
    ag_buf 文本;
    初始化缓冲(&文本);
    缓冲追加格式(&文本, "backend: %s\nui: uiautomator\n",
                 状态->实际后端);
    缓冲追加字符串(&文本,
                   "ui_note: adb/root mode uses the embedded UiAutomation "
                   "helper for multi-window dumps, ACTION_SET_TEXT and "
                   "gesture paths; if the helper is unavailable it falls "
                   "back to uiautomator dump/input\n");
    if (状态->序列号[0]) {
        缓冲追加格式(&文本, "serial: %s\n", 状态->序列号);
    }
    缓冲追加(&文本, 结果.标准输出.数据, 结果.标准输出.长度);
    if (结果.标准错误.长度) {
        缓冲追加字符串(&文本, "\nstderr:\n");
        缓冲追加(&文本, 结果.标准错误.数据, 结果.标准错误.长度);
    }
    释放命令结果(&结果);
    工具文本(输出, 取出缓冲(&文本));
    return AG_OK;
}

static int 保存截图数据(设备状态 *状态, const ag_tool_exec *执行,
                        const void *数据, size_t 长度, const char *前缀,
                        int 宽度, int 高度, bool 附加,
                        ag_tool_output *输出)
{
    const char *工作区 = 运行时工作区或插件(执行 ? 执行->插件上下文 : 0);
    if (!工作区 || !*工作区) {
        工作区 = ".";
    }
    char 相对目录[256];
    snprintf(相对目录, sizeof(相对目录), "%s",
             状态->截图目录[0] ? 状态->截图目录 : ".agent/device");
    char 时间[64];
    生成时间戳(时间, sizeof(时间));
    char 文件名[160];
    snprintf(文件名, sizeof(文件名), "%s-%s.png", 前缀, 时间);
    char 相对路径[PATH_MAX];
    snprintf(相对路径, sizeof(相对路径), "%s/%s", 相对目录, 文件名);
    char 绝对目录[PATH_MAX];
    ag_error 路径错误;
    清空错误(&路径错误);
    if (!解析路径(工作区, 相对目录, 绝对目录, sizeof(绝对目录),
                  &路径错误)) {
        return 工具错误(输出, "cannot resolve screenshot directory: %s",
                        路径错误.消息[0] ? 路径错误.消息 : "invalid path");
    }
    if (!创建目录(绝对目录, &路径错误)) {
        return 工具错误(输出, "cannot create screenshot directory: %s",
                        路径错误.消息[0] ? 路径错误.消息 : "io error");
    }
    char 绝对路径[PATH_MAX];
    if (!解析路径(工作区, 相对路径, 绝对路径, sizeof(绝对路径),
                  &路径错误) ||
        !原子写文件(绝对路径, 数据, 长度, &路径错误)) {
        return 工具错误(输出, "cannot save screenshot: %s",
                        路径错误.消息[0] ? 路径错误.消息 : "io error");
    }
    yyjson_mut_doc *回包 = 新结果文档(状态);
    if (!回包) {
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "path", 相对路径);
    yyjson_mut_obj_add_str(回包, 根, "absolute", 绝对路径);
    yyjson_mut_obj_add_int(回包, 根, "width", 宽度);
    yyjson_mut_obj_add_int(回包, 根, "height", 高度);
    yyjson_mut_obj_add_int(回包, 根, "bytes", (int64_t)长度);
    if (附加) {
        yyjson_mut_obj_add_bool(回包, 根, "attach", true);
    }
    yyjson_mut_obj_add_str(回包, 根, "note",
                           "Screenshot saved in the workspace. Use device_ui "
                           "for a text representation of the screen; with "
                           "attach=true a vision-capable model receives the "
                           "PNG as visual context for the next step.");
    return 返回JSON(输出, 回包);
}

static int 设备截屏工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "screenshot", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    const char *名称 = 取字符串参数(文档, "name", "screen");
    bool 附加 = 取布尔参数(文档, "attach", false);
    char 前缀[64];
    清理文件名前缀(名称, 前缀, sizeof(前缀));
    bool 走无障碍 = 界面可走无障碍(状态, 执行);
    if (!走无障碍) {
        int 准备 = 准备后端(状态, 执行, 错误);
        if (准备 != AG_OK) {
            yyjson_doc_free(文档);
            return 准备;
        }
    }
    if (走无障碍) {
        yyjson_doc *响应 = NULL;
        int 结果码 = 无障碍执行(状态, 执行, 新无障碍请求("screenshot"),
                                  &响应, 错误);
        if (结果码 != AG_OK) {
            const char *消息 = 错误 && 错误->消息[0]
                                   ? 错误->消息 : "screenshot failed";
            yyjson_doc_free(文档);
            return 工具错误(输出, "%s", 消息);
        }
        yyjson_val *根 = yyjson_doc_get_root(响应);
        const char *路径 = JSON字符串(根, "path", NULL);
        char 路径副本[PATH_MAX];
        路径副本[0] = '\0';
        if (路径 && *路径) {
            复制字符串(路径副本, 路径, sizeof(路径副本));
        }
        int 宽度 = (int)JSON整数(根, "width", 0);
        int 高度 = (int)JSON整数(根, "height", 0);
        yyjson_doc_free(响应);
        if (!路径副本[0]) {
            yyjson_doc_free(文档);
            return 工具错误(输出, "accessibility screenshot returned no path");
        }
        /* 前端返回的路径不能直接信任：只接受 App 截图缓存目录里的普通
         * PNG 文件，避免异常响应让插件读取/删除任意文件。 */
        struct stat 截图信息;
        size_t 截图路径长度 = strlen(路径副本);
        bool 可信目录 = strstr(路径副本, "/cache/device/") != NULL ||
                        strncmp(路径副本, "/tmp/", 5) == 0;
        if (!可信目录 || 截图路径长度 < 4 ||
            strcmp(路径副本 + 截图路径长度 - 4, ".png") != 0 ||
            lstat(路径副本, &截图信息) != 0 ||
            !S_ISREG(截图信息.st_mode)) {
            yyjson_doc_free(文档);
            return 工具错误(输出,
                            "accessibility screenshot path is not trusted");
        }
        ag_buf 数据;
        初始化缓冲(&数据);
        ag_error 读错误;
        清空错误(&读错误);
        if (!文件读取(路径副本, &数据, 设备截屏输出上限, &读错误)) {
            int 返回 = 工具错误(输出, "cannot read screenshot %s: %s",
                                路径副本, 读错误.消息[0] ? 读错误.消息
                                                      : "io error");
            释放缓冲(&数据);
            yyjson_doc_free(文档);
            return 返回;
        }
        (void)unlink(路径副本);
        if (!解析PNG尺寸((const unsigned char *)数据.数据, 数据.长度,
                         &宽度, &高度)) {
            释放缓冲(&数据);
            yyjson_doc_free(文档);
            return 工具错误(输出, "accessibility screenshot is not a PNG");
        }
        int 返回 = 保存截图数据(状态, 执行, 数据.数据, 数据.长度, 前缀,
                                宽度, 高度, 附加, 输出);
        释放缓冲(&数据);
        yyjson_doc_free(文档);
        return 返回;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行截屏命令(状态, 执行, &结果, 错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 结果码;
    }
    int 宽度 = 0;
    int 高度 = 0;
    bool 是PNG = 解析PNG尺寸((const unsigned char *)结果.标准输出.数据,
                             结果.标准输出.长度, &宽度, &高度);
    if (结果.退出码 != 0 || !是PNG) {
        int 返回 = 工具错误(输出, "screencap failed (exit %d): %s",
                            结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 返回;
    }
    int 返回 = 保存截图数据(状态, 执行, 结果.标准输出.数据,
                            结果.标准输出.长度, 前缀, 宽度, 高度, 附加,
                            输出);
    释放命令结果(&结果);
    yyjson_doc_free(文档);
    return 返回;
}

static int 设备界面工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "ui", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    const char *格式 = 取字符串参数(文档, "format", "text");
    char 包名副本[256];
    const char *包名值 = 取字符串参数(文档, "package", NULL);
    if (包名值) {
        复制字符串(包名副本, 包名值, sizeof(包名副本));
    } else {
        包名副本[0] = '\0';
    }
    const char *包名 = 包名副本[0] ? 包名副本 : NULL;
    bool 全部 = 取布尔参数(文档, "all", false);
    int64_t 最大节点 = 取整数参数(文档, "max_nodes", 300);
    int64_t 等待 = 取整数参数(文档, "wait_ms", 400);
    if (最大节点 <= 0) 最大节点 = 300;
    if (最大节点 > 设备界面节点上限) 最大节点 = 设备界面节点上限;
    if (等待 < 0) 等待 = 0;
    if (等待 > 10000) 等待 = 10000;
    if (!等待毫秒(等待, 执行)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "cancelled");
    }
    bool 要XML = strcmp(格式, "xml") == 0;
    char 助手失败[256] = "";
    bool 走无障碍 = 界面可走无障碍(状态, 执行);
    if (!走无障碍) {
        int 准备 = 准备后端(状态, 执行, 错误);
        if (准备 != AG_OK) {
            yyjson_doc_free(文档);
            return 准备;
        }
        if (是ADB界面后端(状态) && !要XML) {
            yyjson_mut_doc *助手文档 = yyjson_mut_doc_new(NULL);
            if (助手文档) {
                yyjson_mut_val *助手根 = yyjson_mut_obj(助手文档);
                yyjson_mut_doc_set_root(助手文档, 助手根);
                yyjson_mut_obj_add_bool(助手文档, 助手根, "all", 全部);
                yyjson_mut_obj_add_int(助手文档, 助手根, "max_nodes",
                                       最大节点);
                if (包名) {
                    yyjson_mut_obj_add_strcpy(助手文档, 助手根, "package",
                                              包名);
                }
                size_t 参数长 = 0;
                char *助手参数 = yyjson_mut_write(助手文档, 0, &参数长);
                yyjson_mut_doc_free(助手文档);
                if (助手参数) {
                    ag_buf 助手响应;
                    初始化缓冲(&助手响应);
                    ag_error 助手错误;
                    清空错误(&助手错误);
                    int 助手码 = 调用界面助手(状态, 执行, "dump",
                                             助手参数, &助手响应,
                                             &助手错误);
                    free(助手参数);
                    if (助手码 != AG_OK && 助手错误.消息[0]) {
                        复制字符串(助手失败, 助手错误.消息,
                                    sizeof(助手失败));
                    }
                    if (助手码 == AG_OK) {
                        yyjson_doc *助手结果文档 = yyjson_read(
                            助手响应.数据, 助手响应.长度, 0);
                        if (助手结果文档) {
                            yyjson_val *助手结果根 =
                                yyjson_doc_get_root(助手结果文档);
                            yyjson_val *ok值 =
                                yyjson_obj_get(助手结果根, "ok");
                            bool 助手成功 = yyjson_is_bool(ok值) &&
                                    yyjson_get_bool(ok值);
                            if (!助手成功) {
                                int 返回 = 转发界面助手结果(
                                    输出, &助手响应);
                                yyjson_doc_free(助手结果文档);
                                释放缓冲(&助手响应);
                                yyjson_doc_free(文档);
                                return 返回;
                            }
                            const char *助手文本 = JSON字符串(
                                助手结果根, "text", "");
                            char *副本 = 复制文本(助手文本);
                            yyjson_doc_free(助手结果文档);
                            释放缓冲(&助手响应);
                            if (!副本) {
                                yyjson_doc_free(文档);
                                return 工具错误(输出, "out of memory");
                            }
                            yyjson_doc_free(文档);
                            工具文本(输出, 副本);
                            return AG_OK;
                        }
                    }
                    释放缓冲(&助手响应);
                }
            }
        }
    }
    if (走无障碍) {
        yyjson_mut_doc *请求 = 新无障碍请求("ui");
        if (请求) {
            yyjson_mut_val *根 = yyjson_mut_doc_get_root(请求);
            yyjson_mut_obj_add_bool(请求, 根, "all", 全部);
            yyjson_mut_obj_add_int(请求, 根, "max_nodes", 最大节点);
            if (包名) yyjson_mut_obj_add_strcpy(请求, 根, "package", 包名);
        }
        yyjson_doc *响应 = NULL;
        int 结果码 = 无障碍执行(状态, 执行, 请求, &响应, 错误);
        if (结果码 != AG_OK) {
            const char *消息 = 错误 && 错误->消息[0]
                                   ? 错误->消息 : "ui dump failed";
            yyjson_doc_free(文档);
            return 工具错误(输出, "%s", 消息);
        }
        yyjson_val *根 = yyjson_doc_get_root(响应);
        const char *文本内容 = JSON字符串(根, "text", "");
        char *副本 = 复制文本(文本内容);
        yyjson_doc_free(响应);
        yyjson_doc_free(文档);
        if (!副本) {
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, 副本);
        return AG_OK;
    }
    界面树 树;
    char 焦点[512];
    ag_buf 原始XML;
    初始化缓冲(&原始XML);
    int 结果码 = 获取界面树(状态, 执行, &树, 焦点, sizeof(焦点),
                           要XML ? &原始XML : NULL, 错误);
    if (结果码 != AG_OK) {
        const char *消息 = 错误 && 错误->消息[0] ? 错误->消息 : "ui dump failed";
        释放缓冲(&原始XML);
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s", 消息);
    }
    ag_buf 文本;
    初始化缓冲(&文本);
    /* 屏幕尺寸用物理像素，不要用节点包围盒推导：键盘弹起/窗口切换会让
     * 后者在 1429/2382/2412 之间漂移。 */
    int 屏幕宽 = 0;
    int 屏幕高 = 0;
    ag_error 尺寸错误;
    清空错误(&尺寸错误);
    if (读取屏幕尺寸(状态, 执行, &屏幕宽, &屏幕高, &尺寸错误) != AG_OK ||
        屏幕宽 <= 0 || 屏幕高 <= 0) {
        屏幕宽 = 树.宽度 > 0 ? 树.宽度 : 1080;
        屏幕高 = 树.高度 > 0 ? 树.高度 : 2400;
    }
    int 窗左 = 0, 窗上 = 0, 窗右 = 0, 窗下 = 0;
    bool 有窗口 = false;
    for (size_t 索引 = 0; 索引 < 树.数量; 索引++) {
        const 界面节点 *节点 = &树.节点[索引];
        if (包名 && 节点->包名[0] && strcmp(节点->包名, 包名) != 0) {
            continue;
        }
        if (!有窗口) {
            窗左 = 节点->左;
            窗上 = 节点->上;
            窗右 = 节点->右;
            窗下 = 节点->下;
            有窗口 = true;
        } else {
            if (节点->左 < 窗左) 窗左 = 节点->左;
            if (节点->上 < 窗上) 窗上 = 节点->上;
            if (节点->右 > 窗右) 窗右 = 节点->右;
            if (节点->下 > 窗下) 窗下 = 节点->下;
        }
    }
    if (!有窗口) {
        窗左 = 0;
        窗上 = 0;
        窗右 = 屏幕宽;
        窗下 = 屏幕高;
    }
    缓冲追加格式(&文本,
                   "# ui backend=%s ui=uiautomator rotation=%d "
                   "screen=%dx%d window=%d,%d,%d,%d windows=1 nodes=%zu "
                   "focus=%s\n",
                   状态->实际后端, 树.旋转, 屏幕宽, 屏幕高,
                   窗左, 窗上, 窗右, 窗下, 树.数量,
                   焦点[0] ? 焦点 : "unknown");
    缓冲追加字符串(&文本,
                   "# note: adb/root mode is pure adb; this dump uses "
                   "uiautomator (top window only). Switch to the "
                   "accessibility backend for multi-window dumps, exact "
                   "package filtering, and ACTION_SET_TEXT.\n");
    if (助手失败[0]) {
        缓冲追加格式(&文本, "# helper: %s\n", 助手失败);
    }
    if (要XML) {
        缓冲追加字符串(&文本,
                       "# raw uiautomator XML; prefer the default compact "
                       "text format for reasoning\n");
        size_t 保留 = 原始XML.长度;
        bool 截断 = 保留 > 设备界面文本上限;
        if (截断) {
            保留 = 设备界面文本上限;
        }
        缓冲追加(&文本, 原始XML.数据, 保留);
        释放缓冲(&原始XML);
        if (截断) {
            缓冲追加字符串(&文本, "\n# XML truncated at 256 KiB\n");
        }
        释放界面树(&树);
        yyjson_doc_free(文档);
        工具文本(输出, 取出缓冲(&文本));
        return AG_OK;
    }
    释放缓冲(&原始XML);
    缓冲追加字符串(&文本,
                   "# format: [index] class text=\"...\" id=\"...\" "
                   "bounds=left,top,right,bottom flags; tap the center of "
                   "bounds or use device_tap_text\n");
    size_t 输出数量 = 0;
    size_t 包匹配数量 = 0;
    const char *上一个包名 = NULL;
    for (size_t 索引 = 0; 索引 < 树.数量; 索引++) {
        const 界面节点 *节点 = &树.节点[索引];
        if (包名 && 节点->包名[0] && strcmp(节点->包名, 包名) != 0) {
            continue;
        }
        包匹配数量++;
        if (!全部 && !节点有趣(节点)) {
            continue;
        }
        if ((int64_t)输出数量 >= 最大节点 ||
            文本.长度 >= 设备界面文本上限) {
            树.截断 = true;
            break;
        }
        输出界面节点(&文本, 索引, 节点, &上一个包名);
        输出数量++;
    }
    if (包名 && 包匹配数量 == 0) {
        ag_buf 可用;
        初始化缓冲(&可用);
        const char *上一个 = NULL;
        for (size_t 索引 = 0; 索引 < 树.数量 && 可用.长度 < 512; 索引++) {
            const char *候选 = 树.节点[索引].包名;
            if (!候选[0] || (上一个 && strcmp(上一个, 候选) == 0)) {
                continue;
            }
            if (可用.长度) 缓冲追加字符串(&可用, ", ");
            缓冲追加字符串(&可用, 候选);
            上一个 = 候选;
        }
        释放界面树(&树);
        释放缓冲(&文本);
        yyjson_doc_free(文档);
        int 返回 = 工具错误(
            输出,
            "no nodes for package '%s' in the adb dump (top window only); "
            "available: %s. Enable accessibility for multi-window filtering.",
            包名, 可用.长度 ? 可用.数据 : "(unknown)");
        释放缓冲(&可用);
        return 返回;
    }
    if (树.截断 ||
        (树.数量 > 输出数量 && (int64_t)输出数量 >= 最大节点)) {
        缓冲追加格式(&文本, "# truncated: showing %zu of %zu nodes "
                             "(raise max_nodes or set all=true)\n",
                      输出数量, 树.数量);
    }
    if (文本.长度 >= 设备界面文本上限) {
        缓冲追加字符串(&文本, "# output truncated at 256 KiB\n");
    }
    释放界面树(&树);
    yyjson_doc_free(文档);
    工具文本(输出, 取出缓冲(&文本));
    return AG_OK;
}

/* ColorOS/realme UI 的迷你窗被拖拽或系统手势收起后，frame 会缩成屏幕
 * 边缘的小矩形。ADB 后端收不到 App 内回调，只能在坐标手势结束后主动
 * 读一次 frame；只有窗口在两个方向上都明显小于屏幕时才点击展开，
 * 避免把分屏或普通自由窗口误判成迷你窗。 */
static bool 支持小窗恢复(设备状态 *状态, const ag_tool_exec *执行)
{
    if (状态->浮窗支持状态 != 0) {
        return 状态->浮窗支持状态 > 0;
    }
    ag_error 错误;
    清空错误(&错误);
    命令结果 结果;
    初始化命令结果(&结果);
    int 码 = 执行设备命令(状态, "getprop ro.build.version.oplusrom", 5000,
                          4096, 执行, &结果, &错误);
    bool 查询成功 = 码 == AG_OK && 结果.退出码 == 0 &&
                    结果.标准输出.数据 != NULL;
    bool 支持 = 查询成功 && 结果.标准输出.数据[0] != '\0' &&
                结果.标准输出.数据[0] != '\n';
    释放命令结果(&结果);
    if (!查询成功) {
        /* 临时失败不写缓存，下次手势再探测。 */
        状态->浮窗支持状态 = 0;
        return false;
    }
    状态->浮窗支持状态 = 支持 ? 1 : -1;
    return 支持;
}

static bool 尝试恢复代理浮窗(设备状态 *状态, const ag_tool_exec *执行)
{
    if (!状态 || !是ADB界面后端(状态) || !支持小窗恢复(状态, 执行)) {
        return false;
    }
    int 左 = 0, 上 = 0, 右 = 0, 下 = 0;
    if (!读取代理窗口矩形(状态, 执行, &左, &上, &右, &下)) {
        return false;
    }
    int 屏幕宽 = 0, 屏幕高 = 0;
    ag_error 尺寸错误;
    清空错误(&尺寸错误);
    if (读取屏幕尺寸(状态, 执行, &屏幕宽, &屏幕高, &尺寸错误) != AG_OK ||
        屏幕宽 <= 0 || 屏幕高 <= 0) {
        return false;
    }
    int 窗宽 = 右 - 左;
    int 窗高 = 下 - 上;
    if (窗宽 <= 0 || 窗高 <= 0) {
        return false;
    }
    bool 迷你 = 窗宽 < 屏幕宽 * 85 / 100 &&
                窗高 < 屏幕高 * 65 / 100;
    if (!迷你) {
        return false;
    }
    int x = 0, y = 0;
    if (右 <= 0) {
        x = 2;
        y = 上 + 窗高 / 4;
    } else if (左 >= 屏幕宽) {
        x = 屏幕宽 - 2;
        y = 上 + 窗高 / 4;
    } else {
        x = 左 + 窗宽 / 8;
        y = 上 + 窗高 / 10;
    }
    if (x < 0) x = 0;
    if (x >= 屏幕宽) x = 屏幕宽 - 1;
    if (y < 0) y = 0;
    if (y >= 屏幕高) y = 屏幕高 - 1;
    char 命令[64];
    snprintf(命令, sizeof(命令), "input tap %d %d", x, y);
    ag_error 点击错误;
    清空错误(&点击错误);
    命令结果 点击结果;
    初始化命令结果(&点击结果);
    int 点击码 = 执行设备命令(状态, 命令, 5000, 16 * 1024, 执行,
                               &点击结果, &点击错误);
    bool 成功 = 点击码 == AG_OK && 点击结果.退出码 == 0;
    释放命令结果(&点击结果);
    if (成功) {
        /* 给系统展开动画留出时间，避免下一次读 frame 仍是迷你态。 */
        (void)等待毫秒(180, 执行);
    }
    return 成功;
}

static int 设备点击工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "tap", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    int64_t x = 取整数参数(文档, "x", -1);
    int64_t y = 取整数参数(文档, "y", -1);
    int64_t 等待 = 取整数参数(文档, "wait_ms", 0);
    if (x < 0 || y < 0 || x > 20000 || y > 20000) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "device_tap requires x and y in 0..20000");
    }
    if (等待 < 0) 等待 = 0;
    if (等待 > 5000) 等待 = 5000;
    bool 走无障碍 = 界面可走无障碍(状态, 执行);
    if (!走无障碍) {
        int 准备 = 准备后端(状态, 执行, 错误);
        if (准备 != AG_OK) {
            yyjson_doc_free(文档);
            return 准备;
        }
    }
    if (走无障碍) {
        yyjson_mut_doc *请求 = 新无障碍请求("tap");
        if (请求) {
            yyjson_mut_val *根 = yyjson_mut_doc_get_root(请求);
            yyjson_mut_obj_add_int(请求, 根, "x", x);
            yyjson_mut_obj_add_int(请求, 根, "y", y);
        }
        yyjson_doc_free(文档);
        return 无障碍动作(状态, 执行, 请求, 等待, 输出, 错误);
    }
    char 命令[128];
    snprintf(命令, sizeof(命令), "input tap %lld %lld",
             (long long)x, (long long)y);
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, 命令, 15000, 64 * 1024, 执行, &结果,
                              错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 结果码;
    }
    if (结果.退出码 != 0) {
        int 返回 = 工具错误(输出, "tap failed (exit %d): %s",
                            结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 返回;
    }
    if (!等待毫秒(等待, 执行)) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "cancelled after tap");
    }
    yyjson_mut_doc *回包 = 新界面结果文档(状态);
    if (!回包) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "action", "tap");
    yyjson_mut_obj_add_int(回包, 根, "x", x);
    yyjson_mut_obj_add_int(回包, 根, "y", y);
    释放命令结果(&结果);
    yyjson_doc_free(文档);
    return 返回JSON(输出, 回包);
}

static int 设备长按工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "long_press", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    int64_t x = 取整数参数(文档, "x", -1);
    int64_t y = 取整数参数(文档, "y", -1);
    int64_t 时长 = 取整数参数(文档, "duration_ms", 800);
    int64_t 等待 = 取整数参数(文档, "wait_ms", 0);
    if (x < 0 || y < 0 || x > 20000 || y > 20000) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "device_long_press requires x and y in 0..20000");
    }
    if (时长 < 300) 时长 = 300;
    if (时长 > 10000) 时长 = 10000;
    if (等待 < 0) 等待 = 0;
    if (等待 > 5000) 等待 = 5000;
    bool 走无障碍 = 界面可走无障碍(状态, 执行);
    if (!走无障碍) {
        int 准备 = 准备后端(状态, 执行, 错误);
        if (准备 != AG_OK) {
            yyjson_doc_free(文档);
            return 准备;
        }
    }
    if (走无障碍) {
        yyjson_mut_doc *请求 = 新无障碍请求("long_press");
        if (请求) {
            yyjson_mut_val *根 = yyjson_mut_doc_get_root(请求);
            yyjson_mut_obj_add_int(请求, 根, "x", x);
            yyjson_mut_obj_add_int(请求, 根, "y", y);
            yyjson_mut_obj_add_int(请求, 根, "duration_ms", 时长);
        }
        yyjson_doc_free(文档);
        return 无障碍动作(状态, 执行, 请求, 等待, 输出, 错误);
    }
    char 命令[160];
    snprintf(命令, sizeof(命令), "input swipe %lld %lld %lld %lld %lld",
             (long long)x, (long long)y, (long long)x, (long long)y,
             (long long)时长);
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, 命令, 20000, 64 * 1024, 执行, &结果,
                              错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 结果码;
    }
    if (结果.退出码 != 0) {
        int 返回 = 工具错误(输出, "long press failed (exit %d): %s",
                            结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 返回;
    }
    if (!等待毫秒(等待, 执行)) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "cancelled after long press");
    }
    bool 浮窗已恢复 = 尝试恢复代理浮窗(状态, 执行);
    yyjson_mut_doc *回包 = 新界面结果文档(状态);
    if (!回包) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "action", "long_press");
    yyjson_mut_obj_add_int(回包, 根, "x", x);
    yyjson_mut_obj_add_int(回包, 根, "y", y);
    yyjson_mut_obj_add_int(回包, 根, "duration_ms", 时长);
    if (浮窗已恢复) {
        yyjson_mut_obj_add_bool(回包, 根, "float_restored", true);
    }
    释放命令结果(&结果);
    yyjson_doc_free(文档);
    return 返回JSON(输出, 回包);
}

typedef struct 滑动点 {
    int64_t x;
    int64_t y;
} 滑动点;

static bool 读取滑动点(yyjson_val *项, 滑动点 *点)
{
    if (!项 || !点) {
        return false;
    }
    bool 有X = false;
    bool 有Y = false;
    int64_t x = 0;
    int64_t y = 0;
    if (yyjson_is_arr(项) && yyjson_arr_size(项) >= 2) {
        yyjson_val *x值 = yyjson_arr_get(项, 0);
        yyjson_val *y值 = yyjson_arr_get(项, 1);
        有X = yyjson_is_int(x值);
        有Y = yyjson_is_int(y值);
        if (有X) x = yyjson_get_sint(x值);
        if (有Y) y = yyjson_get_sint(y值);
    } else if (yyjson_is_obj(项)) {
        yyjson_val *x值 = yyjson_obj_get(项, "x");
        yyjson_val *y值 = yyjson_obj_get(项, "y");
        有X = yyjson_is_int(x值);
        有Y = yyjson_is_int(y值);
        if (有X) x = yyjson_get_sint(x值);
        if (有Y) y = yyjson_get_sint(y值);
    }
    if (!有X || !有Y || x < 0 || y < 0 || x > 20000 || y > 20000) {
        return false;
    }
    点->x = x;
    点->y = y;
    return true;
}

static int 设备滑动工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "swipe", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    yyjson_val *参数根 = yyjson_doc_get_root(文档);
    yyjson_val *点数组 = yyjson_obj_get(参数根, "points");
    bool 多点 = yyjson_is_arr(点数组);
    bool 显式点 = 点数组 != NULL;
    滑动点 点[16];
    size_t 点数 = 0;
    if (多点) {
        size_t 数量 = yyjson_arr_size(点数组);
        if (数量 < 2 || 数量 > 16) {
            yyjson_doc_free(文档);
            return 工具错误(输出, "points must contain 2..16 points");
        }
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            if (!读取滑动点(yyjson_arr_get(点数组, 索引), &点[点数])) {
                yyjson_doc_free(文档);
                return 工具错误(输出,
                                "points[%zu] must be [x,y] or {x,y} with "
                                "coordinates in 0..20000", 索引);
            }
            点数++;
        }
    } else {
        if (显式点) {
            yyjson_doc_free(文档);
            return 工具错误(输出, "points must be an array of coordinates");
        }
        int64_t x1 = 取整数参数(文档, "x1", -1);
        int64_t y1 = 取整数参数(文档, "y1", -1);
        int64_t x2 = 取整数参数(文档, "x2", -1);
        int64_t y2 = 取整数参数(文档, "y2", -1);
        if (x1 < 0 || y1 < 0 || x2 < 0 || y2 < 0 ||
            x1 > 20000 || y1 > 20000 || x2 > 20000 || y2 > 20000) {
            yyjson_doc_free(文档);
            return 工具错误(输出,
                            "device_swipe requires points or x1,y1,x2,y2 "
                            "in 0..20000");
        }
        点[0].x = x1;
        点[0].y = y1;
        点[1].x = x2;
        点[1].y = y2;
        点数 = 2;
    }
    int64_t 时长 = 取整数参数(文档, "duration_ms", 300);
    int64_t 停留 = 取整数参数(文档, "hold_ms", 0);
    int64_t 等待 = 取整数参数(文档, "wait_ms", 0);
    if (时长 < 50) 时长 = 50;
    if (时长 > 5000) 时长 = 5000;
    if (停留 < 0) 停留 = 0;
    if (停留 > 5000) 停留 = 5000;
    if (等待 < 0) 等待 = 0;
    if (等待 > 5000) 等待 = 5000;
    bool 走无障碍 = 界面可走无障碍(状态, 执行);
    if (!走无障碍) {
        int 准备 = 准备后端(状态, 执行, 错误);
        if (准备 != AG_OK) {
            yyjson_doc_free(文档);
            return 准备;
        }
    }
    if (走无障碍) {
        yyjson_mut_doc *请求 = 新无障碍请求("swipe");
        if (请求) {
            yyjson_mut_val *根 = yyjson_mut_doc_get_root(请求);
            if (多点) {
                yyjson_mut_val *数组 = yyjson_mut_arr(请求);
                for (size_t 索引 = 0; 索引 < 点数; 索引++) {
                    yyjson_mut_val *坐标 = yyjson_mut_arr(请求);
                    yyjson_mut_arr_add_int(请求, 坐标, 点[索引].x);
                    yyjson_mut_arr_add_int(请求, 坐标, 点[索引].y);
                    yyjson_mut_arr_add_val(数组, 坐标);
                }
                yyjson_mut_obj_add_val(请求, 根, "points", 数组);
            }
            yyjson_mut_obj_add_int(请求, 根, "x1", 点[0].x);
            yyjson_mut_obj_add_int(请求, 根, "y1", 点[0].y);
            yyjson_mut_obj_add_int(请求, 根, "x2", 点[点数 - 1].x);
            yyjson_mut_obj_add_int(请求, 根, "y2", 点[点数 - 1].y);
            yyjson_mut_obj_add_int(请求, 根, "duration_ms", 时长);
            yyjson_mut_obj_add_int(请求, 根, "hold_ms", 停留);
        }
        yyjson_doc_free(文档);
        return 无障碍动作(状态, 执行, 请求, 等待, 输出, 错误);
    }
    if (点数 > 2 || 停留 > 0) {
        if (是ADB界面后端(状态)) {
            ag_buf 助手响应;
            初始化缓冲(&助手响应);
            ag_error 助手错误;
            清空错误(&助手错误);
            int 助手码 = 调用界面助手(状态, 执行, "swipe",
                                     参数JSON ? 参数JSON : "{}",
                                     &助手响应, &助手错误);
            if (助手码 == AG_OK) {
                (void)尝试恢复代理浮窗(状态, 执行);
                int 返回 = 转发界面助手结果(输出, &助手响应);
                释放缓冲(&助手响应);
                yyjson_doc_free(文档);
                return 返回;
            }
            释放缓冲(&助手响应);
        }
        yyjson_doc_free(文档);
        return 工具错误(
            输出,
            "multi-point swipe and hold_ms require the accessibility or "
            "uiautomator helper backend; adb input swipe only supports a "
            "straight two-point swipe");
    }
    if (点[0].x == 点[1].x && 点[0].y == 点[1].y) {
        yyjson_doc_free(文档);
        return 工具错误(输出,
                        "swipe path has zero length; use device_long_press");
    }
    char 命令[192];
    snprintf(命令, sizeof(命令),
             "input swipe %lld %lld %lld %lld %lld",
             (long long)点[0].x, (long long)点[0].y,
             (long long)点[1].x, (long long)点[1].y,
             (long long)时长);
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, 命令, 20000, 64 * 1024, 执行, &结果,
                              错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 结果码;
    }
    if (结果.退出码 != 0) {
        int 返回 = 工具错误(输出, "swipe failed (exit %d): %s",
                            结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 返回;
    }
    if (!等待毫秒(等待, 执行)) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "cancelled after swipe");
    }
    bool 浮窗已恢复 = 尝试恢复代理浮窗(状态, 执行);
    yyjson_mut_doc *回包 = 新界面结果文档(状态);
    if (!回包) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "action", "swipe");
    yyjson_mut_obj_add_str(回包, 根, "method", "input swipe");
    yyjson_mut_obj_add_int(回包, 根, "x1", 点[0].x);
    yyjson_mut_obj_add_int(回包, 根, "y1", 点[0].y);
    yyjson_mut_obj_add_int(回包, 根, "x2", 点[1].x);
    yyjson_mut_obj_add_int(回包, 根, "y2", 点[1].y);
    yyjson_mut_obj_add_int(回包, 根, "segments", 1);
    yyjson_mut_obj_add_int(回包, 根, "duration_ms", 时长);
    yyjson_mut_obj_add_int(回包, 根, "hold_ms", 0);
    if (浮窗已恢复) {
        yyjson_mut_obj_add_bool(回包, 根, "float_restored", true);
    }
    释放命令结果(&结果);
    yyjson_doc_free(文档);
    return 返回JSON(输出, 回包);
}

static int 设备滚动工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "scroll", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    const char *方向 = 取字符串参数(文档, "direction", "up");
    const char *包名 = 取字符串参数(文档, "package", NULL);
    int64_t 比例 = 取整数参数(文档, "percent", 45);
    int64_t 时长 = 取整数参数(文档, "duration_ms", 350);
    int64_t 等待 = 取整数参数(文档, "wait_ms", 0);
    if (比例 < 10) 比例 = 10;
    if (比例 > 90) 比例 = 90;
    if (时长 < 50) 时长 = 50;
    if (时长 > 5000) 时长 = 5000;
    if (等待 < 0) 等待 = 0;
    if (等待 > 5000) 等待 = 5000;
    bool 走无障碍 = 界面可走无障碍(状态, 执行);
    if (!走无障碍) {
        int 准备状态 = 准备后端(状态, 执行, 错误);
        if (准备状态 != AG_OK) {
            yyjson_doc_free(文档);
            return 准备状态;
        }
        /* ADB 后端优先走 UiAutomation 的 ACTION_SCROLL，避免大滑动手势
         * 在列表顶部触发下拉刷新；助手失败再退回 input swipe。 */
        if (是ADB界面后端(状态)) {
            ag_buf 助手响应;
            初始化缓冲(&助手响应);
            ag_error 助手错误;
            清空错误(&助手错误);
            int 助手码 = 调用界面助手(状态, 执行, "scroll",
                                     参数JSON ? 参数JSON : "{}",
                                     &助手响应, &助手错误);
            if (助手码 == AG_OK) {
                int 返回 = 转发界面助手结果(输出, &助手响应);
                释放缓冲(&助手响应);
                yyjson_doc_free(文档);
                return 返回;
            }
            释放缓冲(&助手响应);
        }
    }
    if (走无障碍) {
        yyjson_mut_doc *请求 = 新无障碍请求("scroll");
        if (请求) {
            yyjson_mut_val *根 = yyjson_mut_doc_get_root(请求);
            yyjson_mut_obj_add_strcpy(请求, 根, "direction", 方向);
            if (包名) yyjson_mut_obj_add_strcpy(请求, 根, "package", 包名);
            yyjson_mut_obj_add_int(请求, 根, "percent", 比例);
            yyjson_mut_obj_add_int(请求, 根, "duration_ms", 时长);
        }
        yyjson_doc_free(文档);
        return 无障碍动作(状态, 执行, 请求, 等待, 输出, 错误);
    }
    int 屏宽 = 0;
    int 屏高 = 0;
    int 结果码 = 读取屏幕尺寸(状态, 执行, &屏宽, &屏高, 错误);
    if (结果码 != AG_OK) {
        yyjson_doc_free(文档);
        return 结果码;
    }
    /* 浮窗滚动必须在浮窗自己的矩形里计算；用整块屏幕会把起点放到
     * 浮窗外面（例如 y=1809）。 */
    int 左 = 0, 上 = 0, 右 = 屏宽, 下 = 屏高;
    {
        界面树 树;
        char 焦点[512];
        ag_error 树错误;
        清空错误(&树错误);
        if (获取界面树(状态, 执行, &树, 焦点, sizeof(焦点), NULL,
                       &树错误) == AG_OK) {
            bool 有 = false;
            for (size_t 索引 = 0; 索引 < 树.数量; 索引++) {
                const 界面节点 *节点 = &树.节点[索引];
                if (包名 && 节点->包名[0] &&
                    strcmp(节点->包名, 包名) != 0) {
                    continue;
                }
                if (!有) {
                    左 = 节点->左;
                    上 = 节点->上;
                    右 = 节点->右;
                    下 = 节点->下;
                    有 = true;
                } else {
                    if (节点->左 < 左) 左 = 节点->左;
                    if (节点->上 < 上) 上 = 节点->上;
                    if (节点->右 > 右) 右 = 节点->右;
                    if (节点->下 > 下) 下 = 节点->下;
                }
            }
            释放界面树(&树);
            if (!有) {
                左 = 0;
                上 = 0;
                右 = 屏宽;
                下 = 屏高;
            }
        }
    }
    if (左 < 0) 左 = 0;
    if (上 < 0) 上 = 0;
    if (右 > 屏宽) 右 = 屏宽;
    if (下 > 屏高) 下 = 屏高;
    if (右 <= 左 || 下 <= 上) {
        左 = 0;
        上 = 0;
        右 = 屏宽;
        下 = 屏高;
    }
    int 宽度 = 右 - 左;
    int 高度 = 下 - 上;
    int64_t x1 = 宽度 / 2;
    int64_t y1 = 高度 / 2;
    int64_t x2 = x1;
    int64_t y2 = y1;
    int64_t 位移 = (int64_t)((方向[0] == 'l' || 方向[0] == 'r')
                                  ? 宽度 * 比例 / 100
                                  : 高度 * 比例 / 100);
    if (strcmp(方向, "up") == 0) {
        y1 = 高度 * 3 / 4;
        y2 = y1 - 位移;
    } else if (strcmp(方向, "down") == 0) {
        y1 = 高度 / 4;
        y2 = y1 + 位移;
    } else if (strcmp(方向, "left") == 0) {
        x1 = 宽度 * 3 / 4;
        x2 = x1 - 位移;
    } else if (strcmp(方向, "right") == 0) {
        x1 = 宽度 / 4;
        x2 = x1 + 位移;
    } else {
        yyjson_doc_free(文档);
        return 工具错误(输出, "direction must be up, down, left, or right");
    }
    x1 += 左;
    x2 += 左;
    y1 += 上;
    y2 += 上;
    if (x2 < 左 + 1) x2 = 左 + 1;
    if (y2 < 上 + 1) y2 = 上 + 1;
    if (x2 > 右 - 1) x2 = 右 - 1;
    if (y2 > 下 - 1) y2 = 下 - 1;
    char 命令[192];
    snprintf(命令, sizeof(命令),
             "input swipe %lld %lld %lld %lld %lld",
             (long long)x1, (long long)y1, (long long)x2, (long long)y2,
             (long long)时长);
    命令结果 结果;
    初始化命令结果(&结果);
    结果码 = 执行设备命令(状态, 命令, 20000, 64 * 1024, 执行, &结果,
                          错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 结果码;
    }
    if (结果.退出码 != 0) {
        int 返回 = 工具错误(输出, "scroll failed (exit %d): %s",
                            结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 返回;
    }
    if (!等待毫秒(等待, 执行)) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "cancelled after scroll");
    }
    bool 浮窗已恢复 = 尝试恢复代理浮窗(状态, 执行);
    yyjson_mut_doc *回包 = 新界面结果文档(状态);
    if (!回包) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "action", "scroll");
    yyjson_mut_obj_add_str(回包, 根, "method", "gesture");
    yyjson_mut_obj_add_strcpy(回包, 根, "direction", 方向);
    yyjson_mut_obj_add_int(回包, 根, "percent", 比例);
    if (strcmp(方向, "down") == 0) {
        /* 浏览器/列表在顶部时，向下的手势可能触发下拉刷新。 */
        yyjson_mut_obj_add_bool(回包, 根, "pull_to_refresh_risk", true);
    }
    yyjson_mut_obj_add_int(回包, 根, "x1", x1);
    yyjson_mut_obj_add_int(回包, 根, "y1", y1);
    yyjson_mut_obj_add_int(回包, 根, "x2", x2);
    yyjson_mut_obj_add_int(回包, 根, "y2", y2);
    if (浮窗已恢复) {
        yyjson_mut_obj_add_bool(回包, 根, "float_restored", true);
    }
    释放命令结果(&结果);
    yyjson_doc_free(文档);
    return 返回JSON(输出, 回包);
}

static bool 需要Unicode(const char *文本)
{
    for (const unsigned char *游标 = (const unsigned char *)文本; *游标;
         游标++) {
        if (*游标 >= 0x80) {
            return true;
        }
    }
    return false;
}

static bool ADB键盘可用(设备状态 *状态, const ag_tool_exec *执行)
{
    if (状态->ADB键盘状态 != 0) {
        return 状态->ADB键盘状态 > 0;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 执行设备命令(状态, "pm list packages com.android.adbkeyboard",
                              15000, 64 * 1024, 执行, &结果, &错误);
    bool 可用 = 结果码 == AG_OK && 结果.退出码 == 0 &&
                包含字符串(结果.标准输出.数据, "com.android.adbkeyboard");
    状态->ADB键盘状态 = 可用 ? 1 : -1;
    释放命令结果(&结果);
    return 可用;
}

static bool 追加引用文本(ag_buf *缓冲, const char *文本, bool 空格转义)
{
    if (!缓冲追加字符(缓冲, '\'')) {
        return false;
    }
    for (const char *游标 = 文本; *游标; 游标++) {
        if (*游标 == '\'') {
            if (!缓冲追加字符串(缓冲, "'\\''")) {
                return false;
            }
        } else if (空格转义 && *游标 == ' ') {
            if (!缓冲追加字符串(缓冲, "%s")) {
                return false;
            }
        } else if (!缓冲追加字符(缓冲, *游标)) {
            return false;
        }
    }
    return 缓冲追加字符(缓冲, '\'');
}

/* 中文输入法会把 adb input text 注入的字母转换成拼音候选，工具却会
 * 报告成功。检测已知的 CJK 输入法，优先改用 ADBKeyboard 广播或让调用方
 * 走无障碍 ACTION_SET_TEXT，避免“成功但内容全错”。 */
static bool 输入法可能转换ASCII(设备状态 *状态, const ag_tool_exec *执行)
{
    if (!状态) {
        return false;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 执行设备命令(
        状态, "settings get secure default_input_method", 8000,
        8 * 1024, 执行, &结果, &错误);
    bool 转换 = false;
    if (结果码 == AG_OK && 结果.退出码 == 0 &&
        结果.标准输出.数据) {
        static const char *const 输入法名单[] = {
            "pinyin", "sogou", "baidu", "iflytek", "iqqi",
            "miui.inputmethod", "baiduime", "sohu.inputmethod",
        };
        for (size_t 索引 = 0;
             索引 < sizeof(输入法名单) / sizeof(输入法名单[0]); 索引++) {
            if (包含忽略大小写(结果.标准输出.数据,
                              输入法名单[索引])) {
                转换 = true;
                break;
            }
        }
    }
    释放命令结果(&结果);
    return 转换;
}

static int 键入文本行(设备状态 *状态, const ag_tool_exec *执行,
                      const char *行, ag_error *错误)
{
    ag_buf 命令;
    初始化缓冲(&命令);
    bool 成功 = false;
    bool 需要Unicode文本 = 需要Unicode(行);
    if (!需要Unicode文本 &&
        !输入法可能转换ASCII(状态, 执行)) {
        成功 = 缓冲追加字符串(&命令, "input text ") &&
               追加引用文本(&命令, 行, true);
    } else {
        if (!ADB键盘可用(状态, 执行)) {
            释放缓冲(&命令);
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "current IME would rewrite injected text (or text is "
                    "non-ASCII); install ADBKeyboard (com.android.adbkeyboard) "
                    "and select it; the embedded UiAutomation helper (the "
                    "preferred non-ASCII path) is unavailable");
            return AG_ERR_UNSUPPORTED;
        }
        成功 = 缓冲追加字符串(&命令,
                              "am broadcast -a ADB_INPUT_TEXT --es msg ") &&
               追加引用文本(&命令, 行, false);
    }
    if (!成功) {
        释放缓冲(&命令);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, 命令.数据, 20000, 64 * 1024, 执行,
                              &结果, 错误);
    释放缓冲(&命令);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        return 结果码;
    }
    if (结果.退出码 != 0) {
        设置错误(错误, AG_ERR_IO, "input text failed (exit %d): %.300s",
                结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        return AG_ERR_IO;
    }
    释放命令结果(&结果);
    return AG_OK;
}

/* ADB 模式没有 ACTION_SET_TEXT；用 Ctrl+A + DEL 清空当前输入框。
 * Android 11+ 的 input 才有 keycombination，失败时明确报错而不是假装成功。 */
static int ADB清空输入框(设备状态 *状态, const ag_tool_exec *执行,
                       ag_error *错误)
{
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(
        状态, "input keycombination 113 29 && input keyevent 67",
        20000, 64 * 1024, 执行, &结果, 错误);
    if (结果码 == AG_OK && 结果.退出码 != 0) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "adb cannot clear the field (input keycombination requires "
                "Android 11+ and may be blocked by the IME); use the "
                "accessibility backend or clear it manually");
        结果码 = AG_ERR_UNSUPPORTED;
    }
    释放命令结果(&结果);
    return 结果码;
}

static bool 读取聚焦编辑节点(设备状态 *状态, const ag_tool_exec *执行,
                            界面节点 *输出)
{
    if (!输出) {
        return false;
    }
    界面树 树;
    char 焦点[512];
    ag_error 树错误;
    清空错误(&树错误);
    if (获取界面树(状态, 执行, &树, 焦点, sizeof(焦点), NULL,
                   &树错误) != AG_OK) {
        return false;
    }
    int 选中 = -1;
    for (size_t 索引 = 0; 索引 < 树.数量; 索引++) {
        if (树.节点[索引].可编辑 && 树.节点[索引].已聚焦) {
            选中 = (int)索引;
            break;
        }
    }
    if (选中 >= 0) {
        *输出 = 树.节点[选中];
    }
    释放界面树(&树);
    return 选中 >= 0;
}

#define 设备IME组件 "dev.androidagent/.AgentImeService"

static void 去除尾部空白(char *文本)
{
    size_t 长度 = 文本 ? strlen(文本) : 0;
    while (长度 > 0 &&
           (文本[长度 - 1] == '\n' || 文本[长度 - 1] == '\r' ||
            文本[长度 - 1] == ' ' || 文本[长度 - 1] == '\t')) {
        文本[--长度] = '\0';
    }
}

/* Android 的 /system/bin/ime 只是 `cmd input_method ime` 的 shell 包装。
 * 个别 ROM 可能精简掉包装脚本；找不到 ime 时直接用 cmd 走同一个
 * InputMethodManagerService 命令，扩大 IME 桥的适用范围。 */
static int 执行IME命令(设备状态 *状态, const ag_tool_exec *执行,
                      const char *命令, int64_t 超时, ag_error *错误,
                      命令结果 *结果)
{
    if (!命令 || strncmp(命令, "ime ", 4) != 0 || !结果) {
        设置错误(错误, AG_ERR_INVALID, "invalid ime command");
        return AG_ERR_INVALID;
    }
    初始化命令结果(结果);
    int 结果码 = 执行设备命令(状态, 命令, 超时, 256 * 1024, 执行,
                              结果, 错误);
    bool 命令缺失 = 结果码 == AG_OK && 结果->退出码 != 0 &&
                    (结果->退出码 == 126 || 结果->退出码 == 127 ||
                     包含字符串(结果->标准错误.数据, "not found") ||
                     包含字符串(结果->标准输出.数据, "not found"));
    if (!命令缺失) {
        return 结果码;
    }
    释放命令结果(结果);
    ag_buf 备用;
    初始化缓冲(&备用);
    bool 组装 = 缓冲追加格式(&备用, "cmd input_method ime %s", 命令 + 4);
    if (!组装) {
        释放缓冲(&备用);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    清空错误(错误);
    初始化命令结果(结果);
    结果码 = 执行设备命令(状态, 备用.数据, 超时, 256 * 1024, 执行,
                          结果, 错误);
    释放缓冲(&备用);
    return 结果码;
}

static bool 设备IME可用(设备状态 *状态, const ag_tool_exec *执行)
{
    if (!状态) {
        return false;
    }
    if (状态->IME状态 != 0) {
        return 状态->IME状态 > 0;
    }
    命令结果 结果;
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 执行IME命令(状态, 执行, "ime list -a", 20000,
                              &错误, &结果);
    bool 可用 = 结果码 == AG_OK && 结果.退出码 == 0 &&
                结果.标准输出.数据 &&
                (包含字符串(结果.标准输出.数据, 设备IME组件) ||
                 包含字符串(结果.标准输出.数据,
                            "dev.androidagent/dev.androidagent."
                            "AgentImeService"));
    状态->IME状态 = 可用 ? 1 : -1;
    释放命令结果(&结果);
    return 可用;
}

static bool 恢复设备IME(设备状态 *状态, const ag_tool_exec *执行,
                       const char *原输入法)
{
    if (!原输入法 || !*原输入法 ||
        strcmp(原输入法, "null") == 0 ||
        strcmp(原输入法, 设备IME组件) == 0) {
        return true;
    }
    ag_buf 命令;
    初始化缓冲(&命令);
    bool 组装 = 缓冲追加字符串(&命令, "ime set ") &&
                追加引用文本(&命令, 原输入法, false);
    if (!组装) {
        释放缓冲(&命令);
        return false;
    }
    命令结果 结果;
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 执行IME命令(状态, 执行, 命令.数据, 12000,
                              &错误, &结果);
    释放缓冲(&命令);
    bool 成功 = 结果码 == AG_OK && 结果.退出码 == 0;
    释放命令结果(&结果);
    return 成功;
}

/* 自写 IME 的 ADB 注入路径：ime enable/set + shell 广播，IME 用
 * InputConnection.commitText 提交任意 Unicode。不依赖无障碍，也不依赖
 * uiautomator 测试框架。 */
static int 设备IME输入(设备状态 *状态, const ag_tool_exec *执行,
                       const char *文本, bool 提交, bool 替换, bool 清空,
                       int64_t x, int64_t y, ag_buf *响应, ag_error *错误)
{
    if (!响应) {
        设置错误(错误, AG_ERR_INVALID, "missing response buffer");
        return AG_ERR_INVALID;
    }
    if (!设备IME可用(状态, 执行)) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "AndroidAgent IME bridge is not installed or not listed by "
                "'ime list -a'");
        return AG_ERR_UNSUPPORTED;
    }
    if (清空) {
        文本 = "";
    }
    char 原输入法[512] = {0};
    char 清空前文本[256] = {0};
    bool 清空前已读 = false;
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 本地错误;
    清空错误(&本地错误);
    int 结果码 = 执行设备命令(
        状态, "settings get secure default_input_method", 8000, 8192,
        执行, &结果, &本地错误);
    if (结果码 == AG_OK && 结果.退出码 == 0 && 结果.标准输出.数据) {
        复制字符串(原输入法, 结果.标准输出.数据, sizeof(原输入法));
        去除尾部空白(原输入法);
        if (strcmp(原输入法, "null") == 0) {
            原输入法[0] = '\0';
        }
    }
    释放命令结果(&结果);

    char 失败原因[512] = {0};
    bool 已设置IME = false;
    int 返回码 = AG_OK;

    ag_buf 命令;
    初始化缓冲(&命令);
    bool 组装 = 缓冲追加字符串(&命令, "ime enable ") &&
                追加引用文本(&命令, 设备IME组件, false);
    if (!组装) {
        释放缓冲(&命令);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    结果码 = 执行IME命令(状态, 执行, 命令.数据, 12000,
                          &本地错误, &结果);
    释放缓冲(&命令);
    if (结果码 != AG_OK || 结果.退出码 != 0) {
        snprintf(失败原因, sizeof(失败原因),
                 "ime enable failed (exit %d): %.300s",
                 结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        返回码 = 结果码 != AG_OK ? 结果码 : AG_ERR_IO;
        goto 恢复;
    }
    释放命令结果(&结果);

    /* 在切换 IME 之前点输入框：此时坐标对应当前布局。切换后系统会把
     * 输入连接重新绑定到本 IME（onStartInput），不需要再点一次。 */
    if (x >= 0 && y >= 0) {
        char 点击[128];
        snprintf(点击, sizeof(点击), "input tap %lld %lld",
                 (long long)x, (long long)y);
        初始化命令结果(&结果);
        结果码 = 执行设备命令(状态, 点击, 15000, 8192, 执行,
                              &结果, &本地错误);
        bool 点击成功 = 结果码 == AG_OK && 结果.退出码 == 0;
        if (!点击成功) {
            snprintf(失败原因, sizeof(失败原因),
                     "cannot focus the input field for IME (exit %d): %.300s",
                     结果.退出码, 命令错误文本(&结果));
        }
        释放命令结果(&结果);
        if (!点击成功) {
            返回码 = 结果码 != AG_OK ? 结果码 : AG_ERR_IO;
            goto 恢复;
        }
        if (!等待毫秒(250, 执行)) {
            snprintf(失败原因, sizeof(失败原因), "cancelled before IME set");
            返回码 = AG_ERR_CANCELLED;
            goto 恢复;
        }
    }

    if (清空 || 替换) {
        /* 空输入框的 dump 文本可能是 hint；记下切换 IME 前的真实文本，
         * 后面用来区分“清空后只剩 hint”和“根本没清掉”。 */
        界面节点 清空前节点;
        if (读取聚焦编辑节点(状态, 执行, &清空前节点) &&
            !清空前节点.密码) {
            复制字符串(清空前文本, 清空前节点.文本,
                        sizeof(清空前文本));
            清空前已读 = true;
        }
    }

    初始化缓冲(&命令);
    组装 = 缓冲追加字符串(&命令, "ime set ") &&
           追加引用文本(&命令, 设备IME组件, false);
    if (!组装) {
        释放缓冲(&命令);
        snprintf(失败原因, sizeof(失败原因), "out of memory");
        返回码 = AG_ERR_NOMEM;
        goto 恢复;
    }
    结果码 = 执行IME命令(状态, 执行, 命令.数据, 12000,
                          &本地错误, &结果);
    释放缓冲(&命令);
    if (结果码 != AG_OK || 结果.退出码 != 0) {
        snprintf(失败原因, sizeof(失败原因),
                 "ime set failed (exit %d): %.300s",
                 结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        返回码 = 结果码 != AG_OK ? 结果码 : AG_ERR_IO;
        goto 恢复;
    }
    已设置IME = true;
    释放命令结果(&结果);
    if (!等待毫秒(500, 执行)) {
        snprintf(失败原因, sizeof(失败原因), "cancelled after IME set");
        返回码 = AG_ERR_CANCELLED;
        goto 恢复;
    }

    初始化缓冲(&命令);
    组装 = 缓冲追加格式(
               &命令,
               "am broadcast -n dev.androidagent/.AgentImeReceiver "
               "-a dev.androidagent.ADB_INPUT_TEXT "
               "--es text ") &&
           追加引用文本(&命令, 文本, false) &&
           缓冲追加格式(&命令,
                        " --ez submit %s --ez replace %s --ez clear %s",
                        提交 ? "true" : "false",
                        替换 ? "true" : "false",
                        清空 ? "true" : "false");
    if (!组装) {
        释放缓冲(&命令);
        snprintf(失败原因, sizeof(失败原因), "out of memory");
        返回码 = AG_ERR_NOMEM;
        goto 恢复;
    }
    初始化命令结果(&结果);
    结果码 = 执行设备命令(状态, 命令.数据, 20000, 64 * 1024, 执行,
                          &结果, &本地错误);
    释放缓冲(&命令);
    bool 广播成功 = 结果码 == AG_OK && 结果.退出码 == 0;
    bool 广播被拒 = 结果.标准输出.数据 &&
                    strstr(结果.标准输出.数据, "result=2") != NULL;
    if (!广播成功 || 广播被拒) {
        snprintf(失败原因, sizeof(失败原因),
                 "IME broadcast failed (exit %d)%s: %.300s",
                 结果.退出码, 广播被拒 ? " [receiver rejected]" : "",
                 命令错误文本(&结果));
        返回码 = 结果码 != AG_OK ? 结果码 : AG_ERR_IO;
        释放命令结果(&结果);
        goto 恢复;
    }
    释放命令结果(&结果);
    if (!等待毫秒(500, 执行)) {
        snprintf(失败原因, sizeof(失败原因), "cancelled after IME broadcast");
        返回码 = AG_ERR_CANCELLED;
        goto 恢复;
    }

    bool 需要恢复 = 原输入法[0] &&
                    strcmp(原输入法, 设备IME组件) != 0;
    bool 恢复成功 = true;
    if (已设置IME) {
        if (需要恢复) {
            恢复成功 = 恢复设备IME(状态, 执行, 原输入法);
        } else if (!原输入法[0]) {
            /* 没有记录到上一个输入法，切不回去。 */
            恢复成功 = false;
        }
        if (!等待毫秒(150, 执行)) {
            snprintf(失败原因, sizeof(失败原因), "cancelled after IME restore");
            返回码 = AG_ERR_CANCELLED;
            goto 完成;
        }
    }

    bool 验证可用 = false;
    bool 已验证 = false;
    界面节点 观察;
    if (读取聚焦编辑节点(状态, 执行, &观察) && !观察.密码) {
        验证可用 = true;
        if (清空) {
            已验证 = 观察.文本[0] == '\0' ||
                     (清空前已读 && 清空前文本[0] != '\0' &&
                      strcmp(观察.文本, 清空前文本) != 0);
        } else if (替换) {
            已验证 = strcmp(观察.文本, 文本) == 0;
        } else {
            已验证 = strstr(观察.文本, 文本) != NULL;
        }
    }

    yyjson_mut_doc *回包 = 新结果文档(状态);
    if (!回包) {
        snprintf(失败原因, sizeof(失败原因), "out of memory");
        返回码 = AG_ERR_NOMEM;
        goto 完成;
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "action", "type");
    yyjson_mut_obj_add_str(回包, 根, "input_backend", "ime");
    yyjson_mut_obj_add_int(回包, 根, "bytes", (int64_t)strlen(文本));
    yyjson_mut_obj_add_bool(回包, 根, "unicode", 需要Unicode(文本));
    yyjson_mut_obj_add_str(回包, 根, "mode",
                            清空 ? "clear" : (替换 ? "replace" : "append"));
    yyjson_mut_obj_add_bool(回包, 根, "submitted", 提交);
    yyjson_mut_obj_add_str(回包, 根, "ime", 设备IME组件);
    yyjson_mut_obj_add_strcpy(回包, 根, "original_ime", 原输入法);
    yyjson_mut_obj_add_bool(回包, 根, "restored", 恢复成功);
    yyjson_mut_obj_add_bool(回包, 根, "verified", 已验证);
    yyjson_mut_obj_add_bool(回包, 根, "verified_available", 验证可用);
    if (!恢复成功) {
        yyjson_mut_obj_add_str(
            回包, 根, "restore_error",
            "could not switch back to the original IME; the AndroidAgent "
            "input bridge may still be selected");
    }
    if (!验证可用) {
        yyjson_mut_obj_add_str(
            回包, 根, "verification_note",
            "could not read the focused field after IME commit; the text may "
            "still have been delivered");
    }
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(回包, 0, &长度);
    yyjson_mut_doc_free(回包);
    if (!JSON) {
        snprintf(失败原因, sizeof(失败原因), "cannot encode IME response");
        返回码 = AG_ERR_NOMEM;
        goto 完成;
    }
    缓冲追加(响应, JSON, 长度);
    free(JSON);
    return AG_OK;

恢复:
    if (已设置IME) {
        (void)恢复设备IME(状态, 执行, 原输入法);
    }
完成:
    if (返回码 != AG_OK) {
        设置错误(错误, 返回码, "%s",
                失败原因[0] ? 失败原因 : "AndroidAgent IME input failed");
    }
    return 返回码;
}


/* ADB 输入路径只依赖 ADB 自己：UiAutomation 助手或 App 自带的 IME 桥；
 * 两条都失败时直接报出原因，不把文本注入偷偷转给无障碍。 */
static int 返回输入失败(ag_tool_output *输出, const char *原因,
                      const char *助手错误, const char *IME错误)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_bool(文档, 根, "ok", false);
    yyjson_mut_obj_add_strcpy(文档, 根, "error", 原因);
    yyjson_mut_obj_add_str(文档, 根, "input_backend", "none");
    if (助手错误 && *助手错误) {
        yyjson_mut_obj_add_strcpy(文档, 根, "helper_error", 助手错误);
    }
    if (IME错误 && *IME错误) {
        yyjson_mut_obj_add_strcpy(文档, 根, "ime_error", IME错误);
    }
    yyjson_mut_obj_add_str(
        文档, 根, "hint",
        "ADB Chinese input has two self-contained paths: the embedded "
        "UiAutomation helper and the AndroidAgent IME bridge (ime enable/set + "
        "shell broadcast). helper_error/ime_error show why each failed. "
        "ASCII-only text can use input text; ADBKeyboard is optional. Do not "
        "switch to the accessibility backend just to type text.");
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, 0, &长度);
    yyjson_mut_doc_free(文档);
    if (!文本) {
        return 工具错误(输出, "cannot encode input failure");
    }
    输出->文本 = 文本;
    输出->是错误 = true;
    return AG_OK;
}

static int 设备输入工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "type", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    const char *文本 = 取字符串参数(文档, "text", NULL);
    bool 提交 = 取布尔参数(文档, "submit", false);
    bool 替换 = 取布尔参数(文档, "replace", false);
    bool 清空 = 取布尔参数(文档, "clear", false);
    if (清空) {
        文本 = "";
        替换 = true;
    }
    const char *输入后端 = 取字符串参数(文档, "input_backend", "auto");
    if (strcmp(输入后端, "auto") != 0 &&
        strcmp(输入后端, "uiautomation") != 0 &&
        strcmp(输入后端, "ime") != 0) {
        yyjson_doc_free(文档);
        return 工具错误(输出,
                        "input_backend must be auto, uiautomation, or ime");
    }
    bool 强制IME = strcmp(输入后端, "ime") == 0;
    bool 强制助手 = strcmp(输入后端, "uiautomation") == 0;
    int64_t x = 取整数参数(文档, "x", -1);
    int64_t y = 取整数参数(文档, "y", -1);
    int64_t 等待 = 取整数参数(文档, "wait_ms", 150);
    if (!文本 || (!*文本 && !替换)) {
        yyjson_doc_free(文档);
        return 工具错误(输出,
                        "device_type requires non-empty text, clear=true, or "
                        "replace=true (empty text with replace clears the field)");
    }
    size_t 文本长度 = strlen(文本);
    if (文本长度 > 设备文本输入上限) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "text exceeds %d bytes", 设备文本输入上限);
    }
    if ((x >= 0) != (y >= 0)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "x and y must be provided together");
    }
    bool 走无障碍 = 界面可走无障碍(状态, 执行);
    char 助手原因缓冲[1024] = {0};
    char IME原因缓冲[1024] = {0};
    const char *助手原因 = NULL;
    const char *IME原因 = NULL;
    bool 输入法转换 = false;
    if (强制IME && 走无障碍) {
        yyjson_doc_free(文档);
        return 工具错误(输出,
                        "input_backend=ime requires adb or root; the "
                        "accessibility backend has no shell");
    }
    if (!走无障碍) {
        int 准备状态 = 准备后端(状态, 执行, 错误);
        if (准备状态 != AG_OK) {
            yyjson_doc_free(文档);
            return 准备状态;
        }
        if (是ADB界面后端(状态)) {
            if (强制IME) {
                ag_buf IME响应;
                初始化缓冲(&IME响应);
                ag_error IME错误;
                清空错误(&IME错误);
                int IME码 = 设备IME输入(
                    状态, 执行, 文本, 提交, 替换, 清空, x, y,
                    &IME响应, &IME错误);
                if (IME码 == AG_OK) {
                    输出->文本 = 取出缓冲(&IME响应);
                    输出->是错误 = false;
                    yyjson_doc_free(文档);
                    return AG_OK;
                }
                释放缓冲(&IME响应);
                复制字符串(IME原因缓冲,
                            IME错误.消息[0] ? IME错误.消息
                                            : "IME input failed",
                            sizeof(IME原因缓冲));
                yyjson_doc_free(文档);
                return 返回输入失败(输出,
                                    "input_backend=ime failed",
                                    NULL, IME原因缓冲);
            }
            输入法转换 = 输入法可能转换ASCII(状态, 执行);
            bool 需要助手 = 强制助手 || 清空 || 替换 ||
                            需要Unicode(文本) || 输入法转换;
            if (需要助手) {
                ag_buf 助手响应;
                初始化缓冲(&助手响应);
                ag_error 助手错误;
                清空错误(&助手错误);
                int 助手码 = 调用界面助手(状态, 执行, "type",
                                         参数JSON ? 参数JSON : "{}",
                                         &助手响应, &助手错误);
                bool 助手成功 = false;
                if (助手码 == AG_OK) {
                    yyjson_doc *助手文档 = yyjson_read(
                        助手响应.数据, 助手响应.长度, 0);
                    if (助手文档) {
                        yyjson_val *助手根 =
                            yyjson_doc_get_root(助手文档);
                        yyjson_val *OK =
                            yyjson_obj_get(助手根, "ok");
                        助手成功 = yyjson_is_bool(OK) &&
                                     yyjson_get_bool(OK);
                        if (!助手成功) {
                            const char *代码 =
                                JSON字符串(助手根, "code", "");
                            const char *消息 =
                                JSON字符串(助手根, "error", "");
                            snprintf(助手原因缓冲,
                                     sizeof(助手原因缓冲),
                                     "uiautomator helper rejected the text "
                                     "action %s%s%s",
                                     代码[0] ? 代码 : "",
                                     代码[0] && 消息[0] ? ": " : "",
                                     消息);
                        }
                        yyjson_doc_free(助手文档);
                    }
                }
                if (助手成功) {
                    int 返回 = 转发界面助手结果(输出, &助手响应);
                    释放缓冲(&助手响应);
                    yyjson_doc_free(文档);
                    return 返回;
                }
                if (助手码 != AG_OK) {
                    复制字符串(
                        助手原因缓冲,
                        状态->界面助手最后错误[0]
                            ? 状态->界面助手最后错误
                            : (助手错误.消息[0] ? 助手错误.消息
                                                : "helper unavailable"),
                        sizeof(助手原因缓冲));
                } else if (!助手原因缓冲[0]) {
                    复制字符串(助手原因缓冲,
                               "helper returned ok=false",
                               sizeof(助手原因缓冲));
                }
                释放缓冲(&助手响应);
                助手原因 = 助手原因缓冲;

                if (强制助手) {
                    yyjson_doc_free(文档);
                    return 返回输入失败(
                        输出, "input_backend=uiautomation failed",
                        助手原因, NULL);
                }

                /* 助手失败后，ADB 还有第二条完全自洽的路：App 自带的
                 * 无 UI IME 桥。它不依赖无障碍，也不依赖 uiautomator。 */
                ag_buf IME响应;
                初始化缓冲(&IME响应);
                ag_error IME错误;
                清空错误(&IME错误);
                int IME码 = 设备IME输入(
                    状态, 执行, 文本, 提交, 替换, 清空, x, y,
                    &IME响应, &IME错误);
                if (IME码 == AG_OK) {
                    输出->文本 = 取出缓冲(&IME响应);
                    输出->是错误 = false;
                    yyjson_doc_free(文档);
                    return AG_OK;
                }
                释放缓冲(&IME响应);
                复制字符串(IME原因缓冲,
                            IME错误.消息[0] ? IME错误.消息
                                            : "IME input failed",
                            sizeof(IME原因缓冲));
                IME原因 = IME原因缓冲;

                /* 纯 adb 只能可靠输入 ASCII；非 ASCII 或会被输入法
                 * 重写的文本必须有助手/IME/ADBKeyboard，否则直接报出
                 * 两条 ADB 路径的失败原因，不转给无障碍。 */
                bool 纯ADB可输入 = !需要Unicode(文本) && !输入法转换;
                if (!纯ADB可输入 && !ADB键盘可用(状态, 执行)) {
                    yyjson_doc_free(文档);
                    return 返回输入失败(
                        输出,
                        "adb cannot type this text with the UiAutomation "
                        "helper or the IME bridge",
                        助手原因, IME原因);
                }
            }
        }
    }
    if (走无障碍) {
        yyjson_mut_doc *请求 = 新无障碍请求("type");
        if (请求) {
            yyjson_mut_val *根 = yyjson_mut_doc_get_root(请求);
            yyjson_mut_obj_add_strcpy(请求, 根, "text", 文本);
            yyjson_mut_obj_add_bool(请求, 根, "submit", 提交);
            yyjson_mut_obj_add_bool(请求, 根, "replace", 替换);
            yyjson_mut_obj_add_bool(请求, 根, "clear", 清空);
            if (x >= 0) {
                yyjson_mut_obj_add_int(请求, 根, "x", x);
                yyjson_mut_obj_add_int(请求, 根, "y", y);
            }
        }
        yyjson_doc_free(文档);
        return 无障碍动作(状态, 执行, 请求, 0, 输出, 错误);
    }
    if (x >= 0) {
        char 点击命令[128];
        snprintf(点击命令, sizeof(点击命令), "input tap %lld %lld",
                 (long long)x, (long long)y);
        命令结果 点击结果;
        初始化命令结果(&点击结果);
        int 结果码 = 执行设备命令(状态, 点击命令, 15000, 64 * 1024, 执行,
                                  &点击结果, 错误);
        if (结果码 != AG_OK || 点击结果.退出码 != 0) {
            int 返回 = 工具错误(
                输出, "cannot focus input field (exit %d): %s",
                点击结果.退出码, 命令错误文本(&点击结果));
            释放命令结果(&点击结果);
            yyjson_doc_free(文档);
            return 结果码 == AG_OK ? 返回 : 结果码;
        }
        释放命令结果(&点击结果);
        if (!等待毫秒(等待, 执行)) {
            yyjson_doc_free(文档);
            return 工具错误(输出, "cancelled before typing");
        }
    }
    const char *模式 = 清空 ? "clear" : (替换 ? "replace" : "append");
    char 清空前文本[256] = {0};
    bool 清空前已读 = false;
    if (清空 || 替换) {
        /* uiautomator 在空输入框上会把 hint 当 text 返回；先记下清空前
         * 的真实内容，后面用它区分“清空成功后的 hint”和“根本没清掉”。 */
        界面节点 清空前节点;
        if (读取聚焦编辑节点(状态, 执行, &清空前节点) &&
            !清空前节点.密码) {
            复制字符串(清空前文本, 清空前节点.文本,
                        sizeof(清空前文本));
            清空前已读 = true;
        }
        int 清空码 = ADB清空输入框(状态, 执行, 错误);
        if (清空码 != AG_OK) {
            yyjson_doc_free(文档);
            return 清空码;
        }
    }
    size_t 行数 = 0;
    const char *行首 = 文本;
    for (;;) {
        const char *换行 = strchr(行首, '\n');
        size_t 行长 = 换行 ? (size_t)(换行 - 行首) : strlen(行首);
        char *行 = malloc(行长 + 1);
        if (!行) {
            yyjson_doc_free(文档);
            return 工具错误(输出, "out of memory");
        }
        memcpy(行, 行首, 行长);
        行[行长] = '\0';
        int 结果码 = AG_OK;
        if (行[0]) {
            结果码 = 键入文本行(状态, 执行, 行, 错误);
        }
        if (结果码 != AG_OK) {
            const char *消息 = 错误 && 错误->消息[0]
                                   ? 错误->消息 : "input failed";
            int 返回 = 工具错误(输出, "%s", 消息);
            free(行);
            yyjson_doc_free(文档);
            return 返回;
        }
        free(行);
        行数++;
        if (!换行) {
            break;
        }
        char 回车命令[64] = "input keyevent 66";
        命令结果 回车结果;
        初始化命令结果(&回车结果);
        结果码 = 执行设备命令(状态, 回车命令, 15000, 64 * 1024, 执行,
                              &回车结果, 错误);
        if (结果码 != AG_OK || 回车结果.退出码 != 0) {
            int 返回 = 工具错误(输出, "newline input failed (exit %d): %s",
                                回车结果.退出码, 命令错误文本(&回车结果));
            释放命令结果(&回车结果);
            yyjson_doc_free(文档);
            return 结果码 == AG_OK ? 返回 : 结果码;
        }
        释放命令结果(&回车结果);
        行首 = 换行 + 1;
        if (行数 > 100) {
            yyjson_doc_free(文档);
            return 工具错误(输出, "too many lines (max 100)");
        }
    }
    bool 已验证 = false;
    bool 验证可用 = false;
    bool 清空未变化 = false;
    bool 清空缺基线 = false;
    if (清空 || 替换) {
        界面节点 观察;
        if (读取聚焦编辑节点(状态, 执行, &观察)) {
            验证可用 = true;
            if (观察.密码) {
                已验证 = false;
            } else if (清空) {
                已验证 = 观察.文本[0] == '\0' ||
                         (清空前已读 &&
                          (清空前文本[0] == '\0' ||
                           strcmp(观察.文本, 清空前文本) != 0));
                if (!已验证 && 清空前已读 && 清空前文本[0] &&
                    strcmp(观察.文本, 清空前文本) == 0) {
                    /* 空输入框的 uiautomator text 可能是 hint；清空是
                     * no-op，不报错但不能声称已验证。 */
                    清空未变化 = true;
                }
                if (!清空前已读) {
                    验证可用 = false;
                    清空缺基线 = true;
                }
            } else {
                size_t 观察长 = strlen(观察.文本);
                size_t 期望长 = strlen(文本);
                size_t 比较 = 观察长 < 期望长 ? 观察长 : 期望长;
                已验证 = strncmp(观察.文本, 文本, 比较) == 0 &&
                         (观察长 >= 期望长 || 观察长 >= 240);
            }
            if (验证可用 && !已验证 && !观察.密码 && !清空未变化) {
                int 返回 = 工具错误(
                    输出,
                    "typed text is not visible in the focused field "
                    "(expected %zu bytes, observed %zu bytes); the IME may "
                    "have rewritten it or the field rejected input",
                    strlen(文本), strlen(观察.文本));
                yyjson_doc_free(文档);
                return 返回;
            }
        }
    }
    if (提交) {
        命令结果 提交结果;
        初始化命令结果(&提交结果);
        int 结果码 = 执行设备命令(状态, "input keyevent 66", 15000,
                                  64 * 1024, 执行, &提交结果, 错误);
        if (结果码 != AG_OK || 提交结果.退出码 != 0) {
            int 返回 = 工具错误(输出, "submit failed (exit %d): %s",
                                提交结果.退出码,
                                命令错误文本(&提交结果));
            释放命令结果(&提交结果);
            yyjson_doc_free(文档);
            return 结果码 == AG_OK ? 返回 : 结果码;
        }
        释放命令结果(&提交结果);
    }
    yyjson_mut_doc *回包 = 新界面结果文档(状态);
    if (!回包) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "action", "type");
    yyjson_mut_obj_add_int(回包, 根, "bytes", (int64_t)文本长度);
    yyjson_mut_obj_add_int(回包, 根, "lines", (int64_t)行数);
    yyjson_mut_obj_add_bool(回包, 根, "unicode", 需要Unicode(文本));
    yyjson_mut_obj_add_bool(回包, 根, "submitted", 提交);
    yyjson_mut_obj_add_str(回包, 根, "mode", 模式);
    if (助手原因) {
        bool 走键盘 = 需要Unicode(文本) || 输入法转换;
        yyjson_mut_obj_add_str(回包, 根, "input_backend",
                               走键盘 ? "adbkeyboard" : "adb");
        yyjson_mut_obj_add_strcpy(回包, 根, "helper_error", 助手原因);
        if (IME原因) {
            yyjson_mut_obj_add_strcpy(回包, 根, "ime_error", IME原因);
        }
        yyjson_mut_obj_add_str(
            回包, 根, "fallback_note",
            走键盘
                ? "the UiAutomation helper failed; this text injection used "
                  "ADBKeyboard"
                : "the UiAutomation helper failed; this text injection used "
                  "the native adb input path (ASCII only)");
    }
    if (清空 || 替换) {
        yyjson_mut_obj_add_bool(回包, 根, "verified", 已验证);
        yyjson_mut_obj_add_bool(回包, 根, "verified_available", 验证可用);
        yyjson_mut_obj_add_str(回包, 根, "clear_method",
                               "input keycombination 113 29 + keyevent 67");
        if (清空未变化) {
            yyjson_mut_obj_add_str(
                回包, 根, "verification_note",
                "text unchanged after clear; the field may have been empty "
                "and uiautomator can return the hint as text");
        }
        if (清空缺基线) {
            yyjson_mut_obj_add_str(
                回包, 根, "verification_note",
                "could not read the field before clearing; clear was "
                "dispatched but is not verified");
        }
    }
    yyjson_doc_free(文档);
    return 返回JSON(输出, 回包);
}

static int 设备系统工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误);

static int 设备按键工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *键值 = yyjson_obj_get(根, "key");
    if (yyjson_is_str(键值)) {
        const char *名称 = yyjson_get_str(键值);
        if (名称 && (strcasecmp(名称, "volume_up") == 0 ||
                     strcasecmp(名称, "volume_down") == 0)) {
            /* 部分 ROM 的 input keyevent 不改变音量；统一走已经验证
             * 有效的 App 侧 AudioManager 调整。 */
            char 参数[96];
            snprintf(参数, sizeof(参数),
                     "{\"action\":\"volume_adjust\",\"direction\":\"%s\"}",
                     strcasecmp(名称, "volume_down") == 0 ? "down" : "up");
            int 结果 = 设备系统工具(用户, 参数, 输出, 执行, 错误);
            yyjson_doc_free(文档);
            return 结果;
        }
    }
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "key", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    int 键码 = -1;
    bool 特殊键 = false;
    const char *特殊名称 = NULL;
    if (yyjson_is_int(键值)) {
        键码 = (int)yyjson_get_sint(键值);
    } else if (yyjson_is_str(键值)) {
        const char *名称 = yyjson_get_str(键值);
        if (名称 && strcasecmp(名称, "select_all") == 0) {
            /* 全选不是 Android keycode，无障碍后端用 ACTION_SET_SELECTION。 */
            特殊键 = true;
            特殊名称 = "select_all";
        }
        static const struct {
            const char *名称;
            int 键码;
        } 键表[] = {
            {"home", 3},           {"back", 4},
            {"call", 5},           {"endcall", 6},
            {"volume_up", 24},     {"volume_down", 25},
            {"power", 26},         {"camera", 27},
            {"tab", 61},           {"space", 62},
            {"enter", 66},         {"delete", 67},
            {"backspace", 67},     {"menu", 82},
            {"notification", 83},  {"notifications", 83},
            {"search", 84},        {"play_pause", 85},
            {"stop", 86},          {"next", 87},
            {"previous", 88},      {"mute", 91},
            {"page_up", 92},       {"page_down", 93},
            {"escape", 111},       {"forward_delete", 112},
            {"move_home", 122},    {"move_end", 123},
            {"volume_mute", 164},  {"app_switch", 187},
            {"recents", 187},      {"brightness_down", 221},
            {"brightness_up", 222}, {"sleep", 223},
            {"wakeup", 224},       {"copy", 278},
            {"paste", 279},        {"cut", 277},
            {"system_navigation_left", 260},
            {"system_navigation_right", 261},
        };
        char *数字尾 = NULL;
        long 数字 = strtol(名称, &数字尾, 10);
        if (数字尾 && *数字尾 == '\0' && 数字 > 0 && 数字 < 400) {
            键码 = (int)数字;
        } else {
            for (size_t 索引 = 0;
                 索引 < sizeof(键表) / sizeof(键表[0]); 索引++) {
                if (strcasecmp(名称, 键表[索引].名称) == 0) {
                    键码 = 键表[索引].键码;
                    break;
                }
            }
        }
    }
    int64_t 次数 = 取整数参数(文档, "count", 1);
    int64_t 等待 = 取整数参数(文档, "wait_ms", 0);
    if (!特殊键 && (键码 <= 0 || 键码 >= 400)) {
        yyjson_doc_free(文档);
        return 工具错误(输出,
                        "device_key requires a keycode or a known key name "
                        "(home, back, recents, enter, delete, select_all, "
                        "volume_up, power, ...)");
    }
    if (次数 < 1) 次数 = 1;
    if (次数 > 20) 次数 = 20;
    if (等待 < 0) 等待 = 0;
    if (等待 > 5000) 等待 = 5000;
    bool 走无障碍 = 界面可走无障碍(状态, 执行);
    if (!走无障碍) {
        int 准备 = 准备后端(状态, 执行, 错误);
        if (准备 != AG_OK) {
            yyjson_doc_free(文档);
            return 准备;
        }
        if (是ADB界面后端(状态)) {
            yyjson_mut_doc *助手文档 = yyjson_mut_doc_new(NULL);
            if (助手文档) {
                yyjson_mut_val *助手根 = yyjson_mut_obj(助手文档);
                yyjson_mut_doc_set_root(助手文档, 助手根);
                if (特殊键) {
                    yyjson_mut_obj_add_strcpy(助手文档, 助手根, "key",
                                              特殊名称);
                } else {
                    yyjson_mut_obj_add_int(助手文档, 助手根, "key", 键码);
                }
                yyjson_mut_obj_add_int(助手文档, 助手根, "count", 次数);
                yyjson_mut_obj_add_int(助手文档, 助手根, "wait_ms", 等待);
                size_t 参数长 = 0;
                char *助手参数 = yyjson_mut_write(助手文档, 0, &参数长);
                yyjson_mut_doc_free(助手文档);
                if (助手参数) {
                    ag_buf 助手响应;
                    初始化缓冲(&助手响应);
                    ag_error 助手错误;
                    清空错误(&助手错误);
                    int 助手码 = 调用界面助手(状态, 执行, "key",
                                             助手参数, &助手响应,
                                             &助手错误);
                    free(助手参数);
                    if (助手码 == AG_OK) {
                        int 返回 = 转发界面助手结果(输出, &助手响应);
                        释放缓冲(&助手响应);
                        yyjson_doc_free(文档);
                        return 返回;
                    }
                    释放缓冲(&助手响应);
                }
            }
        }
    }
    if (走无障碍) {
        yyjson_mut_doc *请求 = 新无障碍请求("key");
        if (请求) {
            yyjson_mut_val *结果根 = yyjson_mut_doc_get_root(请求);
            if (特殊键) {
                yyjson_mut_obj_add_strcpy(请求, 结果根, "key", 特殊名称);
            } else {
                yyjson_mut_obj_add_int(请求, 结果根, "key", 键码);
            }
            yyjson_mut_obj_add_int(请求, 结果根, "count", 次数);
        }
        yyjson_doc_free(文档);
        return 无障碍动作(状态, 执行, 请求, 等待, 输出, 错误);
    }
    char 命令[512];
    int 写出 = 0;
    if (特殊键) {
        /* Android 11+ 的 input 支持组合键：Ctrl+A 全选，避免走无障碍。 */
        写出 = snprintf(命令, sizeof(命令),
                        "input keycombination 113 29");
    } else {
        写出 = snprintf(命令, sizeof(命令), "input keyevent");
        for (int64_t 索引 = 0; 索引 < 次数 && 写出 > 0 &&
                                (size_t)写出 < sizeof(命令); 索引++) {
            写出 += snprintf(命令 + 写出, sizeof(命令) - (size_t)写出,
                              " %d", 键码);
        }
    }
    if (写出 <= 0 || (size_t)写出 >= sizeof(命令)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "key command is too long");
    }
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, 命令, 15000, 64 * 1024, 执行, &结果,
                              错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 结果码;
    }
    if (结果.退出码 != 0) {
        int 返回 = 工具错误(输出, "keyevent failed (exit %d): %s",
                            结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 返回;
    }
    if (!等待毫秒(等待, 执行)) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "cancelled after keyevent");
    }
    yyjson_mut_doc *回包 = 新界面结果文档(状态);
    if (!回包) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *结果根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 结果根, "action", "key");
    if (特殊键) {
        yyjson_mut_obj_add_strcpy(回包, 结果根, "key", 特殊名称);
        yyjson_mut_obj_add_bool(回包, 结果根, "selection_verified", false);
        yyjson_mut_obj_add_str(
            回包, 结果根, "note",
            "adb select_all uses Ctrl+A (keycombination); the selection "
            "cannot be read back without the accessibility backend");
    } else {
        yyjson_mut_obj_add_int(回包, 结果根, "keycode", 键码);
    }
    yyjson_mut_obj_add_int(回包, 结果根, "count", 次数);
    释放命令结果(&结果);
    yyjson_doc_free(文档);
    return 返回JSON(输出, 回包);
}

static bool 合法包名(const char *名称)
{
    if (!名称 || !*名称 || strlen(名称) > 200) {
        return false;
    }
    for (const unsigned char *游标 = (const unsigned char *)名称; *游标;
         游标++) {
        if (!isalnum(*游标) && *游标 != '.' && *游标 != '_') {
            return false;
        }
    }
    return true;
}

static bool 合法活动名(const char *名称)
{
    if (!名称 || !*名称 || strlen(名称) > 300) {
        return false;
    }
    for (const unsigned char *游标 = (const unsigned char *)名称; *游标;
         游标++) {
        if (!isalnum(*游标) && *游标 != '.' && *游标 != '_' &&
            *游标 != '$') {
            return false;
        }
    }
    return true;
}

/* 从 dumpsys 的 ActivityRecord 行提取包名：... u0 com.example/.Main ... */
static bool 解析前台包(const char *文本, char *包名, size_t 容量)
{
    if (!文本 || !包名 || 容量 == 0) {
        return false;
    }
    包名[0] = '\0';
    const char *游标 = 文本;
    while ((游标 = strstr(游标, "u")) != NULL) {
        if (游标 != 文本 && 游标[-1] != ' ' && 游标[-1] != '{' &&
            游标[-1] != ':') {
            游标++;
            continue;
        }
        const char *数字 = 游标 + 1;
        if (!isdigit((unsigned char)*数字)) {
            游标++;
            continue;
        }
        while (isdigit((unsigned char)*数字)) {
            数字++;
        }
        if (*数字 != ' ') {
            游标++;
            continue;
        }
        数字++;
        const char *斜杠 = strchr(数字, '/');
        if (!斜杠) {
            游标++;
            continue;
        }
        size_t 长度 = (size_t)(斜杠 - 数字);
        if (长度 == 0 || 长度 >= 容量) {
            游标++;
            continue;
        }
        bool 合法 = true;
        for (size_t 索引 = 0; 索引 < 长度; 索引++) {
            unsigned char 字符 = (unsigned char)数字[索引];
            if (!isalnum(字符) && 字符 != '.' && 字符 != '_') {
                合法 = false;
                break;
            }
        }
        if (!合法) {
            游标++;
            continue;
        }
        memcpy(包名, 数字, 长度);
        包名[长度] = '\0';
        return true;
    }
    return false;
}

static bool 查询前台包(设备状态 *状态, const ag_tool_exec *执行,
                       char *包名, size_t 容量)
{
    if (!包名 || 容量 == 0) {
        return false;
    }
    包名[0] = '\0';
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 错误;
    清空错误(&错误);
    const char *命令 =
        "dumpsys activity activities 2>/dev/null | "
        "grep -E 'topResumedActivity|mResumedActivity|mFocusedApp' | "
        "head -6; "
        "dumpsys window 2>/dev/null | "
        "grep -E 'mCurrentFocus|mFocusedApp' | head -6";
    int 结果码 = 执行设备命令(状态, 命令, 15000, 128 * 1024, 执行, &结果,
                              &错误);
    bool 找到 = false;
    if (结果码 == AG_OK && 结果.退出码 == 0 && 结果.标准输出.长度 > 0) {
        清洗NUL(&结果.标准输出);
        找到 = 解析前台包(结果.标准输出.数据, 包名, 容量);
    }
    释放命令结果(&结果);
    return 找到;
}

static int 设备打开工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "launch", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    const char *应用 = 取字符串参数(文档, "package", NULL);
    const char *活动 = 取字符串参数(文档, "activity", NULL);
    const char *链接 = 取字符串参数(文档, "url", NULL);
    int64_t 等待 = 取整数参数(文档, "wait_ms", 500);
    if (等待 < 0) 等待 = 0;
    if (等待 > 10000) 等待 = 10000;
    if (!(链接 && *链接) && (!应用 || !*应用)) {
        yyjson_doc_free(文档);
        return 工具错误(输出,
                        "device_open requires package (optionally activity) "
                        "or url");
    }
    if (链接 && strlen(链接) > 2048) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "url is too long");
    }
    if (应用 && !合法包名(应用)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "invalid package name");
    }
    if (活动 && *活动 && !合法活动名(活动)) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "invalid activity name");
    }
    int 准备状态 = 准备后端(状态, 执行, 错误);
    if (准备状态 != AG_OK) {
        yyjson_doc_free(文档);
        return 准备状态;
    }
    if (是ADB界面后端(状态)) {
        int 左 = 0, 上 = 0, 右 = 0, 下 = 0;
        if (读取代理窗口矩形(状态, 执行, &左, &上, &右, &下)) {
            int 屏幕宽 = 1080, 屏幕高 = 2412;
            ag_error 尺寸错误;
            清空错误(&尺寸错误);
            (void)读取屏幕尺寸(状态, 执行, &屏幕宽, &屏幕高, &尺寸错误);
            if ((右 - 左) < 屏幕宽 * 95 / 100 ||
                (下 - 上) < 屏幕高 * 85 / 100) {
                yyjson_doc_free(文档);
                return 工具错误(
                    输出,
                    "Agent is in a floating window; device_open would cover "
                    "or replace it. Use device_tap_text with package=<launcher> "
                    "on the app icon, or exit the floating window first.");
            }
        }
    }
    if (是无障碍(状态)) {
        yyjson_mut_doc *请求 = 新无障碍请求("open");
        if (请求) {
            yyjson_mut_val *根 = yyjson_mut_doc_get_root(请求);
            if (应用) yyjson_mut_obj_add_strcpy(请求, 根, "package", 应用);
            if (活动) yyjson_mut_obj_add_strcpy(请求, 根, "activity", 活动);
            if (链接) yyjson_mut_obj_add_strcpy(请求, 根, "url", 链接);
        }
        yyjson_doc_free(文档);
        return 无障碍动作(状态, 执行, 请求, 等待, 输出, 错误);
    }
    ag_buf 命令;
    初始化缓冲(&命令);
    bool 成功 = false;
    if (链接 && *链接) {
        if (strlen(链接) > 2048) {
            释放缓冲(&命令);
            yyjson_doc_free(文档);
            return 工具错误(输出, "url is too long");
        }
        成功 = 缓冲追加字符串(&命令,
                              "am start -W -a android.intent.action.VIEW -d ") &&
               追加引用文本(&命令, 链接, false);
    } else if (应用 && *应用) {
        if (!合法包名(应用)) {
            释放缓冲(&命令);
            yyjson_doc_free(文档);
            return 工具错误(输出, "invalid package name");
        }
        if (活动 && *活动) {
            if (!合法活动名(活动)) {
                释放缓冲(&命令);
                yyjson_doc_free(文档);
                return 工具错误(输出, "invalid activity name");
            }
            成功 = 缓冲追加字符串(&命令, "am start -W -n ") &&
                   追加引用文本(&命令, 应用, false) &&
                   缓冲追加字符(&命令, '/') &&
                   追加引用文本(&命令, 活动, false);
        } else {
            /* 先解析真实 launcher activity；部分 ROM 的 `am start -p` 只会
             * 把已有任务标记为前台，实际焦点仍留在 Agent。 */
            成功 = 缓冲追加字符串(
                       &命令,
                       "component=$(cmd package resolve-activity --brief "
                       "-c android.intent.category.LAUNCHER ") &&
                   追加引用文本(&命令, 应用, true) &&
                   缓冲追加字符串(
                       &命令,
                       " 2>/dev/null | tail -n 1); "
                       "case \"$component\" in "
                       "*/*) am start -W -n \"$component\" ;; "
                       "*) monkey -p ") &&
                   追加引用文本(&命令, 应用, true) &&
                   缓冲追加字符串(
                       &命令,
                       " -c android.intent.category.LAUNCHER 1 ;; esac");
        }
    }
    if (!成功) {
        释放缓冲(&命令);
        yyjson_doc_free(文档);
        return 工具错误(输出,
                        "device_open requires package (optionally activity) "
                        "or url");
    }
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, 命令.数据, 30000, 128 * 1024, 执行,
                              &结果, 错误);
    释放缓冲(&命令);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 结果码;
    }
    bool 失败 = 结果.退出码 != 0 ||
                包含字符串(结果.标准输出.数据, "Error") ||
                包含字符串(结果.标准输出.数据, "Exception") ||
                包含字符串(结果.标准错误.数据, "Error");
    bool 包启动 = 应用 && *应用 && (!活动 || !*活动) &&
                  (!链接 || !*链接);
    if (失败 && 包启动) {
        /* 部分 ROM 的 am start 不能只靠 package 解析 launcher activity，
         * 退回 monkey，它接受 package + category。 */
        释放命令结果(&结果);
        初始化命令结果(&结果);
        char 猴子命令[256];
        snprintf(猴子命令, sizeof(猴子命令),
                 "monkey -p '%s' -c android.intent.category.LAUNCHER 1",
                 应用);
        结果码 = 执行设备命令(状态, 猴子命令, 30000, 128 * 1024, 执行,
                              &结果, 错误);
        if (结果码 != AG_OK) {
            释放命令结果(&结果);
            yyjson_doc_free(文档);
            return 结果码;
        }
        失败 = 结果.退出码 != 0 ||
               包含字符串(结果.标准输出.数据, "No activities found") ||
               包含字符串(结果.标准输出.数据, "aborted");
    }
    if (失败) {
        int 返回 = 工具错误(输出, "open failed (exit %d): %s",
                            结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 返回;
    }
    if (!等待毫秒(等待, 执行)) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "cancelled after launch");
    }
    char 前台[128] = {0};
    bool 前台匹配 = false;
    if (应用 && *应用) {
        /* am start 的 Success 不等于前台真的是目标应用；软键盘/弹窗/浮窗
         * 都可能让启动落空。多轮读取 dumpsys，回执里明确是否验证到。 */
        for (int 尝试 = 0; 尝试 < 6; 尝试++) {
            if (查询前台包(状态, 执行, 前台, sizeof(前台)) &&
                strcmp(前台, 应用) == 0) {
                前台匹配 = true;
                break;
            }
            if (!等待毫秒(250, 执行)) {
                break;
            }
        }
    }
    yyjson_mut_doc *回包 = 新界面结果文档(状态);
    if (!回包) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "action", "open");
    /* 应用/链接指向参数字档，文档随后释放；output 指向命令结果。 */
    if (应用) yyjson_mut_obj_add_strcpy(回包, 根, "package", 应用);
    if (链接) yyjson_mut_obj_add_strcpy(回包, 根, "url", 链接);
    if (应用 && *应用) {
        yyjson_mut_obj_add_strcpy(回包, 根, "foreground", 前台);
        yyjson_mut_obj_add_bool(回包, 根, "foreground_verified",
                                前台匹配);
        if (!前台匹配) {
            yyjson_mut_obj_add_str(
                回包, 根, "warning",
                "the target package was not observed as the foreground "
                "activity after launch; call device_ui to inspect the screen");
        }
    }
    yyjson_mut_obj_add_strcpy(回包, 根, "output",
                              结果.标准输出.数据 ? 结果.标准输出.数据 : "");
    释放命令结果(&结果);
    yyjson_doc_free(文档);
    return 返回JSON(输出, 回包);
}

static bool 解析代理窗口矩形(const char *数据, int *左, int *上,
                           int *右, int *下)
{
    if (!数据) {
        return false;
    }
    const char *锚 = strstr(
        数据, "dev.androidagent/dev.androidagent.NativeAgentActivity");
    if (!锚) {
        return false;
    }
    size_t 剩余 = strlen(锚);
    if (剩余 > 4096) {
        剩余 = 4096;
    }
    char 段[4097];
    memcpy(段, 锚, 剩余);
    段[剩余] = '\0';
    const char *帧 = strstr(段, "Frames: parent=[");
    if (帧) {
        return sscanf(帧, "Frames: parent=[%d,%d][%d,%d]",
                      左, 上, 右, 下) == 4;
    }
    帧 = strstr(段, "frame=[");
    if (帧) {
        return sscanf(帧, "frame=[%d,%d][%d,%d]",
                      左, 上, 右, 下) == 4;
    }
    return false;
}

static bool 读取代理窗口矩形(设备状态 *状态, const ag_tool_exec *执行,
                           int *左, int *上, int *右, int *下)
{
    static const char *窄查询 =
        "dumpsys window windows 2>/dev/null | grep -m1 -A80 "
        "'dev.androidagent/dev.androidagent.NativeAgentActivity'";
    ag_error 本地错误;
    清空错误(&本地错误);
    命令结果 结果;
    初始化命令结果(&结果);
    int 码 = 执行设备命令(状态, 窄查询, 20000, 256u * 1024u, 执行,
                          &结果, &本地错误);
    bool 成功 = false;
    if (码 == AG_OK && 结果.标准输出.数据) {
        成功 = 解析代理窗口矩形(结果.标准输出.数据, 左, 上, 右, 下);
    }
    释放命令结果(&结果);
    if (成功) {
        return true;
    }
    /* 某些 OEM 的 toybox grep 不支持 -A；回退完整 dumpsys。 */
    清空错误(&本地错误);
    初始化命令结果(&结果);
    码 = 执行设备命令(状态, "dumpsys window windows", 20000,
                      4u * 1024u * 1024u, 执行, &结果, &本地错误);
    if (码 == AG_OK && 结果.标准输出.数据) {
        成功 = 解析代理窗口矩形(结果.标准输出.数据, 左, 上, 右, 下);
    }
    释放命令结果(&结果);
    return 成功;
}

static int 设备浮窗工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    (void)参数JSON;
    设备状态 *状态 = (设备状态 *)用户;
    if (!状态) {
        return 工具错误(输出, "device state unavailable");
    }
    int 准备 = 准备后端(状态, 执行, 错误);
    if (准备 != AG_OK) {
        return 准备;
    }
    if (是无障碍(状态)) {
        yyjson_mut_doc *请求 = 新无障碍请求("float");
        if (!请求) {
            return 工具错误(输出, "out of memory");
        }
        return 无障碍动作(状态, 执行, 请求, 0, 输出, 错误);
    }
    if (!是ADB界面后端(状态)) {
        return 工具错误(输出, "device_float requires adb or root backend");
    }
    {
        命令结果 属性;
        初始化命令结果(&属性);
        ag_error 属性错误;
        清空错误(&属性错误);
        int 属性码 = 执行设备命令(
            状态, "getprop ro.build.version.oplusrom", 5000, 4096,
            执行, &属性, &属性错误);
        bool 是ColorOS = 属性码 == AG_OK && 属性.退出码 == 0 &&
                        属性.标准输出.数据 &&
                        属性.标准输出.数据[0] != '\0' &&
                        属性.标准输出.数据[0] != '\n';
        释放命令结果(&属性);
        if (!是ColorOS) {
            return 工具错误(
                输出,
                "device_float only supports ColorOS/realme UI mini windows");
        }
    }
    int 左 = 0, 上 = 0, 右 = 0, 下 = 0;
    if (!读取代理窗口矩形(状态, 执行, &左, &上, &右, &下)) {
        return 工具错误(输出, "cannot locate the Agent window");
    }
    int 屏幕宽 = 1080, 屏幕高 = 2412;
    ag_error 尺寸错误;
    清空错误(&尺寸错误);
    if (读取屏幕尺寸(状态, 执行, &屏幕宽, &屏幕高, &尺寸错误) != AG_OK ||
        屏幕宽 <= 0 || 屏幕高 <= 0) {
        屏幕宽 = 1080;
        屏幕高 = 2412;
    }
    int 窗宽 = 右 - 左;
    int 窗高 = 下 - 上;
    bool 大窗 = 窗宽 >= 屏幕宽 * 85 / 100 &&
                窗高 >= 屏幕高 * 65 / 100;
    bool 全屏 = 窗宽 >= 屏幕宽 * 95 / 100 &&
                窗高 >= 屏幕高 * 85 / 100 && 左 <= 0;
    bool 已展开 = 大窗 && 左 < 屏幕宽 * 45 / 100 &&
                  上 < 屏幕高 * 30 / 100;
    if (全屏) {
        return 工具错误(输出,
                        "Agent is fullscreen; open recents and choose float");
    }
    if (已展开) {
        yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
        if (!文档) return 工具错误(输出, "out of memory");
        yyjson_mut_val *根 = yyjson_mut_obj(文档);
        yyjson_mut_doc_set_root(文档, 根);
        yyjson_mut_obj_add_str(文档, 根, "action", "float");
        yyjson_mut_obj_add_str(文档, 根, "state", "expanded");
        yyjson_mut_obj_add_bool(文档, 根, "tapped", false);
        char 边界[64];
        snprintf(边界, sizeof(边界), "%d,%d,%d,%d", 左, 上, 右, 下);
        yyjson_mut_obj_add_strcpy(文档, 根, "bounds", 边界);
        return 返回JSON(输出, 文档);
    }
    if (!大窗) {
        return 工具错误(输出,
                        "Agent window is not in the ColorOS mini state; "
                        "use the recents float menu");
    }
    int x = 0, y = 0;
    if (右 <= 0) {
        x = 2;
        y = 上 + 窗高 / 4;
    } else if (左 >= 屏幕宽) {
        x = 屏幕宽 - 2;
        y = 上 + 窗高 / 4;
    } else {
        x = 左 + 窗宽 / 8;
        y = 上 + 窗高 / 10;
    }
    if (x < 0) x = 0;
    if (x >= 屏幕宽) x = 屏幕宽 - 1;
    if (y < 0) y = 0;
    if (y >= 屏幕高) y = 屏幕高 - 1;
    char 命令[64];
    snprintf(命令, sizeof(命令), "input tap %d %d", x, y);
    ag_error 点击错误;
    清空错误(&点击错误);
    命令结果 点击结果;
    初始化命令结果(&点击结果);
    int 点击码 = 执行设备命令(状态, 命令, 5000, 16u * 1024u, 执行,
                               &点击结果, &点击错误);
    释放命令结果(&点击结果);
    if (点击码 != AG_OK) {
        return 点击码;
    }
    struct timespec 等待 = {.tv_sec = 1, .tv_nsec = 200000000};
    nanosleep(&等待, NULL);
    int 新左 = 左, 新上 = 上, 新右 = 右, 新下 = 下;
    bool 已读 = 读取代理窗口矩形(状态, 执行,
                                 &新左, &新上, &新右, &新下);
    bool 成功 = 已读 && (新左 < 左 - 40 || 新右 < 右 - 40 ||
                          新左 < 屏幕宽 * 45 / 100);
    if (!成功) {
        int 边缘x = 左 >= 屏幕宽 ? 屏幕宽 - 2 : 2;
        int 边缘y = 屏幕高 / 2;
        snprintf(命令, sizeof(命令), "input tap %d %d", 边缘x, 边缘y);
        初始化命令结果(&点击结果);
        清空错误(&点击错误);
        点击码 = 执行设备命令(状态, 命令, 5000, 16u * 1024u, 执行,
                               &点击结果, &点击错误);
        释放命令结果(&点击结果);
        if (点击码 == AG_OK) {
            nanosleep(&等待, NULL);
            已读 = 读取代理窗口矩形(状态, 执行,
                                    &新左, &新上, &新右, &新下);
            成功 = 已读 && (新左 < 左 - 40 || 新右 < 右 - 40 ||
                              新左 < 屏幕宽 * 45 / 100);
        }
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) return 工具错误(输出, "out of memory");
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "action", "float");
    yyjson_mut_obj_add_str(文档, 根, "state", 成功 ? "expanded" : "mini");
    yyjson_mut_obj_add_bool(文档, 根, "tapped", true);
    yyjson_mut_obj_add_int(文档, 根, "x", x);
    yyjson_mut_obj_add_int(文档, 根, "y", y);
    char 前[64], 后[64];
    snprintf(前, sizeof(前), "%d,%d,%d,%d", 左, 上, 右, 下);
    snprintf(后, sizeof(后), "%d,%d,%d,%d", 新左, 新上, 新右, 新下);
    yyjson_mut_obj_add_strcpy(文档, 根, "before", 前);
    yyjson_mut_obj_add_strcpy(文档, 根, "after", 后);
    if (!成功) {
        yyjson_mut_obj_add_str(文档, 根, "hint",
            "mini window did not expand; tap its visible edge or use recents");
    }
    int 返回 = 返回JSON(输出, 文档);
    if (!成功) {
        输出->是错误 = true;
    }
    return 返回;
}

static int 设备应用工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    bool 第三方 = 取布尔参数(文档, "third_party", true);
    const char *过滤 = 取字符串参数(文档, "filter", NULL);
    int64_t 上限 = 取整数参数(文档, "limit", 100);
    if (上限 <= 0) 上限 = 100;
    if (上限 > 500) 上限 = 500;
    int 准备 = 准备后端(状态, 执行, 错误);
    if (准备 != AG_OK) {
        yyjson_doc_free(文档);
        return 准备;
    }
    if (是无障碍(状态)) {
        yyjson_mut_doc *请求 = 新无障碍请求("apps");
        if (请求) {
            yyjson_mut_val *根 = yyjson_mut_doc_get_root(请求);
            yyjson_mut_obj_add_bool(请求, 根, "third_party", 第三方);
            yyjson_mut_obj_add_int(请求, 根, "limit", 上限);
            if (过滤 && *过滤) {
                yyjson_mut_obj_add_strcpy(请求, 根, "filter", 过滤);
            }
        }
        yyjson_doc *响应 = NULL;
        int 结果码 = 无障碍执行(状态, 执行, 请求, &响应, 错误);
        if (结果码 != AG_OK) {
            const char *消息 = 错误 && 错误->消息[0]
                                   ? 错误->消息 : "app list failed";
            yyjson_doc_free(文档);
            return 工具错误(输出, "%s", 消息);
        }
        yyjson_val *根 = yyjson_doc_get_root(响应);
        yyjson_val *数组 = yyjson_obj_get(根, "packages");
        ag_buf 文本;
        初始化缓冲(&文本);
        size_t 展示 = 0;
        if (yyjson_is_arr(数组)) {
            size_t 数量 = yyjson_arr_size(数组);
            for (size_t 索引 = 0; 索引 < 数量; 索引++) {
                yyjson_val *项 = yyjson_arr_get(数组, 索引);
                if (yyjson_is_str(项)) {
                    缓冲追加格式(&文本, "%s\n", yyjson_get_str(项));
                    展示++;
                }
            }
        }
        if (展示 == 0) {
            缓冲追加字符串(&文本, "(no matching packages)\n");
        }
        缓冲追加格式(&文本, "# %lld package(s)\n",
                      (long long)JSON整数(根, "count", (int64_t)展示));
        yyjson_doc_free(响应);
        yyjson_doc_free(文档);
        工具文本(输出, 取出缓冲(&文本));
        return AG_OK;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(
        状态, 第三方 ? "pm list packages -3" : "pm list packages",
        20000, 512 * 1024, 执行, &结果, 错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 结果码;
    }
    if (结果.退出码 != 0) {
        int 返回 = 工具错误(输出, "pm list packages failed (exit %d): %s",
                            结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 返回;
    }
    ag_buf 文本;
    初始化缓冲(&文本);
    int64_t 匹配数量 = 0;
    int64_t 展示数量 = 0;
    char *游标 = 结果.标准输出.数据;
    while (游标 && *游标) {
        char *行尾 = strchr(游标, '\n');
        if (行尾) {
            *行尾 = '\0';
        }
        const char *包名 = 游标;
        if (strncmp(包名, "package:", 8) == 0) {
            包名 += 8;
        }
        while (*包名 == ' ' || *包名 == '\t') {
            包名++;
        }
        if (*包名 &&
            (!过滤 || !*过滤 || 包含忽略大小写(包名, 过滤))) {
            匹配数量++;
            if (展示数量 < 上限) {
                缓冲追加格式(&文本, "%s\n", 包名);
                展示数量++;
            }
        }
        if (!行尾) {
            break;
        }
        游标 = 行尾 + 1;
    }
    if (匹配数量 == 0) {
        缓冲追加字符串(&文本, "(no matching packages)\n");
    }
    if (匹配数量 > 展示数量) {
        缓冲追加格式(&文本, "... %lld more packages (raise limit)\n",
                      (long long)(匹配数量 - 展示数量));
    }
    缓冲追加格式(&文本, "# %lld package(s)\n", (long long)匹配数量);
    释放命令结果(&结果);
    yyjson_doc_free(文档);
    工具文本(输出, 取出缓冲(&文本));
    return AG_OK;
}

static int 设备外壳工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    if (!状态->允许外壳) {
        yyjson_doc_free(文档);
        return 工具错误(输出,
                        "device_shell is disabled by the tools.device config "
                        "(allow_shell=false)");
    }
    int 准备状态 = 准备后端(状态, 执行, 错误);
    if (准备状态 != AG_OK) {
        yyjson_doc_free(文档);
        return 准备状态;
    }
    if (是无障碍(状态)) {
        yyjson_doc_free(文档);
        return 工具错误(输出,
                        "device_shell requires adb or root; accessibility mode "
                        "has no shell. Switch explicitly with "
                        "device_backend mode=adb for shell/dumpsys/pm install, "
                        "then switch back for WebView/Compose navigation");
    }
    const char *命令 = 取字符串参数(文档, "command", NULL);
    int64_t 超时秒 = 取整数参数(文档, "timeout_sec", 30);
    bool 后台 = 取布尔参数(文档, "background", false);
    const char *日志路径 = 取字符串参数(文档, "log", NULL);
    if (!命令 || !*命令) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "device_shell requires command");
    }
    if (strlen(命令) > 设备命令长度上限) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "command exceeds %d bytes",
                        设备命令长度上限);
    }
    if (后台) {
        char 默认日志[192] = {0};
        if (!日志路径 || !*日志路径) {
            char 时间[64];
            生成时间戳(时间, sizeof(时间));
            snprintf(默认日志, sizeof(默认日志),
                     "/data/local/tmp/agent-shell-%s.log", 时间);
            日志路径 = 默认日志;
        }
        ag_buf 后台命令;
        初始化缓冲(&后台命令);
        bool 组装 = 缓冲追加字符串(
                        &后台命令,
                        "command -v setsid >/dev/null 2>&1 || "
                        "{ echo setsid_not_found; exit 127; }; "
                        "setsid sh -c ") &&
                    追加引用文本(&后台命令, 命令, false) &&
                    缓冲追加字符串(&后台命令, " </dev/null >") &&
                    追加引用文本(&后台命令, 日志路径, false) &&
                    缓冲追加字符串(
                        &后台命令,
                        " 2>&1 & echo \"pid=$!\"; printf 'log=%s\\n' ") &&
                    追加引用文本(&后台命令, 日志路径, false);
        if (!组装 || 后台命令.长度 > 设备命令长度上限) {
            释放缓冲(&后台命令);
            yyjson_doc_free(文档);
            return 工具错误(输出,
                            "background shell command exceeds %d bytes",
                            设备命令长度上限);
        }
        命令结果 后台结果;
        初始化命令结果(&后台结果);
        int 结果码 = 执行设备命令(状态, 后台命令.数据, 15000,
                                  64 * 1024, 执行, &后台结果, 错误);
        释放缓冲(&后台命令);
        if (结果码 != AG_OK) {
            释放命令结果(&后台结果);
            yyjson_doc_free(文档);
            return 结果码;
        }
        if (后台结果.退出码 != 0) {
            int 返回 = 工具错误(
                输出, "cannot start background shell (exit %d): %s",
                后台结果.退出码, 命令错误文本(&后台结果));
            释放命令结果(&后台结果);
            yyjson_doc_free(文档);
            return 返回;
        }
        yyjson_mut_doc *回包 = 新结果文档(状态);
        if (!回包) {
            释放命令结果(&后台结果);
            yyjson_doc_free(文档);
            return 工具错误(输出, "out of memory");
        }
        yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_obj_add_str(回包, 根, "action", "shell");
        yyjson_mut_obj_add_bool(回包, 根, "background", true);
        yyjson_mut_obj_add_strcpy(回包, 根, "log", 日志路径);
        yyjson_mut_obj_add_int(回包, 根, "pid", 0);
        if (后台结果.标准输出.数据) {
            const char *PID = strstr(后台结果.标准输出.数据, "pid=");
            if (PID) {
                yyjson_mut_val *PID值 =
                    yyjson_mut_obj_get(根, "pid");
                yyjson_mut_set_int(PID值, atoll(PID + 4));
            }
        }
        yyjson_mut_obj_add_str(
            回包, 根, "note",
            "the process is detached with setsid and survives the adb shell "
            "exit; poll it with device_shell command=\"tail -n 200 <log>\"");
        if (strstr(命令, "input text") && 需要Unicode(命令)) {
            yyjson_mut_obj_add_str(
                回包, 根, "hint",
                "adb 'input text' does not support non-ASCII; use device_type "
                "for Chinese text instead");
        }
        yyjson_mut_obj_add_int(回包, 根, "exit_code",
                               后台结果.退出码);
        if (后台结果.标准输出.数据) {
            yyjson_mut_obj_add_strcpy(回包, 根, "stdout",
                                      后台结果.标准输出.数据);
        }
        if (后台结果.标准错误.数据) {
            yyjson_mut_obj_add_strcpy(回包, 根, "stderr",
                                      后台结果.标准错误.数据);
        }
        释放命令结果(&后台结果);
        yyjson_doc_free(文档);
        return 返回JSON(输出, 回包);
    }
    if (超时秒 <= 0) 超时秒 = 30;
    if (超时秒 > 120) 超时秒 = 120;
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, 命令, 超时秒 * 1000, 256 * 1024,
                              执行, &结果, 错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 结果码;
    }
    清洗NUL(&结果.标准输出);
    清洗NUL(&结果.标准错误);
    yyjson_mut_doc *回包 = 新结果文档(状态);
    if (!回包) {
        释放命令结果(&结果);
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "action", "shell");
    yyjson_mut_obj_add_int(回包, 根, "exit_code", 结果.退出码);
    /* add_str 只借用指针，而下面的释放命令结果() 会释放这两个缓冲区。 */
    yyjson_mut_obj_add_strcpy(回包, 根, "stdout",
                              结果.标准输出.数据 ? 结果.标准输出.数据 : "");
    yyjson_mut_obj_add_strcpy(回包, 根, "stderr",
                              结果.标准错误.数据 ? 结果.标准错误.数据 : "");
    yyjson_mut_obj_add_bool(回包, 根, "truncated",
                            结果.输出截断 || 结果.错误截断);
    yyjson_mut_obj_add_bool(回包, 根, "timed_out", 结果.超时);
    if (strstr(命令, "input text") && 需要Unicode(命令)) {
        yyjson_mut_obj_add_str(
            回包, 根, "hint",
            "adb 'input text' does not support non-ASCII and a CJK IME may "
            "rewrite it; use device_type for Chinese text (it uses the "
            "embedded UiAutomation helper's ACTION_SET_TEXT)");
    } else if (strstr(命令, "cmd clipboard")) {
        yyjson_mut_obj_add_str(
            回包, 根, "hint",
            "cmd clipboard is not implemented on many Android builds; use "
            "device_key copy/cut/paste or the accessibility backend instead");
    }
    释放命令结果(&结果);
    yyjson_doc_free(文档);
    return 返回JSON(输出, 回包);
}

static int 设备等待工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    (void)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "wait", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    int64_t 毫秒 = 取整数参数(文档, "ms", 500);
    if (毫秒 < 0) 毫秒 = 0;
    if (毫秒 > 10000) 毫秒 = 10000;
    bool 完成 = 等待毫秒(毫秒, 执行);
    yyjson_mut_doc *回包 = 新结果文档(NULL);
    if (!回包) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "action", "wait");
    yyjson_mut_obj_add_int(回包, 根, "ms", 毫秒);
    yyjson_mut_obj_add_bool(回包, 根, "completed", 完成);
    yyjson_doc_free(文档);
    return 返回JSON(输出, 回包);
}

static int 设备点击文本工具(void *用户, const char *参数JSON,
                            ag_tool_output *输出, const ag_tool_exec *执行,
                            ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    int 虚拟显示号 = 0;
    if (取显示号参数(文档, &虚拟显示号)) {
        int 分派结果 = 分派虚拟工具((设备状态 *)用户, 执行, "tap_text", 文档,
                                    输出, 错误);
        yyjson_doc_free(文档);
        return 分派结果;
    }
    const char *文本 = 取字符串参数(文档, "text", NULL);
    const char *标识 = 取字符串参数(文档, "resource_id", NULL);
    const char *描述 = 取字符串参数(文档, "desc", NULL);
    const char *包名 = 取字符串参数(文档, "package", NULL);
    bool 精确 = 取布尔参数(文档, "exact", false);
    int64_t 序号 = 取整数参数(文档, "index", 0);
    int64_t 等待 = 取整数参数(文档, "wait_ms", 300);
    if ((!文本 || !*文本) && (!标识 || !*标识) &&
        (!描述 || !*描述)) {
        yyjson_doc_free(文档);
        return 工具错误(输出,
                        "device_tap_text requires text, resource_id, or desc");
    }
    if (序号 < 0) 序号 = 0;
    if (等待 < 0) 等待 = 0;
    if (等待 > 5000) 等待 = 5000;
    bool 走无障碍 = 界面可走无障碍(状态, 执行);
    if (!走无障碍) {
        int 准备 = 准备后端(状态, 执行, 错误);
        if (准备 != AG_OK) {
            yyjson_doc_free(文档);
            return 准备;
        }
        if (是ADB界面后端(状态)) {
            ag_buf 助手响应;
            初始化缓冲(&助手响应);
            ag_error 助手错误;
            清空错误(&助手错误);
            int 助手码 = 调用界面助手(状态, 执行, "tap_text",
                                     参数JSON ? 参数JSON : "{}",
                                     &助手响应, &助手错误);
            if (助手码 == AG_OK) {
                int 返回 = 转发界面助手结果(输出, &助手响应);
                释放缓冲(&助手响应);
                yyjson_doc_free(文档);
                return 返回;
            }
            释放缓冲(&助手响应);
        }
    }
    if (走无障碍) {
        yyjson_mut_doc *请求 = 新无障碍请求("tap_text");
        if (请求) {
            yyjson_mut_val *根 = yyjson_mut_doc_get_root(请求);
            if (文本) yyjson_mut_obj_add_strcpy(请求, 根, "text", 文本);
            if (标识) {
                yyjson_mut_obj_add_strcpy(请求, 根, "resource_id", 标识);
            }
            if (描述) yyjson_mut_obj_add_strcpy(请求, 根, "desc", 描述);
            if (包名) yyjson_mut_obj_add_strcpy(请求, 根, "package", 包名);
            yyjson_mut_obj_add_bool(请求, 根, "exact", 精确);
            yyjson_mut_obj_add_int(请求, 根, "index", 序号);
        }
        yyjson_doc_free(文档);
        return 无障碍动作(状态, 执行, 请求, 等待, 输出, 错误);
    }
    界面树 树;
    char 焦点[512];
    int 结果码 = 获取界面树(状态, 执行, &树, 焦点, sizeof(焦点), NULL, 错误);
    if (结果码 != AG_OK) {
        const char *消息 = 错误 && 错误->消息[0] ? 错误->消息 : "ui dump failed";
        yyjson_doc_free(文档);
        return 工具错误(输出, "%s", 消息);
    }
    int 匹配 = -1;
    int64_t 已匹配 = 0;
    /* 先精确匹配，避免点“搜索”时命中“清除搜索”。 */
    匹配 = 查找界面节点(&树, 文本, 标识, 描述, 包名, true, 序号,
                        &已匹配);
    if (匹配 < 0 && !精确) {
        已匹配 = 0;
        匹配 = 查找界面节点(&树, 文本, 标识, 描述, 包名, false, 序号,
                            &已匹配);
    }
    if (匹配 < 0) {
        ag_buf 提示;
        初始化缓冲(&提示);
        缓冲追加字符串(&提示, "no matching node");
        if (已匹配 > 0) {
            缓冲追加格式(&提示, " (only %lld match(es), index out of range)",
                          (long long)已匹配);
        }
        缓冲追加字符串(&提示, "; candidates: ");
        int 展示 = 0;
        for (size_t 索引 = 0; 索引 < 树.数量 && 展示 < 8; 索引++) {
            const 界面节点 *节点 = &树.节点[索引];
            if (!节点->文本[0] && !节点->描述[0]) {
                continue;
            }
            if (展示 > 0) {
                缓冲追加字符串(&提示, " | ");
            }
            转义输出文本(&提示, 节点->文本[0] ? 节点->文本 : 节点->描述);
            展示++;
        }
        if (展示 == 0) {
            缓冲追加字符串(&提示, "(no text nodes; use device_ui)");
        }
        释放界面树(&树);
        yyjson_doc_free(文档);
        int 返回 = 工具错误(输出, "%s", 提示.数据);
        释放缓冲(&提示);
        return 返回;
    }
    int 目标 = 可点击祖先(&树, 匹配);
    if (目标 < 0) {
        目标 = 匹配;
    }
    const 界面节点 *节点 = &树.节点[目标];
    if (节点->右 <= 节点->左 || 节点->下 <= 节点->上) {
        释放界面树(&树);
        yyjson_doc_free(文档);
        return 工具错误(输出, "matched node has empty bounds");
    }
    /* 先复制节点字段：点击等待期间界面可能变化，回执不能依赖旧节点
     * 内存，否则会输出 NUL/垃圾文本。 */
    char 类名副本[256];
    char 文本副本[256];
    char 描述副本[160];
    char 标识副本[192];
    复制字符串(类名副本, 节点->类名, sizeof(类名副本));
    复制字符串(文本副本, 节点->文本, sizeof(文本副本));
    复制字符串(描述副本, 节点->描述, sizeof(描述副本));
    复制字符串(标识副本, 节点->标识, sizeof(标识副本));
    int64_t x = (节点->左 + 节点->右) / 2;
    int64_t y = (节点->上 + 节点->下) / 2;
    char 命令[128];
    snprintf(命令, sizeof(命令), "input tap %lld %lld",
             (long long)x, (long long)y);
    命令结果 结果;
    初始化命令结果(&结果);
    结果码 = 执行设备命令(状态, 命令, 15000, 64 * 1024, 执行, &结果,
                          错误);
    if (结果码 != AG_OK) {
        释放命令结果(&结果);
        释放界面树(&树);
        yyjson_doc_free(文档);
        return 结果码;
    }
    if (结果.退出码 != 0) {
        int 返回 = 工具错误(输出, "tap failed (exit %d): %s",
                            结果.退出码, 命令错误文本(&结果));
        释放命令结果(&结果);
        释放界面树(&树);
        yyjson_doc_free(文档);
        return 返回;
    }
    if (!等待毫秒(等待, 执行)) {
        释放命令结果(&结果);
        释放界面树(&树);
        yyjson_doc_free(文档);
        return 工具错误(输出, "cancelled after tap");
    }
    yyjson_mut_doc *回包 = 新界面结果文档(状态);
    if (!回包) {
        释放命令结果(&结果);
        释放界面树(&树);
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_str(回包, 根, "action", "tap_text");
    yyjson_mut_obj_add_int(回包, 根, "x", x);
    yyjson_mut_obj_add_int(回包, 根, "y", y);
    yyjson_mut_obj_add_bool(回包, 根, "clicked", true);
    yyjson_mut_obj_add_str(回包, 根, "method", "input tap");
    yyjson_mut_obj_add_strcpy(回包, 根, "class", 类名副本);
    yyjson_mut_obj_add_strcpy(回包, 根, "text", 文本副本);
    yyjson_mut_obj_add_strcpy(回包, 根, "desc", 描述副本);
    yyjson_mut_obj_add_strcpy(回包, 根, "resource_id", 标识副本);
    yyjson_mut_obj_add_strcpy(回包, 根, "focus", 焦点);
    释放命令结果(&结果);
    释放界面树(&树);
    yyjson_doc_free(文档);
    return 返回JSON(输出, 回包);
}

/* ---------------------------- 注册 ---------------------------- */

static const ag_tool_spec 后端规格 = {
    .名称 = "device_backend",
    .描述 = "选择并启用设备控制后端：adb、root 或关闭。root 需要 root "
            "宿主/su；adb 需要已授权的 adb 连接。设备控制不再使用无障碍。"
            "mode=off 保留选择但停用所有设备工具，直到用户重新打开开关。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{\"mode\":{\"type\":\"string\","
        "\"enum\":[\"accessibility\",\"adb\",\"root\",\"off\"]}},"
        "\"required\":[\"mode\"],\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static const ag_tool_spec 信息规格 = {
    .名称 = "device_info",
    .描述 = "显示 Android 设备型号、版本、屏幕尺寸、密度、当前焦点、电池"
            "和当前 Activity。选择坐标前先调用。",
    .参数JSON = "{\"type\":\"object\",\"properties\":{},"
                "\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
};

static const ag_tool_spec 截屏规格 = {
    .名称 = "device_screenshot",
    .描述 = "把手机屏幕截成工作区里的 PNG，返回路径、大小和尺寸。要文本"
            "视图请用 device_ui。WebView/自绘页面没有可读节点时，设 "
            "attach=true 把 PNG 作为视觉上下文附到下一次模型请求（仅支持"
            "图片输入的模型）。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"name\":{\"type\":\"string\",\"description\":\"可选文件名前缀\"},"
        "\"attach\":{\"type\":\"boolean\",\"description\":\"把 PNG 作为视觉"
        "上下文附到下一次模型请求；用于自绘/画布页面\"}},"
        "\"additionalProperties\":false}",
    /* 截图会写工作区并可能删除缓存文件，不能声明为纯只读。 */
    .只读 = false,
    .需要授权 = false,
    .工作区工具 = true,
    .可附加媒体 = true,
};

static const ag_tool_spec 界面规格 = {
    .名称 = "device_ui",
    .描述 = "把当前 Android 无障碍层级转成紧凑文本，包含 class、text、"
            "content-desc、resource-id、bounds 和状态标记。所有可读窗口都会"
            "列出（Agent 浮窗和背后的应用），每个窗口以 # window 开头。点"
            "bounds 中心，或直接用 device_tap_text。窗口是自绘且没有可读"
            "文本时，用 device_screenshot attach=true 做视觉定位。回执还会"
            "报告 possible_captcha 和 webview；遇到可见验证滑块，从截图读"
            "滑块位置，用慢速多段 device_swipe 拖动；自绘验证一直拒绝合成"
            "输入时请让用户手动完成。列表项可能带 row=N（1 基），容器带 "
            "collection rows=M，用它们跟踪长列表滚动位置，不要靠重叠文本猜。"
            "通常耗时 1-2 秒。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"format\":{\"type\":\"string\",\"enum\":[\"text\",\"xml\"],"
        "\"description\":\"默认 text；xml 仅用于调试\"},"
        "\"all\":{\"type\":\"boolean\",\"description\":\"包含没有文本的结构"
        "节点\"},"
        "\"max_nodes\":{\"type\":\"integer\",\"description\":\"默认 300，"
        "最大 2000\"},"
        "\"package\":{\"type\":\"string\",\"description\":\"只输出这个包的"
        "窗口，例如浮窗背后的应用\"},"
        "\"wait_ms\":{\"type\":\"integer\",\"description\":\"dump 前等待；"
        "默认 400ms，最大 10000\"}},"
        "\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
};

static const ag_tool_spec 点击规格 = {
    .名称 = "device_tap",
    .描述 = "按物理像素点击屏幕坐标。坐标从 device_ui 的 bounds 取中心。"
            "目标有文字时优先用 device_tap_text。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"x\":{\"type\":\"integer\"},\"y\":{\"type\":\"integer\"},"
        "\"wait_ms\":{\"type\":\"integer\",\"description\":\"点击后等待，"
        "最大 5000\"}},\"required\":[\"x\",\"y\"],"
        "\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static const ag_tool_spec 点击文本规格 = {
    .名称 = "device_tap_text",
    .描述 = "读取 UI，找到匹配 text、content-desc 或 resource-id 的屏幕节点，"
            "点击它可点击的祖先（或它自己）。先试精确匹配再试子串，点"
            "“搜索”不会误中“清除搜索”；exact=true 只接受精确匹配。坐标在"
            "屏幕外的节点会跳过。回执带 matched_bounds、target_bounds、"
            "coord_source 和 occluded_by；目标被更高层窗口盖住且 "
            "ACTION_CLICK 失败时返回 occluded，不会盲点错窗口。多个节点"
            "相似时用 resource_id 或 index。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"text\":{\"type\":\"string\",\"description\":\"可见文本或 "
        "content-desc；先精确匹配再子串\"},"
        "\"resource_id\":{\"type\":\"string\",\"description\":\"资源 id 或"
        "它的后缀，例如 title\"},"
        "\"desc\":{\"type\":\"string\"},"
        "\"package\":{\"type\":\"string\",\"description\":\"只搜这个窗口包，"
        "例如浮窗背后的应用\"},"
        "\"exact\":{\"type\":\"boolean\",\"description\":\"只接受精确匹配"
        "（默认 false 也会先试精确）\"},"
        "\"index\":{\"type\":\"integer\",\"description\":\"第几个匹配，"
        "从 0 开始\"},"
        "\"wait_ms\":{\"type\":\"integer\",\"description\":\"点击后等待\"}},"
        "\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static const ag_tool_spec 长按规格 = {
    .名称 = "device_long_press",
    .描述 = "在屏幕坐标上原地按住，实现长按。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"x\":{\"type\":\"integer\"},\"y\":{\"type\":\"integer\"},"
        "\"duration_ms\":{\"type\":\"integer\",\"description\":\"默认 800，"
        "最大 10000\"},\"wait_ms\":{\"type\":\"integer\"}},"
        "\"required\":[\"x\",\"y\"],\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static const ag_tool_spec 滑动规格 = {
    .名称 = "device_swipe",
    .描述 = "按物理像素从 (x1,y1) 滑到 (x2,y2)，或用 points 传多段路径"
            "（L 形手势）加 hold_ms 在终点按住（系统最近任务/浮窗手势）。"
            "滚动列表请用 device_scroll：列表顶部/底部的大幅滑动可能触发"
            "下拉刷新或系统手势。可见验证滑块从 device_screenshot 读滑块"
            "位置，沿轨道传多个点，duration_ms 800-1500、hold_ms 约 200。"
            "多段路径和 hold_ms 需要无障碍或 UiAutomation 助手后端。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"x1\":{\"type\":\"integer\"},\"y1\":{\"type\":\"integer\"},"
        "\"x2\":{\"type\":\"integer\"},\"y2\":{\"type\":\"integer\"},"
        "\"points\":{\"type\":\"array\",\"description\":\"2..16 个点，每个 "
        "[x,y] 或 {\\\"x\\\":..,\\\"y\\\":..}；覆盖 x1..y2\","
        "\"items\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"},"
        "\"minItems\":2,\"maxItems\":2}},"
        "\"hold_ms\":{\"type\":\"integer\",\"description\":\"滑动结束后在"
        "最后一点按住 0..5000，例如上滑后停留看最近任务\"},"
        "\"duration_ms\":{\"type\":\"integer\",\"description\":\"移动时间，"
        "默认 300；不含 hold_ms\"},"
        "\"wait_ms\":{\"type\":\"integer\"}},"
        "\"anyOf\":[{\"required\":[\"x1\",\"y1\",\"x2\",\"y2\"]},"
        "{\"required\":[\"points\"]}],"
        "\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static const ag_tool_spec 滚动规格 = {
    .名称 = "device_scroll",
    .描述 = "滚动列表。优先对可滚动节点用语义 ACTION_SCROLL（避免下拉"
            "刷新），失败后退回从窗口边缘内缩的短手势。direction=up 表示"
            "手指上滑/看下面内容；direction=down 表示手指下滑/看前面内容，"
            "在列表顶部可能触发下拉刷新。列表场景优先用它而不是 "
            "device_swipe。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"direction\":{\"type\":\"string\",\"enum\":[\"up\",\"down\",\"left\","
        "\"right\"]},"
        "\"package\":{\"type\":\"string\",\"description\":\"可选窗口包；默认"
        "先聚焦应用再最大应用窗口\"},"
        "\"percent\":{\"type\":\"integer\",\"description\":\"手势距离 "
        "10..90，默认 45；对刷新敏感的列表用小一点\"},"
        "\"duration_ms\":{\"type\":\"integer\"},"
        "\"wait_ms\":{\"type\":\"integer\"}},\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static const ag_tool_spec 输入规格 = {
    .名称 = "device_type",
    .描述 = "向当前聚焦的输入框写入文本。无障碍后端用 ACTION_SET_TEXT。"
            "adb/root 模式完全自洽：先试内嵌 UiAutomation 助手（通过 "
            "run-as、外部私有目录或内嵌 base64 写入 /data/local/tmp 部署）；"
            "失败后用 App 自带的零界面 IME 桥（ime enable/set + "
            "ADB_INPUT_TEXT 广播），通过 InputConnection 提交任意 Unicode。"
            "helper_error/ime_error 分别报告两条路的失败原因；adb 模式"
            "不会把文本输入转给无障碍。input_backend=auto 先助手再 IME，"
            "uiautomation 强制助手，ime 强制 IME 桥。只有 ASCII 才回退到 "
            "input text/ADBKeyboard。replace=true 替换整个输入框，"
            "clear=true（或 replace=true 加空文本）清空，submit=true 写完后"
            "按回车。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"text\":{\"type\":\"string\"},"
        "\"replace\":{\"type\":\"boolean\",\"description\":\"替换整个输入框，"
        "而不是追加\"},"
        "\"clear\":{\"type\":\"boolean\",\"description\":\"清空输入框；等价于 "
        "replace=true 加空文本\"},"
        "\"submit\":{\"type\":\"boolean\"},"
        "\"input_backend\":{\"type\":\"string\",\"enum\":[\"auto\","
        "\"uiautomation\",\"ime\"],\"description\":\"auto 先试 UiAutomation "
        "助手再试 App 自带 IME 桥；ime 强制 IME 桥\"},"
        "\"x\":{\"type\":\"integer\"},\"y\":{\"type\":\"integer\"},"
        "\"wait_ms\":{\"type\":\"integer\",\"description\":\"聚焦输入框后"
        "等待的毫秒数\"}},\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static const ag_tool_spec 按键规格 = {
    .名称 = "device_key",
    .描述 = "按名称发送 Android 按键（home、back、recents、enter、delete、"
            "select_all、copy、cut、paste、space、tab、volume_up、power 等）"
            "或数字 keycode。输入框拒绝 device_type 时，可先从别的应用复制"
            "文本再 paste；copy/cut/paste 映射到无障碍 ACTION_COPY/CUT/"
            "PASTE，UIAutomation 助手或裸 keyevent 也能用。count 真正重复"
            "执行（delete 先删除当前选区，再按剩余次数逐字符删除）。"
            "select_all 用 ACTION_SET_SELECTION 并回读选区；纯 adb 回退 "
            "Ctrl+A，之后的 delete 会删除整个选区。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"key\":{\"type\":[\"string\",\"integer\"]},"
        "\"count\":{\"type\":\"integer\",\"description\":\"重复 1..20 次\"},"
        "\"wait_ms\":{\"type\":\"integer\"}},\"required\":[\"key\"],"
        "\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static const ag_tool_spec 打开规格 = {
    .名称 = "device_open",
    .描述 = "按包名启动应用（可指定 activity）或打开 URL。Agent 在浮窗中"
            "时用独立任务和全屏 launch bounds，避免目标应用顶掉 Agent 会话。"
            "启动后用 device_ui 检查屏幕。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"package\":{\"type\":\"string\"},"
        "\"activity\":{\"type\":\"string\",\"description\":\"可选 activity，"
        "例如 .ui.MainActivity\"},"
        "\"url\":{\"type\":\"string\"},"
        "\"fresh\":{\"type\":\"boolean\",\"description\":\"虚拟屏上请求独立任务，"
        "不优先搬运物理屏已有任务\"},"
        "\"wait_ms\":{\"type\":\"integer\"}},\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static const ag_tool_spec 浮窗规格 = {
    .名称 = "device_float",
    .描述 = "展开 ColorOS 迷你浮窗 Agent：点击迷你窗本身。坐标手势把 "
            "Agent 缩到右上角/边缘小窗，或它藏在屏幕边缘时用。它点的是"
            "系统迷你窗，不是 Android freeform，所以布局和缩放比例正确。"
            "无障碍和 ADB/root 模式都支持 ColorOS/realme UI。",
    .参数JSON = "{\"type\":\"object\",\"properties\":{},"
                "\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static const ag_tool_spec 应用规格 = {
    .名称 = "device_apps",
    .描述 = "列出已安装应用包名，可按关键字过滤。third_party=false 时"
            "包含系统应用。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"third_party\":{\"type\":\"boolean\",\"description\":\"默认 true\"},"
        "\"filter\":{\"type\":\"string\"},"
        "\"limit\":{\"type\":\"integer\",\"description\":\"默认 100，"
        "最大 500\"}},\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
};

static const ag_tool_spec 外壳规格 = {
    .名称 = "device_shell",
    .描述 = "通过 adb 或 root su 在手机上执行 shell 命令，用于调试和其他"
            "工具未覆盖的能力。background=true 用 setsid 脱离 adb shell "
            "运行长任务，回执返回 pid 和日志路径，进程在 adb shell 退出后"
            "仍存活；之后用普通 device_shell 轮询 tail 日志。adb 的 "
            "'input text' 不支持非 ASCII，还可能被中文输入法改写；中文输入"
            "请用 device_type。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"command\":{\"type\":\"string\"},"
        "\"timeout_sec\":{\"type\":\"integer\",\"description\":\"默认 30 秒，"
        "最大 120 秒；background=true 时忽略\"},"
        "\"background\":{\"type\":\"boolean\",\"description\":\"用 setsid "
        "脱离 shell，返回 pid/日志而不等待\"},"
        "\"log\":{\"type\":\"string\",\"description\":\"后台日志路径；默认 "
        "/data/local/tmp/agent-shell-<timestamp>.log\"}},"
        "\"required\":[\"command\"],\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
    .破坏性 = true,
};

static const ag_tool_spec 系统规格 = {
    .名称 = "device_system",
    .描述 = "用普通 App 权限直接调用系统能力，不需要 root/ADB："
            "音量读写/调整、新增闹钟、新增计时器、日历日程列出/新增/修改/"
            "删除。音量、闹钟、日历都不打开界面；日历第一次用需要调用 "
            "calendar_request，让用户授权 READ_CALENDAR/WRITE_CALENDAR。"
            "dial/sms_compose/settings_open 是公开 Intent，会打开系统界面。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"action\":{\"type\":\"string\",\"enum\":[\"volume_get\","
        "\"volume_set\",\"volume_adjust\",\"alarm_set\",\"timer_set\","
        "\"calendar_request\",\"calendar_list\",\"calendar_events\","
        "\"calendar_add\",\"calendar_update\",\"calendar_delete\","
        "\"dial\",\"sms_compose\",\"settings_open\"]},"
        "\"stream\":{\"type\":\"string\",\"enum\":[\"music\",\"alarm\","
        "\"notification\",\"ring\",\"system\"]},"
        "\"level\":{\"type\":\"integer\"},"
        "\"percent\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100},"
        "\"direction\":{\"type\":\"string\",\"enum\":[\"up\",\"down\"]},"
        "\"hour\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":23},"
        "\"minute\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":59},"
        "\"days\":{\"type\":\"array\",\"items\":{\"type\":\"integer\","
        "\"minimum\":1,\"maximum\":7}},"
        "\"message\":{\"type\":\"string\"},"
        "\"skip_ui\":{\"type\":\"boolean\"},"
        "\"vibrate\":{\"type\":\"boolean\"},"
        "\"seconds\":{\"type\":\"integer\",\"minimum\":1},"
        "\"calendar_id\":{\"type\":\"integer\"},"
        "\"event_id\":{\"type\":\"integer\"},"
        "\"title\":{\"type\":\"string\"},"
        "\"description\":{\"type\":\"string\"},"
        "\"location\":{\"type\":\"string\"},"
        "\"begin_ms\":{\"type\":\"integer\"},"
        "\"end_ms\":{\"type\":\"integer\"},"
        "\"timezone\":{\"type\":\"string\"},"
        "\"all_day\":{\"type\":\"boolean\"},"
        "\"reminder_minutes\":{\"type\":\"integer\",\"minimum\":0},"
        "\"number\":{\"type\":\"string\"},"
        "\"body\":{\"type\":\"string\"},"
        "\"page\":{\"type\":\"string\",\"enum\":[\"settings\",\"wifi\","
        "\"bluetooth\",\"apps\",\"notifications\",\"accessibility\","
        "\"sound\",\"display\",\"battery\"]}},"
        "\"required\":[\"action\"],\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = false,
    .破坏性 = false,
};

static const ag_tool_spec 等待规格 = {
    .名称 = "device_wait",
    .描述 = "等待手机 UI 稳定（最多 10 秒）。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"display\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"屏幕 id：0/省略=物理屏；虚拟屏 id 来自 device_virtual open\"},"
        "\"ms\":{\"type\":\"integer\",\"description\":\"默认 500，"
        "最大 10000\"}},\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
};

static const ag_tool_spec 音频规格 = {
    .名称 = "device_audio",
    .描述 = "回忆更早的听觉区间：把 since_ms 之后的声音段保存成 WAV。"
            "当前请求到上一请求之间的声音已经自动附加到模型请求，不需要"
            "再调用本工具；只在需要回听更早区间时使用。mic 需要打开"
            "“环境声音（听觉）”并授予 RECORD_AUDIO；system 需要打开“系统声音”"
            "并完成 MediaProjection 授权。attach=true 会把音频附件附加到下一次"
            "模型请求。仅 OpenAI 兼容的 input_audio 端点支持音频；Anthropic "
            "不接受音频。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"source\":{\"type\":\"string\",\"enum\":[\"mic\",\"system\"],"
        "\"default\":\"mic\"},"
        "\"since_ms\":{\"type\":\"integer\",\"minimum\":0,"
        "\"description\":\"只取这个时间之后的声音段；省略时使用上一次模型请求边界。\"},"
        "\"attach\":{\"type\":\"boolean\",\"default\":false,"
        "\"description\":\"把 WAV 附加到下一次模型请求。\"}},"
        "\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
    .可附加媒体 = true,
};

static const ag_tool_spec 声音输出规格 = {
    .名称 = "device_play_sound",
    .描述 = "在手机上播放声音（媒体音量）：source=tone 生成提示音，"
            "source=file 播放设备上可访问的本地音频文件；action=stop 停止"
            "本工具启动的播放。不依赖无障碍、ADB 或 root。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"action\":{\"type\":\"string\",\"enum\":[\"play\",\"stop\"],"
        "\"default\":\"play\"},"
        "\"source\":{\"type\":\"string\",\"enum\":[\"tone\",\"file\"],"
        "\"default\":\"tone\"},"
        "\"frequency_hz\":{\"type\":\"integer\",\"minimum\":100,"
        "\"maximum\":12000,\"default\":880},"
        "\"duration_ms\":{\"type\":\"integer\",\"minimum\":50,"
        "\"maximum\":10000,\"default\":400},"
        "\"volume\":{\"type\":\"number\",\"minimum\":0,\"maximum\":1,"
        "\"default\":0.7},"
        "\"path\":{\"type\":\"string\",\"description\":"
        "\"source=file 时设备上可访问的音频文件路径\"}},"
        "\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = false,
};

static const ag_tool_spec 虚拟屏幕规格 = {
    .名称 = "device_virtual",
    .描述 = "管理独立虚拟屏幕的生命周期：open 创建，state 查询，return 把"
            "虚拟屏上的应用任务搬回物理屏并释放，close 直接释放。创建后用"
            "现有的 device_ui/device_screenshot/device_tap/device_swipe/"
            "device_long_press/device_type/device_key/device_open/"
            "device_tap_text/device_wait 工具，并设置 display=<id> 操作该"
            "屏幕；控制应用时优先虚拟屏，任务完成后调用 return 把结果应用"
            "交还物理屏。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"action\":{\"type\":\"string\",\"enum\":[\"open\","
        "\"close\",\"state\",\"return\"],\"default\":\"state\"},"
        "\"width\":{\"type\":\"integer\",\"minimum\":320,"
        "\"maximum\":2400},"
        "\"height\":{\"type\":\"integer\",\"minimum\":320,"
        "\"maximum\":3200},"
        "\"density\":{\"type\":\"integer\",\"minimum\":120,"
        "\"maximum\":640}"
        "},\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = false,
};

static char *ADB状态JSON(const 设备状态 *状态)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "auth",
                             状态->ADB认证[0] ? 状态->ADB认证
                                               : "classic");
    yyjson_mut_obj_add_bool(文档, 根, "paired",
                            状态->ADB无线已配对);
    yyjson_mut_obj_add_strcpy(文档, 根, "host",
                             状态->ADB无线主机[0]
                                 ? 状态->ADB无线主机
                                 : "127.0.0.1");
    yyjson_mut_obj_add_int(文档, 根, "port", 状态->ADB无线端口);
    yyjson_mut_obj_add_strcpy(文档, 根, "guid", 状态->ADB设备GUID);
    yyjson_mut_obj_add_strcpy(文档, 根, "backend",
                             状态->实际后端[0] ? 状态->实际后端 : "none");
    yyjson_mut_obj_add_bool(文档, 根, "ready", 状态->已准备);
    yyjson_mut_obj_add_bool(文档, 根, "enabled", 状态->已启用);
    yyjson_mut_obj_add_int(文档, 根, "classic_port", 状态->ADB端口);
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, 0, &长度);
    yyjson_mut_doc_free(文档);
    return 文本;
}

static const ag_tool_spec ADB状态规格 = {
    .名称 = "device_adb_status",
    .描述 = "报告当前 ADB 授权模式（经典或无线）以及保存的无线配对端点。",
    .参数JSON = "{\"type\":\"object\",\"properties\":{},"
                "\"additionalProperties\":false}",
    /* 会同步无线端口并回写 adb_wireless.json，不是纯只读。 */
    .只读 = false,
    .需要授权 = false,
};

static int 设备ADB状态工具(void *用户, const char *参数JSON,
                           ag_tool_output *输出, const ag_tool_exec *执行,
                           ag_error *错误)
{
    (void)参数JSON;
    (void)执行;
    (void)错误;
    设备状态 *状态 = (设备状态 *)用户;
    刷新无线配对状态(状态);
    同步无线端口(状态);
    char *文本 = ADB状态JSON(状态);
    if (!文本) {
        return 工具错误(输出, "out of memory");
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static const ag_tool_spec ADB配置规格 = {
    .名称 = "device_adb_config",
    .描述 = "选择 ADB 授权方式：classic（明文 TCP + RSA 认证）或 wireless"
            "（Android 11 TLS 配对）。action=discover 通过 mDNS 刷新无线"
            "连接端口；action=set_port 更新已配对端点（可带 host）；"
            "action=forget 清除已保存的配对。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"auth\":{\"type\":\"string\",\"enum\":[\"classic\",\"wireless\"]},"
        "\"action\":{\"type\":\"string\",\"enum\":[\"set\",\"discover\","
        "\"set_port\",\"forget\"]},"
        "\"host\":{\"type\":\"string\"},"
        "\"port\":{\"type\":\"integer\"}},"
        "\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static int 设备ADB配置工具(void *用户, const char *参数JSON,
                           ag_tool_output *输出, const ag_tool_exec *执行,
                           ag_error *错误)
{
    (void)执行;
    设备状态 *状态 = (设备状态 *)用户;
    刷新无线配对状态(状态);
    同步无线端口(状态);
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    char 动作副本[32];
    char 认证副本[32];
    char 主机副本[128] = {0};
    复制字符串(动作副本, 取字符串参数(文档, "action", "set"),
                sizeof(动作副本));
    const char *认证值 = 取字符串参数(文档, "auth", NULL);
    if (认证值) {
        复制字符串(认证副本, 认证值, sizeof(认证副本));
    } else {
        认证副本[0] = '\0';
    }
    const char *主机值 = 取字符串参数(文档, "host", NULL);
    if (主机值 && *主机值) {
        复制字符串(主机副本, 主机值, sizeof(主机副本));
    }
    int64_t 指定端口 = 取整数参数(文档, "port", 0);
    yyjson_doc_free(文档);
    const char *动作 = 动作副本;
    const char *认证 = 认证副本[0] ? 认证副本 : NULL;
    const char *指定主机 = 主机副本[0] ? 主机副本 : NULL;

    adb无线配置 无线;
    清空错误(错误);
    int 结果码 = adb读取无线配置(状态->ADB密钥, &无线, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    if (!无线.已配置 && 状态->ADB无线已配对) {
        无线.已配置 = true;
        复制字符串(无线.主机, 状态->ADB无线主机, sizeof(无线.主机));
        无线.端口 = 状态->ADB无线端口;
        复制字符串(无线.设备GUID, 状态->ADB设备GUID,
                    sizeof(无线.设备GUID));
    }
    bool 需要写入 = false;
    bool 端点已变更 = false;
    if (strcmp(动作, "forget") == 0) {
        bool 原无线 = strcmp(状态->ADB认证, "wireless") == 0 ||
                      strcmp(无线.授权, "wireless") == 0;
        无线.已配置 = false;
        无线.端口 = 0;
        无线.设备GUID[0] = '\0';
        复制字符串(无线.授权, 原无线 ? "wireless" : "classic",
                    sizeof(无线.授权));
        需要写入 = true;
    } else if (strcmp(动作, "set_port") == 0) {
        if (!无线.已配置) {
            /* mDNS 的 connect 服务在未配对时也会广播；set_port 不能把它
             * 变成“已配对”，否则删除配对后会被系统发现结果复活。 */
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "wireless adb is not paired yet; pair it first");
            return AG_ERR_UNSUPPORTED;
        }
        if (指定端口 <= 0 || 指定端口 > 65535) {
            设置错误(错误, AG_ERR_INVALID, "invalid adb port");
            return AG_ERR_INVALID;
        }
        无线.已配置 = true;
        无线.端口 = (int)指定端口;
        端点已变更 = 状态->ADB无线端口 != (int)指定端口;
        if (指定主机 && 是无线本机主机(指定主机)) {
            复制字符串(无线.主机, "127.0.0.1", sizeof(无线.主机));
        } else if (指定主机) {
            复制字符串(无线.主机, 指定主机, sizeof(无线.主机));
        }
        if (!无线.主机[0]) {
            复制字符串(无线.主机, "127.0.0.1", sizeof(无线.主机));
        }
        if (strcmp(无线.主机, 状态->ADB无线主机) != 0) {
            端点已变更 = true;
        }
        复制字符串(无线.授权, "wireless", sizeof(无线.授权));
        需要写入 = true;
    } else if (strcmp(动作, "offline") == 0) {
        /* 系统无线调试已关闭：保留配对信息，只把运行时后端标记为未连接。 */
        状态->已准备 = false;
        状态->实际后端[0] = '\0';
    } else if (strcmp(动作, "discover") == 0) {
        if (!无线.已配置) {
            状态->已准备 = false;
            状态->ADB无线已配对 = false;
            状态->ADB无线端口 = 0;
            adb客户端关闭连接(&状态->内置ADB);
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "wireless adb is not paired yet; pair it first");
            return AG_ERR_UNSUPPORTED;
        }
        int 属性端口 = adb系统无线端口();
        int 端口 = 属性端口;
        char 实例[256];
        bool 本机 = !无线.主机[0] ||
                    strcmp(无线.主机, "127.0.0.1") == 0 ||
                    strcmp(无线.主机, "localhost") == 0;
        int 发现码 = AG_OK;
        /* 系统属性已经有当前 TLS 端口时直接使用；mDNS 会固定等 6 秒，
         * 无线调试刚打开时没必要把用户卡在这里。 */
        if (端口 <= 0 || 端口 > 65535) {
            发现码 = 本机
                         ? adb发现本机端口(adb连接服务类型, 6000, &端口,
                                          实例, sizeof(实例), 错误)
                         : adb发现端口(adb连接服务类型, 6000, &端口,
                                      实例, sizeof(实例), 错误);
        }
        if (端口 <= 0 && 属性端口 > 0 && 属性端口 <= 65535) {
            端口 = 属性端口;
        }
        if (端口 <= 0 && 发现码 != AG_OK) {
            return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
        }
        if (!验证无线端口(状态, 端口)) {
            设置错误(错误, AG_ERR_IO,
                    "discovered wireless port %d is not reachable with the "
                    "paired key; the system may have changed its connect port",
                    端口);
            return AG_ERR_IO;
        }
        无线.端口 = 端口;
        if (!无线.主机[0]) {
            复制字符串(无线.主机, "127.0.0.1", sizeof(无线.主机));
        }
        复制字符串(无线.授权, "wireless", sizeof(无线.授权));
        需要写入 = true;
    } else if (认证) {
        if (strcmp(认证, "classic") == 0) {
            复制字符串(无线.授权, "classic", sizeof(无线.授权));
            需要写入 = true;
        } else if (strcmp(认证, "wireless") == 0) {
            if (!无线.已配置) {
                设置错误(错误, AG_ERR_UNSUPPORTED,
                        "wireless adb is not paired yet; use "
                        "device_adb_pair with the pairing code first");
                return AG_ERR_UNSUPPORTED;
            }
            if (无线.端口 <= 0 || 无线.端口 > 65535) {
                设置错误(错误, AG_ERR_UNSUPPORTED,
                        "wireless adb paired but the connect port is missing; "
                        "turn Wireless debugging on and re-pair");
                return AG_ERR_UNSUPPORTED;
            }
            复制字符串(无线.授权, "wireless", sizeof(无线.授权));
            需要写入 = true;
        } else {
            设置错误(错误, AG_ERR_INVALID,
                    "auth must be classic or wireless");
            return AG_ERR_INVALID;
        }
    } else {
        设置错误(错误, AG_ERR_INVALID,
                "missing auth; use classic or wireless");
        return AG_ERR_INVALID;
    }
    if (需要写入) {
        结果码 = adb写入无线配置(状态->ADB密钥, &无线, 错误);
        if (结果码 != AG_OK) {
            return 结果码;
        }
    }
    状态->ADB无线已配对 = 无线.已配置;
    复制字符串(状态->ADB认证, 无线.授权, sizeof(状态->ADB认证));
    复制字符串(状态->ADB无线主机,
                无线.主机[0] ? 无线.主机 : "127.0.0.1",
                sizeof(状态->ADB无线主机));
    状态->ADB无线端口 = 无线.端口;
    复制字符串(状态->ADB设备GUID, 无线.设备GUID,
                sizeof(状态->ADB设备GUID));
    状态->已准备 = false;
    if (端点已变更) {
        /* 新端口可能刚由 NsdManager 发现；不要复用旧 TLS transport。 */
        停止原始输入线程(状态);
        adb客户端关闭连接(&状态->内置ADB);
    }
    if (strcmp(动作, "forget") == 0) {
        adb客户端关闭连接(&状态->内置ADB);
    }
    char *文本 = ADB状态JSON(状态);
    if (!文本) {
        return 工具错误(输出, "out of memory");
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static const ag_tool_spec ADB配对规格 = {
    .名称 = "device_adb_pair",
    .描述 = "配对 Android 11 无线调试。打开“无线调试 > 使用配对码配对"
            "设备”，然后传入 6 位配对码。host/pair_port/connect_port 可选，"
            "省略时通过 mDNS 自动发现。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"code\":{\"type\":\"string\"},"
        "\"host\":{\"type\":\"string\"},"
        "\"pair_port\":{\"type\":\"integer\"},"
        "\"connect_port\":{\"type\":\"integer\"}},"
        "\"required\":[\"code\"],\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static int 设备ADB配对工具(void *用户, const char *参数JSON,
                           ag_tool_output *输出, const ag_tool_exec *执行,
                           ag_error *错误)
{
    (void)执行;
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    const char *配对码 = 取字符串参数(文档, "code", NULL);
    const char *主机 = 取字符串参数(文档, "host", NULL);
    int64_t 配对端口 = 取整数参数(文档, "pair_port", 0);
    int64_t 连接端口 = 取整数参数(文档, "connect_port", 0);
    adb配对选项 选项;
    memset(&选项, 0, sizeof(选项));
    复制字符串(选项.密钥路径, 状态->ADB密钥,
                sizeof(选项.密钥路径));
    if (主机 && *主机) {
        复制字符串(选项.配对主机, 主机, sizeof(选项.配对主机));
    }
    if (配对端口 > 0 && 配对端口 <= 65535) {
        选项.配对端口 = (int)配对端口;
    }
    if (连接端口 > 0 && 连接端口 <= 65535) {
        选项.连接端口 = (int)连接端口;
    }
    if (!配对码 || !*配对码) {
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_INVALID, "missing pairing code");
        return AG_ERR_INVALID;
    }
    复制字符串(选项.配对码, 配对码, sizeof(选项.配对码));
    yyjson_doc_free(文档);

    adb配对结果 配对结果;
    int 结果码 = adb配对(&选项, &配对结果, 错误);
    if (结果码 != AG_OK && (!错误 || !错误->消息[0])) {
        设置错误(错误, AG_ERR_IO,
                "no adb pairing service found; open Wireless debugging > "
                "Pair device with pairing code, and enter the IP:port shown "
                "in that dialog if automatic discovery keeps failing");
    }
    if (结果码 != AG_OK) {
        if (错误 && !错误->消息[0]) {
            设置错误(错误, 结果码, "adb pairing failed (status %d)",
                    结果码);
        }
        return 结果码;
    }
    adb无线配置 无线;
    memset(&无线, 0, sizeof(无线));
    无线.已配置 = true;
    复制字符串(无线.授权, "wireless", sizeof(无线.授权));
    复制字符串(无线.主机,
                配对结果.连接主机[0] ? 配对结果.连接主机
                                    : "127.0.0.1",
                sizeof(无线.主机));
    无线.端口 = 配对结果.端口已发现 ? 配对结果.连接端口 : 0;
    复制字符串(无线.设备GUID, 配对结果.设备GUID,
                sizeof(无线.设备GUID));
    ag_error 保存错误;
    清空错误(&保存错误);
    bool 已保存 = adb写入无线配置(状态->ADB密钥, &无线,
                                   &保存错误) == AG_OK;

    状态->ADB无线已配对 = true;
    复制字符串(状态->ADB认证, "wireless", sizeof(状态->ADB认证));
    复制字符串(状态->ADB无线主机, 无线.主机,
                sizeof(状态->ADB无线主机));
    状态->ADB无线端口 = 无线.端口;
    复制字符串(状态->ADB设备GUID, 无线.设备GUID,
                sizeof(状态->ADB设备GUID));
    状态->已准备 = false;

    yyjson_mut_doc *出来 = yyjson_mut_doc_new(NULL);
    if (!出来) {
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_obj(出来);
    yyjson_mut_doc_set_root(出来, 根);
    yyjson_mut_obj_add_bool(出来, 根, "paired", true);
    yyjson_mut_obj_add_bool(出来, 根, "saved", 已保存);
    yyjson_mut_obj_add_bool(出来, 根, "port_discovered",
                            配对结果.端口已发现);
    yyjson_mut_obj_add_strcpy(出来, 根, "guid", 配对结果.设备GUID);
    yyjson_mut_obj_add_strcpy(出来, 根, "host", 无线.主机);
    yyjson_mut_obj_add_int(出来, 根, "port", 无线.端口);
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(出来, 0, &长度);
    yyjson_mut_doc_free(出来);
    if (!文本) {
        return 工具错误(输出, "cannot encode pairing result");
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static int 设备后端工具(void *用户, const char *参数JSON,
                         ag_tool_output *输出, const ag_tool_exec *执行,
                         ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    const char *模式 = 取字符串参数(文档, "mode", NULL);
    设备后端 新后端 = 设备后端_自动;
    bool 关闭 = 模式 && strcmp(模式, "off") == 0;
    if (模式 && strcmp(模式, "accessibility") == 0) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "accessibility backend was removed from device control; "
                "use adb or root");
        yyjson_doc_free(文档);
        return AG_ERR_UNSUPPORTED;
    } else if (模式 && strcmp(模式, "adb") == 0) {
        新后端 = 设备后端_ADB;
    } else if (模式 && strcmp(模式, "root") == 0) {
        新后端 = 设备后端_SU;
    }
    yyjson_doc_free(文档);
    if (关闭) {
        停止原始输入线程(状态);
        状态->已启用 = false;
        状态->已准备 = false;
        状态->实际后端[0] = '\0';
        char *文本 = 格式化输出("backend: off\ndevice control: disabled");
        if (!文本) {
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, 文本);
        return AG_OK;
    }
    if (新后端 == 设备后端_自动) {
        设置错误(错误, AG_ERR_INVALID,
                "mode must be off, adb, or root");
        return AG_ERR_INVALID;
    }
    /* 激活请求本身必须能在关闭状态下执行，否则开关永远打不开。 */
    停止原始输入线程(状态);
    状态->已启用 = true;
    状态->后端 = 新后端;
    状态->已准备 = false;
    状态->实际后端[0] = '\0';
    状态->缓存屏幕时间 = 0;
    int 结果 = 准备后端(状态, 执行, 错误);
    if (结果 == AG_OK) {
        结果 = 验证后端连接(状态, 错误);
    }
    if (结果 != AG_OK && 状态->ADB内部 &&
        strcmp(状态->ADB认证, "wireless") == 0) {
        /* 端口在 adbd 重启/无线调试重开后变化时，mDNS 或系统属性经常
         * 拿不到当前值；这里做一次有上限的端点刷新（含回环扫描）再验证。
         * 只有显式激活路径做这件事，普通工具不会反复扫描。 */
        if (刷新无线端点(状态)) {
            if (错误) {
                清空错误(错误);
            }
            结果 = 准备后端(状态, 执行, 错误);
            if (结果 == AG_OK) {
                结果 = 验证后端连接(状态, 错误);
            }
        }
    }
    if (结果 != AG_OK) {
        /* 显式选择的模式必须保持，绝不因为连接失败静默切回无障碍。
         * 开关保持关闭，后续工具会明确提示设备控制未启用。 */
        停止原始输入线程(状态);
        状态->已启用 = false;
        状态->已准备 = false;
        return 结果;
    }
    状态->已启用 = true;
    char *文本 = 格式化输出(
        "backend: %s\nui: uiautomator"
        "\ncapabilities: shell, dumpsys, pm install, keyevent, "
        "UiAutomation node tree/gestures; WebView DOM exposure depends on "
        "the app, tap_text uses a real gesture inside WebView", 状态->实际后端);
    if (!文本) {
        return 工具错误(输出, "out of memory");
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static int 设备系统工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *参数 = 解析参数文档(参数JSON, 错误);
    if (!参数) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    yyjson_mut_doc *请求 = 新无障碍请求("system");
    bool 成功 = 请求 != NULL;
    if (成功) {
        yyjson_mut_val *副本 = yyjson_val_mut_copy(
            请求, yyjson_doc_get_root(参数));
        if (!副本) {
            成功 = false;
        } else {
            yyjson_mut_val *根 = yyjson_mut_doc_get_root(请求);
            yyjson_mut_obj_add_val(请求, 根, "params", 副本);
        }
    }
    yyjson_doc_free(参数);
    if (!成功) {
        if (请求) {
            yyjson_mut_doc_free(请求);
        }
        return 工具错误(输出, "out of memory");
    }
    return 无障碍动作(状态, 执行, 请求, 0, 输出, 错误);
}

typedef struct 设备工具入口 {
    const ag_tool_spec *规格;
    ag_tool_execute_fn 执行;
} 设备工具入口;

static int 设备音频工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误);
static int 设备声音工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误);
static int 设备虚拟屏幕工具(void *用户, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误);

static const ag_tool_spec 自授权规格 = {
    .名称 = "device_self_grant",
    .描述 = "用当前 ADB/root 后端（shell 身份）把本 App 的无障碍服务和/或"
            "通知监听服务合并进系统授权列表，用于 App 内一键授权；不会覆盖"
            "或删除其他服务，只在用户明确触发时调用。",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"capability\":{\"type\":\"string\",\"enum\":[\"accessibility\","
        "\"notifications\",\"all\"]}},"
        "\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static int 设备自授权工具(void *用户, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    const char *能力 = 取字符串参数(文档, "capability", "all");
    bool 要无障碍 = strcmp(能力, "accessibility") == 0 ||
                    strcmp(能力, "all") == 0;
    bool 要通知 = strcmp(能力, "notifications") == 0 ||
                  strcmp(能力, "all") == 0;
    yyjson_doc_free(文档);
    if (!要无障碍 && !要通知) {
        return 工具错误(输出,
                        "capability must be accessibility, notifications, or all");
    }
    if (准备后端(状态, 执行, 错误) != AG_OK) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    if (!((状态->解析后端 == 设备后端_ADB && 状态->ADB内部) ||
          状态->解析后端 == 设备后端_SU)) {
        return 工具错误(输出,
                        "automatic permission grant requires the ADB or root backend");
    }
    ag_buf 命令;
    初始化缓冲(&命令);
    bool 成功 = true;
    if (要无障碍) {
        成功 = 缓冲追加字符串(
            &命令,
            "acc='dev.androidagent/dev.androidagent.DeviceAccessibilityService'; "
            "cur=$(settings get secure enabled_accessibility_services); "
            "[ \"$cur\" = \"null\" ] && cur=; "
            "case \":$cur:\" in *\":$acc:\"*) ;; *) "
            "if [ -n \"$cur\" ]; then cur=\"$cur:$acc\"; else cur=\"$acc\"; fi; "
            "settings put secure enabled_accessibility_services \"$cur\" || exit 1;; esac; "
            "settings put secure accessibility_enabled 1 || exit 1; ");
    }
    if (成功 && 要通知) {
        成功 = 缓冲追加字符串(
            &命令,
            "nl='dev.androidagent/dev.androidagent.AgentNotificationListenerService'; "
            "cur=$(settings get secure enabled_notification_listeners); "
            "[ \"$cur\" = \"null\" ] && cur=; "
            "case \":$cur:\" in *\":$nl:\"*) ;; *) "
            "if [ -n \"$cur\" ]; then cur=\"$cur:$nl\"; else cur=\"$nl\"; fi; "
            "settings put secure enabled_notification_listeners \"$cur\" || exit 1;; esac; ");
    }
    成功 = 成功 && 缓冲追加字符串(
                        &命令, "echo androidagent-grant-ok");
    if (!成功) {
        释放缓冲(&命令);
        return 工具错误(输出, "out of memory");
    }
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 本地错误;
    清空错误(&本地错误);
    int 结果码 = 执行设备命令(状态, 命令.数据, 10000, 64u * 1024u,
                              执行, &结果, &本地错误);
    释放缓冲(&命令);
    bool 已授权 = 结果码 == AG_OK && 结果.退出码 == 0 &&
                  !结果.超时 && 结果.标准输出.数据 &&
                  strstr(结果.标准输出.数据,
                         "androidagent-grant-ok") != NULL;
    if (!已授权) {
        const char *原因 = 结果.标准错误.数据 && 结果.标准错误.长度
                               ? 结果.标准错误.数据
                               : (本地错误.消息[0] ? 本地错误.消息
                                                   : "settings put failed");
        释放命令结果(&结果);
        return 工具错误(输出, "automatic permission grant failed: %s",
                        原因);
    }
    释放命令结果(&结果);
    const char *内容 = 要无障碍 && 要通知
                          ? "granted accessibility and notification listener"
                          : (要无障碍 ? "granted accessibility"
                                      : "granted notification listener");
    char *文本 = strdup(内容);
    if (!文本) {
        return 工具错误(输出, "out of memory");
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static const 设备工具入口 设备工具表[] = {
    {&信息规格, 设备信息工具},
    {&截屏规格, 设备截屏工具},
    {&界面规格, 设备界面工具},
    {&点击规格, 设备点击工具},
    {&点击文本规格, 设备点击文本工具},
    {&长按规格, 设备长按工具},
    {&滑动规格, 设备滑动工具},
    {&滚动规格, 设备滚动工具},
    {&输入规格, 设备输入工具},
    {&按键规格, 设备按键工具},
    {&打开规格, 设备打开工具},
    {&浮窗规格, 设备浮窗工具},
    {&应用规格, 设备应用工具},
    {&外壳规格, 设备外壳工具},
    {&系统规格, 设备系统工具},
    {&等待规格, 设备等待工具},
    {&音频规格, 设备音频工具},
    {&声音输出规格, 设备声音工具},
    {&虚拟屏幕规格, 设备虚拟屏幕工具},
    {&后端规格, 设备后端工具},
    {&ADB状态规格, 设备ADB状态工具},
    {&ADB配置规格, 设备ADB配置工具},
    {&ADB配对规格, 设备ADB配对工具},
    {&自授权规格, 设备自授权工具},
};

static int 设备音频工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    const char *来源 = 取字符串参数(文档, "source", "mic");
    int64_t 起止毫秒 = 取整数参数(文档, "since_ms", 0);
    bool 附加 = 取布尔参数(文档, "attach", false);
    yyjson_doc_free(文档);
    bool 系统 = 来源 && strcmp(来源, "system") == 0;
    yyjson_mut_doc *请求文档 = yyjson_mut_doc_new(NULL);
    if (!请求文档) {
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *请求根 = yyjson_mut_obj(请求文档);
    yyjson_mut_doc_set_root(请求文档, 请求根);
    yyjson_mut_obj_add_str(请求文档, 请求根, "op", "audio_clip");
    yyjson_mut_obj_add_str(请求文档, 请求根, "source",
                           系统 ? "system" : "mic");
    if (起止毫秒 > 0) {
        yyjson_mut_obj_add_int(请求文档, 请求根, "since_ms", 起止毫秒);
    }
    yyjson_mut_obj_add_int(请求文档, 请求根, "timeout_ms", 5000);
    size_t 长度 = 0;
    char *请求 = yyjson_mut_write(请求文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(请求文档);
    if (!请求) {
        return 工具错误(输出, "out of memory");
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 调用错误;
    清空错误(&调用错误);
    int 结果码 = 调用无障碍(状态, 执行, 请求, &响应, &调用错误);
    free(请求);
    if (结果码 != AG_OK || 响应.长度 == 0) {
        释放缓冲(&响应);
        return 工具错误(输出, 调用错误.消息[0] ? 调用错误.消息
                                              : "audio capture failed");
    }
    yyjson_doc *响应文档 = yyjson_read(响应.数据, 响应.长度, 0);
    释放缓冲(&响应);
    if (!响应文档) {
        return 工具错误(输出, "invalid audio response");
    }
    yyjson_val *根 = yyjson_doc_get_root(响应文档);
    bool 成功 = yyjson_is_obj(根) &&
                yyjson_get_bool(yyjson_obj_get(根, "ok"));
    const char *路径 = yyjson_get_str(yyjson_obj_get(根, "path"));
    const char *MIME = yyjson_get_str(yyjson_obj_get(根, "mime"));
    if (!成功 || !路径 || !*路径) {
        const char *消息 = yyjson_get_str(yyjson_obj_get(根, "error"));
        yyjson_doc_free(响应文档);
        return 工具错误(输出, 消息 && *消息 ? 消息 : "audio capture failed");
    }
    yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
    if (!回包) {
        yyjson_doc_free(响应文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *回根 = yyjson_mut_obj(回包);
    yyjson_mut_doc_set_root(回包, 回根);
    yyjson_mut_obj_add_bool(回包, 回根, "ok", true);
    yyjson_mut_obj_add_strcpy(回包, 回根, "path", 路径);
    yyjson_mut_obj_add_strcpy(回包, 回根, "mime",
                              MIME && *MIME ? MIME : "audio/wav");
    yyjson_mut_obj_add_str(回包, 回根, "source", 系统 ? "system" : "mic");
    yyjson_mut_obj_add_int(回包, 回根, "since_ms", 起止毫秒);
    yyjson_mut_obj_add_bool(回包, 回根, "attach", 附加);
    yyjson_doc_free(响应文档);
    size_t 回包长度 = 0;
    char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &回包长度);
    yyjson_mut_doc_free(回包);
    if (!JSON) {
        return 工具错误(输出, "out of memory");
    }
    工具文本(输出, JSON);
    return AG_OK;
}

/* 声音输出：不由无障碍后端执行，直接由 App 的 AudioTrack/MediaPlayer 播放。
 * 仍需遵守设备控制总开关，避免关掉设备控制后模型还能出声。 */
static int 设备声音工具(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    if (!状态->已启用) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "device control is disabled; turn on the switch in "
                "Device control settings");
        return AG_ERR_UNSUPPORTED;
    }
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    const char *动作 = 取字符串参数(文档, "action", "play");
    const char *来源 = 取字符串参数(文档, "source", "tone");
    const char *路径 = 取字符串参数(文档, "path", "");
    int64_t 频率 = 取整数参数(文档, "frequency_hz", 880);
    int64_t 时长 = 取整数参数(文档, "duration_ms", 400);
    yyjson_val *音量值 = yyjson_obj_get(yyjson_doc_get_root(文档), "volume");
    double 音量 = yyjson_is_num(音量值) ? yyjson_get_num(音量值) : 0.7;
    if (音量 < 0) {
        音量 = 0;
    } else if (音量 > 1) {
        音量 = 1;
    }
    yyjson_mut_doc *请求文档 = yyjson_mut_doc_new(NULL);
    if (!请求文档) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *请求根 = yyjson_mut_obj(请求文档);
    yyjson_mut_doc_set_root(请求文档, 请求根);
    yyjson_mut_obj_add_str(请求文档, 请求根, "op", "audio_output");
    yyjson_mut_obj_add_strcpy(请求文档, 请求根, "action", 动作);
    yyjson_mut_obj_add_strcpy(请求文档, 请求根, "source", 来源);
    yyjson_mut_obj_add_int(请求文档, 请求根, "frequency_hz", 频率);
    yyjson_mut_obj_add_int(请求文档, 请求根, "duration_ms", 时长);
    yyjson_mut_obj_add_real(请求文档, 请求根, "volume", 音量);
    if (路径 && *路径) {
        yyjson_mut_obj_add_strcpy(请求文档, 请求根, "path", 路径);
    }
    yyjson_doc_free(文档);
    size_t 长度 = 0;
    char *请求 = yyjson_mut_write(请求文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(请求文档);
    if (!请求) {
        return 工具错误(输出, "out of memory");
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 调用错误;
    清空错误(&调用错误);
    int 结果码 = 调用无障碍(状态, 执行, 请求, &响应, &调用错误);
    free(请求);
    if (结果码 != AG_OK || 响应.长度 == 0) {
        释放缓冲(&响应);
        return 工具错误(输出, 调用错误.消息[0]
                                  ? 调用错误.消息
                                  : "audio output failed");
    }
    yyjson_doc *响应文档 = yyjson_read(响应.数据, 响应.长度, 0);
    if (!响应文档) {
        释放缓冲(&响应);
        return 工具错误(输出, "invalid audio output response");
    }
    yyjson_val *响应根 = yyjson_doc_get_root(响应文档);
    bool 成功 = yyjson_is_obj(响应根) &&
                yyjson_get_bool(yyjson_obj_get(响应根, "ok"));
    if (!成功) {
        const char *消息 = yyjson_get_str(yyjson_obj_get(响应根, "error"));
        设置错误(错误, AG_ERR_IO, "%s",
                 消息 && *消息 ? 消息 : "audio output failed");
        yyjson_doc_free(响应文档);
        释放缓冲(&响应);
        return 工具错误(输出, "%s",
                        错误 && 错误->消息[0] ? 错误->消息
                                              : "audio output failed");
    }
    yyjson_doc_free(响应文档);
    size_t 回包长度 = 响应.长度;
    char *文本 = 分配内存(回包长度 + 1);
    if (!文本) {
        释放缓冲(&响应);
        return 工具错误(输出, "out of memory");
    }
    memcpy(文本, 响应.数据, 回包长度);
    文本[回包长度] = '\0';
    释放缓冲(&响应);
    工具文本(输出, 文本);
    return AG_OK;
}

/* ---------------------------- 虚拟屏幕 ---------------------------- */

/* 单引号包裹 shell 参数；内部单引号按 POSIX 规则转义。 */
static bool 追加引号(ag_buf *缓冲, const char *值)
{
    if (!缓冲 || !值) {
        return false;
    }
    if (!缓冲追加字符(缓冲, '\'')) {
        return false;
    }
    for (const char *游标 = 值; *游标; 游标++) {
        if (*游标 == '\'') {
            if (!缓冲追加字符串(缓冲, "'\\''")) {
                return false;
            }
        } else if (!缓冲追加字符(缓冲, *游标)) {
            return false;
        }
    }
    return 缓冲追加字符(缓冲, '\'');
}

/* 调 App 的 virtual_screen op；成功时把解析后的 JSON 交给调用方释放。 */
static int 虚拟屏幕接口(设备状态 *状态, const ag_tool_exec *执行,
                        const char *请求, yyjson_doc **文档输出,
                        ag_error *错误)
{
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 调用错误;
    清空错误(&调用错误);
    int 结果 = 调用无障碍(状态, 执行, 请求, &响应, &调用错误);
    if (结果 != AG_OK || 响应.长度 == 0) {
        释放缓冲(&响应);
        设置错误(错误, 调用错误.代码 ? 调用错误.代码 : AG_ERR_IO, "%s",
                 调用错误.消息[0] ? 调用错误.消息
                                  : "virtual screen request failed");
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_doc *文档 = yyjson_read(响应.数据, 响应.长度, 0);
    释放缓冲(&响应);
    if (!文档) {
        设置错误(错误, AG_ERR_IO, "invalid virtual screen response");
        return AG_ERR_IO;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (!yyjson_is_obj(根) ||
        !yyjson_get_bool(yyjson_obj_get(根, "ok"))) {
        const char *消息 = yyjson_get_str(yyjson_obj_get(根, "error"));
        设置错误(错误, AG_ERR_IO, "%s",
                 消息 && *消息 ? 消息 : "virtual screen failed");
        yyjson_doc_free(文档);
        return AG_ERR_IO;
    }
    *文档输出 = 文档;
    return AG_OK;
}

static void 更新虚拟屏幕号(设备状态 *状态, yyjson_val *根)
{
    if (!状态 || !yyjson_is_obj(根)) {
        return;
    }
    yyjson_val *已创建 = yyjson_obj_get(根, "created");
    yyjson_val *显示号 = yyjson_obj_get(根, "display_id");
    if (yyjson_is_bool(已创建) && yyjson_get_bool(已创建) &&
        yyjson_is_int(显示号) && yyjson_get_sint(显示号) > 0) {
        状态->虚拟屏幕号 = (int)yyjson_get_sint(显示号);
        yyjson_val *宽 = yyjson_obj_get(根, "width");
        yyjson_val *高 = yyjson_obj_get(根, "height");
        yyjson_val *密度 = yyjson_obj_get(根, "density");
        if (yyjson_is_int(宽) && yyjson_get_sint(宽) > 0) {
            状态->虚拟屏幕宽 = (int)yyjson_get_sint(宽);
        }
        if (yyjson_is_int(高) && yyjson_get_sint(高) > 0) {
            状态->虚拟屏幕高 = (int)yyjson_get_sint(高);
        }
        if (yyjson_is_int(密度) && yyjson_get_sint(密度) > 0) {
            状态->虚拟屏幕密度 = (int)yyjson_get_sint(密度);
        }
    } else if (yyjson_is_bool(已创建) && !yyjson_get_bool(已创建)) {
        状态->虚拟屏幕号 = 0;
    }
}

/* 返回当前虚拟屏幕号；没有则按给定尺寸创建。 */
static int 确保虚拟屏幕(设备状态 *状态, const ag_tool_exec *执行,
                        int64_t 宽度, int64_t 高度, int64_t 密度,
                        int *显示号, ag_error *错误)
{
    /* 每次都向 App 核对一次：App 进程重启后旧的 display id 会失效。 */
    yyjson_doc *状态文档 = NULL;
    int 结果 = 虚拟屏幕接口(
        状态, 执行, "{\"op\":\"virtual_screen\",\"action\":\"state\"}",
        &状态文档, 错误);
    if (结果 == AG_OK && 状态文档) {
        yyjson_val *根 = yyjson_doc_get_root(状态文档);
        更新虚拟屏幕号(状态, 根);
        if (状态->虚拟屏幕号 > 0) {
            *显示号 = 状态->虚拟屏幕号;
            yyjson_doc_free(状态文档);
            return AG_OK;
        }
        yyjson_doc_free(状态文档);
    } else if (结果 != AG_OK) {
        return 结果;
    }
    清空错误(错误);

    yyjson_mut_doc *创建 = yyjson_mut_doc_new(NULL);
    if (!创建) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(创建);
    yyjson_mut_doc_set_root(创建, 根);
    yyjson_mut_obj_add_str(创建, 根, "op", "virtual_screen");
    yyjson_mut_obj_add_str(创建, 根, "action", "create");
    yyjson_mut_obj_add_int(创建, 根, "width", 宽度);
    yyjson_mut_obj_add_int(创建, 根, "height", 高度);
    yyjson_mut_obj_add_int(创建, 根, "density", 密度);
    size_t 长度 = 0;
    char *请求 = yyjson_mut_write(创建, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(创建);
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    yyjson_doc *创建文档 = NULL;
    结果 = 虚拟屏幕接口(状态, 执行, 请求, &创建文档, 错误);
    free(请求);
    if (结果 != AG_OK || !创建文档) {
        return 结果 != AG_OK ? 结果 : AG_ERR_IO;
    }
    yyjson_val *创建根 = yyjson_doc_get_root(创建文档);
    更新虚拟屏幕号(状态, 创建根);
    yyjson_val *号 = yyjson_obj_get(创建根, "display_id");
    if (!yyjson_is_int(号) || yyjson_get_sint(号) <= 0) {
        设置错误(错误, AG_ERR_IO, "virtual screen returned no display id");
        yyjson_doc_free(创建文档);
        return AG_ERR_IO;
    }
    *显示号 = (int)yyjson_get_sint(号);
    yyjson_doc_free(创建文档);
    return AG_OK;
}

static bool 包名安全(const char *包名)
{
    if (!包名 || !*包名) {
        return false;
    }
    for (const unsigned char *游标 = (const unsigned char *)包名;
         *游标; 游标++) {
        if (!isalnum(*游标) && *游标 != '.' && *游标 != '_') {
            return false;
        }
    }
    return true;
}

static const char *行内查找(const char *起, const char *止, const char *子)
{
    size_t 子长 = strlen(子);
    if (!起 || !止 || 子长 == 0 || (size_t)(止 - 起) < 子长) {
        return NULL;
    }
    for (const char *游标 = 起; 游标 + 子长 <= 止; 游标++) {
        if (memcmp(游标, 子, 子长) == 0) {
            return 游标;
        }
    }
    return NULL;
}

/* 1 找到，0 明确没找到，-1 无法判断（am stack list 不可用）。 */
static int 包在虚拟屏有任务(设备状态 *状态, const ag_tool_exec *执行,
                          int 显示号, const char *包名)
{
    ag_buf 命令;
    初始化缓冲(&命令);
    if (!缓冲追加字符串(&命令, "am stack list")) {
        释放缓冲(&命令);
        return -1;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 忽略;
    清空错误(&忽略);
    int 结果码 = 执行设备命令(状态, 命令.数据, 8000, 128u * 1024u,
                             执行, &结果, &忽略);
    释放缓冲(&命令);
    if (结果码 != AG_OK || 结果.退出码 != 0 || !结果.标准输出.数据) {
        释放命令结果(&结果);
        return -1;
    }
    char 显示模式[32];
    snprintf(显示模式, sizeof(显示模式), "displayId=%d", 显示号);
    char 包标记[256];
    snprintf(包标记, sizeof(包标记), ": %s/", 包名);
    bool 当前显示 = false;
    bool 找到 = false;
    const char *游标 = 结果.标准输出.数据;
    while (*游标) {
        const char *换行 = strchr(游标, '\n');
        const char *行尾 = 换行 ? 换行 : 游标 + strlen(游标);
        if ((size_t)(行尾 - 游标) >= 8 &&
            memcmp(游标, "RootTask", 8) == 0) {
            const char *位置 = 行内查找(游标, 行尾, 显示模式);
            当前显示 = false;
            if (位置) {
                const char *之后 = 位置 + strlen(显示模式);
                当前显示 = 之后 >= 行尾 || *之后 == ' ' || *之后 == '\t' ||
                           *之后 == '\r';
            }
        } else if (当前显示 &&
                   行内查找(游标, 行尾, 包标记)) {
            找到 = true;
            break;
        }
        游标 = 换行 ? 换行 + 1 : 行尾;
    }
    释放命令结果(&结果);
    return 找到 ? 1 : 0;
}

/* 找包在指定 display 上的根任务；优先 visible=true。 */
static int 查找包根任务(设备状态 *状态, const ag_tool_exec *执行,
                      const char *包名, int 显示号, int *根任务号)
{
    ag_buf 命令;
    初始化缓冲(&命令);
    if (!缓冲追加字符串(&命令, "am stack list")) {
        释放缓冲(&命令);
        return 0;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 忽略;
    清空错误(&忽略);
    int 结果码 = 执行设备命令(状态, 命令.数据, 8000, 128u * 1024u,
                             执行, &结果, &忽略);
    释放缓冲(&命令);
    if (结果码 != AG_OK || 结果.退出码 != 0 || !结果.标准输出.数据) {
        释放命令结果(&结果);
        return 0;
    }
    char 显示模式[32];
    snprintf(显示模式, sizeof(显示模式), "displayId=%d", 显示号);
    char 包标记[256];
    snprintf(包标记, sizeof(包标记), ": %s/", 包名);
    int 当前根 = -1;
    bool 当前显示 = false;
    int 备用 = -1;
    bool 找到 = false;
    const char *游标 = 结果.标准输出.数据;
    while (*游标) {
        const char *换行 = strchr(游标, '\n');
        const char *行尾 = 换行 ? 换行 : 游标 + strlen(游标);
        if ((size_t)(行尾 - 游标) >= 8 &&
            memcmp(游标, "RootTask", 8) == 0) {
            当前根 = -1;
            当前显示 = false;
            const char *标识 = 行内查找(游标, 行尾, "RootTask id=");
            if (标识) {
                当前根 = (int)strtol(
                    标识 + strlen("RootTask id="), NULL, 10);
            }
            const char *位置 = 行内查找(游标, 行尾, 显示模式);
            if (位置) {
                const char *之后 = 位置 + strlen(显示模式);
                当前显示 = 之后 >= 行尾 || *之后 == ' ' || *之后 == '\t' ||
                           *之后 == '\r';
            }
        } else if (当前根 >= 0 && 当前显示 &&
                   行内查找(游标, 行尾, 包标记)) {
            if (行内查找(游标, 行尾, "visible=true")) {
                *根任务号 = 当前根;
                找到 = true;
                break;
            }
            if (备用 < 0) {
                备用 = 当前根;
            }
        }
        游标 = 换行 ? 换行 + 1 : 行尾;
    }
    if (!找到 && 备用 >= 0) {
        *根任务号 = 备用;
        找到 = true;
    }
    释放命令结果(&结果);
    return 找到 ? 1 : 0;
}

static int 移动任务到显示(设备状态 *状态, const ag_tool_exec *执行,
                        int 根任务号, int 显示号)
{
    char 命令[96];
    snprintf(命令, sizeof(命令), "am display move-stack %d %d",
             根任务号, 显示号);
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 忽略;
    清空错误(&忽略);
    int 结果码 = 执行设备命令(状态, 命令, 8000, 16u * 1024u,
                             执行, &结果, &忽略);
    bool 成功 = 结果码 == AG_OK && 结果.退出码 == 0;
    释放命令结果(&结果);
    return 成功 ? 1 : 0;
}

static int 输出已移动(ag_tool_output *输出, int 显示号, int 根任务号)
{
    yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
    if (!回包) {
        return 工具错误(输出, "out of memory");
    }
    yyjson_mut_val *根 = yyjson_mut_obj(回包);
    yyjson_mut_doc_set_root(回包, 根);
    yyjson_mut_obj_add_bool(回包, 根, "ok", true);
    yyjson_mut_obj_add_str(回包, 根, "action", "launch");
    yyjson_mut_obj_add_int(回包, 根, "display_id", 显示号);
    yyjson_mut_obj_add_bool(回包, 根, "moved", true);
    yyjson_mut_obj_add_int(回包, 根, "task", 根任务号);
    yyjson_mut_obj_add_str(回包, 根, "output",
                           "moved the existing task to the virtual display");
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(回包);
    if (!JSON) {
        return 工具错误(输出, "out of memory");
    }
    if (输出->文本) {
        free(输出->文本);
        输出->文本 = NULL;
    }
    工具文本(输出, JSON);
    return AG_OK;
}

/* 1=成功，0=可回退到 input -d，-1=已写工具错误。 */
/* 调用 uiauto 助手并解析 JSON；助手不可用/失败时写错误。 */
static int 调用助手JSON(设备状态 *状态, const ag_tool_exec *执行,
                      const char *操作, const char *参数,
                      yyjson_doc **文档输出, ag_error *错误)
{
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 助手错误;
    清空错误(&助手错误);
    int 结果 = 调用界面助手(状态, 执行, 操作, 参数, &响应, &助手错误);
    if (结果 != AG_OK || 响应.长度 == 0) {
        释放缓冲(&响应);
        设置错误(错误, 助手错误.代码 ? 助手错误.代码 : AG_ERR_IO, "%s",
                 助手错误.消息[0] ? 助手错误.消息
                                  : "uiautomator helper unavailable");
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_doc *文档 = yyjson_read(响应.数据, 响应.长度, 0);
    释放缓冲(&响应);
    if (!文档) {
        设置错误(错误, AG_ERR_IO, "invalid uiautomator helper response");
        return AG_ERR_IO;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (yyjson_is_obj(根) &&
        yyjson_get_bool(yyjson_obj_get(根, "ok"))) {
        *文档输出 = 文档;
        return AG_OK;
    }
    const char *消息 = yyjson_get_str(yyjson_obj_get(根, "error"));
    设置错误(错误, AG_ERR_IO, "%s",
             消息 && *消息 ? 消息 : "uiautomator helper failed");
    yyjson_doc_free(文档);
    return AG_ERR_IO;
}

/* 收集某块显示上的根任务 id；最多 16 个。 */
static size_t 收集显示根任务(设备状态 *状态, const ag_tool_exec *执行,
                           int 显示号, int *输出, size_t 容量)
{
    ag_buf 命令;
    初始化缓冲(&命令);
    if (!缓冲追加字符串(&命令, "am stack list")) {
        释放缓冲(&命令);
        return 0;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 忽略;
    清空错误(&忽略);
    int 结果码 = 执行设备命令(状态, 命令.数据, 8000, 128u * 1024u,
                             执行, &结果, &忽略);
    释放缓冲(&命令);
    if (结果码 != AG_OK || 结果.退出码 != 0 || !结果.标准输出.数据) {
        释放命令结果(&结果);
        return 0;
    }
    char 显示模式[32];
    snprintf(显示模式, sizeof(显示模式), "displayId=%d", 显示号);
    size_t 数量 = 0;
    const char *游标 = 结果.标准输出.数据;
    while (*游标) {
        const char *换行 = strchr(游标, '\n');
        const char *行尾 = 换行 ? 换行 : 游标 + strlen(游标);
        if ((size_t)(行尾 - 游标) >= 8 &&
            memcmp(游标, "RootTask", 8) == 0) {
            const char *标识 = 行内查找(游标, 行尾, "RootTask id=");
            const char *位置 = 行内查找(游标, 行尾, 显示模式);
            bool 匹配显示 = false;
            if (位置) {
                const char *之后 = 位置 + strlen(显示模式);
                匹配显示 = 之后 >= 行尾 || *之后 == ' ' ||
                           *之后 == '\t' || *之后 == '\r';
            }
            if (标识 && 匹配显示 && 数量 < 容量) {
                int 任务 = (int)strtol(
                    标识 + strlen("RootTask id="), NULL, 10);
                bool 已有 = false;
                for (size_t 索引 = 0; 索引 < 数量; 索引++) {
                    if (输出[索引] == 任务) {
                        已有 = true;
                        break;
                    }
                }
                if (!已有 && 任务 > 0) {
                    输出[数量++] = 任务;
                }
            }
        }
        游标 = 换行 ? 换行 + 1 : 行尾;
    }
    释放命令结果(&结果);
    return 数量;
}

static const char *虚拟键名(const char *键)
{
    if (strcmp(键, "back") == 0) return "KEYCODE_BACK";
    if (strcmp(键, "home") == 0) return "KEYCODE_HOME";
    if (strcmp(键, "recents") == 0 || strcmp(键, "app_switch") == 0) {
        return "KEYCODE_APP_SWITCH";
    }
    if (strcmp(键, "enter") == 0) return "KEYCODE_ENTER";
    if (strcmp(键, "delete") == 0 || strcmp(键, "backspace") == 0) {
        return "KEYCODE_DEL";
    }
    if (strcmp(键, "escape") == 0) return "KEYCODE_ESCAPE";
    if (strcmp(键, "tab") == 0) return "KEYCODE_TAB";
    if (strcmp(键, "space") == 0) return "KEYCODE_SPACE";
    if (strcmp(键, "power") == 0) return "KEYCODE_POWER";
    if (strcmp(键, "volume_up") == 0) return "KEYCODE_VOLUME_UP";
    if (strcmp(键, "volume_down") == 0) return "KEYCODE_VOLUME_DOWN";
    return NULL;
}

static bool 键名安全(const char *键)
{
    if (!键 || !*键) {
        return false;
    }
    for (const unsigned char *游标 = (const unsigned char *)键;
         *游标; 游标++) {
        if (!isalnum(*游标) && *游标 != '_') {
            return false;
        }
    }
    return true;
}

static bool 文本安全(const char *文本)
{
    if (!文本) {
        return true;
    }
    for (const unsigned char *游标 = (const unsigned char *)文本;
         *游标; 游标++) {
        if (*游标 < 0x20 || *游标 > 0x7e) {
            return false;
        }
    }
    return true;
}

static int 执行虚拟命令(设备状态 *状态, const ag_tool_exec *执行,
                        ag_buf *命令, int64_t 超时毫秒, const char *动作,
                        int 显示号, ag_tool_output *输出, ag_error *错误)
{
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, 命令->数据 ? 命令->数据 : "",
                             超时毫秒, 64u * 1024u, 执行, &结果, 错误);
    if (结果码 != AG_OK) {
        bool 超时 = 结果.超时;
        释放命令结果(&结果);
        return 工具错误(输出, "%s", 超时 ? "virtual screen command timed out"
                                       : (错误 && 错误->消息[0]
                                              ? 错误->消息
                                              : "virtual screen command failed"));
    }
    const char *标准错误 = 结果.标准错误.数据 ? 结果.标准错误.数据 : "";
    const char *标准输出 = 结果.标准输出.数据 ? 结果.标准输出.数据 : "";
    bool 失败 = 结果.退出码 != 0 ||
                 strstr(标准错误, "Exception") != NULL ||
                 strstr(标准错误, "Permission Denial") != NULL ||
                 strstr(标准错误, "Error:") != NULL;
    if (失败) {
        const char *消息 = 标准错误[0] ? 标准错误 : 标准输出;
        设置错误(错误, AG_ERR_IO, "%s",
                 消息[0] ? 消息 : "virtual screen command failed");
        工具错误(输出, "%s", 消息[0] ? 消息
                                      : "virtual screen command failed");
    } else {
        yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
        if (!回包) {
            释放命令结果(&结果);
            return 工具错误(输出, "out of memory");
        }
        yyjson_mut_val *根 = yyjson_mut_obj(回包);
        yyjson_mut_doc_set_root(回包, 根);
        yyjson_mut_obj_add_bool(回包, 根, "ok", true);
        yyjson_mut_obj_add_str(回包, 根, "action", 动作);
        yyjson_mut_obj_add_int(回包, 根, "display_id", 显示号);
        yyjson_mut_obj_add_int(回包, 根, "exit", 结果.退出码);
        if (标准输出[0]) {
            yyjson_mut_obj_add_strcpy(回包, 根, "output", 标准输出);
        }
        if (标准错误[0]) {
            yyjson_mut_obj_add_strcpy(回包, 根, "stderr", 标准错误);
        }
        size_t 长度 = 0;
        char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &长度);
        yyjson_mut_doc_free(回包);
        if (!JSON) {
            释放命令结果(&结果);
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, JSON);
    }
    释放命令结果(&结果);
    return AG_OK;
}

static bool 组件字符安全(unsigned char 字符)
{
    return isalnum(字符) || 字符 == '.' || 字符 == '/' || 字符 == '_' ||
           字符 == '$' || 字符 == '-';
}

/* 从 `cmd package resolve-activity --brief` 输出里取最后一行组件名。 */
static bool 提取启动组件(const char *输出, char *组件, size_t 容量)
{
    if (!输出 || !组件 || 容量 < 3) {
        return false;
    }
    组件[0] = '\0';
    const char *游标 = 输出;
    while (*游标) {
        const char *换行 = strchr(游标, '\n');
        if (!换行) {
            换行 = 游标 + strlen(游标);
        }
        const char *起 = 游标;
        const char *止 = 换行;
        while (起 < 止 && (*起 == ' ' || *起 == '\t' || *起 == '\r')) {
            起++;
        }
        while (止 > 起 && (止[-1] == ' ' || 止[-1] == '\t' ||
                           止[-1] == '\r')) {
            止--;
        }
        bool 有斜杠 = false;
        bool 安全 = true;
        for (const char *游标2 = 起; 游标2 < 止; 游标2++) {
            unsigned char 字符 = (unsigned char)*游标2;
            if (字符 == '/') {
                有斜杠 = true;
            } else if (!组件字符安全(字符)) {
                安全 = false;
                break;
            }
        }
        if (有斜杠 && 安全 && (size_t)(止 - 起) < 容量) {
            memcpy(组件, 起, (size_t)(止 - 起));
            组件[止 - 起] = '\0';
        }
        游标 = *换行 ? 换行 + 1 : 换行;
    }
    return 组件[0] != '\0';
}

static bool 解析启动组件(设备状态 *状态, const ag_tool_exec *执行,
                        const char *包名, char *组件, size_t 容量)
{
    ag_buf 命令;
    初始化缓冲(&命令);
    bool 组装 = 缓冲追加字符串(
        &命令,
        "cmd package resolve-activity --brief "
        "-a android.intent.action.MAIN "
        "-c android.intent.category.LAUNCHER ");
    if (组装) {
        组装 = 追加引号(&命令, 包名);
    }
    if (!组装) {
        释放缓冲(&命令);
        return false;
    }
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 忽略;
    清空错误(&忽略);
    int 结果码 = 执行设备命令(状态, 命令.数据, 8000, 16u * 1024u,
                             执行, &结果, &忽略);
    bool 找到 = 结果码 == AG_OK && 结果.退出码 == 0 &&
                结果.标准输出.数据 &&
                提取启动组件(结果.标准输出.数据, 组件, 容量);
    释放命令结果(&结果);
    释放缓冲(&命令);
    return 找到;
}

static int 设备虚拟屏幕工具(void *用户, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    if (!状态->已启用) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "device control is disabled; turn on the switch in "
                "Device control settings");
        return AG_ERR_UNSUPPORTED;
    }
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    char 动作[32] = {0};
    复制字符串(动作, 取字符串参数(文档, "action", "state"),
               sizeof(动作));
    int64_t 宽 = 取整数参数(文档, "width", 720);
    int64_t 高 = 取整数参数(文档, "height", 1600);
    int64_t 密度 = 取整数参数(文档, "density", 320);
    bool 附加 = 取布尔参数(文档, "attach", true);
    bool 新鲜 = 取布尔参数(文档, "fresh", false);
    bool 全部节点 = 取布尔参数(文档, "all", false);
    int64_t 最大节点 = 取整数参数(文档, "max_nodes", 300);
    int64_t 质量 = 取整数参数(文档, "quality", 85);
    int64_t 等待 = 取整数参数(文档, "wait_ms", 1200);
    int 显示号参数 = (int)取整数参数(文档, "display", 0);
    bool 替换 = 取布尔参数(文档, "replace", false);
    bool 清空 = 取布尔参数(文档, "clear", false);
    bool 提交 = 取布尔参数(文档, "submit", false);
    bool 精确 = 取布尔参数(文档, "exact", false);
    int64_t 序号 = 取整数参数(文档, "index", 0);
    int64_t 次数 = 取整数参数(文档, "count", 1);
    int64_t 百分比 = 取整数参数(文档, "percent", 45);
    int64_t 等待毫秒数 = 取整数参数(文档, "ms", 500);
    char 包名[192] = {0};
    char 活动[256] = {0};
    char 地址[1024] = {0};
    char 键[64] = {0};
    char 文本[512] = {0};
    char 标识[256] = {0};
    char 描述[256] = {0};
    char 方向[16] = {0};
    复制字符串(包名, 取字符串参数(文档, "package", ""),
               sizeof(包名));
    复制字符串(活动, 取字符串参数(文档, "activity", ""),
               sizeof(活动));
    复制字符串(地址, 取字符串参数(文档, "uri", ""), sizeof(地址));
    复制字符串(键, 取字符串参数(文档, "key", ""), sizeof(键));
    复制字符串(文本, 取字符串参数(文档, "text", ""), sizeof(文本));
    复制字符串(标识, 取字符串参数(文档, "resource_id", ""),
               sizeof(标识));
    复制字符串(描述, 取字符串参数(文档, "desc", ""), sizeof(描述));
    复制字符串(方向, 取字符串参数(文档, "direction", "up"),
               sizeof(方向));
    yyjson_val *x值 = yyjson_obj_get(根, "x");
    yyjson_val *y值 = yyjson_obj_get(根, "y");
    yyjson_val *x1值 = yyjson_obj_get(根, "x1");
    yyjson_val *y1值 = yyjson_obj_get(根, "y1");
    yyjson_val *x2值 = yyjson_obj_get(根, "x2");
    yyjson_val *y2值 = yyjson_obj_get(根, "y2");
    int64_t x = 取整数参数(文档, "x", 0);
    int64_t y = 取整数参数(文档, "y", 0);
    int64_t x1 = 取整数参数(文档, "x1", 0);
    int64_t y1 = 取整数参数(文档, "y1", 0);
    int64_t x2 = 取整数参数(文档, "x2", 0);
    int64_t y2 = 取整数参数(文档, "y2", 0);
    int64_t 时长 = 取整数参数(文档, "duration_ms", 300);
    yyjson_doc_free(文档);
    if (宽 < 320) 宽 = 320;
    if (宽 > 2400) 宽 = 2400;
    if (高 < 320) 高 = 320;
    if (高 > 3200) 高 = 3200;
    if (密度 < 120) 密度 = 120;
    if (密度 > 640) 密度 = 640;
    if (最大节点 < 1) 最大节点 = 1;
    if (最大节点 > 1000) 最大节点 = 1000;
    if (质量 < 40) 质量 = 40;
    if (质量 > 100) 质量 = 100;
    if (等待 < 0) 等待 = 0;
    if (等待 > 10000) 等待 = 10000;
    if (时长 < 50) 时长 = 50;
    if (时长 > 10000) 时长 = 10000;
    if (次数 < 1) 次数 = 1;
    if (次数 > 20) 次数 = 20;
    if (百分比 < 10) 百分比 = 10;
    if (百分比 > 90) 百分比 = 90;
    if (等待毫秒数 < 0) 等待毫秒数 = 0;
    if (等待毫秒数 > 10000) 等待毫秒数 = 10000;

    if (strcmp(动作, "state") == 0 || strcmp(动作, "list") == 0) {
        yyjson_doc *响应 = NULL;
        int 结果 = 虚拟屏幕接口(
            状态, 执行,
            "{\"op\":\"virtual_screen\",\"action\":\"state\"}",
            &响应, 错误);
        if (结果 != AG_OK || !响应) {
            return 工具错误(输出, "%s",
                            错误 && 错误->消息[0]
                                    ? 错误->消息
                                    : "virtual screen state failed");
        }
        更新虚拟屏幕号(状态, yyjson_doc_get_root(响应));
        size_t 长度 = 0;
        char *JSON = yyjson_write(响应, YYJSON_WRITE_NOFLAG, &长度);
        yyjson_doc_free(响应);
        if (!JSON) {
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, JSON);
        return AG_OK;
    }

    if (strcmp(动作, "close") == 0 || strcmp(动作, "destroy") == 0) {
        yyjson_doc *响应 = NULL;
        int 结果 = 虚拟屏幕接口(
            状态, 执行,
            "{\"op\":\"virtual_screen\",\"action\":\"close\"}",
            &响应, 错误);
        if (响应) {
            yyjson_doc_free(响应);
        }
        状态->虚拟屏幕号 = 0;
        if (结果 != AG_OK) {
            return 工具错误(输出, "%s",
                            错误 && 错误->消息[0]
                                    ? 错误->消息
                                    : "cannot close virtual screen");
        }
        char *文本 = 复制文本("{\"ok\":true,\"created\":false}");
        if (!文本) {
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, 文本);
        return AG_OK;
    }

    if (strcmp(动作, "return") == 0 || strcmp(动作, "restore") == 0) {
        int 显示号 = 状态->虚拟屏幕号;
        if (显示号 <= 0) {
            yyjson_doc *状态文档 = NULL;
            if (虚拟屏幕接口(
                    状态, 执行,
                    "{\"op\":\"virtual_screen\",\"action\":\"state\"}",
                    &状态文档, 错误) == AG_OK && 状态文档) {
                更新虚拟屏幕号(状态, yyjson_doc_get_root(状态文档));
                yyjson_doc_free(状态文档);
                显示号 = 状态->虚拟屏幕号;
            }
        }
        if (显示号 <= 0) {
            char *文本 = 复制文本(
                "{\"ok\":true,\"returned\":false,"
                "\"note\":\"no virtual screen\"}");
            if (!文本) {
                return 工具错误(输出, "out of memory");
            }
            工具文本(输出, 文本);
            return AG_OK;
        }
        int 根任务[16];
        size_t 数量 = 收集显示根任务(状态, 执行, 显示号, 根任务, 16);
        int 移回 = 0;
        int 失败 = 0;
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            if (移动任务到显示(状态, 执行, 根任务[索引], 0)) {
                移回++;
            } else {
                失败++;
            }
        }
        if (失败 > 0) {
            return 工具错误(
                输出,
                "could not move %d of %zu task(s) back to the physical "
                "display; the virtual screen was left open", 失败, 数量);
        }
        yyjson_doc *关闭文档 = NULL;
        int 关闭码 = 虚拟屏幕接口(
            状态, 执行,
            "{\"op\":\"virtual_screen\",\"action\":\"close\"}",
            &关闭文档, 错误);
        if (关闭文档) {
            yyjson_doc_free(关闭文档);
        }
        状态->虚拟屏幕号 = 0;
        yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
        if (!回包) {
            return 工具错误(输出, "out of memory");
        }
        yyjson_mut_val *根 = yyjson_mut_obj(回包);
        yyjson_mut_doc_set_root(回包, 根);
        yyjson_mut_obj_add_bool(回包, 根, "ok", true);
        yyjson_mut_obj_add_bool(回包, 根, "returned", true);
        yyjson_mut_obj_add_int(回包, 根, "display_id", 显示号);
        yyjson_mut_obj_add_int(回包, 根, "moved", 移回);
        yyjson_mut_obj_add_bool(回包, 根, "closed", 关闭码 == AG_OK);
        yyjson_mut_val *任务数组 = yyjson_mut_arr(回包);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_mut_arr_add_int(回包, 任务数组, 根任务[索引]);
        }
        yyjson_mut_obj_add_val(回包, 根, "tasks", 任务数组);
        size_t 长度 = 0;
        char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &长度);
        yyjson_mut_doc_free(回包);
        if (!JSON) {
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, JSON);
        return AG_OK;
    }

    int 显示号 = 0;
    if (显示号参数 > 0) {
        显示号 = 显示号参数;
        状态->虚拟屏幕号 = 显示号;
    } else {
        int 确保 = 确保虚拟屏幕(状态, 执行, 宽, 高, 密度, &显示号,
                                错误);
        if (确保 != AG_OK) {
            return 工具错误(输出, "%s",
                            错误 && 错误->消息[0]
                                    ? 错误->消息
                                    : "cannot create virtual screen");
        }
    }
    if (显示号 <= 0) {
        return 工具错误(输出, "no virtual display selected");
    }

    if (strcmp(动作, "ui") == 0) {
        yyjson_mut_doc *参数文档 = yyjson_mut_doc_new(NULL);
        if (!参数文档) {
            return 工具错误(输出, "out of memory");
        }
        yyjson_mut_val *参数根 = yyjson_mut_obj(参数文档);
        yyjson_mut_doc_set_root(参数文档, 参数根);
        yyjson_mut_obj_add_int(参数文档, 参数根, "display", 显示号);
        yyjson_mut_obj_add_bool(参数文档, 参数根, "all", 全部节点);
        yyjson_mut_obj_add_int(参数文档, 参数根, "max_nodes", 最大节点);
        if (包名[0]) {
            yyjson_mut_obj_add_strcpy(参数文档, 参数根, "package", 包名);
        }
        size_t 长度 = 0;
        char *参数 = yyjson_mut_write(参数文档, YYJSON_WRITE_NOFLAG,
                                       &长度);
        yyjson_mut_doc_free(参数文档);
        if (!参数) {
            return 工具错误(输出, "out of memory");
        }
        yyjson_doc *响应 = NULL;
        int 助手 = 调用助手JSON(状态, 执行, "dump", 参数, &响应, 错误);
        free(参数);
        if (助手 != AG_OK || !响应) {
            return 工具错误(
                输出, "%s",
                错误 && 错误->消息[0]
                        ? 错误->消息
                        : "virtual screen UI requires the adb/root "
                          "uiautomator helper");
        }
        const char *文本 = yyjson_get_str(
            yyjson_obj_get(yyjson_doc_get_root(响应), "text"));
        if (!文本) {
            yyjson_doc_free(响应);
            return 工具错误(输出, "virtual UI returned no tree");
        }
        char *副本 = 复制文本(文本);
        yyjson_doc_free(响应);
        if (!副本) {
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, 副本);
        return AG_OK;
    }

    if (strcmp(动作, "tap_text") == 0) {
        if (!文本[0] && !标识[0] && !描述[0]) {
            return 工具错误(输出,
                            "tap_text requires text, resource_id, or desc");
        }
        yyjson_mut_doc *参数文档 = yyjson_mut_doc_new(NULL);
        if (!参数文档) {
            return 工具错误(输出, "out of memory");
        }
        yyjson_mut_val *参数根 = yyjson_mut_obj(参数文档);
        yyjson_mut_doc_set_root(参数文档, 参数根);
        yyjson_mut_obj_add_int(参数文档, 参数根, "display", 显示号);
        if (文本[0]) {
            yyjson_mut_obj_add_strcpy(参数文档, 参数根, "text", 文本);
        }
        if (标识[0]) {
            yyjson_mut_obj_add_strcpy(参数文档, 参数根,
                                      "resource_id", 标识);
        }
        if (描述[0]) {
            yyjson_mut_obj_add_strcpy(参数文档, 参数根, "desc", 描述);
        }
        yyjson_mut_obj_add_int(参数文档, 参数根, "index", 序号);
        yyjson_mut_obj_add_bool(参数文档, 参数根, "exact", 精确);
        yyjson_mut_obj_add_int(参数文档, 参数根, "wait_ms", 等待);
        size_t 长度 = 0;
        char *参数 = yyjson_mut_write(参数文档, YYJSON_WRITE_NOFLAG,
                                       &长度);
        yyjson_mut_doc_free(参数文档);
        if (!参数) {
            return 工具错误(输出, "out of memory");
        }
        yyjson_doc *响应 = NULL;
        int 助手 = 调用助手JSON(状态, 执行, "tap_text", 参数, &响应,
                                错误);
        free(参数);
        if (助手 != AG_OK || !响应) {
            return 工具错误(输出, "%s",
                            错误 && 错误->消息[0]
                                    ? 错误->消息
                                    : "virtual tap_text failed");
        }
        size_t 回包长度 = 0;
        char *JSON = yyjson_write(响应, YYJSON_WRITE_NOFLAG, &回包长度);
        yyjson_doc_free(响应);
        if (!JSON) {
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, JSON);
        return AG_OK;
    }

    if (strcmp(动作, "wait") == 0) {
        (void)等待毫秒(等待毫秒数, 执行);
        yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
        if (!回包) {
            return 工具错误(输出, "out of memory");
        }
        yyjson_mut_val *根2 = yyjson_mut_obj(回包);
        yyjson_mut_doc_set_root(回包, 根2);
        yyjson_mut_obj_add_bool(回包, 根2, "ok", true);
        yyjson_mut_obj_add_int(回包, 根2, "display_id", 显示号);
        yyjson_mut_obj_add_int(回包, 根2, "waited_ms", 等待毫秒数);
        size_t 长度 = 0;
        char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &长度);
        yyjson_mut_doc_free(回包);
        if (!JSON) {
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, JSON);
        return AG_OK;
    }

    if (strcmp(动作, "open") == 0) {
        yyjson_doc *响应 = NULL;
        int 结果 = 虚拟屏幕接口(
            状态, 执行,
            "{\"op\":\"virtual_screen\",\"action\":\"state\"}",
            &响应, 错误);
        if (结果 != AG_OK || !响应) {
            return 工具错误(输出, "%s",
                            错误 && 错误->消息[0]
                                    ? 错误->消息
                                    : "virtual screen state failed");
        }
        更新虚拟屏幕号(状态, yyjson_doc_get_root(响应));
        size_t 长度 = 0;
        char *JSON = yyjson_write(响应, YYJSON_WRITE_NOFLAG, &长度);
        yyjson_doc_free(响应);
        if (!JSON) {
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, JSON);
        return AG_OK;
    }

    if (strcmp(动作, "screenshot") == 0 ||
        strcmp(动作, "capture") == 0) {
        yyjson_mut_doc *调用 = yyjson_mut_doc_new(NULL);
        if (!调用) {
            return 工具错误(输出, "out of memory");
        }
        yyjson_mut_val *调用根 = yyjson_mut_obj(调用);
        yyjson_mut_doc_set_root(调用, 调用根);
        yyjson_mut_obj_add_str(调用, 调用根, "op", "virtual_screen");
        yyjson_mut_obj_add_str(调用, 调用根, "action", "screenshot");
        yyjson_mut_obj_add_int(调用, 调用根, "wait_ms", 等待);
        yyjson_mut_obj_add_int(调用, 调用根, "quality", 质量);
        size_t 长度 = 0;
        char *请求 = yyjson_mut_write(调用, YYJSON_WRITE_NOFLAG, &长度);
        yyjson_mut_doc_free(调用);
        if (!请求) {
            return 工具错误(输出, "out of memory");
        }
        yyjson_doc *响应 = NULL;
        int 结果 = 虚拟屏幕接口(状态, 执行, 请求, &响应, 错误);
        free(请求);
        if (结果 != AG_OK || !响应) {
            状态->虚拟屏幕号 = 0;
            return 工具错误(输出, "%s",
                            错误 && 错误->消息[0]
                                    ? 错误->消息
                                    : "virtual screen screenshot failed");
        }
        yyjson_val *回根 = yyjson_doc_get_root(响应);
        const char *路径 = yyjson_get_str(yyjson_obj_get(回根, "path"));
        const char *MIME = yyjson_get_str(yyjson_obj_get(回根, "mime"));
        if (!路径 || !*路径) {
            yyjson_doc_free(响应);
            return 工具错误(输出, "virtual screen returned no image path");
        }
        yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
        if (!回包) {
            yyjson_doc_free(响应);
            return 工具错误(输出, "out of memory");
        }
        yyjson_mut_val *根2 = yyjson_mut_obj(回包);
        yyjson_mut_doc_set_root(回包, 根2);
        yyjson_mut_obj_add_bool(回包, 根2, "ok", true);
        yyjson_mut_obj_add_int(回包, 根2, "display_id", 显示号);
        yyjson_mut_obj_add_strcpy(回包, 根2, "path", 路径);
        yyjson_mut_obj_add_strcpy(回包, 根2, "mime",
                                  MIME && *MIME ? MIME : "image/jpeg");
        const char *键名[] = {"width", "height", "bytes", "age_ms"};
        for (size_t 索引 = 0;
             索引 < sizeof(键名) / sizeof(键名[0]); 索引++) {
            yyjson_val *值 = yyjson_obj_get(回根, 键名[索引]);
            if (yyjson_is_int(值)) {
                yyjson_mut_obj_add_int(回包, 根2, 键名[索引],
                                       yyjson_get_sint(值));
            }
        }
        yyjson_mut_obj_add_bool(回包, 根2, "attach", 附加);
        yyjson_doc_free(响应);
        size_t 回包长度 = 0;
        char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG,
                                       &回包长度);
        yyjson_mut_doc_free(回包);
        if (!JSON) {
            return 工具错误(输出, "out of memory");
        }
        工具文本(输出, JSON);
        return AG_OK;
    }

    ag_buf 命令;
    初始化缓冲(&命令);
    int64_t 超时毫秒 = 20000;
    bool 构建成功 = true;
    if (strcmp(动作, "launch") == 0) {
        if (!地址[0] && !包名[0]) {
            构建成功 = false;
        } else {
            /* 纯包名启动时优先把已有任务整体搬到虚拟屏：既保留应用状态，
             * 也绕过 singleTask/singleInstance 不能开第二实例的限制。 */
            if (!地址[0] && !活动[0] && 包名[0] && !新鲜 &&
                包名安全(包名)) {
                int 根任务号 = 0;
                if (查找包根任务(状态, 执行, 包名, 0, &根任务号) &&
                    移动任务到显示(状态, 执行, 根任务号, 显示号)) {
                    (void)等待毫秒(800, 执行);
                    if (包在虚拟屏有任务(状态, 执行, 显示号, 包名) != 0) {
                        释放缓冲(&命令);
                        return 输出已移动(输出, 显示号, 根任务号);
                    }
                }
            }
            缓冲追加格式(&命令, "am start --display %d "
                                 "-f 0x18000000", 显示号);
            if (地址[0]) {
                缓冲追加字符串(&命令,
                               " -a android.intent.action.VIEW -d ");
                构建成功 = 追加引号(&命令, 地址);
                if (构建成功 && 包名[0]) {
                    缓冲追加字符串(&命令, " -p ");
                    构建成功 = 追加引号(&命令, 包名);
                }
            } else if (活动[0]) {
                char 组件[512];
                if (活动[0] == '.') {
                    snprintf(组件, sizeof(组件), "%s%s", 包名, 活动);
                } else {
                    snprintf(组件, sizeof(组件), "%s/%s", 包名, 活动);
                }
                缓冲追加字符串(&命令, " -n ");
                构建成功 = 追加引号(&命令, 组件);
            } else {
                char 组件[512] = {0};
                if (解析启动组件(状态, 执行, 包名, 组件,
                                 sizeof(组件))) {
                    缓冲追加字符串(&命令, " -n ");
                    构建成功 = 追加引号(&命令, 组件);
                } else {
                    缓冲追加字符串(
                        &命令,
                        " -a android.intent.action.MAIN "
                        "-c android.intent.category.LAUNCHER -p ");
                    构建成功 = 追加引号(&命令, 包名);
                }
            }
            if (构建成功) {
                构建成功 = 缓冲追加字符串(
                    &命令,
                    " </dev/null >/dev/null 2>&1 & sleep 1; "
                    "echo launched");
            }
        }
    } else if (strcmp(动作, "tap") == 0 ||
               strcmp(动作, "long_press") == 0) {
        bool 长按 = strcmp(动作, "long_press") == 0;
        if (!yyjson_is_int(x值) || !yyjson_is_int(y值)) {
            构建成功 = false;
        } else {
            缓冲追加格式(
                &命令, "input -d %d %s %lld %lld", 显示号,
                长按 ? "swipe" : "tap", (long long) x, (long long) y);
            if (长按) {
                缓冲追加格式(&命令, " %lld %lld 600",
                             (long long) x, (long long) y);
            }
            超时毫秒 = 10000;
        }
    } else if (strcmp(动作, "scroll") == 0) {
        int 屏宽 = 状态->虚拟屏幕宽 > 0 ? 状态->虚拟屏幕宽 : 720;
        int 屏高 = 状态->虚拟屏幕高 > 0 ? 状态->虚拟屏幕高 : 1600;
        bool 垂直方向 = strcmp(方向, "up") == 0 ||
                        strcmp(方向, "down") == 0;
        int64_t 半程 = (垂直方向 ? 屏高 : 屏宽) * 百分比 / 200;
        if (半程 < 20) {
            半程 = 20;
        }
        int 中x = 屏宽 / 2;
        int 中y = 屏高 / 2;
        int 起x = 中x, 起y = 中y, 止x = 中x, 止y = 中y;
        if (strcmp(方向, "up") == 0) {
            起y = 中y + (int)半程;
            止y = 中y - (int)半程;
        } else if (strcmp(方向, "down") == 0) {
            起y = 中y - (int)半程;
            止y = 中y + (int)半程;
        } else if (strcmp(方向, "left") == 0) {
            起x = 中x + (int)半程;
            止x = 中x - (int)半程;
        } else if (strcmp(方向, "right") == 0) {
            起x = 中x - (int)半程;
            止x = 中x + (int)半程;
        } else {
            构建成功 = false;
        }
        if (构建成功) {
            缓冲追加格式(&命令,
                         "input -d %d swipe %d %d %d %d %lld",
                         显示号, 起x, 起y, 止x, 止y, (long long)时长);
            超时毫秒 = 15000;
        }
    } else if (strcmp(动作, "swipe") == 0) {
        if (!yyjson_is_int(x1值) || !yyjson_is_int(y1值) ||
            !yyjson_is_int(x2值) || !yyjson_is_int(y2值)) {
            构建成功 = false;
        } else {
            缓冲追加格式(&命令,
                         "input -d %d swipe %lld %lld %lld %lld %lld",
                         显示号, (long long)x1, (long long)y1,
                         (long long)x2, (long long)y2, (long long)时长);
            超时毫秒 = 15000;
        }
    } else if (strcmp(动作, "key") == 0) {
        const char *映射 = 虚拟键名(键);
        if (!映射 && !键名安全(键)) {
            构建成功 = false;
        } else {
            for (int64_t 索引 = 0; 索引 < 次数 && 构建成功; 索引++) {
                if (索引 > 0) {
                    构建成功 = 缓冲追加字符串(&命令, "; ");
                }
                if (构建成功) {
                    构建成功 = 缓冲追加格式(
                        &命令, "input -d %d keyevent ", 显示号);
                }
                if (构建成功) {
                    构建成功 = 追加引号(&命令, 映射 ? 映射 : 键);
                }
            }
            超时毫秒 = 10000;
        }
    } else if (strcmp(动作, "type") == 0) {
        if (!文本[0]) {
            构建成功 = false;
        } else {
            yyjson_mut_doc *参数文档 = yyjson_mut_doc_new(NULL);
            if (!参数文档) {
                释放缓冲(&命令);
                return 工具错误(输出, "out of memory");
            }
            yyjson_mut_val *参数根 = yyjson_mut_obj(参数文档);
            yyjson_mut_doc_set_root(参数文档, 参数根);
            yyjson_mut_obj_add_int(参数文档, 参数根, "display", 显示号);
            yyjson_mut_obj_add_strcpy(参数文档, 参数根, "text", 文本);
            yyjson_mut_obj_add_bool(参数文档, 参数根, "clear", 清空);
            yyjson_mut_obj_add_bool(参数文档, 参数根, "replace", 替换);
            yyjson_mut_obj_add_bool(参数文档, 参数根, "submit", 提交);
            if (yyjson_is_int(x值) && yyjson_is_int(y值)) {
                yyjson_mut_obj_add_int(参数文档, 参数根, "x", x);
                yyjson_mut_obj_add_int(参数文档, 参数根, "y", y);
            }
            size_t 长度 = 0;
            char *参数 = yyjson_mut_write(参数文档, YYJSON_WRITE_NOFLAG,
                                           &长度);
            yyjson_mut_doc_free(参数文档);
            if (!参数) {
                释放缓冲(&命令);
                return 工具错误(输出, "out of memory");
            }
            yyjson_doc *响应 = NULL;
            int 助手 = 调用助手JSON(状态, 执行, "type", 参数, &响应,
                                    错误);
            free(参数);
            if (助手 == AG_OK && 响应) {
                size_t 回包长度 = 0;
                char *JSON = yyjson_write(响应, YYJSON_WRITE_NOFLAG,
                                           &回包长度);
                yyjson_doc_free(响应);
                释放缓冲(&命令);
                if (!JSON) {
                    return 工具错误(输出, "out of memory");
                }
                工具文本(输出, JSON);
                return AG_OK;
            }
            if (!文本安全(文本)) {
                释放缓冲(&命令);
                return 工具错误(
                    输出,
                    "virtual screen non-ASCII text needs the adb/root "
                    "uiautomator helper: %s",
                    错误 && 错误->消息[0] ? 错误->消息
                                          : "helper unavailable");
            }
            缓冲追加格式(&命令, "input -d %d text ", 显示号);
            构建成功 = 追加引号(&命令, 文本);
            超时毫秒 = 15000;
        }
    } else {
        释放缓冲(&命令);
        return 工具错误(输出,
                        "unknown virtual screen action (use open, close, "
                        "state, launch, screenshot, tap, swipe, long_press, "
                        "key, or type)");
    }
    if (!构建成功 || 命令.长度 == 0) {
        释放缓冲(&命令);
        return 工具错误(输出, "invalid parameters for virtual screen action %s",
                        动作);
    }
    int 结果 = 执行虚拟命令(状态, 执行, &命令, 超时毫秒, 动作, 显示号,
                            输出, 错误);
    释放缓冲(&命令);
    if (结果 == AG_OK && !输出->是错误 &&
        strcmp(动作, "launch") == 0 && 包名[0] && 包名安全(包名)) {
        /* am start 可能成功但系统复用了物理屏上的 singleTask 任务，应用
         * 并没有真的出现在虚拟屏幕上；用 am stack list 核对一次。 */
        (void)等待毫秒(1200, 执行);
        int 验证 = 包在虚拟屏有任务(状态, 执行, 显示号, 包名);
        if (验证 == 0) {
            (void)等待毫秒(1500, 执行);
            验证 = 包在虚拟屏有任务(状态, 执行, 显示号, 包名);
        }
        if (验证 == 0 && !新鲜 && 包名安全(包名)) {
            int 根任务号 = 0;
            if (查找包根任务(状态, 执行, 包名, 0, &根任务号) &&
                移动任务到显示(状态, 执行, 根任务号, 显示号)) {
                (void)等待毫秒(800, 执行);
                验证 = 包在虚拟屏有任务(状态, 执行, 显示号, 包名);
                if (验证 != 0) {
                    return 输出已移动(输出, 显示号, 根任务号);
                }
            }
        }
        if (验证 == 0) {
            if (输出->文本) {
                free(输出->文本);
                输出->文本 = NULL;
            }
            设置错误(错误, AG_ERR_IO,
                    "package task did not appear on the virtual display");
            return 工具错误(
                输出,
                "launch command succeeded but %s has no task on the "
                "virtual display, and no existing task could be moved. "
                "Use fresh=false (default) or choose another app.", 包名);
        }
    }
    return 结果;
}

static void 设备插件卸载(void *用户)
{
    设备状态 *状态 = (设备状态 *)用户;
    if (状态) {
        停止原始输入线程(状态);
        adb客户端关闭连接(&状态->原始输入ADB);
        adb客户端关闭连接(&状态->内置ADB);
        pthread_mutex_destroy(&状态->原始输入锁);
        free(状态);
    }
}

static const char *配置字符串(yyjson_val *根, const char *键,
                             const char *默认值)
{
    yyjson_val *值 = yyjson_obj_get(根, 键);
    return (yyjson_is_str(值) && *yyjson_get_str(值))
               ? yyjson_get_str(值)
               : 默认值;
}

static int64_t 配置整数(yyjson_val *根, const char *键, int64_t 默认值)
{
    yyjson_val *值 = yyjson_obj_get(根, 键);
    return yyjson_is_int(值) ? yyjson_get_sint(值) : 默认值;
}

static bool 配置布尔(yyjson_val *根, const char *键, bool 默认值)
{
    yyjson_val *值 = yyjson_obj_get(根, 键);
    return yyjson_is_bool(值) ? yyjson_get_bool(值) : 默认值;
}

static void 解析设备配置(设备状态 *状态, const char *配置JSON)
{
    设备后端 后端 = 设备后端_自动;
    bool 认证显式 = false;
    yyjson_doc *文档 = NULL;
    if (配置JSON && *配置JSON) {
        文档 = yyjson_read(配置JSON, strlen(配置JSON), 0);
    }
    yyjson_val *根 = 文档 ? yyjson_doc_get_root(文档) : NULL;
    if (根 && yyjson_is_obj(根)) {
        const char *后端名 = 配置字符串(根, "backend", "auto");
        if (strcmp(后端名, "adb") == 0) {
            后端 = 设备后端_ADB;
        } else if (strcmp(后端名, "su") == 0) {
            后端 = 设备后端_SU;
        } else if (strcmp(后端名, "accessibility") == 0) {
            /* 旧配置：设备控制不再使用无障碍，迁移到 ADB。 */
            后端 = 设备后端_ADB;
        } else if (strcmp(后端名, "shell") == 0) {
            后端 = 设备后端_本地外壳;
        }
        复制字符串(状态->ADB路径, 配置字符串(根, "adb", "adb"),
                    sizeof(状态->ADB路径));
        复制字符串(状态->ADB模式, 配置字符串(根, "adb_mode", "auto"),
                    sizeof(状态->ADB模式));
        复制字符串(状态->ADB主机, 配置字符串(根, "adb_host", "127.0.0.1"),
                    sizeof(状态->ADB主机));
        int64_t 端口 = 配置整数(根, "adb_port", 5555);
        if (端口 > 0 && 端口 <= 65535) {
            状态->ADB端口 = (int)端口;
        }
        复制字符串(状态->ADB密钥, 配置字符串(根, "adb_key", ""),
                    sizeof(状态->ADB密钥));
        const char *认证 = 配置字符串(根, "adb_auth", "");
        if (*认证) {
            复制字符串(状态->ADB认证, 认证, sizeof(状态->ADB认证));
            认证显式 = true;
        }
#ifdef __ANDROID__
        复制字符串(状态->SU路径, 配置字符串(根, "su", "/system/bin/su"),
                    sizeof(状态->SU路径));
#else
        复制字符串(状态->SU路径, 配置字符串(根, "su", "su"),
                    sizeof(状态->SU路径));
#endif
        复制字符串(状态->序列号, 配置字符串(根, "serial", ""),
                    sizeof(状态->序列号));
        状态->允许外壳 = 配置布尔(根, "allow_shell", true);
        int64_t 超时 = 配置整数(根, "command_timeout_ms", 20000);
        if (超时 < 1000) 超时 = 1000;
        if (超时 > 120000) 超时 = 120000;
        状态->命令超时毫秒 = 超时;
        复制字符串(状态->截图目录,
                    配置字符串(根, "screenshot_dir", ".agent/device"),
                    sizeof(状态->截图目录));
    }
    if (文档) {
        yyjson_doc_free(文档);
    }
    const char *环境后端 = getenv("AGENT_DEVICE_BACKEND");
    if (环境后端 && *环境后端 && 后端 == 设备后端_自动) {
        if (strcmp(环境后端, "adb") == 0) 后端 = 设备后端_ADB;
        else if (strcmp(环境后端, "su") == 0) 后端 = 设备后端_SU;
        else if (strcmp(环境后端, "accessibility") == 0) {
            后端 = 设备后端_无障碍;
        }
        else if (strcmp(环境后端, "shell") == 0) 后端 = 设备后端_本地外壳;
    }
    const char *环境序列 = getenv("AGENT_DEVICE_SERIAL");
    if (环境序列 && *环境序列 && !状态->序列号[0]) {
        复制字符串(状态->序列号, 环境序列, sizeof(状态->序列号));
    }
    const char *环境主机 = getenv("AGENT_DEVICE_ADB_HOST");
    if (环境主机 && *环境主机 && !状态->ADB主机[0]) {
        复制字符串(状态->ADB主机, 环境主机, sizeof(状态->ADB主机));
    }
    const char *环境端口 = getenv("AGENT_DEVICE_ADB_PORT");
    if (环境端口 && *环境端口 && 状态->ADB端口 <= 0) {
        状态->ADB端口 = atoi(环境端口);
    }
    状态->后端 = 后端;
    if (!状态->ADB路径[0]) {
        复制字符串(状态->ADB路径, "adb", sizeof(状态->ADB路径));
    }
    if (!状态->ADB模式[0]) {
        复制字符串(状态->ADB模式, "auto", sizeof(状态->ADB模式));
    }
    if (!状态->ADB主机[0]) {
        复制字符串(状态->ADB主机, "127.0.0.1", sizeof(状态->ADB主机));
    }
    if (状态->ADB端口 <= 0 || 状态->ADB端口 > 65535) {
        状态->ADB端口 = 5555;
    }
    if (!状态->ADB密钥[0]) {
        const char *数据目录 = getenv("AGENT_APP_DATA_DIR");
        const char *家目录 = getenv("HOME");
        if (数据目录 && *数据目录) {
            snprintf(状态->ADB密钥, sizeof(状态->ADB密钥),
                     "%s/adbkey.der", 数据目录);
        } else if (家目录 && *家目录) {
            snprintf(状态->ADB密钥, sizeof(状态->ADB密钥),
                     "%s/.cache/androidagent/adbkey.der", 家目录);
        } else {
            复制字符串(状态->ADB密钥, ".agent/device/adbkey.der",
                        sizeof(状态->ADB密钥));
        }
    }
    if (状态->ADB密钥[0]) {
        adb无线配置 无线;
        ag_error 无线错误;
        清空错误(&无线错误);
        if (adb读取无线配置(状态->ADB密钥, &无线, &无线错误) == AG_OK &&
            无线.已配置) {
            状态->ADB无线已配对 = true;
            复制字符串(状态->ADB无线主机,
                        无线.主机[0] ? 无线.主机 : "127.0.0.1",
                        sizeof(状态->ADB无线主机));
            状态->ADB无线端口 = 无线.端口;
            复制字符串(状态->ADB设备GUID, 无线.设备GUID,
                        sizeof(状态->ADB设备GUID));
            if (!认证显式 && 无线.授权[0]) {
                复制字符串(状态->ADB认证, 无线.授权,
                            sizeof(状态->ADB认证));
            }
        }
    }
    if (!状态->ADB认证[0] ||
        (strcmp(状态->ADB认证, "wireless") != 0 &&
         strcmp(状态->ADB认证, "classic") != 0)) {
        复制字符串(状态->ADB认证, "classic", sizeof(状态->ADB认证));
    }
    if (!状态->SU路径[0]) {
#ifdef __ANDROID__
        复制字符串(状态->SU路径, "/system/bin/su", sizeof(状态->SU路径));
#else
        复制字符串(状态->SU路径, "su", sizeof(状态->SU路径));
#endif
    }
    if (!状态->截图目录[0]) {
        复制字符串(状态->截图目录, ".agent/device",
                    sizeof(状态->截图目录));
    }
    if (状态->命令超时毫秒 <= 0) {
        状态->命令超时毫秒 = 20000;
    }
}

/* ------------------------------------------------------------------------- */
/* device.input：最近输入事件（ADB/root 的 dumpsys input）                      */
/* ------------------------------------------------------------------------- */

static void 取字段值(const char *行, const char *键, char *输出, size_t 容量)
{
    if (!输出 || 容量 == 0) {
        return;
    }
    输出[0] = '\0';
    const char *起点 = strstr(行, 键);
    if (!起点) {
        return;
    }
    起点 += strlen(键);
    size_t 长度 = 0;
    while (*起点 && *起点 != ',' && *起点 != ')' && *起点 != ' ' &&
           长度 + 1 < 容量) {
        输出[长度++] = *起点++;
    }
    输出[长度] = '\0';
}

static bool 取整数字段(const char *行, const char *键, int64_t *值)
{
    const char *起点 = strstr(行, 键);
    if (!起点) {
        return false;
    }
    char *结束 = NULL;
    long long 结果 = strtoll(起点 + strlen(键), &结束, 10);
    if (结束 == 起点 + strlen(键)) {
        return false;
    }
    *值 = (int64_t)结果;
    return true;
}

static void 小写拷贝(char *输出, size_t 容量, const char *输入)
{
    size_t 索引 = 0;
    for (; 输入 && 输入[索引] && 索引 + 1 < 容量; 索引++) {
        char 字符 = 输入[索引];
        输出[索引] = 字符 >= 'A' && 字符 <= 'Z'
                         ? (char)(字符 - 'A' + 'a') : 字符;
    }
    输出[索引] = '\0';
}

#if 0
/* 旧草稿：文档所有权不清，保留占位，下面重新实现。 */
static yyjson_mut_val *解析最近输入(设备状态 *状态, const char *JSON,
                                   ag_error *错误)
{
    (void)状态;
    yyjson_doc *请求 = yyjson_read(JSON && *JSON ? JSON : "{}",
                                   JSON && *JSON ? strlen(JSON) : 2, 0);
    yyjson_val *根 = 请求 ? yyjson_doc_get_root(请求) : NULL;
    int64_t since = 0;
    int64_t limit = 20;
    int64_t max_age = 5000;
    if (根 && yyjson_is_obj(根)) {
        yyjson_val *值 = yyjson_obj_get(根, "since_ms");
        if (yyjson_is_int(值)) {
            since = yyjson_get_sint(值);
        }
        值 = yyjson_obj_get(根, "limit");
        if (yyjson_is_int(值)) {
            limit = yyjson_get_sint(值);
        }
        值 = yyjson_obj_get(根, "max_age_ms");
        if (yyjson_is_int(值)) {
            max_age = yyjson_get_sint(值);
        }
    }
    if (请求) {
        yyjson_doc_free(请求);
    }
    if (limit < 1) {
        limit = 1;
    }
    if (limit > 50) {
        limit = 50;
    }
    if (max_age < 0) {
        max_age = 0;
    }
    if (max_age > 60000) {
        max_age = 60000;
    }

    ag_tool_exec 执行 = {0};
    执行.插件上下文 = 状态 ? 状态->上下文 : 0;
    命令结果 结果;
    初始化命令结果(&结果);
    int 结果码 = 执行设备命令(状态, "dumpsys input", 8000,
                              4u * 1024u * 1024u, &执行, &结果, 错误);
    if (结果码 != AG_OK) {
        yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *对象 = 回包 ? yyjson_mut_obj(回包) : NULL;
        if (!回包 || !对象) {
            释放命令结果(&结果);
            if (回包) yyjson_mut_doc_free(回包);
            return NULL;
        }
        yyjson_mut_doc_set_root(回包, 对象);
        yyjson_mut_obj_add_bool(回包, 对象, "ok", false);
        yyjson_mut_obj_add_str(回包, 对象, "code", "device_error");
        yyjson_mut_obj_add_strcpy(回包, 对象, "error",
                                  错误 && 错误->消息[0] ? 错误->消息
                                                        : "dumpsys input failed");
        释放命令结果(&结果);
        return yyjson_mut_doc_get_root(回包);
    }

    yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *对象 = 回包 ? yyjson_mut_obj(回包) : NULL;
    yyjson_mut_val *数组 = 回包 ? yyjson_mut_arr(回包) : NULL;
    if (!回包 || !对象 || !数组) {
        释放命令结果(&结果);
        if (回包) yyjson_mut_doc_free(回包);
        return NULL;
    }
    yyjson_mut_doc_set_root(回包, 对象);
    yyjson_mut_obj_add_val(回包, 对象, "events", 数组);
    yyjson_mut_obj_add_bool(回包, 对象, "ok", true);
    yyjson_mut_obj_add_str(回包, 对象, "source", "dumpsys input");

    int64_t 现在 = 当前毫秒();
    int64_t 最新时间 = since;
    size_t 数量 = 0;
    char *保存 = NULL;
    char *行 = 结果.标准输出.数据
                   ? strtok_r(结果.标准输出.数据, "\n", &保存) : NULL;
    while (行 && 数量 < (size_t)limit) {
        while (*行 == ' ' || *行 == '\t') {
            行++;
        }
        bool 是动作 = strncmp(行, "MotionEvent(", 12) == 0;
        bool 是按键 = strncmp(行, "KeyEvent(", 9) == 0;
        if (!是动作 && !是按键) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        int64_t 设备标识 = 0;
        if (取整数字段(行, "deviceId=", &设备标识) && 设备标识 < 0) {
            /* adb shell input / 设备工具注入的事件是 deviceId=-1，
             * 不是用户物理输入；感知只上报真实设备事件。 */
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        char 来源字段[64] = {0};
        取字段值(行, "source=", 来源字段, sizeof(来源字段));
        if (是动作 &&
            !(strstr(来源字段, "TOUCHSCREEN") ||
              strstr(来源字段, "MOUSE") ||
              strstr(来源字段, "STYLUS"))) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        if (是按键 && 来源字段[0] &&
            !(strstr(来源字段, "KEYBOARD") ||
              strstr(来源字段, "DPAD"))) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        int64_t 年龄 = -1;
        if (!取整数字段(行, "age=", &年龄) || 年龄 < 0 || 年龄 > max_age) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        int64_t 时间 = 现在 - 年龄;
        if (时间 <= since) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        char 动作[32];
        取字段值(行, "action=", 动作, sizeof(动作));
        if (是按键 && strcmp(动作, "UP") == 0) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        if (时间 > 最新时间) {
            最新时间 = 时间;
        }
        yyjson_mut_val *事件 = yyjson_mut_obj(回包);
        char 小写动作[32];
        小写拷贝(小写动作, sizeof(小写动作), 动作);
        if (是动作) {
            char 来源[64];
            取字段值(行, "source=", 来源, sizeof(来源));
            bool 鼠标 = strstr(来源, "MOUSE") != NULL;
            double x = 0;
            double y = 0;
            const char *指针 = strstr(行, "pointers=[");
            if (指针) {
                const char *左括号 = strchr(指针, '(');
                if (左括号) {
                    char *结束 = NULL;
                    x = strtod(左括号 + 1, &结束);
                    if (结束 && *结束 == ',') {
                        y = strtod(结束 + 1, NULL);
                    }
                }
            }
            yyjson_mut_obj_add_str(回包, 事件, "kind",
                                    鼠标 ? "mouse" : "touch");
            yyjson_mut_obj_add_strcpy(回包, 事件, "action", 小写动作);
            yyjson_mut_obj_add_real(回包, 事件, "x", x);
            yyjson_mut_obj_add_real(回包, 事件, "y", y);
            char 文本[128];
            snprintf(文本, sizeof(文本), "%s x=%.1f y=%.1f",
                     小写动作[0] ? 小写动作 : "move", x, y);
            yyjson_mut_obj_add_strcpy(回包, 事件, "text", 文本);
        } else {
            char 键[64];
            取字段值(行, "keyCode=", 键, sizeof(键));
            yyjson_mut_obj_add_str(回包, 事件, "kind", "key");
            yyjson_mut_obj_add_strcpy(回包, 事件, "action", 小写动作);
            yyjson_mut_obj_add_strcpy(回包, 事件, "text", 键);
        }
        yyjson_mut_obj_add_int(回包, 事件, "age_ms", 年龄);
        yyjson_mut_obj_add_int(回包, 事件, "time_ms", 时间);
        yyjson_mut_arr_add_val(数组, 事件);
        数量++;
        行 = strtok_r(NULL, "\n", &保存);
    }
    yyjson_mut_obj_add_int(回包, 对象, "next_since", 最新时间);
    yyjson_mut_obj_add_int(回包, 对象, "count", (int64_t)数量);
    释放命令结果(&结果);
    return yyjson_mut_doc_get_root(回包);
}

static int 设备输入请求(void *用户, const char *请求JSON, ag_buf *响应,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    if (!状态 || !响应) {
        设置错误(错误, AG_ERR_INVALID, "invalid device input request");
        return AG_ERR_INVALID;
    }
    yyjson_doc *文档 = yyjson_read(请求JSON && *请求JSON ? 请求JSON : "{}",
                                   请求JSON && *请求JSON
                                       ? strlen(请求JSON) : 2, 0);
    yyjson_val *根 = 文档 ? yyjson_doc_get_root(文档) : NULL;
    const char *操作 = "recent";
    if (根 && yyjson_is_obj(根)) {
        yyjson_val *值 = yyjson_obj_get(根, "op");
        if (yyjson_is_str(值)) {
            操作 = yyjson_get_str(值);
        }
    }
    if (strcmp(操作, "status") == 0) {
        ag_error 准备错误;
        清空错误(&准备错误);
        ag_tool_exec 执行 = {0};
        执行.插件上下文 = 状态->上下文;
        int 结果码 = 准备后端(状态, &执行, &准备错误);
        yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *对象 = 回包 ? yyjson_mut_obj(回包) : NULL;
        if (!回包 || !对象) {
            if (文档) yyjson_doc_free(文档);
            if (回包) yyjson_mut_doc_free(回包);
            return AG_ERR_NOMEM;
        }
        yyjson_mut_doc_set_root(回包, 对象);
        const char *后端 = 状态->解析后端 == 设备后端_ADB
                                ? "adb"
                                : (状态->解析后端 == 设备后端_SU ? "root"
                                                                : "accessibility");
        bool 可用 = 结果码 == AG_OK &&
                    (状态->解析后端 == 设备后端_ADB ||
                     状态->解析后端 == 设备后端_SU);
        yyjson_mut_obj_add_bool(回包, 对象, "ok", true);
        yyjson_mut_obj_add_bool(回包, 对象, "available", 可用);
        yyjson_mut_obj_add_str(回包, 对象, "backend", 后端);
        yyjson_mut_obj_add_str(回包, 对象, "source", "dumpsys input");
        if (!可用) {
            yyjson_mut_obj_add_strcpy(
                回包, 对象, "error",
                准备错误.消息[0] ? 准备错误.消息
                                 : "input requires adb or root backend");
        }
        size_t 长度 = 0;
        char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &长度);
        yyjson_mut_doc_free(回包);
        if (文档) yyjson_doc_free(文档);
        if (!JSON) {
            return AG_ERR_NOMEM;
        }
        缓冲追加字符串(响应, JSON);
        free(JSON);
        return AG_OK;
    }
    if (文档) yyjson_doc_free(文档);
    yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
    /* 解析函数自己会重新解析请求，这里直接构造结果文档。 */
    yyjson_mut_val *结果根 = 解析最近输入(状态, 请求JSON, 错误);
    if (!结果根) {
        if (回包) yyjson_mut_doc_free(回包);
        return AG_ERR_IO;
    }
    /* 结果根属于另一个文档，不能直接搬到 回包；重新序列化更容易。 */
    if (回包) yyjson_mut_doc_free(回包);
    /* 解析最近输入的返回值由内部文档持有，调用方无法释放；改为直接写响应。
     * 上面的 API 设计需要调整：重新实现一次序列化。 */
    (void)结果根;
    return AG_ERR_IO;
}

static int 设备输入请求修正(void *用户, const char *请求JSON, ag_buf *响应,
                            ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    if (!状态 || !响应) {
        设置错误(错误, AG_ERR_INVALID, "invalid device input request");
        return AG_ERR_INVALID;
    }
    yyjson_doc *文档 = yyjson_read(请求JSON && *请求JSON ? 请求JSON : "{}",
                                   请求JSON && *请求JSON
                                       ? strlen(请求JSON) : 2, 0);
    yyjson_val *根 = 文档 ? yyjson_doc_get_root(文档) : NULL;
    const char *操作 = "recent";
    if (根 && yyjson_is_obj(根)) {
        yyjson_val *值 = yyjson_obj_get(根, "op");
        if (yyjson_is_str(值)) {
            操作 = yyjson_get_str(值);
        }
    }
    if (strcmp(操作, "status") == 0) {
        ag_error 准备错误;
        清空错误(&准备错误);
        ag_tool_exec 执行 = {0};
        执行.插件上下文 = 状态->上下文;
        int 结果码 = 准备后端(状态, &执行, &准备错误);
        yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
        if (!回包) {
            if (文档) yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
        yyjson_mut_val *对象 = yyjson_mut_obj(回包);
        yyjson_mut_doc_set_root(回包, 对象);
        const char *后端 = 状态->解析后端 == 设备后端_ADB
                                ? "adb"
                                : (状态->解析后端 == 设备后端_SU ? "root"
                                                                : "accessibility");
        bool 可用 = 结果码 == AG_OK &&
                    (状态->解析后端 == 设备后端_ADB ||
                     状态->解析后端 == 设备后端_SU);
        yyjson_mut_obj_add_bool(回包, 对象, "ok", true);
        yyjson_mut_obj_add_bool(回包, 对象, "available", 可用);
        yyjson_mut_obj_add_str(回包, 对象, "backend", 后端);
        yyjson_mut_obj_add_str(回包, 对象, "source", "dumpsys input");
        if (!可用) {
            yyjson_mut_obj_add_strcpy(
                回包, 对象, "error",
                准备错误.消息[0] ? 准备错误.消息
                                 : "input requires adb or root backend");
        }
        size_t 长度 = 0;
        char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &长度);
        yyjson_mut_doc_free(回包);
        if (文档) yyjson_doc_free(文档);
        if (!JSON) {
            return AG_ERR_NOMEM;
        }
        缓冲追加字符串(响应, JSON);
        free(JSON);
        return AG_OK;
    }
    if (文档) yyjson_doc_free(文档);
    /* recent 分支由下面的辅助函数生成独立文档并序列化。 */
    extern yyjson_mut_doc *解析最近输入文档(设备状态 *, const char *,
                                            ag_error *);
    yyjson_mut_doc *结果 = 解析最近输入文档(状态, 请求JSON, 错误);
    if (!结果) {
        return AG_ERR_IO;
    }
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(结果, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(结果);
    if (!JSON) {
        return AG_ERR_NOMEM;
    }
    缓冲追加字符串(响应, JSON);
    free(JSON);
    return AG_OK;
}

#endif

static yyjson_mut_doc *新输入回包(bool 成功)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    if (!根) {
        yyjson_mut_doc_free(文档);
        return NULL;
    }
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_bool(文档, 根, "ok", 成功);
    return 文档;
}

static yyjson_mut_doc *解析最近输入文档(设备状态 *状态, const char *JSON,
                                      ag_error *错误)
{
    yyjson_doc *请求 = yyjson_read(JSON && *JSON ? JSON : "{}",
                                   JSON && *JSON ? strlen(JSON) : 2, 0);
    yyjson_val *根 = 请求 ? yyjson_doc_get_root(请求) : NULL;
    int64_t 起点时间 = 0;
    int64_t 限制 = 200;
    int64_t 最大年龄 = 120000;
    if (根 && yyjson_is_obj(根)) {
        yyjson_val *值 = yyjson_obj_get(根, "since_ms");
        if (yyjson_is_int(值)) {
            起点时间 = yyjson_get_sint(值);
        }
        值 = yyjson_obj_get(根, "limit");
        if (yyjson_is_int(值)) {
            限制 = yyjson_get_sint(值);
        }
        值 = yyjson_obj_get(根, "max_age_ms");
        if (yyjson_is_int(值)) {
            最大年龄 = yyjson_get_sint(值);
        }
    }
    if (请求) {
        yyjson_doc_free(请求);
    }
    if (限制 < 1) {
        限制 = 1;
    }
    if (限制 > 500) {
        限制 = 500;
    }
    if (最大年龄 < 0) {
        最大年龄 = 0;
    }
    if (最大年龄 > 600000) {
        最大年龄 = 600000;
    }

    ag_tool_exec 执行 = {0};
    执行.插件上下文 = 状态 ? 状态->上下文 : 0;
    命令结果 结果;
    初始化命令结果(&结果);
    ag_error 本地错误;
    清空错误(&本地错误);
    /* 读接口不能顺手触发 ADB 连接：连接是 device_backend 的职责。
     * 后端未就绪时立即返回，否则 device.sense/access 的轮询会把
     * tools.device runner 占住，其他设备工具全部排队超时。 */
    if (!状态 || !状态->已启用 || !状态->已准备 ||
        (状态->解析后端 != 设备后端_ADB &&
         状态->解析后端 != 设备后端_SU)) {
        yyjson_mut_doc *回包 = 新输入回包(false);
        if (!回包) {
            return NULL;
        }
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_obj_add_str(回包, 对象, "code", "backend_not_ready");
        yyjson_mut_obj_add_str(回包, 对象, "error",
                               "device control backend is not connected");
        if (错误) {
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "device control backend is not connected");
        }
        return 回包;
    }
    int 结果码 = 执行设备命令(状态, "dumpsys input", 2500,
                              4u * 1024u * 1024u, &执行, &结果, &本地错误);
    if (结果码 != AG_OK) {
        yyjson_mut_doc *回包 = 新输入回包(false);
        释放命令结果(&结果);
        if (!回包) {
            return NULL;
        }
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_obj_add_str(回包, 对象, "code", "device_error");
        yyjson_mut_obj_add_strcpy(
            回包, 对象, "error",
            本地错误.消息[0] ? 本地错误.消息 : "dumpsys input failed");
        if (错误) {
            *错误 = 本地错误;
            if (!错误->消息[0]) {
                设置错误(错误, AG_ERR_IO, "dumpsys input failed");
            }
        }
        return 回包;
    }

    yyjson_mut_doc *回包 = 新输入回包(true);
    if (!回包) {
        释放命令结果(&结果);
        return NULL;
    }
    yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_val *数组 = yyjson_mut_arr(回包);
    if (!数组) {
        释放命令结果(&结果);
        yyjson_mut_doc_free(回包);
        return NULL;
    }
    yyjson_mut_obj_add_val(回包, 对象, "events", 数组);
    yyjson_mut_obj_add_str(回包, 对象, "source", "dumpsys input");

    int64_t 现在 = 当前毫秒();
    int64_t 最新时间 = 起点时间;
    size_t 数量 = 0;
    char *保存 = NULL;
    char *行 = 结果.标准输出.数据
                   ? strtok_r(结果.标准输出.数据, "\n", &保存) : NULL;
    while (行 && 数量 < (size_t)限制) {
        while (*行 == ' ' || *行 == '\t') {
            行++;
        }
        bool 是动作 = strncmp(行, "MotionEvent(", 12) == 0;
        bool 是按键 = strncmp(行, "KeyEvent(", 9) == 0;
        if (!是动作 && !是按键) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        int64_t 设备标识 = 0;
        if (取整数字段(行, "deviceId=", &设备标识) && 设备标识 < 0) {
            /* adb shell input / 设备工具注入的事件是 deviceId=-1，
             * 不是用户物理输入；感知只上报真实设备事件。 */
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        char 来源字段[64] = {0};
        取字段值(行, "source=", 来源字段, sizeof(来源字段));
        if (是动作 &&
            !(strstr(来源字段, "TOUCHSCREEN") ||
              strstr(来源字段, "MOUSE") ||
              strstr(来源字段, "STYLUS"))) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        if (是按键 && 来源字段[0] &&
            !(strstr(来源字段, "KEYBOARD") ||
              strstr(来源字段, "DPAD"))) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        int64_t 年龄 = -1;
        if (!取整数字段(行, "age=", &年龄) || 年龄 < 0 ||
            年龄 > 最大年龄) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        int64_t 时间 = 现在 - 年龄;
        if (时间 <= 起点时间) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        char 动作[32];
        取字段值(行, "action=", 动作, sizeof(动作));
        if (是按键 && strcmp(动作, "UP") == 0) {
            行 = strtok_r(NULL, "\n", &保存);
            continue;
        }
        if (时间 > 最新时间) {
            最新时间 = 时间;
        }
        yyjson_mut_val *事件 = yyjson_mut_obj(回包);
        char 小写动作[32];
        小写拷贝(小写动作, sizeof(小写动作), 动作);
        if (是动作) {
            char 来源[64];
            取字段值(行, "source=", 来源, sizeof(来源));
            bool 鼠标 = strstr(来源, "MOUSE") != NULL;
            double x = 0;
            double y = 0;
            const char *指针 = strstr(行, "pointers=[");
            if (指针) {
                const char *左括号 = strchr(指针, '(');
                if (左括号) {
                    char *结束 = NULL;
                    x = strtod(左括号 + 1, &结束);
                    if (结束 && *结束 == ',') {
                        y = strtod(结束 + 1, NULL);
                    }
                }
            }
            yyjson_mut_obj_add_str(回包, 事件, "kind",
                                    鼠标 ? "mouse" : "touch");
            yyjson_mut_obj_add_strcpy(回包, 事件, "action", 小写动作);
            yyjson_mut_obj_add_real(回包, 事件, "x", x);
            yyjson_mut_obj_add_real(回包, 事件, "y", y);
            char 文本[128];
            snprintf(文本, sizeof(文本), "%s x=%.1f y=%.1f",
                     小写动作[0] ? 小写动作 : "move", x, y);
            yyjson_mut_obj_add_strcpy(回包, 事件, "text", 文本);
        } else {
            char 键[64];
            取字段值(行, "keyCode=", 键, sizeof(键));
            yyjson_mut_obj_add_str(回包, 事件, "kind", "key");
            yyjson_mut_obj_add_strcpy(回包, 事件, "action", 小写动作);
            yyjson_mut_obj_add_strcpy(回包, 事件, "text", 键);
        }
        yyjson_mut_obj_add_int(回包, 事件, "age_ms", 年龄);
        yyjson_mut_obj_add_int(回包, 事件, "time_ms", 时间);
        yyjson_mut_arr_add_val(数组, 事件);
        数量++;
        行 = strtok_r(NULL, "\n", &保存);
    }
    yyjson_mut_obj_add_int(回包, 对象, "next_since", 最新时间);
    yyjson_mut_obj_add_int(回包, 对象, "count", (int64_t)数量);
    释放命令结果(&结果);
    return 回包;
}

static yyjson_mut_doc *生成界面快照JSON(设备状态 *状态, int64_t 限制)
{
    if (!状态) {
        return NULL;
    }
    if (限制 < 1) {
        限制 = 30;
    }
    if (限制 > 100) {
        限制 = 100;
    }
    ag_tool_exec 执行 = {0};
    执行.插件上下文 = 状态->上下文;
    界面树 树;
    char 焦点[512];
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 获取界面树(状态, &执行, &树, 焦点, sizeof(焦点),
                             NULL, &错误);
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        if (结果码 == AG_OK) {
            释放界面树(&树);
        }
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    if (结果码 != AG_OK) {
        yyjson_mut_obj_add_bool(文档, 根, "ok", false);
        yyjson_mut_obj_add_strcpy(文档, 根, "error",
                                  错误.消息[0] ? 错误.消息
                                                : "ui snapshot failed");
        return 文档;
    }
    yyjson_mut_obj_add_bool(文档, 根, "ok", true);
    yyjson_mut_obj_add_strcpy(文档, 根, "focus", 焦点);
    yyjson_mut_obj_add_int(文档, 根, "rotation", 树.旋转);
    yyjson_mut_obj_add_int(文档, 根, "width", 树.宽度);
    yyjson_mut_obj_add_int(文档, 根, "height", 树.高度);
    yyjson_mut_obj_add_bool(文档, 根, "truncated", 树.截断);
    yyjson_mut_val *节点数组 = yyjson_mut_arr(文档);
    yyjson_mut_obj_add_val(文档, 根, "nodes", 节点数组);
    size_t 输出 = 0;
    for (size_t 索引 = 0; 索引 < 树.数量 && 输出 < (size_t)限制;
         索引++) {
        const 界面节点 *节点 = &树.节点[索引];
        bool 有内容 = 节点->文本[0] || 节点->描述[0] || 节点->标识[0];
        if (!有内容 && !节点->可点击 && !节点->可编辑 &&
            !节点->已聚焦) {
            continue;
        }
        yyjson_mut_val *项 = yyjson_mut_arr_add_obj(文档, 节点数组);
        yyjson_mut_obj_add_strcpy(文档, 项, "class", 节点->类名);
        yyjson_mut_obj_add_strcpy(文档, 项, "text",
                                  节点->密码 ? "" : 节点->文本);
        yyjson_mut_obj_add_strcpy(文档, 项, "desc", 节点->描述);
        yyjson_mut_obj_add_strcpy(文档, 项, "resource_id", 节点->标识);
        yyjson_mut_obj_add_strcpy(文档, 项, "package", 节点->包名);
        yyjson_mut_val *边界 = yyjson_mut_arr(文档);
        yyjson_mut_arr_add_int(文档, 边界, 节点->左);
        yyjson_mut_arr_add_int(文档, 边界, 节点->上);
        yyjson_mut_arr_add_int(文档, 边界, 节点->右);
        yyjson_mut_arr_add_int(文档, 边界, 节点->下);
        yyjson_mut_obj_add_val(文档, 项, "bounds", 边界);
        yyjson_mut_obj_add_bool(文档, 项, "clickable", 节点->可点击);
        yyjson_mut_obj_add_bool(文档, 项, "long_clickable", 节点->长按);
        yyjson_mut_obj_add_bool(文档, 项, "editable", 节点->可编辑);
        yyjson_mut_obj_add_bool(文档, 项, "focused", 节点->已聚焦);
        yyjson_mut_obj_add_bool(文档, 项, "password", 节点->密码);
        输出++;
    }
    释放界面树(&树);
    return 文档;
}

/* ADB getevent 原始触摸流：shell 在 input 组即可读 /dev/input，
 * 不需要 root；dumpsys input 在 Android 11 只输出事件摘要，拿不到坐标。 */
/* ------------------------------------------------------------------------- */
/* ADB getevent 原始触摸流                                                   */
/* ------------------------------------------------------------------------- */

static int 原始值(const char *行)
{
    if (!行) {
        return -1;
    }
    const char *尾 = 行 + strlen(行);
    while (尾 > 行 && (尾[-1] == ' ' || 尾[-1] == '\t' ||
                       尾[-1] == '\r' || 尾[-1] == '\n')) {
        尾--;
    }
    const char *头 = 尾;
    while (头 > 行 && 头[-1] != ' ' && 头[-1] != '\t' &&
           头[-1] != ':') {
        头--;
    }
    if (头 >= 尾) {
        return -1;
    }
    char 文本[32];
    size_t 长度 = (size_t)(尾 - 头);
    if (长度 >= sizeof(文本)) {
        长度 = sizeof(文本) - 1;
    }
    memcpy(文本, 头, 长度);
    文本[长度] = '\0';
    return (int)strtoul(文本, NULL, 16);
}

static int 解析最大轴(const char *文本, const char *键)
{
    const char *游标 = 文本;
    while (游标 && *游标) {
        const char *行尾 = strchr(游标, '\n');
        size_t 长度 = 行尾 ? (size_t)(行尾 - 游标) : strlen(游标);
        char 行[512];
        if (长度 >= sizeof(行)) {
            长度 = sizeof(行) - 1;
        }
        memcpy(行, 游标, 长度);
        行[长度] = '\0';
        if (strstr(行, 键) && strstr(行, "max ")) {
            const char *最大 = strstr(行, "max ");
            int 值 = atoi(最大 + 4);
            if (值 > 0) {
                return 值;
            }
        }
        游标 = 行尾 ? 行尾 + 1 : NULL;
    }
    return 0;
}

static void 追加原始输入事件(设备状态 *状态, const char *动作,
                             int x, int y)
{
    if (!状态 || !动作 || !*动作) {
        return;
    }
    pthread_mutex_lock(&状态->原始输入锁);
    if (状态->原始输入数量 >= 原始输入缓存数量) {
        memmove(状态->原始输入事件, 状态->原始输入事件 + 1,
                sizeof(状态->原始输入事件[0]) *
                        (原始输入缓存数量 - 1));
        状态->原始输入数量 = 原始输入缓存数量 - 1;
    }
    原始输入事件 *事件 = &状态->原始输入事件[状态->原始输入数量++];
    事件->时间毫秒 = 当前毫秒();
    事件->屏幕x = x;
    事件->屏幕y = y;
    复制字符串(事件->动作, 动作, sizeof(事件->动作));
    pthread_mutex_unlock(&状态->原始输入锁);
}

static void 解析原始输入(设备状态 *状态, const char *文本,
                         int *当前x, int *当前y, bool *按下,
                         bool *上次按下)
{
    if (!文本) {
        return;
    }
    const char *游标 = 文本;
    while (游标 && *游标) {
        const char *行尾 = strchr(游标, '\n');
        size_t 长度 = 行尾 ? (size_t)(行尾 - 游标) : strlen(游标);
        char 行[512];
        if (长度 >= sizeof(行)) {
            长度 = sizeof(行) - 1;
        }
        memcpy(行, 游标, 长度);
        行[长度] = '\0';
        if (strstr(行, "ABS_MT_POSITION_X")) {
            int 值 = 原始值(行);
            if (值 >= 0) {
                *当前x = 值;
            }
        } else if (strstr(行, "ABS_MT_POSITION_Y")) {
            int 值 = 原始值(行);
            if (值 >= 0) {
                *当前y = 值;
            }
        } else if (strstr(行, "ABS_MT_TRACKING_ID")) {
            /* 没有 BTN_TOUCH 的触摸屏用 tracking id == -1 表示抬起。 */
            int 值 = 原始值(行);
            if (值 == (int)0xffffffffu) {
                *按下 = false;
            } else if (值 >= 0) {
                *按下 = true;
            }
        } else if (strstr(行, "BTN_TOUCH")) {
            if (strstr(行, "DOWN")) {
                *按下 = true;
            } else if (strstr(行, "UP")) {
                *按下 = false;
            }
        } else if (strstr(行, "SYN_REPORT")) {
            if (*当前x >= 0 && *当前y >= 0) {
                const char *动作 = NULL;
                if (*按下 && !*上次按下) {
                    动作 = "down";
                } else if (*按下) {
                    动作 = "move";
                } else if (*上次按下) {
                    动作 = "up";
                }
                if (动作) {
                    int x = *当前x;
                    int y = *当前y;
                    if (状态->原始输入X最大 > 0 &&
                        状态->原始输入屏宽 > 0) {
                        x = x * 状态->原始输入屏宽 /
                            状态->原始输入X最大;
                    }
                    if (状态->原始输入Y最大 > 0 &&
                        状态->原始输入屏高 > 0) {
                        y = y * 状态->原始输入屏高 /
                            状态->原始输入Y最大;
                    }
                    追加原始输入事件(状态, 动作, x, y);
                }
                *上次按下 = *按下;
            }
        }
        游标 = 行尾 ? 行尾 + 1 : NULL;
    }
}

static void *原始输入线程函数(void *用户)
{
    设备状态 *状态 = (设备状态 *)用户;
    if (!状态) {
        return NULL;
    }
    memset(&状态->原始输入ADB, 0, sizeof(状态->原始输入ADB));
    复制字符串(状态->原始输入ADB.主机,
                状态->内置ADB.主机[0] ? 状态->内置ADB.主机
                                      : "127.0.0.1",
                sizeof(状态->原始输入ADB.主机));
    状态->原始输入ADB.端口 = 状态->内置ADB.端口;
    状态->原始输入ADB.使用TLS = 状态->内置ADB.使用TLS;
    复制字符串(状态->原始输入ADB.密钥路径,
                状态->内置ADB.密钥路径,
                sizeof(状态->原始输入ADB.密钥路径));

    ag_buf 轴输出;
    初始化缓冲(&轴输出);
    ag_error 轴错误;
    清空错误(&轴错误);
    int 轴码 = adb执行(&状态->原始输入ADB, "getevent -lp", 2500,
                       256 * 1024, &轴输出, NULL, &轴错误);
    if (轴码 == AG_OK && 轴输出.数据) {
        状态->原始输入X最大 =
            解析最大轴(轴输出.数据, "ABS_MT_POSITION_X");
        状态->原始输入Y最大 =
            解析最大轴(轴输出.数据, "ABS_MT_POSITION_Y");
    }
    释放缓冲(&轴输出);

    ag_buf 尺寸输出;
    初始化缓冲(&尺寸输出);
    清空错误(&轴错误);
    if (adb执行(&状态->原始输入ADB, "wm size", 2500, 64 * 1024,
                &尺寸输出, NULL, &轴错误) == AG_OK &&
        尺寸输出.数据) {
        const char *物理 = strstr(尺寸输出.数据, "Physical size:");
        int 宽 = 0, 高 = 0;
        if (物理 &&
            (sscanf(物理, "Physical size: %d x %d", &宽, &高) == 2 ||
             sscanf(物理, "Physical size: %dx%d", &宽, &高) == 2)) {
            状态->原始输入屏宽 = 宽;
            状态->原始输入屏高 = 高;
        }
    }
    释放缓冲(&尺寸输出);

    int 当前x = -1;
    int 当前y = -1;
    bool 按下 = false;
    bool 上次按下 = false;
    int64_t 上次错误日志 = 0;
    while (atomic_load(&状态->原始输入运行)) {
        if (!状态->已启用 || !状态->已准备) {
            struct timespec 睡眠 = {.tv_sec = 0, .tv_nsec = 500000000L};
            nanosleep(&睡眠, NULL);
            continue;
        }
        ag_buf 输出;
        初始化缓冲(&输出);
        ag_error 错误;
        清空错误(&错误);
        int64_t 开始 = 当前毫秒();
        /* 读所有输入设备：getevent 会热插拔枚举新设备，外接触控/手写笔
         * 也能被采集；解析只接受 ABS_MT_POSITION 事件，不会混入按键。 */
        int 结果码 = adb执行(&状态->原始输入ADB,
                             "timeout 1 getevent -lt -c 500", 2500,
                             512 * 1024, &输出, NULL, &错误);
        if (结果码 == AG_OK && 输出.数据) {
            解析原始输入(状态, 输出.数据, &当前x, &当前y, &按下,
                          &上次按下);
        }
        释放缓冲(&输出);
        /* 连接失败时 adb执行 可能立刻返回；没有这个退避会变成每秒上千次
         * 重连，把 adbd 打满，其他设备工具跟着超时。正常 getevent 本身
         * 阻塞约 1 秒，不会走到这里。 */
        int64_t 耗时 = 当前毫秒() - 开始;
        if (结果码 != AG_OK) {
            int64_t 现在 = 当前毫秒();
            if (现在 - 上次错误日志 >= 5000) {
                fprintf(stderr, "device: getevent failed: %s\n",
                        错误.消息[0] ? 错误.消息 : "unknown error");
                上次错误日志 = 现在;
            }
            struct timespec 睡眠 = {.tv_sec = 1, .tv_nsec = 0};
            nanosleep(&睡眠, NULL);
        } else if (耗时 < 150) {
            struct timespec 睡眠 = {.tv_sec = 0, .tv_nsec = 500000000L};
            nanosleep(&睡眠, NULL);
        }
    }
    adb客户端关闭连接(&状态->原始输入ADB);
    return NULL;
}

static void 停止原始输入线程(设备状态 *状态)
{
    if (!状态) {
        return;
    }
    bool 原来 = atomic_exchange(&状态->原始输入运行, false);
    if (原来 && 状态->原始输入线程) {
        pthread_join(状态->原始输入线程, NULL);
        状态->原始输入线程 = 0;
    }
}

static void 启动原始输入线程(设备状态 *状态)
{
    if (!状态 || !状态->已启用 || !状态->已准备 ||
        !状态->ADB内部 ||
        (strcmp(状态->ADB认证, "wireless") != 0 &&
         strcmp(状态->ADB认证, "classic") != 0)) {
        return;
    }
    if (atomic_load(&状态->原始输入运行)) {
        return;
    }
    atomic_store(&状态->原始输入运行, true);
    if (pthread_create(&状态->原始输入线程, NULL, 原始输入线程函数,
                       状态) != 0) {
        atomic_store(&状态->原始输入运行, false);
        状态->原始输入线程 = 0;
    }
}

static yyjson_mut_doc *读取原始输入缓存(设备状态 *状态, const char *请求JSON)
{
    yyjson_doc *请求 = yyjson_read(
        请求JSON && *请求JSON ? 请求JSON : "{}",
        请求JSON && *请求JSON ? strlen(请求JSON) : 2, 0);
    yyjson_val *根 = 请求 ? yyjson_doc_get_root(请求) : NULL;
    int64_t 起点 = 0;
    int64_t 限制 = 200;
    int64_t 最大年龄 = 120000;
    if (根 && yyjson_is_obj(根)) {
        yyjson_val *值 = yyjson_obj_get(根, "since_ms");
        if (yyjson_is_int(值)) {
            起点 = yyjson_get_sint(值);
        }
        值 = yyjson_obj_get(根, "limit");
        if (yyjson_is_int(值)) {
            限制 = yyjson_get_sint(值);
        }
        值 = yyjson_obj_get(根, "max_age_ms");
        if (yyjson_is_int(值)) {
            最大年龄 = yyjson_get_sint(值);
        }
    }
    if (请求) {
        yyjson_doc_free(请求);
    }
    if (限制 < 1) {
        限制 = 1;
    }
    if (限制 > 500) {
        限制 = 500;
    }
    if (最大年龄 < 0) {
        最大年龄 = 0;
    }
    if (最大年龄 > 600000) {
        最大年龄 = 600000;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    yyjson_mut_obj_add_val(文档, 对象, "events", 数组);
    yyjson_mut_obj_add_bool(文档, 对象, "ok", true);
    yyjson_mut_obj_add_str(文档, 对象, "source", "getevent");
    int64_t 现在 = 当前毫秒();
    int64_t 最新 = 起点;
    size_t 数量 = 0;
    pthread_mutex_lock(&状态->原始输入锁);
    for (size_t 索引 = 0;
         索引 < 状态->原始输入数量 && 数量 < (size_t)限制; 索引++) {
        原始输入事件 *事件 = &状态->原始输入事件[索引];
        if (事件->时间毫秒 <= 起点 ||
            现在 - 事件->时间毫秒 > 最大年龄) {
            continue;
        }
        yyjson_mut_val *项 = yyjson_mut_arr_add_obj(文档, 数组);
        yyjson_mut_obj_add_str(文档, 项, "kind", "touch");
        yyjson_mut_obj_add_strcpy(文档, 项, "action", 事件->动作);
        yyjson_mut_obj_add_int(文档, 项, "x", 事件->屏幕x);
        yyjson_mut_obj_add_int(文档, 项, "y", 事件->屏幕y);
        char 文本[64];
        snprintf(文本, sizeof(文本), "%s x=%d y=%d", 事件->动作,
                 事件->屏幕x, 事件->屏幕y);
        yyjson_mut_obj_add_strcpy(文档, 项, "text", 文本);
        yyjson_mut_obj_add_int(文档, 项, "time_ms", 事件->时间毫秒);
        yyjson_mut_obj_add_int(文档, 项, "age_ms",
                               现在 - 事件->时间毫秒);
        最新 = 事件->时间毫秒;
        数量++;
    }
    pthread_mutex_unlock(&状态->原始输入锁);
    yyjson_mut_obj_add_int(文档, 对象, "next_since", 最新);
    yyjson_mut_obj_add_int(文档, 对象, "count", (int64_t)数量);
    return 文档;
}

static int 设备输入请求(void *用户, const char *请求JSON, ag_buf *响应,
                        ag_error *错误)
{
    设备状态 *状态 = (设备状态 *)用户;
    if (!状态 || !响应) {
        设置错误(错误, AG_ERR_INVALID, "invalid device input request");
        return AG_ERR_INVALID;
    }
    yyjson_doc *文档 = yyjson_read(请求JSON && *请求JSON ? 请求JSON : "{}",
                                   请求JSON && *请求JSON
                                       ? strlen(请求JSON) : 2, 0);
    yyjson_val *根 = 文档 ? yyjson_doc_get_root(文档) : NULL;
    const char *操作 = "recent";
    if (根 && yyjson_is_obj(根)) {
        yyjson_val *值 = yyjson_obj_get(根, "op");
        if (yyjson_is_str(值)) {
            操作 = yyjson_get_str(值);
        }
    }
    yyjson_mut_doc *回包 = NULL;
    bool 后端就绪 = 状态->已启用 && 状态->已准备 &&
                    (状态->解析后端 == 设备后端_ADB ||
                     状态->解析后端 == 设备后端_SU);
    /* 除 status 外，所有读接口都只读缓存/已建立的传输，绝不在这里
     * 触发 ADB 连接。连接由 device_backend 负责，否则 sense 的 1.5s
     * 视觉/输入轮询会把 tools.device runner 永久占满。 */
    if (strcmp(操作, "status") != 0 && !后端就绪) {
        回包 = 新输入回包(false);
        if (!回包) {
            if (文档) yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_obj_add_str(回包, 对象, "code", "backend_not_ready");
        yyjson_mut_obj_add_str(回包, 对象, "error",
                               "device control backend is not connected");
        goto 序列化;
    }
    if (strcmp(操作, "hash") == 0) {
        ag_tool_exec 执行 = {0};
        执行.插件上下文 = 状态->上下文;
        命令结果 结果;
        初始化命令结果(&结果);
        ag_error 哈希错误;
        清空错误(&哈希错误);
        int 结果码 = 执行设备命令(
            状态, "screencap -p | md5sum", 8000, 64 * 1024,
            &执行, &结果, &哈希错误);
        回包 = 新输入回包(false);
        if (回包) {
            yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
            char 哈希[65] = {0};
            if (结果码 == AG_OK && 结果.标准输出.数据) {
                清洗NUL(&结果.标准输出);
                size_t 写出 = 0;
                for (char *游标 = 结果.标准输出.数据;
                     *游标 && 写出 + 1 < sizeof(哈希); 游标++) {
                    if (isxdigit((unsigned char)*游标)) {
                        哈希[写出++] = *游标;
                    } else if (写出 == 32) {
                        break;
                    }
                }
                哈希[写出] = '\0';
            }
            bool 成功 = strlen(哈希) >= 32 &&
                         strcmp(哈希, "d41d8cd98f00b204e9800998ecf8427e") != 0;
            yyjson_mut_obj_add_bool(回包, 对象, "ok", 成功);
            if (成功) {
                yyjson_mut_obj_add_strcpy(回包, 对象, "hash", 哈希);
                yyjson_mut_obj_add_str(回包, 对象, "source", "screencap");
            } else {
                yyjson_mut_obj_add_strcpy(
                    回包, 对象, "error",
                    哈希错误.消息[0] ? 哈希错误.消息
                                     : "screencap hash failed");
            }
        }
        释放命令结果(&结果);
        if (!回包) {
            if (文档) yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
    } else if (strcmp(操作, "focused_text") == 0) {
        /* ADB 也能读输入框文本：uiautomator 树里的 focused/editable 节点
         * 就是当前输入框。被动感知用它做轮询兜底，不需要无障碍。 */
        yyjson_mut_doc *快照 = 生成界面快照JSON(状态, 100);
        if (!快照) {
            if (文档) yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
        const char *选中文本 = NULL;
        const char *选中包 = NULL;
        const char *选中类 = NULL;
        yyjson_mut_val *快照根 = yyjson_mut_doc_get_root(快照);
        yyjson_mut_val *节点数组 = yyjson_mut_obj_get(快照根, "nodes");
        if (yyjson_mut_is_arr(节点数组)) {
            size_t 数量 = yyjson_mut_arr_size(节点数组);
            for (size_t 索引 = 0; 索引 < 数量; 索引++) {
                yyjson_mut_val *节点 = yyjson_mut_arr_get(节点数组, 索引);
                if (!yyjson_mut_get_bool(
                        yyjson_mut_obj_get(节点, "editable"))) {
                    continue;
                }
                const char *文本 = yyjson_mut_get_str(
                    yyjson_mut_obj_get(节点, "text"));
                if (!文本 || !*文本) {
                    continue;
                }
                bool 聚焦 = yyjson_mut_get_bool(
                    yyjson_mut_obj_get(节点, "focused"));
                if (!选中文本 || 聚焦) {
                    选中文本 = 文本;
                    选中包 = yyjson_mut_get_str(
                        yyjson_mut_obj_get(节点, "package"));
                    选中类 = yyjson_mut_get_str(
                        yyjson_mut_obj_get(节点, "class"));
                }
                if (聚焦) {
                    break;
                }
            }
        }
        回包 = 新输入回包(true);
        if (!回包) {
            yyjson_mut_doc_free(快照);
            if (文档) yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
        yyjson_mut_val *输入框 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_obj_add_bool(回包, 输入框, "found", 选中文本 != NULL);
        yyjson_mut_obj_add_strcpy(回包, 输入框, "text",
                                  选中文本 ? 选中文本 : "");
        if (选中包) {
            yyjson_mut_obj_add_strcpy(回包, 输入框, "package", 选中包);
        }
        if (选中类) {
            yyjson_mut_obj_add_strcpy(回包, 输入框, "class", 选中类);
        }
        yyjson_mut_obj_add_str(回包, 输入框, "source", "uiautomator");
        yyjson_mut_doc_free(快照);
    } else if (strcmp(操作, "ui") == 0) {
        int64_t 限制 = 30;
        yyjson_val *限制值 = 根 && yyjson_is_obj(根)
                                ? yyjson_obj_get(根, "limit") : NULL;
        if (yyjson_is_int(限制值)) {
            限制 = yyjson_get_sint(限制值);
        }
        回包 = 生成界面快照JSON(状态, 限制);
        if (!回包) {
            if (文档) yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
    } else if (strcmp(操作, "status") == 0) {
        回包 = 新输入回包(true);
        if (!回包) {
            if (文档) yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        const char *后端 = 状态->解析后端 == 设备后端_ADB
                                ? "adb"
                                : (状态->解析后端 == 设备后端_SU
                                       ? "root" : "none");
        /* 只报告状态，不触发连接；连接由 device_backend 负责。 */
        bool 可用 = 状态->已启用 && 状态->已准备 &&
                    (状态->解析后端 == 设备后端_ADB ||
                     状态->解析后端 == 设备后端_SU);
        yyjson_mut_obj_add_bool(回包, 对象, "available", 可用);
        /* available 只表示 ADB/root 后端可用；streaming 才是 getevent
         * 被动输入线程是否在采集。 */
        bool 采集 = atomic_load(&状态->原始输入运行);
        yyjson_mut_obj_add_bool(回包, 对象, "streaming", 采集);
        yyjson_mut_obj_add_str(回包, 对象, "backend", 后端);
        yyjson_mut_obj_add_str(回包, 对象, "source",
                               采集 ? "getevent" : "dumpsys input");
        if (!可用) {
            yyjson_mut_obj_add_strcpy(
                回包, 对象, "error",
                "device control backend is not connected");
        }
    } else if (atomic_load(&状态->原始输入运行)) {
        回包 = 读取原始输入缓存(状态, 请求JSON);
        if (!回包) {
            if (文档) yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
    } else {
        回包 = 解析最近输入文档(状态, 请求JSON, 错误);
        if (!回包) {
            if (文档) yyjson_doc_free(文档);
            return AG_ERR_NOMEM;
        }
    }
序列化:
    if (文档) {
        yyjson_doc_free(文档);
    }
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(回包, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(回包);
    if (!JSON) {
        return AG_ERR_NOMEM;
    }
    缓冲追加字符串(响应, JSON);
    free(JSON);
    return AG_OK;
}

static const ag_device_input_ops 输入操作 = {
    .请求 = 设备输入请求,
};

static int 设备插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    设备状态 *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    状态->允许外壳 = true;
    状态->已启用 = true;
    状态->命令超时毫秒 = 20000;
    pthread_mutex_init(&状态->原始输入锁, NULL);
    atomic_init(&状态->原始输入运行, false);
    解析设备配置(状态, 配置JSON);
    int 结果码 = 添加上下文清理(上下文, 设备插件卸载, 状态, 错误);
    if (结果码 != AG_OK) {
        free(状态);
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    for (size_t 索引 = 0;
         索引 < sizeof(设备工具表) / sizeof(设备工具表[0]); 索引++) {
        结果码 = 添加上下文工具(域, 设备工具表[索引].规格,
                                设备工具表[索引].执行, 状态, 错误);
        if (结果码 != AG_OK) {
            fprintf(stderr, "device: register %s failed %d: %s\n",
                    设备工具表[索引].规格->名称, 结果码,
                    错误 && 错误->消息[0] ? 错误->消息 : "none");
            释放代理域(域);
            return 结果码;
        }
    }
    释放代理域(域);
    状态->上下文 = 上下文;
    状态->输入绑定.操作 = &输入操作;
    状态->输入绑定.状态 = 状态;
    结果码 = 添加上下文接口(上下文, "device.input", &状态->输入绑定, 错误);
    return 结果码;
}

static const char *const 设备可选依赖[] = {
    "frontend.android",
    NULL,
};

const ag_plugin_v2 ag_plugin_device = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "tools.device",
    .名称 = "安卓设备控制",
    .版本 = "1.0.0",
    .描述 = "通过 ADB（经典 TCP 或 Android 11 无线配对）或 root su 控制"
            "安卓手机：截屏、读取 UI 树、点击、滑动、按键、输入文本、启动"
            "应用和播放声音。设备控制不再使用无障碍服务。",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{"
        "\"backend\":{\"type\":\"string\",\"enum\":[\"auto\","
        "\"adb\",\"su\",\"shell\"],\"description\":\"auto/adb/root；"
        "设备控制不再使用无障碍\"},"
        "\"serial\":{\"type\":\"string\",\"description\":\"adb 序列号，或"
        "内置 tcp 客户端用的 host:port\"},"
        "\"adb\":{\"type\":\"string\",\"description\":\"adb 可执行文件\"},"
        "\"adb_mode\":{\"type\":\"string\",\"enum\":[\"auto\",\"binary\","
        "\"tcp\"],\"description\":\"tcp 使用内置 adb 客户端\"},"
        "\"adb_host\":{\"type\":\"string\"},"
        "\"adb_port\":{\"type\":\"integer\"},"
        "\"adb_auth\":{\"type\":\"string\",\"enum\":[\"classic\","
        "\"wireless\"],\"description\":\"classic 用明文 TCP adbd；"
        "wireless 用 Android 11 TLS 配对\"},"
        "\"adb_key\":{\"type\":\"string\",\"description\":\"内置 adb 客户端"
        "使用的 RSA 密钥\"},"
        "\"su\":{\"type\":\"string\",\"description\":\"su 可执行文件\"},"
        "\"allow_shell\":{\"type\":\"boolean\",\"description\":\"是否开放 "
        "device_shell\"},"
        "\"command_timeout_ms\":{\"type\":\"integer\"},"
        "\"screenshot_dir\":{\"type\":\"string\",\"description\":\"截图在"
        "工作区里的子目录\"}"
        "},\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .可选依赖 = 设备可选依赖,
    .应用 = 设备插件应用,
};
