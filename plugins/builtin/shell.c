#include "agent/kernel.h"

#include "agent/workspace.h"
#include "agent/runtime.h"
#include "agent/session_runtime.h"
#include "agent/jobs.h"
#include "插件宿主/trace.h"
#include "tool_common.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct shell_state {
    int 保留;
} shell_state;

static bool 外壳已启用(const ag_config *配置)
{
    if (!配置) {
        return false;
    }
    const char *模式 = 配置->工作模式 ? 配置->工作模式 : "auto";
    return strcmp(模式, "workspace") != 0 && strcmp(模式, "plan") != 0;
}

static const ag_tool_spec 外壳工具表[] = {
    {
        .名称 = "shell_run",
        .描述 = "Run a shell command with the workspace as the current directory. "
                       "Returns status, exit_code, and separated stdout/stderr. "
                       "Set background=true to start a managed background job "
                       "and return immediately; use job_status/job_output/job_kill.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"command\":{\"type\":\"string\",\"description\":\"POSIX shell command\"},"
            "\"timeout_sec\":{\"type\":\"integer\",\"description\":\"Default 30, max 120\"},"
            "\"background\":{\"type\":\"boolean\",\"description\":\"Run as a managed background job\"}"
            "},\"required\":[\"command\"],\"additionalProperties\":false}",
        .只读 = false,
        .需要授权 = true,
        .破坏性 = true,
        .启用 = 外壳已启用,
    },
};

static int64_t 单调毫秒(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static const char *Shell路径(void)
{
    if (access("/system/bin/sh", X_OK) == 0) {
        return "/system/bin/sh";
    }
    return "/bin/sh";
}

static void 追加输出(ag_buf *缓冲, const char *数据, size_t 长度,
                     size_t 上限, bool *已截断)
{
    if (缓冲->长度 >= 上限) {
        *已截断 = true;
        return;
    }
    size_t 剩余空间 = 上限 - 缓冲->长度;
    if (长度 > 剩余空间) {
        *已截断 = true;
        长度 = 剩余空间;
    }
    缓冲追加(缓冲, 数据, 长度);
}

static bool 已取消(const ag_tool_exec *执行)
{
    return 执行 && 执行->取消检查 && 执行->取消检查(执行->取消用户);
}

typedef struct 后台任务请求 {
    const char *工作区;
    const char *命令;
    const char *会话标识;
    char *任务标识;
    size_t 容量;
} 后台任务请求;

static int 启动后台任务回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_jobs_ops *操作 = (const ag_jobs_ops *)接口;
    后台任务请求 *请求 = (后台任务请求 *)用户;
    if (!操作 || !操作->启动 || !请求) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "jobs service unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 操作->启动(NULL, 请求->工作区, 请求->命令, 请求->会话标识,
                      请求->任务标识, 请求->容量, 错误);
}

typedef struct 进程归属请求 {
    const char *工作区;
    const char *会话标识;
    int 进程;
} 进程归属请求;

static int 注册进程归属回调(const ag_session_runtime_ops *操作, void *状态,
                             void *用户, ag_error *错误)
{
    进程归属请求 *请求 = (进程归属请求 *)用户;
    if (!操作 || !操作->注册进程 || !请求) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session runtime unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 操作->注册进程(状态, 请求->工作区, 请求->会话标识,
                          请求->进程);
}

static int 注销进程归属回调(const ag_session_runtime_ops *操作, void *状态,
                             void *用户, ag_error *错误)
{
    进程归属请求 *请求 = (进程归属请求 *)用户;
    (void)错误;
    if (操作 && 操作->注销进程 && 请求) {
        操作->注销进程(状态, 请求->工作区, 请求->进程);
    }
    return AG_OK;
}

static int 运行Shell(shell_state *外壳状态, const char *参数, ag_tool_output *输出,
                     const ag_tool_exec *执行, ag_error *错误)
{
    if (!执行 || !执行->配置 || !外壳已启用(执行->配置)) {
        return 工具错误(输出, "shell tool is not available in this work mode");
    }
    yyjson_doc *文档 = 解析参数文档(参数, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    const char *命令 = 取字符串参数(文档, "command", NULL);
    int64_t 超时秒数 = 取整数参数(文档, "timeout_sec", 30);
    bool 后台执行 = 取布尔参数(文档, "background", false);
    if (!命令 || !*命令) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "shell_run requires a command");
    }
    if (strlen(命令) > 16384) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "command exceeds 16 KiB limit");
    }
    if (超时秒数 <= 0) 超时秒数 = 30;
    if (超时秒数 > 120) 超时秒数 = 120;

    (void)外壳状态;
    const char *工作区 = 运行时工作区或插件(执行->插件上下文);
    if (!工作区 || !*工作区) {
        工作区 = ".";
    }
    const char *会话标识 = 运行时会话标识();
    if (后台执行) {
        char 任务标识[AG_JOB_ID_MAX];
        后台任务请求 请求 = {
            .工作区 = 工作区,
            .命令 = 命令,
            .会话标识 = 会话标识,
            .任务标识 = 任务标识,
            .容量 = sizeof(任务标识),
        };
        ag_error 后台错误;
        清空错误(&后台错误);
        int 后台结果 = 调用插件接口(
            执行->插件上下文, "jobs", "jobs",
            启动后台任务回调, &请求, &后台错误);
        yyjson_doc_free(文档);
        if (后台结果 != AG_OK) {
            return 工具错误(输出, "%s",
                           后台错误.消息[0] ? 后台错误.消息
                                            : "cannot start background job");
        }
        char *文本 = 格式化输出(
            "background job started: %s\n"
            "log: %s/.agent/jobs/%s.log\n"
            "Use job_status, job_output and job_kill to manage it.",
            任务标识, 工作区, 任务标识);
        if (!文本) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        工具文本(输出, 文本);
        return AG_OK;
    }
    bool 已登记进程 = false;

    int 标准输出[2];
    int 标准错误[2];
    if (pipe(标准输出) != 0) {
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_IO, "stdout pipe failed: %s", strerror(errno));
        return AG_ERR_IO;
    }
    if (pipe(标准错误) != 0) {
        close(标准输出[0]);
        close(标准输出[1]);
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_IO, "stderr pipe failed: %s", strerror(errno));
        return AG_ERR_IO;
    }
    pid_t 进程 = fork();
    if (进程 < 0) {
        close(标准输出[0]);
        close(标准输出[1]);
        close(标准错误[0]);
        close(标准错误[1]);
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_IO, "fork failed: %s", strerror(errno));
        return AG_ERR_IO;
    }
    if (进程 == 0) {
        close(标准输出[0]);
        close(标准错误[0]);
        setpgid(0, 0);
        if (工作区) {
            chdir(工作区);
            /* 让执行垫片也接管 workspace 里的编译产物和 venv。 */
            setenv("AG_EXEC_WORKSPACE", 工作区, 1);
        }
        dup2(标准输出[1], STDOUT_FILENO);
        dup2(标准错误[1], STDERR_FILENO);
        close(标准输出[1]);
        close(标准错误[1]);
        关闭继承描述符();
        execl(Shell路径(), "sh", "-c", 命令, (char *)NULL);
        _exit(127);
    }

    setpgid(进程, 进程);
    if (会话标识 && *会话标识 && 执行->插件上下文) {
        进程归属请求 请求 = {
            .工作区 = 工作区,
            .会话标识 = 会话标识,
            .进程 = (int)进程,
        };
        ag_error 归属错误;
        清空错误(&归属错误);
        已登记进程 = 调用会话运行时(
            执行->插件上下文, 注册进程归属回调, &请求,
            &归属错误) == AG_OK;
    }
    close(标准输出[1]);
    close(标准错误[1]);
    int 标志 = fcntl(标准输出[0], F_GETFL, 0);
    if (标志 >= 0) {
        fcntl(标准输出[0], F_SETFL, 标志 | O_NONBLOCK);
    }
    标志 = fcntl(标准错误[0], F_GETFL, 0);
    if (标志 >= 0) {
        fcntl(标准错误[0], F_SETFL, 标志 | O_NONBLOCK);
    }

    ag_trace_event 启动事件 = {
        .类型 = AG_TRACE_PROCESS_START,
        .子进程标识 = (int32_t)进程,
        .路径 = 工作区,
        .命令 = 命令,
        .成功 = true,
    };
    记录跟踪(&启动事件);

    ag_buf 标准输出缓冲;
    ag_buf 标准错误缓冲;
    初始化缓冲(&标准输出缓冲);
    初始化缓冲(&标准错误缓冲);
    bool 标准输出截断 = false;
    bool 标准错误截断 = false;
    bool 已超时 = false;
    bool 取消检查 = false;
    bool 输出结束 = false;
    bool 错误结束 = false;
    int64_t 截止时间 = 单调毫秒() + 超时秒数 * 1000;
    struct pollfd 描述[2] = {
        {.fd = 标准输出[0], .events = POLLIN},
        {.fd = 标准错误[0], .events = POLLIN},
    };

    while (!输出结束 || !错误结束) {
        if (已取消(执行)) {
            取消检查 = true;
            break;
        }
        int64_t 当前 = 单调毫秒();
        if (当前 >= 截止时间) {
            已超时 = true;
            break;
        }
        int 等待毫秒 = (int)AG_MIN((int64_t)100, 截止时间 - 当前);
        int 轮询结果 = poll(描述, 2, 等待毫秒);
        if (轮询结果 < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (轮询结果 == 0) {
            continue;
        }
        for (size_t 索引 = 0; 索引 < 2; 索引++) {
            if (描述[索引].fd < 0 ||
                !(描述[索引].revents & (POLLIN | POLLHUP | POLLERR))) {
                continue;
            }
            const char *流 = 索引 == 0 ? "stdout" : "stderr";
            for (;;) {
                char 块[8192];
                ssize_t 数量 = read(描述[索引].fd, 块, sizeof(块));
                if (数量 > 0) {
                    if (索引 == 0) {
                        追加输出(&标准输出缓冲, 块, (size_t)数量,
                                 32 * 1024, &标准输出截断);
                    } else {
                        追加输出(&标准错误缓冲, 块, (size_t)数量,
                                 32 * 1024, &标准错误截断);
                    }
                    ag_trace_event 输出事件 = {
                        .类型 = AG_TRACE_PROCESS_OUTPUT,
                        .子进程标识 = (int32_t)进程,
                        .流 = 流,
                        .数据 = 块,
                        .数据长度 = (size_t)数量,
                        .字节数 = (size_t)数量,
                        .成功 = true,
                        /* Agent 侧据此把中途输出归到正确的工具调用。 */
                        .说明 = 执行 && 执行->工具调用标识
                                    ? 执行->工具调用标识 : NULL,
                    };
                    记录跟踪(&输出事件);
                    continue;
                }
                if (数量 == 0) {
                    描述[索引].fd = -1;
                    if (索引 == 0) 输出结束 = true;
                    else 错误结束 = true;
                    break;
                }
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                描述[索引].fd = -1;
                if (索引 == 0) 输出结束 = true;
                else 错误结束 = true;
                break;
            }
        }
    }
    close(标准输出[0]);
    close(标准错误[0]);

    int 状态 = 0;
    pid_t 等待结果 = 0;
    int64_t 强杀截止 = 0;
    for (;;) {
        等待结果 = waitpid(进程, &状态, WNOHANG);
        if (等待结果 == 进程 ||
            (等待结果 < 0 && errno != EINTR)) {
            break;
        }
        if (等待结果 < 0 && errno == EINTR) {
            continue;
        }
        /* 子进程可能关闭 stdout/stderr 后继续运行；EOF 不能作为结束
         * 条件，这里继续按截止时间/取消轮询。 */
        if (!取消检查 && !已超时) {
            if (已取消(执行)) {
                取消检查 = true;
            } else if (单调毫秒() >= 截止时间) {
                已超时 = true;
            }
        }
        if ((取消检查 || 已超时) && 强杀截止 == 0) {
            kill(-进程, SIGKILL);
            kill(进程, SIGKILL);
            强杀截止 = 单调毫秒() + 5000;
        }
        if (强杀截止 && 单调毫秒() >= 强杀截止) {
            /* SIGKILL 后仍无法回收（不可中断睡眠）；不能再无限等。 */
            break;
        }
        usleep(10 * 1000);
    }

    int 退出码 = -1;
    if (等待结果 == 进程) {
        if (WIFEXITED(状态)) {
            退出码 = WEXITSTATUS(状态);
        } else if (WIFSIGNALED(状态)) {
            退出码 = 128 + WTERMSIG(状态);
        }
    }
    ag_trace_event 退出事件 = {
        .类型 = AG_TRACE_PROCESS_EXIT,
        .子进程标识 = (int32_t)进程,
        .状态 = 退出码,
        .成功 = !取消检查 && !已超时 && 退出码 == 0,
        .说明 = 取消检查 ? "cancelled" : (已超时 ? "timeout" : "exit"),
    };
    记录跟踪(&退出事件);
    if (已登记进程 && 执行->插件上下文) {
        进程归属请求 请求 = {
            .工作区 = 工作区,
            .会话标识 = 会话标识,
            .进程 = (int)进程,
        };
        ag_error 归属错误;
        清空错误(&归属错误);
        调用会话运行时(执行->插件上下文, 注销进程归属回调, &请求,
                        &归属错误);
        已登记进程 = false;
    }

    ag_buf 结果;
    初始化缓冲(&结果);
    if (取消检查) {
        缓冲追加字符串(&结果, "status: cancelled\n");
    } else if (已超时) {
        缓冲追加格式(&结果, "status: timeout (after %llds)\n",
                       (long long)超时秒数);
    } else if (退出码 == 0) {
        缓冲追加字符串(&结果, "status: ok\n");
    } else {
        缓冲追加字符串(&结果, "status: error\n");
    }
    缓冲追加格式(&结果, "exit_code: %d\n", 退出码);
    缓冲追加字符串(&结果, "stdout:\n");
    if (标准输出缓冲.长度) {
        缓冲追加(&结果, 标准输出缓冲.数据, 标准输出缓冲.长度);
        if (结果.长度 == 0 || 结果.数据[结果.长度 - 1] != '\n') {
            缓冲追加字符(&结果, '\n');
        }
    } else {
        缓冲追加字符串(&结果, "(empty)\n");
    }
    if (标准输出截断) {
        缓冲追加字符串(&结果, "[stdout truncated at 32 KiB]\n");
    }
    缓冲追加字符串(&结果, "stderr:\n");
    if (标准错误缓冲.长度) {
        缓冲追加(&结果, 标准错误缓冲.数据, 标准错误缓冲.长度);
        if (结果.长度 == 0 || 结果.数据[结果.长度 - 1] != '\n') {
            缓冲追加字符(&结果, '\n');
        }
    } else {
        缓冲追加字符串(&结果, "(empty)\n");
    }
    if (标准错误截断) {
        缓冲追加字符串(&结果, "[stderr truncated at 32 KiB]\n");
    }
    释放缓冲(&标准输出缓冲);
    释放缓冲(&标准错误缓冲);

    char *文本 = 分配内存(结果.长度 + 1);
    if (!文本) {
        释放缓冲(&结果);
        yyjson_doc_free(文档);
        return AG_ERR_NOMEM;
    }
    if (结果.长度) {
        memcpy(文本, 结果.数据, 结果.长度);
    }
    文本[结果.长度] = '\0';
    释放缓冲(&结果);
    yyjson_doc_free(文档);
    输出->文本 = 文本;
    输出->是错误 = 取消检查 || 已超时 || 退出码 != 0;
    return AG_OK;
}

static int Shell工具执行(void *用户状态, const char *参数JSON,
                          ag_tool_output *输出, const ag_tool_exec *执行,
                          ag_error *错误)
{
    shell_state *外壳状态 = (shell_state *)用户状态;
    if (!外壳状态 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid shell tool call");
        return AG_ERR_INVALID;
    }
    return 运行Shell(外壳状态, 参数JSON, 输出, 执行, 错误);
}

static void Shell卸载(void *用户)
{
    free(用户);
}

static int Shell插件应用(ag_context 上下文, const char *配置JSON,
                          ag_error *错误)
{
    应用工具链环境(配置JSON);
    shell_state *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    int 结果码 = 添加上下文清理(上下文, Shell卸载, 状态, 错误);
    if (结果码 != AG_OK) {
        free(状态);
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        /* 状态已交给 Shell卸载，不能再 free。 */
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    结果码 = 添加上下文工具(域, &外壳工具表[0], Shell工具执行, 状态, 错误);
    释放代理域(域);
    return 结果码;
}

static const char *const Shell可选依赖[] = {
    "jobs", "session.runtime", NULL,
};

const ag_plugin_v2 ag_plugin_shell = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "tools.shell",
    .名称 = "Shell",
    .版本 = "2.0.0",
    .描述 = "Execute POSIX shell commands in the workspace after approval.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .可选依赖 = Shell可选依赖,
    .应用 = Shell插件应用,
};
