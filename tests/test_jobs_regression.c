#include "test_host_api.h"

#include "agent/config.h"
#include "agent/jobs.h"
#include "agent/plugin.h"
#include "test_common.h"
#include "test_coroutine.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <yyjson.h>

#ifndef AGENT_TEST_CORE_PLUGIN
#define AGENT_TEST_CORE_PLUGIN "libagent_plugin_core.so"
#endif
#ifndef AGENT_TEST_JOBS_PLUGIN
#define AGENT_TEST_JOBS_PLUGIN "libagent_plugin_jobs.so"
#endif

static char *调用(const char *接口, const char *方法, const char *请求,
                 int *状态, ag_error *错误)
{
    ag_buf 响应;
    初始化缓冲(&响应);
    清空错误(错误);
    *状态 = 进程插件_调用方法("jobs", 接口, 方法, 请求,
                              请求 ? strlen(请求) : 0, &响应, 20000,
                              错误);
    char *副本 = 响应.数据 ? strdup(响应.数据) : NULL;
    释放缓冲(&响应);
    return 副本;
}

static char *字段(const char *响应, const char *键)
{
    yyjson_doc *文档 = 响应 ? yyjson_read(响应, strlen(响应), 0) : NULL;
    if (!文档) {
        return NULL;
    }
    yyjson_val *值 = yyjson_obj_get(yyjson_doc_get_root(文档), 键);
    char *副本 = yyjson_is_str(值) ? strdup(yyjson_get_str(值)) : NULL;
    yyjson_doc_free(文档);
    return 副本;
}

static bool 完成(const char *响应)
{
    yyjson_doc *文档 = 响应 ? yyjson_read(响应, strlen(响应), 0) : NULL;
    if (!文档) {
        return false;
    }
    yyjson_val *任务 = yyjson_obj_get(yyjson_doc_get_root(文档), "job");
    yyjson_val *值 = 任务 ? yyjson_obj_get(任务, "completed") : NULL;
    bool 结果 = yyjson_is_bool(值) && yyjson_get_bool(值);
    yyjson_doc_free(文档);
    return 结果;
}

static int 测试逻辑(void *参数)
{
    (void)参数;
    ag_error 错误;
    清空错误(&错误);
    CHECK(初始化插件运行时(&错误) == AG_OK);
    CHECK(进程插件_注册调度(&错误) == AG_OK);

    ag_config 配置;
    初始化配置(&配置);
    配置默认值(&配置);
    配置产品默认值(&配置);
    free(配置.接口密钥);
    配置.接口密钥 = 复制文本("test-key");
    free(配置.提供者名称);
    配置.提供者名称 = 复制文本("openai");
    free(配置.会话名称);
    配置.会话名称 = 复制文本("jsonl");
    free(配置.代理循环名称);
    配置.代理循环名称 = 复制文本("react");
    CHECK(设置进程配置(&配置, &代理配置操作, &错误) == AG_OK);

    char *工作区 = 创建测试临时目录();
    CHECK(工作区 != NULL);
    char 代理目录[4096];
    snprintf(代理目录, sizeof(代理目录), "%s/.agent", 工作区);
    CHECK(mkdir(代理目录, 0700) == 0 || errno == EEXIST);
    char 核心配置[4200];
    snprintf(核心配置, sizeof(核心配置), "{\"path\":\"%s\"}", 工作区);

    ag_process_plugin_spec 条目[] = {
        {AGENT_TEST_CORE_PLUGIN, "agent.core", NULL, 0},
        {AGENT_TEST_JOBS_PLUGIN, "jobs", NULL, 0},
    };
    CHECK(批量注册进程插件(条目, 2, &错误) == AG_OK);
    CHECK(启用插件("agent.core", 核心配置, &错误) == AG_OK);
    CHECK(启用插件("jobs", "{}", &错误) == AG_OK);

    char 请求[4096];
    int 状态 = AG_ERR_IO;
    snprintf(请求, sizeof(请求),
             "{\"workspace\":\"%s\",\"session\":\"jobs-test\","
             "\"command\":\"printf job-ok\"}", 工作区);
    char *响应 = 调用("jobs", "start", 请求, &状态, &错误);
    if (状态 != AG_OK) {
        fprintf(stderr, "jobs start: %d %s / %s\n", 状态,
                错误.消息[0] ? 错误.消息 : "(none)",
                响应 ? 响应 : "(null)");
    }
    CHECK(状态 == AG_OK);
    char *标识 = 字段(响应, "id");
    free(响应);
    CHECK(标识 != NULL && 标识[0]);

    bool 已结束 = false;
    for (int 次数 = 0; 次数 < 100 && !已结束; 次数++) {
        snprintf(请求, sizeof(请求),
                 "{\"workspace\":\"%s\",\"id\":\"%s\"}",
                 工作区, 标识);
        状态 = AG_ERR_IO;
        响应 = 调用("jobs", "status", 请求, &状态, &错误);
        CHECK(状态 == AG_OK);
        已结束 = 完成(响应);
        free(响应);
        if (!已结束) {
            usleep(50 * 1000);
        }
    }
    CHECK(已结束);

    snprintf(请求, sizeof(请求),
             "{\"workspace\":\"%s\",\"id\":\"%s\"}", 工作区, 标识);
    状态 = AG_ERR_IO;
    响应 = 调用("jobs", "output", 请求, &状态, &错误);
    CHECK(状态 == AG_OK);
    CHECK(响应 != NULL && strstr(响应, "job-ok") != NULL);
    free(响应);

    snprintf(请求, sizeof(请求),
             "{\"workspace\":\"%s\",\"session\":\"jobs-test\","
             "\"command\":\"sleep 30\"}", 工作区);
    状态 = AG_ERR_IO;
    响应 = 调用("jobs", "start", 请求, &状态, &错误);
    CHECK(状态 == AG_OK);
    char *长标识 = 字段(响应, "id");
    free(响应);
    CHECK(长标识 != NULL && 长标识[0]);
    snprintf(请求, sizeof(请求),
             "{\"workspace\":\"%s\",\"id\":\"%s\"}", 工作区, 长标识);
    状态 = AG_ERR_IO;
    响应 = 调用("jobs", "kill", 请求, &状态, &错误);
    CHECK(状态 == AG_OK);
    free(响应);
    free(长标识);
    free(标识);

    递归删除测试目录(工作区);
    free(工作区);
    释放配置(&配置);
    return 0;
}

static int 测试主体(void *参数)
{
    int 结果 = 测试逻辑(参数);
    关闭进程插件管理器();
    return 结果;
}

int main(void)
{
    return 测试运行协程(测试主体, NULL) == 0 ? 0 : 1;
}
