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

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ANTHROPIC_DEFAULT_BASE "https://api.anthropic.com"
#define ANTHROPIC_DEFAULT_MODEL "claude-3-5-sonnet-latest"
#define ANTHROPIC_DEFAULT_MAX_TOKENS 1024
#define ANTHROPIC_VERSION "2023-06-01"

typedef struct anthropic_state {
    const ag_config *配置;
    char *工作区;
} anthropic_state;

static void 更新Anthropic配置(void *用户, const ag_config *配置)
{
    anthropic_state *状态 = (anthropic_state *)用户;
    if (状态) {
        状态->配置 = 配置;
    }
}

typedef struct tool_acc {
    int64_t 块索引;
    char *标识;
    char *名称;
    ag_buf 参数;
    bool 已开始;
} tool_acc;

typedef struct stream_ctx {
    const ag_stream_sink *接收器;
    ag_buf 文本;
    ag_buf 推理;
    ag_buf 推理签名;
    tool_acc *工具列表;
    size_t 工具数量;
    size_t 工具容量;
    char *结束原因;
    char *错误消息;
    ag_usage 用量;
    uint64_t 开始时间;
    uint64_t 发送完成时间;
    uint64_t 首令牌时间;
    uint64_t 完成时间;
    bool 已完成;
    bool 收到消息开始;
    bool 错误标志;
    bool 见缓存字段;
    /* 完成用量 会把缓存令牌合并进输入令牌；断流路径会从"构建部分消息"和
     * "错误返回"两处调用它，必须只结算一次，否则输入令牌虚高。 */
    bool 用量已完成;
    /* 一次响应里出现多个 thinking 块时，单个消息结构无法保存每块的签名；
     * 保留文本用于展示，但回传时丢弃 thinking，避免 invalid signature。 */
    bool 多推理块;
} stream_ctx;

typedef struct http_ctx {
    stream_ctx *流;
    ag_sse SSE;
    ag_buf 错误正文;
    int 状态;
    bool 失败;
    bool 已收到响应体;
} http_ctx;

ag_provider *创建Anthropic提供者(const ag_config *配置, ag_error *错误);

static bool 替换文本(char **目标, const char *源)
{
    char *副本 = 复制文本(源 ? 源 : "");
    if (!副本) {
        return false;
    }
    free(*目标);
    *目标 = 副本;
    return true;
}

static const char *取字符串字段(yyjson_val *对象, const char *字段)
{
    yyjson_val *值 = yyjson_obj_get(对象, 字段);
    if (!值 || !yyjson_is_str(值)) {
        return NULL;
    }
    return yyjson_get_str(值);
}

static bool 取整数字段(yyjson_val *对象, const char *字段, int64_t *输出)
{
    yyjson_val *值 = yyjson_obj_get(对象, 字段);
    if (!值 || !yyjson_is_int(值)) {
        return false;
    }
    *输出 = yyjson_get_sint(值);
    return true;
}

static void 记录首令牌(stream_ctx *上下文)
{
    if (上下文 && 上下文->首令牌时间 == 0) {
        上下文->首令牌时间 = (uint64_t)当前毫秒();
    }
}

static void 解析用量对象(stream_ctx *上下文, yyjson_val *用量值)
{
    if (!上下文 || !yyjson_is_obj(用量值)) {
        return;
    }
    int64_t 数量 = 0;
    if (取整数字段(用量值, "input_tokens", &数量) && 数量 >= 0) {
        上下文->用量.输入令牌 = 数量;
        上下文->用量.输入精确 = true;
    }
    if (取整数字段(用量值, "output_tokens", &数量) && 数量 >= 0) {
        上下文->用量.输出令牌 = 数量;
        上下文->用量.输出精确 = true;
    }
    if (取整数字段(用量值, "cache_creation_input_tokens", &数量) &&
        数量 >= 0) {
        上下文->用量.缓存写入令牌 = 数量;
        上下文->见缓存字段 = true;
    }
    if (取整数字段(用量值, "cache_read_input_tokens", &数量) &&
        数量 >= 0) {
        上下文->用量.缓存读取令牌 = 数量;
        上下文->见缓存字段 = true;
    }
    if (上下文->用量.输入令牌 > 0 || 上下文->用量.输出令牌 > 0) {
        上下文->用量.有效 = true;
    }
}

/* 将外部 JSON 文本解析为可变文档中的对象；非法内容回退为空对象。 */
static yyjson_mut_val *解析JSON对象(yyjson_mut_doc *文档, const char *JSON)
{
    if (!JSON || !*JSON) {
        return yyjson_mut_obj(文档);
    }
    yyjson_doc *只读 = yyjson_read_opts((char *)JSON, strlen(JSON),
                                        YYJSON_READ_NOFLAG, NULL, NULL);
    if (!只读) {
        return yyjson_mut_obj(文档);
    }
    yyjson_val *根 = yyjson_doc_get_root(只读);
    if (!yyjson_is_obj(根)) {
        yyjson_doc_free(只读);
        return yyjson_mut_obj(文档);
    }
    yyjson_mut_val *副本 = yyjson_val_mut_copy(文档, 根);
    yyjson_doc_free(只读);
    return 副本;
}

static yyjson_mut_val *解析工具模式(yyjson_mut_doc *文档, const char *参数JSON)
{
    yyjson_mut_val *模式 = 解析JSON对象(文档, 参数JSON);
    if (!模式) {
        return NULL;
    }
    if (yyjson_mut_obj_size(模式) == 0 &&
        !yyjson_mut_obj_add_str(文档, 模式, "type", "object")) {
        return NULL;
    }
    return 模式;
}

static bool 追加文本块(yyjson_mut_doc *文档, yyjson_mut_val *内容,
                       const char *文本)
{
    if (!文本 || !*文本) {
        return true;
    }
    yyjson_mut_val *块 = yyjson_mut_arr_add_obj(文档, 内容);
    if (!块) {
        return false;
    }
    return yyjson_mut_obj_add_str(文档, 块, "type", "text") &&
           yyjson_mut_obj_add_str(文档, 块, "text", 文本);
}

static bool 追加思考块(yyjson_mut_doc *文档, yyjson_mut_val *内容,
                       const char *推理, const char *签名)
{
    if (!推理 || !*推理) {
        return true;
    }
    yyjson_mut_val *块 = yyjson_mut_arr_add_obj(文档, 内容);
    if (!块 ||
        !yyjson_mut_obj_add_str(文档, 块, "type", "thinking") ||
        !yyjson_mut_obj_add_str(文档, 块, "thinking", 推理)) {
        return false;
    }
    if (签名 && *签名 &&
        !yyjson_mut_obj_add_str(文档, 块, "signature", 签名)) {
        return false;
    }
    return true;
}

static bool 追加工具使用块(yyjson_mut_doc *文档, yyjson_mut_val *内容,
                           const ag_tool_call *调用)
{
    yyjson_mut_val *块 = yyjson_mut_arr_add_obj(文档, 内容);
    if (!块) {
        return false;
    }
    yyjson_mut_val *输入 = 解析JSON对象(文档, 调用->参数);
    if (!输入) {
        return false;
    }
    return yyjson_mut_obj_add_str(文档, 块, "type", "tool_use") &&
           yyjson_mut_obj_add_str(文档, 块, "id",
                                 调用->标识 ? 调用->标识 : "") &&
           yyjson_mut_obj_add_str(文档, 块, "name",
                                 调用->名称 ? 调用->名称 : "") &&
           yyjson_mut_obj_add_val(文档, 块, "input", 输入);
}

static bool 追加工具结果块(yyjson_mut_doc *文档, yyjson_mut_val *内容,
                           const ag_message *消息)
{
    yyjson_mut_val *块 = yyjson_mut_arr_add_obj(文档, 内容);
    if (!块) {
        return false;
    }
    return yyjson_mut_obj_add_str(文档, 块, "type", "tool_result") &&
           yyjson_mut_obj_add_str(文档, 块, "tool_use_id",
                                 消息->工具调用标识 ? 消息->工具调用标识 : "") &&
           yyjson_mut_obj_add_str(文档, 块, "content",
                                 消息->内容 ? 消息->内容 : "");
}

typedef struct message_builder {
    yyjson_mut_doc *文档;
    yyjson_mut_val *数组;
    const char *上一个角色;
    yyjson_mut_val *上一个内容;
} message_builder;

/* 连续同角色消息合并为一个 content 数组，符合 Anthropic 的轮次语义。 */
static yyjson_mut_val *取内容数组(message_builder *构建器, const char *角色)
{
    if (!构建器->上一个内容 ||
        strcmp(构建器->上一个角色, 角色) != 0) {
        yyjson_mut_val *对象 = yyjson_mut_arr_add_obj(构建器->文档, 构建器->数组);
        yyjson_mut_val *内容 = yyjson_mut_arr(构建器->文档);
        if (!对象 || !内容 ||
            !yyjson_mut_obj_add_str(构建器->文档, 对象, "role", 角色) ||
            !yyjson_mut_obj_add_val(构建器->文档, 对象, "content", 内容)) {
            return NULL;
        }
        构建器->上一个角色 = 角色;
        构建器->上一个内容 = 内容;
    }
    return 构建器->上一个内容;
}

static const char *附件文件名(const char *路径)
{
    if (!路径 || !*路径) {
        return "attachment";
    }
    const char *斜杠 = strrchr(路径, '/');
    return 斜杠 && 斜杠[1] ? 斜杠 + 1 : 路径;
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
                追加文本块(文档, 内容, 组合.数据);
    释放缓冲(&文本);
    释放缓冲(&组合);
    return 成功;
}

static bool 追加附件块(yyjson_mut_doc *文档, yyjson_mut_val *内容,
                       const char *工作区, const ag_message *消息)
{
    for (size_t 索引 = 0; 索引 < 消息->附件数量; 索引++) {
        const ag_attachment *附件 = &消息->附件[索引];
        const char *MIME = 附件->MIME && *附件->MIME
                               ? 附件->MIME : "image/png";
        if (strncmp(MIME, "audio/", 6) == 0) {
            /* Anthropic Messages API 当前不接受音频输入；不要把它当图片
             * 或文本编码发过去。 */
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
        yyjson_mut_val *块 = yyjson_mut_arr_add_obj(文档, 内容);
        yyjson_mut_val *来源 = yyjson_mut_obj(文档);
        bool 成功 = 块 && 来源 &&
            yyjson_mut_obj_add_str(文档, 块, "type", "image") &&
            yyjson_mut_obj_add_str(文档, 来源, "type", "base64") &&
            yyjson_mut_obj_add_str(文档, 来源, "media_type", MIME) &&
            yyjson_mut_obj_add_strcpy(文档, 来源, "data", Base64) &&
            yyjson_mut_obj_add_val(文档, 块, "source", 来源);
        free(Base64);
        if (!成功) {
            return false;
        }
    }
    return true;
}

static yyjson_mut_val *构建消息数组(yyjson_mut_doc *文档,
                                    const ag_message_list *消息列表,
                                    ag_buf *系统, const char *工作区,
                                    bool 发送思考, bool 是DeepSeek)
{
    message_builder 构建器 = {
        .文档 = 文档,
        .数组 = yyjson_mut_arr(文档),
    };
    if (!构建器.数组) {
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 消息列表->长度; 索引++) {
        const ag_message *消息 = &消息列表->项目[索引];
        if (消息->角色 == AG_ROLE_SYSTEM) {
            if (!消息->内容 || !*消息->内容) {
                continue;
            }
            if (系统->长度 && !缓冲追加字符串(系统, "\n\n")) {
                return NULL;
            }
            if (!缓冲追加字符串(系统, 消息->内容)) {
                return NULL;
            }
            continue;
        }
        if (消息->角色 == AG_ROLE_USER) {
            bool 有文本 = 消息->内容 && *消息->内容;
            if (!有文本 && 消息->附件数量 == 0) {
                continue;
            }
            yyjson_mut_val *内容 = 取内容数组(&构建器, "user");
            if (!内容 ||
                (有文本 && !追加文本块(文档, 内容, 消息->内容)) ||
                (消息->附件数量 &&
                 !追加附件块(文档, 内容, 工作区, 消息))) {
                return NULL;
            }
        } else if (消息->角色 == AG_ROLE_ASSISTANT) {
            bool 有文本 = 消息->内容 && *消息->内容;
            bool 有推理 = 发送思考 && 消息->推理 && *消息->推理 &&
                          (是DeepSeek ||
                           (消息->推理签名 && *消息->推理签名));
            if (!有文本 && 消息->工具调用数量 == 0 && !有推理) {
                continue;
            }
            yyjson_mut_val *内容 = 取内容数组(&构建器, "assistant");
            if (!内容) {
                return NULL;
            }
            if (有推理 &&
                !追加思考块(文档, 内容, 消息->推理,
                            消息->推理签名)) {
                return NULL;
            }
            if (有文本 && !追加文本块(文档, 内容, 消息->内容)) {
                return NULL;
            }
            for (size_t 调用索引 = 0; 调用索引 < 消息->工具调用数量;
                 调用索引++) {
                if (!追加工具使用块(文档, 内容,
                                    &消息->工具调用[调用索引])) {
                    return NULL;
                }
            }
        } else if (消息->角色 == AG_ROLE_TOOL) {
            yyjson_mut_val *内容 = 取内容数组(&构建器, "user");
            if (!内容 || !追加工具结果块(文档, 内容, 消息)) {
                return NULL;
            }
        }
    }
    return 构建器.数组;
}

static yyjson_mut_val *构建工具数组(yyjson_mut_doc *文档,
                                    const ag_tool_spec *工具列表,
                                    size_t 数量)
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
        if (!规格->名称 || !*规格->名称) {
            continue;
        }
        yyjson_mut_val *工具 = yyjson_mut_arr_add_obj(文档, 数组);
        if (!工具) {
            return NULL;
        }
        yyjson_mut_val *模式 = 解析工具模式(文档, 规格->参数JSON);
        if (!模式 ||
            !yyjson_mut_obj_add_str(文档, 工具, "name", 规格->名称) ||
            !yyjson_mut_obj_add_str(文档, 工具, "description",
                                    规格->描述 ? 规格->描述 : "") ||
            !yyjson_mut_obj_add_val(文档, 工具, "input_schema", 模式)) {
            return NULL;
        }
    }
    if (yyjson_mut_arr_size(数组) == 0) {
        return NULL;
    }
    return 数组;
}

static bool 拼接接口地址(ag_buf *地址, const char *基准)
{
    const char *右值 = (基准 && *基准) ? 基准 : ANTHROPIC_DEFAULT_BASE;
    size_t 长度 = strlen(右值);
    while (长度 > 0 && 右值[长度 - 1] == '/') {
        长度--;
    }
    static const char 消息后缀[] = "/v1/messages";
    const size_t 消息后缀长度 = sizeof(消息后缀) - 1;
    if (长度 >= 消息后缀长度 &&
        strncmp(右值 + 长度 - 消息后缀长度, 消息后缀,
                消息后缀长度) == 0) {
        return 缓冲追加(地址, 右值, 长度);
    }
    if (长度 >= 3 && strncmp(右值 + 长度 - 3, "/v1", 3) == 0) {
        return 缓冲追加(地址, 右值, 长度) &&
               缓冲追加字符串(地址, "/messages");
    }
    return 缓冲追加(地址, 右值, 长度) &&
           缓冲追加字符串(地址, 消息后缀);
}

static char *构建请求JSON(const anthropic_state *状态,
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
    const char *模型 = 配置 && 配置->模型 && *配置->模型
                           ? 配置->模型
                           : ANTHROPIC_DEFAULT_MODEL;
    bool 是DeepSeek = strstr(模型, "deepseek") != NULL ||
                      strstr(模型, "DeepSeek") != NULL;
    int 最大令牌 = 配置 ? 配置->最大令牌 : 0;
    if (最大令牌 <= 0) {
        最大令牌 = ANTHROPIC_DEFAULT_MAX_TOKENS;
    }
    const char *强度 = 配置 && 配置->思考强度 ? 配置->思考强度 : "auto";
    int 思考预算 = 0;
    bool 关闭思考 = false;
    if (是DeepSeek) {
        /*
         * DeepSeek Messages：off 用 thinking.disabled；low/high/max 用
         * thinking.enabled + output_config.effort。medium/xhigh 是旧配置
         * 的别名，归一化到 high；自动档按 DSH 默认走 high。
         */
        if (strcmp(强度, "auto") == 0 ||
            strcmp(强度, "medium") == 0 ||
            strcmp(强度, "xhigh") == 0) {
            强度 = "high";
        } else if (strcmp(强度, "minimal") == 0 ||
                   strcmp(强度, "none") == 0) {
            强度 = "off";
        }
        关闭思考 = strcmp(强度, "off") == 0;
    } else if (strcmp(强度, "low") == 0) {
        思考预算 = 1024;
    } else if (strcmp(强度, "medium") == 0) {
        思考预算 = 4096;
    } else if (strcmp(强度, "high") == 0) {
        思考预算 = 8192;
    } else if (strcmp(强度, "off") == 0 || strcmp(强度, "none") == 0) {
        关闭思考 = true;
    }
    if (思考预算 > 0 && 最大令牌 <= 思考预算) {
        最大令牌 = 思考预算 + 1024;
    }
    bool 有思考 = 思考预算 > 0;

    ag_buf 系统;
    初始化缓冲(&系统);
    bool 成功 = yyjson_mut_obj_add_str(文档, 根, "model", 模型) &&
               yyjson_mut_obj_add_int(文档, 根, "max_tokens", 最大令牌) &&
               yyjson_mut_obj_add_bool(文档, 根, "stream", true);
    if (成功 && 是DeepSeek) {
        yyjson_mut_val *思考 = yyjson_mut_obj(文档);
        if (!思考 ||
            !yyjson_mut_obj_add_str(文档, 思考, "type",
                                     关闭思考 ? "disabled" : "enabled") ||
            !yyjson_mut_obj_add_val(文档, 根, "thinking", 思考)) {
            成功 = false;
        }
        if (成功 && !关闭思考) {
            yyjson_mut_val *输出配置 = yyjson_mut_obj(文档);
            if (!输出配置 ||
                !yyjson_mut_obj_add_str(文档, 输出配置, "effort", 强度) ||
                !yyjson_mut_obj_add_val(文档, 根, "output_config",
                                        输出配置)) {
                成功 = false;
            }
        }
    }
    if (成功 && !是DeepSeek && (有思考 || 关闭思考)) {
        yyjson_mut_val *思考 = yyjson_mut_obj(文档);
        if (!思考 ||
            !yyjson_mut_obj_add_str(文档, 思考, "type",
                                     有思考 ? "enabled" : "disabled") ||
            (有思考 &&
             !yyjson_mut_obj_add_int(文档, 思考, "budget_tokens",
                                      思考预算)) ||
            !yyjson_mut_obj_add_val(文档, 根, "thinking", 思考)) {
            成功 = false;
        }
    }
    bool 无消息 = false;
    if (成功) {
        yyjson_mut_val *消息数组 =
            构建消息数组(文档, 消息列表, &系统, 状态->工作区,
                        是DeepSeek ? !关闭思考 : 有思考, 是DeepSeek);
        if (!消息数组 || yyjson_mut_arr_size(消息数组) == 0) {
            无消息 = true;
            成功 = false;
        } else if (!yyjson_mut_obj_add_val(文档, 根, "messages", 消息数组)) {
            成功 = false;
        }
    }
    if (成功 && 系统.长度 &&
        !yyjson_mut_obj_add_strcpy(文档, 根, "system", 系统.数据)) {
        成功 = false;
    }
    释放缓冲(&系统);

    bool 有工具 = false;
    if (工具列表) {
        for (size_t 索引 = 0; 索引 < 工具数量; 索引++) {
            if (工具列表[索引].名称 && *工具列表[索引].名称) {
                有工具 = true;
                break;
            }
        }
    }
    if (成功 && 有工具) {
        yyjson_mut_val *工具数组 = 构建工具数组(文档, 工具列表, 工具数量);
        if (!工具数组 ||
            !yyjson_mut_obj_add_val(文档, 根, "tools", 工具数组)) {
            成功 = false;
        }
    }
    /* 不发送 temperature：新版 Claude（如 Sonnet 5）已弃用该参数，网关
     * 会直接返回 400 validation error；旧版不传也使用模型默认值。 */

    size_t 长度 = 0;
    char *JSON = NULL;
    yyjson_write_err 写入错误;
    memset(&写入错误, 0, sizeof(写入错误));
    if (成功) {
        JSON = yyjson_mut_write_opts(文档, YYJSON_WRITE_NOFLAG, NULL, &长度,
                                     &写入错误);
    }
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        if (无消息) {
            设置错误(错误, AG_ERR_INVALID, "provider request has no messages");
        } else {
            if (写入错误.msg) {
                设置错误(错误, AG_ERR_NOMEM,
                            "cannot serialize provider request: %s",
                            写入错误.msg);
            } else {
                设置错误(错误, AG_ERR_NOMEM,
                            "cannot serialize provider request");
            }
        }
        return NULL;
    }
    *输出长度 = 长度;
    return JSON;
}

static bool 确保工具容量(stream_ctx *上下文, size_t 需要)
{
    if (需要 <= 上下文->工具容量) {
        return true;
    }
    size_t 容量 = 上下文->工具容量 ? 上下文->工具容量 : 4;
    while (容量 < 需要) {
        容量 *= 2;
    }
    tool_acc *列表 = 重新分配内存(上下文->工具列表,
                                 容量 * sizeof(tool_acc));
    if (!列表) {
        return false;
    }
    for (size_t 索引 = 上下文->工具容量; 索引 < 容量; 索引++) {
        memset(&列表[索引], 0, sizeof(列表[索引]));
        列表[索引].块索引 = -1;
        初始化缓冲(&列表[索引].参数);
    }
    上下文->工具列表 = 列表;
    上下文->工具容量 = 容量;
    return true;
}

static tool_acc *新增工具累加器(stream_ctx *上下文, int64_t 块索引)
{
    if (!确保工具容量(上下文, 上下文->工具数量 + 1)) {
        return NULL;
    }
    tool_acc *工具 = &上下文->工具列表[上下文->工具数量];
    上下文->工具数量++;
    工具->块索引 = 块索引;
    工具->标识 = NULL;
    工具->名称 = NULL;
    工具->已开始 = false;
    重置缓冲(&工具->参数);
    return 工具;
}

static tool_acc *查找工具累加器(stream_ctx *上下文, int64_t 块索引)
{
    for (size_t 索引 = 0; 索引 < 上下文->工具数量; 索引++) {
        if (上下文->工具列表[索引].块索引 == 块索引) {
            return &上下文->工具列表[索引];
        }
    }
    return NULL;
}

static void 设置流错误(stream_ctx *上下文, const char *消息)
{
    上下文->错误标志 = true;
    if (!上下文->错误消息) {
        上下文->错误消息 = 复制文本(消息 ? 消息 : "provider error");
    }
}

static void 追加文本增量(stream_ctx *上下文, const char *文本)
{
    if (!文本 || !*文本) {
        return;
    }
    if (!缓冲追加字符串(&上下文->文本, 文本)) {
        设置流错误(上下文, "out of memory");
        return;
    }
    记录首令牌(上下文);
    if (上下文->接收器 && 上下文->接收器->文本回调) {
        上下文->接收器->文本回调(上下文->接收器->用户, 文本);
    }
}

static void 追加推理增量(stream_ctx *上下文, const char *文本)
{
    if (!文本 || !*文本) {
        return;
    }
    if (!缓冲追加字符串(&上下文->推理, 文本)) {
        设置流错误(上下文, "out of memory");
        return;
    }
    记录首令牌(上下文);
    if (上下文->接收器 && 上下文->接收器->推理回调) {
        上下文->接收器->推理回调(上下文->接收器->用户, 文本);
    }
}

static void 设置推理签名(stream_ctx *上下文, const char *签名)
{
    if (!上下文) {
        return;
    }
    /* 新 thinking 块开始时必须无条件重置：块开头的 signature 可能为空，
     * 不能把上一块的签名带到这一块。 */
    重置缓冲(&上下文->推理签名);
    if (签名 && *签名 &&
        !缓冲追加字符串(&上下文->推理签名, 签名)) {
        设置流错误(上下文, "out of memory");
    }
}

static void 追加推理签名(stream_ctx *上下文, const char *签名)
{
    if (!上下文 || !签名 || !*签名) {
        return;
    }
    if (!缓冲追加字符串(&上下文->推理签名, 签名)) {
        设置流错误(上下文, "out of memory");
    }
}

static void 处理消息开始(stream_ctx *上下文, yyjson_val *根)
{
    上下文->收到消息开始 = true;
    yyjson_val *消息 = yyjson_obj_get(根, "message");
    if (yyjson_is_obj(消息)) {
        解析用量对象(上下文, yyjson_obj_get(消息, "usage"));
    }
}

static void 处理内容块开始(stream_ctx *上下文, yyjson_val *根)
{
    int64_t 块索引 = -1;
    取整数字段(根, "index", &块索引);
    yyjson_val *内容块 = yyjson_obj_get(根, "content_block");
    if (!yyjson_is_obj(内容块)) {
        return;
    }
    const char *类型 = 取字符串字段(内容块, "type");
    if (!类型) {
        return;
    }
    if (strcmp(类型, "text") == 0) {
        追加文本增量(上下文, 取字符串字段(内容块, "text"));
    } else if (strcmp(类型, "thinking") == 0) {
        if (上下文->推理.长度 > 0) {
            上下文->多推理块 = true;
        }
        追加推理增量(上下文, 取字符串字段(内容块, "thinking"));
        设置推理签名(上下文, 取字符串字段(内容块, "signature"));
    } else if (strcmp(类型, "tool_use") == 0) {
        tool_acc *工具 = 新增工具累加器(上下文, 块索引);
        if (!工具) {
            设置流错误(上下文, "out of memory");
            return;
        }
        const char *标识 = 取字符串字段(内容块, "id");
        const char *名称 = 取字符串字段(内容块, "name");
        if (!替换文本(&工具->标识, 标识 ? 标识 : "") ||
            !替换文本(&工具->名称, 名称 ? 名称 : "")) {
            设置流错误(上下文, "out of memory");
            return;
        }
        工具->已开始 = true;
        size_t 序号 = (size_t)(工具 - 上下文->工具列表);
        if (上下文->接收器 && 上下文->接收器->工具开始回调) {
            上下文->接收器->工具开始回调(上下文->接收器->用户, 序号,
                                        工具->标识, 工具->名称);
        }
    }
}

static void 处理内容块增量(stream_ctx *上下文, yyjson_val *根)
{
    int64_t 块索引 = -1;
    取整数字段(根, "index", &块索引);
    yyjson_val *增量 = yyjson_obj_get(根, "delta");
    if (!yyjson_is_obj(增量)) {
        return;
    }
    const char *类型 = 取字符串字段(增量, "type");
    if (!类型) {
        return;
    }
    if (strcmp(类型, "text_delta") == 0) {
        追加文本增量(上下文, 取字符串字段(增量, "text"));
    } else if (strcmp(类型, "thinking_delta") == 0) {
        追加推理增量(上下文, 取字符串字段(增量, "thinking"));
    } else if (strcmp(类型, "signature_delta") == 0) {
        追加推理签名(上下文, 取字符串字段(增量, "signature"));
    } else if (strcmp(类型, "input_json_delta") == 0) {
        const char *片段 = 取字符串字段(增量, "partial_json");
        if (!片段 || !*片段) {
            return;
        }
        tool_acc *工具 = 查找工具累加器(上下文, 块索引);
        if (!工具) {
            return;
        }
        if (!缓冲追加字符串(&工具->参数, 片段)) {
            设置流错误(上下文, "out of memory");
            return;
        }
        记录首令牌(上下文);
        size_t 序号 = (size_t)(工具 - 上下文->工具列表);
        if (上下文->接收器 && 上下文->接收器->工具参数回调) {
            上下文->接收器->工具参数回调(上下文->接收器->用户, 序号,
                                          片段);
        }
    }
}

static void 处理内容块结束(stream_ctx *上下文, yyjson_val *根)
{
    int64_t 块索引 = -1;
    取整数字段(根, "index", &块索引);
    tool_acc *工具 = 查找工具累加器(上下文, 块索引);
    if (工具) {
        工具->已开始 = false;
    }
}

static void 处理消息增量(stream_ctx *上下文, yyjson_val *根)
{
    解析用量对象(上下文, yyjson_obj_get(根, "usage"));
    yyjson_val *增量 = yyjson_obj_get(根, "delta");
    if (!yyjson_is_obj(增量)) {
        return;
    }
    const char *结束原因 = 取字符串字段(增量, "stop_reason");
    if (!结束原因 || !*结束原因) {
        return;
    }
    char *副本 = 复制文本(结束原因);
    if (!副本) {
        设置流错误(上下文, "out of memory");
        return;
    }
    free(上下文->结束原因);
    上下文->结束原因 = 副本;
}

static const char *提取错误消息(yyjson_val *错误)
{
    if (yyjson_is_str(错误)) {
        return yyjson_get_str(错误);
    }
    if (yyjson_is_obj(错误)) {
        const char *消息 = 取字符串字段(错误, "message");
        if (消息) {
            return 消息;
        }
        return 取字符串字段(错误, "type");
    }
    return NULL;
}

static void 处理SSE数据(void *用户, char *数据, size_t 长度)
{
    http_ctx *HTTP上下文 = (http_ctx *)用户;
    if (!HTTP上下文 || !HTTP上下文->流) {
        return;
    }
    stream_ctx *上下文 = HTTP上下文->流;
    if (!数据 || 长度 == 0 || 上下文->错误标志 || 上下文->已完成) {
        return;
    }
    if (上下文->接收器 && 上下文->接收器->取消检查 &&
        上下文->接收器->取消检查(上下文->接收器->用户)) {
        return;
    }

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
    const char *事件 = 取字符串字段(根, "type");
    if (!事件) {
        yyjson_doc_free(文档);
        return;
    }

    if (strcmp(事件, "message_start") == 0) {
        处理消息开始(上下文, 根);
    } else if (strcmp(事件, "content_block_start") == 0) {
        处理内容块开始(上下文, 根);
    } else if (strcmp(事件, "content_block_delta") == 0) {
        处理内容块增量(上下文, 根);
    } else if (strcmp(事件, "content_block_stop") == 0) {
        处理内容块结束(上下文, 根);
    } else if (strcmp(事件, "message_delta") == 0) {
        处理消息增量(上下文, 根);
    } else if (strcmp(事件, "message_stop") == 0) {
        上下文->已完成 = true;
    } else if (strcmp(事件, "error") == 0) {
        const char *消息 = 提取错误消息(yyjson_obj_get(根, "error"));
        设置流错误(上下文, 消息 ? 消息 : "provider returned an error");
        HTTP上下文->失败 = true;
    }
    if (上下文->错误标志) {
        HTTP上下文->失败 = true;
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
        /* 只在第一块响应体上判断非 SSE JSON。后续网络分块可能恰好从
         * data: 后面的 JSON 开始，不能按块首字符误判。 */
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
        if (!SSE输入(&HTTP上下文->SSE, 数据, 长度, 处理SSE数据,
                     HTTP上下文)) {
            HTTP上下文->失败 = true;
            if (!HTTP上下文->流->错误标志) {
                设置流错误(HTTP上下文->流, "invalid event stream");
            }
            return false;
        }
        return !(HTTP上下文->流->已完成 || HTTP上下文->失败 ||
                 HTTP上下文->流->错误标志);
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
    return 接收器 && 接收器->取消检查 &&
           接收器->取消检查(接收器->用户);
}

static void 记录发送完成(void *用户)
{
    http_ctx *HTTP上下文 = (http_ctx *)用户;
    if (HTTP上下文 && HTTP上下文->流) {
        /* 重试时以最后一次成功写入为准。 */
        HTTP上下文->流->发送完成时间 = (uint64_t)当前毫秒();
    }
}

static void 完成用量(stream_ctx *流)
{
    if (!流) {
        return;
    }
    /* 幂等：构建部分消息和错误返回都会走到这里。 */
    if (流->用量已完成) {
        return;
    }
    流->用量已完成 = true;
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
            估算 += 估算文本令牌(工具->名称,
                                  工具->名称 ? strlen(工具->名称) : 0);
            估算 += 估算文本令牌(工具->参数.数据, 工具->参数.长度);
        }
        流->用量.输出令牌 = 估算;
        流->用量.输出精确 = false;
    }
    int64_t 缓存总量 = 流->用量.缓存读取令牌 +
                       流->用量.缓存写入令牌;
    /*
     * Anthropic 的 input_tokens 只包含未命中缓存的部分；上下文占用必须把
     * cache_read/cache_write 加回去，否则缓存命中时圆环会明显偏低。
     */
    流->用量.输入令牌 += 缓存总量;
    if (流->用量.输入令牌 > 0 && 流->见缓存字段) {
        流->用量.输入精确 = true;
        流->用量.缓存命中率 =
            (double)流->用量.缓存读取令牌 * 100.0 /
            (double)流->用量.输入令牌;
        流->用量.缓存命中率有效 = true;
    } else if (流->用量.输入令牌 > 0) {
        流->用量.输入精确 = true;
    }
    流->用量.有效 = 流->用量.输入令牌 > 0 ||
                     流->用量.输出令牌 > 0;
    if (流->接收器 && 流->接收器->用量回调 && 流->用量.有效) {
        流->接收器->用量回调(流->接收器->用户, &流->用量);
    }
}

static void 释放请求上下文(stream_ctx *流, http_ctx *HTTP上下文)
{
    if (HTTP上下文) {
        释放缓冲(&HTTP上下文->错误正文);
        释放SSE(&HTTP上下文->SSE);
    }
    if (!流) {
        return;
    }
    释放缓冲(&流->文本);
    释放缓冲(&流->推理);
    释放缓冲(&流->推理签名);
    for (size_t 索引 = 0; 索引 < 流->工具数量; 索引++) {
        free(流->工具列表[索引].标识);
        free(流->工具列表[索引].名称);
        释放缓冲(&流->工具列表[索引].参数);
    }
    free(流->工具列表);
    free(流->结束原因);
    free(流->错误消息);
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
    /* Anthropic 风格：只有 stop_reason=end_turn 才是模型自然收尾；
     * max_tokens、stop_sequence、tool_use 等都不是。 */
    消息->模型结束 = 流->结束原因 &&
                    strcmp(流->结束原因, "end_turn") == 0;
    消息->内容 = 复制文本(流->文本.数据 ? 流->文本.数据 : "");
    bool 构建成功 = 消息->内容 != NULL;
    if (构建成功 && 流->推理.长度) {
        消息->推理 = 复制文本(流->推理.数据);
        构建成功 = 消息->推理 != NULL;
    }
    if (构建成功 && 流->推理签名.长度 && !流->多推理块) {
        消息->推理签名 = 复制文本(流->推理签名.数据);
        构建成功 = 消息->推理签名 != NULL;
    }
    if (构建成功) {
        for (size_t 索引 = 0; 索引 < 流->工具数量; 索引++) {
            tool_acc *工具 = &流->工具列表[索引];
            if (!工具->名称 || !*工具->名称) {
                continue;
            }
            char 标识缓冲[96];
            if (!工具->标识 || !*工具->标识) {
                snprintf(标识缓冲, sizeof(标识缓冲), "toolu_%lld_%zu",
                         (long long)当前毫秒(), 索引);
            }
            ag_tool_call *调用 = 消息添加工具调用(
                消息,
                工具->标识 && *工具->标识 ? 工具->标识 : 标识缓冲,
                工具->名称,
                工具->参数.长度 ? 工具->参数.数据 : "{}");
            if (!调用) {
                构建成功 = false;
                break;
            }
        }
    }
    if (!构建成功) {
        释放消息(消息);
        free(消息);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    完成用量(流);
    *助手 = 消息;
    return AG_OK;
}

static int 执行Anthropic请求(void *用户状态, const ag_message_list *消息列表,
                              const ag_tool_spec *工具列表, size_t 工具数量,
                              const ag_stream_sink *接收器,
                              ag_message **助手, ag_error *错误)
{
    anthropic_state *状态 = (anthropic_state *)用户状态;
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
    char *正文 = 构建请求JSON(状态, 消息列表, 工具列表, 工具数量,
                              &正文长度, 错误);
    if (!正文) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_NOMEM;
    }

    const ag_config *配置 = 状态->配置;
    const char *基础地址 = 配置 && 配置->基础地址
                               ? 配置->基础地址
                               : ANTHROPIC_DEFAULT_BASE;
    ag_buf 地址;
    初始化缓冲(&地址);
    if (!拼接接口地址(&地址, 基础地址)) {
        free(正文);
        释放缓冲(&地址);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }

    const char *接口密钥 = 配置 && 配置->接口密钥 ? 配置->接口密钥 : "";
    char 认证[2048];
    snprintf(认证, sizeof(认证), "Bearer %s", 接口密钥);
    const char *头名称[] = {
        "x-api-key",
        "Authorization",
        "anthropic-version",
        "content-type",
        "accept",
    };
    const char *头值[] = {
        接口密钥,
        认证,
        ANTHROPIC_VERSION,
        "application/json",
        "text/event-stream",
    };

    stream_ctx 流;
    memset(&流, 0, sizeof(流));
    流.接收器 = 接收器;
    初始化缓冲(&流.文本);
    初始化缓冲(&流.推理);
    初始化缓冲(&流.推理签名);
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

    流.开始时间 = (uint64_t)当前毫秒();
    int 结果码 = 执行HTTP请求(&请求, &HTTP接收器,
                                配置 ? 配置->证书包 : NULL, 错误);
    if (结果码 == AG_OK) {
        完成SSE(&HTTP上下文.SSE, 处理SSE数据, &HTTP上下文);
    }
    free(正文);
    释放缓冲(&地址);

    if (结果码 == AG_ERR_CANCELLED ||
        (接收器 && 接收器->取消检查 &&
         接收器->取消检查(接收器->用户))) {
        设置错误(错误, AG_ERR_CANCELLED, "cancelled");
        释放请求上下文(&流, &HTTP上下文);
        return AG_ERR_CANCELLED;
    }
    if (流.错误标志) {
        设置错误(错误, AGENT_ERR_PROVIDER, "%s",
                    流.错误消息 ? 流.错误消息 : "provider returned an error");
        释放请求上下文(&流, &HTTP上下文);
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
        释放请求上下文(&流, &HTTP上下文);
        return 结果码;
    }
    if (HTTP上下文.状态 < 200 || HTTP上下文.状态 >= 300) {
        设置错误(错误, AGENT_ERR_HTTP, "HTTP %d: %s", HTTP上下文.状态,
                    HTTP上下文.错误正文.长度 ? HTTP上下文.错误正文.数据
                                                   : "(empty response)");
        释放请求上下文(&流, &HTTP上下文);
        return AGENT_ERR_HTTP;
    }
    if (!流.已完成 && !流.结束原因) {
        /* 没有 message_stop/stop_reason 就结束，本质是连接级中断；
         * 分类为 IO 错误，已有部分输出时走自动续写。 */
        if (流.文本.长度 || 流.推理.长度 || 流.工具数量 > 0) {
            ag_error 构建错误;
            清空错误(&构建错误);
            (void)构建流式消息(&流, 助手, &构建错误);
        }
        设置错误(错误, AG_ERR_IO, "event stream ended unexpectedly");
        完成用量(&流);
        释放请求上下文(&流, &HTTP上下文);
        return AG_ERR_IO;
    }
    if (流.文本.长度 == 0 && 流.推理.长度 == 0 && 流.工具数量 == 0) {
        if (流.已完成 && 流.收到消息开始 && 流.结束原因) {
            设置错误(错误, AGENT_ERR_PROVIDER,
                        "provider returned an empty message");
        } else {
            设置错误(错误, AGENT_ERR_PROVIDER,
                        "event stream ended unexpectedly");
        }
        完成用量(&流);
        释放请求上下文(&流, &HTTP上下文);
        return AGENT_ERR_PROVIDER;
    }
    for (size_t 索引 = 0; 索引 < 流.工具数量; 索引++) {
        if (流.工具列表[索引].已开始) {
            设置错误(错误, AGENT_ERR_PROVIDER,
                        "incomplete tool_use block in event stream");
            完成用量(&流);
            释放请求上下文(&流, &HTTP上下文);
            return AGENT_ERR_PROVIDER;
        }
    }

    int 构建码 = 构建流式消息(&流, 助手, 错误);
    if (构建码 != AG_OK) {
        释放请求上下文(&流, &HTTP上下文);
        return 构建码;
    }
    释放请求上下文(&流, &HTTP上下文);
    return AG_OK;
}

static void 销毁Anthropic状态(void *状态)
{
    anthropic_state *值 = (anthropic_state *)状态;
    if (值) {
        free(值->工作区);
        free(值);
    }
}

static ag_context Anthropic插件上下文;

ag_provider *创建Anthropic提供者(const ag_config *配置, ag_error *错误)
{
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "missing provider configuration");
        return NULL;
    }
    anthropic_state *状态 = 分配清零内存(1, sizeof(*状态));
    ag_provider *提供者 = 分配清零内存(1, sizeof(*提供者));
    if (!状态 || !提供者) {
        free(状态);
        free(提供者);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    状态->配置 = 配置;
    状态->工作区 = 复制文本(运行时工作区或插件(Anthropic插件上下文));
    if (!状态->工作区) {
        free(状态);
        free(提供者);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    提供者->ABI版本 = AG_PROVIDER_ABI_VERSION;
    提供者->状态 = 状态;
    提供者->完成 = 执行Anthropic请求;
    提供者->销毁 = 销毁Anthropic状态;
    提供者->设置配置 = 更新Anthropic配置;
    return 提供者;
}

/* ------------------------------------------------------------------------- */
/* Provider 插件                                                             */
/* ------------------------------------------------------------------------- */

static ag_provider *创建Anthropic实例(const ag_config *配置, ag_error *错误)
{
    return 创建Anthropic提供者(配置, 错误);
}

static ag_context Anthropic插件上下文 = 0;

static void 清除Anthropic插件上下文(void *用户)
{
    if (Anthropic插件上下文 == (ag_context)(uintptr_t)用户) {
        Anthropic插件上下文 = 0;
    }
}

static int 应用Anthropic插件(ag_context 上下文, const char *配置JSON,
                              ag_error *错误)
{
    (void)配置JSON;
    Anthropic插件上下文 = 上下文;
    int 结果码 = 添加上下文清理(上下文, 清除Anthropic插件上下文,
                                 (void *)(uintptr_t)上下文, 错误);
    if (结果码 != AG_OK) {
        Anthropic插件上下文 = 0;
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    结果码 = 添加上下文提供者(域, "anthropic", 创建Anthropic实例,
                                   错误);
    if (结果码 != AG_OK) {
        释放代理域(域);
        return 结果码;
    }
    结果码 = 添加上下文提供者(域, "claude", 创建Anthropic实例, 错误);
    释放代理域(域);
    return 结果码;
}

const ag_plugin_v2 ag_plugin_provider_anthropic = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "provider.anthropic",
    .名称 = "Anthropic Messages provider",
    .版本 = "1.0.0",
    .描述 = "HTTPS/SSE streaming provider for the Anthropic Messages API.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .应用 = 应用Anthropic插件,
};
