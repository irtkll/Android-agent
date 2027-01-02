/* agent_react 完整回合的 characterization test。
 *
 * 目标不是证明实现细节正确，而是固定当前可观察行为：
 *   - 一次回合内 文本增量 / 工具开始 / 工具结束 / 用量 的顺序和内容
 *   - 会话消息列表的角色顺序和工具结果
 *   - 不依赖进程宿主，直接驱动 agent.react + agent.domain
 *
 * 后续拆分 运行ReAct内部 时，这个测试必须保持通过。 */
#include "agent/agent.h"
#include "agent/config.h"
#include "agent/domain.h"
#include "agent/host_api.h"
#include "agent/message.h"
#include "agent/provider.h"
#include "agent/runtime.h"
#include "agent/runtime_tools.h"
#include "agent/session.h"
#include "agent/session_runtime.h"
#include "agent/tools.h"
#include "agent/usage.h"
#include "agent/error.h"

extern const ag_plugin_v2 ag_plugin_agent_react;
#include "test_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

/* ------------------------------------------------------------------ */
/* 假宿主上下文                                                        */
/* ------------------------------------------------------------------ */

typedef struct 测试上下文 {
    const char *标识;
    ag_effect_fn 清理函数[32];
    void *清理用户[32];
    int 清理数量;
} 测试上下文;

static 测试上下文 测试环境 = {.标识 = "test.agent"};

void *取上下文插件用户(ag_context 上下文)
{
    (void)上下文;
    return NULL;
}

const char *取上下文插件标识(ag_context 上下文)
{
    测试上下文 *环境 = (测试上下文 *)(uintptr_t)上下文;
    return 环境 ? 环境->标识 : "";
}

int 添加上下文接口(ag_context 上下文, const char *接口标识,
                         const void *接口, ag_error *错误)
{
    (void)上下文;
    (void)接口标识;
    (void)接口;
    (void)错误;
    return AG_OK;
}

int 添加上下文清理(ag_context 上下文, ag_effect_fn 函数,
                         void *用户, ag_error *错误)
{
    测试上下文 *环境 = (测试上下文 *)(uintptr_t)上下文;
    (void)错误;
    if (!环境 || !函数) {
        return AG_ERR_INVALID;
    }
    if (环境->清理数量 >= (int)(sizeof(环境->清理函数) /
                               sizeof(环境->清理函数[0]))) {
        return AG_ERR_LIMIT;
    }
    环境->清理函数[环境->清理数量] = 函数;
    环境->清理用户[环境->清理数量] = 用户;
    环境->清理数量++;
    return AG_OK;
}

int 添加上下文钩子(ag_context 上下文, const char *事件,
                         ag_hook_fn 钩子, void *用户, ag_error *错误)
{
    (void)上下文;
    (void)事件;
    (void)钩子;
    (void)用户;
    (void)错误;
    return AG_OK;
}

int 添加上下文观察器(ag_context 上下文, const char *标识,
                           ag_trace_observe_fn 函数, void *用户,
                           ag_error *错误)
{
    (void)上下文;
    (void)标识;
    (void)函数;
    (void)用户;
    (void)错误;
    return AG_OK;
}

int 发出事件(ag_context 调用者, const char *事件, void *载荷,
                   ag_error *错误)
{
    (void)调用者;
    (void)事件;
    (void)载荷;
    (void)错误;
    return AG_OK;
}

/* ------------------------------------------------------------------ */
/* 假配置接口                                                          */
/* ------------------------------------------------------------------ */

static ag_config 测试配置;

static const ag_config *假配置取(void *状态)
{
    (void)状态;
    return &测试配置;
}

static int 假配置设置(void *状态, const ag_config *配置, ag_error *错误)
{
    (void)状态;
    (void)配置;
    (void)错误;
    return AG_OK;
}

static int 假配置添加检查(void *状态, ag_agent_config_check_fn 检查,
                        void *用户, ag_error *错误)
{
    (void)状态;
    (void)检查;
    (void)用户;
    (void)错误;
    return AG_OK;
}

static void 假配置移除检查(void *状态, void *用户)
{
    (void)状态;
    (void)用户;
}

static const ag_agent_config_ops 假配置操作 = {
    .取 = 假配置取,
    .设置 = 假配置设置,
    .添加检查 = 假配置添加检查,
    .移除检查 = 假配置移除检查,
};

/* ------------------------------------------------------------------ */
/* 假插件接口分发                                                      */
/* ------------------------------------------------------------------ */

/* 假会话运行时：只实现 启动回合。后台续跑必须走它，不能在工具线程里就地
 * 跑一轮（否则会和排队回合抢 agent，也不产生 done 事件）。 */
typedef struct 假续跑记录 {
    int 启动次数;
    char 最后文本[64];
    char 最后会话[64];
} 假续跑记录;

static 假续跑记录 假续跑;

static int 假启动回合(void *状态, const char *工作区, const char *标识,
                      const char *文本, const ag_attachment *附件,
                      size_t 附件数量, ag_error *错误)
{
    (void)状态;
    (void)工作区;
    (void)附件;
    (void)附件数量;
    (void)错误;
    假续跑.启动次数++;
    snprintf(假续跑.最后文本, sizeof(假续跑.最后文本), "%s", 文本 ? 文本 : "");
    snprintf(假续跑.最后会话, sizeof(假续跑.最后会话), "%s", 标识 ? 标识 : "");
    return AG_OK;
}

static const ag_session_runtime_ops 假运行时操作 = {
    .启动回合 = 假启动回合,
};

static ag_session_runtime_binding 假运行时绑定 = {.操作 = &假运行时操作};

/* 假 runtime-tools 提供者：初始只暴露 join_team；调用 join_team 后下一
 * 次快照才出现 team_after。用来验证同一回合里工具列表每步都会刷新。 */
static bool 假运行时工具已加入;

static size_t 假运行时工具数量(void *状态, const char *工作区,
                            const char *会话标识)
{
    (void)状态;
    (void)工作区;
    (void)会话标识;
    return 假运行时工具已加入 ? 2 : 1;
}

static const ag_tool_spec 假加入工具规格 = {
    .名称 = "join_team",
    .描述 = "Join a team and unlock team tools",
    .参数JSON = "{\"type\":\"object\",\"properties\":{}}",
    .只读 = true,
    .需要授权 = false,
};

static const ag_tool_spec 假团队后续工具规格 = {
    .名称 = "team_after",
    .描述 = "Team tool unlocked only after joining",
    .参数JSON = "{\"type\":\"object\",\"properties\":{}}",
    .只读 = true,
    .需要授权 = false,
};

static const ag_tool_spec *假运行时工具取(void *状态, const char *工作区,
                                       const char *会话标识, size_t 索引)
{
    (void)状态;
    (void)工作区;
    (void)会话标识;
    if (!假运行时工具已加入 && 索引 == 0) {
        return &假加入工具规格;
    }
    if (假运行时工具已加入) {
        return 索引 == 0 ? &假加入工具规格
                         : (索引 == 1 ? &假团队后续工具规格 : NULL);
    }
    return NULL;
}

static bool 假运行时工具拥有(void *状态, const char *工作区,
                          const char *会话标识, const char *名称)
{
    (void)状态;
    (void)工作区;
    (void)会话标识;
    if (!名称) {
        return false;
    }
    return strcmp(名称, "join_team") == 0 ||
           (假运行时工具已加入 && strcmp(名称, "team_after") == 0);
}

static int 假运行时工具调用(void *状态, const char *工作区,
                         const char *会话标识, const char *名称,
                         const char *参数JSON, ag_tool_output *输出,
                         const ag_tool_exec *执行, ag_error *错误)
{
    (void)状态;
    (void)工作区;
    (void)会话标识;
    (void)参数JSON;
    (void)执行;
    (void)错误;
    if (名称 && strcmp(名称, "join_team") == 0) {
        假运行时工具已加入 = true;
        输出->文本 = 复制文本("joined");
    } else if (名称 && strcmp(名称, "team_after") == 0) {
        if (!假运行时工具已加入) {
            设置错误(错误, AG_ERR_INVALID, "not in team yet");
            return AG_ERR_INVALID;
        }
        输出->文本 = 复制文本("after-ok");
    } else {
        设置错误(错误, AG_ERR_INVALID, "unknown runtime tool");
        return AG_ERR_INVALID;
    }
    输出->是错误 = false;
    return AG_OK;
}

static const ag_runtime_tools_ops 假运行时工具操作 = {
    .数量 = 假运行时工具数量,
    .取 = 假运行时工具取,
    .拥有 = 假运行时工具拥有,
    .调用 = 假运行时工具调用,
};

static ag_runtime_tools_binding 假运行时工具绑定 = {
    .操作 = &假运行时工具操作,
    .状态 = NULL,
};

int 调用插件接口(ag_context 调用者, const char *需求ID,
                       const char *接口标识, ag_plugin_interface_call_fn 调用,
                       void *用户, ag_error *错误)
{
    (void)调用者;
    (void)接口标识;
    if (!调用) {
        设置错误(错误, AG_ERR_INVALID, "missing interface callback");
        return AG_ERR_INVALID;
    }
    if (strcmp(需求ID, 代理域插件标识) == 0) {
        ag_agent_domain_binding 绑定 = {.操作 = &代理域操作, .状态 = NULL};
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(需求ID, 代理配置插件标识) == 0) {
        ag_agent_config_binding 绑定 = {
            .操作 = &假配置操作,
            .状态 = NULL,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(需求ID, "session.runtime") == 0) {
        return 调用(&假运行时绑定, 用户, 错误);
    }
    if (strcmp(需求ID, "test.runtime") == 0) {
        return 调用(&假运行时工具绑定, 用户, 错误);
    }
    return AG_ERR_UNSUPPORTED;
}

/* ------------------------------------------------------------------ */
/* 假 Provider                                                         */
/* ------------------------------------------------------------------ */

typedef struct 假提供者状态 {
    int 调用次数;
    bool 写工具;
    bool 慢工具;
    bool 两个慢工具;
    bool 同步慢工具;
    bool 失败工具;
    bool 迟到结果;
    bool 真实命令;
    bool 重试一次;
    bool 已重试;
    bool 截断续写;
    bool HTTP错误;
    bool 动态工具;
    bool 自动写入;
} 假提供者状态;

/* 每个 agent 的调用次数在工厂里重新分配，跨 agent 的断言需要全局计数。 */
static int 假提供者总调用;

static int 假提供者完成(void *状态, const ag_message_list *消息列表,
                       const ag_tool_spec *工具列表, size_t 工具数量,
                       const ag_stream_sink *接收器, ag_message **助手,
                       ag_error *错误)
{
    假提供者总调用++;
    假提供者状态 *假 = (假提供者状态 *)状态;
    if (假->重试一次 && !假->已重试) {
        假->已重试 = true;
        设置错误(错误, AG_ERR_IO, "simulated transient network error");
        return AG_ERR_IO;
    }
    if (假->HTTP错误) {
        设置错误(错误, AGENT_ERR_HTTP,
                "HTTP 402: {\"error\":{\"message\":\"Insufficient Balance\"}}");
        return AGENT_ERR_HTTP;
    }
    ag_message *消息 = calloc(1, sizeof(*消息));
    if (!消息) {
        return AG_ERR_NOMEM;
    }
    初始化消息(消息);
    消息->角色 = AG_ROLE_ASSISTANT;
    int 本次 = 假->调用次数++;
    if (假->截断续写 && 本次 == 0) {
        if (!消息设置内容(消息, "Partial. ")) {
            释放消息(消息);
            free(消息);
            return AG_ERR_NOMEM;
        }
        消息->模型结束 = false;
        if (接收器 && 接收器->文本回调) {
            接收器->文本回调(接收器->用户, "Partial. ");
        }
        *助手 = 消息;
        return AG_OK;
    }
    if (假->截断续写) {
        if (本次 > 0) {
            /* 续写请求必须带上断点处的 assistant 正文；错误文本属于
             * turn_state，不是模型生成内容，不能混进消息正文。 */
            bool 有部分 = false;
            bool 混入错误 = false;
            for (size_t 索引 = 0; 索引 < 消息列表->长度; 索引++) {
                const ag_message *候选 = &消息列表->项目[索引];
                const char *正文 = 候选->内容 ? 候选->内容 : "";
                if (候选->角色 == AG_ROLE_ASSISTANT &&
                    strstr(正文, "Partial. ")) {
                    有部分 = true;
                }
                if (strstr(正文, "HTTP 402") ||
                    strstr(正文, "Insufficient Balance") ||
                    strstr(正文, "simulated")) {
                    混入错误 = true;
                }
            }
            if (!有部分 || 混入错误) {
                设置错误(错误, AGENT_ERR_PROVIDER,
                        "continuation context wrong: partial=%d error=%d",
                        有部分 ? 1 : 0, 混入错误 ? 1 : 0);
                free(消息);
                return AGENT_ERR_PROVIDER;
            }
        }
        if (!消息设置内容(消息, "Rest.")) {
            释放消息(消息);
            free(消息);
            return AG_ERR_NOMEM;
        }
        消息->模型结束 = true;
        if (接收器 && 接收器->文本回调) {
            接收器->文本回调(接收器->用户, "Rest.");
        }
        *助手 = 消息;
        return AG_OK;
    }

    if (本次 == 0) {
        if (!消息设置内容(消息, "Checking. ")) {
            释放消息(消息);
            free(消息);
            return AG_ERR_NOMEM;
        }
        bool 添加;
        if (假->写工具 || 假->自动写入) {
            添加 = 消息添加工具调用(消息, "call_1", "write_thing",
                                    "{\"text\":\"x\"}") != NULL;
        } else if (假->两个慢工具) {
            添加 = 消息添加工具调用(消息, "call_1", "slow_text",
                                    "{\"text\":\"hello\"}") != NULL &&
                   消息添加工具调用(消息, "call_2", "slow_text_b",
                                    "{}") != NULL;
        } else if (假->同步慢工具) {
            添加 = 消息添加工具调用(消息, "call_1", "sync_slow",
                                    "{}") != NULL;
        } else if (假->失败工具) {
            添加 = 消息添加工具调用(消息, "call_1", "fail_empty",
                                    "{}") != NULL;
        } else if (假->慢工具) {
            添加 = 消息添加工具调用(消息, "call_1", "slow_text",
                                    "{\"text\":\"hello\"}") != NULL;
        } else if (假->迟到结果) {
            添加 = 消息添加工具调用(消息, "call_1", "slow_text",
                                    "{\"text\":\"hello\"}") != NULL;
        } else if (假->真实命令) {
            添加 = 消息添加工具调用(消息, "call_1", "run_cmd",
                                    "{\"cmd\":\"probe\"}") != NULL;
        } else if (假->动态工具) {
            添加 = 消息添加工具调用(消息, "call_1", "join_team",
                                    "{}") != NULL;
        } else {
            添加 = 消息添加工具调用(消息, "call_1", "echo_text",
                                    "{\"text\":\"hello\"}") != NULL;
        }
        if (!添加) {
            释放消息(消息);
            free(消息);
            return AG_ERR_NOMEM;
        }
        if (接收器 && 接收器->文本回调) {
            接收器->文本回调(接收器->用户, "Checking. ");
        }
    } else {
        const ag_message *最后 = NULL;
        for (size_t 索引 = 消息列表 ? 消息列表->长度 : 0; 索引 > 0; 索引--) {
            const ag_message *候选 = &消息列表->项目[索引 - 1];
            if (候选->角色 == AG_ROLE_TOOL) {
                最后 = 候选;
                break;
            }
        }
        const char *回复文本 = "Done.";
        if (假->迟到结果) {
            /* 慢工具在 2 秒同步窗口之后完成；这次模型请求故意拖到它完成
             * 之后才返回，让回合收尾时后台结果已经在完成队列里。 */
            usleep(3000 * 1000);
        } else if (假->失败工具) {
            if (!最后 || !最后->内容 ||
                strcmp(最后->内容, "boom") != 0 || !最后->工具错误) {
                设置错误(错误, AGENT_ERR_PROVIDER,
                        "empty/incorrect failed tool result: %s",
                        最后 && 最后->内容 ? 最后->内容 : "(none)");
                释放消息(消息);
                free(消息);
                return AGENT_ERR_PROVIDER;
            }
        } else if (假->同步慢工具) {
            if (!最后 || !最后->内容 || strcmp(最后->内容, "sync") != 0) {
                设置错误(错误, AGENT_ERR_PROVIDER,
                        "sync tool result missing: %s",
                        最后 && 最后->内容 ? 最后->内容 : "(none)");
                释放消息(消息);
                free(消息);
                return AGENT_ERR_PROVIDER;
            }
        } else if (假->两个慢工具) {
            /* 两个工具分别在不同时间完成；每次续跑只看到已完成的结果。
             * 两个结果都进入上下文后才回答 Done.。 */
            bool 有慢 = false;
            bool 有慢B = false;
            for (size_t 索引 = 0; 索引 < (消息列表 ? 消息列表->长度 : 0);
                 索引++) {
                const ag_message *候选 = &消息列表->项目[索引];
                if (候选->角色 != AG_ROLE_USER || !候选->内容) {
                    continue;
                }
                if (strstr(候选->内容, "result:\nslow-b")) {
                    有慢B = true;
                } else if (strstr(候选->内容, "result:\nslow")) {
                    有慢 = true;
                }
            }
            if (有慢 && 有慢B) {
                回复文本 = "Done.";
            } else {
                回复文本 = "Waiting.";
            }
        } else if (假->自动写入) {
            /* 自主模式里普通写文件不弹授权，直接返回工具结果。 */
            if (!最后 || !最后->内容 ||
                strcmp(最后->内容, "wrote") != 0) {
                设置错误(错误, AGENT_ERR_PROVIDER,
                        "unexpected auto write result: %s",
                        最后 && 最后->内容 ? 最后->内容 : "(none)");
                释放消息(消息);
                free(消息);
                return AGENT_ERR_PROVIDER;
            }
        } else if (假->写工具) {
            /* 授权被拒绝是同步的：tool 消息里直接是 denial 文本。 */
            if (!最后 || !最后->内容 ||
                !strstr(最后->内容, "Permission denied by the user.") ||
                !strstr(最后->内容, "denied by test")) {
                设置错误(错误, AGENT_ERR_PROVIDER,
                        "unexpected denial text: %s",
                        最后 && 最后->内容 ? 最后->内容 : "(none)");
                释放消息(消息);
                free(消息);
                return AGENT_ERR_PROVIDER;
            }
        } else if (假->慢工具) {
            /* 慢工具超过 2 秒同步窗口：第一次复查看到的是"仍在后台运行"
             * 占位，回答 Waiting.；之后真实结果以 user 消息进入会话，再看到
             * slow 才回答 Done.。 */
            bool 有真实结果 = false;
            for (size_t 索引 = 0; 索引 < (消息列表 ? 消息列表->长度 : 0);
                 索引++) {
                const ag_message *候选 = &消息列表->项目[索引];
                if (候选->角色 == AG_ROLE_USER && 候选->内容 &&
                    strstr(候选->内容, "slow")) {
                    有真实结果 = true;
                    break;
                }
            }
            if (有真实结果) {
                回复文本 = "Done.";
            } else if (最后 && 最后->内容 &&
                       strstr(最后->内容, "still running in the background")) {
                /* 让这次请求跨过后台工具的完成时刻（2.5s）：结果在回合
                 * 运行中到达，必须由回合收尾统一触发续跑，不能漏掉。 */
                struct timespec 延迟 = {
                    .tv_sec = 1, .tv_nsec = 200 * 1000 * 1000L};
                nanosleep(&延迟, NULL);
                回复文本 = "Waiting.";
            } else {
                设置错误(错误, AGENT_ERR_PROVIDER,
                        "unexpected slow tool state: %s",
                        最后 && 最后->内容 ? 最后->内容 : "(none)");
                释放消息(消息);
                free(消息);
                return AGENT_ERR_PROVIDER;
            }
        } else if (假->真实命令) {
            /* 真实命令探针：不校验工具消息，只让它跑完。 */
        } else if (假->动态工具) {
            /* 动态运行时工具：第一步 join_team 后，工具列表必须在同一回合
             * 的下一步请求前刷新，出现 team_after 并允许调用。 */
            if (本次 == 1) {
                if (!最后 || !最后->内容 ||
                    strcmp(最后->内容, "joined") != 0) {
                    设置错误(错误, AGENT_ERR_PROVIDER,
                            "join_team result missing: %s",
                            最后 && 最后->内容 ? 最后->内容 : "(none)");
                    释放消息(消息);
                    free(消息);
                    return AGENT_ERR_PROVIDER;
                }
                bool 有新工具 = false;
                for (size_t 索引 = 0; 索引 < 工具数量; 索引++) {
                    if (工具列表[索引].名称 &&
                        strcmp(工具列表[索引].名称, "team_after") == 0) {
                        有新工具 = true;
                        break;
                    }
                }
                if (!有新工具) {
                    设置错误(错误, AGENT_ERR_PROVIDER,
                            "runtime tool list was not refreshed after join");
                    释放消息(消息);
                    free(消息);
                    return AGENT_ERR_PROVIDER;
                }
                if (!消息添加工具调用(消息, "call_2", "team_after", "{}")) {
                    释放消息(消息);
                    free(消息);
                    return AG_ERR_NOMEM;
                }
                回复文本 = "";
            } else if (本次 == 2) {
                if (!最后 || !最后->内容 ||
                    strcmp(最后->内容, "after-ok") != 0) {
                    设置错误(错误, AGENT_ERR_PROVIDER,
                            "team_after result missing: %s",
                            最后 && 最后->内容 ? 最后->内容 : "(none)");
                    释放消息(消息);
                    free(消息);
                    return AGENT_ERR_PROVIDER;
                }
                回复文本 = "Done.";
            } else {
                设置错误(错误, AGENT_ERR_PROVIDER,
                        "unexpected dynamic tool step %d", 本次);
                释放消息(消息);
                free(消息);
                return AGENT_ERR_PROVIDER;
            }
        } else {
            /* 这个假工具在 2 秒同步窗口内完成，因此 tool 消息就是真实结果；
             * 只有超过窗口的工具才会变成"后台运行中"占位。 */
            if (!最后 || !最后->内容 || strcmp(最后->内容, "hello") != 0) {
                设置错误(错误, AGENT_ERR_PROVIDER,
                        "unexpected tool result: %s",
                        最后 && 最后->内容 ? 最后->内容 : "(none)");
                释放消息(消息);
                free(消息);
                return AGENT_ERR_PROVIDER;
            }
        }
        if (!消息设置内容(消息, 回复文本)) {
            释放消息(消息);
            free(消息);
            return AG_ERR_NOMEM;
        }
        if (接收器 && 接收器->文本回调) {
            接收器->文本回调(接收器->用户, 回复文本);
        }
    }

    if (接收器 && 接收器->用量回调) {
        ag_usage 用量;
        memset(&用量, 0, sizeof(用量));
        用量.输入令牌 = 64;
        用量.输出令牌 = 8;
        用量.输入精确 = true;
        用量.输出精确 = true;
        用量.缓存读取令牌 = 16;
        用量.缓存写入令牌 = 4;
        用量.缓存命中率 = 25.0;
        用量.缓存命中率有效 = true;
        用量.生成毫秒 = 50;
        用量.有效 = true;
        接收器->用量回调(接收器->用户, &用量);
    }
    消息->模型结束 = true;
    *助手 = 消息;
    return AG_OK;
}

static void 假提供者销毁(void *状态)
{
    free(状态);
}

static ag_provider *假提供者工厂(const ag_config *配置, ag_error *错误)
{
    假提供者状态 *状态 = calloc(1, sizeof(*状态));
    ag_provider *提供者 = calloc(1, sizeof(*提供者));
    if (!状态 || !提供者) {
        free(状态);
        free(提供者);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    if (配置 && 配置->模型) {
        状态->写工具 = strcmp(配置->模型, "write") == 0;
        状态->慢工具 = strcmp(配置->模型, "slow") == 0;
        状态->两个慢工具 = strcmp(配置->模型, "twoslow") == 0;
        状态->同步慢工具 = strcmp(配置->模型, "syncslow") == 0;
        状态->失败工具 = strcmp(配置->模型, "fail") == 0;
        状态->迟到结果 = strcmp(配置->模型, "lateslow") == 0;
        状态->真实命令 = strcmp(配置->模型, "realcmd") == 0;
        状态->重试一次 = strcmp(配置->模型, "retry") == 0;
        状态->截断续写 = strcmp(配置->模型, "truncate") == 0;
        状态->HTTP错误 = strcmp(配置->模型, "http402") == 0;
        状态->动态工具 = strcmp(配置->模型, "dyntool") == 0;
        状态->自动写入 = strcmp(配置->模型, "writeauto") == 0;
    }
    提供者->ABI版本 = AG_PROVIDER_ABI_VERSION;
    提供者->状态 = 状态;
    提供者->完成 = 假提供者完成;
    提供者->销毁 = 假提供者销毁;
    return 提供者;
}

/* ------------------------------------------------------------------ */
/* 假 Session                                                          */
/* ------------------------------------------------------------------ */

typedef struct 假会话状态 {
    ag_message_list 消息;
} 假会话状态;

static ag_message_list *假会话消息(void *状态)
{
    return &((假会话状态 *)状态)->消息;
}

static void 假会话重置(void *状态)
{
    重置消息列表(&((假会话状态 *)状态)->消息);
}

static void 假会话同步(void *状态)
{
    (void)状态;
}

static int 假会话压缩(void *状态, ag_error *错误)
{
    (void)状态;
    (void)错误;
    return AG_OK;
}

static int 假会话分叉(void *状态, const char *名称, char *输出,
                     size_t 容量, ag_error *错误)
{
    (void)状态;
    (void)名称;
    (void)输出;
    (void)容量;
    (void)错误;
    return AG_ERR_UNSUPPORTED;
}

static void 假会话销毁(void *状态)
{
    假会话状态 *会话 = (假会话状态 *)状态;
    if (!会话) {
        return;
    }
    释放消息列表(&会话->消息);
    free(会话);
}

static void 假会话设置配置(void *状态, const ag_config *配置)
{
    (void)状态;
    (void)配置;
}

static const ag_session_ops 假会话操作 = {
    .消息列表 = 假会话消息,
    .重置 = 假会话重置,
    .同步 = 假会话同步,
    .压缩 = 假会话压缩,
    .分叉 = 假会话分叉,
    .销毁 = 假会话销毁,
    .设置配置 = 假会话设置配置,
};

static ag_session *假会话工厂(const ag_config *配置, ag_error *错误)
{
    (void)配置;
    假会话状态 *状态 = calloc(1, sizeof(*状态));
    ag_session *会话 = calloc(1, sizeof(*会话));
    if (!状态 || !会话) {
        free(状态);
        free(会话);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    初始化消息列表(&状态->消息);
    会话->操作 = &假会话操作;
    会话->状态 = 状态;
    return 会话;
}

/* ------------------------------------------------------------------ */
/* 假工具                                                              */
/* ------------------------------------------------------------------ */

static const ag_tool_spec 回显工具 = {
    .名称 = "echo_text",
    .描述 = "Echo text",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":"
        "{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"],"
        "\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
};

static int 回显执行(void *用户, const char *参数JSON, ag_tool_output *输出,
                  const ag_tool_exec *执行, ag_error *错误)
{
    (void)用户;
    (void)执行;
    yyjson_doc *文档 = yyjson_read(参数JSON ? 参数JSON : "{}",
                                   strlen(参数JSON ? 参数JSON : "{}"), 0);
    if (!文档) {
        设置错误(错误, AG_ERR_INVALID, "invalid args");
        return AG_ERR_INVALID;
    }
    yyjson_val *文本 = yyjson_obj_get(yyjson_doc_get_root(文档), "text");
    if (!yyjson_is_str(文本)) {
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_INVALID, "missing text");
        return AG_ERR_INVALID;
    }
    size_t 长度 = yyjson_get_len(文本);
    char *副本 = malloc(长度 + 1);
    if (!副本) {
        yyjson_doc_free(文档);
        return AG_ERR_NOMEM;
    }
    memcpy(副本, yyjson_get_str(文本), 长度);
    副本[长度] = '\0';
    yyjson_doc_free(文档);
    输出->文本 = 副本;
    输出->是错误 = false;
    return AG_OK;
}

static const ag_tool_spec 写入工具 = {
    .名称 = "write_thing",
    .描述 = "Write something (requires approval)",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":"
        "{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"],"
        "\"additionalProperties\":false}",
    .只读 = false,
    .需要授权 = true,
};

static int 写入执行(void *用户, const char *参数JSON, ag_tool_output *输出,
                  const ag_tool_exec *执行, ag_error *错误)
{
    (void)用户;
    (void)参数JSON;
    (void)执行;
    (void)错误;
    输出->文本 = 复制文本("wrote");
    输出->是错误 = false;
    return 输出->文本 ? AG_OK : AG_ERR_NOMEM;
}

/* 慢工具：睡眠超过 2 秒同步窗口，用来验证真正转后台 + 结果异步送达。 */
static const ag_tool_spec 慢工具 = {
    .名称 = "slow_text",
    .描述 = "Slow tool that finishes after the sync window",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":"
        "{\"text\":{\"type\":\"string\"}},\"required\":[\"text\"],"
        "\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
};

/* 真实命令工具：popen 跑一条命令，边读边通过 ReAct追加工具输出 上报，
 * 模拟 shell 插件的 trace 增量（测试进程里没有跨进程 trace 转发）。 */
extern void ReAct追加工具输出(const char *调用标识, const char *数据,
                               size_t 长度);
extern char *ReAct列出工具输出(const char *工作区, const char *会话标识,
                               ag_error *错误);
extern int 工具输出查询(void *用户, const char *参数JSON, ag_tool_output *输出,
                      const ag_tool_exec *执行, ag_error *错误);

static const ag_tool_spec 真实命令工具 = {
    .名称 = "run_cmd",
    .描述 = "Run a real shell command",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":"
        "{\"cmd\":{\"type\":\"string\"}},\"required\":[\"cmd\"],"
        "\"additionalProperties\":false}",
    .只读 = true,
};

static int 真实命令执行(void *用户, const char *参数JSON, ag_tool_output *输出,
                      const ag_tool_exec *执行, ag_error *错误)
{
    (void)用户;
    (void)参数JSON;
    (void)错误;
    FILE *管道 = popen("sh -c 'printf \"line1\\n\"; sleep 3; "
                       "printf \"line2\\n\"'", "r");
    if (!管道) {
        return AG_ERR_IO;
    }
    ag_buf 全部;
    初始化缓冲(&全部);
    char 块[256];
    while (fgets(块, sizeof(块), 管道)) {
        size_t 数量 = strlen(块);
        if (执行 && 执行->工具调用标识) {
            ReAct追加工具输出(执行->工具调用标识, 块, 数量);
        }
        缓冲追加(&全部, 块, 数量);
    }
    pclose(管道);
    输出->文本 = 取出缓冲(&全部);
    输出->是错误 = false;
    return 输出->文本 ? AG_OK : AG_ERR_NOMEM;
}

static int 慢执行(void *用户, const char *参数JSON, ag_tool_output *输出,
                const ag_tool_exec *执行, ag_error *错误)
{
    (void)用户;
    (void)参数JSON;
    (void)执行;
    (void)错误;
    /* 2.5 秒，超过 2 秒同步窗口。 */
    struct timespec 睡眠 = {.tv_sec = 2, .tv_nsec = 500 * 1000 * 1000L};
    nanosleep(&睡眠, NULL);
    输出->文本 = 复制文本("slow");
    输出->是错误 = false;
    return 输出->文本 ? AG_OK : AG_ERR_NOMEM;
}

/* 第二个慢工具：比第一个更晚完成，用来验证一个后台结果触发续跑后，
 * 同批仍在运行的工具结果不会因为回合代变化被丢弃。 */
static const ag_tool_spec 慢工具B = {
    .名称 = "slow_text_b",
    .描述 = "Second slow tool that finishes later",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
};

static int 慢执行B(void *用户, const char *参数JSON, ag_tool_output *输出,
                 const ag_tool_exec *执行, ag_error *错误)
{
    (void)用户;
    (void)参数JSON;
    (void)执行;
    (void)错误;
    struct timespec 睡眠 = {.tv_sec = 3, .tv_nsec = 300 * 1000 * 1000L};
    nanosleep(&睡眠, NULL);
    输出->文本 = 复制文本("slow-b");
    输出->是错误 = false;
    return 输出->文本 ? AG_OK : AG_ERR_NOMEM;
}

/* 始终同步工具超过 2 秒也必须留在当前回合，不能写后台占位或触发续跑。 */
static const ag_tool_spec 同步慢工具 = {
    .名称 = "sync_slow",
    .描述 = "Slow tool that must stay in the current turn",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
    .始终同步 = true,
};

static int 同步慢执行(void *用户, const char *参数JSON, ag_tool_output *输出,
                    const ag_tool_exec *执行, ag_error *错误)
{
    (void)用户;
    (void)参数JSON;
    (void)执行;
    (void)错误;
    struct timespec 睡眠 = {.tv_sec = 2, .tv_nsec = 500 * 1000 * 1000L};
    nanosleep(&睡眠, NULL);
    输出->文本 = 复制文本("sync");
    输出->是错误 = false;
    return 输出->文本 ? AG_OK : AG_ERR_NOMEM;
}

/* 失败且不写输出文本：错误消息必须被当作 tool 结果，不能留空白。 */
static const ag_tool_spec 失败工具 = {
    .名称 = "fail_empty",
    .描述 = "Fail without writing an output body",
    .参数JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
    .只读 = true,
    .需要授权 = false,
    .始终同步 = true,
};

static int 失败执行(void *用户, const char *参数JSON, ag_tool_output *输出,
                  const ag_tool_exec *执行, ag_error *错误)
{
    (void)用户;
    (void)参数JSON;
    (void)输出;
    (void)执行;
    设置错误(错误, AG_ERR_IO, "boom");
    return AG_ERR_IO;
}

/* ------------------------------------------------------------------ */
/* 事件记录                                                            */
/* ------------------------------------------------------------------ */

typedef struct 记录事件 {
    ag_buf 文本;
    int 工具开始数;
    int 工具结束数;
    int 错误数;
    int 用量数;
    int 步骤结束数;
    int 重试数;
    int 授权数;
    char 最后工具标识[64];
    char 最后工具结果[256];
    char 最后错误文本[512];
    bool 最后工具错误;
    ag_usage 最后用量;
} 记录事件;

static void 事件回调(void *用户, const ag_event *事件)
{
    记录事件 *记录 = (记录事件 *)用户;
    if (!记录 || !事件) {
        return;
    }
    switch (事件->类型) {
    case AG_EV_TEXT_DELTA:
        缓冲追加字符串(&记录->文本, 事件->文本 ? 事件->文本 : "");
        break;
    case AG_EV_TOOL_START:
        记录->工具开始数++;
        break;
    case AG_EV_TOOL_END:
        记录->工具结束数++;
        记录->最后工具错误 = 事件->是错误;
        snprintf(记录->最后工具标识, sizeof(记录->最后工具标识), "%s",
                 事件->工具调用标识 ? 事件->工具调用标识 : "");
        snprintf(记录->最后工具结果, sizeof(记录->最后工具结果), "%s",
                 事件->工具结果 ? 事件->工具结果 : "");
        break;
    case AG_EV_ERROR:
        记录->错误数++;
        snprintf(记录->最后错误文本, sizeof(记录->最后错误文本), "%s",
                 事件->文本 ? 事件->文本 : "");
        break;
    case AG_EV_USAGE:
        记录->用量数++;
        记录->最后用量 = 事件->用量;
        break;
    case AG_EV_STEP_END:
        记录->步骤结束数++;
        break;
    case AG_EV_RETRY:
        记录->重试数++;
        break;
    default:
        break;
    }
}

static char *假上下文提示(void *用户, const char *工作区,
                         const char *会话标识, ag_error *错误)
{
    (void)用户;
    (void)错误;
    if (!工作区 || !会话标识) {
        return NULL;
    }
    char 文本[256];
    snprintf(文本, sizeof(文本), "\n[TEST CONTEXT] workspace=%s session=%s\n",
             工作区, 会话标识);
    return 复制文本(文本);
}

static bool 权限回调(void *用户, const ag_tool_spec *工具,
                    const char *参数JSON, char *用户消息, size_t 消息容量)
{
    (void)工具;
    (void)参数JSON;
    记录事件 *记录 = (记录事件 *)用户;
    记录->授权数++;
    if (用户消息 && 消息容量) {
        复制字符串(用户消息, "denied by test", 消息容量);
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* 测试主体                                                            */
/* ------------------------------------------------------------------ */

static int 测试准备(void)
{
    ag_error 错误;
    清空错误(&错误);

    CHECK(注册代理域((ag_context)(uintptr_t)&测试环境, &错误) == AG_OK);
    CHECK(ag_plugin_agent_react.应用((ag_context)(uintptr_t)&测试环境,
                                     "{}", &错误) == AG_OK);
    CHECK(代理域操作.添加提供者(NULL, (ag_context)(uintptr_t)&测试环境,
                                 "mock", 假提供者工厂, &错误) == AG_OK);
    CHECK(代理域操作.添加会话工厂(NULL, (ag_context)(uintptr_t)&测试环境,
                                   "mock", 假会话工厂, &错误) == AG_OK);
    CHECK(代理域操作.添加工具(NULL, (ag_context)(uintptr_t)&测试环境,
                               &回显工具, 回显执行, NULL, &错误) == AG_OK);
    CHECK(代理域操作.添加工具(NULL, (ag_context)(uintptr_t)&测试环境,
                               &写入工具, 写入执行, NULL, &错误) == AG_OK);
    CHECK(代理域操作.添加工具(NULL, (ag_context)(uintptr_t)&测试环境,
                               &慢工具, 慢执行, NULL, &错误) == AG_OK);
    CHECK(代理域操作.添加工具(NULL, (ag_context)(uintptr_t)&测试环境,
                               &慢工具B, 慢执行B, NULL, &错误) == AG_OK);
    CHECK(代理域操作.添加工具(NULL, (ag_context)(uintptr_t)&测试环境,
                               &同步慢工具, 同步慢执行, NULL, &错误) == AG_OK);
    CHECK(代理域操作.添加工具(NULL, (ag_context)(uintptr_t)&测试环境,
                               &失败工具, 失败执行, NULL, &错误) == AG_OK);
    CHECK(代理域操作.添加工具(NULL, (ag_context)(uintptr_t)&测试环境,
                               &真实命令工具, 真实命令执行, NULL,
                               &错误) == AG_OK);
    CHECK(代理域操作.添加提示段(NULL, (ag_context)(uintptr_t)&测试环境,
                                 "test", 0, "You are a test agent.",
                                 &错误) == AG_OK);
    CHECK(代理域操作.添加动态提示段上下文(
              NULL, (ag_context)(uintptr_t)&测试环境, "test.context", 1,
              假上下文提示, NULL, NULL, &错误) == AG_OK);
    CHECK(代理域操作.添加运行时工具提供者(
              NULL, (ag_context)(uintptr_t)&测试环境, "test.runtime",
              &错误) == AG_OK);

    初始化配置(&测试配置);
    配置默认值(&测试配置);
    测试配置.提供者名称 = 复制文本("mock");
    测试配置.会话名称 = 复制文本("mock");
    测试配置.代理循环名称 = 复制文本("react");
    测试配置.接口密钥 = 复制文本("test-key");
    测试配置.工作模式 = 复制文本("workspace");
    测试配置.上下文窗口 = 100000;
    return 0;
}

static int 运行一次回合(const char *模型, bool 期待授权,
                      const char *期待工具结果, bool 期待工具错误,
                      int 期待重试数)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本(模型);
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本(期待授权 ? "confirm" : "workspace");

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);

    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        fprintf(stderr, "create agent failed: %s\n", 错误.消息);
        CHECK(代理 != NULL);
        释放缓冲(&记录.文本);
        return 1;
    }

    int 结果码 = 代理->操作->运行(代理, "go", &错误);
    if (结果码 != AG_OK) {
        fprintf(stderr, "run failed: %d %s\n", 结果码, 错误.消息);
    }
    CHECK(结果码 == AG_OK);

    /* 这个假工具在 2 秒同步窗口内完成，走同步路径：tool 消息直接是真实
     * 结果，模型一次答复结束，没有后台占位和二次推理。 */
    CHECK_STR_EQ(记录.文本.数据 ? 记录.文本.数据 : "", "Checking. Done.");
    CHECK(记录.工具开始数 == 1);
    CHECK(记录.工具结束数 == 1);
    CHECK(记录.错误数 == 0);
    CHECK(记录.授权数 == (期待授权 ? 1 : 0));
    CHECK(记录.重试数 == 期待重试数);
    CHECK(记录.用量数 == 2);
    CHECK(记录.最后用量.输入令牌 == 64);
    CHECK(记录.最后用量.输出令牌 == 8);
    CHECK_STR_EQ(记录.最后工具标识, "call_1");
    CHECK(记录.最后工具错误 == 期待工具错误);
    CHECK(strstr(记录.最后工具结果, 期待工具结果) != NULL);

    const ag_message_list *消息 = 取代理消息(代理);
    CHECK(消息 != NULL);
    CHECK(消息->长度 == 5);
    CHECK(消息->项目[0].角色 == AG_ROLE_SYSTEM);
    CHECK(消息->项目[1].角色 == AG_ROLE_USER);
    CHECK(消息->项目[2].角色 == AG_ROLE_ASSISTANT);
    CHECK(消息->项目[2].工具调用数量 == 1);
    CHECK(消息->项目[3].角色 == AG_ROLE_TOOL);
    CHECK(strstr(消息->项目[3].内容 ? 消息->项目[3].内容 : "",
                 期待工具结果) != NULL);
    CHECK(消息->项目[3].工具错误 == 期待工具错误);
    CHECK(消息->项目[4].角色 == AG_ROLE_ASSISTANT);
    CHECK_STR_EQ(消息->项目[4].内容, "Done.");
    CHECK(消息->项目[4].有用量);
    CHECK(消息->项目[4].用量.输入令牌 == 64);

    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* 自主模式：普通写工具（未标破坏性）直接执行，不弹授权；权限回调记录
 * 的授权数必须为 0。confirm 模式下同一工具仍要求确认（已有 write 用例
 * 覆盖）。 */
static int 运行自主模式写工具回合(void)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("writeauto");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("auto");

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);
    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    CHECK(代理 != NULL);
    int 结果码 = 代理->操作->运行(代理, "go", &错误);
    CHECK(结果码 == AG_OK);
    CHECK(记录.授权数 == 0);
    CHECK(记录.工具结束数 == 1);
    CHECK(strstr(记录.最后工具结果, "wrote") != NULL);
    CHECK(!记录.最后工具错误);
    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* 慢工具超过 2 秒同步窗口：tool 消息是"仍在后台运行"占位，模型先回
 * Waiting.；工具完成后真实结果以 user 消息进入会话，模型再推理一轮回 Done.。 */
static int 运行慢工具回合(void)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("slow");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("workspace");

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);

    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        fprintf(stderr, "create slow agent failed: %s\n", 错误.消息);
        释放缓冲(&记录.文本);
        return 1;
    }
    int 结果码 = 代理->操作->运行(代理, "go", &错误);
    if (结果码 != AG_OK) {
        fprintf(stderr, "slow run failed: %d %s\n", 结果码, 错误.消息);
    }
    CHECK(结果码 == AG_OK);
    /* 超过同步窗口的工具必须出现在后台任务列表里（UI 面板的数据源）。
     * 注册标识是 "会话/call_id"，这里是裸 call_id；列到这里说明后台标志
     * 命中。此时工具可能已经完成，running/completed 都算。 */
    bool 出现在后台 = false;
    for (int 等待 = 0; 等待 < 20; 等待++) {
        ag_error 列表错误;
        清空错误(&列表错误);
        char *列表JSON = ReAct列出工具输出(NULL, NULL, &列表错误);
        if (列表JSON) {
            if (strstr(列表JSON, "\"tool\":\"slow_text\"") != NULL) {
                出现在后台 = true;
            }
            free(列表JSON);
        }
        if (出现在后台) {
            break;
        }
        usleep(50 * 1000);
    }
    CHECK(出现在后台);
    /* 回合结束后后台工具才完成，由 ReAct 自己发起续写一轮。这里等它出现，
     * 最多 10 秒（工具本身 2.5 秒）。 */
    bool 续跑完成 = false;
    for (int 等待 = 0; 等待 < 100; 等待++) {
        const ag_message_list *列表 = 取代理消息(代理);
        if (列表 && 列表->长度 > 0) {
            const ag_message *最后 = &列表->项目[列表->长度 - 1];
            if (最后->角色 == AG_ROLE_ASSISTANT && 最后->内容 &&
                strcmp(最后->内容, "Done.") == 0) {
                续跑完成 = true;
                break;
            }
        }
        usleep(100 * 1000);
    }
    CHECK(续跑完成);
    CHECK_STR_EQ(记录.文本.数据 ? 记录.文本.数据 : "",
                 "Checking. Waiting.Done.");

    const ag_message_list *消息 = 取代理消息(代理);
    CHECK(消息 != NULL);
    /* system/user/assistant(工具调用)/tool(后台完成)/assistant(Waiting.)/
     * user(真实结果)/assistant(Done.) */
    CHECK(消息->长度 == 7);
    CHECK(消息->项目[3].角色 == AG_ROLE_TOOL);
    CHECK_STR_EQ(消息->项目[3].内容, "后台任务已完成。");
    CHECK(消息->项目[4].角色 == AG_ROLE_ASSISTANT);
    CHECK_STR_EQ(消息->项目[4].内容, "Waiting.");
    CHECK(消息->项目[5].角色 == AG_ROLE_USER);
    CHECK(strstr(消息->项目[5].内容 ? 消息->项目[5].内容 : "", "slow") != NULL);
    CHECK(消息->项目[6].角色 == AG_ROLE_ASSISTANT);
    CHECK_STR_EQ(消息->项目[6].内容, "Done.");

    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* 两个后台工具交错完成：第一个完成触发续跑后，第二个仍在运行；第二个的
 * 结果不能被“回合代”变化当成过期结果丢弃。 */
static int 运行两个慢工具回合(void)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("twoslow");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("workspace");

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);

    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        fprintf(stderr, "create two-slow agent failed: %s\n", 错误.消息);
        释放缓冲(&记录.文本);
        return 1;
    }
    int 结果码 = 代理->操作->运行(代理, "go", &错误);
    if (结果码 != AG_OK) {
        fprintf(stderr, "two-slow run failed: %d %s\n", 结果码, 错误.消息);
    }
    CHECK(结果码 == AG_OK);

    bool 有慢 = false;
    bool 有慢B = false;
    bool 完成 = false;
    for (int 等待 = 0; 等待 < 200; 等待++) {
        const ag_message_list *列表 = 取代理消息(代理);
        有慢 = false;
        有慢B = false;
        完成 = false;
        for (size_t 索引 = 0; 列表 && 索引 < 列表->长度; 索引++) {
            const ag_message *项 = &列表->项目[索引];
            if (项->角色 == AG_ROLE_USER && 项->内容) {
                if (strstr(项->内容, "result:\nslow-b")) {
                    有慢B = true;
                } else if (strstr(项->内容, "result:\nslow")) {
                    有慢 = true;
                }
            }
            if (项->角色 == AG_ROLE_ASSISTANT && 项->内容 &&
                strcmp(项->内容, "Done.") == 0) {
                完成 = true;
            }
        }
        if (有慢 && 有慢B && 完成) {
            break;
        }
        usleep(100 * 1000);
    }
    if (!有慢B) {
        fprintf(stderr, "second background tool result was dropped\n");
    }
    CHECK(有慢);
    CHECK(有慢B);
    CHECK(完成);
    CHECK(记录.错误数 == 0);

    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* 始终同步工具：超过 2 秒也不转后台，tool 消息直接是真实结果，回合内
 * 继续请求模型，不出现占位/续跑。 */
static int 运行同步慢工具回合(void)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("syncslow");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("workspace");

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);

    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        fprintf(stderr, "create sync-slow agent failed: %s\n", 错误.消息);
        释放缓冲(&记录.文本);
        return 1;
    }
    int 结果码 = 代理->操作->运行(代理, "go", &错误);
    if (结果码 != AG_OK) {
        fprintf(stderr, "sync-slow run failed: %d %s\n", 结果码,
                错误.消息);
    }
    CHECK(结果码 == AG_OK);
    CHECK_STR_EQ(记录.文本.数据 ? 记录.文本.数据 : "", "Checking. Done.");
    CHECK(记录.工具开始数 == 1);
    CHECK(记录.工具结束数 == 1);
    CHECK(记录.错误数 == 0);
    CHECK(strstr(记录.最后工具结果, "sync") != NULL);

    const ag_message_list *消息 = 取代理消息(代理);
    CHECK(消息 != NULL);
    CHECK(消息->长度 == 5);
    CHECK(消息->项目[3].角色 == AG_ROLE_TOOL);
    CHECK_STR_EQ(消息->项目[3].内容, "sync");
    CHECK(消息->项目[3].工具错误 == false);
    CHECK(消息->项目[4].角色 == AG_ROLE_ASSISTANT);
    CHECK_STR_EQ(消息->项目[4].内容, "Done.");

    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* 工具失败且没有输出文本时，错误消息必须进入 tool 消息，不能是空白。 */
static int 运行失败工具回合(void)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("fail");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("workspace");

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);
    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        fprintf(stderr, "create fail agent failed: %s\n", 错误.消息);
        释放缓冲(&记录.文本);
        return 1;
    }
    CHECK(代理->操作->运行(代理, "go", &错误) == AG_OK);
    CHECK(记录.错误数 == 0);
    CHECK(记录.工具结束数 == 1);
    CHECK(strstr(记录.最后工具结果, "boom") != NULL);

    const ag_message_list *消息 = 取代理消息(代理);
    CHECK(消息 != NULL);
    CHECK(消息->长度 >= 5);
    const ag_message *工具消息 = &消息->项目[3];
    CHECK(工具消息->角色 == AG_ROLE_TOOL);
    CHECK_STR_EQ(工具消息->内容, "boom");
    CHECK(工具消息->工具错误 == true);

    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* 有会话运行时时，后台续跑必须交给它起正式回合：回合线程是 done 事件、
 * 取消和排队顺序的唯一入口。在本进程就地跑一轮会和排队消息抢 agent，
 * 而且不产生 done，UI 会一直停在运行中。 */
static int 运行慢工具交给运行时续跑(void)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("slow");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("workspace");

    ag_runtime_context 运行时;
    memset(&运行时, 0, sizeof(运行时));
    复制字符串(运行时.工作区, ".", sizeof(运行时.工作区));
    复制字符串(运行时.会话标识, "rt-test.jsonl", sizeof(运行时.会话标识));
    复制字符串(运行时.会话路径, "/tmp/rt-test.jsonl",
               sizeof(运行时.会话路径));
    CHECK(设置线程运行时(&运行时, &错误) == AG_OK);
    假续跑.启动次数 = 0;
    假续跑.最后文本[0] = '\0';
    假续跑.最后会话[0] = '\0';

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);

    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        fprintf(stderr, "create runtime agent failed: %s\n", 错误.消息);
        清除线程运行时();
        释放缓冲(&记录.文本);
        CHECK(代理 != NULL);
        return 1;
    }
    CHECK(代理->操作->运行(代理, "go", &错误) == AG_OK);
    CHECK_STR_EQ(记录.文本.数据 ? 记录.文本.数据 : "", "Checking. Waiting.");

    bool 已交接 = false;
    for (int 等待 = 0; 等待 < 60; 等待++) {
        if (假续跑.启动次数 > 0) {
            已交接 = true;
            break;
        }
        usleep(100 * 1000);
    }
    if (!已交接) {
        fprintf(stderr, "background continuation was not handed to runtime\n");
    }
    CHECK(已交接);
    CHECK_STR_EQ(假续跑.最后文本, AGENT_CONTINUE_TEXT);
    CHECK_STR_EQ(假续跑.最后会话, "rt-test.jsonl");
    /* 不能就地续跑：模型没有被再次调用，文本里不会出现 Done.。 */
    CHECK(strstr(记录.文本.数据 ? 记录.文本.数据 : "", "Done.") == NULL);

    清除线程运行时();
    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* 插件事件线程转发后台输出时没有 Agent 运行时上下文（取线程运行时 为
 * NULL）。它同时是插件 SDK 的方法分发线程：一旦在这里就地跑回合，
 * agent.domain 的所有工具调用都会排队到 120 秒远程调用超时（真机上表现
 * 为设置页一直“检测中”、所有 device 工具超时）。无上下文时必须只累积
 * 输出，续跑交给有上下文的工作线程。 */
static int 无上下文不就地续跑(void)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("slow");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("workspace");

    ag_runtime_context 运行时;
    memset(&运行时, 0, sizeof(运行时));
    复制字符串(运行时.工作区, ".", sizeof(运行时.工作区));
    复制字符串(运行时.会话标识, "evt-test.jsonl",
               sizeof(运行时.会话标识));
    复制字符串(运行时.会话路径, "/tmp/evt-test.jsonl",
               sizeof(运行时.会话路径));
    CHECK(设置线程运行时(&运行时, &错误) == AG_OK);

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);

    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        fprintf(stderr, "create event-thread agent failed: %s\n", 错误.消息);
        清除线程运行时();
        释放缓冲(&记录.文本);
        CHECK(代理 != NULL);
        return 1;
    }
    int 起始续跑 = 假续跑.启动次数;
    CHECK(代理->操作->运行(代理, "go", &错误) == AG_OK);
    /* 等后台工具完成并把续跑交给运行时（工作线程有上下文）。 */
    bool 已交接 = false;
    for (int 等待 = 0; 等待 < 100; 等待++) {
        if (假续跑.启动次数 > 起始续跑) {
            已交接 = true;
            break;
        }
        usleep(100 * 1000);
    }
    CHECK(已交接);

    /* 模拟插件事件线程：清掉线程运行时上下文。 */
    清除线程运行时();
    int 模型调用 = 假提供者总调用;
    int 续跑次数 = 假续跑.启动次数;
    char 数据[5000];
    memset(数据, 'x', sizeof(数据));
    /* 越过 2 秒增量推送窗口，确保走“该推送”分支。 */
    usleep(2100 * 1000);
    ReAct追加工具输出("evt-test.jsonl/call_1", 数据, sizeof(数据));
    /* 没有运行时上下文的线程只能累积，不能发模型请求、也不能触发续跑。 */
    CHECK(假提供者总调用 == 模型调用);
    CHECK(假续跑.启动次数 == 续跑次数);

    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* 后台结果在回合收尾时才到：`结束ReAct回合` 会把它作为 user 消息追加到
 * 列表末尾。回合状态必须记在真正的 assistant 上，不能被这条迟到的 user
 * 消息顶掉——否则回合会被误判成"模型没自然结束"，并给用户消息写上
 * can_continue/error。 */
static int 运行迟到结果回合(void)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("lateslow");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("workspace");

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);

    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        fprintf(stderr, "create late agent failed: %s\n", 错误.消息);
        释放缓冲(&记录.文本);
        return 1;
    }
    int 结果码 = 代理->操作->运行(代理, "go", &错误);
    if (结果码 != AG_OK) {
        fprintf(stderr, "late run failed: %d %s\n", 结果码, 错误.消息);
    }
    CHECK(结果码 == AG_OK);
    /* 结果在本次请求期间到达，模型这次没看到；回合收尾必须自动续跑一轮，
     * 让模型看到结果并再次 Done.。 */
    CHECK_STR_EQ(记录.文本.数据 ? 记录.文本.数据 : "", "Checking. Done.Done.");

    const ag_message_list *消息 = 取代理消息(代理);
    CHECK(消息 != NULL);
    /* system/user/assistant(工具调用)/tool(占位)/assistant(Done.)/
     * user(后台真实结果，收尾时追加)/assistant(续跑后的 Done.) */
    CHECK(消息->长度 == 7);
    CHECK(消息->项目[4].角色 == AG_ROLE_ASSISTANT);
    CHECK_STR_EQ(消息->项目[4].内容, "Done.");
    CHECK(消息->项目[4].模型结束);
    CHECK(消息->项目[4].有回合状态);
    CHECK(消息->项目[4].可继续 == false);
    CHECK(消息->项目[4].回合错误 != NULL);
    CHECK_STR_EQ(消息->项目[4].回合错误 ? 消息->项目[4].回合错误 : "",
                 "");
    /* 迟到的后台结果只是下一轮的输入，不是回合载体。 */
    CHECK(消息->项目[5].角色 == AG_ROLE_USER);
    CHECK(消息->项目[5].有回合状态 == false);
    CHECK(消息->项目[6].角色 == AG_ROLE_ASSISTANT);
    CHECK_STR_EQ(消息->项目[6].内容, "Done.");

    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* 同一回合内工具列表动态刷新：第一步只暴露 join_team，调用后下一步必须
 * 重新拉取 runtime-tools 快照并出现 team_after，否则模型会收到 unknown
 * tool。同时验证带会话上下文的动态提示段按当前线程 runtime 装配。 */
static int 运行动态运行时工具回合(void)
{
    ag_error 错误;
    清空错误(&错误);
    假运行时工具已加入 = false;
    free(测试配置.模型);
    测试配置.模型 = 复制文本("dyntool");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("workspace");

    ag_runtime_context 运行时;
    memset(&运行时, 0, sizeof(运行时));
    复制字符串(运行时.工作区, "/tmp/dyn-workspace",
               sizeof(运行时.工作区));
    复制字符串(运行时.会话标识, "dyn-session.jsonl",
               sizeof(运行时.会话标识));
    CHECK(设置线程运行时(&运行时, &错误) == AG_OK);

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);
    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        fprintf(stderr, "create dyntool agent failed: %s\n", 错误.消息);
        清除线程运行时();
        释放缓冲(&记录.文本);
        CHECK(代理 != NULL);
        return 1;
    }
    int 结果码 = 代理->操作->运行(代理, "go", &错误);
    if (结果码 != AG_OK) {
        fprintf(stderr, "dyntool run failed: %d %s\n", 结果码, 错误.消息);
    }
    CHECK(结果码 == AG_OK);
    CHECK_STR_EQ(记录.文本.数据 ? 记录.文本.数据 : "", "Checking. Done.");
    CHECK(记录.错误数 == 0);
    CHECK(记录.工具结束数 == 2);

    const ag_message_list *消息 = 取代理消息(代理);
    CHECK(消息 != NULL);
    const char *系统提示 = NULL;
    for (size_t 索引 = 0; 索引 < 消息->长度; 索引++) {
        if (消息->项目[索引].角色 == AG_ROLE_SYSTEM) {
            系统提示 = 消息->项目[索引].内容;
            break;
        }
    }
    CHECK(系统提示 != NULL);
    CHECK(strstr(系统提示, "[TEST CONTEXT] workspace=/tmp/dyn-workspace "
                           "session=dyn-session.jsonl") != NULL);
    CHECK(strstr(系统提示, "- team_after:") != NULL);

    清除线程运行时();
    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* tool_output 用 call_id 精确查询：模型手里的 id 是工具事件里的裸 id，
 * 不能因为内部标识带了 "会话/" 前缀就查不到。记录随 Agent 销毁一起清掉，
 * 所以查询必须发生在销毁代理之前。 */
static int 测试工具输出按调用标识(void)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("test-model");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("workspace");

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);

    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        释放缓冲(&记录.文本);
        CHECK(代理 != NULL);
        return 1;
    }
    int 运行码 = 代理->操作->运行(代理, "go", &错误);
    CHECK(运行码 == AG_OK);

    ag_tool_output 输出;
    memset(&输出, 0, sizeof(输出));
    清空错误(&错误);
    int 码 = 工具输出查询(NULL, "{\"call_id\":\"call_1\"}", &输出, NULL,
                          &错误);
    CHECK(码 == AG_OK);
    CHECK(输出.文本 != NULL);
    const char *文本 = 输出.文本 ? 输出.文本 : "";
    if (!strstr(文本, "tool: echo_text")) {
        fprintf(stderr, "tool_output call_id filter missed: %s\n", 文本);
    }
    CHECK(strstr(文本, "tool: echo_text") != NULL);
    CHECK(strstr(文本, "status: finished") != NULL);
    CHECK(strstr(文本, "No matching tool calls") == NULL);
    释放工具输出(&输出);

    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

/* 临时探针：真实执行一条命令，然后查 tool_output 能看到哪些记录。 */
static int 探针真实调用(void)
{
    ag_error 错误;
    清空错误(&错误);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("realcmd");
    free(测试配置.工作模式);
    测试配置.工作模式 = 复制文本("workspace");

    记录事件 记录;
    memset(&记录, 0, sizeof(记录));
    初始化缓冲(&记录.文本);

    ag_agent *代理 = 代理域操作.创建代理带配置(
        NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
    if (!代理) {
        fprintf(stderr, "create probe agent failed: %s\n", 错误.消息);
        释放缓冲(&记录.文本);
        return 1;
    }
    int 结果码 = 代理->操作->运行(代理, "go", &错误);
    printf("=== 回合结果码: %d %s\n", 结果码, 错误.消息);
    for (int 等待 = 0; 等待 < 100; 等待++) {
        const ag_message_list *列表 = 取代理消息(代理);
        if (列表 && 列表->长度 > 0) {
            const ag_message *最后 = &列表->项目[列表->长度 - 1];
            if (最后->角色 == AG_ROLE_ASSISTANT && 最后->内容 &&
                strcmp(最后->内容, "Done.") == 0) {
                break;
            }
        }
        usleep(100 * 1000);
    }

    for (int 轮次 = 0; 轮次 < 2; 轮次++) {
        if (轮次 > 0) {
            sleep(4); /* 等后台命令真正跑完 */
        }
        ag_tool_output 输出 = {0};
        ag_error 调用错误;
        清空错误(&调用错误);
        int 码 = 工具输出查询(NULL, "{}", &输出, NULL, &调用错误);
        printf("=== tool_output 第%d次调用码: %d %s\n", 轮次 + 1, 码,
               调用错误.消息);
        if (输出.文本) {
            printf("=== tool_output 第%d次返回:\n%s\n", 轮次 + 1, 输出.文本);
        }
        释放工具输出(&输出);
    }

    const ag_message_list *消息 = 取代理消息(代理);
    printf("=== 消息数: %zu\n", 消息 ? 消息->长度 : 0);
    for (size_t 索引 = 0; 消息 && 索引 < 消息->长度; 索引++) {
        printf("  [%zu] role=%d %.120s\n", 索引, 消息->项目[索引].角色,
               消息->项目[索引].内容 ? 消息->项目[索引].内容 : "(null)");
    }

    释放缓冲(&记录.文本);
    销毁代理(代理);
    return 0;
}

int main(void)
{
    if (测试准备() != 0) {
        return 1;
    }
    if (getenv("AGENT_PROBE_TOOL_OUTPUT")) {
        return 探针真实调用();
    }
    if (运行一次回合("test-model", false, "hello", false, 0) != 0) {
        return 1;
    }
    if (运行慢工具回合() != 0) {
        return 1;
    }
    if (运行两个慢工具回合() != 0) {
        return 1;
    }
    if (运行同步慢工具回合() != 0) {
        return 1;
    }
    if (运行失败工具回合() != 0) {
        return 1;
    }
    /* 有会话运行时时，慢工具收尾必须交接给运行时，而不是就地续跑。 */
    if (运行慢工具交给运行时续跑() != 0) {
        return 1;
    }
    /* 插件事件线程没有运行时上下文：只能累积输出，不能就地跑回合。 */
    if (无上下文不就地续跑() != 0) {
        return 1;
    }
    /* 后台结果在回合收尾时才到：回合状态仍要落在 assistant 上。 */
    if (运行迟到结果回合() != 0) {
        return 1;
    }
    /* 需要授权的工具被用户拒绝：模型看到 denial 文本，回合正常结束。 */
    if (运行一次回合("write", true,
                     "Permission denied by the user.", true, 0) != 0) {
        return 1;
    }
    /* 自主模式下普通写工具不弹授权。 */
    if (运行自主模式写工具回合() != 0) {
        return 1;
    }
    /* 第一次 AG_ERR_IO 无文本，重试一次后成功；事件里应有一条 retry。 */
    if (运行一次回合("retry", false, "hello", false, 1) != 0) {
        return 1;
    }
    /* 模型只返回部分文本且 model_ended=false：Agent 必须自动续写，
     * 不能静默停在“继续生成”。 */
    {
        ag_error 错误;
        清空错误(&错误);
        free(测试配置.模型);
        测试配置.模型 = 复制文本("truncate");
        free(测试配置.工作模式);
        测试配置.工作模式 = 复制文本("workspace");
        记录事件 记录;
        memset(&记录, 0, sizeof(记录));
        初始化缓冲(&记录.文本);
        ag_agent *代理 = 代理域操作.创建代理带配置(
            NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
        CHECK(代理 != NULL);
        CHECK(代理->操作->运行(代理, "go", &错误) == AG_OK);
        CHECK_STR_EQ(记录.文本.数据 ? 记录.文本.数据 : "",
                     "Partial. Rest.");
        CHECK(记录.重试数 == 1);
        const ag_message_list *消息 = 取代理消息(代理);
        CHECK(消息 != NULL && 消息->长度 == 3);
        CHECK_STR_EQ(消息->项目[2].内容, "Partial. Rest.");
        CHECK(消息->项目[2].模型结束);
        释放缓冲(&记录.文本);
        销毁代理(代理);
    }

    /* Provider 的 HTTP 错误只给用户摘要；原始响应正文不能进事件文本，
     * 更不能进模型上下文。 */
    {
        ag_error 错误;
        清空错误(&错误);
        free(测试配置.模型);
        测试配置.模型 = 复制文本("http402");
        free(测试配置.工作模式);
        测试配置.工作模式 = 复制文本("workspace");
        记录事件 记录;
        memset(&记录, 0, sizeof(记录));
        初始化缓冲(&记录.文本);
        ag_agent *代理 = 代理域操作.创建代理带配置(
            NULL, &测试配置, 事件回调, &记录, 权限回调, &记录, &错误);
        CHECK(代理 != NULL);
        CHECK(代理->操作->运行(代理, "go", &错误) == AGENT_ERR_HTTP);
        CHECK(记录.错误数 == 1);
        CHECK_STR_EQ(记录.最后错误文本,
                     "模型账户余额不足，请充值后重试");
        CHECK(strstr(记录.最后错误文本, "HTTP 402") == NULL);
        CHECK(strstr(记录.最后错误文本, "Insufficient") == NULL);
        const ag_message_list *消息 = 取代理消息(代理);
        CHECK(消息 != NULL && 消息->长度 > 0);
        const ag_message *最后 = &消息->项目[消息->长度 - 1];
        CHECK(最后->回合错误 != NULL);
        CHECK(strstr(最后->回合错误 ? 最后->回合错误 : "",
                     "余额不足") != NULL);
        CHECK(strstr(最后->回合错误 ? 最后->回合错误 : "",
                     "Insufficient") == NULL);
        释放缓冲(&记录.文本);
        销毁代理(代理);
    }

    /* 同一回合中运行时工具列表会随工具副作用刷新：join_team 之后下一次
     * 模型请求必须看到 team_after，且能成功调用它。 */
    if (运行动态运行时工具回合() != 0) {
        return 1;
    }

    /* 工具调用 id 查询：模型手里是裸 call_id，内部标识是 "会话/call_id"。 */
    if (测试工具输出按调用标识() != 0) {
        return 1;
    }

    /* 逆序执行清理，模拟插件卸载。 */
    for (int 索引 = 测试环境.清理数量 - 1; 索引 >= 0; 索引--) {
        if (测试环境.清理函数[索引]) {
            测试环境.清理函数[索引](测试环境.清理用户[索引]);
        }
    }
    测试环境.清理数量 = 0;
    释放配置(&测试配置);
    return 0;
}
