/* tools.browser 进程插件测试：宿主只加载 .so，前端用测试插件提供
 * browser.control，验证工具请求形状、回包透传和 trusted touch 标记。 */
#include "test_host_api.h"

#include "test_common.h"
#include "test_coroutine.h"

#include "agent/plugin.h"
#include "插件宿主/util.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <yyjson.h>

#ifndef AGENT_TEST_CORE_PLUGIN
#define AGENT_TEST_CORE_PLUGIN "libagent_plugin_core.so"
#endif
#ifndef AGENT_TEST_BROWSER_PLUGIN
#define AGENT_TEST_BROWSER_PLUGIN "libagent_plugin_tools_browser.so"
#endif
#ifndef AGENT_TEST_FRONTEND_PLUGIN
#define AGENT_TEST_FRONTEND_PLUGIN \
    "libagent_test_device_control_plugin.so"
#endif

static int 调用远端工具(const char *名称, const char *参数, int *状态,
                      ag_error *错误, char **输出)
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
    *输出 = NULL;
    if (结果 != AG_OK) {
        释放缓冲(&响应);
        return 结果;
    }
    yyjson_doc *文档 = yyjson_read(响应.数据, 响应.长度, 0);
    释放缓冲(&响应);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    *状态 = (int)yyjson_get_sint(yyjson_obj_get(根, "status"));
    yyjson_val *文本 = yyjson_obj_get(根, "text");
    if (yyjson_is_str(文本)) {
        *输出 = strdup(yyjson_get_str(文本));
    }
    yyjson_doc_free(文档);
    return AG_OK;
}

static int 测试主体(void *参数)
{
    (void)参数;
    char 临时[] = "/tmp/agent-browser-XXXXXX";
    if (!mkdtemp(临时)) {
        fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    char 工作区[PATH_MAX];
    snprintf(工作区, sizeof(工作区), "%s/workspace", 临时);
    CHECK(创建目录(工作区, NULL));

    ag_error 错误;
    清空错误(&错误);
    CHECK(初始化插件运行时(&错误) == AG_OK);
    CHECK(进程插件_注册调度(&错误) == AG_OK);
    ag_config 配置;
    初始化配置(&配置);
    配置默认值(&配置);
    CHECK(设置进程配置(&配置, &代理配置操作, &错误) == AG_OK);

    ag_process_plugin_spec 条目[3];
    条目[0] = (ag_process_plugin_spec){
        .路径 = AGENT_TEST_CORE_PLUGIN,
        .期望标识 = "agent.core",
    };
    条目[1] = (ag_process_plugin_spec){
        .路径 = AGENT_TEST_BROWSER_PLUGIN,
        .期望标识 = "tools.browser",
    };
    条目[2] = (ag_process_plugin_spec){
        .路径 = AGENT_TEST_FRONTEND_PLUGIN,
        .期望标识 = "frontend.android",
    };
    CHECK(批量注册进程插件(条目, 3, &错误) == AG_OK);
    char 核心配置[PATH_MAX + 32];
    snprintf(核心配置, sizeof(核心配置), "{\"path\":\"%s\"}", 工作区);
    if (启用插件("agent.core", 核心配置, &错误) != AG_OK) {
        fprintf(stderr, "browser: core enable failed: %s\n", 错误.消息);
        return 1;
    }
    if (启用插件("frontend.android", "{}", &错误) != AG_OK) {
        fprintf(stderr, "browser: frontend enable failed: %s\n", 错误.消息);
        return 1;
    }
    if (启用插件("tools.browser", "{}", &错误) != AG_OK) {
        fprintf(stderr, "browser: plugin enable failed: %s\n", 错误.消息);
        return 1;
    }

    int 状态 = AG_ERR_IO;
    char *输出 = NULL;
    CHECK(调用远端工具("browser_open",
                        "{\"url\":\"https://example.com\"}",
                        &状态, &错误, &输出) == AG_OK);
    if (状态 != AG_OK || !输出 ||
        strstr(输出, "https://example.com/") == NULL) {
        fprintf(stderr, "browser_open status=%d out=%s err=%s\n", 状态,
                输出 ? 输出 : "(null)", 错误.消息);
    }
    CHECK(状态 == AG_OK);
    CHECK(输出 != NULL && strstr(输出, "https://example.com/") != NULL);
    free(输出);

    CHECK(调用远端工具("browser_snapshot", "{}",
                        &状态, &错误, &输出) == AG_OK);
    CHECK(状态 == AG_OK);
    CHECK(输出 != NULL && strstr(输出, "button") != NULL);
    free(输出);

    CHECK(调用远端工具("browser_click", "{\"ref\":1}",
                        &状态, &错误, &输出) == AG_OK);
    CHECK(状态 == AG_OK);
    CHECK(输出 != NULL && strstr(输出, "trusted_touch") != NULL);
    free(输出);

    CHECK(调用远端工具("browser_eval", "{\"script\":\"1+1\"}",
                        &状态, &错误, &输出) == AG_OK);
    CHECK(状态 == AG_OK);
    CHECK(输出 != NULL && strstr(输出, "\"ok\":true") != NULL);
    free(输出);

    CHECK(调用远端工具("browser_screenshot", "{\"attach\":true}",
                        &状态, &错误, &输出) == AG_OK);
    if (状态 != AG_OK || !输出 ||
        strstr(输出, "\"path\"") == NULL ||
        strstr(输出, "\"attach\":true") == NULL) {
        fprintf(stderr, "browser_screenshot status=%d out=%s err=%s\n",
                状态, 输出 ? 输出 : "(null)", 错误.消息);
    }
    CHECK(状态 == AG_OK);
    CHECK(输出 != NULL && strstr(输出, "\"path\"") != NULL);
    CHECK(strstr(输出, "\"attach\":true") != NULL);
    free(输出);

    CHECK(调用远端工具("browser_tabs", "{\"action\":\"list\"}",
                        &状态, &错误, &输出) == AG_OK);
    CHECK(状态 == AG_OK);
    free(输出);

    关闭进程插件管理器();
    fprintf(stderr, "browser test ok (workspace %s)\n", 工作区);
    return 0;
}

int main(void)
{
    return 测试运行协程(测试主体, NULL) == 0 ? 0 : 1;
}
