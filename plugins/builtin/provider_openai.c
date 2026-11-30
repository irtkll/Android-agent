#include "agent/kernel.h"
#include "agent/provider.h"

#include "agent/http.h"
#include "插件宿主/util.h"
#include "attachment_data.h"
#include "context_usage.h"
#include "agent/runtime.h"
#include "agent/workspace.h"
#include "sse.h"
#include "yyjson.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

ag_provider *创建OpenAI提供者(const ag_config *配置, ag_error *错误);

typedef struct openai_state {
    const ag_config *配置;
    char *工作区;
} openai_state;

static void 更新OpenAI配置(void *用户, const ag_config *配置)
{
    openai_state *状态 = (openai_state *)用户;
    if (状态) {
        状态->配置 = 配置;
    }
}

typedef struct tool_acc {
    char *标识;
    ag_buf 名称;
    ag_buf 参数;
    bool 已开始;
} tool_acc;

typedef struct stream_ctx {
    const ag_stream_sink *接收器;
    ag_buf 文本;
    ag_buf 推理;
    tool_acc *工具列表;
    size_t 工具数量;
    size_t 工具容量;
    size_t 最近工具序号;
    char *结束原因;
    char *错误消息;
    ag_usage 用量;
    uint64_t 开始时间;
    uint64_t 发送完成时间;
    uint64_t 首令牌时间;
    uint64_t 完成时间;
    bool 已完成;
    bool 已停止;
    bool 见缓存字段;
} stream_ctx;

typedef struct http_ctx {
    stream_ctx *流;
    ag_sse SSE;
    ag_buf 错误正文;
    int 状态;
    bool 失败;
    bool 已收到响应体;
} http_ctx;

static void 释放OpenAI状态(openai_state *状态)
{
    if (!状态) {
        return;
    }
    free(状态->工作区);
    free(状态);
}

static void 销毁Provider状态(void *状态)
{
    释放OpenAI状态((openai_state *)状态);
}

static void 记录首令牌(stream_ctx *上下文)
{
    if (上下文 && 上下文->首令牌时间 == 0) {
        上下文->首令牌时间 = (uint64_t)当前毫秒();
    }
}

static void 解析用量(stream_ctx *上下文, yyjson_val *根)
{
    yyjson_val *用量值 = yyjson_obj_get(根, "usage");
    if (!上下文 || !yyjson_is_obj(用量值)) {
        return;
    }
    yyjson_val *输入 = yyjson_obj_get(用量值, "prompt_tokens");
    if (!输入) {
        输入 = yyjson_obj_get(用量值, "input_tokens");
    }
    yyjson_val *输出 = yyjson_obj_get(用量值, "completion_tokens");
    if (!输出) {
        输出 = yyjson_obj_get(用量值, "output_tokens");
    }
    if (yyjson_is_int(输入)) {
        int64_t 数值 = yyjson_get_sint(输入);
        if (数值 >= 0) {
            上下文->用量.输入令牌 = 数值;
            上下文->用量.输入精确 = true;
        }
    }
    if (yyjson_is_int(输出)) {
        int64_t 数值 = yyjson_get_sint(输出);
        if (数值 >= 0) {
            上下文->用量.输出令牌 = 数值;
            上下文->用量.输出精确 = true;
        }
    }
    yyjson_val *详情 = yyjson_obj_get(用量值, "prompt_tokens_details");
    if (yyjson_is_obj(详情)) {
        yyjson_val *缓存 = yyjson_obj_get(详情, "cached_tokens");
        if (yyjson_is_int(缓存)) {
            int64_t 数值 = yyjson_get_sint(缓存);
            if (数值 >= 0) {
                上下文->用量.缓存读取令牌 = 数值;
                上下文->见缓存字段 = true;
            }
        }
    }
    yyjson_val *缓存读取 = yyjson_obj_get(用量值, "cache_read_input_tokens");
    if (yyjson_is_int(缓存读取)) {
        int64_t 数值 = yyjson_get_sint(缓存读取);
        if (数值 >= 0) {
            上下文->用量.缓存读取令牌 = 数值;
            上下文->见缓存字段 = true;
        }
    }
    if (上下文->用量.输入令牌 > 0 || 上下文->用量.输出令牌 > 0) {
        上下文->用量.有效 = true;
    }
    if (上下文->用量.输入令牌 > 0 && 上下文->见缓存字段) {
        上下文->用量.缓存命中率 =
            (double)上下文->用量.缓存读取令牌 * 100.0 /
            (double)上下文->用量.输入令牌;
        上下文->用量.缓存命中率有效 = true;
    }
}

static bool 拼接接口地址(ag_buf *地址, const char *基准)
{
    const char *右值 = (基准 && *基准) ? 基准 : "https://api.deepseek.com/v1";
    size_t 长度 = strlen(右值);
    while (长度 > 0 && 右值[长度 - 1] == '/') {
        长度--;
    }
    if (长度 >= 17 && strncmp(右值 + 长度 - 17, "/chat/completions", 17) == 0) {
        return 缓冲追加(地址, 右值, 长度);
    }
    return 缓冲追加(地址, 右值, 长度) && 缓冲追加字符串(地址, "/chat/completions");
}

static const char *附件文件名(const char *路径)
{
    if (!路径 || !*路径) {
        return "attachment";
    }
    const char *斜杠 = strrchr(路径, '/');
    return 斜杠 && 斜杠[1] ? 斜杠 + 1 : 路径;
}

static bool 追加内容文本块(yyjson_mut_doc *文档, yyjson_mut_val *内容,
                          const char *文本)
{
    if (!文本 || !*文本) {
        return true;
    }
    yyjson_mut_val *块 = yyjson_mut_arr_add_obj(文档, 内容);
    return 块 &&
           yyjson_mut_obj_add_str(文档, 块, "type", "text") &&
           yyjson_mut_obj_add_str(文档, 块, "text", 文本);
}

static bool 追加文本附件(yyjson_mut_doc *文档, yyjson_mut_val *内容,
                        const char *工作区, const ag_attachment *附件)
{
    ag_buf 文本;
    初始化缓冲(&文本);
    if (!读取附件文本(工作区, 附件, &文本, 64 * 1024)) {
        释放缓冲(&文本);
        return true;
    }
    ag_buf 组合;
    初始化缓冲(&组合);
    bool 成功 = 缓冲追加格式(&组合, "[Attachment: %s (%s)]\n",
                              附件文件名(附件->路径),
                              附件->MIME && *附件->MIME
                                  ? 附件->MIME : "unknown") &&
                缓冲追加(&组合, 文本.数据, 文本.长度) &&
                追加内容文本块(文档, 内容, 组合.数据);
    释放缓冲(&文本);
    释放缓冲(&组合);
    return 成功;
}

static bool 追加用户多模态内容(yyjson_mut_doc *文档, yyjson_mut_val *对象,
                               const char *工作区,
                               const ag_message *消息)
{
    yyjson_mut_val *内容 = yyjson_mut_arr(文档);
    if (!内容 || !yyjson_mut_obj_add_val(文档, 对象, "content", 内容)) {
        return false;
    }
    if (消息->内容 && *消息->内容) {
        yyjson_mut_val *文本块 = yyjson_mut_arr_add_obj(文档, 内容);
        if (!文本块 ||
            !yyjson_mut_obj_add_str(文档, 文本块, "type", "text") ||
            !yyjson_mut_obj_add_str(文档, 文本块, "text", 消息->内容)) {
            return false;
        }
    }
    for (size_t 索引 = 0; 索引 < 消息->附件数量; 索引++) {
        const ag_attachment *附件 = &消息->附件[索引];
        const char *MIME = 附件->MIME && *附件->MIME
                               ? 附件->MIME : "image/png";
        if (strncmp(MIME, "audio/", 6) == 0) {
            char *Base64 = NULL;
            size_t Base64长度 = 0;
            if (!读取附件Base64(工作区, 附件, &Base64, &Base64长度)) {
                continue;
            }
            const char *格式 = strstr(MIME, "wav") ? "wav"
                               : (strstr(MIME, "mp3") ? "mp3" : "wav");
            yyjson_mut_val *音频块 = yyjson_mut_arr_add_obj(文档, 内容);
            yyjson_mut_val *音频 = yyjson_mut_obj(文档);
            bool 成功 = 音频块 && 音频 &&
                yyjson_mut_obj_add_str(文档, 音频块, "type", "input_audio") &&
                yyjson_mut_obj_add_strcpy(文档, 音频, "data", Base64) &&
                yyjson_mut_obj_add_str(文档, 音频, "format", 格式) &&
                yyjson_mut_obj_add_val(文档, 音频块, "input_audio", 音频);
            free(Base64);
            if (!成功) {
                return false;
            }
            continue;
        }
        if (strncmp(MIME, "image/", 6) != 0) {
            if (!追加文本附件(文档, 内容, 工作区, 附件)) {
                return false;
            }
            continue;
        }
        char *Base64 = NULL;
        size_t Base64长度 = 0;
        if (!读取附件Base64(工作区, 附件, &Base64, &Base64长度)) {
            continue;
        }
        size_t URL长度 = 5 + strlen(MIME) + 8 + Base64长度 + 1;
        char *URL = malloc(URL长度);
        bool 成功 = URL != NULL;
        if (URL) {
            snprintf(URL, URL长度, "data:%s;base64,%s", MIME, Base64);
            yyjson_mut_val *图片块 = yyjson_mut_arr_add_obj(文档, 内容);
            yyjson_mut_val *图片 = yyjson_mut_obj(文档);
            成功 = 图片块 && 图片 &&
                yyjson_mut_obj_add_str(文档, 图片块, "type", "image_url") &&
                yyjson_mut_obj_add_strcpy(文档, 图片, "url", URL) &&
                yyjson_mut_obj_add_val(文档, 图片块, "image_url", 图片);
            free(URL);
        }
        free(Base64);
        if (!成功) {
            return false;
        }
    }
    return true;
}

static yyjson_mut_val *构建消息数组(yyjson_mut_doc *文档,
                                      const ag_message_list *消息列表,
                                      const char *工作区)
{
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    if (!数组) {
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 消息列表->长度; 索引++) {
        const ag_message *消息 = &消息列表->项目[索引];
        /* 空 assistant（只有 finish_reason/usage）在 OpenAI 协议里既没有
         * content 也没有 tool_calls；发出去会被 400 拒绝并污染历史。 */
        if (消息->角色 == AG_ROLE_ASSISTANT &&
            (!消息->内容 || !*消息->内容) &&
            消息->工具调用数量 == 0) {
            continue;
        }
        yyjson_mut_val *对象 = yyjson_mut_obj(文档);
        if (!对象 ||
            !yyjson_mut_obj_add_str(文档, 对象, "role", 角色名称(消息->角色))) {
            return NULL;
        }
        if (消息->角色 == AG_ROLE_ASSISTANT) {
            if (消息->内容 && *消息->内容) {
                if (!yyjson_mut_obj_add_str(文档, 对象, "content", 消息->内容)) {
                    return NULL;
                }
            }
            if (消息->工具调用数量) {
                yyjson_mut_val *调用列表 = yyjson_mut_arr(文档);
                if (!调用列表 || !yyjson_mut_obj_add_val(文档, 对象, "tool_calls", 调用列表)) {
                    return NULL;
                }
                for (size_t 索引二 = 0; 索引二 < 消息->工具调用数量; 索引二++) {
                    const ag_tool_call *调用 = &消息->工具调用[索引二];
                    yyjson_mut_val *调用对象 = yyjson_mut_arr_add_obj(文档, 调用列表);
                    if (!调用对象) {
                        return NULL;
                    }
                    yyjson_mut_obj_add_str(文档, 调用对象, "id",
                                           调用->标识 ? 调用->标识 : "");
                    yyjson_mut_obj_add_str(文档, 调用对象, "type", "function");
                    yyjson_mut_val *函数 = yyjson_mut_obj_add_obj(文档, 调用对象, "function");
                    if (!函数) {
                        return NULL;
                    }
                    yyjson_mut_obj_add_str(文档, 函数, "name",
                                           调用->名称 ? 调用->名称 : "");
                    yyjson_mut_obj_add_str(文档, 函数, "arguments",
                                           调用->参数 && *调用->参数
                                               ? 调用->参数
                                               : "{}");
                }
            }
            if (消息->推理 && *消息->推理) {
                /* DeepSeek's reasoner rejects reasoning_content in input. */
            }
        } else if (消息->角色 == AG_ROLE_TOOL) {
            yyjson_mut_obj_add_str(文档, 对象, "content",
                                   消息->内容 ? 消息->内容 : "");
            yyjson_mut_obj_add_str(文档, 对象, "tool_call_id",
                                   消息->工具调用标识 ? 消息->工具调用标识 : "");
        } else if (消息->角色 == AG_ROLE_USER &&
                   消息->附件数量 > 0) {
            if (!追加用户多模态内容(文档, 对象, 工作区, 消息)) {
                return NULL;
            }
        } else {
            yyjson_mut_obj_add_str(文档, 对象, "content",
                                   消息->内容 ? 消息->内容 : "");
        }
        if (!yyjson_mut_arr_add_val(数组, 对象)) {
            return NULL;
        }
    }
    return 数组;
}

static yyjson_mut_val *构建工具数组(yyjson_mut_doc *文档,
                                   const ag_tool_spec *工具列表, size_t 数量)
{
    if (!工具列表 || 数量 == 0) {
        return NULL;
    }
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    if (!数组) {
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        const ag_tool_spec *规格 = &工具列表[索引];
        yyjson_mut_val *工具 = yyjson_mut_arr_add_obj(文档, 数组);
        if (!工具) {
            return NULL;
        }
        yyjson_mut_obj_add_str(文档, 工具, "type", "function");
        yyjson_mut_val *函数 = yyjson_mut_obj_add_obj(文档, 工具, "function");
        if (!函数) {
            return NULL;
        }
        yyjson_mut_obj_add_str(文档, 函数, "name", 规格->名称);
        yyjson_mut_obj_add_str(文档, 函数, "description", 规格->描述);
        if (规格->参数JSON && *规格->参数JSON) {
            yyjson_mut_val *参数值 = yyjson_mut_raw(文档, 规格->参数JSON);
            if (!参数值 || !yyjson_mut_obj_add_val(文档, 函数, "parameters", 参数值)) {
                return NULL;
            }
        } else {
            yyjson_mut_val *参数值 = yyjson_mut_obj(文档);
            if (!参数值 || !yyjson_mut_obj_add_str(文档, 参数值, "type", "object") ||
                !yyjson_mut_obj_add_val(文档, 函数, "parameters", 参数值)) {
                return NULL;
            }
        }
    }
    return 数组;
}

static char *构建请求JSON(const openai_state *状态,
                                const ag_message_list *消息列表,
                                const ag_tool_spec *工具列表, size_t 工具数量,
                                size_t *输出长度, ag_error *错误)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    if (!根) {
        yyjson_mut_doc_free(文档);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    yyjson_mut_doc_set_root(文档, 根);

    const ag_config *配置 = 状态->配置;
    const char *模型 = 配置 && 配置->模型 ? 配置->模型 : "deepseek-chat";
    bool 成功 = yyjson_mut_obj_add_str(文档, 根, "model", 模型) &&
              yyjson_mut_obj_add_bool(文档, 根, "stream", true);
    yyjson_mut_val *消息数组 = 构建消息数组(文档, 消息列表,
                                            状态->工作区);
    if (!消息数组 || !yyjson_mut_obj_add_val(文档, 根, "messages", 消息数组)) {
        成功 = false;
    }
    if (成功 && 工具数量) {
        yyjson_mut_val *工具数组 = 构建工具数组(文档, 工具列表, 工具数量);
        if (!工具数组 || !yyjson_mut_obj_add_val(文档, 根, "tools", 工具数组)) {
            成功 = false;
        }
    }
    if (成功 && 配置 && 配置->最大令牌 > 0) {
        yyjson_mut_obj_add_int(文档, 根, "max_tokens", 配置->最大令牌);
    }
    if (成功 && 配置 && 配置->温度 >= 0.0) {
        yyjson_mut_obj_add_real(文档, 根, "temperature", 配置->温度);
    }
    if (成功 && 配置 && 配置->思考强度 &&
        strcmp(配置->思考强度, "auto") != 0) {
        成功 = yyjson_mut_obj_add_str(文档, 根, "reasoning_effort",
                                       配置->思考强度);
    }
    yyjson_mut_val *流选项 = yyjson_mut_obj(文档);
    if (!流选项 ||
        !yyjson_mut_obj_add_bool(文档, 流选项, "include_usage", true) ||
        !yyjson_mut_obj_add_val(文档, 根, "stream_options", 流选项)) {
        成功 = false;
    }

    size_t 长度 = 0;
    char *JSON = NULL;
    if (成功) {
        JSON = yyjson_mut_write_opts(文档, YYJSON_WRITE_NOFLAG, NULL, &长度, NULL);
    }
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        设置错误(错误, AG_ERR_NOMEM, "cannot serialize provider request");
        return NULL;
    }
    *输出长度 = 长度;
    return JSON;
}

static bool 拼接Responses地址(ag_buf *地址, const char *基础)
{
    if (!地址 || !基础 || !*基础) {
        return false;
    }
    size_t 长度 = strlen(基础);
    while (长度 > 0 && 基础[长度 - 1] == '/') {
        长度--;
    }
    if (长度 >= 13 &&
        strcmp(基础 + 长度 - 13, "/v1/responses") == 0) {
        return 缓冲追加(地址, 基础, 长度);
    }
    if (长度 >= 3 && strcmp(基础 + 长度 - 3, "/v1") == 0) {
        return 缓冲追加(地址, 基础, 长度) &&
               缓冲追加字符串(地址, "/responses");
    }
    return 缓冲追加(地址, 基础, 长度) &&
           缓冲追加字符串(地址, "/v1/responses");
}

static bool 追加Responses附件(yyjson_mut_doc *文档, yyjson_mut_val *内容,
                             const openai_state *状态,
                             const ag_attachment *附件)
{
    const char *MIME = 附件->MIME && *附件->MIME
                           ? 附件->MIME : "image/png";
    char *Base64 = NULL;
    size_t Base64长度 = 0;
    if (!读取附件Base64(状态->工作区, 附件, &Base64, &Base64长度)) {
        return true;
    }
    yyjson_mut_val *块 = yyjson_mut_arr_add_obj(文档, 内容);
    bool 成功 = 块 != NULL;
    if (成功 && strncmp(MIME, "image/", 6) == 0) {
        size_t URL长度 = 5 + strlen(MIME) + 8 + Base64长度 + 1;
        char *URL = malloc(URL长度);
        成功 = URL != NULL;
        if (URL) {
            snprintf(URL, URL长度, "data:%s;base64,%s", MIME, Base64);
            成功 = yyjson_mut_obj_add_str(文档, 块, "type", "input_image") &&
                   yyjson_mut_obj_add_strcpy(文档, 块, "image_url", URL);
            free(URL);
        }
    } else {
        成功 = yyjson_mut_obj_add_str(文档, 块, "type", "input_text") &&
               yyjson_mut_obj_add_str(文档, 块, "text",
                                      "[附件内容无法直接读取]");
    }
    free(Base64);
    return 成功;
}

static bool 构建Responses输入(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                             ag_buf *指令, const openai_state *状态,
                             const ag_message_list *消息列表)
{
    for (size_t 索引 = 0; 索引 < 消息列表->长度; 索引++) {
        const ag_message *消息 = &消息列表->项目[索引];
        if (消息->角色 == AG_ROLE_SYSTEM) {
            if (消息->内容 && *消息->内容) {
                if (指令->长度) {
                    缓冲追加字符串(指令, "\n\n");
                }
                缓冲追加字符串(指令, 消息->内容);
            }
            continue;
        }
        if (消息->角色 == AG_ROLE_TOOL) {
            yyjson_mut_val *项 = yyjson_mut_obj(文档);
            if (!项 ||
                !yyjson_mut_obj_add_str(文档, 项, "type",
                                        "function_call_output") ||
                !yyjson_mut_obj_add_str(文档, 项, "call_id",
                                        消息->工具调用标识 ? 消息->工具调用标识 : "") ||
                !yyjson_mut_obj_add_str(文档, 项, "output",
                                        消息->内容 ? 消息->内容 : "") ||
                !yyjson_mut_arr_add_val(数组, 项)) {
                return false;
            }
            continue;
        }
        yyjson_mut_val *项 = yyjson_mut_obj(文档);
        const char *角色 = 消息->角色 == AG_ROLE_ASSISTANT
                               ? "assistant" : "user";
        if (!项 || !yyjson_mut_obj_add_str(文档, 项, "role", 角色)) {
            return false;
        }
        if (消息->附件数量) {
            yyjson_mut_val *内容 = yyjson_mut_arr(文档);
            if (!内容 || !yyjson_mut_obj_add_val(文档, 项, "content", 内容)) {
                return false;
            }
            if (消息->内容 && *消息->内容) {
                yyjson_mut_val *文本 = yyjson_mut_arr_add_obj(文档, 内容);
                if (!文本 ||
                    !yyjson_mut_obj_add_str(文档, 文本, "type", "input_text") ||
                    !yyjson_mut_obj_add_str(文档, 文本, "text", 消息->内容)) {
                    return false;
                }
            }
            for (size_t 附件索引 = 0; 附件索引 < 消息->附件数量;
                 附件索引++) {
                if (!追加Responses附件(文档, 内容, 状态,
                                       &消息->附件[附件索引])) {
                    return false;
                }
            }
        } else if (!yyjson_mut_obj_add_str(文档, 项, "content",
                                           消息->内容 ? 消息->内容 : "")) {
            return false;
        }
        if (!yyjson_mut_arr_add_val(数组, 项)) {
            return false;
        }
        if (消息->角色 == AG_ROLE_ASSISTANT) {
            for (size_t 调用索引 = 0; 调用索引 < 消息->工具调用数量;
                 调用索引++) {
                const ag_tool_call *调用 = &消息->工具调用[调用索引];
                yyjson_mut_val *调用项 = yyjson_mut_obj(文档);
                if (!调用项 ||
                    !yyjson_mut_obj_add_str(文档, 调用项, "type",
                                            "function_call") ||
                    !yyjson_mut_obj_add_str(文档, 调用项, "call_id",
                                            调用->标识 ? 调用->标识 : "") ||
                    !yyjson_mut_obj_add_str(文档, 调用项, "name",
                                            调用->名称 ? 调用->名称 : "") ||
                    !yyjson_mut_obj_add_str(文档, 调用项, "arguments",
                                            调用->参数 ? 调用->参数 : "{}") ||
                    !yyjson_mut_arr_add_val(数组, 调用项)) {
                    return false;
                }
            }
        }
    }
    return true;
}

static yyjson_mut_val *构建Responses工具数组(yyjson_mut_doc *文档,
                                           const ag_tool_spec *工具列表,
                                           size_t 工具数量)
{
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    if (!数组) {
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 工具数量; 索引++) {
        const ag_tool_spec *规格 = &工具列表[索引];
        if (!规格->名称) {
            continue;
        }
        yyjson_mut_val *参数 = NULL;
        if (规格->参数JSON && *规格->参数JSON) {
            yyjson_doc *模式 = yyjson_read(规格->参数JSON,
                                          strlen(规格->参数JSON), 0);
            if (模式) {
                参数 = yyjson_val_mut_copy(
                    文档, yyjson_doc_get_root(模式));
                yyjson_doc_free(模式);
            }
        }
        yyjson_mut_val *项 = yyjson_mut_obj(文档);
        if (!项 ||
            !yyjson_mut_obj_add_str(文档, 项, "type", "function") ||
            !yyjson_mut_obj_add_str(文档, 项, "name", 规格->名称) ||
            !yyjson_mut_obj_add_str(文档, 项, "description",
                                    规格->描述 ? 规格->描述 : "") ||
            (参数 && !yyjson_mut_obj_add_val(文档, 项, "parameters", 参数)) ||
            !yyjson_mut_arr_add_val(数组, 项)) {
            return NULL;
        }
    }
    return 数组;
}

static char *构建Responses请求JSON(const openai_state *状态,
                                  const ag_message_list *消息列表,
                                  const ag_tool_spec *工具列表,
                                  size_t 工具数量, size_t *输出长度,
                                  ag_error *错误)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_val *输入 = yyjson_mut_arr(文档);
    yyjson_mut_val *工具数组 = 工具数量
        ? 构建Responses工具数组(文档, 工具列表, 工具数量) : NULL;
    ag_buf 指令;
    初始化缓冲(&指令);
    bool 成功 = 根 && 输入;
    if (成功) {
        yyjson_mut_doc_set_root(文档, 根);
    }
    const ag_config *配置 = 状态->配置;
    const char *模型 = 配置 && 配置->模型 ? 配置->模型 : "deepseek-chat";
    if (成功) {
        成功 = yyjson_mut_obj_add_str(文档, 根, "model", 模型) &&
               yyjson_mut_obj_add_bool(文档, 根, "stream", false) &&
               yyjson_mut_obj_add_val(文档, 根, "input", 输入) &&
              构建Responses输入(文档, 输入, &指令, 状态, 消息列表);
    }
    if (成功 && 指令.长度) {
        成功 = yyjson_mut_obj_add_strcpy(文档, 根, "instructions",
                                         指令.数据);
    }
    if (成功 && 工具数组) {
        成功 = yyjson_mut_obj_add_val(文档, 根, "tools", 工具数组);
    }
    if (成功 && 配置 && 配置->最大令牌 > 0) {
        成功 = yyjson_mut_obj_add_int(文档, 根, "max_output_tokens",
                                      配置->最大令牌);
    }
    if (成功 && 配置 && 配置->温度 >= 0.0) {
        成功 = yyjson_mut_obj_add_real(文档, 根, "temperature", 配置->温度);
    }
    释放缓冲(&指令);
    size_t 长度 = 0;
    char *JSON = 成功
        ? yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度) : NULL;
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        设置错误(错误, AG_ERR_NOMEM, "cannot serialize Responses request");
        return NULL;
    }
    *输出长度 = 长度;
    return JSON;
}

static void 完成用量(stream_ctx *流){
    if (!流) {
        return;
    }
    流->完成时间 = (uint64_t)当前毫秒();
    if (流->开始时间 > 0 && 流->完成时间 >= 流->开始时间) {
        流->用量.总时长毫秒 =
            (int64_t)(流->完成时间 - 流->开始时间);
    }
    uint64_t 首令牌基准 = 流->开始时间;
    if (流->发送完成时间 >= 流->开始时间 && 流->发送完成时间 > 0) {
        流->用量.传输毫秒 =
            (int64_t)(流->发送完成时间 - 流->开始时间);
        首令牌基准 = 流->发送完成时间;
    }
    if (流->首令牌时间 >= 首令牌基准 && 流->首令牌时间 > 0) {
        流->用量.首令牌毫秒 =
            (int64_t)(流->首令牌时间 - 首令牌基准);
        流->用量.生成毫秒 =
            (int64_t)(流->完成时间 - 流->首令牌时间);
    } else {
        流->用量.生成毫秒 = 流->用量.总时长毫秒;
    }
    if (!流->用量.输出精确 || 流->用量.输出令牌 <= 0) {
        int64_t 估算 = 估算文本令牌(流->文本.数据, 流->文本.长度) +
                       估算文本令牌(流->推理.数据, 流->推理.长度);
        for (size_t 索引 = 0; 索引 < 流->工具数量; 索引++) {
            const tool_acc *工具 = &流->工具列表[索引];
            估算 += 估算文本令牌(工具->名称.数据, 工具->名称.长度);
            估算 += 估算文本令牌(工具->参数.数据, 工具->参数.长度);
        }
        流->用量.输出令牌 = 估算;
        流->用量.输出精确 = false;
    }
    流->用量.有效 = 流->用量.输入令牌 > 0 ||
                     流->用量.输出令牌 > 0;
    if (流->接收器 && 流->接收器->用量回调 && 流->用量.有效) {
        流->接收器->用量回调(流->接收器->用户, &流->用量);
    }
}

static void 释放流上下文(stream_ctx *上下文)
{
    if (!上下文) {
        return;
    }
    释放缓冲(&上下文->文本);
    释放缓冲(&上下文->推理);
    for (size_t 索引 = 0; 索引 < 上下文->工具数量; 索引++) {
        free(上下文->工具列表[索引].标识);
        释放缓冲(&上下文->工具列表[索引].名称);
        释放缓冲(&上下文->工具列表[索引].参数);
    }
    free(上下文->工具列表);
    free(上下文->结束原因);
    free(上下文->错误消息);
}

static tool_acc *取工具累加器(stream_ctx *上下文, size_t 序号)
{
    if (序号 >= 上下文->工具容量) {
        size_t 容量 = 上下文->工具容量 ? 上下文->工具容量 : 4;
        while (容量 <= 序号) {
            容量 *= 2;
        }
        tool_acc *工具列表 = 重新分配内存(上下文->工具列表, 容量 * sizeof(tool_acc));
        if (!工具列表) {
            return NULL;
        }
        for (size_t 索引 = 上下文->工具容量; 索引 < 容量; 索引++) {
            memset(&工具列表[索引], 0, sizeof(工具列表[索引]));
            初始化缓冲(&工具列表[索引].名称);
            初始化缓冲(&工具列表[索引].参数);
        }
        上下文->工具列表 = 工具列表;
        上下文->工具容量 = 容量;
    }
    if (序号 + 1 > 上下文->工具数量) {
        上下文->工具数量 = 序号 + 1;
    }
    return &上下文->工具列表[序号];
}

static void 设置流错误(stream_ctx *上下文, const char *消息)
{
    if (!上下文->错误消息) {
        上下文->错误消息 = 复制文本(消息 ? 消息 : "provider error");
    }
}

static void 解析工具增量(stream_ctx *上下文, yyjson_val *工具调用值)
{
    if (!yyjson_is_obj(工具调用值)) {
        return;
    }
    yyjson_val *索引值 = yyjson_obj_get(工具调用值, "index");
    size_t 序号 = 上下文->最近工具序号;
    if (索引值 && yyjson_is_int(索引值)) {
        int64_t 数量 = yyjson_get_sint(索引值);
        if (数量 >= 0 && 数量 < 1024) {
            序号 = (size_t)数量;
            上下文->最近工具序号 = 序号;
        }
    }
    tool_acc *累积项 = 取工具累加器(上下文, 序号);
    if (!累积项) {
        设置流错误(上下文, "out of memory");
        return;
    }
    yyjson_val *标识 = yyjson_obj_get(工具调用值, "id");
    if (标识 && yyjson_is_str(标识)) {
        const char *字符串 = yyjson_get_str(标识);
        char *副本 = 复制文本(字符串 ? 字符串 : "");
        if (副本) {
            free(累积项->标识);
            累积项->标识 = 副本;
        }
    }
    yyjson_val *函数 = yyjson_obj_get(工具调用值, "function");
    if (!函数 || !yyjson_is_obj(函数)) {
        return;
    }
    yyjson_val *名称 = yyjson_obj_get(函数, "name");
    if (名称 && yyjson_is_str(名称)) {
        const char *字符串 = yyjson_get_str(名称);
        if (字符串 && *字符串) {
            缓冲追加字符串(&累积项->名称, 字符串);
        }
    }
    yyjson_val *参数 = yyjson_obj_get(函数, "arguments");
    if (参数 && yyjson_is_str(参数)) {
        const char *字符串 = yyjson_get_str(参数);
        if (字符串 && *字符串) {
            缓冲追加字符串(&累积项->参数, 字符串);
            记录首令牌(上下文);
            if (上下文->接收器 && 上下文->接收器->工具参数回调) {
                上下文->接收器->工具参数回调(上下文->接收器->用户, 序号, 字符串);
            }
        }
    }
    if (!累积项->已开始 && 累积项->名称.长度 > 0) {
        累积项->已开始 = true;
        if (上下文->接收器 && 上下文->接收器->工具开始回调) {
            上下文->接收器->工具开始回调(上下文->接收器->用户, 序号, 累积项->标识,
                                     累积项->名称.数据 ? 累积项->名称.数据 : "");
        }
    }
}

static void 处理SSE数据(void *用户, char *数据, size_t 长度)
{
    http_ctx *HTTP上下文 = (http_ctx *)用户;
    stream_ctx *上下文 = HTTP上下文->流;
    if (!数据 || 长度 == 0 || 上下文->已完成 || 上下文->错误消息) {
        return;
    }
    if (长度 == 5 && memcmp(数据, "[DONE]", 5) == 0) {
        上下文->已完成 = true;
        return;
    }

    /* SSE 缓冲只保证 NUL 结尾，没有 YYJSON_PADDING_SIZE 的额外空间；
     * INSITU 会让解析器读写到缓冲区末尾之后，必须用普通模式。 */
    yyjson_doc *文档 = yyjson_read_opts(数据, 长度, YYJSON_READ_NOFLAG,
                                        NULL, NULL);
    if (!文档) {
        return; /* keep-alive or a provider comment */
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (!yyjson_is_obj(根)) {
        yyjson_doc_free(文档);
        return;
    }
    yyjson_val *错误 = yyjson_obj_get(根, "error");
    if (错误) {
        const char *消息 = NULL;
        if (yyjson_is_obj(错误)) {
            yyjson_val *后缀长度 = yyjson_obj_get(错误, "message");
            if (后缀长度 && yyjson_is_str(后缀长度)) {
                消息 = yyjson_get_str(后缀长度);
            }
        } else if (yyjson_is_str(错误)) {
            消息 = yyjson_get_str(错误);
        }
        设置流错误(上下文, 消息 ? 消息 : "provider returned an error");
        yyjson_doc_free(文档);
        HTTP上下文->失败 = true;
        return;
    }

    yyjson_val *选项列表 = yyjson_obj_get(根, "choices");
    解析用量(上下文, 根);
    if (!yyjson_is_arr(选项列表) || yyjson_arr_size(选项列表) == 0) {
        yyjson_doc_free(文档);
        return;
    }
    yyjson_val *选项 = yyjson_arr_get(选项列表, 0);
    yyjson_val *增量 = yyjson_obj_get(选项, "delta");
    if (yyjson_is_obj(增量)) {
        yyjson_val *内容 = yyjson_obj_get(增量, "content");
        if (内容 && yyjson_is_str(内容)) {
            const char *字符串 = yyjson_get_str(内容);
            if (字符串 && *字符串) {
                缓冲追加字符串(&上下文->文本, 字符串);
                记录首令牌(上下文);
                if (上下文->接收器 && 上下文->接收器->文本回调) {
                    上下文->接收器->文本回调(上下文->接收器->用户, 字符串);
                }
            }
        }
        yyjson_val *推理 = yyjson_obj_get(增量, "reasoning_content");
        if (!推理) {
            推理 = yyjson_obj_get(增量, "reasoning");
        }
        if (推理 && yyjson_is_str(推理)) {
            const char *字符串 = yyjson_get_str(推理);
            if (字符串 && *字符串) {
                缓冲追加字符串(&上下文->推理, 字符串);
                记录首令牌(上下文);
                if (上下文->接收器 && 上下文->接收器->推理回调) {
                    上下文->接收器->推理回调(上下文->接收器->用户, 字符串);
                }
            }
        }
        yyjson_val *工具调用 = yyjson_obj_get(增量, "tool_calls");
        if (yyjson_is_arr(工具调用)) {
            size_t 数量 = yyjson_arr_size(工具调用);
            for (size_t 索引 = 0; 索引 < 数量; 索引++) {
                解析工具增量(上下文, yyjson_arr_get(工具调用, 索引));
            }
        }
    }
    yyjson_val *结束项 = yyjson_obj_get(选项, "finish_reason");
    if (结束项 && yyjson_is_str(结束项)) {
        const char *字符串 = yyjson_get_str(结束项);
        if (字符串 && *字符串) {
            free(上下文->结束原因);
            上下文->结束原因 = 复制文本(字符串);
        }
    }
    yyjson_doc_free(文档);
}

static void 收到状态(void *用户, int 状态)
{
    http_ctx *HTTP上下文 = (http_ctx *)用户;
    HTTP上下文->状态 = 状态;
}

static bool 收到响应体(void *用户, const char *数据, size_t 长度)
{
    http_ctx *HTTP上下文 = (http_ctx *)用户;
    if (HTTP上下文->状态 >= 200 && HTTP上下文->状态 < 300) {
        bool 首块 = !HTTP上下文->已收到响应体;
        HTTP上下文->已收到响应体 = true;
        size_t 首个 = 0;
        while (首个 < 长度 && (数据[首个] == ' ' || 数据[首个] == '\t' ||
                               数据[首个] == '\r' || 数据[首个] == '\n')) {
            首个++;
        }
        /* 只在第一块响应体上判断非 SSE JSON；网络分块可能从 data: 后面的
         * JSON 开始，按每块首字符判断会误伤正常 SSE。 */
        if (首块 && 首个 < 长度 &&
            (数据[首个] == '{' || 数据[首个] == '[')) {
            char 错误文本[512];
            int 预览 = (int)AG_MIN(长度, (size_t)400);
            snprintf(错误文本, sizeof(错误文本),
                     "non-SSE response: %.*s", 预览, 数据);
            设置流错误(HTTP上下文->流, 错误文本);
            HTTP上下文->失败 = true;
            return false;
        }
        if (!SSE输入(&HTTP上下文->SSE, 数据, 长度, 处理SSE数据, HTTP上下文)) {
            HTTP上下文->失败 = true;
            if (!HTTP上下文->流->错误消息) {
                设置流错误(HTTP上下文->流, "invalid event stream");
            }
            return false;
        }
        if (HTTP上下文->流->已完成 || HTTP上下文->失败 ||
            HTTP上下文->流->错误消息) {
            return false;
        }
        return true;
    }
    if (HTTP上下文->错误正文.长度 < 32768) {
        size_t 剩余空间 = 32768 - HTTP上下文->错误正文.长度;
        缓冲追加(&HTTP上下文->错误正文, 数据, AG_MIN(剩余空间, 长度));
    }
    return true;
}

static bool 是否取消(void *用户)
{
    http_ctx *HTTP上下文 = (http_ctx *)用户;
    const ag_stream_sink *接收器 = HTTP上下文->流->接收器;
    return 接收器 && 接收器->取消检查 && 接收器->取消检查(接收器->用户);
}

static void 记录发送完成(void *用户)
{
    http_ctx *HTTP上下文 = (http_ctx *)用户;
    if (HTTP上下文 && HTTP上下文->流) {
        /* 重试时以最后一次成功写入为准。 */
        HTTP上下文->流->发送完成时间 = (uint64_t)当前毫秒();
    }
}

/* 从已收到的流式内容构建助手消息。正常完成和“已有部分输出但连接
 * 中断”共用；后者让 agent.react 拿到部分消息并自动续写。 */
static int 构建流式消息(stream_ctx *流, ag_message **助手,
                         ag_error *错误)
{
    *助手 = NULL;
    ag_message *消息 = 分配清零内存(1, sizeof(*消息));
    if (!消息) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    初始化消息(消息);
    消息->角色 = AG_ROLE_ASSISTANT;
    /* OpenAI 风格：只有 finish_reason=stop 才是模型自然收尾。
     * [DONE] 只表示 SSE 传输结束；没有 finish_reason 说明服务端没有
     * 明确自然结束，必须按未完成处理，交给 Agent 自动续写或报错。 */
    消息->模型结束 = 流->结束原因 && strcmp(流->结束原因, "stop") == 0;
    消息->内容 = 复制文本(流->文本.数据 ? 流->文本.数据 : "");
    if (!消息->内容) {
        goto 失败;
    }
    if (流->推理.长度) {
        消息->推理 = 复制文本(流->推理.数据);
        if (!消息->推理) {
            goto 失败;
        }
    }
    for (size_t 索引 = 0; 索引 < 流->工具数量; 索引++) {
        tool_acc *累积项 = &流->工具列表[索引];
        if (!累积项->名称.长度) {
            continue;
        }
        char 标识缓冲[64];
        if (!累积项->标识) {
            snprintf(标识缓冲, sizeof(标识缓冲), "call_%llu_%zu",
                     (unsigned long long)当前毫秒(), 索引);
        }
        ag_tool_call *调用 = 消息添加工具调用(
            消息, 累积项->标识 ? 累积项->标识 : 标识缓冲,
            累积项->名称.数据 ? 累积项->名称.数据 : "",
            累积项->参数.长度 ? 累积项->参数.数据 : "{}");
        if (!调用) {
            goto 失败;
        }
    }
    完成用量(流);
    *助手 = 消息;
    return AG_OK;

失败:
    释放消息(消息);
    free(消息);
    设置错误(错误, AG_ERR_NOMEM, "out of memory");
    return AG_ERR_NOMEM;
}

typedef struct responses_http_ctx {
    ag_buf 正文;
    int 状态;
    const ag_stream_sink *接收器;
} responses_http_ctx;

static bool Responses取消检查(void *用户)
{
    responses_http_ctx *上下文 = (responses_http_ctx *)用户;
    return 上下文 && 上下文->接收器 && 上下文->接收器->取消检查 &&
           上下文->接收器->取消检查(上下文->接收器->用户);
}

static void Responses状态回调(void *用户, int 状态)
{
    ((responses_http_ctx *)用户)->状态 = 状态;
}

static bool Responses正文回调(void *用户, const char *数据, size_t 长度)
{
    responses_http_ctx *上下文 = (responses_http_ctx *)用户;
    return 缓冲追加(&上下文->正文, 数据, 长度);
}

static int 执行Responses请求(void *用户状态,
                             const ag_message_list *消息列表,
                             const ag_tool_spec *工具列表, size_t 工具数量,
                             const ag_stream_sink *接收器,
                             ag_message **助手, ag_error *错误)
{
    openai_state *状态 = (openai_state *)用户状态;
    size_t 正文长度 = 0;
    char *正文 = 构建Responses请求JSON(状态, 消息列表, 工具列表,
                                     工具数量, &正文长度, 错误);
    if (!正文) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_NOMEM;
    }
    const ag_config *配置 = 状态->配置;
    const char *基础地址 = 配置 && 配置->基础地址
                               ? 配置->基础地址 : "https://api.deepseek.com/v1";
    ag_buf 地址;
    初始化缓冲(&地址);
    if (!拼接Responses地址(&地址, 基础地址)) {
        free(正文);
        释放缓冲(&地址);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    char 认证[2048];
    snprintf(认证, sizeof(认证), "Bearer %s",
             配置 && 配置->接口密钥 ? 配置->接口密钥 : "");
    const char *头名称[] = {"Content-Type", "Accept", "Authorization"};
    const char *头值[] = {"application/json", "application/json", 认证};
    responses_http_ctx HTTP;
    memset(&HTTP, 0, sizeof(HTTP));
    HTTP.接收器 = 接收器;
    初始化缓冲(&HTTP.正文);
    ag_http_request 请求 = {
        .方法 = "POST",
        .地址 = 地址.数据,
        .头名称 = 头名称,
        .头值 = 头值,
        .头数量 = AG_ARRAY_LEN(头名称),
        .正文 = 正文,
        .正文长度 = 正文长度,
    };
    ag_http_sink 接收 = {
        .用户 = &HTTP,
        .状态回调 = Responses状态回调,
        .正文回调 = Responses正文回调,
        .取消检查 = Responses取消检查,
    };
    int 结果码 = 执行HTTP请求(&请求, &接收, 配置 ? 配置->证书包 : NULL,
                              错误);
    free(正文);
    释放缓冲(&地址);
    if (结果码 == AG_ERR_CANCELLED) {
        释放缓冲(&HTTP.正文);
        return AG_ERR_CANCELLED;
    }
    if (结果码 != AG_OK) {
        释放缓冲(&HTTP.正文);
        return 结果码;
    }
    if (HTTP.状态 < 200 || HTTP.状态 >= 300) {
        设置错误(错误, AGENT_ERR_HTTP, "HTTP %d: %s", HTTP.状态,
                HTTP.正文.长度 ? HTTP.正文.数据 : "(empty response)");
        释放缓冲(&HTTP.正文);
        return AGENT_ERR_HTTP;
    }
    yyjson_doc *文档 = HTTP.正文.长度
        ? yyjson_read(HTTP.正文.数据, HTTP.正文.长度, 0) : NULL;
    释放缓冲(&HTTP.正文);
    if (!文档) {
        设置错误(错误, AGENT_ERR_PROVIDER, "invalid Responses JSON");
        return AGENT_ERR_PROVIDER;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *错误值 = yyjson_obj_get(根, "error");
    if (yyjson_is_obj(错误值)) {
        const char *消息 = yyjson_get_str(yyjson_obj_get(错误值, "message"));
        设置错误(错误, AGENT_ERR_PROVIDER, "%s",
                消息 && *消息 ? 消息 : "Responses API error");
        yyjson_doc_free(文档);
        return AGENT_ERR_PROVIDER;
    }
    ag_message *消息 = calloc(1, sizeof(*消息));
    if (!消息) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        yyjson_doc_free(文档);
        return AG_ERR_NOMEM;
    }
    初始化消息(消息);
    消息->角色 = AG_ROLE_ASSISTANT;
    ag_buf 文本;
    初始化缓冲(&文本);
    yyjson_val *输出 = yyjson_obj_get(根, "output");
    if (yyjson_is_arr(输出)) {
        size_t 数量 = yyjson_arr_size(输出);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_val *项 = yyjson_arr_get(输出, 索引);
            const char *类型 = yyjson_get_str(yyjson_obj_get(项, "type"));
            if (!类型) {
                continue;
            }
            if (strcmp(类型, "message") == 0) {
                yyjson_val *内容 = yyjson_obj_get(项, "content");
                if (yyjson_is_arr(内容)) {
                    size_t 块数 = yyjson_arr_size(内容);
                    for (size_t 块 = 0; 块 < 块数; 块++) {
                        yyjson_val *块值 = yyjson_arr_get(内容, 块);
                        const char *块类型 =
                            yyjson_get_str(yyjson_obj_get(块值, "type"));
                        const char *文本值 =
                            yyjson_get_str(yyjson_obj_get(块值, "text"));
                        if (文本值 && (!块类型 ||
                            strcmp(块类型, "output_text") == 0 ||
                            strcmp(块类型, "text") == 0)) {
                            缓冲追加字符串(&文本, 文本值);
                        }
                    }
                }
            } else if (strcmp(类型, "function_call") == 0) {
                const char *标识 =
                    yyjson_get_str(yyjson_obj_get(项, "call_id"));
                const char *名称 =
                    yyjson_get_str(yyjson_obj_get(项, "name"));
                const char *参数 =
                    yyjson_get_str(yyjson_obj_get(项, "arguments"));
                if (名称 && *名称) {
                    消息添加工具调用(消息, 标识 ? 标识 : "",
                                     名称, 参数 ? 参数 : "{}");
                }
            }
        }
    }
    消息->内容 = 复制文本(文本.数据 ? 文本.数据 : "");
    释放缓冲(&文本);
    if (!消息->内容) {
        释放消息(消息);
        free(消息);
        yyjson_doc_free(文档);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    消息->模型结束 = true;
    stream_ctx 用量流;
    memset(&用量流, 0, sizeof(用量流));
    解析用量(&用量流, 根);
    完成用量(&用量流);
    消息->用量 = 用量流.用量;
    消息->有用量 = true;
    yyjson_doc_free(文档);
    *助手 = 消息;
    if (接收器 && 接收器->取消检查 &&
        接收器->取消检查(接收器->用户)) {
        设置错误(错误, AG_ERR_CANCELLED, "cancelled");
        return AG_ERR_CANCELLED;
    }
    return AG_OK;
}

static int 执行Provider请求(void *用户状态, const ag_message_list *消息列表,
                             const ag_tool_spec *工具列表, size_t 工具数量,
                             const ag_stream_sink *接收器, ag_message **助手,
                             ag_error *错误)
{
    openai_state *状态 = (openai_state *)用户状态;
    if (!状态 || !消息列表 || !助手) {
        设置错误(错误, AG_ERR_INVALID, "invalid provider request");
        return AG_ERR_INVALID;
    }
    *助手 = NULL;
    if (接收器 && 接收器->取消检查 && 接收器->取消检查(接收器->用户)) {
        设置错误(错误, AG_ERR_CANCELLED, "cancelled");
        return AG_ERR_CANCELLED;
    }

    size_t 正文长度 = 0;
    char *正文 = 构建请求JSON(状态, 消息列表, 工具列表, 工具数量, &正文长度, 错误);
    if (!正文) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_NOMEM;
    }

    const ag_config *配置 = 状态->配置;
    const char *基础地址 = 配置 && 配置->基础地址
                               ? 配置->基础地址
                               : "https://api.deepseek.com/v1";
    ag_buf 地址;
    初始化缓冲(&地址);
    if (!拼接接口地址(&地址, 基础地址)) {
        free(正文);
        释放缓冲(&地址);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }

    char 认证[2048];
    const char *接口密钥 = 配置 && 配置->接口密钥 ? 配置->接口密钥 : "";
    snprintf(认证, sizeof(认证), "Bearer %s", 接口密钥);
    const char *头名称[] = {
        "Content-Type",
        "Accept",
        "Authorization",
    };
    const char *头值[] = {
        "application/json",
        "text/event-stream",
        认证,
    };

    stream_ctx 流;
    memset(&流, 0, sizeof(流));
    流.接收器 = 接收器;
    初始化缓冲(&流.文本);
    初始化缓冲(&流.推理);
    初始化用量(&流.用量);

    http_ctx HTTP上下文;
    memset(&HTTP上下文, 0, sizeof(HTTP上下文));
    HTTP上下文.流 = &流;
    初始化缓冲(&HTTP上下文.错误正文);
    初始化SSE(&HTTP上下文.SSE);

    ag_http_request 请求 = {
        .方法 = "POST",
        .地址 = 地址.数据,
        .头名称 = 头名称,
        .头值 = 头值,
        .头数量 = AG_ARRAY_LEN(头名称),
        .正文 = 正文,
        .正文长度 = 正文长度,
    };
    ag_http_sink HTTP接收器 = {
        .用户 = &HTTP上下文,
        .状态回调 = 收到状态,
        .正文回调 = 收到响应体,
        .发送完成回调 = 记录发送完成,
        .取消检查 = 是否取消,
    };

    const char *证书包 = 配置 ? 配置->证书包 : NULL;
    流.开始时间 = (uint64_t)当前毫秒();
    int 结果码 = 执行HTTP请求(&请求, &HTTP接收器, 证书包, 错误);
    if (结果码 == AG_OK) {
        完成SSE(&HTTP上下文.SSE, 处理SSE数据, &HTTP上下文);
    }
    free(正文);
    释放缓冲(&地址);

    if (结果码 == AG_ERR_CANCELLED || (接收器 && 接收器->取消检查 &&
                                   接收器->取消检查(接收器->用户))) {
        设置错误(错误, AG_ERR_CANCELLED, "cancelled");
        释放流上下文(&流);
        释放缓冲(&HTTP上下文.错误正文);
        释放SSE(&HTTP上下文.SSE);
        return AG_ERR_CANCELLED;
    }
    if (流.错误消息) {
        设置错误(错误, AGENT_ERR_PROVIDER, "%s", 流.错误消息);
        释放流上下文(&流);
        释放缓冲(&HTTP上下文.错误正文);
        释放SSE(&HTTP上下文.SSE);
        return AGENT_ERR_PROVIDER;
    }
    if (结果码 != AG_OK) {
        if (结果码 == AG_ERR_IO &&
            (流.文本.长度 || 流.推理.长度 || 流.工具数量 > 0)) {
            /* 已经流式输出过内容时，把部分消息交给 agent.react 自动续写。 */
            ag_error 构建错误;
            清空错误(&构建错误);
            (void)构建流式消息(&流, 助手, &构建错误);
        }
        释放流上下文(&流);
        释放缓冲(&HTTP上下文.错误正文);
        释放SSE(&HTTP上下文.SSE);
        return 结果码;
    }
    if (HTTP上下文.状态 < 200 || HTTP上下文.状态 >= 300) {
        bool 路由不存在 = HTTP上下文.状态 == 404 &&
            HTTP上下文.错误正文.长度 &&
            strstr(HTTP上下文.错误正文.数据, "route not found") != NULL;
        if (路由不存在) {
            释放流上下文(&流);
            释放缓冲(&HTTP上下文.错误正文);
            释放SSE(&HTTP上下文.SSE);
            return 执行Responses请求(用户状态, 消息列表, 工具列表,
                                     工具数量, 接收器, 助手, 错误);
        }
        设置错误(错误, AGENT_ERR_HTTP, "HTTP %d: %s", HTTP上下文.状态,
                     HTTP上下文.错误正文.长度 ? HTTP上下文.错误正文.数据 : "(empty response)");
        释放流上下文(&流);
        释放缓冲(&HTTP上下文.错误正文);
        释放SSE(&HTTP上下文.SSE);
        return AGENT_ERR_HTTP;
    }
    if (!流.已完成 && !流.结束原因) {
        /* SSE 没有 [DONE]/finish_reason 就结束，本质是连接级中断；
         * 分类为 IO 错误，已有部分输出时走自动续写而不是直接失败。 */
        if (流.文本.长度 || 流.推理.长度 || 流.工具数量 > 0) {
            ag_error 构建错误;
            清空错误(&构建错误);
            (void)构建流式消息(&流, 助手, &构建错误);
        }
        设置错误(错误, AG_ERR_IO, "event stream ended unexpectedly");
        释放流上下文(&流);
        释放缓冲(&HTTP上下文.错误正文);
        释放SSE(&HTTP上下文.SSE);
        return AG_ERR_IO;
    }

    int 构建码 = 构建流式消息(&流, 助手, 错误);
    if (构建码 != AG_OK) {
        释放流上下文(&流);
        释放缓冲(&HTTP上下文.错误正文);
        释放SSE(&HTTP上下文.SSE);
        return 构建码;
    }
    释放流上下文(&流);
    释放缓冲(&HTTP上下文.错误正文);
    释放SSE(&HTTP上下文.SSE);
    return AG_OK;
}

static ag_context OpenAI插件上下文;

ag_provider *创建OpenAI提供者(const ag_config *配置, ag_error *错误)
{
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "missing provider configuration");
        return NULL;
    }
    openai_state *状态 = 分配清零内存(1, sizeof(*状态));
    ag_provider *提供者 = 分配清零内存(1, sizeof(*提供者));
    if (!状态 || !提供者) {
        free(状态);
        free(提供者);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    状态->配置 = 配置;
    状态->工作区 = 复制文本(运行时工作区或插件(OpenAI插件上下文));
    if (!状态->工作区) {
        free(状态);
        free(提供者);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    提供者->ABI版本 = AG_PROVIDER_ABI_VERSION;
    提供者->状态 = 状态;
    提供者->完成 = 执行Provider请求;
    提供者->销毁 = 销毁Provider状态;
    提供者->设置配置 = 更新OpenAI配置;
    return 提供者;
}

/* ------------------------------------------------------------------------- */
/* Provider 插件                                                             */
/* ------------------------------------------------------------------------- */

static ag_provider *创建OpenAI实例(const ag_config *配置, ag_error *错误)
{
    return 创建OpenAI提供者(配置, 错误);
}

static ag_context OpenAI插件上下文 = 0;

static void 清除OpenAI插件上下文(void *用户)
{
    if (OpenAI插件上下文 == (ag_context)(uintptr_t)用户) {
        OpenAI插件上下文 = 0;
    }
}

static int 应用提供者插件(ag_context 上下文, const char *配置JSON,
                          ag_error *错误)
{
    (void)配置JSON;
    OpenAI插件上下文 = 上下文;
    int 结果码 = 添加上下文清理(上下文, 清除OpenAI插件上下文,
                                 (void *)(uintptr_t)上下文, 错误);
    if (结果码 != AG_OK) {
        OpenAI插件上下文 = 0;
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    结果码 = 添加上下文提供者(域, "openai", 创建OpenAI实例, 错误);
    if (结果码 != AG_OK) {
        释放代理域(域);
        return 结果码;
    }
    结果码 = 添加上下文提供者(域, "deepseek", 创建OpenAI实例, 错误);
    释放代理域(域);
    return 结果码;
}

const ag_plugin_v2 ag_plugin_provider_openai = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "provider.openai",
    .名称 = "OpenAI-compatible provider",
    .版本 = "2.0.0",
    .描述 = "HTTPS/SSE streaming provider for OpenAI-compatible APIs.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .应用 = 应用提供者插件,
};
