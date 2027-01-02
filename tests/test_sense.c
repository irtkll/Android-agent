/* device.sense 进程插件测试：假 frontend.android 提供感知事件，验证
 * device_activity 工具和跨进程动态提示段。 */
#include "test_host_api.h"

#include "test_common.h"

#include "agent/plugin.h"
#include "插件宿主/util.h"
#include "test_coroutine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#ifndef AGENT_TEST_CORE_PLUGIN
#define AGENT_TEST_CORE_PLUGIN "libagent_plugin_core.so"
#endif
#ifndef AGENT_TEST_SENSE_PLUGIN
#define AGENT_TEST_SENSE_PLUGIN "libagent_plugin_sense.so"
#endif
#ifndef AGENT_TEST_DEVICE_CONTROL_PLUGIN
#define AGENT_TEST_DEVICE_CONTROL_PLUGIN "libagent_test_device_control_plugin.so"
#endif
#ifndef AGENT_TEST_PROMPT_PROBE_PLUGIN
#define AGENT_TEST_PROMPT_PROBE_PLUGIN "libagent_test_prompt_probe_plugin.so"
#endif
#ifndef AGENT_TEST_ACCESS_PLUGIN
#define AGENT_TEST_ACCESS_PLUGIN "libagent_plugin_access.so"
#endif

static char *调用远端工具(const char *名称, const char *参数, int *状态,
                      ag_error *错误)
{
    char 请求[4096];
    snprintf(请求, sizeof(请求), "{\"name\":\"%s\",\"args\":%s}", 名称,
            参数 ? 参数 : "{}");
    ag_buf 响应;
    初始化缓冲(&响应);
    清空错误(错误);
    int 结果 = 进程插件_调用方法("agent.core", "agent.domain",
                                  "call_tool", 请求, strlen(请求),
                                  &响应, 30000, 错误);
    if (结果 != AG_OK) {
        释放缓冲(&响应);
        return NULL;
    }
    yyjson_doc *文档 = yyjson_read(响应.数据, 响应.长度, 0);
    释放缓冲(&响应);
    if (!文档) {
        return NULL;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    *状态 = (int)yyjson_get_sint(yyjson_obj_get(根, "status"));
    const char *文本 = NULL;
    yyjson_val *值 = yyjson_obj_get(根, "text");
    if (yyjson_is_str(值)) {
        文本 = yyjson_get_str(值);
    }
    char *副本 = 文本 ? strdup(文本) : NULL;
    yyjson_doc_free(文档);
    return 副本;
}

static bool 包含(const char *文本, const char *子串)
{
    return 文本 && strstr(文本, 子串) != NULL;
}

static int 测试主体(void *参数)
{
    (void)参数;
    ag_error 错误;
    清空错误(&错误);
    CHECK(初始化插件运行时(&错误) == AG_OK);
    CHECK(进程插件_注册调度(&错误) == AG_OK);

    ag_config 配置;
    初始化配置(&配置);
    配置默认值(&配置);
    CHECK(设置进程配置(&配置, &代理配置操作, &错误) == AG_OK);

    ag_process_plugin_spec 条目[] = {
        {AGENT_TEST_CORE_PLUGIN, "agent.core", NULL, 0},
        {AGENT_TEST_DEVICE_CONTROL_PLUGIN, "frontend.android", NULL, 0},
        {AGENT_TEST_SENSE_PLUGIN, "device.sense", NULL, 0},
        {AGENT_TEST_ACCESS_PLUGIN, "device.access", NULL, 0},
        {AGENT_TEST_PROMPT_PROBE_PLUGIN, "test.prompt_probe", NULL, 0},
    };
    if (批量注册进程插件(条目, sizeof(条目) / sizeof(条目[0]),
                         &错误) != AG_OK) {
        fprintf(stderr, "batch register: %s\n",
                错误.消息[0] ? 错误.消息 : "unknown");
        return 1;
    }
    const char *启用顺序[] = {"agent.core", "frontend.android",
                               "device.sense", "device.access",
                               "test.prompt_probe"};
    for (size_t 索引 = 0;
         索引 < sizeof(启用顺序) / sizeof(启用顺序[0]); 索引++) {
        if (启用插件(启用顺序[索引], "{}", &错误) != AG_OK) {
            fprintf(stderr, "enable %s: %s\n", 启用顺序[索引],
                    错误.消息[0] ? 错误.消息 : "unknown");
            return 1;
        }
    }

    /* 等宿主完成 ENABLED 广播；工具/提示都在插件主线程按需拉取，不需要
     * 额外轮询线程。 */
    struct timespec 等待 = {.tv_sec = 0, .tv_nsec = 200000000L};
    nanosleep(&等待, NULL);

    int 状态 = AG_ERR_IO;
    char *权限文本 = 调用远端工具("device_permissions", "{}", &状态, &错误);
    if (!权限文本 || 状态 != AG_OK) {
        fprintf(stderr, "device_permissions: %d %s\n", 状态,
                权限文本 ? 权限文本 : (错误.消息[0] ? 错误.消息 : "no output"));
        free(权限文本);
        return 1;
    }
    CHECK(包含(权限文本, "\"accessibility\":true"));
    CHECK(包含(权限文本, "\"notification_granted\":true"));
    free(权限文本);

    char *文本 = 调用远端工具("device_activity",
                          "{\"wait_ms\":5000,\"limit\":20}", &状态, &错误);
    if (!文本 || 状态 != AG_OK) {
        fprintf(stderr, "device_activity: %d %s\n", 状态,
                文本 ? 文本 : (错误.消息[0] ? 错误.消息 : "no output"));
        free(文本);
        return 1;
    }
    CHECK(包含(文本, "Alice: hello"));
    CHECK(包含(文本, "com.example.chat(Chat)"));
    CHECK(包含(文本, "state:"));
    CHECK(包含(文本, "next_after=3"));
    free(文本);

    文本 = 调用远端工具("device_sensors", "{}", &状态, &错误);
    if (!文本 || 状态 != AG_OK) {
        fprintf(stderr, "device_sensors: %d %s\n", 状态,
                文本 ? 文本 : (错误.消息[0] ? 错误.消息 : "no output"));
        free(文本);
        return 1;
    }
    CHECK(包含(文本, "screen up"));
    CHECK(包含(文本, "light=120lx"));
    CHECK(包含(文本, "steps: 1234"));
    CHECK(包含(文本, "touchpanel"));
    CHECK(包含(文本, "accelerometer"));
    free(文本);

    文本 = 调用远端工具("device_camera", "{\"attach\":true}", &状态, &错误);
    if (!文本 || 状态 != AG_OK) {
        fprintf(stderr, "device_camera: %d %s\n", 状态,
                文本 ? 文本 : (错误.消息[0] ? 错误.消息 : "no output"));
        free(文本);
        return 1;
    }
    CHECK(包含(文本, "/tmp/fake-camera.jpg"));
    CHECK(包含(文本, "image/jpeg"));
    CHECK(包含(文本, "\"attach\":true"));
    free(文本);

    文本 = 调用远端工具("prompt_probe", "{}", &状态, &错误);
    if (!文本 || 状态 != AG_OK) {
        fprintf(stderr, "prompt_probe: %d %s\n", 状态,
                文本 ? 文本 : (错误.消息[0] ? 错误.消息 : "no output"));
        free(文本);
        return 1;
    }
    CHECK(包含(文本, "Live device context"));
    CHECK(包含(文本, "Alice: hello"));
    CHECK(包含(文本, "com.example.chat"));
    CHECK(包含(文本, "motion/posture"));
    CHECK(包含(文本, "screen up"));
    CHECK(包含(文本, "touchpanel"));
    free(文本);

    文本 = 调用远端工具("device_activity",
                    "{\"after_seq\":3,\"limit\":10}", &状态, &错误);
    CHECK(文本 != NULL && 状态 == AG_OK);
    CHECK(包含(文本, "(no matching events)"));
    free(文本);

    /* 停用后动态提示段和工具都必须消失，重新启用后恢复。 */
    CHECK(停用插件("device.sense", &错误) == AG_OK);
    文本 = 调用远端工具("prompt_probe", "{}", &状态, &错误);
    CHECK(文本 != NULL && 状态 == AG_OK);
    CHECK(!包含(文本, "Live device context"));
    free(文本);

    CHECK(启用插件("device.sense", "{}", &错误) == AG_OK);
    文本 = 调用远端工具("device_activity", "{\"wait_ms\":5000}", &状态, &错误);
    CHECK(文本 != NULL && 状态 == AG_OK);
    CHECK(包含(文本, "Alice: hello"));
    free(文本);
    文本 = 调用远端工具("prompt_probe", "{}", &状态, &错误);
    CHECK(文本 != NULL && 状态 == AG_OK);
    CHECK(包含(文本, "Live device context"));
    free(文本);

    关闭进程插件管理器();
    释放配置(&配置);
    return 0;
}

int main(void)
{
    return 测试运行协程(测试主体, NULL) == 0 ? 0 : 1;
}
