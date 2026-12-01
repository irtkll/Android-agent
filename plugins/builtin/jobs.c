#include "agent/kernel.h"
#include "domain.h"
#include "tool_common.h"
#include "agent/jobs.h"
#include "agent/runtime.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* job_kill 只能终止本插件进程 fork 出来的进程组；workspace 内的 JSON
 * 元数据模型可写，不能作为“这个 pgid 属于本任务”的信任来源。 */
typedef struct 已启动任务 {
    char 标识[AG_JOB_ID_MAX];
    pid_t 进程组;
    struct 已启动任务 *下一个;
} 已启动任务;

static pthread_mutex_t 已启动锁 = PTHREAD_MUTEX_INITIALIZER;
static 已启动任务 *已启动列表;
static _Atomic unsigned 任务序号;

static void 记录已启动任务(const char *标识, pid_t 进程组)
{
    if (!标识 || !*标识 || 进程组 <= 0) {
        return;
    }
    已启动任务 *项 = calloc(1, sizeof(*项));
    if (!项) {
        return;
    }
    复制字符串(项->标识, 标识, sizeof(项->标识));
    项->进程组 = 进程组;
    pthread_mutex_lock(&已启动锁);
    项->下一个 = 已启动列表;
    已启动列表 = 项;
    pthread_mutex_unlock(&已启动锁);
}

static bool 任务由本进程启动(const char *标识, pid_t 进程组)
{
    if (!标识 || !*标识 || 进程组 <= 0) {
        return false;
    }
    bool 找到 = false;
    pthread_mutex_lock(&已启动锁);
    for (已启动任务 *项 = 已启动列表; 项; 项 = 项->下一个) {
        if (项->进程组 == 进程组 && strcmp(项->标识, 标识) == 0) {
            找到 = true;
            break;
        }
    }
    pthread_mutex_unlock(&已启动锁);
    return 找到;
}

static void 清空已启动任务(void *用户)
{
    (void)用户;
    pthread_mutex_lock(&已启动锁);
    已启动任务 *项 = 已启动列表;
    已启动列表 = NULL;
    pthread_mutex_unlock(&已启动锁);
    while (项) {
        已启动任务 *下一个 = 项->下一个;
        free(项);
        项 = 下一个;
    }
}

static bool 任务工具已启用(const ag_config *配置)
{
    if (!配置) {
        return false;
    }
    const char *模式 = 配置->工作模式 ? 配置->工作模式 : "auto";
    return strcmp(模式, "workspace") != 0 && strcmp(模式, "plan") != 0;
}

static const char *Shell路径(void)
{
    if (access("/system/bin/sh", X_OK) == 0) {
        return "/system/bin/sh";
    }
    return "/bin/sh";
}

static bool 作业目录(const char *工作区, char *输出, size_t 容量,
                     bool 创建, ag_error *错误)
{
    if (!工作区 || !*工作区 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid workspace for jobs");
        return false;
    }
    char 绝对路径[PATH_MAX];
    const char *基准 = 工作区;
    if (realpath(工作区, 绝对路径)) {
        基准 = 绝对路径;
    }
    if (!拼接路径(输出, 容量, 基准, ".agent/jobs")) {
        设置错误(错误, AG_ERR_INVALID, "invalid workspace for jobs");
        return false;
    }
    return !创建 || 创建目录(输出, 错误);
}

static bool 任务标识有效(const char *标识)
{
    if (!标识 || !*标识 || strlen(标识) >= AG_JOB_ID_MAX) {
        return false;
    }
    for (const char *指针 = 标识; *指针; 指针++) {
        char 字符 = *指针;
        if (!((字符 >= 'a' && 字符 <= 'z') ||
              (字符 >= 'A' && 字符 <= 'Z') ||
              (字符 >= '0' && 字符 <= '9') ||
              字符 == '-' || 字符 == '_' || 字符 == '.')) {
            return false;
        }
    }
    return true;
}

static bool 任务文件(const char *目录, const char *标识, const char *后缀,
                     char *输出, size_t 容量)
{
    int 长度 = snprintf(输出, 容量, "%s/%s.%s", 目录, 标识, 后缀);
    return 长度 > 0 && 长度 < (int)容量;
}

static int64_t 文件修改毫秒(const char *路径)
{
    struct stat 信息;
    if (!路径 || stat(路径, &信息) != 0) {
        return 0;
    }
    return (int64_t)信息.st_mtime * 1000;
}

static bool 读取退出码(const char *路径, int *退出码)
{
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 错误;
    清空错误(&错误);
    bool 成功 = 文件读取(路径, &数据, 64, &错误) &&
                数据.长度 > 0;
    if (成功) {
        *退出码 = atoi(数据.数据);
    }
    释放缓冲(&数据);
    return 成功;
}

static bool 读取无链接小文件(const char *路径, ag_buf *输出, size_t 上限,
                              ag_error *错误)
{
    int 描述符 = open(路径, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (描述符 < 0) {
        设置错误(错误, AG_ERR_IO, "open %s: %s", 路径, strerror(errno));
        return false;
    }
    struct stat 信息;
    if (fstat(描述符, &信息) != 0 || !S_ISREG(信息.st_mode) ||
        (uint64_t)信息.st_size > (uint64_t)上限) {
        设置错误(错误, AG_ERR_INVALID, "invalid job file: %s", 路径);
        close(描述符);
        return false;
    }
    重置缓冲(输出);
    char 块[4096];
    for (;;) {
        ssize_t 数量 = read(描述符, 块, sizeof(块));
        if (数量 < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(描述符);
            return false;
        }
        if (数量 == 0) {
            break;
        }
        if (!缓冲追加(输出, 块, (size_t)数量)) {
            close(描述符);
            return false;
        }
    }
    close(描述符);
    return true;
}

static bool 读取元数据(const char *目录, const char *标识,
                       ag_job_info *信息, ag_error *错误)
{
    if (!任务标识有效(标识) || !信息) {
        设置错误(错误, AG_ERR_INVALID, "invalid job id");
        return false;
    }
    char 路径[PATH_MAX];
    if (!任务文件(目录, 标识, "json", 路径, sizeof(路径))) {
        设置错误(错误, AG_ERR_INVALID, "job path too long");
        return false;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    if (!读取无链接小文件(路径, &数据, 64 * 1024, 错误) ||
        数据.长度 == 0) {
        释放缓冲(&数据);
        if (错误 && !错误->消息[0]) {
            设置错误(错误, AG_ERR_IO, "job not found");
        }
        return false;
    }
    yyjson_doc *文档 = yyjson_read(数据.数据, 数据.长度, 0);
    释放缓冲(&数据);
    if (!文档) {
        设置错误(错误, AG_ERR_INVALID, "job metadata is invalid");
        return false;
    }
    memset(信息, 0, sizeof(*信息));
    复制字符串(信息->标识, 标识, sizeof(信息->标识));
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *值 = yyjson_obj_get(根, "command");
    if (yyjson_is_str(值)) {
        复制字符串(信息->命令, yyjson_get_str(值),
                    sizeof(信息->命令));
    }
    值 = yyjson_obj_get(根, "session");
    if (yyjson_is_str(值)) {
        复制字符串(信息->会话, yyjson_get_str(值),
                    sizeof(信息->会话));
    }
    值 = yyjson_obj_get(根, "log");
    if (yyjson_is_str(值)) {
        复制字符串(信息->日志路径, yyjson_get_str(值),
                    sizeof(信息->日志路径));
    }
    值 = yyjson_obj_get(根, "pid");
    if (yyjson_is_int(值)) 信息->进程 = yyjson_get_sint(值);
    值 = yyjson_obj_get(根, "pgid");
    if (yyjson_is_int(值)) 信息->进程组 = yyjson_get_sint(值);
    值 = yyjson_obj_get(根, "started_ms");
    if (yyjson_is_int(值)) 信息->开始毫秒 = yyjson_get_sint(值);
    yyjson_doc_free(文档);
    return true;
}

static int 启动任务(void *状态, const char *工作区, const char *命令,
                     const char *会话标识, char *任务标识, size_t 容量,
                     ag_error *错误)
{
    (void)状态;
    if (!命令 || !*命令 || !任务标识 || 容量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid background job");
        return AG_ERR_INVALID;
    }
    char 目录[PATH_MAX];
    if (!作业目录(工作区, 目录, sizeof(目录), true, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }

    char 标识[AG_JOB_ID_MAX];
    char 元数据[PATH_MAX];
    bool 找到空闲 = false;
    for (int 尝试 = 0; 尝试 < 100; 尝试++) {
        unsigned 序号 = atomic_fetch_add(&任务序号, 1);
        snprintf(标识, sizeof(标识), "job-%lld-%d-%u",
                 (long long)当前毫秒(), (int)getpid(), 序号);
        if (!任务文件(目录, 标识, "json", 元数据, sizeof(元数据))) {
            continue;
        }
        if (!文件存在(元数据)) {
            找到空闲 = true;
            break;
        }
    }
    if (!找到空闲) {
        设置错误(错误, AG_ERR_LIMIT, "cannot allocate job id");
        return AG_ERR_LIMIT;
    }

    char 脚本[PATH_MAX];
    char 日志[PATH_MAX];
    if (!任务文件(目录, 标识, "sh", 脚本, sizeof(脚本)) ||
        !任务文件(目录, 标识, "log", 日志, sizeof(日志))) {
        设置错误(错误, AG_ERR_INVALID, "job path too long");
        return AG_ERR_INVALID;
    }
    ag_buf 内容;
    初始化缓冲(&内容);
    bool 生成 = 缓冲追加格式(
        &内容,
        "#!/bin/sh\n"
        "jobdir=$(CDPATH= cd -- \"$(dirname \"$0\")\" && pwd)\n"
        "(\n%s\n)\n"
        "code=$?\n"
        "printf '%%s\\n' \"$code\" > \"$jobdir/%s.exit.tmp\"\n"
        "mv \"$jobdir/%s.exit.tmp\" \"$jobdir/%s.exit\"\n",
        命令, 标识, 标识, 标识);
    if (!生成 ||
        !原子写文件(脚本, 内容.数据, 内容.长度, 错误)) {
        释放缓冲(&内容);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    释放缓冲(&内容);

    int 日志文件 = open(日志, O_CREAT | O_WRONLY | O_TRUNC | O_NOFOLLOW,
                       0600);
    if (日志文件 < 0) {
        设置错误(错误, AG_ERR_IO, "cannot create job log: %s",
                 strerror(errno));
        return AG_ERR_IO;
    }
    close(日志文件);

    int 管道[2];
    if (pipe(管道) != 0) {
        设置错误(错误, AG_ERR_IO, "pipe failed: %s", strerror(errno));
        return AG_ERR_IO;
    }
    pid_t 中间 = fork();
    if (中间 < 0) {
        close(管道[0]);
        close(管道[1]);
        设置错误(错误, AG_ERR_IO, "fork failed: %s", strerror(errno));
        return AG_ERR_IO;
    }
    if (中间 == 0) {
        close(管道[0]);
        if (setsid() < 0) {
            _exit(126);
        }
        pid_t 工作 = fork();
        if (工作 < 0) {
            _exit(125);
        }
        if (工作 == 0) {
            close(管道[1]);
            int 空 = open("/dev/null", O_RDONLY);
            int 输出 = open(日志, O_CREAT | O_WRONLY | O_APPEND | O_NOFOLLOW,
                            0600);
            if (空 >= 0) {
                dup2(空, STDIN_FILENO);
            }
            if (输出 >= 0) {
                dup2(输出, STDOUT_FILENO);
                dup2(输出, STDERR_FILENO);
            }
            if (chdir(工作区) != 0) {
                /* 命令仍会执行；错误会写入日志。 */
            }
            setenv("AG_EXEC_WORKSPACE", 工作区, 1);
            关闭继承描述符();
            execl(Shell路径(), "sh", 脚本, (char *)NULL);
            _exit(127);
        }
        ssize_t 写入 = write(管道[1], &工作, sizeof(工作));
        _exit(写入 == (ssize_t)sizeof(工作) ? 0 : 1);
    }
    close(管道[1]);
    pid_t 工作 = 0;
    ssize_t 读取 = read(管道[0], &工作, sizeof(工作));
    close(管道[0]);
    int 中间状态 = 0;
    while (waitpid(中间, &中间状态, 0) < 0 && errno == EINTR) {
    }
    if (读取 != (ssize_t)sizeof(工作) || 工作 <= 0) {
        kill(-中间, SIGKILL);
        设置错误(错误, AG_ERR_IO, "background job did not start");
        return AG_ERR_IO;
    }

    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        kill(-中间, SIGKILL);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "id", 标识);
    yyjson_mut_obj_add_str(文档, 根, "command", 命令);
    yyjson_mut_obj_add_int(文档, 根, "pid", 工作);
    yyjson_mut_obj_add_int(文档, 根, "pgid", 中间);
    yyjson_mut_obj_add_int(文档, 根, "started_ms", 当前毫秒());
    yyjson_mut_obj_add_str(文档, 根, "session",
                           会话标识 ? 会话标识 : "");
    yyjson_mut_obj_add_str(文档, 根, "log", 日志);
    size_t JSON长度 = 0;
    char *JSON = yyjson_mut_write(文档, 0, &JSON长度);
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        kill(-中间, SIGKILL);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    bool 写入成功 = 原子写文件(元数据, JSON, JSON长度, 错误);
    free(JSON);
    if (!写入成功) {
        kill(-中间, SIGKILL);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    记录已启动任务(标识, 中间);
    复制字符串(任务标识, 标识, 容量);
    return AG_OK;
}

static int 查询任务(void *状态, const char *工作区, const char *任务标识,
                     ag_job_info *信息, ag_error *错误)
{
    (void)状态;
    char 目录[PATH_MAX];
    if (!作业目录(工作区, 目录, sizeof(目录), false, 错误) ||
        !读取元数据(目录, 任务标识, 信息, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    char 退出路径[PATH_MAX];
    char 取消路径[PATH_MAX];
    if (!任务文件(目录, 任务标识, "exit", 退出路径,
                  sizeof(退出路径)) ||
        !任务文件(目录, 任务标识, "cancel", 取消路径,
                  sizeof(取消路径))) {
        设置错误(错误, AG_ERR_INVALID, "job path too long");
        return AG_ERR_INVALID;
    }
    if (文件存在(取消路径)) {
        bool 存活 = 信息->进程组 > 0 &&
                    (kill((pid_t)-信息->进程组, 0) == 0 || errno == EPERM);
        if (!存活) {
            信息->已完成 = true;
            信息->运行中 = false;
            信息->已取消 = true;
            信息->退出码 = -1;
            信息->结束毫秒 = 文件修改毫秒(取消路径);
            return AG_OK;
        }
        信息->运行中 = true;
        return AG_OK;
    }
    if (文件存在(退出路径)) {
        信息->已完成 = true;
        信息->运行中 = false;
        if (!读取退出码(退出路径, &信息->退出码)) {
            信息->退出码 = -1;
        }
        信息->结束毫秒 = 文件修改毫秒(退出路径);
        return AG_OK;
    }
    if (信息->进程组 > 0) {
        if (kill((pid_t)-信息->进程组, 0) == 0 || errno == EPERM) {
            信息->运行中 = true;
            return AG_OK;
        }
    }
    信息->已完成 = true;
    信息->运行中 = false;
    信息->退出码 = -1;
    信息->结束毫秒 = 当前毫秒();
    return AG_OK;
}

static int 读取任务输出(void *状态, const char *工作区,
                         const char *任务标识, int64_t 偏移,
                         char *输出, size_t 容量, int64_t *新偏移,
                         bool *有更多, bool *已完成, ag_error *错误)
{
    if (!输出 || 容量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid output buffer");
        return AG_ERR_INVALID;
    }
    输出[0] = '\0';
    if (新偏移) *新偏移 = 偏移 > 0 ? 偏移 : 0;
    if (有更多) *有更多 = false;
    if (已完成) *已完成 = false;
    ag_job_info 信息;
    int 结果码 = 查询任务(状态, 工作区, 任务标识, &信息, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    if (已完成) *已完成 = 信息.已完成;
    /* 日志路径必须由工作区和任务 ID 推导，不能相信可被模型改写的
     * .agent/jobs 下 JSON 元数据里的 log 字段，否则 job_output 会变成
     * 任意文件读取。 */
    char 日志[PATH_MAX];
    char 目录[PATH_MAX];
    if (!作业目录(工作区, 目录, sizeof(目录), false, 错误) ||
        !任务文件(目录, 任务标识, "log", 日志, sizeof(日志))) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    int 文件 = open(日志, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (文件 < 0) {
        设置错误(错误, AG_ERR_IO, "cannot open job log: %s",
                 strerror(errno));
        return AG_ERR_IO;
    }
    struct stat 信息结构;
    if (fstat(文件, &信息结构) != 0 || !S_ISREG(信息结构.st_mode)) {
        close(文件);
        设置错误(错误, AG_ERR_INVALID, "job log is not a regular file");
        return AG_ERR_INVALID;
    }
    int64_t 大小 = (int64_t)信息结构.st_size;
    int64_t 起点 = 偏移 > 0 ? 偏移 : 0;
    if (起点 > 大小) {
        起点 = 大小;
    }
    if (lseek(文件, (off_t)起点, SEEK_SET) < 0) {
        close(文件);
        设置错误(错误, AG_ERR_IO, "cannot seek job log: %s",
                 strerror(errno));
        return AG_ERR_IO;
    }
    size_t 上限 = 容量 - 1;
    ssize_t 数量 = read(文件, 输出, 上限);
    close(文件);
    if (数量 < 0) {
        设置错误(错误, AG_ERR_IO, "cannot read job log: %s",
                 strerror(errno));
        return AG_ERR_IO;
    }
    /* 日志是任意字节；NUL 会让调用方按 C 字符串处理时提前截断，而偏移
     * 已经前进导致后续内容永久跳过。用可见占位符替代。 */
    for (ssize_t 索引 = 0; 索引 < 数量; 索引++) {
        if (输出[索引] == '\0') {
            输出[索引] = '?';
        }
    }
    输出[数量] = '\0';
    if (新偏移) *新偏移 = 起点 + 数量;
    if (有更多) *有更多 = 起点 + 数量 < 大小;
    return AG_OK;
}

static int 终止任务(void *状态, const char *工作区, const char *任务标识,
                     ag_error *错误)
{
    ag_job_info 信息;
    int 结果码 = 查询任务(状态, 工作区, 任务标识, &信息, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    if (信息.已完成) {
        return AG_OK;
    }
    char 目录[PATH_MAX];
    char 取消路径[PATH_MAX];
    char 脚本路径[PATH_MAX];
    if (!作业目录(工作区, 目录, sizeof(目录), false, 错误) ||
        !任务文件(目录, 任务标识, "cancel", 取消路径,
                  sizeof(取消路径)) ||
        !任务文件(目录, 任务标识, "sh", 脚本路径,
                  sizeof(脚本路径))) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    /* 只有真实启动过的任务才有脚本；避免伪造元数据去终止任意进程组。 */
    if (!文件存在(脚本路径)) {
        设置错误(错误, AG_ERR_INVALID, "job not found");
        return AG_ERR_INVALID;
    }
    if (!任务由本进程启动(任务标识, (pid_t)信息.进程组)) {
        设置错误(错误, AG_ERR_PERMISSION,
                 "job was not started by this plugin instance");
        return AG_ERR_PERMISSION;
    }
    原子写文件(取消路径, "", 0, 错误);
    if (信息.进程组 > 0 &&
        kill((pid_t)-信息.进程组, SIGTERM) != 0 && errno != ESRCH) {
        设置错误(错误, AG_ERR_IO, "cannot stop job: %s",
                 strerror(errno));
        return AG_ERR_IO;
    }
    for (int 轮 = 0; 轮 < 30 && 信息.进程组 > 0; 轮++) {
        if (kill((pid_t)-信息.进程组, 0) != 0 && errno == ESRCH) {
            return AG_OK;
        }
        struct timespec 等待 = {.tv_sec = 0, .tv_nsec = 50 * 1000 * 1000};
        nanosleep(&等待, NULL);
    }
    if (信息.进程组 > 0) {
        (void)kill((pid_t)-信息.进程组, SIGKILL);
    }
    return AG_OK;
}

static int 任务时间比较(const void *左值, const void *右值)
{
    const ag_job_info *左 = (const ag_job_info *)左值;
    const ag_job_info *右 = (const ag_job_info *)右值;
    if (左->开始毫秒 == 右->开始毫秒) {
        return 0;
    }
    return 左->开始毫秒 < 右->开始毫秒 ? 1 : -1;
}

static int 列出任务(void *状态, const char *工作区, ag_job_info **输出,
                     size_t *数量, ag_error *错误)
{
    if (!输出 || !数量) {
        设置错误(错误, AG_ERR_INVALID, "invalid job list request");
        return AG_ERR_INVALID;
    }
    *输出 = NULL;
    *数量 = 0;
    char 目录[PATH_MAX];
    if (!作业目录(工作区, 目录, sizeof(目录), false, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    DIR *目录句柄 = opendir(目录);
    if (!目录句柄) {
        if (errno == ENOENT) {
            return AG_OK;
        }
        设置错误(错误, AG_ERR_IO, "cannot open jobs directory: %s",
                 strerror(errno));
        return AG_ERR_IO;
    }
    ag_job_info *列表 = NULL;
    size_t 数 = 0;
    size_t 容量 = 0;
    struct dirent *项;
    while ((项 = readdir(目录句柄)) != NULL) {
        const char *名称 = 项->d_name;
        size_t 长度 = strlen(名称);
        if (长度 <= 5 || strcmp(名称 + 长度 - 5, ".json") != 0) {
            continue;
        }
        size_t 标识长度 = 长度 - 5;
        if (标识长度 >= AG_JOB_ID_MAX) {
            continue;
        }
        char 标识[AG_JOB_ID_MAX];
        memcpy(标识, 名称, 标识长度);
        标识[标识长度] = '\0';
        ag_error 局部错误;
        清空错误(&局部错误);
        ag_job_info 信息;
        if (查询任务(状态, 工作区, 标识, &信息, &局部错误) != AG_OK) {
            continue;
        }
        if (数 == 容量) {
            size_t 新容量 = 容量 ? 容量 * 2 : 8;
            ag_job_info *新列表 = (ag_job_info *)realloc(
                列表, 新容量 * sizeof(*新列表));
            if (!新列表) {
                free(列表);
                closedir(目录句柄);
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                return AG_ERR_NOMEM;
            }
            列表 = 新列表;
            容量 = 新容量;
        }
        列表[数++] = 信息;
    }
    closedir(目录句柄);
    if (数 > 1) {
        qsort(列表, 数, sizeof(*列表), 任务时间比较);
    }
    *输出 = 列表;
    *数量 = 数;
    return AG_OK;
}

static void 释放任务列表(ag_job_info *列表, size_t 数量)
{
    (void)数量;
    free(列表);
}

static const ag_jobs_ops 任务操作 = {
    .启动 = 启动任务,
    .状态 = 查询任务,
    .输出 = 读取任务输出,
    .终止 = 终止任务,
    .列表 = 列出任务,
    .释放列表 = 释放任务列表,
};

static const ag_jobs_ops *工具服务(const ag_tool_exec *执行,
                                   void **服务状态, ag_error *错误)
{
    if (!执行 || !执行->插件上下文) {
        设置错误(错误, AG_ERR_INVALID, "jobs require a plugin context");
        return NULL;
    }
    if (服务状态) {
        *服务状态 = NULL;
    }
    return &任务操作;
}

/* 后台任务按工作区存储，但工具调用必须再按会话隔离：同一工作区的
 * 另一会话不能凭 id 读/杀本会话的任务。旧任务没有 session 字段时放行。 */
static bool 任务属于当前会话(const ag_job_info *信息,
                              const ag_tool_exec *执行)
{
    (void)执行;
    const char *会话 = 运行时会话标识();
    if (!信息 || !信息->会话[0] || !会话 || !*会话) {
        return true;
    }
    return strcmp(信息->会话, 会话) == 0;
}

static int 任务状态工具(void *状态, const char *参数JSON,
                         ag_tool_output *输出, const ag_tool_exec *执行,
                         ag_error *错误)
{
    (void)状态;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    const char *标识 = 取字符串参数(文档, "job_id", "");
    if (!标识 || !*标识) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "job_id is required");
    }
    char 副本[AG_JOB_ID_MAX];
    复制字符串(副本, 标识, sizeof(副本));
    yyjson_doc_free(文档);

    void *服务状态 = NULL;
    const ag_jobs_ops *操作 = 工具服务(执行, &服务状态, 错误);
    if (!操作) {
        return 工具错误(输出, "%s", 错误->消息);
    }
    ag_job_info 信息;
    if (操作->状态(服务状态, 运行时工作区或插件(执行->插件上下文),
                   副本, &信息, 错误) != AG_OK ||
        !任务属于当前会话(&信息, 执行)) {
        return 工具错误(输出, "job not found");
    }
    ag_buf 结果;
    初始化缓冲(&结果);
    缓冲追加格式(
        &结果,
        "job: %s\nstatus: %s\npid: %lld\npgid: %lld\n"
        "started_ms: %lld\nended_ms: %lld\nexit_code: %d\nlog: %s\n",
        信息.标识,
        信息.运行中 ? "running" : (信息.已取消 ? "cancelled" :
                                  (信息.已完成 ? "completed" : "unknown")),
        (long long)信息.进程, (long long)信息.进程组,
        (long long)信息.开始毫秒, (long long)信息.结束毫秒,
        信息.退出码, 信息.日志路径);
    if (信息.命令[0]) {
        缓冲追加字符串(&结果, "command:\n");
        缓冲追加字符串(&结果, 信息.命令);
        缓冲追加字符(&结果, '\n');
    }
    char *文本 = 取出缓冲(&结果);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static int 任务输出工具(void *状态, const char *参数JSON,
                         ag_tool_output *输出, const ag_tool_exec *执行,
                         ag_error *错误)
{
    (void)状态;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    const char *标识 = 取字符串参数(文档, "job_id", "");
    int64_t 偏移 = 取整数参数(文档, "offset", 0);
    if (!标识 || !*标识) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "job_id is required");
    }
    char 副本[AG_JOB_ID_MAX];
    复制字符串(副本, 标识, sizeof(副本));
    yyjson_doc_free(文档);

    void *服务状态 = NULL;
    const ag_jobs_ops *操作 = 工具服务(执行, &服务状态, 错误);
    if (!操作) {
        return 工具错误(输出, "%s", 错误->消息);
    }
    ag_job_info 信息;
    if (!操作->状态 ||
        操作->状态(服务状态, 运行时工作区或插件(执行->插件上下文),
                   副本, &信息, 错误) != AG_OK ||
        !任务属于当前会话(&信息, 执行)) {
        return 工具错误(输出, "job not found");
    }
    char 缓冲[16384];
    int64_t 新偏移 = 0;
    bool 有更多 = false;
    bool 已完成 = false;
    if (操作->输出(服务状态, 运行时工作区或插件(执行->插件上下文), 副本,
                   偏移, 缓冲, sizeof(缓冲), &新偏移, &有更多,
                   &已完成, 错误) != AG_OK) {
        return 工具错误(输出, "%s", 错误->消息);
    }
    ag_buf 结果;
    初始化缓冲(&结果);
    if (缓冲[0]) {
        缓冲追加字符串(&结果, 缓冲);
    } else {
        缓冲追加字符串(&结果, "(no new output)");
    }
    缓冲追加格式(&结果, "\n\n[offset: %lld, more: %s, done: %s]\n",
                  (long long)新偏移, 有更多 ? "true" : "false",
                  已完成 ? "true" : "false");
    char *文本 = 取出缓冲(&结果);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static int 任务终止工具(void *状态, const char *参数JSON,
                         ag_tool_output *输出, const ag_tool_exec *执行,
                         ag_error *错误)
{
    (void)状态;
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    const char *标识 = 取字符串参数(文档, "job_id", "");
    if (!标识 || !*标识) {
        yyjson_doc_free(文档);
        return 工具错误(输出, "job_id is required");
    }
    char 副本[AG_JOB_ID_MAX];
    复制字符串(副本, 标识, sizeof(副本));
    yyjson_doc_free(文档);

    void *服务状态 = NULL;
    const ag_jobs_ops *操作 = 工具服务(执行, &服务状态, 错误);
    if (!操作) {
        return 工具错误(输出, "%s", 错误->消息);
    }
    ag_job_info 信息;
    if (!操作->状态 ||
        操作->状态(服务状态, 运行时工作区或插件(执行->插件上下文),
                   副本, &信息, 错误) != AG_OK ||
        !任务属于当前会话(&信息, 执行) || !操作->终止 ||
        操作->终止(服务状态, 运行时工作区或插件(执行->插件上下文), 副本,
                   错误) != AG_OK) {
        return 工具错误(输出, "job not found or cannot be terminated");
    }
    char *文本 = 格式化输出("terminated job %s", 副本);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static const ag_tool_spec 任务工具表[] = {
    {
        .名称 = "job_status",
        .描述 = "Check a managed background job started by shell_run with "
                       "background=true.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"job_id\":{\"type\":\"string\"}"
            "},\"required\":[\"job_id\"],\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
        .启用 = 任务工具已启用,
    },
    {
        .名称 = "job_output",
        .描述 = "Read new output from a background job log. Pass the offset "
                       "returned by the previous call.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"job_id\":{\"type\":\"string\"},"
            "\"offset\":{\"type\":\"integer\",\"description\":\"Byte offset; default 0\"}"
            "},\"required\":[\"job_id\"],\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
        .启用 = 任务工具已启用,
    },
    {
        .名称 = "job_kill",
        .描述 = "Terminate a managed background job and its process group.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"job_id\":{\"type\":\"string\"}"
            "},\"required\":[\"job_id\"],\"additionalProperties\":false}",
        .只读 = false,
        .需要授权 = true,
        .破坏性 = true,
        .启用 = 任务工具已启用,
    },
};

static int 任务插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    应用工具链环境(配置JSON);
    int 结果码 = 添加上下文接口(上下文, "jobs", &任务操作, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    if (添加上下文清理(上下文, 清空已启动任务, NULL, 错误) != AG_OK) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    for (size_t 索引 = 0;
         索引 < sizeof(任务工具表) / sizeof(任务工具表[0]); 索引++) {
        结果码 = 添加上下文工具(
            域, &任务工具表[索引],
            索引 == 0 ? 任务状态工具 :
                (索引 == 1 ? 任务输出工具 : 任务终止工具),
            NULL, 错误);
        if (结果码 != AG_OK) {
            释放代理域(域);
            return 结果码;
        }
    }
    释放代理域(域);
    return AG_OK;
}

const ag_plugin_v2 ag_plugin_jobs = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "jobs",
    .名称 = "Background jobs",
    .版本 = "1.0.0",
    .描述 = "Managed background shell jobs with status, output and cancel.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 代理域依赖,
    .应用 = 任务插件应用,
};
