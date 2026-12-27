/* frontend.android 的 session-runtime 适配层：把 App 的 run/cancel/
 * ensure/model 请求翻译成 session-runtime 接口，并把 Agent 事件编码成
 * App 的 JSON 帧。 */
#include "frontend_internal.h"

#include "agent/agent.h"
#include "agent/events.h"
#include "agent/session_runtime.h"
#include "agent/user_input.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

bool 发送文档(yyjson_mut_doc *文档);

typedef enum 运行时请求类型 {
    运行时请求_设置回调,
    运行时请求_确保会话,
    运行时请求_启动回合,
    运行时请求_取消,
    运行时请求_运行中,
    运行时请求_任意运行中,
    运行时请求_代理,
    运行时请求_释放代理,
    运行时请求_丢弃会话,
    运行时请求_读取模型配置,
    运行时请求_设置模型配置,
    运行时请求_删除模型配置,
    运行时请求_重建空闲,
    运行时请求_槽数量,
    运行时请求_工具任务列表,
} 运行时请求类型;

typedef struct 运行时请求 {
    运行时请求类型 类型;
    const char *工作区;
    const char *会话标识;
    const char *会话路径;
    const char *文本;
    const char *档案;
    const char *思考强度;
    const ag_attachment *附件;
    size_t 附件数量;
    const ag_runtime_callbacks *回调;
    char *输出;
    size_t 输出容量;
    char *思考输出;
    size_t 思考容量;
    int 结果码;
    bool 布尔值;
    size_t 数量;
    ag_agent *代理;
    char *返回JSON;
} 运行时请求;

static int 运行时门回调(const ag_session_runtime_ops *操作, void *服务状态,
                        void *用户, ag_error *错误)
{
    运行时请求 *请求 = (运行时请求 *)用户;
    if (!操作 || !请求) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime request");
        return AG_ERR_INVALID;
    }
    switch (请求->类型) {
    case 运行时请求_设置回调:
        if (!操作->设置回调) return AG_ERR_UNSUPPORTED;
        return 操作->设置回调(服务状态, 请求->回调, 错误);
    case 运行时请求_确保会话:
        if (!操作->确保会话) return AG_ERR_UNSUPPORTED;
        return 操作->确保会话(服务状态, 请求->工作区,
                               请求->会话标识, 请求->会话路径, 错误);
    case 运行时请求_启动回合:
        if (!操作->启动回合) return AG_ERR_UNSUPPORTED;
        return 操作->启动回合(服务状态, 请求->工作区,
                               请求->会话标识, 请求->文本,
                               请求->附件, 请求->附件数量, 错误);
    case 运行时请求_取消:
        if (!操作->取消) return AG_ERR_UNSUPPORTED;
        操作->取消(服务状态, 请求->工作区, 请求->会话标识);
        return AG_OK;
    case 运行时请求_运行中:
        if (!操作->运行中) return AG_ERR_UNSUPPORTED;
        请求->布尔值 = 操作->运行中(服务状态, 请求->工作区,
                                     请求->会话标识);
        return AG_OK;
    case 运行时请求_任意运行中:
        if (!操作->任意运行中) return AG_ERR_UNSUPPORTED;
        请求->布尔值 = 操作->任意运行中(服务状态);
        return AG_OK;
    case 运行时请求_代理:
        if (!操作->代理) return AG_ERR_UNSUPPORTED;
        请求->代理 = 操作->代理(服务状态, 请求->工作区,
                                 请求->会话标识);
        return AG_OK;
    case 运行时请求_释放代理:
        if (!操作->释放代理) return AG_ERR_UNSUPPORTED;
        操作->释放代理(服务状态, 请求->工作区, 请求->会话标识);
        return AG_OK;
    case 运行时请求_丢弃会话:
        if (!操作->丢弃会话) return AG_ERR_UNSUPPORTED;
        return 操作->丢弃会话(服务状态, 请求->工作区,
                               请求->会话标识, 错误);
    case 运行时请求_读取模型配置:
        if (!操作->读取模型配置) return AG_ERR_UNSUPPORTED;
        return 操作->读取模型配置(
            服务状态, 请求->工作区, 请求->会话标识, 请求->输出,
            请求->输出容量, 请求->思考输出, 请求->思考容量, 错误);
    case 运行时请求_设置模型配置:
        if (!操作->设置模型配置) return AG_ERR_UNSUPPORTED;
        return 操作->设置模型配置(服务状态, 请求->工作区,
                                   请求->会话标识, 请求->档案,
                                   请求->思考强度, 错误);
    case 运行时请求_删除模型配置:
        if (!操作->删除模型配置) return AG_ERR_UNSUPPORTED;
        return 操作->删除模型配置(服务状态, 请求->工作区,
                                   请求->会话标识, 错误);
    case 运行时请求_重建空闲:
        if (!操作->重建空闲) return AG_ERR_UNSUPPORTED;
        return 操作->重建空闲(服务状态, 错误);
    case 运行时请求_槽数量:
        请求->数量 = 操作->槽数量 ? 操作->槽数量(服务状态) : 0;
        return AG_OK;
    case 运行时请求_工具任务列表:
        if (!操作->工具任务列表) return AG_ERR_UNSUPPORTED;
        请求->返回JSON = 操作->工具任务列表(
            服务状态, 请求->工作区, 请求->会话标识, 错误);
        return 请求->返回JSON ? AG_OK
                              : (错误 && 错误->代码 ? 错误->代码
                                                    : AG_ERR_IO);
    }
    设置错误(错误, AG_ERR_INVALID, "unknown runtime request");
    return AG_ERR_INVALID;
}

static int 执行运行时请求(运行时请求 *请求, ag_error *错误)
{
    if (!前端.上下文 || !请求) {
        设置错误(错误, AG_ERR_INVALID, "session runtime unavailable");
        return AG_ERR_INVALID;
    }
    请求->结果码 = 调用会话运行时(前端.上下文, 运行时门回调,
                                   请求, 错误);
    return 请求->结果码;
}

bool 运行时运行中(const char *标识)
{
    if (!标识 || !*标识) {
        return false;
    }
    运行时请求 请求 = {
        .类型 = 运行时请求_运行中,
        .工作区 = 前端.工作区,
        .会话标识 = 标识,
    };
    ag_error 错误;
    清空错误(&错误);
    return 执行运行时请求(&请求, &错误) == AG_OK && 请求.布尔值;
}

bool 运行时任意运行中(void)
{
    运行时请求 请求 = {.类型 = 运行时请求_任意运行中};
    ag_error 错误;
    清空错误(&错误);
    return 执行运行时请求(&请求, &错误) == AG_OK && 请求.布尔值;
}

bool 运行时确保会话(const char *工作区, const char *标识,
                          const char *会话路径, ag_error *错误)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_确保会话,
        .工作区 = 工作区,
        .会话标识 = 标识,
        .会话路径 = 会话路径,
    };
    return 执行运行时请求(&请求, 错误) == AG_OK;
}

bool 运行时设置回调(const ag_runtime_callbacks *回调,
                           ag_error *错误)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_设置回调,
        .回调 = 回调,
    };
    return 执行运行时请求(&请求, 错误) == AG_OK;
}

ag_agent *运行时代理(const char *工作区, const char *标识)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_代理,
        .工作区 = 工作区,
        .会话标识 = 标识,
    };
    ag_error 错误;
    清空错误(&错误);
    if (执行运行时请求(&请求, &错误) != AG_OK) {
        return NULL;
    }
    return 请求.代理;
}

void 运行时释放代理(const char *工作区, const char *标识)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_释放代理,
        .工作区 = 工作区,
        .会话标识 = 标识,
    };
    ag_error 错误;
    清空错误(&错误);
    (void)执行运行时请求(&请求, &错误);
}

int 运行时启动回合(const char *文本,
                          const ag_attachment *附件, size_t 附件数量,
                          ag_error *错误)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_启动回合,
        .工作区 = 前端.工作区,
        .会话标识 = 前端.活动会话,
        .文本 = 文本,
        .附件 = 附件,
        .附件数量 = 附件数量,
    };
    return 执行运行时请求(&请求, 错误);
}

void 运行时取消(const char *工作区, const char *标识)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_取消,
        .工作区 = 工作区,
        .会话标识 = 标识,
    };
    ag_error 错误;
    清空错误(&错误);
    执行运行时请求(&请求, &错误);
}

int 运行时丢弃会话(const char *工作区, const char *标识,
                          ag_error *错误)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_丢弃会话,
        .工作区 = 工作区,
        .会话标识 = 标识,
    };
    return 执行运行时请求(&请求, 错误);
}

int 运行时重建空闲(ag_error *错误)
{
    运行时请求 请求 = {.类型 = 运行时请求_重建空闲};
    return 执行运行时请求(&请求, 错误);
}

int 运行时读取模型配置(const char *工作区, const char *标识,
                             char *档案, size_t 档案容量,
                             char *思考, size_t 思考容量, ag_error *错误)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_读取模型配置,
        .工作区 = 工作区,
        .会话标识 = 标识,
        .输出 = 档案,
        .输出容量 = 档案容量,
        .思考输出 = 思考,
        .思考容量 = 思考容量,
    };
    return 执行运行时请求(&请求, 错误);
}

int 运行时设置模型配置(const char *工作区, const char *标识,
                             const char *档案, const char *思考,
                             ag_error *错误)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_设置模型配置,
        .工作区 = 工作区,
        .会话标识 = 标识,
        .档案 = 档案,
        .思考强度 = 思考,
    };
    return 执行运行时请求(&请求, 错误);
}

int 运行时删除模型配置(const char *工作区, const char *标识,
                             ag_error *错误)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_删除模型配置,
        .工作区 = 工作区,
        .会话标识 = 标识,
    };
    return 执行运行时请求(&请求, 错误);
}

char *运行时工具任务列表(const char *工作区, const char *标识,
                          ag_error *错误)
{
    运行时请求 请求 = {
        .类型 = 运行时请求_工具任务列表,
        .工作区 = 工作区,
        .会话标识 = 标识,
    };
    int 结果码 = 执行运行时请求(&请求, 错误);
    if (结果码 != AG_OK) {
        free(请求.返回JSON);
        return NULL;
    }
    return 请求.返回JSON;
}

/* ---------- 事件回调 ---------- */

static void 记录简单事件(const char *会话, const char *类型, int 步数,
                         const char *文本, const char *工具,
                         const char *参数, const char *结果,
                         const char *调用标识, int64_t 耗时毫秒,
                         bool 错误)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "event", "event");
    yyjson_mut_obj_add_str(文档, 根, "type", 类型);
    if (会话 && *会话) yyjson_mut_obj_add_str(文档, 根, "session", 会话);
    yyjson_mut_obj_add_int(文档, 根, "step", 步数);
    if (文本) yyjson_mut_obj_add_str(文档, 根, "text", 文本);
    if (工具) yyjson_mut_obj_add_str(文档, 根, "tool", 工具);
    if (参数) yyjson_mut_obj_add_str(文档, 根, "args", 参数);
    if (结果) yyjson_mut_obj_add_str(文档, 根, "result", 结果);
    if (调用标识) {
        yyjson_mut_obj_add_str(文档, 根, "call_id", 调用标识);
    }
    if (strcmp(类型, "tool_end") == 0 ||
        strcmp(类型, "step_end") == 0) {
        yyjson_mut_obj_add_int(文档, 根, "duration_ms", 耗时毫秒);
    }
    yyjson_mut_obj_add_bool(文档, 根, "error", 错误);
    发送文档(文档);
}

static void 发送用量事件(const char *会话, int 步数,
                         const ag_usage *用量)
{
    if (!用量) {
        return;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "event", "event");
    yyjson_mut_obj_add_str(文档, 根, "type", "usage");
    if (会话 && *会话) yyjson_mut_obj_add_str(文档, 根, "session", 会话);
    yyjson_mut_obj_add_int(文档, 根, "step", 步数);
    yyjson_mut_obj_add_int(文档, 根, "input", 用量->输入令牌);
    yyjson_mut_obj_add_int(文档, 根, "output", 用量->输出令牌);
    yyjson_mut_obj_add_int(文档, 根, "cache_read", 用量->缓存读取令牌);
    yyjson_mut_obj_add_int(文档, 根, "cache_write", 用量->缓存写入令牌);
    yyjson_mut_obj_add_real(文档, 根, "cache_rate", 用量->缓存命中率);
    yyjson_mut_obj_add_bool(文档, 根, "cache_valid",
                            用量->缓存命中率有效);
    yyjson_mut_obj_add_int(文档, 根, "prepare_ms", 用量->准备毫秒);
    yyjson_mut_obj_add_int(文档, 根, "transmit_ms", 用量->传输毫秒);
    yyjson_mut_obj_add_int(文档, 根, "first_token_ms",
                            用量->首令牌毫秒);
    yyjson_mut_obj_add_int(文档, 根, "generation_ms",
                            用量->生成毫秒);
    yyjson_mut_obj_add_int(文档, 根, "total_ms", 用量->总时长毫秒);
    yyjson_mut_obj_add_bool(文档, 根, "estimated", 用量->分类估算);
    yyjson_mut_val *分类 = yyjson_mut_arr(文档);
    for (size_t 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
        yyjson_mut_arr_add_int(文档, 分类, 用量->分类令牌[索引]);
    }
    yyjson_mut_obj_add_val(文档, 根, "categories", 分类);
    const ag_config *当前配置 = 取代理配置(前端.上下文);
    yyjson_mut_obj_add_int(文档, 根, "context_window",
                            当前配置 ? 当前配置->上下文窗口
                                     : 前端.配置.上下文窗口);
    发送文档(文档);
}

void 运行时事件回调(void *用户, const char *会话,
                           const ag_event *事件)
{
    (void)用户;
    if (!事件) {
        return;
    }
    switch (事件->类型) {
    case AG_EV_TURN_START:
        记录简单事件(会话, "turn_start", 事件->步数, NULL, NULL, NULL, NULL,
                     NULL, 0, false);
        break;
    case AG_EV_TEXT_DELTA:
        记录简单事件(会话, "text", 事件->步数, 事件->文本, NULL, NULL, NULL,
                     NULL, 0, false);
        break;
    case AG_EV_REASONING_DELTA:
        记录简单事件(会话, "reasoning", 事件->步数, 事件->文本, NULL, NULL,
                     NULL, NULL, 0, false);
        break;
    case AG_EV_TOOL_START:
        记录简单事件(会话, "tool_start", 事件->步数, NULL,
                     事件->工具名称, 事件->工具参数, NULL,
                     事件->工具调用标识, 0, false);
        break;
    case AG_EV_TOOL_END:
        记录简单事件(会话, "tool_end", 事件->步数, NULL,
                     事件->工具名称, 事件->工具参数, 事件->工具结果,
                     事件->工具调用标识, 事件->耗时毫秒, 事件->是错误);
        break;
    case AG_EV_USAGE:
        发送用量事件(会话, 事件->步数, &事件->用量);
        break;
    case AG_EV_ERROR:
        记录简单事件(会话, "error", 事件->步数, 事件->文本, NULL, NULL, NULL,
                     NULL, 0, true);
        break;
    case AG_EV_CANCELLED:
        记录简单事件(会话, "cancelled", 事件->步数, NULL, NULL, NULL, NULL,
                     NULL, 0, false);
        break;
    case AG_EV_TURN_END:
        break;
    case AG_EV_STEP_END:
        记录简单事件(会话, "step_end", 事件->步数, NULL, NULL, NULL, NULL,
                     NULL, 事件->耗时毫秒, false);
        break;
    case AG_EV_RETRY:
        记录简单事件(会话, "retry", 事件->步数, 事件->文本, NULL, NULL, NULL,
                     NULL, 0, false);
        break;
    }
}

void 运行时完成回调(void *用户, const char *会话, int 结果码,
                           const char *错误消息, bool 模型结束)
{
    (void)用户;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "type", "done");
    yyjson_mut_obj_add_str(文档, 根, "event", "event");
    if (会话 && *会话) yyjson_mut_obj_add_str(文档, 根, "session", 会话);
    yyjson_mut_obj_add_int(文档, 根, "status", 结果码);
    yyjson_mut_obj_add_bool(文档, 根, "model_ended", 模型结束);
    yyjson_mut_obj_add_str(文档, 根, "error",
                            结果码 == AG_OK
                                ? ""
                                : (错误消息 && *错误消息 ? 错误消息
                                                        : "unknown"));
    发送文档(文档);
}

bool 运行时授权回调(void *用户, const char *会话,
                           const ag_tool_spec *工具, const char *参数JSON,
                           char *用户消息, size_t 消息容量)
{
    (void)用户;
    return 请求权限(会话, 工具, 参数JSON, 用户消息, 消息容量);
}

static bool 询问用户回调(void *用户, const char *会话, const char *提示,
                         const char *占位, const char *选项JSON, bool 多选,
                         char *输出, size_t 容量, ag_error *错误)
{
    (void)用户;
    return 请求提问(会话, 提示, 占位, 选项JSON, 多选, 输出, 容量, 错误);
}

static const ag_user_input_ops 用户输入操作 = {
    .询问 = 询问用户回调,
};

const ag_user_input_binding 用户输入绑定 = {
    .操作 = &用户输入操作,
    .状态 = NULL,
};

bool 工作区恢复回调(void *用户, const char *事件, void *载荷,
                            ag_error *错误)
{
    (void)用户;
    (void)事件;
    (void)错误;
    const ag_restore_event *恢复 = (const ag_restore_event *)载荷;
    if (!恢复) {
        return true;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return true;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "event", "event");
    yyjson_mut_obj_add_str(文档, 根, "type", "restored");
    yyjson_mut_obj_add_uint(文档, 根, "files", 恢复->文件数);
    yyjson_mut_obj_add_str(文档, 根, "operation",
                            恢复->操作 ? 恢复->操作 : "");
    发送文档(文档);
    return true;
}

typedef struct 追加界面事件请求 {
    const char *工作区;
    const char *会话;
    const char *JSON;
} 追加界面事件请求;

static int 追加界面事件回调(const ag_session_runtime_ops *操作, void *状态,
                          void *用户, ag_error *错误)
{
    追加界面事件请求 *请求 = (追加界面事件请求 *)用户;
    if (!操作->追加界面事件 || !请求) {
        return AG_ERR_UNSUPPORTED;
    }
    return 操作->追加界面事件(状态, 请求->工作区, 请求->会话,
                              请求->JSON, 错误);
}

bool 文件变化回调(void *用户, const char *事件, void *载荷,
                          ag_error *错误)
{
    (void)用户;
    (void)事件;
    (void)错误;
    const ag_fs_change_event *变化 = (const ag_fs_change_event *)载荷;
    if (!变化 || !变化->路径 || !变化->差异) {
        return true;
    }
    /* fs_write 先写 .agent-tmp-* 再原子重命名；这是实现细节，既不是
     * 用户文件的净变化，也不该出现在 diff 卡片/“本轮修改”里。 */
    const char *文件名 = strrchr(变化->路径, '/');
    文件名 = 文件名 ? 文件名 + 1 : 变化->路径;
    if (strncmp(文件名, ".agent-tmp-", 11) == 0) {
        return true;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return true;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "event", "event");
    yyjson_mut_obj_add_str(文档, 根, "type", "file_diff");
    yyjson_mut_obj_add_str(文档, 根, "path", 变化->路径);
    yyjson_mut_obj_add_str(文档, 根, "diff", 变化->差异);
    yyjson_mut_obj_add_bool(文档, 根, "created", 变化->创建);
    yyjson_mut_obj_add_bool(文档, 根, "deleted", 变化->删除);
    if (变化->工作区) {
        yyjson_mut_obj_add_str(文档, 根, "workspace", 变化->工作区);
    }
    if (变化->会话标识) {
        yyjson_mut_obj_add_str(文档, 根, "session", 变化->会话标识);
    }
    if (变化->来源) {
        yyjson_mut_obj_add_str(文档, 根, "source", 变化->来源);
    }
    发送文档(文档);

    /* diff 同时写进会话日志：历史恢复不再依赖 Java 旁路文件。
     * fs 工具的 trace 有时拿不到会话（工具在独立进程执行），这时归属到
     * 当前活动会话；inotify/fanotify 的外部副作用不能强行算给前台会话。 */
    const char *事件工作区 =
        变化->工作区 && *变化->工作区 ? 变化->工作区 : 前端.工作区;
    const char *事件会话 =
        变化->会话标识 && *变化->会话标识 ? 变化->会话标识 : NULL;
    /* observe 的 inotify/fs trace 经常没有会话归属；UI 本身已经把这些
     * 工作区变化显示在当前会话里，持久化时也归到活动会话，保证重开可见。 */
    if (!事件会话 && 前端.活动会话[0]) {
        事件会话 = 前端.活动会话;
    }
    if (前端.上下文 && 事件工作区 && 事件会话 && *事件会话) {
        yyjson_mut_doc *持久化 = yyjson_mut_doc_new(NULL);
        if (持久化) {
            yyjson_mut_val *对象 = yyjson_mut_obj(持久化);
            yyjson_mut_doc_set_root(持久化, 对象);
            yyjson_mut_obj_add_str(持久化, 对象, "role", "diff");
            yyjson_mut_obj_add_str(持久化, 对象, "path", 变化->路径);
            yyjson_mut_obj_add_str(持久化, 对象, "diff", 变化->差异);
            yyjson_mut_obj_add_bool(持久化, 对象, "created", 变化->创建);
            yyjson_mut_obj_add_bool(持久化, 对象, "deleted", 变化->删除);
            char *JSON = yyjson_mut_write(持久化, YYJSON_WRITE_NOFLAG, NULL);
            yyjson_mut_doc_free(持久化);
            if (JSON) {
                追加界面事件请求 请求 = {
                    .工作区 = 事件工作区,
                    .会话 = 事件会话,
                    .JSON = JSON,
                };
                ag_error 追加错误;
                清空错误(&追加错误);
                (void)调用会话运行时(前端.上下文, 追加界面事件回调,
                                      &请求, &追加错误);
                free(JSON);
            }
        }
    }
    return true;
}

/* ---------- 配置与会话辅助 ---------- */

