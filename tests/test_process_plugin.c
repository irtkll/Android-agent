#include "test_host_api.h"

#include "test_common.h"

#include "agent/plugin.h"
#include "agent/session.h"
#include "插件宿主/util.h"
#include "test_coroutine.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <yyjson.h>

#ifndef AGENT_TEST_CORE_PLUGIN
#define AGENT_TEST_CORE_PLUGIN "libagent_plugin_core.so"
#endif
#ifndef AGENT_TEST_TIME_PLUGIN
#define AGENT_TEST_TIME_PLUGIN "libagent_plugin_tools_time.so"
#endif
#ifndef AGENT_TEST_FS_PLUGIN
#define AGENT_TEST_FS_PLUGIN "libagent_plugin_tools_fs.so"
#endif
#ifndef AGENT_TEST_CRASH_PLUGIN
#define AGENT_TEST_CRASH_PLUGIN "libagent_test_crash_plugin.so"
#endif

static char *调用远端工具(const char *名称,
                      const char *参数, int *状态, ag_error *错误)
{
    char 请求[4096];
    snprintf(请求, sizeof(请求), "{\"name\":\"%s\",\"args\":%s}", 名称,
            参数 ? 参数 : "{}");
    ag_buf 响应;
    初始化缓冲(&响应);
    清空错误(错误);
    int 结果 = 进程插件_调用方法("agent.core", "agent.domain",
                                  "call_tool", 请求, strlen(请求),
                                  &响应, 20000, 错误);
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

static char *调用远端接口(const char *接口, const char *方法,
                        const char *请求, int *状态, ag_error *错误)
{
    ag_buf 响应;
    初始化缓冲(&响应);
    清空错误(错误);
    int 结果 = 进程插件_调用方法("agent.core", 接口, 方法,
                                 请求, strlen(请求), &响应, 20000, 错误);
    *状态 = 结果;
    char *副本 = 响应.数据 ? strdup(响应.数据) : NULL;
    if (结果 != AG_OK) {
        释放缓冲(&响应);
        return 副本;
    }
    释放缓冲(&响应);
    return 副本;
}

static char *响应字段(const char *响应, const char *键)
{
    if (!响应) {
        return NULL;
    }
    yyjson_doc *文档 = yyjson_read(响应, strlen(响应), 0);
    if (!文档) {
        return NULL;
    }
    yyjson_val *值 = yyjson_obj_get(yyjson_doc_get_root(文档), 键);
    char *副本 = yyjson_is_str(值) ? strdup(yyjson_get_str(值)) : NULL;
    yyjson_doc_free(文档);
    return 副本;
}

/* 会话管理是旧回归测试里最容易悄悄坏掉的一块：创建/列表/重命名/打开/
 * 截断/删除都走 agent.domain 的 session 方法，必须保持可用。 */
static int 测试会话管理(ag_error *错误)
{
    int 状态 = AG_ERR_IO;
    char *响应 = 调用远端接口("agent.domain", "session.create", "{}",
                              &状态, 错误);
    CHECK(状态 == AG_OK);
    char *标识 = 响应字段(响应, "id");
    free(响应);
    CHECK(标识 != NULL && 标识[0] != '\0');

    char 请求[AG_SESSION_ID_MAX + 64];
    snprintf(请求, sizeof(请求),
             "{\"id\":\"%s\",\"title\":\"回归标题\"}", 标识);
    状态 = AG_ERR_IO;
    响应 = 调用远端接口("agent.domain", "session.rename", 请求,
                         &状态, 错误);
    CHECK(状态 == AG_OK);
    free(响应);

    状态 = AG_ERR_IO;
    响应 = 调用远端接口("agent.domain", "session.list", "{}", &状态, 错误);
    CHECK(状态 == AG_OK);
    CHECK(响应 != NULL && strstr(响应, "回归标题") != NULL);
    CHECK(响应 != NULL && strstr(响应, 标识) != NULL);
    free(响应);

    状态 = AG_ERR_IO;
    snprintf(请求, sizeof(请求), "{\"id\":\"%s\"}", 标识);
    响应 = 调用远端接口("agent.domain", "session.open", 请求, &状态, 错误);
    CHECK(状态 == AG_OK);
    free(响应);

    状态 = AG_ERR_IO;
    响应 = 调用远端接口("agent.domain", "session.current", "{}", &状态, 错误);
    CHECK(状态 == AG_OK);
    CHECK(响应 != NULL && strstr(响应, 标识) != NULL);
    free(响应);

    状态 = AG_ERR_IO;
    响应 = 调用远端接口("agent.domain", "session.path", "{}", &状态, 错误);
    CHECK(状态 == AG_OK);
    char *路径 = 响应字段(响应, "path");
    CHECK(路径 != NULL && strstr(路径, ".agent/sessions") != NULL);
    free(响应);

    /* 空会话没有可截断的回合；先写入一条用户消息，再验证截断。 */
    CHECK(测试写文件(路径, "{\"role\":\"user\",\"content\":\"x\"}\n"));
    状态 = AG_ERR_IO;
    响应 = 调用远端接口("agent.domain", "session.truncate", "{}",
                         &状态, 错误);
    CHECK(状态 == AG_OK);
    free(响应);
    free(路径);

    状态 = AG_ERR_IO;
    响应 = 调用远端接口("agent.domain", "session.delete", 请求, &状态, 错误);
    CHECK(状态 == AG_OK);
    free(响应);
    free(标识);
    return 0;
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

    /* 依赖边在批量注册时按元数据一次建成；插件到插件的调用依赖这些边。 */
    ag_process_plugin_spec 条目[] = {
        {AGENT_TEST_CORE_PLUGIN, "agent.core", NULL, 0},
        {AGENT_TEST_TIME_PLUGIN, "tools.time", NULL, 0},
        {AGENT_TEST_FS_PLUGIN, "tools.fs", NULL, 0},
        {AGENT_TEST_CRASH_PLUGIN, "test.crash", NULL, 0},
    };
    if (批量注册进程插件(条目, sizeof(条目) / sizeof(条目[0]),
                         &错误) != AG_OK) {
        fprintf(stderr, "batch register: %s\n",
                错误.消息[0] ? 错误.消息 : "unknown");
        return 1;
    }
    const char *启用顺序[] = {"agent.core", "tools.time", "tools.fs",
                               "test.crash"};
    for (size_t 索引 = 0;
         索引 < sizeof(启用顺序) / sizeof(启用顺序[0]); 索引++) {
        if (启用插件(启用顺序[索引], "{}", &错误) != AG_OK) {
            fprintf(stderr, "enable %s: %s\n", 启用顺序[索引],
                    错误.消息[0] ? 错误.消息 : "unknown");
            return 1;
        }
    }

    int 状态 = AG_ERR_IO;
    char *文本 = 调用远端工具("time_now", "{}", &状态, &错误);
    if (!文本 || 状态 != AG_OK) {
        fprintf(stderr, "call remote time: %d %s\n", 状态,
                错误.消息[0] ? 错误.消息 : "no output");
        return 1;
    }
    CHECK(strstr(文本, "unix:") != NULL);
    free(文本);

    CHECK(测试写文件("./agent-test-process-fs.txt", "remote fs works\n"));
    状态 = AG_ERR_IO;
    文本 = 调用远端工具("fs_read",
                    "{\"path\":\"agent-test-process-fs.txt\"}", &状态,
                    &错误);
    if (!文本 || 状态 != AG_OK) {
        fprintf(stderr, "call remote fs: %d %s\n", 状态,
                错误.消息[0] ? 错误.消息 : "no output");
        return 1;
    }
    CHECK(strstr(文本, "remote fs works") != NULL);
    free(文本);
    remove("./agent-test-process-fs.txt");

    /* 超过 2 MiB 的工具结果必须快速返回 AG_ERR_LIMIT；旧实现会把大结果
     * 的回复静默丢掉，调用方一直等到 20 秒测试超时。 */
    {
        const char 大路径[] = "./agent-test-large.txt";
        FILE *大文件 = fopen(大路径, "wb");
        CHECK(大文件 != NULL);
        if (大文件) {
            char 块[8192];
            memset(块, 'y', sizeof(块));
            size_t 剩余 = 3u * 1024u * 1024u;
            while (剩余 > 0) {
                size_t 写入 = 剩余 < sizeof(块) ? 剩余 : sizeof(块);
                CHECK(fwrite(块, 1, 写入, 大文件) == 写入);
                剩余 -= 写入;
            }
            fclose(大文件);
        }
        ag_buf 响应;
        初始化缓冲(&响应);
        清空错误(&错误);
        const char 大请求[] =
            "{\"name\":\"fs_read\",\"args\":{\"path\":\"agent-test-large.txt\","
            "\"max_bytes\":4194304}}";
        int 大状态 = 进程插件_调用方法(
            "agent.core", "agent.domain", "call_tool",
            大请求, strlen(大请求), &响应, 20000, &错误);
        CHECK(大状态 == AG_OK);
        yyjson_doc *文档 = 响应.数据
                               ? yyjson_read(响应.数据, 响应.长度, 0) : NULL;
        CHECK(文档 != NULL);
        if (文档) {
            int 工具状态 = (int)yyjson_get_sint(
                yyjson_obj_get(yyjson_doc_get_root(文档), "status"));
            if (工具状态 != AG_ERR_LIMIT) {
                fprintf(stderr, "large tool status=%d error=%d %s\n",
                        工具状态, 错误.代码,
                        错误.消息[0] ? 错误.消息 : "-");
            }
            CHECK(工具状态 == AG_ERR_LIMIT);
            yyjson_doc_free(文档);
        }
        释放缓冲(&响应);
        remove(大路径);
    }

    /* 停用/启用必须回收远端工具并重新注册（进程热插拔）。 */
    int 停用码 = 停用插件("tools.time", &错误);
    if (停用码 != AG_OK) {
        fprintf(stderr, "disable tools.time: %d %s\n", 停用码,
                错误.消息[0] ? 错误.消息 : "no message");
    }
    CHECK(停用码 == AG_OK);
    int 启用码 = 启用插件("tools.time", "{}", &错误);
    if (启用码 != AG_OK) {
        fprintf(stderr, "reenable tools.time: %d %s\n", 启用码,
                错误.消息[0] ? 错误.消息 : "no message");
    }
    CHECK(启用码 == AG_OK);
    状态 = AG_ERR_IO;
    文本 = 调用远端工具("time_now", "{}", &状态, &错误);
    if (状态 != AG_OK) {
        fprintf(stderr, "time after reenable: %d %s\n", 状态,
                错误.消息[0] ? 错误.消息 : "no output");
    }
    CHECK(状态 == AG_OK);
    CHECK(文本 != NULL && strstr(文本, "unix:") != NULL);
    free(文本);

    /* diff 事件必须写进会话日志，并由历史 JSON 返回。 */
    {
        const char *运行时配置 =
            "{\"provider\":\"openai\",\"agent_loop\":\"react\","
            "\"session\":\"jsonl\",\"api_key\":\"test-key\","
            "\"base_url\":\"https://example.invalid/v1\","
            "\"model\":\"test-model\"}";
        状态 = AG_ERR_IO;
        char *配置响应 = 调用远端接口("agent.config", "set", 运行时配置,
                                      &状态, &错误);
        if (配置响应 == NULL || 状态 != AG_OK) {
            fprintf(stderr, "agent.config set: %d %s / %s\n", 状态,
                    错误.消息[0] ? 错误.消息 : "no error",
                    配置响应 ? 配置响应 : "(null)");
        }
        CHECK(状态 == AG_OK);
        free(配置响应);
        mkdir(".agent", 0700);
        mkdir(".agent/sessions", 0700);
        const char *ensure =
            "{\"workspace\":\".\",\"session\":\"diff-test.jsonl\"}";
        状态 = AG_ERR_IO;
        char *响应 = 调用远端接口("session-runtime", "ensure", ensure,
                                  &状态, &错误);
        if (响应 == NULL || 状态 != AG_OK) {
            fprintf(stderr, "session ensure: %d %s / %s\n", 状态,
                    错误.消息[0] ? 错误.消息 : "no response",
                    响应 ? 响应 : "(null)");
        }
        CHECK(状态 == AG_OK);
        free(响应);

        yyjson_mut_doc *内部 = yyjson_mut_doc_new(NULL);
        CHECK(内部 != NULL);
        yyjson_mut_val *内部根 = yyjson_mut_obj(内部);
        yyjson_mut_doc_set_root(内部, 内部根);
        yyjson_mut_obj_add_str(内部, 内部根, "role", "diff");
        yyjson_mut_obj_add_str(内部, 内部根, "path", "a.txt");
        yyjson_mut_obj_add_str(内部, 内部根, "diff", "-a\n+b\n");
        yyjson_mut_obj_add_bool(内部, 内部根, "created", false);
        yyjson_mut_obj_add_bool(内部, 内部根, "deleted", false);
        char *内部文本 = yyjson_mut_write(内部, YYJSON_WRITE_NOFLAG, NULL);
        yyjson_mut_doc_free(内部);
        CHECK(内部文本 != NULL);
        yyjson_mut_doc *外部 = yyjson_mut_doc_new(NULL);
        CHECK(外部 != NULL);
        yyjson_mut_val *外部根 = yyjson_mut_obj(外部);
        yyjson_mut_doc_set_root(外部, 外部根);
        yyjson_mut_obj_add_str(外部, 外部根, "workspace", ".");
        yyjson_mut_obj_add_str(外部, 外部根, "session", "diff-test.jsonl");
        yyjson_mut_obj_add_strcpy(外部, 外部根, "json", 内部文本);
        free(内部文本);
        char *事件 = yyjson_mut_write(外部, YYJSON_WRITE_NOFLAG, NULL);
        yyjson_mut_doc_free(外部);
        CHECK(事件 != NULL);
        状态 = AG_ERR_IO;
        响应 = 调用远端接口("session-runtime", "append_ui_event", 事件,
                            &状态, &错误);
        if (响应 == NULL || 状态 != AG_OK) {
            fprintf(stderr, "append_ui_event: %d %s\n", 状态,
                    错误.消息[0] ? 错误.消息 : "no response");
        }
        CHECK(状态 == AG_OK);
        free(响应);
        free(事件);

        const char *历史 =
            "{\"workspace\":\".\",\"session\":\"diff-test.jsonl\"}";
        状态 = AG_ERR_IO;
        响应 = 调用远端接口("agent.domain", "session.history", 历史,
                            &状态, &错误);
        CHECK(响应 != NULL && 状态 == AG_OK);
        CHECK(strstr(响应, "role") != NULL && strstr(响应, "diff") != NULL);
        char *完整历史 = 响应字段(响应, "json");
        CHECK(完整历史 != NULL);

        /* 分块历史必须能按字节拼回完整 JSON；这是绕过 2 MiB IPC 上限
         * 给前端用的路径。 */
        ag_buf 拼接;
        初始化缓冲(&拼接);
        size_t 偏移 = 0;
        bool 完成 = false;
        for (int 页 = 0; 页 < 10000; 页++) {
            char 请求[256];
            snprintf(请求, sizeof(请求),
                     "{\"workspace\":\".\",\"session\":\"diff-test.jsonl\","
                     "\"offset\":%zu,\"limit\":8}", 偏移);
            状态 = AG_ERR_IO;
            char *块响应 = 调用远端接口(
                "agent.domain", "session.history_chunk", 请求, &状态, &错误);
            CHECK(块响应 != NULL && 状态 == AG_OK);
            if (!块响应 || 状态 != AG_OK) {
                free(块响应);
                break;
            }
            yyjson_doc *块文档 = yyjson_read(块响应, strlen(块响应), 0);
            free(块响应);
            CHECK(块文档 != NULL);
            if (!块文档) {
                break;
            }
            yyjson_val *块根 = yyjson_doc_get_root(块文档);
            yyjson_val *块值 = yyjson_obj_get(块根, "chunk");
            if (yyjson_is_str(块值)) {
                缓冲追加字符串(&拼接, yyjson_get_str(块值));
            }
            完成 = yyjson_get_bool(yyjson_obj_get(块根, "done"));
            yyjson_val *下一次值 = yyjson_obj_get(块根, "next");
            int64_t 下一次 = yyjson_is_uint(下一次值)
                                 ? (int64_t)yyjson_get_uint(下一次值)
                                 : yyjson_get_sint(下一次值);
            yyjson_doc_free(块文档);
            if (完成) {
                break;
            }
            CHECK(下一次 > (int64_t)偏移);
            if (下一次 <= (int64_t)偏移) {
                break;
            }
            偏移 = (size_t)下一次;
        }
        CHECK(完成);
        CHECK(完整历史 != NULL);
        size_t 完整长度 = 完整历史 ? strlen(完整历史) : 0;
        CHECK(拼接.长度 == 完整长度);
        CHECK(拼接.长度 == 0 ||
              memcmp(拼接.数据, 完整历史, 拼接.长度) == 0);
        释放缓冲(&拼接);
        free(完整历史);
        free(响应);
    }

    /* 检查点接口必须能在没有 turn-start 的进程测试里初始化并列举。 */
    {
        状态 = AG_ERR_IO;
        char *检查响应 = 调用远端接口(
            "checkpoints", "list",
            "{\"workspace\":\".\",\"kind\":\"checkpoints\"}",
            &状态, &错误);
        CHECK(状态 == AG_OK);
        CHECK(检查响应 != NULL && strstr(检查响应, "items") != NULL);
        free(检查响应);
    }

    CHECK(测试会话管理(&错误) == 0);

    /* 崩溃的 runner 不影响 host、agent.core 或另一个进程插件。 */
    状态 = AG_OK;
    文本 = 调用远端工具("crash_now", "{}", &状态, &错误);
    CHECK(文本 == NULL || 状态 != AG_OK);
    free(文本);

    状态 = AG_ERR_IO;
    文本 = 调用远端工具("time_now", "{}", &状态, &错误);
    CHECK(状态 == AG_OK);
    CHECK(文本 != NULL && strstr(文本, "unix:") != NULL);
    free(文本);

    释放配置(&配置);
    return 0;
}

/* 无论 CHECK 在哪一步失败，都必须关闭 runner；否则测试失败会泄漏
 * plugin_host 子进程，连续跑几次就会耗尽进程上限。 */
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
