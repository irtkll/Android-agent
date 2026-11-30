/* jobs 远端代理回归：公共 ag_jobs_ops 回调把状态传成 NULL，代理必须
 * 用同线程的远端调用者上下文完成请求，而不是解引用 NULL 状态。 */
#include "agent/agent.h"
#include "插件宿主/util.h"
#include "remote_codec.h"
#include "test_common.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef struct 假远端状态 {
    int 启动次数;
    int 列表次数;
} 假远端状态;

static bool 假发送(void *用户, const char *目标, const char *接口,
                   const char *方法, const void *请求, size_t 长度,
                   ag_buf *响应, ag_error *错误)
{
    (void)请求;
    (void)长度;
    (void)错误;
    假远端状态 *状态 = (假远端状态 *)用户;
    if (!状态 || !目标 || !接口 || !方法 || !响应) {
        return false;
    }
    if (strcmp(目标, "jobs") != 0 || strcmp(接口, "jobs") != 0) {
        return false;
    }
    if (strcmp(方法, "start") == 0) {
        状态->启动次数++;
        static const char 响应文本[] = "{\"id\":\"job-remote\"}";
        return 缓冲追加(响应, 响应文本, sizeof(响应文本) - 1);
    }
    if (strcmp(方法, "list") == 0) {
        状态->列表次数++;
        static const char 响应文本[] = "{\"jobs\":[]}";
        return 缓冲追加(响应, 响应文本, sizeof(响应文本) - 1);
    }
    return false;
}

typedef struct 启动结果 {
    char 标识[AG_JOB_ID_MAX];
} 启动结果;

static int 启动回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_jobs_ops *操作 = (const ag_jobs_ops *)接口;
    启动结果 *结果 = (启动结果 *)用户;
    if (!操作 || !操作->启动 || !结果) {
        设置错误(错误, AG_ERR_INVALID, "invalid jobs start callback");
        return AG_ERR_INVALID;
    }
    return 操作->启动(NULL, "/tmp", "echo hi", "test", 结果->标识,
                       sizeof(结果->标识), 错误);
}

typedef struct 列表结果 {
    size_t 数量;
    bool 收到空列表;
} 列表结果;

static int 列表回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_jobs_ops *操作 = (const ag_jobs_ops *)接口;
    列表结果 *结果 = (列表结果 *)用户;
    if (!操作 || !操作->列表 || !结果) {
        设置错误(错误, AG_ERR_INVALID, "invalid jobs list callback");
        return AG_ERR_INVALID;
    }
    ag_job_info *列表 = NULL;
    size_t 数量 = 0;
    int 结果码 = 操作->列表(NULL, "/tmp", &列表, &数量, 错误);
    结果->数量 = 数量;
    结果->收到空列表 = 列表 == NULL;
    if (操作->释放列表) {
        操作->释放列表(列表, 数量);
    }
    return 结果码;
}

int main(void)
{
    假远端状态 假状态 = {0};
    远端调用者 调用者;
    远端调用者_初始化(&调用者, &假状态, 0, 假发送, NULL);

    ag_error 错误;
    清空错误(&错误);
    启动结果 启动 = {0};
    CHECK(远端接口_调用(&调用者, "jobs", "jobs", 启动回调, &启动,
                        &错误) == AG_OK);
    CHECK(strcmp(启动.标识, "job-remote") == 0);
    CHECK(假状态.启动次数 == 1);

    清空错误(&错误);
    列表结果 列表 = {0};
    CHECK(远端接口_调用(&调用者, "jobs", "jobs", 列表回调, &列表,
                        &错误) == AG_OK);
    CHECK(列表.数量 == 0);
    CHECK(列表.收到空列表);
    CHECK(假状态.列表次数 == 1);

    远端调用者_销毁(&调用者);
    return 0;
}
