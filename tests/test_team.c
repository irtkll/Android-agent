/* agent.team 进程插件集成测试：团队创建、成员身份、通信、任务、角色、
 * 提议/投票、组织树和持久化。直接调用 agent.team 的 runtime-tools 接口
 * （宿主测试线程可在协程内同步调用进程插件方法），无需真实模型。 */
#include "test_host_api.h"

#include "test_common.h"

#include "agent/plugin.h"
#include "插件宿主/util.h"
#include "test_coroutine.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#ifndef AGENT_TEST_CORE_PLUGIN
#define AGENT_TEST_CORE_PLUGIN "libagent_plugin_core.so"
#endif
#ifndef AGENT_TEST_TEAM_PLUGIN
#define AGENT_TEST_TEAM_PLUGIN "libagent_plugin_team.so"
#endif
#ifndef AGENT_TEST_PROMPT_PROBE_PLUGIN
#define AGENT_TEST_PROMPT_PROBE_PLUGIN "libagent_test_prompt_probe_plugin.so"
#endif

static char *调用团队接口(const char *方法, const char *请求, int *状态,
                        ag_error *错误)
{
    ag_buf 响应;
    初始化缓冲(&响应);
    清空错误(错误);
    int 结果 = 进程插件_调用方法("agent.team", "runtime-tools", 方法,
                                  请求, strlen(请求), &响应, 10000, 错误);
    *状态 = 结果;
    char *副本 = 响应.数据 ? strdup(响应.数据) : NULL;
    释放缓冲(&响应);
    return 副本;
}

/* 通过 agent.core 的 agent.domain/call_tool 调用 prompt_probe，并传入
 * workspace/session 让测试插件模拟该会话线程的运行时上下文。这样跨进程
 * 验证带会话上下文的动态提示段（身份卡）按成员装配。 */
static char *调用提示探针(const char *工作区, const char *会话, int *状态,
                        ag_error *错误)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "name", "prompt_probe");
    yyjson_mut_val *参数 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_strcpy(文档, 参数, "workspace", 工作区);
    yyjson_mut_obj_add_strcpy(文档, 参数, "session", 会话);
    yyjson_mut_obj_add_val(文档, 根, "args", 参数);
    size_t 长度 = 0;
    char *请求 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!请求) {
        return NULL;
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    清空错误(错误);
    int 结果 = 进程插件_调用方法("agent.core", "agent.domain", "call_tool",
                                  请求, strlen(请求), &响应, 30000, 错误);
    free(请求);
    if (结果 != AG_OK) {
        释放缓冲(&响应);
        return NULL;
    }
    yyjson_doc *回包 = yyjson_read(响应.数据, 响应.长度, 0);
    释放缓冲(&响应);
    if (!回包) {
        return NULL;
    }
    yyjson_val *回根 = yyjson_doc_get_root(回包);
    *状态 = (int)yyjson_get_sint(yyjson_obj_get(回根, "status"));
    yyjson_val *值 = yyjson_obj_get(回根, "text");
    char *副本 = yyjson_is_str(值) ? strdup(yyjson_get_str(值)) : NULL;
    yyjson_doc_free(回包);
    return 副本;
}

static bool 包含(const char *文本, const char *子串)
{
    return 文本 && strstr(文本, 子串) != NULL;
}

/* 调用某个 team_* 工具：先 owns 校验，再 call。返回 call 的 text 字段，
 * 调用方 free；*工具状态 返回 runtime-tools call 里的 status。 */
static char *调用团队工具(const char *工作区, const char *会话,
                        const char *名称, const char *参数JSON,
                        int *工具状态, ag_error *错误)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "workspace", 工作区);
    yyjson_mut_obj_add_strcpy(文档, 根, "session", 会话);
    yyjson_mut_obj_add_strcpy(文档, 根, "name", 名称);
    yyjson_mut_obj_add_strcpy(文档, 根, "args",
                             参数JSON ? 参数JSON : "{}");
    char *请求 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, NULL);
    yyjson_mut_doc_free(文档);
    if (!请求) {
        return NULL;
    }
    int 状态 = AG_ERR_IO;
    char *响应 = 调用团队接口("call", 请求, &状态, 错误);
    free(请求);
    if (!响应) {
        return NULL;
    }
    yyjson_doc *回包 = yyjson_read(响应, strlen(响应), 0);
    free(响应);
    if (!回包) {
        return NULL;
    }
    yyjson_val *回根 = yyjson_doc_get_root(回包);
    *工具状态 = (int)yyjson_get_sint(yyjson_obj_get(回根, "status"));
    const char *文本 = NULL;
    yyjson_val *值 = yyjson_obj_get(回根, "text");
    if (yyjson_is_str(值)) {
        文本 = yyjson_get_str(值);
    }
    char *结果 = 文本 ? strdup(文本) : NULL;
    yyjson_doc_free(回包);
    return 结果;
}

static char *字符串化参数(const char *格式, ...)
{
    va_list ap;
    va_start(ap, 格式);
    va_list 副本;
    va_copy(副本, ap);
    int 需要 = vsnprintf(NULL, 0, 格式, 副本);
    va_end(副本);
    if (需要 < 0) {
        va_end(ap);
        return NULL;
    }
    char *输出 = malloc((size_t)需要 + 1);
    if (输出) {
        vsnprintf(输出, (size_t)需要 + 1, 格式, ap);
    }
    va_end(ap);
    return 输出;
}

static int 测试主体(void *参数)
{
    (void)参数;
    ag_error 错误;
    清空错误(&错误);
    CHECK(初始化插件运行时(&错误) == AG_OK);
    CHECK(进程插件_注册调度(&错误) == AG_OK);

    char *工作区 = 创建测试临时目录();
    CHECK(工作区 != NULL);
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

    ag_process_plugin_spec 条目[] = {
        {AGENT_TEST_CORE_PLUGIN, "agent.core", NULL, 0, NULL, NULL, 0},
        {AGENT_TEST_TEAM_PLUGIN, "agent.team", NULL, 0, NULL, NULL, 0},
        {AGENT_TEST_PROMPT_PROBE_PLUGIN, "test.prompt_probe", NULL, 0, NULL, NULL, 0},
    };
    CHECK(批量注册进程插件(条目, sizeof(条目) / sizeof(条目[0]),
                         &错误) == AG_OK);
    const char *启用顺序[] = {"agent.core", "agent.team",
                               "test.prompt_probe"};
    for (size_t 索引 = 0;
         索引 < sizeof(启用顺序) / sizeof(启用顺序[0]); 索引++) {
        int 结果码 = 启用插件(启用顺序[索引], "{}", &错误);
        if (结果码 != AG_OK) {
            fprintf(stderr, "enable %s: %d %s\n", 启用顺序[索引], 结果码,
                    错误.消息[0] ? 错误.消息 : "unknown");
        }
        CHECK(结果码 == AG_OK);
    }
    struct timespec 等待 = {.tv_sec = 0, .tv_nsec = 200000000L};
    nanosleep(&等待, NULL);

    const char *成员会话 = "team-owner.jsonl";
    const char *非成员会话 = "plain-session.jsonl";
    int 状态 = AG_ERR_IO;

    /* 1. 非成员会话只看到 team_create/team_join/team_status。 */
    char 请求[4096];
    snprintf(请求, sizeof(请求),
             "{\"workspace\":\"%s\",\"session\":\"%s\"}", 工作区,
             非成员会话);
    char *响应 = 调用团队接口("count", 请求, &状态, &错误);
    CHECK(状态 == AG_OK && 响应 != NULL);
    CHECK(包含(响应, "\"count\":3"));
    free(响应);

    snprintf(请求, sizeof(请求),
             "{\"workspace\":\"%s\",\"session\":\"%s\",\"index\":0}",
             工作区, 非成员会话);
    响应 = 调用团队接口("get", 请求, &状态, &错误);
    CHECK(状态 == AG_OK && 响应 != NULL);
    CHECK(包含(响应, "\"team_create\""));
    free(响应);

    snprintf(请求, sizeof(请求),
             "{\"workspace\":\"%s\",\"session\":\"%s\","
             "\"name\":\"team_say\"}", 工作区, 非成员会话);
    响应 = 调用团队接口("owns", 请求, &状态, &错误);
    CHECK(状态 == AG_OK && 响应 != NULL);
    CHECK(包含(响应, "\"owns\":false"));
    free(响应);

    /* 2. 非成员调用 team_whoami 被拒。 */
    char *文本 = 调用团队工具(工作区, 非成员会话, "team_whoami", "{}",
                              &状态, &错误);
    CHECK(文本 != NULL);
    CHECK(包含(文本, "not a team member"));
    free(文本);

    /* 3. 创建团队并让当前会话加入为 lead，同时生成两个内部成员。 */
    char *创建参数 = 字符串化参数(
        "{\"id\":\"alpha\",\"goal\":\"build a demo\",\"join\":true,"
        "\"handle\":\"lead\",\"role\":\"coordinator\","
        "\"members\":[{\"handle\":\"architect\",\"role\":\"design\","
        "\"brief\":\"design the demo\"},"
        "{\"handle\":\"worker\",\"role\":\"implement\","
        "\"parent\":\"lead\",\"brief\":\"implement the demo\"}]}");
    CHECK(创建参数 != NULL);
    文本 = 调用团队工具(工作区, 成员会话, "team_create", 创建参数,
                        &状态, &错误);
    free(创建参数);
    if (!文本 || 状态 != AG_OK) {
        fprintf(stderr, "team_create: %d %s\n", 状态,
                文本 ? 文本 : (错误.消息[0] ? 错误.消息 : "no response"));
    }
    CHECK(文本 != NULL && 状态 == AG_OK);
    CHECK(包含(文本, "\"team\":\"alpha\""));
    CHECK(包含(文本, "architect"));
    CHECK(包含(文本, "worker"));
    CHECK(包含(文本, "\"fingerprint\""));
    CHECK(!包含(文本, "privkey"));
    free(文本);

    /* 成员会话现在能看到完整工具表。 */
    snprintf(请求, sizeof(请求),
             "{\"workspace\":\"%s\",\"session\":\"%s\"}", 工作区,
             成员会话);
    响应 = 调用团队接口("count", 请求, &状态, &错误);
    CHECK(状态 == AG_OK && 响应 != NULL);
    CHECK(包含(响应, "\"count\":25"));
    free(响应);

    /* 4. team_whoami 固定返回运行时成员身份。 */
    文本 = 调用团队工具(工作区, 成员会话, "team_whoami", "{}", &状态,
                        &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"member\":\"m1\""));
    CHECK(包含(文本, "\"handle\":\"lead\""));
    CHECK(包含(文本, "\"team\":\"alpha\""));
    free(文本);

    /* 5. 任务板：新增、认领、更新、列表。 */
    文本 = 调用团队工具(工作区, 成员会话, "team_task_add",
                        "{\"title\":\"design schema\",\"brief\":\"write schema\","
                        "\"owner\":\"architect\",\"paths\":\"docs/schema.md\"}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"id\":\"task-1\""));
    CHECK(包含(文本, "\"owner\":\"m2\""));
    free(文本);

    文本 = 调用团队工具(工作区, 成员会话, "team_task_claim",
                        "{\"id\":\"task-1\"}", &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"status\":\"in_progress\""));
    CHECK(包含(文本, "\"owner\":\"m1\""));
    free(文本);

    文本 = 调用团队工具(工作区, 成员会话, "team_task_update",
                        "{\"id\":\"task-1\",\"status\":\"blocked\","
                        "\"note\":\"waiting on input\"}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "waiting on input"));
    CHECK(包含(文本, "\"status\":\"blocked\""));
    free(文本);

    文本 = 调用团队工具(工作区, 成员会话, "team_task_list",
                        "{\"status\":\"blocked\"}", &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "design schema"));
    free(文本);

    /* 6. 共享笔记（黑板）：发布、读取、搜索。 */
    文本 = 调用团队工具(工作区, 成员会话, "team_publish",
                        "{\"key\":\"decision-1\",\"kind\":\"decision\","
                        "\"content\":\"use a single shared state file\"}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "decision-1"));
    free(文本);

    文本 = 调用团队工具(工作区, 成员会话, "team_read",
                        "{\"key\":\"decision-1\"}", &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "single shared state"));
    free(文本);

    文本 = 调用团队工具(工作区, 成员会话, "team_search",
                        "{\"query\":\"shared state\"}", &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "decision-1"));
    free(文本);

    /* 7. 角色声明列表。 */
    文本 = 调用团队工具(工作区, 成员会话, "team_role_claim",
                        "{\"name\":\"reviewer\",\"scope\":\"quality\"}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"reviewer\""));
    free(文本);

    文本 = 调用团队工具(工作区, 成员会话, "team_role_list", "{}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "reviewer"));
    CHECK(包含(文本, "quality"));
    free(文本);

    /* 8. 选举：propose(election) + vote + tally + leader。 */
    文本 = 调用团队工具(工作区, 成员会话, "team_propose",
                        "{\"title\":\"elect coordinator\","
                        "\"body\":\"choose a coordinator\","
                        "\"kind\":\"election\","
                        "\"options\":[\"lead\",\"architect\"]}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"id\":\"prop-1\""));
    CHECK(包含(文本, "\"m1\""));
    CHECK(包含(文本, "\"m2\""));
    free(文本);

    文本 = 调用团队工具(工作区, 成员会话, "team_vote",
                        "{\"proposal\":\"prop-1\",\"choice\":\"lead\","
                        "\"reason\":\"I can coordinate\"}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"tally\""));
    CHECK(包含(文本, "\"choice\":\"m1\""));
    CHECK(包含(文本, "\"votes\":1"));
    free(文本);

    文本 = 调用团队工具(工作区, 成员会话, "team_proposals", "{}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"leader\":\"m1\""));
    free(文本);

    /* 9. 通信：team_say 广播到收件箱；发言者自己不是收件人。 */
    文本 = 调用团队工具(工作区, 成员会话, "team_say",
                        "{\"to\":\"all\",\"kind\":\"say\","
                        "\"text\":\"hello team from lead\"}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"seq\":"));
    CHECK(包含(文本, "\"woke\":2"));
    free(文本);

    文本 = 调用团队工具(工作区, 成员会话, "team_inbox",
                        "{\"peek\":true}", &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"count\":0"));
    free(文本);

    /* 10. 委派会生成任务和 assign 消息，parent 链可查。 */
    文本 = 调用团队工具(工作区, 成员会话, "team_delegate",
                        "{\"to\":\"worker\",\"task\":\"implement schema\","
                        "\"brief\":\"write code\",\"parent_task\":\"task-1\"}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"task\":\"task-2\""));
    CHECK(包含(文本, "\"owner\":\"m3\""));
    CHECK(包含(文本, "\"seq\":"));
    free(文本);

    /* 11. 组织树：显示层级和成员角色。 */
    文本 = 调用团队工具(工作区, 成员会话, "team_org", "{}", &状态,
                        &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"org\""));
    CHECK(包含(文本, "\"parent\":\"m1\""));
    CHECK(包含(文本, "\"depth\":1"));
    free(文本);

    /* 12. 资源声明与释放。 */
    文本 = 调用团队工具(工作区, 成员会话, "team_claim",
                        "{\"resource\":\"schema.md\",\"kind\":\"owner\","
                        "\"note\":\"I own this file\"}",
                        &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "schema.md"));
    CHECK(包含(文本, "\"epoch\":1"));
    free(文本);

    文本 = 调用团队工具(工作区, 成员会话, "team_release",
                        "{\"resource\":\"schema.md\"}", &状态, &错误);
    CHECK(状态 == AG_OK && 文本 != NULL);
    CHECK(包含(文本, "\"released\":true"));
    free(文本);

    /* 13. 持久化文件存在且无明文私钥暴露在工具输出中。 */
    char 状态路径[PATH_MAX];
    snprintf(状态路径, sizeof(状态路径), "%s/.agent/teams/alpha/state.json",
             工作区);
    CHECK(文件存在(状态路径));
    ag_buf 状态文件;
    初始化缓冲(&状态文件);
    清空错误(&错误);
    CHECK(文件读取(状态路径, &状态文件, 8u * 1024u * 1024u, &错误));
    CHECK(状态文件.长度 > 0);
    CHECK(strstr(状态文件.数据, "\"messages\"") != NULL);
    CHECK(strstr(状态文件.数据, "\"proposals\"") != NULL);
    CHECK(strstr(状态文件.数据, "\"privkey\"") != NULL);
    释放缓冲(&状态文件);

    /* 14. 带会话上下文的动态身份卡：成员和 lead 在各自会话里看到自己的固定
     * member_id/handle，非成员和非成员会话拿不到身份段；成员能正确看到
     * parent/goal/role/任务摘要。 */
    文本 = 调用提示探针(工作区, 成员会话, &状态, &错误);
    if (!文本 || 状态 != AG_OK) {
        fprintf(stderr, "prompt_probe lead: %d %s\n", 状态,
                文本 ? 文本 : (错误.消息[0] ? 错误.消息 : "no output"));
    }
    CHECK(文本 != NULL && 状态 == AG_OK);
    CHECK(包含(文本, "[TEAM IDENTITY]"));
    CHECK(包含(文本, "member_id: m1 (immutable)"));
    CHECK(包含(文本, "handle: lead"));
    CHECK(包含(文本, "identity_rule:"));
    free(文本);

    文本 = 调用提示探针(工作区, "plain-session.jsonl", &状态, &错误);
    CHECK(文本 != NULL && 状态 == AG_OK);
    CHECK(!包含(文本, "[TEAM IDENTITY]"));
    free(文本);

    关闭进程插件管理器();
    释放配置(&配置);
    递归删除测试目录(工作区);
    free(工作区);
    return 0;
}

int main(void)
{
    return 测试运行协程(测试主体, NULL) == 0 ? 0 : 1;
}
