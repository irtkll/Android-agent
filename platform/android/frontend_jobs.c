/* frontend.android 的 jobs 请求：把 App 的 jobs/job_output/job_kill 翻译成
 * jobs 插件接口。独立文件，避免主前端继续膨胀。 */
#include "frontend_internal.h"

#include "agent/jobs.h"

#include <stdlib.h>
#include <string.h>

typedef enum 作业请求类型 {
    作业请求_列表,
    作业请求_输出,
    作业请求_终止,
} 作业请求类型;

typedef struct 作业请求 {
    作业请求类型 类型;
    const char *工作区;
    const char *标识;
    int64_t 偏移;
    ag_job_info *副本;
    size_t 数量;
    char *输出;
    size_t 容量;
    int64_t *新偏移;
    bool *有更多;
    bool *已完成;
} 作业请求;

static int 作业门回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_jobs_ops *操作 = (const ag_jobs_ops *)接口;
    作业请求 *请求 = (作业请求 *)用户;
    if (!操作 || !请求) {
        设置错误(错误, AG_ERR_INVALID, "invalid jobs request");
        return AG_ERR_INVALID;
    }
    switch (请求->类型) {
    case 作业请求_列表: {
        if (!操作->列表) return AG_ERR_UNSUPPORTED;
        ag_job_info *列表 = NULL;
        size_t 数量 = 0;
        int 结果码 = 操作->列表(NULL, 请求->工作区, &列表, &数量, 错误);
        if (结果码 != AG_OK) {
            return 结果码;
        }
        if (数量 > 0) {
            ag_job_info *副本 = 分配内存(数量 * sizeof(*副本));
            if (!副本) {
                if (操作->释放列表) 操作->释放列表(列表, 数量);
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                return AG_ERR_NOMEM;
            }
            memcpy(副本, 列表, 数量 * sizeof(*副本));
            请求->副本 = 副本;
            请求->数量 = 数量;
        }
        if (操作->释放列表) 操作->释放列表(列表, 数量);
        return AG_OK;
    }
    case 作业请求_输出:
        if (!操作->输出) return AG_ERR_UNSUPPORTED;
        return 操作->输出(NULL, 请求->工作区, 请求->标识, 请求->偏移,
                           请求->输出, 请求->容量, 请求->新偏移,
                           请求->有更多, 请求->已完成, 错误);
    case 作业请求_终止:
        if (!操作->终止) return AG_ERR_UNSUPPORTED;
        return 操作->终止(NULL, 请求->工作区, 请求->标识, 错误);
    }
    设置错误(错误, AG_ERR_INVALID, "unknown jobs request");
    return AG_ERR_INVALID;
}

static int 执行作业请求(作业请求 *请求, ag_error *错误)
{
    if (!前端.上下文 || !请求) {
        设置错误(错误, AG_ERR_INVALID, "jobs service unavailable");
        return AG_ERR_INVALID;
    }
    return 调用插件接口(前端.上下文, "jobs", "jobs", 作业门回调,
                        请求, 错误);
}

static char *生成任务JSON(void)
{
    作业请求 请求 = {
        .类型 = 作业请求_列表,
        .工作区 = 前端.工作区,
    };
    ag_error 错误;
    清空错误(&错误);
    if (执行作业请求(&请求, &错误) != AG_OK) {
        return 复制文本("[]");
    }
    ag_job_info *列表 = 请求.副本;
    size_t 数量 = 请求.数量;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        free(列表);
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_arr(文档);
    yyjson_mut_doc_set_root(文档, 根);
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        const ag_job_info *信息 = &列表[索引];
        yyjson_mut_val *项 = yyjson_mut_arr_add_obj(文档, 根);
        if (!项) {
            continue;
        }
        yyjson_mut_obj_add_str(文档, 项, "id", 信息->标识);
        yyjson_mut_obj_add_str(文档, 项, "command", 信息->命令);
        yyjson_mut_obj_add_str(文档, 项, "session", 信息->会话);
        yyjson_mut_obj_add_str(文档, 项, "log", 信息->日志路径);
        yyjson_mut_obj_add_int(文档, 项, "pid", 信息->进程);
        yyjson_mut_obj_add_int(文档, 项, "pgid", 信息->进程组);
        yyjson_mut_obj_add_int(文档, 项, "started_ms", 信息->开始毫秒);
        yyjson_mut_obj_add_int(文档, 项, "ended_ms", 信息->结束毫秒);
        int64_t 结束 = 信息->结束毫秒 > 0
                           ? 信息->结束毫秒 : 当前毫秒();
        int64_t 时长 = 结束 > 信息->开始毫秒
                           ? 结束 - 信息->开始毫秒 : 0;
        yyjson_mut_obj_add_int(文档, 项, "duration_ms", 时长);
        yyjson_mut_obj_add_int(文档, 项, "exit_code", 信息->退出码);
        yyjson_mut_obj_add_bool(文档, 项, "running", 信息->运行中);
        yyjson_mut_obj_add_bool(文档, 项, "completed", 信息->已完成);
        yyjson_mut_obj_add_bool(文档, 项, "cancelled", 信息->已取消);
    }
    free(列表);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    return JSON;
}

static char *生成作业输出JSON(const char *标识, int64_t 偏移,
                              char *错误输出, size_t 错误容量)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    char 缓冲[16384];
    int64_t 新偏移 = 0;
    bool 有更多 = false;
    bool 已完成 = false;
    作业请求 请求 = {
        .类型 = 作业请求_输出,
        .工作区 = 前端.工作区,
        .标识 = 标识,
        .偏移 = 偏移,
        .输出 = 缓冲,
        .容量 = sizeof(缓冲),
        .新偏移 = &新偏移,
        .有更多 = &有更多,
        .已完成 = &已完成,
    };
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 执行作业请求(&请求, &错误);
    缓冲[sizeof(缓冲) - 1] = '\0';
    if (结果码 == AG_OK) {
        yyjson_mut_obj_add_str(文档, 根, "output", 缓冲);
        yyjson_mut_obj_add_int(文档, 根, "offset", 新偏移);
        yyjson_mut_obj_add_bool(文档, 根, "more", 有更多);
        yyjson_mut_obj_add_bool(文档, 根, "done", 已完成);
    } else {
        const char *消息 = 错误.消息[0] ? 错误.消息
                                         : "jobs service unavailable";
        yyjson_mut_obj_add_str(文档, 根, "error", 消息);
        if (错误输出 && 错误容量) {
            复制字符串(错误输出, 消息, 错误容量);
        }
    }
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    return JSON;
}


void 前端处理作业(uint64_t 标识, const char *方法, yyjson_val *参数)
{
    if (strcmp(方法, "jobs") == 0) {
        char *JSON = 生成任务JSON();
        回复字符串(标识, JSON);
        free(JSON);
        return;
    }
    if (strcmp(方法, "job_output") == 0) {
        const char *作业 = 取字符串(参数, "id");
        if (!作业) {
            回复错误(标识, "missing job id");
            return;
        }
        char *JSON = 生成作业输出JSON(
            作业, 取整数(参数, "offset", 0), NULL, 0);
        回复字符串(标识, JSON);
        free(JSON);
        return;
    }
    if (strcmp(方法, "job_kill") == 0) {
        const char *作业 = 取字符串(参数, "id");
        作业请求 请求 = {
            .类型 = 作业请求_终止,
            .工作区 = 前端.工作区,
            .标识 = 作业,
        };
        ag_error 错误;
        清空错误(&错误);
        回复布尔(标识, 作业 && 执行作业请求(&请求, &错误) == AG_OK);
    }
}
