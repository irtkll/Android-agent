#define _GNU_SOURCE 1

#include "remote_codec.h"

#include "agent/browser_control.h"
#include "agent/command.h"
#include "agent/checkpoint.h"
#include "agent/device_control.h"
#include "agent/device_input.h"
#include "agent/device_access.h"
#include "agent/perception_media.h"
#include "agent/background_control.h"
#include "agent/message.h"
#include "agent/session.h"
#include "插件宿主/trace.h"
#include "agent/runtime.h"

#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

/* ------------------------------------------------------------------ */
/* JSON 小工具                                                         */
/* ------------------------------------------------------------------ */

static yyjson_doc *解析主体(const void *主体, size_t 长度, ag_error *错误)
{
    if (!主体 || 长度 == 0) {
        return yyjson_read("{}", 2, 0);
    }
    yyjson_doc *文档 = yyjson_read((const char *)主体, 长度, 0);
    if (!文档) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote payload");
    }
    return 文档;
}

static const char *取串(yyjson_val *对象, const char *键)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    return yyjson_is_str(值) ? yyjson_get_str(值) : NULL;
}

/* 参数既接受 JSON 字符串，也接受内联对象；返回 malloc 文本。 */
static char *取参数文本(yyjson_val *对象, const char *键)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    if (yyjson_is_str(值)) {
        return 复制文本(yyjson_get_str(值));
    }
    if (!值 || yyjson_is_null(值)) {
        return 复制文本("{}");
    }
    size_t 长度 = 0;
    char *文本 = yyjson_val_write(值, YYJSON_WRITE_NOFLAG, &长度);
    return 文本;
}

static int64_t 取整(yyjson_val *对象, const char *键, int64_t 默认值)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    return yyjson_is_int(值) ? yyjson_get_sint(值) : 默认值;
}

static int64_t 值整数(yyjson_val *值, int64_t 默认值)
{
    if (yyjson_is_int(值)) {
        return yyjson_get_sint(值);
    }
    if (yyjson_is_uint(值)) {
        return (int64_t)yyjson_get_uint(值);
    }
    return 默认值;
}

static bool 取布尔(yyjson_val *对象, const char *键, bool 默认值)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    return yyjson_is_bool(值) ? yyjson_get_bool(值) : 默认值;
}

static void 添加串(yyjson_mut_doc *文档, yyjson_mut_val *对象, const char *键,
                   const char *值)
{
    yyjson_mut_obj_add_strcpy(文档, 对象, 键, 值 ? 值 : "");
}

static bool 追加响应(ag_buf *输出, yyjson_mut_doc *文档, ag_error *错误)
{
    if (!输出) {
        yyjson_mut_doc_free(文档);
        return true;
    }
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    bool 成功 = 缓冲追加(输出, 文本, 长度);
    free(文本);
    if (!成功) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
    }
    return 成功;
}

/* 响应文档的 OOM 兜底分配器：正常走 malloc；malloc 失败时从每线程
 * 256 KiB 应急区按 bump 分配。这样 新响应 在内存紧张时也不会返回 NULL，
 * 避免 60+ 个调用点在 yyjson_mut_doc_get_root 上直接崩溃。应急区只在
 * 分配失败时使用，正常路径没有额外开销。 */
static _Thread_local unsigned char 响应应急区[256u * 1024u];
static _Thread_local size_t 响应应急已用;

static bool 在响应应急区(const void *指针)
{
    uintptr_t 值 = (uintptr_t)指针;
    uintptr_t 开始 = (uintptr_t)响应应急区;
    return 值 >= 开始 && 值 < 开始 + sizeof(响应应急区);
}

static void *响应应急分配(void *上下文, size_t 大小)
{
    (void)上下文;
    void *指针 = malloc(大小);
    if (指针) {
        return 指针;
    }
    size_t 对齐 = (大小 + 15u) & ~(size_t)15u;
    if (对齐 == 0 || 响应应急已用 + 对齐 > sizeof(响应应急区)) {
        return NULL;
    }
    指针 = 响应应急区 + 响应应急已用;
    响应应急已用 += 对齐;
    return 指针;
}

static void *响应应急重分配(void *上下文, void *指针,
                             size_t 旧大小, size_t 新大小)
{
    if (!指针) {
        return 响应应急分配(上下文, 新大小);
    }
    if (!在响应应急区(指针)) {
        return realloc(指针, 新大小);
    }
    void *新指针 = 响应应急分配(上下文, 新大小);
    if (!新指针) {
        return NULL;
    }
    memcpy(新指针, 指针, 旧大小 < 新大小 ? 旧大小 : 新大小);
    return 新指针;
}

static void 响应应急释放(void *上下文, void *指针)
{
    (void)上下文;
    if (!指针 || 在响应应急区(指针)) {
        return;
    }
    free(指针);
}

static const yyjson_alc 响应分配器 = {
    .malloc = 响应应急分配,
    .realloc = 响应应急重分配,
    .free = 响应应急释放,
    .ctx = NULL,
};

static yyjson_mut_doc *新响应(yyjson_mut_val **根)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(&响应分配器);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    if (根) {
        *根 = 对象;
    }
    return 文档;
}

static yyjson_mut_val *工具到JSON(yyjson_mut_doc *文档,
                                  const ag_tool_spec *规格,
                                  const ag_config *配置)
{
    if (!规格) {
        return yyjson_mut_null(文档);
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    添加串(文档, 对象, "name", 规格->名称);
    添加串(文档, 对象, "description", 规格->描述);
    添加串(文档, 对象, "parameters", 规格->参数JSON);
    yyjson_mut_obj_add_bool(文档, 对象, "read_only", 规格->只读);
    yyjson_mut_obj_add_bool(文档, 对象, "requires_auth", 规格->需要授权);
    yyjson_mut_obj_add_bool(文档, 对象, "destructive", 规格->破坏性);
    yyjson_mut_obj_add_bool(文档, 对象, "always_sync", 规格->始终同步);
    yyjson_mut_obj_add_bool(文档, 对象, "enabled",
                            工具已启用(规格, 配置));
    return 对象;
}

typedef struct 解码工具 {
    char *名称;
    char *描述;
    char *参数;
    ag_tool_spec 规格;
} 解码工具;

static void 解码工具_释放(解码工具 *工具)
{
    if (!工具) {
        return;
    }
    free(工具->名称);
    free(工具->描述);
    free(工具->参数);
    memset(工具, 0, sizeof(*工具));
}

static bool 工具从JSON(yyjson_val *值, 解码工具 *输出, ag_error *错误)
{
    if (!输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote tool");
        return false;
    }
    /* 必须先清零：调用方失败后仍可能调用 解码工具_释放。 */
    memset(输出, 0, sizeof(*输出));
    if (!yyjson_is_obj(值)) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote tool");
        return false;
    }
    const char *名称 = 取串(值, "name");
    const char *描述 = 取串(值, "description");
    const char *参数 = 取串(值, "parameters");
    if (!名称 || !*名称) {
        设置错误(错误, AG_ERR_INVALID, "remote tool requires a name");
        return false;
    }
    输出->名称 = 复制文本(名称);
    输出->描述 = 复制文本(描述 ? 描述 : "");
    输出->参数 = 复制文本(参数 ? 参数 : "{}");
    if (!输出->名称 || !输出->描述 || !输出->参数) {
        解码工具_释放(输出);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    输出->规格 = (ag_tool_spec){
        .名称 = 输出->名称,
        .描述 = 输出->描述,
        .参数JSON = 输出->参数,
        .只读 = 取布尔(值, "read_only", false),
        .需要授权 = 取布尔(值, "requires_auth", true),
        .已禁用 = !取布尔(值, "enabled", true),
        .破坏性 = 取布尔(值, "destructive", false),
        .始终同步 = 取布尔(值, "always_sync", false),
    };
    return true;
}

static yyjson_mut_val *会话信息到JSON(yyjson_mut_doc *文档,
                                      const ag_session_info *信息)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    添加串(文档, 对象, "id", 信息->标识);
    添加串(文档, 对象, "title", 信息->标题);
    添加串(文档, 对象, "created", 信息->创建时间);
    添加串(文档, 对象, "fingerprint", 信息->指纹);
    yyjson_mut_obj_add_uint(文档, 对象, "bytes", 信息->字节数);
    yyjson_mut_obj_add_bool(文档, 对象, "current", 信息->当前);
    return 对象;
}

static bool 会话信息从JSON(yyjson_val *值, ag_session_info *信息)
{
    if (!yyjson_is_obj(值)) {
        return false;
    }
    memset(信息, 0, sizeof(*信息));
    const char *标识 = 取串(值, "id");
    const char *标题 = 取串(值, "title");
    const char *创建 = 取串(值, "created");
    const char *指纹 = 取串(值, "fingerprint");
    if (标识) {
        复制字符串(信息->标识, 标识, sizeof(信息->标识));
    }
    if (标题) {
        复制字符串(信息->标题, 标题, sizeof(信息->标题));
    }
    if (创建) {
        复制字符串(信息->创建时间, 创建, sizeof(信息->创建时间));
    }
    if (指纹) {
        复制字符串(信息->指纹, 指纹, sizeof(信息->指纹));
    }
    信息->字节数 = (uint64_t)取整(值, "bytes", 0);
    信息->当前 = 取布尔(值, "current", false);
    return 信息->标识[0] != '\0';
}

static yyjson_mut_val *任务信息到JSON(yyjson_mut_doc *文档,
                                      const ag_job_info *信息)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    添加串(文档, 对象, "id", 信息->标识);
    添加串(文档, 对象, "command", 信息->命令);
    添加串(文档, 对象, "session", 信息->会话);
    添加串(文档, 对象, "log", 信息->日志路径);
    yyjson_mut_obj_add_int(文档, 对象, "pgid", 信息->进程组);
    yyjson_mut_obj_add_int(文档, 对象, "pid", 信息->进程);
    yyjson_mut_obj_add_int(文档, 对象, "started_ms", 信息->开始毫秒);
    yyjson_mut_obj_add_int(文档, 对象, "ended_ms", 信息->结束毫秒);
    yyjson_mut_obj_add_int(文档, 对象, "exit_code", 信息->退出码);
    yyjson_mut_obj_add_bool(文档, 对象, "running", 信息->运行中);
    yyjson_mut_obj_add_bool(文档, 对象, "completed", 信息->已完成);
    yyjson_mut_obj_add_bool(文档, 对象, "cancelled", 信息->已取消);
    return 对象;
}

static void 任务信息从JSON(yyjson_val *值, ag_job_info *信息)
{
    memset(信息, 0, sizeof(*信息));
    const char *标识 = 取串(值, "id");
    const char *命令 = 取串(值, "command");
    const char *会话 = 取串(值, "session");
    const char *日志 = 取串(值, "log");
    if (标识) 复制字符串(信息->标识, 标识, sizeof(信息->标识));
    if (命令) 复制字符串(信息->命令, 命令, sizeof(信息->命令));
    if (会话) 复制字符串(信息->会话, 会话, sizeof(信息->会话));
    if (日志) 复制字符串(信息->日志路径, 日志, sizeof(信息->日志路径));
    信息->进程组 = 取整(值, "pgid", 0);
    信息->进程 = 取整(值, "pid", 0);
    信息->开始毫秒 = 取整(值, "started_ms", 0);
    信息->结束毫秒 = 取整(值, "ended_ms", 0);
    信息->退出码 = (int)取整(值, "exit_code", 0);
    信息->运行中 = 取布尔(值, "running", false);
    信息->已完成 = 取布尔(值, "completed", false);
    信息->已取消 = 取布尔(值, "cancelled", false);
}

static yyjson_mut_val *事件到JSON(yyjson_mut_doc *文档, const ag_event *事件)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_int(文档, 对象, "type", (int64_t)事件->类型);
    yyjson_mut_obj_add_int(文档, 对象, "step", 事件->步数);
    添加串(文档, 对象, "text", 事件->文本);
    添加串(文档, 对象, "tool", 事件->工具名称);
    添加串(文档, 对象, "args", 事件->工具参数);
    添加串(文档, 对象, "result", 事件->工具结果);
    添加串(文档, 对象, "call_id", 事件->工具调用标识);
    yyjson_mut_obj_add_int(文档, 对象, "duration_ms", 事件->耗时毫秒);
    yyjson_mut_obj_add_bool(文档, 对象, "error", 事件->是错误);
    yyjson_mut_val *用量 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_int(文档, 用量, "input", 事件->用量.输入令牌);
    yyjson_mut_obj_add_int(文档, 用量, "output", 事件->用量.输出令牌);
    yyjson_mut_obj_add_int(文档, 用量, "cache_read",
                            事件->用量.缓存读取令牌);
    yyjson_mut_obj_add_int(文档, 用量, "cache_write",
                            事件->用量.缓存写入令牌);
    yyjson_mut_obj_add_real(文档, 用量, "cache_rate",
                             事件->用量.缓存命中率);
    yyjson_mut_obj_add_int(文档, 用量, "prepare_ms",
                            事件->用量.准备毫秒);
    yyjson_mut_obj_add_int(文档, 用量, "transmit_ms",
                            事件->用量.传输毫秒);
    yyjson_mut_obj_add_int(文档, 用量, "first_token_ms",
                            事件->用量.首令牌毫秒);
    yyjson_mut_obj_add_int(文档, 用量, "generate_ms",
                            事件->用量.生成毫秒);
    yyjson_mut_obj_add_int(文档, 用量, "total_ms", 事件->用量.总时长毫秒);
    yyjson_mut_obj_add_bool(文档, 用量, "valid", 事件->用量.有效);
    yyjson_mut_obj_add_bool(文档, 用量, "input_exact",
                             事件->用量.输入精确);
    yyjson_mut_obj_add_bool(文档, 用量, "output_exact",
                             事件->用量.输出精确);
    yyjson_mut_val *分类 = yyjson_mut_arr(文档);
    for (int 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
        yyjson_mut_arr_add_int(文档, 分类, 事件->用量.分类令牌[索引]);
    }
    yyjson_mut_obj_add_val(文档, 用量, "categories", 分类);
    yyjson_mut_obj_add_val(文档, 对象, "usage", 用量);
    return 对象;
}

static bool 事件从JSON(yyjson_val *值, ag_event *事件, char **存储,
                       ag_error *错误)
{
    if (!yyjson_is_obj(值)) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote event");
        return false;
    }
    memset(存储, 0, 5 * sizeof(char *));
    memset(事件, 0, sizeof(*事件));
    事件->类型 = (ag_event_type)取整(值, "type", 0);
    事件->步数 = (int)取整(值, "step", 0);
    存储[0] = 复制文本(取串(值, "text") ? 取串(值, "text") : "");
    存储[1] = 复制文本(取串(值, "tool") ? 取串(值, "tool") : "");
    存储[2] = 复制文本(取串(值, "args") ? 取串(值, "args") : "");
    存储[3] = 复制文本(取串(值, "result") ? 取串(值, "result") : "");
    存储[4] = 复制文本(取串(值, "call_id") ? 取串(值, "call_id") : "");
    if (!存储[0] || !存储[1] || !存储[2] || !存储[3] || !存储[4]) {
        for (size_t 索引 = 0; 索引 < 5; 索引++) {
            free(存储[索引]);
            存储[索引] = NULL;
        }
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    事件->文本 = 存储[0];
    事件->工具名称 = 存储[1];
    事件->工具参数 = 存储[2];
    事件->工具结果 = 存储[3];
    事件->工具调用标识 = 存储[4];
    事件->耗时毫秒 = 取整(值, "duration_ms", 0);
    事件->是错误 = 取布尔(值, "error", false);
    yyjson_val *用量 = yyjson_obj_get(值, "usage");
    if (yyjson_is_obj(用量)) {
        事件->用量.输入令牌 = 取整(用量, "input", 0);
        事件->用量.输出令牌 = 取整(用量, "output", 0);
        事件->用量.缓存读取令牌 = 取整(用量, "cache_read", 0);
        事件->用量.缓存写入令牌 = 取整(用量, "cache_write", 0);
        yyjson_val *命中 = yyjson_obj_get(用量, "cache_rate");
        事件->用量.缓存命中率 = yyjson_is_num(命中)
                                    ? yyjson_get_real(命中) : 0.0;
        事件->用量.准备毫秒 = 取整(用量, "prepare_ms", 0);
        事件->用量.传输毫秒 = 取整(用量, "transmit_ms", 0);
        事件->用量.首令牌毫秒 = 取整(用量, "first_token_ms", 0);
        事件->用量.生成毫秒 = 取整(用量, "generate_ms", 0);
        事件->用量.总时长毫秒 = 取整(用量, "total_ms", 0);
        事件->用量.有效 = 取布尔(用量, "valid", false);
        事件->用量.输入精确 = 取布尔(用量, "input_exact", false);
        事件->用量.输出精确 = 取布尔(用量, "output_exact", false);
        yyjson_val *分类 = yyjson_obj_get(用量, "categories");
        if (yyjson_is_arr(分类)) {
            size_t 数量 = yyjson_arr_size(分类);
            for (size_t 索引 = 0;
                 索引 < 数量 && 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
                事件->用量.分类令牌[索引] =
                    值整数(yyjson_arr_get(分类, 索引), 0);
            }
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* 会话运行时                                                    */
/* ------------------------------------------------------------------ */

typedef struct 服务代理 {
    uint64_t 标识;
    ag_agent *代理;
    char *工作区;
    char *会话;
    struct 服务代理 *下一个;
} 服务代理;

static ag_agent *查找服务代理(远端服务环境 *环境, uint64_t 标识)
{
    for (服务代理 *项 = (服务代理 *)环境->代理表; 项; 项 = 项->下一个) {
        if (项->标识 == 标识) {
            return 项->代理;
        }
    }
    return NULL;
}

static uint64_t 登记服务代理(远端服务环境 *环境, ag_agent *代理,
                              const char *工作区, const char *会话)
{
    if (!代理) {
        return 0;
    }
    服务代理 *项 = calloc(1, sizeof(*项));
    if (!项) {
        return 0;
    }
    项->工作区 = 复制文本(工作区 ? 工作区 : "");
    项->会话 = 复制文本(会话 ? 会话 : "");
    if (!项->工作区 || !项->会话) {
        free(项->工作区);
        free(项->会话);
        free(项);
        return 0;
    }
    项->标识 = ++环境->下一代理;
    项->代理 = 代理;
    项->下一个 = (服务代理 *)环境->代理表;
    环境->代理表 = 项;
    return 项->标识;
}

/* release_agent 只带工作区/会话；按这两个键注销，避免旧 ID 在代理销毁
 * 后仍能通过 execute_command 访问悬空 ag_agent*。 */
static void 注销服务代理(远端服务环境 *环境, const char *工作区,
                          const char *会话)
{
    服务代理 **游标 = (服务代理 **)&环境->代理表;
    while (*游标) {
        服务代理 *项 = *游标;
        if ((!工作区 || strcmp(项->工作区, 工作区) == 0) &&
            (!会话 || strcmp(项->会话, 会话) == 0)) {
            *游标 = 项->下一个;
            free(项->工作区);
            free(项->会话);
            free(项);
            continue;
        }
        游标 = &项->下一个;
    }
}

static void 释放服务代理(远端服务环境 *环境)
{
    服务代理 *项 = (服务代理 *)环境->代理表;
    while (项) {
        服务代理 *下一个 = 项->下一个;
        free(项->工作区);
        free(项->会话);
        free(项);
        项 = 下一个;
    }
    环境->代理表 = NULL;
}

static bool 反向(远端服务环境 *环境, const char *接口, const char *方法,
                 ag_buf *请求, ag_buf *响应, ag_error *错误)
{
    if (!环境->反向调用 || !环境->回调调用者[0]) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "remote caller does not accept "
                                          "callbacks");
        return false;
    }
    return 环境->反向调用(环境->用户, 环境->回调调用者, 接口, 方法,
                         请求 && 请求->数据 ? 请求->数据 : "{}",
                         请求 ? 请求->长度 : 2, 响应, 错误);
}

static void 运行时事件回调(void *用户, const char *会话标识,
                           const ag_event *事件)
{
    远端服务环境 *环境 = (远端服务环境 *)用户;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    添加串(文档, 根, "session", 会话标识);
    yyjson_mut_obj_add_val(文档, 根, "event", 事件到JSON(文档, 事件));
    ag_buf 编码;
    初始化缓冲(&编码);
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (文本 && 缓冲追加(&编码, 文本, 长度)) {
        ag_error 错误;
        清空错误(&错误);
        反向(环境, "session-runtime.callback", "event", &编码, NULL, &错误);
    }
    free(文本);
    释放缓冲(&编码);
}

static const ag_config *当前代理配置(远端服务环境 *环境)
{
    if (!环境 || !环境->取接口) {
        return NULL;
    }
    const ag_agent_config_binding *绑定 =
        (const ag_agent_config_binding *)环境->取接口(环境->用户,
                                                      "agent.config");
    if (!绑定 || !绑定->操作 || !绑定->操作->取) {
        return NULL;
    }
    return 绑定->操作->取(绑定->状态);
}

static bool 运行时授权回调(void *用户, const char *会话标识,
                          const ag_tool_spec *工具, const char *参数JSON,
                          char *用户消息, size_t 消息容量)
{
    远端服务环境 *环境 = (远端服务环境 *)用户;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    添加串(文档, 根, "session", 会话标识);
    yyjson_mut_obj_add_val(文档, 根, "tool",
                            工具到JSON(文档, 工具, 当前代理配置(环境)));
    添加串(文档, 根, "args", 参数JSON ? 参数JSON : "{}");
    ag_buf 编码;
    初始化缓冲(&编码);
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    bool 允许 = false;
    if (文本 && 缓冲追加(&编码, 文本, 长度)) {
        ag_buf 响应;
        初始化缓冲(&响应);
        ag_error 错误;
        清空错误(&错误);
        if (反向(环境, "session-runtime.callback", "permission", &编码,
                 &响应, &错误)) {
            yyjson_doc *回包 = yyjson_read(
                响应.数据 ? 响应.数据 : "{}",
                响应.数据 ? 响应.长度 : 2, 0);
            if (回包) {
                yyjson_val *回根 = yyjson_doc_get_root(回包);
                允许 = 取布尔(回根, "allow", false);
                const char *消息 = 取串(回根, "message");
                if (消息 && 消息容量) {
                    复制字符串(用户消息, 消息, 消息容量);
                }
                yyjson_doc_free(回包);
            }
        }
        释放缓冲(&响应);
    }
    free(文本);
    释放缓冲(&编码);
    return 允许;
}

static void 运行时完成回调(void *用户, const char *会话标识, int 结果码,
                          const char *错误消息, bool 模型结束)
{
    远端服务环境 *环境 = (远端服务环境 *)用户;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    添加串(文档, 根, "session", 会话标识);
    yyjson_mut_obj_add_int(文档, 根, "status", 结果码);
    yyjson_mut_obj_add_bool(文档, 根, "model_ended", 模型结束);
    添加串(文档, 根, "error", 错误消息);
    ag_buf 编码;
    初始化缓冲(&编码);
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (文本 && 缓冲追加(&编码, 文本, 长度)) {
        ag_error 错误;
        清空错误(&错误);
        反向(环境, "session-runtime.callback", "done", &编码, NULL, &错误);
    }
    free(文本);
    释放缓冲(&编码);
}

/* ------------------------------------------------------------------ */
/* 服务端分发                                                          */
/* ------------------------------------------------------------------ */

typedef struct 代理工具 {
    char *调用者;
    uint32_t 回调标识;
    解码工具 规格;
    远端服务环境 *环境;
    struct 代理工具 *下一个;
} 代理工具;

/* 跨进程工具取消：agent.core 侧在等待远端工具执行时注册取消检查，工具插件
 * 在自己的轮询里按令牌反向查询。不能用函数指针跨进程传递。 */
typedef struct 工具取消令牌 {
    uint64_t 标识;
    bool (*检查)(void *用户);
    void *用户;
    struct 工具取消令牌 *下一个;
} 工具取消令牌;

static pthread_mutex_t 工具取消锁 = PTHREAD_MUTEX_INITIALIZER;
static 工具取消令牌 *工具取消列表;
static _Atomic uint64_t 下一工具取消标识 = 1;

static uint64_t 注册工具取消(bool (*检查)(void *), void *用户)
{
    if (!检查) {
        return 0;
    }
    工具取消令牌 *令牌 = calloc(1, sizeof(*令牌));
    if (!令牌) {
        return 0;
    }
    令牌->检查 = 检查;
    令牌->用户 = 用户;
    pthread_mutex_lock(&工具取消锁);
    令牌->标识 = atomic_fetch_add(&下一工具取消标识, 1);
    令牌->下一个 = 工具取消列表;
    工具取消列表 = 令牌;
    pthread_mutex_unlock(&工具取消锁);
    return 令牌->标识;
}

static void 注销工具取消(uint64_t 标识)
{
    if (!标识) {
        return;
    }
    pthread_mutex_lock(&工具取消锁);
    工具取消令牌 **游标 = &工具取消列表;
    while (*游标 && (*游标)->标识 != 标识) {
        游标 = &(*游标)->下一个;
    }
    工具取消令牌 *命中 = *游标;
    if (命中) {
        *游标 = 命中->下一个;
    }
    pthread_mutex_unlock(&工具取消锁);
    free(命中);
}

static bool 查询工具取消(uint64_t 标识)
{
    if (!标识) {
        return false;
    }
    bool 取消 = false;
    pthread_mutex_lock(&工具取消锁);
    for (工具取消令牌 *令牌 = 工具取消列表; 令牌;
         令牌 = 令牌->下一个) {
        if (令牌->标识 == 标识) {
            取消 = 令牌->检查(令牌->用户);
            break;
        }
    }
    pthread_mutex_unlock(&工具取消锁);
    return 取消;
}

static int 代理工具执行(void *用户, const char *参数JSON,
                        ag_tool_output *输出, const ag_tool_exec *执行,
                        ag_error *错误)
{
    代理工具 *工具 = (代理工具 *)用户;
    if (!工具 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote tool");
        return AG_ERR_INVALID;
    }
    if (!工具->调用者) {
        设置错误(错误, AG_ERR_INVALID, "remote tool has no owner");
        return AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_uint(文档, 根, "callback", 工具->回调标识);
    添加串(文档, 根, "args", 参数JSON ? 参数JSON : "{}");
    const ag_runtime_context *运行时 = 取线程运行时();
    添加串(文档, 根, "workspace",
           运行时 && 运行时->工作区[0] ? 运行时->工作区 : ".");
    添加串(文档, 根, "session",
           运行时 ? 运行时->会话标识 : "");
    添加串(文档, 根, "session_path",
           运行时 ? 运行时->会话路径 : "");
    uint64_t 取消令牌 =
        执行 && 执行->取消检查
            ? 注册工具取消(执行->取消检查, 执行->取消用户)
            : 0;
    if (取消令牌) {
        yyjson_mut_obj_add_uint(文档, 根, "cancel_token", 取消令牌);
    }
    if (执行 && 执行->工具调用标识 && *执行->工具调用标识) {
        添加串(文档, 根, "call_id", 执行->工具调用标识);
    }
    ag_buf 编码;
    初始化缓冲(&编码);
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    int 结果码 = AG_ERR_INVALID;
    if (文本 && 缓冲追加(&编码, 文本, 长度)) {
        ag_buf 响应;
        初始化缓冲(&响应);
        ag_error 调用错误;
        清空错误(&调用错误);
        bool 成功 = 工具->环境 && 工具->环境->反向调用 &&
                    工具->环境->反向调用(工具->环境->用户, 工具->调用者,
                                      "agent.tool", "execute",
                                      编码.数据, 编码.长度, &响应,
                                      &调用错误);
        if (成功) {
            yyjson_doc *回包 = yyjson_read(
                响应.数据 ? 响应.数据 : "{}",
                响应.数据 ? 响应.长度 : 2, 0);
            if (回包) {
                yyjson_val *回根 = yyjson_doc_get_root(回包);
                结果码 = (int)取整(回根, "status", AG_OK);
                输出->是错误 = 取布尔(回根, "is_error", false);
                const char *结果文本 = 取串(回根, "text");
                if (结果文本) {
                    输出->文本 = 复制文本(结果文本);
                }
                yyjson_doc_free(回包);
            } else {
                结果码 = AG_ERR_IO;
            }
        } else {
            /* 传输层失败（含大响应回退的 AG_ERR_LIMIT）必须保留真实状态码，
             * 否则大结果会被误报成 AG_ERR_INVALID。 */
            结果码 = 调用错误.代码 ? 调用错误.代码 : AG_ERR_IO;
        }
        if (结果码 != AG_OK && 调用错误.消息[0]) {
            设置错误(错误, (ag_status)结果码, "%s", 调用错误.消息);
        }
        /* 工具失败时也必须给调用方一段可读文本；否则 agent.react 会写出
         * 一张“错误但内容空白”的工具卡片。 */
        if (结果码 != AG_OK && !输出->文本) {
            输出->文本 = 复制文本(调用错误.消息[0]
                                      ? 调用错误.消息
                                      : "Tool execution failed.");
        }
        释放缓冲(&响应);
    }
    注销工具取消(取消令牌);
    free(文本);
    释放缓冲(&编码);
    return 结果码;
}

typedef struct 工作区方法上下文 {
    const ag_workspace_binding *绑定;
    yyjson_val *根;
} 工作区方法上下文;

typedef int (*工作区方法_fn)(工作区方法上下文 *上下文, ag_buf *响应,
                              ag_error *错误);

static int 工作区方法_get(工作区方法上下文 *上下文, ag_buf *响应,
                         ag_error *错误)
{
    yyjson_mut_doc *回包 = yyjson_mut_doc_new(NULL);
    if (!回包) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(回包);
    yyjson_mut_doc_set_root(回包, 对象);
    添加串(回包, 对象, "path",
           上下文->绑定->操作->路径
               ? 上下文->绑定->操作->路径(上下文->绑定->状态) : ".");
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 工作区方法_set(工作区方法上下文 *上下文, ag_buf *响应,
                         ag_error *错误)
{
    (void)响应;
    const char *路径 = 取串(上下文->根, "path");
    return 路径 && 上下文->绑定->操作->设置路径
               ? 上下文->绑定->操作->设置路径(上下文->绑定->状态, 路径,
                                              错误)
               : AG_ERR_INVALID;
}

typedef struct 工作区方法表项 {
    const char *方法;
    工作区方法_fn 处理;
} 工作区方法表项;

static const 工作区方法表项 工作区方法表[] = {
    {"get", 工作区方法_get},
    {"set", 工作区方法_set},
};

static int 服务工作区(远端服务环境 *环境, const char *方法,
                     const void *主体, size_t 长度, ag_buf *响应,
                     ag_error *错误)
{
    const ag_workspace_binding *绑定 =
        (const ag_workspace_binding *)环境->取接口(环境->用户, "workspace");
    if (!绑定 || !绑定->操作) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "workspace unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    工作区方法上下文 上下文 = {.绑定 = 绑定, .根 = 根};
    int 结果码 = AG_ERR_UNSUPPORTED;
    for (size_t 索引 = 0;
         索引 < sizeof(工作区方法表) / sizeof(工作区方法表[0]); 索引++) {
        if (strcmp(方法, 工作区方法表[索引].方法) == 0) {
            结果码 = 工作区方法表[索引].处理(&上下文, 响应, 错误);
            break;
        }
    }
    yyjson_doc_free(文档);
    return 结果码;
}

typedef struct 配置方法上下文 {
    const ag_agent_config_binding *绑定;
} 配置方法上下文;

static int 配置方法_get(配置方法上下文 *上下文, const void *主体, size_t 长度,
                     ag_buf *响应, ag_error *错误)
{
    (void)主体;
    (void)长度;
    const ag_agent_config_binding *绑定 = 上下文->绑定;
    const ag_config *配置 = 绑定->操作->取
                                ? 绑定->操作->取(绑定->状态) : NULL;
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "agent config is not initialized");
        return AG_ERR_INVALID;
    }
    char *文本 = 序列化配置(配置, 错误);
    if (!文本) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_NOMEM;
    }
    bool 成功 = 响应 && 缓冲追加(响应, 文本, strlen(文本));
    free(文本);
    return 成功 || !响应 ? AG_OK : AG_ERR_NOMEM;
}

static int 配置方法_set(配置方法上下文 *上下文, const void *主体, size_t 长度,
                     ag_buf *响应, ag_error *错误)
{
    (void)响应;
    const ag_agent_config_binding *绑定 = 上下文->绑定;
    ag_config 配置;
    初始化配置(&配置);
    配置默认值(&配置);
    int 结果码 = 解析配置文本(&配置, 主体 ? (const char *)主体 : "{}",
                              主体 ? 长度 : 2, 错误);
    if (结果码 == AG_OK && 绑定->操作->设置) {
        结果码 = 绑定->操作->设置(绑定->状态, &配置, 错误);
    } else if (结果码 == AG_OK) {
        结果码 = AG_ERR_UNSUPPORTED;
    }
    释放配置(&配置);
    return 结果码;
}

typedef int (*配置方法_fn)(配置方法上下文 *上下文, const void *主体,
                            size_t 长度, ag_buf *响应, ag_error *错误);

typedef struct 配置方法表项 {
    const char *方法;
    配置方法_fn 处理;
} 配置方法表项;

static const 配置方法表项 配置方法表[] = {
    {"get", 配置方法_get},
    {"set", 配置方法_set},
};

static int 服务配置(远端服务环境 *环境, const char *方法,
                   const void *主体, size_t 长度, ag_buf *响应,
                   ag_error *错误)
{
    const ag_agent_config_binding *绑定 =
        (const ag_agent_config_binding *)环境->取接口(环境->用户,
                                                      "agent.config");
    if (!绑定 || !绑定->操作) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent config unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    配置方法上下文 上下文 = {.绑定 = 绑定};
    for (size_t 索引 = 0;
         索引 < sizeof(配置方法表) / sizeof(配置方法表[0]); 索引++) {
        if (strcmp(方法, 配置方法表[索引].方法) == 0) {
            return 配置方法表[索引].处理(&上下文, 主体, 长度, 响应, 错误);
        }
    }
    return AG_ERR_UNSUPPORTED;
}

typedef struct 任务方法上下文 {
    const ag_jobs_ops *操作;
    const char *工作区;
    const char *标识;
    yyjson_val *根;
} 任务方法上下文;

typedef int (*任务方法_fn)(任务方法上下文 *上下文, ag_buf *响应,
                            ag_error *错误);

static const char *任务工作区(const 任务方法上下文 *上下文)
{
    return 上下文->工作区 ? 上下文->工作区 : ".";
}

static int 任务方法_启动(任务方法上下文 *上下文, ag_buf *响应,
                       ag_error *错误)
{
    const char *命令 = 取串(上下文->根, "command");
    const char *会话 = 取串(上下文->根, "session");
    char 任务标识[AG_JOB_ID_MAX] = {0};
    int 结果码 = 上下文->操作->启动
                     ? 上下文->操作->启动(
                           NULL, 任务工作区(上下文), 命令 ? 命令 : "",
                           会话 ? 会话 : "", 任务标识, sizeof(任务标识),
                           错误)
                     : AG_ERR_UNSUPPORTED;
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        添加串(回包, 对象, "id", 任务标识);
        追加响应(响应, 回包, 错误);
    }
    return 结果码;
}

static int 任务方法_状态(任务方法上下文 *上下文, ag_buf *响应,
                       ag_error *错误)
{
    ag_job_info 信息;
    int 结果码 = 上下文->操作->状态 && 上下文->标识
                     ? 上下文->操作->状态(
                           NULL, 任务工作区(上下文), 上下文->标识, &信息,
                           错误)
                     : AG_ERR_UNSUPPORTED;
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_obj_add_val(回包, 对象, "job",
                               任务信息到JSON(回包, &信息));
        追加响应(响应, 回包, 错误);
    }
    return 结果码;
}

static int 任务方法_输出(任务方法上下文 *上下文, ag_buf *响应,
                       ag_error *错误)
{
    if (!上下文->标识) {
        return AG_ERR_UNSUPPORTED;
    }
    size_t 容量 = (size_t)取整(上下文->根, "capacity", 16384);
    if (容量 == 0 || 容量 > 1024u * 1024u) {
        容量 = 16384;
    }
    char *输出 = malloc(容量);
    if (!输出) {
        return AG_ERR_NOMEM;
    }
    int64_t 新偏移 = 0;
    bool 有更多 = false;
    bool 已完成 = false;
    int 结果码 = 上下文->操作->输出
                     ? 上下文->操作->输出(
                           NULL, 任务工作区(上下文), 上下文->标识,
                           取整(上下文->根, "offset", 0), 输出, 容量,
                           &新偏移, &有更多, &已完成, 错误)
                     : AG_ERR_UNSUPPORTED;
    if (结果码 == AG_OK) {
        输出[容量 - 1] = '\0';
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        添加串(回包, 对象, "output", 输出);
        yyjson_mut_obj_add_int(回包, 对象, "offset", 新偏移);
        yyjson_mut_obj_add_bool(回包, 对象, "more", 有更多);
        yyjson_mut_obj_add_bool(回包, 对象, "done", 已完成);
        追加响应(响应, 回包, 错误);
    }
    free(输出);
    return 结果码;
}

static int 任务方法_终止(任务方法上下文 *上下文, ag_buf *响应,
                       ag_error *错误)
{
    (void)响应;
    return 上下文->操作->终止 && 上下文->标识
               ? 上下文->操作->终止(NULL, 任务工作区(上下文),
                                     上下文->标识, 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 任务方法_列表(任务方法上下文 *上下文, ag_buf *响应,
                       ag_error *错误)
{
    ag_job_info *列表 = NULL;
    size_t 数量 = 0;
    int 结果码 = 上下文->操作->列表
                     ? 上下文->操作->列表(NULL, 任务工作区(上下文),
                                           &列表, &数量, 错误)
                     : AG_ERR_UNSUPPORTED;
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_val *数组 = yyjson_mut_arr(回包);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_mut_arr_add_val(数组,
                                   任务信息到JSON(回包, &列表[索引]));
        }
        yyjson_mut_obj_add_val(回包, 对象, "jobs", 数组);
        追加响应(响应, 回包, 错误);
        if (上下文->操作->释放列表) {
            上下文->操作->释放列表(列表, 数量);
        }
    }
    return 结果码;
}

typedef struct 任务方法表项 {
    const char *方法;
    任务方法_fn 处理;
} 任务方法表项;

static const 任务方法表项 任务方法表[] = {
    {"start", 任务方法_启动},
    {"status", 任务方法_状态},
    {"output", 任务方法_输出},
    {"kill", 任务方法_终止},
    {"list", 任务方法_列表},
};

static int 服务任务(远端服务环境 *环境, const char *方法,
                   const void *主体, size_t 长度, ag_buf *响应,
                   ag_error *错误)
{
    const ag_jobs_ops *操作 =
        (const ag_jobs_ops *)环境->取接口(环境->用户, "jobs");
    if (!操作) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "jobs unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    任务方法上下文 上下文 = {
        .操作 = 操作,
        .工作区 = 取串(根, "workspace"),
        .标识 = 取串(根, "id"),
        .根 = 根,
    };
    int 结果码 = AG_ERR_UNSUPPORTED;
    for (size_t 索引 = 0;
         索引 < sizeof(任务方法表) / sizeof(任务方法表[0]); 索引++) {
        if (strcmp(方法, 任务方法表[索引].方法) == 0) {
            结果码 = 任务方法表[索引].处理(&上下文, 响应, 错误);
            break;
        }
    }
    yyjson_doc_free(文档);
    return 结果码;
}

static int 服务运行时工具(远端服务环境 *环境, const char *方法,
                        const void *主体, size_t 长度, ag_buf *响应,
                        ag_error *错误)
{
    const ag_runtime_tools_binding *绑定 =
        (const ag_runtime_tools_binding *)环境->取接口(环境->用户,
                                                      "runtime-tools");
    if (!绑定 || !绑定->操作) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "runtime tools unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    const char *工作区 = 取串(根, "workspace");
    const char *会话 = 取串(根, "session");
    int 结果码 = AG_ERR_UNSUPPORTED;
    if (strcmp(方法, "count") == 0) {
        size_t 数量 = 绑定->操作->数量
                          ? 绑定->操作->数量(绑定->状态,
                                            工作区 ? 工作区 : ".",
                                            会话 ? 会话 : "")
                          : 0;
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_obj_add_uint(回包, yyjson_mut_doc_get_root(回包),
                                "count", 数量);
        追加响应(响应, 回包, 错误);
        结果码 = AG_OK;
    } else if (strcmp(方法, "get") == 0) {
        size_t 序号 = (size_t)取整(根, "index", 0);
        const ag_tool_spec *规格 =
            绑定->操作->取 ? 绑定->操作->取(绑定->状态,
                                          工作区 ? 工作区 : ".",
                                          会话 ? 会话 : "", 序号)
                           : NULL;
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_obj_add_val(回包, yyjson_mut_doc_get_root(回包), "tool",
                               工具到JSON(回包, 规格,
                                          当前代理配置(环境)));
        追加响应(响应, 回包, 错误);
        结果码 = AG_OK;
    } else if (strcmp(方法, "owns") == 0) {
        const char *名称 = 取串(根, "name");
        bool 拥有 = 绑定->操作->拥有 && 名称 &&
                    绑定->操作->拥有(绑定->状态, 工作区 ? 工作区 : ".",
                                    会话 ? 会话 : "", 名称);
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_obj_add_bool(回包, yyjson_mut_doc_get_root(回包),
                                "owns", 拥有);
        追加响应(响应, 回包, 错误);
        结果码 = AG_OK;
    } else if (strcmp(方法, "call") == 0) {
        const char *名称 = 取串(根, "name");
        char *参数文本 = 取参数文本(根, "args");
        const char *参数 = 参数文本;
        if (!名称 || !绑定->操作->调用) {
            结果码 = AG_ERR_INVALID;
        } else {
            ag_tool_output 输出 = {0};
            ag_tool_exec 执行 = {0};
            const ag_agent_config_binding *配置 =
                (const ag_agent_config_binding *)环境->取接口(
                    环境->用户, "agent.config");
            if (配置 && 配置->操作 && 配置->操作->取) {
                执行.配置 = 配置->操作->取(配置->状态);
            }
            结果码 = 绑定->操作->调用(绑定->状态,
                                     工作区 ? 工作区 : ".",
                                     会话 ? 会话 : "", 名称,
                                     参数 ? 参数 : "{}", &输出, &执行,
                                     错误);
            yyjson_mut_doc *回包 = 新响应(NULL);
            yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
            yyjson_mut_obj_add_int(回包, 对象, "status", 结果码);
            yyjson_mut_obj_add_bool(回包, 对象, "is_error", 输出.是错误);
            添加串(回包, 对象, "text", 输出.文本);
            追加响应(响应, 回包, 错误);
            释放工具输出(&输出);
        }
        free(参数文本);
    }
    yyjson_doc_free(文档);
    return 结果码;
}

static int 服务设备控制(远端服务环境 *环境, const char *方法,
                      const void *主体, size_t 长度, ag_buf *响应,
                      ag_error *错误)
{
    const ag_device_control_binding *绑定 =
        (const ag_device_control_binding *)环境->取接口(环境->用户,
                                                   "device.control");
    if (!绑定 || !绑定->操作 || !绑定->操作->请求) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "device control unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    if (strcmp(方法, "request") != 0) {
        return AG_ERR_UNSUPPORTED;
    }
    char *请求 = malloc(长度 + 1);
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (长度 > 0 && 主体) {
        memcpy(请求, 主体, 长度);
    }
    请求[长度] = '\0';
    int 结果码 = 绑定->操作->请求(绑定->状态, 请求, 响应, 错误);
    free(请求);
    return 结果码;
}

static int 服务浏览器控制(远端服务环境 *环境, const char *方法,
                      const void *主体, size_t 长度, ag_buf *响应,
                      ag_error *错误)
{
    const ag_browser_control_binding *绑定 =
        (const ag_browser_control_binding *)环境->取接口(
            环境->用户, "browser.control");
    if (!绑定 || !绑定->操作 || !绑定->操作->请求) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "browser control unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    if (strcmp(方法, "request") != 0) {
        return AG_ERR_UNSUPPORTED;
    }
    char *请求 = malloc(长度 + 1);
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (长度 > 0 && 主体) {
        memcpy(请求, 主体, 长度);
    }
    请求[长度] = '\0';
    int 结果码 = 绑定->操作->请求(绑定->状态, 请求, 响应, 错误);
    free(请求);
    return 结果码;
}

static int 服务设备输入(远端服务环境 *环境, const char *方法,
                      const void *主体, size_t 长度, ag_buf *响应,
                      ag_error *错误)
{
    const ag_device_input_binding *绑定 =
        (const ag_device_input_binding *)环境->取接口(环境->用户,
                                                  "device.input");
    if (!绑定 || !绑定->操作 || !绑定->操作->请求) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "device input unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    if (strcmp(方法, "request") != 0) {
        return AG_ERR_UNSUPPORTED;
    }
    char *请求 = malloc(长度 + 1);
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (长度 > 0 && 主体) {
        memcpy(请求, 主体, 长度);
    }
    请求[长度] = '\0';
    int 结果码 = 绑定->操作->请求(绑定->状态, 请求, 响应, 错误);
    free(请求);
    return 结果码;
}

static int 服务感知媒体(远端服务环境 *环境, const char *方法,
                      const void *主体, size_t 长度, ag_buf *响应,
                      ag_error *错误)
{
    const ag_perception_media_binding *绑定 =
        (const ag_perception_media_binding *)环境->取接口(
            环境->用户, "perception.media");
    if (!绑定 || !绑定->操作 || !绑定->操作->取媒体) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "perception media unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    if (strcmp(方法, "request") != 0) {
        return AG_ERR_UNSUPPORTED;
    }
    char *请求 = malloc(长度 + 1);
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (长度 > 0 && 主体) {
        memcpy(请求, 主体, 长度);
    }
    请求[长度] = '\0';
    int 结果码 = 绑定->操作->取媒体(绑定->状态, 请求, 响应, 错误);
    free(请求);
    return 结果码;
}

static int 服务设备访问(远端服务环境 *环境, const char *方法,
                      const void *主体, size_t 长度, ag_buf *响应,
                      ag_error *错误)
{
    const ag_device_access_binding *绑定 =
        (const ag_device_access_binding *)环境->取接口(环境->用户,
                                                  "device.access");
    if (!绑定 || !绑定->操作) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "device access unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    char *请求 = malloc(长度 + 1);
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (长度 > 0 && 主体) {
        memcpy(请求, 主体, 长度);
    }
    请求[长度] = '\0';
    int 结果码 = AG_ERR_UNSUPPORTED;
    if (strcmp(方法, "status") == 0 && 绑定->操作->状态) {
        结果码 = 绑定->操作->状态(绑定->状态, 请求, 响应, 错误);
    } else if (strcmp(方法, "request") == 0 && 绑定->操作->请求) {
        结果码 = 绑定->操作->请求(绑定->状态, 请求, 响应, 错误);
    }
    free(请求);
    return 结果码;
}

static int 服务后台控制(远端服务环境 *环境, const char *方法,
                      const void *主体, size_t 长度, ag_buf *响应,
                      ag_error *错误)
{
    const ag_background_control_binding *绑定 =
        (const ag_background_control_binding *)环境->取接口(
            环境->用户, "background.control");
    if (!绑定 || !绑定->操作 || !绑定->操作->请求) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "background control unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    if (strcmp(方法, "request") != 0) {
        return AG_ERR_UNSUPPORTED;
    }
    char *请求 = malloc(长度 + 1);
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (长度 > 0 && 主体) {
        memcpy(请求, 主体, 长度);
    }
    请求[长度] = '\0';
    int 结果码 = 绑定->操作->请求(绑定->状态, 请求, 响应, 错误);
    free(请求);
    return 结果码;
}

static int 服务用户输入(远端服务环境 *环境, const char *方法,
                      const void *主体, size_t 长度, ag_buf *响应,
                      ag_error *错误)
{
    const ag_user_input_binding *绑定 =
        (const ag_user_input_binding *)环境->取接口(环境->用户,
                                                   "user-input");
    if (!绑定 || !绑定->操作 || !绑定->操作->询问) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "user input unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    if (strcmp(方法, "ask") != 0) {
        return AG_ERR_UNSUPPORTED;
    }
    yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    const char *会话 = 取串(根, "session");
    const char *提示 = 取串(根, "prompt");
    const char *占位 = 取串(根, "placeholder");
    const char *选项 = 取串(根, "options");
    bool 多选 = 取布尔(根, "multiple", false);
    char 回答[4096] = {0};
    ag_error 询问错误;
    清空错误(&询问错误);
    bool 成功 = 绑定->操作->询问(绑定->状态, 会话 ? 会话 : "",
                                提示 ? 提示 : "", 占位 ? 占位 : "",
                                选项, 多选, 回答, sizeof(回答),
                                &询问错误);
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_bool(回包, 对象, "ok", 成功);
    添加串(回包, 对象, "answer", 回答);
    添加串(回包, 对象, "error", 询问错误.消息);
    追加响应(响应, 回包, 错误);
    yyjson_doc_free(文档);
    return AG_OK;
}

typedef struct 会话方法上下文 {
    ag_session_manager *管理器;
    const ag_session_manager_ops *操作;
} 会话方法上下文;

typedef int (*会话方法_fn)(会话方法上下文 *上下文, yyjson_val *根,
                            ag_buf *响应, ag_error *错误);

static int 会话方法_列出(会话方法上下文 *上下文, yyjson_val *根,
                       ag_buf *响应, ag_error *错误)
{
    (void)根;
    ag_session_info *列表 = NULL;
    size_t 数量 = 0;
    int 结果码 = 上下文->操作->列出
                     ? 上下文->操作->列出(上下文->管理器->状态, &列表,
                                           &数量, 错误)
                     : AG_ERR_UNSUPPORTED;
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_val *数组 = yyjson_mut_arr(回包);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_mut_arr_add_val(数组,
                                   会话信息到JSON(回包, &列表[索引]));
        }
        yyjson_mut_obj_add_val(回包, 对象, "sessions", 数组);
        追加响应(响应, 回包, 错误);
        if (上下文->操作->释放列表) {
            上下文->操作->释放列表(上下文->管理器->状态, 列表, 数量);
        }
    }
    return 结果码;
}

static int 会话方法_列出目录(会话方法上下文 *上下文, yyjson_val *根,
                           ag_buf *响应, ag_error *错误)
{
    const char *目录 = 取串(根, "dir");
    ag_session_info *列表 = NULL;
    size_t 数量 = 0;
    int 结果码 = AG_ERR_UNSUPPORTED;
    if (上下文->操作->列出目录 && 目录) {
        结果码 = 上下文->操作->列出目录(上下文->管理器->状态, 目录,
                                         &列表, &数量, 错误);
    }
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_val *数组 = yyjson_mut_arr(回包);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_mut_arr_add_val(数组,
                                   会话信息到JSON(回包, &列表[索引]));
        }
        yyjson_mut_obj_add_val(回包, 对象, "sessions", 数组);
        追加响应(响应, 回包, 错误);
        if (上下文->操作->释放列表) {
            上下文->操作->释放列表(上下文->管理器->状态, 列表, 数量);
        }
    }
    return 结果码;
}

static int 会话方法_创建(会话方法上下文 *上下文, yyjson_val *根,
                       ag_buf *响应, ag_error *错误)
{
    (void)根;
    char 标识[AG_SESSION_ID_MAX] = {0};
    int 结果码 = 上下文->操作->创建
                     ? 上下文->操作->创建(上下文->管理器->状态, 标识,
                                           sizeof(标识), 错误)
                     : AG_ERR_UNSUPPORTED;
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        添加串(回包, yyjson_mut_doc_get_root(回包), "id", 标识);
        追加响应(响应, 回包, 错误);
    }
    return 结果码;
}

static int 会话方法_分叉(会话方法上下文 *上下文, yyjson_val *根,
                       ag_buf *响应, ag_error *错误)
{
    char 标识[AG_SESSION_ID_MAX] = {0};
    const char *源文件 = 取串(根, "source");
    const char *标题 = 取串(根, "title");
    int 结果码 = AG_ERR_UNSUPPORTED;
    if (上下文->操作->从文件创建 && 源文件) {
        结果码 = 上下文->操作->从文件创建(
            上下文->管理器->状态, 源文件, 标题, 标识, sizeof(标识), 错误);
    }
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        添加串(回包, yyjson_mut_doc_get_root(回包), "id", 标识);
        追加响应(响应, 回包, 错误);
    }
    return 结果码;
}

static int 会话方法_打开(会话方法上下文 *上下文, yyjson_val *根,
                       ag_buf *响应, ag_error *错误)
{
    (void)响应;
    const char *标识 = 取串(根, "id");
    return 上下文->操作->打开 && 标识
               ? 上下文->操作->打开(上下文->管理器->状态, 标识, 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 会话方法_删除(会话方法上下文 *上下文, yyjson_val *根,
                       ag_buf *响应, ag_error *错误)
{
    (void)响应;
    const char *标识 = 取串(根, "id");
    return 上下文->操作->删除 && 标识
               ? 上下文->操作->删除(上下文->管理器->状态, 标识, 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 会话方法_重命名(会话方法上下文 *上下文, yyjson_val *根,
                         ag_buf *响应, ag_error *错误)
{
    (void)响应;
    const char *标识 = 取串(根, "id");
    const char *标题 = 取串(根, "title");
    return 上下文->操作->重命名 && 标识 && 标题
               ? 上下文->操作->重命名(上下文->管理器->状态, 标识, 标题,
                                      错误)
               : AG_ERR_UNSUPPORTED;
}

static int 会话方法_当前(会话方法上下文 *上下文, yyjson_val *根,
                       ag_buf *响应, ag_error *错误)
{
    (void)根;
    ag_session_info 信息;
    int 结果码 = 上下文->操作->当前
                     ? 上下文->操作->当前(上下文->管理器->状态, &信息,
                                          错误)
                     : AG_ERR_UNSUPPORTED;
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_obj_add_val(回包, yyjson_mut_doc_get_root(回包),
                               "session", 会话信息到JSON(回包, &信息));
        追加响应(响应, 回包, 错误);
    }
    return 结果码;
}

static int 会话方法_路径(会话方法上下文 *上下文, yyjson_val *根,
                       ag_buf *响应, ag_error *错误)
{
    (void)根;
    char 路径[PATH_MAX] = {0};
    int 结果码 = 上下文->操作->当前会话路径
                     ? 上下文->操作->当前会话路径(
                          上下文->管理器->状态, 路径, sizeof(路径), 错误)
                     : AG_ERR_UNSUPPORTED;
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        添加串(回包, yyjson_mut_doc_get_root(回包), "path", 路径);
        追加响应(响应, 回包, 错误);
    }
    return 结果码;
}

static int 会话方法_截断(会话方法上下文 *上下文, yyjson_val *根,
                       ag_buf *响应, ag_error *错误)
{
    (void)响应;
    return 上下文->操作->截断最后一轮
               ? 上下文->操作->截断最后一轮(上下文->管理器->状态,
                                            取串(根, "skip"), 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 会话方法_历史(会话方法上下文 *上下文, yyjson_val *根,
                       ag_buf *响应, ag_error *错误)
{
    char *JSON = 上下文->操作->历史JSON
                     ? 上下文->操作->历史JSON(上下文->管理器->状态,
                                              取串(根, "workspace"),
                                              取串(根, "session"), 错误)
                     : NULL;
    if (!JSON) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *回包 = 新响应(NULL);
    添加串(回包, yyjson_mut_doc_get_root(回包), "json", JSON);
    追加响应(响应, 回包, 错误);
    free(JSON);
    return AG_OK;
}

/* 整份历史 JSON 可能超过 IPC arena。按字节分块返回同一份历史字符串的
 * 子串，由前端拼接；这样不改变历史格式，也不需要重写 session 存储。 */
static int 会话方法_历史分块(会话方法上下文 *上下文, yyjson_val *根,
                          ag_buf *响应, ag_error *错误)
{
    if (!上下文->操作->历史JSON) {
        return AG_ERR_UNSUPPORTED;
    }
    char *JSON = 上下文->操作->历史JSON(上下文->管理器->状态,
                                       取串(根, "workspace"),
                                       取串(根, "session"), 错误);
    if (!JSON) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    size_t 总长 = strlen(JSON);
    int64_t 偏移值 = 值整数(yyjson_obj_get(根, "offset"), 0);
    int64_t 限制值 = 值整数(yyjson_obj_get(根, "limit"), 512 * 1024);
    size_t 偏移 = 偏移值 > 0 ? (size_t)偏移值 : 0;
    size_t 限制 = 限制值 > 0 ? (size_t)限制值 : 512u * 1024u;
    if (限制 > 512u * 1024u) {
        限制 = 512u * 1024u;
    }
    if (偏移 > 总长) {
        偏移 = 总长;
    }
    size_t 取长 = 总长 - 偏移;
    if (取长 > 限制) {
        取长 = 限制;
    }
    char *块 = malloc(取长 + 1);
    if (!块) {
        free(JSON);
        return AG_ERR_NOMEM;
    }
    if (取长) {
        memcpy(块, JSON + 偏移, 取长);
    }
    块[取长] = '\0';
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_val *根包 = yyjson_mut_doc_get_root(回包);
    添加串(回包, 根包, "chunk", 块);
    yyjson_mut_obj_add_uint(回包, 根包, "next", 偏移 + 取长);
    yyjson_mut_obj_add_uint(回包, 根包, "total", 总长);
    yyjson_mut_obj_add_bool(回包, 根包, "done", 偏移 + 取长 >= 总长);
    free(块);
    free(JSON);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 会话方法_管理器(会话方法上下文 *上下文, yyjson_val *根,
                         ag_buf *响应, ag_error *错误)
{
    (void)上下文;
    (void)根;
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_obj_add_bool(回包, yyjson_mut_doc_get_root(回包),
                            "found", true);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

typedef struct 会话方法表项 {
    const char *方法;
    会话方法_fn 处理;
} 会话方法表项;

static const 会话方法表项 会话方法表[] = {
    {"session.list", 会话方法_列出},
    {"session.list_dir", 会话方法_列出目录},
    {"session.create", 会话方法_创建},
    {"session.fork", 会话方法_分叉},
    {"session.open", 会话方法_打开},
    {"session.delete", 会话方法_删除},
    {"session.rename", 会话方法_重命名},
    {"session.current", 会话方法_当前},
    {"session.path", 会话方法_路径},
    {"session.truncate", 会话方法_截断},
    {"session.history", 会话方法_历史},
    {"session.history_chunk", 会话方法_历史分块},
    {"find_session_manager", 会话方法_管理器},
    {"get_session_manager", 会话方法_管理器},
};

static int 域会话方法(远端服务环境 *环境,
                     const ag_agent_domain_binding *域, const char *方法,
                     yyjson_val *根, ag_buf *响应, ag_error *错误)
{
    (void)环境;
    ag_session_manager *管理器 = NULL;
    if (域->操作->查找会话管理器) {
        管理器 = 域->操作->查找会话管理器(域->状态);
    }
    if (!管理器 || !管理器->操作) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session manager unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    会话方法上下文 上下文 = {
        .管理器 = 管理器,
        .操作 = 管理器->操作,
    };
    for (size_t 索引 = 0;
         索引 < sizeof(会话方法表) / sizeof(会话方法表[0]); 索引++) {
        if (strcmp(方法, 会话方法表[索引].方法) == 0) {
            return 会话方法表[索引].处理(&上下文, 根, 响应, 错误);
        }
    }
    return AG_ERR_UNSUPPORTED;
}

typedef struct 运行时方法上下文 {
    远端服务环境 *环境;
    const ag_session_runtime_binding *绑定;
    const ag_session_runtime_ops *操作;
    const char *工作区;
    const char *会话;
    yyjson_val *根;
} 运行时方法上下文;

typedef int (*运行时方法_fn)(运行时方法上下文 *上下文, ag_buf *响应,
                              ag_error *错误);

static const char *运行时方法_工作区(const 运行时方法上下文 *上下文)
{
    return 上下文->工作区 ? 上下文->工作区 : ".";
}

static const char *运行时方法_会话(const 运行时方法上下文 *上下文)
{
    return 上下文->会话 ? 上下文->会话 : "";
}

static int 运行时方法_确保(运行时方法上下文 *上下文, ag_buf *响应,
                         ag_error *错误)
{
    (void)响应;
    return 上下文->操作->确保会话
               ? 上下文->操作->确保会话(
                    上下文->绑定->状态, 运行时方法_工作区(上下文),
                    运行时方法_会话(上下文), 取串(上下文->根, "path"), 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 运行时方法_启动(运行时方法上下文 *上下文, ag_buf *响应,
                         ag_error *错误)
{
    (void)响应;
    ag_attachment 附件[16];
    size_t 附件数量 = 0;
    memset(附件, 0, sizeof(附件));
    yyjson_val *数组 = yyjson_obj_get(上下文->根, "attachments");
    if (yyjson_is_arr(数组)) {
        size_t 数量 = yyjson_arr_size(数组);
        for (size_t 索引 = 0; 索引 < 数量 && 索引 < 16; 索引++) {
            yyjson_val *项 = yyjson_arr_get(数组, 索引);
            const char *路径 = 取串(项, "path");
            const char *MIME = 取串(项, "mime");
            附件[附件数量].路径 = (char *)(路径 ? 路径 : "");
            附件[附件数量].MIME = (char *)(MIME ? MIME : "");
            附件数量++;
        }
    }
    return 上下文->操作->启动回合
               ? 上下文->操作->启动回合(
                    上下文->绑定->状态, 运行时方法_工作区(上下文),
                    运行时方法_会话(上下文),
                    取串(上下文->根, "text") ? 取串(上下文->根, "text") : "",
                    附件, 附件数量, 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 运行时方法_取消(运行时方法上下文 *上下文, ag_buf *响应,
                         ag_error *错误)
{
    (void)响应;
    (void)错误;
    if (!上下文->操作->取消) {
        return AG_ERR_UNSUPPORTED;
    }
    上下文->操作->取消(上下文->绑定->状态, 运行时方法_工作区(上下文),
                       运行时方法_会话(上下文));
    return AG_OK;
}

static int 运行时方法_运行中(运行时方法上下文 *上下文, ag_buf *响应,
                           ag_error *错误)
{
    bool 运行中 = 上下文->操作->运行中 &&
                  上下文->操作->运行中(上下文->绑定->状态,
                                      运行时方法_工作区(上下文),
                                      运行时方法_会话(上下文));
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_obj_add_bool(回包, yyjson_mut_doc_get_root(回包),
                            "running", 运行中);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 运行时方法_任意运行中(运行时方法上下文 *上下文, ag_buf *响应,
                               ag_error *错误)
{
    bool 运行中 = 上下文->操作->任意运行中 &&
                  上下文->操作->任意运行中(上下文->绑定->状态);
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_obj_add_bool(回包, yyjson_mut_doc_get_root(回包),
                            "running", 运行中);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 运行时方法_代理(运行时方法上下文 *上下文, ag_buf *响应,
                         ag_error *错误)
{
    ag_agent *代理 = 上下文->操作->代理
                         ? 上下文->操作->代理(
                              上下文->绑定->状态, 运行时方法_工作区(上下文),
                              运行时方法_会话(上下文))
                         : NULL;
    uint64_t 标识 = 登记服务代理(上下文->环境, 代理,
                                 运行时方法_工作区(上下文),
                                 运行时方法_会话(上下文));
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_obj_add_uint(回包, yyjson_mut_doc_get_root(回包),
                            "agent", 标识);
    追加响应(响应, 回包, 错误);
    return 标识 ? AG_OK : AG_ERR_INVALID;
}

static int 运行时方法_释放代理(运行时方法上下文 *上下文, ag_buf *响应,
                             ag_error *错误)
{
    (void)响应;
    (void)错误;
    /* 先让运行时递减借用；即使失败也要注销旧 ID，绝不能保留悬空指针。 */
    if (上下文->操作->释放代理) {
        上下文->操作->释放代理(上下文->绑定->状态,
                                运行时方法_工作区(上下文),
                                运行时方法_会话(上下文));
    }
    注销服务代理(上下文->环境, 运行时方法_工作区(上下文),
                 运行时方法_会话(上下文));
    return AG_OK;
}

static int 运行时方法_丢弃(运行时方法上下文 *上下文, ag_buf *响应,
                         ag_error *错误)
{
    (void)响应;
    int 结果码 = 上下文->操作->丢弃会话
                     ? 上下文->操作->丢弃会话(
                          上下文->绑定->状态, 运行时方法_工作区(上下文),
                          运行时方法_会话(上下文), 错误)
                     : AG_ERR_UNSUPPORTED;
    if (结果码 == AG_OK) {
        注销服务代理(上下文->环境, 运行时方法_工作区(上下文),
                     运行时方法_会话(上下文));
    }
    return 结果码;
}

static int 运行时方法_读模型(运行时方法上下文 *上下文, ag_buf *响应,
                           ag_error *错误)
{
    char 档案[128] = {0};
    char 思考[32] = {0};
    int 结果码 = 上下文->操作->读取模型配置
                     ? 上下文->操作->读取模型配置(
                           上下文->绑定->状态, 运行时方法_工作区(上下文),
                           运行时方法_会话(上下文), 档案, sizeof(档案),
                           思考, sizeof(思考), 错误)
                     : AG_ERR_UNSUPPORTED;
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        添加串(回包, 对象, "profile", 档案);
        添加串(回包, 对象, "effort", 思考);
        追加响应(响应, 回包, 错误);
    }
    return 结果码;
}

static int 运行时方法_写模型(运行时方法上下文 *上下文, ag_buf *响应,
                           ag_error *错误)
{
    (void)响应;
    return 上下文->操作->设置模型配置
               ? 上下文->操作->设置模型配置(
                     上下文->绑定->状态, 运行时方法_工作区(上下文),
                     运行时方法_会话(上下文), 取串(上下文->根, "profile"),
                     取串(上下文->根, "effort"), 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 运行时方法_删模型(运行时方法上下文 *上下文, ag_buf *响应,
                           ag_error *错误)
{
    (void)响应;
    return 上下文->操作->删除模型配置
               ? 上下文->操作->删除模型配置(
                     上下文->绑定->状态, 运行时方法_工作区(上下文),
                     运行时方法_会话(上下文), 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 运行时方法_重建空闲(运行时方法上下文 *上下文, ag_buf *响应,
                             ag_error *错误)
{
    (void)响应;
    return 上下文->操作->重建空闲
               ? 上下文->操作->重建空闲(上下文->绑定->状态, 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 运行时方法_槽数量(运行时方法上下文 *上下文, ag_buf *响应,
                           ag_error *错误)
{
    size_t 数量 = 上下文->操作->槽数量
                      ? 上下文->操作->槽数量(上下文->绑定->状态) : 0;
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_obj_add_uint(回包, yyjson_mut_doc_get_root(回包),
                            "count", 数量);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 运行时方法_设置内部(运行时方法上下文 *上下文, ag_buf *响应,
                             ag_error *错误)
{
    (void)响应;
    return 上下文->操作->设置内部
               ? 上下文->操作->设置内部(
                     上下文->绑定->状态, 运行时方法_工作区(上下文),
                     运行时方法_会话(上下文),
                     取布尔(上下文->根, "internal", true), 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 运行时方法_注册进程(运行时方法上下文 *上下文, ag_buf *响应,
                             ag_error *错误)
{
    (void)响应;
    int 进程 = (int)取整(上下文->根, "pid", 0);
    return 上下文->操作->注册进程
               ? 上下文->操作->注册进程(
                     上下文->绑定->状态, 运行时方法_工作区(上下文),
                     运行时方法_会话(上下文), 进程)
               : AG_ERR_UNSUPPORTED;
}

static int 运行时方法_注销进程(运行时方法上下文 *上下文, ag_buf *响应,
                             ag_error *错误)
{
    (void)响应;
    (void)错误;
    if (!上下文->操作->注销进程) {
        return AG_ERR_UNSUPPORTED;
    }
    上下文->操作->注销进程(上下文->绑定->状态,
                            运行时方法_工作区(上下文),
                            (int)取整(上下文->根, "pid", 0));
    return AG_OK;
}

static int 运行时方法_查找进程(运行时方法上下文 *上下文, ag_buf *响应,
                             ag_error *错误)
{
    char 会话标识[AG_SESSION_ID_MAX] = {0};
    bool 找到 = 上下文->操作->查找进程会话 &&
                上下文->操作->查找进程会话(
                    上下文->绑定->状态, 运行时方法_工作区(上下文),
                    (int)取整(上下文->根, "pid", 0),
                    会话标识, sizeof(会话标识));
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_bool(回包, 对象, "found", 找到);
    添加串(回包, 对象, "session", 会话标识);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 运行时方法_追加界面事件(运行时方法上下文 *上下文,
                                 ag_buf *响应, ag_error *错误)
{
    (void)响应;
    const char *JSON = 取串(上下文->根, "json");
    return 上下文->操作->追加界面事件 && JSON
               ? 上下文->操作->追加界面事件(
                     上下文->绑定->状态, 运行时方法_工作区(上下文),
                     运行时方法_会话(上下文), JSON, 错误)
               : AG_ERR_UNSUPPORTED;
}

static int 运行时方法_工具任务列表(运行时方法上下文 *上下文,
                                 ag_buf *响应, ag_error *错误)
{
    if (!上下文->操作->工具任务列表) {
        return AG_ERR_UNSUPPORTED;
    }
    char *JSON = 上下文->操作->工具任务列表(
        上下文->绑定->状态, 运行时方法_工作区(上下文),
        运行时方法_会话(上下文), 错误);
    if (!JSON) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *回包 = 新响应(NULL);
    if (!回包) {
        free(JSON);
        return AG_ERR_NOMEM;
    }
    添加串(回包, yyjson_mut_doc_get_root(回包), "json", JSON);
    free(JSON);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

typedef struct 运行时方法表项 {
    const char *方法;
    运行时方法_fn 处理;
} 运行时方法表项;

static const 运行时方法表项 运行时方法表[] = {
    {"ensure", 运行时方法_确保},
    {"start", 运行时方法_启动},
    {"cancel", 运行时方法_取消},
    {"running", 运行时方法_运行中},
    {"any_running", 运行时方法_任意运行中},
    {"agent", 运行时方法_代理},
    {"release_agent", 运行时方法_释放代理},
    {"discard", 运行时方法_丢弃},
    {"read_model", 运行时方法_读模型},
    {"set_model", 运行时方法_写模型},
    {"delete_model", 运行时方法_删模型},
    {"rebuild_idle", 运行时方法_重建空闲},
    {"slot_count", 运行时方法_槽数量},
    {"set_internal", 运行时方法_设置内部},
    {"register_process", 运行时方法_注册进程},
    {"unregister_process", 运行时方法_注销进程},
    {"lookup_process", 运行时方法_查找进程},
    {"append_ui_event", 运行时方法_追加界面事件},
    {"tool_tasks", 运行时方法_工具任务列表},
};

static int 服务会话运行时(远端服务环境 *环境, const char *调用者,
                        const char *方法, const void *主体, size_t 长度,
                        ag_buf *响应, ag_error *错误)
{
    if (strcmp(方法, "set_internal") == 0) {
        const ag_session_runtime_binding *绑定 =
            (const ag_session_runtime_binding *)环境->取接口(
                环境->用户, "session-runtime");
        if (!绑定 || !绑定->操作 || !绑定->操作->设置内部) {
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "session runtime does not support internal sessions");
            return AG_ERR_UNSUPPORTED;
        }
        yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
        if (!文档) {
            return AG_ERR_INVALID;
        }
        yyjson_val *根 = yyjson_doc_get_root(文档);
        int 结果码 = 绑定->操作->设置内部(
            绑定->状态, 取串(根, "workspace") ? 取串(根, "workspace") : ".",
            取串(根, "session") ? 取串(根, "session") : "",
            取布尔(根, "internal", true), 错误);
        yyjson_doc_free(文档);
        return 结果码;
    }
    const ag_session_runtime_binding *绑定 =
        (const ag_session_runtime_binding *)环境->取接口(
            环境->用户, "session-runtime");
    if (!绑定 || !绑定->操作) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session runtime unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    const ag_session_runtime_ops *操作 = 绑定->操作;
    if (strcmp(方法, "set_callbacks") == 0) {
        复制字符串(环境->回调调用者, 调用者 ? 调用者 : "",
                   sizeof(环境->回调调用者));
        ag_runtime_callbacks 回调 = {
            .用户 = 环境,
            .事件 = 运行时事件回调,
            .授权 = 运行时授权回调,
            .完成 = 运行时完成回调,
        };
        return 操作->设置回调
                   ? 操作->设置回调(绑定->状态, &回调, 错误)
                   : AG_ERR_UNSUPPORTED;
    }
    yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    运行时方法上下文 上下文 = {
        .环境 = 环境,
        .绑定 = 绑定,
        .操作 = 操作,
        .工作区 = 取串(根, "workspace"),
        .会话 = 取串(根, "session"),
        .根 = 根,
    };
    int 结果码 = AG_ERR_UNSUPPORTED;
    for (size_t 索引 = 0;
         索引 < sizeof(运行时方法表) / sizeof(运行时方法表[0]); 索引++) {
        if (strcmp(方法, 运行时方法表[索引].方法) == 0) {
            结果码 = 运行时方法表[索引].处理(&上下文, 响应, 错误);
            break;
        }
    }
    yyjson_doc_free(文档);
    return 结果码;
}

typedef struct 服务动态提示 {
    远端服务环境 *环境;
    char *调用者;
    uint64_t 标识;
} 服务动态提示;

static char *服务动态提示取文本上下文(void *用户, const char *工作区,
                                    const char *会话标识, ag_error *错误)
{
    服务动态提示 *提供者 = (服务动态提示 *)用户;
    if (!提供者 || !提供者->环境 || !提供者->调用者) {
        设置错误(错误, AG_ERR_INVALID, "invalid dynamic prompt provider");
        return NULL;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    yyjson_mut_obj_add_uint(文档, 根, "provider", 提供者->标识);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    size_t 长度 = 0;
    char *请求 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!请求) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 提供者->环境->反向调用(
        提供者->环境->用户, 提供者->调用者, "agent.prompt", "context",
        请求, 长度, &响应, 错误);
    free(请求);
    char *文本 = NULL;
    if (成功) {
        yyjson_doc *回包 = 解析主体(响应.数据, 响应.长度, 错误);
        if (回包) {
            const char *结果 =
                取串(yyjson_doc_get_root(回包), "text");
            文本 = 复制文本(结果 ? 结果 : "");
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 文本;
}

static char *服务动态提示取文本(void *用户, ag_error *错误)
{
    return 服务动态提示取文本上下文(用户, 运行时工作区(),
                                      运行时会话标识(), 错误);
}

static void 服务动态提示释放(void *用户)
{
    服务动态提示 *提供者 = (服务动态提示 *)用户;
    if (!提供者) {
        return;
    }
    /* 这里不能反向调用插件：注销可能发生在插件停用/卸载过程中，插件
     * 主线程此时可能已经停摆，同步反向调用会把宿主的停用流程卡住。
     * 插件进程退出时 远端调用者_销毁 会回收本地提供者表。 */
    free(提供者->调用者);
    free(提供者);
}

static int 域方法_调用工具(远端服务环境 *环境,
                           const ag_agent_domain_binding *域,
                           const char *调用者, yyjson_val *根,
                           ag_buf *响应, ag_error *错误)
{
    const char *名称 = 取串(根, "name");
    char *参数文本 = 取参数文本(根, "args");
    const char *参数 = 参数文本;
    int 结果码 = AG_ERR_INVALID;
    if (名称 && 域->操作->调用工具) {
        ag_tool_output 输出 = {0};
        ag_tool_exec 执行 = {0};
        const ag_agent_config_binding *配置 =
            (const ag_agent_config_binding *)环境->取接口(
                环境->用户, "agent.config");
        if (配置 && 配置->操作 && 配置->操作->取) {
            执行.配置 = 配置->操作->取(配置->状态);
        }
        执行.插件上下文 = 环境->取所有者
                              ? 环境->取所有者(环境->用户,
                                             调用者 ? 调用者 : "")
                              : 0;
        结果码 = 域->操作->调用工具(域->状态, 名称,
                                   参数 ? 参数 : "{}", &执行, &输出,
                                   错误);
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_obj_add_int(回包, 对象, "status", 结果码);
        yyjson_mut_obj_add_bool(回包, 对象, "is_error", 输出.是错误);
        添加串(回包, 对象, "text", 输出.文本);
        追加响应(响应, 回包, 错误);
        释放工具输出(&输出);
        /* 工具自身的失败通过 status 字段返回；RPC 传输成功。 */
        结果码 = AG_OK;
    }
    free(参数文本);
    return 结果码;
}

typedef struct 域方法上下文 {
    远端服务环境 *环境;
    const ag_agent_domain_binding *域;
    const char *调用者;
    const char *方法;
    yyjson_val *根;
} 域方法上下文;

typedef int (*域方法_fn)(域方法上下文 *上下文, ag_buf *响应,
                          ag_error *错误);

static int 域方法_版本(域方法上下文 *上下文, ag_buf *响应, ag_error *错误)
{
    (void)上下文;
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_obj_add_int(回包, yyjson_mut_doc_get_root(回包),
                            "version", 1);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 域方法_工具数量(域方法上下文 *上下文, ag_buf *响应,
                         ag_error *错误)
{
    size_t 数量 = 上下文->域->操作->工具数量
                      ? 上下文->域->操作->工具数量(上下文->域->状态) : 0;
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_obj_add_uint(回包, yyjson_mut_doc_get_root(回包),
                            "count", 数量);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 域方法_工具(域方法上下文 *上下文, ag_buf *响应, ag_error *错误)
{
    const ag_tool_spec *规格 = NULL;
    if (strcmp(上下文->方法, "get_tool") == 0 &&
        上下文->域->操作->取工具) {
        规格 = 上下文->域->操作->取工具(
            上下文->域->状态, (size_t)取整(上下文->根, "index", 0));
    } else if (strcmp(上下文->方法, "find_tool") == 0 &&
               上下文->域->操作->查找工具) {
        规格 = 上下文->域->操作->查找工具(
            上下文->域->状态, 取串(上下文->根, "name"));
    }
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_obj_add_val(回包, yyjson_mut_doc_get_root(回包), "tool",
                           工具到JSON(回包, 规格,
                                      当前代理配置(上下文->环境)));
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 域方法_工具所有者(域方法上下文 *上下文, ag_buf *响应,
                           ag_error *错误)
{
    const char *所有者 = 上下文->域->操作->取工具插件标识
                             ? 上下文->域->操作->取工具插件标识(
                                  上下文->域->状态,
                                  取串(上下文->根, "name"))
                             : NULL;
    yyjson_mut_doc *回包 = 新响应(NULL);
    添加串(回包, yyjson_mut_doc_get_root(回包), "owner", 所有者);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 域方法_调用工具入口(域方法上下文 *上下文, ag_buf *响应,
                         ag_error *错误)
{
    return 域方法_调用工具(上下文->环境, 上下文->域, 上下文->调用者,
                           上下文->根, 响应, 错误);
}

static int 域方法_执行命令(域方法上下文 *上下文, ag_buf *响应,
                         ag_error *错误)
{
    const char *名称 = 取串(上下文->根, "name");
    const char *参数 = 取串(上下文->根, "args");
    uint64_t 代理标识 = (uint64_t)取整(上下文->根, "agent", 0);
    ag_agent *代理 = 查找服务代理(上下文->环境, 代理标识);
    if (!名称 || !代理 || !上下文->域->操作->执行命令) {
        return AG_ERR_INVALID;
    }
    ag_context 所有者 = 上下文->环境->取所有者
                            ? 上下文->环境->取所有者(
                                 上下文->环境->用户,
                                 上下文->调用者 ? 上下文->调用者 : "")
                            : 0;
    ag_error 域错误;
    清空错误(&域错误);
    ag_agent_domain *调用者域 =
        所有者 ? 获取代理域(所有者, &域错误) : NULL;
    ag_buf 输出;
    初始化缓冲(&输出);
    int 结果码 = 上下文->域->操作->执行命令(
        上下文->域->状态, 调用者域, 名称, 代理, 参数 ? 参数 : "",
        &输出, 错误);
    释放代理域(调用者域);
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
    yyjson_mut_obj_add_int(回包, 对象, "status", 结果码);
    添加串(回包, 对象, "output", 输出.数据);
    追加响应(响应, 回包, 错误);
    释放缓冲(&输出);
    return AG_OK;
}

typedef struct 域方法表项 {
    const char *方法;
    域方法_fn 处理;
} 域方法表项;

static int 域方法_运行时工具提供者数量(域方法上下文 *上下文,
                                   ag_buf *响应, ag_error *错误)
{
    size_t 数量 = 上下文->域->操作->运行时工具提供者数量
                       ? 上下文->域->操作->运行时工具提供者数量(
                             上下文->域->状态) : 0;
    yyjson_mut_doc *回包 = 新响应(NULL);
    yyjson_mut_obj_add_uint(回包, yyjson_mut_doc_get_root(回包), "count",
                            数量);
    追加响应(响应, 回包, 错误);
    return AG_OK;
}

static int 域方法_取运行时工具提供者标识(域方法上下文 *上下文,
                                    ag_buf *响应, ag_error *错误)
{
    char 标识[进程调用_标识最大] = {0};
    size_t 序号 = (size_t)取整(上下文->根, "index", 0);
    int 结果码 = AG_ERR_UNSUPPORTED;
    if (上下文->域->操作->取运行时工具提供者标识 &&
        上下文->域->操作->取运行时工具提供者标识(
            上下文->域->状态, 序号, 标识, sizeof(标识), 错误) == AG_OK) {
        结果码 = AG_OK;
    }
    yyjson_mut_doc *回包 = 新响应(NULL);
    添加串(回包, yyjson_mut_doc_get_root(回包), "id", 标识);
    追加响应(响应, 回包, 错误);
    return 结果码;
}

static const 域方法表项 域方法表[] = {
    {"version", 域方法_版本},
    {"tool_count", 域方法_工具数量},
    {"get_tool", 域方法_工具},
    {"find_tool", 域方法_工具},
    {"tool_owner", 域方法_工具所有者},
    {"call_tool", 域方法_调用工具入口},
    {"execute_command", 域方法_执行命令},
    {"runtime_tools.provider_count", 域方法_运行时工具提供者数量},
    {"runtime_tools.provider_id", 域方法_取运行时工具提供者标识},
};

static int 服务域(远端服务环境 *环境, const char *调用者, const char *方法,
                 const void *主体, size_t 长度, ag_buf *响应,
                 ag_error *错误)
{
    if (strcmp(方法, "tool.cancelled") == 0) {
        yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
        if (!文档) {
            return AG_ERR_INVALID;
        }
        uint64_t 令牌 = (uint64_t)取整(yyjson_doc_get_root(文档), "token", 0);
        yyjson_doc_free(文档);
        if (查询工具取消(令牌)) {
            设置错误(错误, AG_ERR_CANCELLED, "tool cancelled");
            return AG_ERR_CANCELLED;
        }
        return AG_OK;
    }
    const ag_agent_domain_binding *域 =
        (const ag_agent_domain_binding *)环境->取接口(环境->用户,
                                                      "agent.domain");
    if (!域 || !域->操作) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent domain unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    if (strcmp(方法, "prompt.generate") == 0) {
        if (!域->操作->生成提示文本) {
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "agent domain cannot generate prompts");
            return AG_ERR_UNSUPPORTED;
        }
        /* 动态提示段按调用线程的 ag_runtime_context 取会话身份；跨进程
         * 调用时调用方线程上下文不会自动出现在本进程，必须随请求带上并
         * 在本线程临时应用，否则团队身份卡等按会话提示会为空。 */
        yyjson_doc *请求文档 = 解析主体(主体, 长度, 错误);
        if (!请求文档) {
            return AG_ERR_INVALID;
        }
        yyjson_val *请求根 = yyjson_doc_get_root(请求文档);
        const char *工作区 = 取串(请求根, "workspace");
        const char *会话 = 取串(请求根, "session");
        ag_runtime_context 旧运行时;
        bool 有旧运行时 = 取线程运行时() != NULL;
        if (有旧运行时) {
            旧运行时 = *取线程运行时();
        }
        bool 已应用 = false;
        if (工作区 && *工作区) {
            ag_runtime_context 临时;
            memset(&临时, 0, sizeof(临时));
            复制字符串(临时.工作区, 工作区, sizeof(临时.工作区));
            复制字符串(临时.会话标识, 会话 ? 会话 : "",
                       sizeof(临时.会话标识));
            ag_error 应用错误;
            清空错误(&应用错误);
            已应用 = 设置线程运行时(&临时, &应用错误) == AG_OK;
        }
        char *文本 = 域->操作->生成提示文本(域->状态, 错误);
        if (已应用) {
            if (有旧运行时) {
                (void)设置线程运行时(&旧运行时, NULL);
            } else {
                清除线程运行时();
            }
        }
        yyjson_doc_free(请求文档);
        if (!文本) {
            return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
        }
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        添加串(回包, 对象, "text", 文本);
        free(文本);
        if (!追加响应(响应, 回包, 错误)) {
            return AG_ERR_NOMEM;
        }
        return AG_OK;
    }
    if (strcmp(方法, "prompt.add_dynamic") == 0 ||
        strcmp(方法, "prompt.add_dynamic_context") == 0) {
        bool 带上下文 = strcmp(方法, "prompt.add_dynamic_context") == 0;
        if ((带上下文 && !域->操作->添加动态提示段上下文) ||
            (!带上下文 && !域->操作->添加动态提示段)) {
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "agent domain does not support dynamic prompts");
            return AG_ERR_UNSUPPORTED;
        }
        yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
        if (!文档) {
            return AG_ERR_INVALID;
        }
        yyjson_val *根 = yyjson_doc_get_root(文档);
        const char *名称 = 取串(根, "name");
        int 顺序 = (int)取整(根, "order", 0);
        uint64_t 标识 = (uint64_t)取整(根, "provider", 0);
        int 结果码 = AG_ERR_INVALID;
        if (名称 && *名称 && 标识) {
            服务动态提示 *提供者 = calloc(1, sizeof(*提供者));
            if (!提供者) {
                结果码 = AG_ERR_NOMEM;
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
            } else {
                提供者->环境 = 环境;
                提供者->调用者 = 复制文本(调用者 ? 调用者 : "");
                提供者->标识 = 标识;
                ag_context 所有者 = 环境->取所有者
                                        ? 环境->取所有者(
                                              环境->用户,
                                              调用者 ? 调用者 : "")
                                        : 0;
                if (!提供者->调用者 || !所有者) {
                    结果码 = AG_ERR_INVALID;
                    设置错误(错误, AG_ERR_INVALID,
                            "invalid dynamic prompt owner");
                    free(提供者->调用者);
                    free(提供者);
                } else {
                     结果码 = 带上下文
                        ? 域->操作->添加动态提示段上下文(
                              域->状态, 所有者, 名称, 顺序,
                              服务动态提示取文本上下文, 提供者,
                              服务动态提示释放, 错误)
                        : 域->操作->添加动态提示段(
                              域->状态, 所有者, 名称, 顺序,
                              服务动态提示取文本, 提供者,
                              服务动态提示释放, 错误);
                    if (结果码 != AG_OK) {
                        free(提供者->调用者);
                        free(提供者);
                    }
                }
            }
        } else {
            设置错误(错误, AG_ERR_INVALID,
                    "dynamic prompt requires name and provider");
        }
        yyjson_doc_free(文档);
        return 结果码;
    }
    if (strcmp(方法, "runtime_tools.add_provider") == 0) {
        yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
        if (!文档) {
            return AG_ERR_INVALID;
        }
        yyjson_val *根 = yyjson_doc_get_root(文档);
        const char *标识 = 取串(根, "id");
        ag_context 所有者 = 环境->取所有者
                                ? 环境->取所有者(环境->用户,
                                               调用者 ? 调用者 : "")
                                : 0;
        int 结果码 = AG_ERR_INVALID;
        if (标识 && *标识 && 所有者 && 域->操作->添加运行时工具提供者) {
            结果码 = 域->操作->添加运行时工具提供者(
                域->状态, 所有者, 标识, 错误);
        } else if (标识 && *标识 && !域->操作->添加运行时工具提供者) {
            设置错误(错误, AG_ERR_UNSUPPORTED,
                    "agent domain does not support runtime tool providers");
            结果码 = AG_ERR_UNSUPPORTED;
        } else {
            设置错误(错误, AG_ERR_INVALID,
                    "runtime tool provider requires id and owner");
        }
        yyjson_doc_free(文档);
        return 结果码;
    }
    if (strcmp(方法, "add_tool") == 0) {
        yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
        if (!文档) {
            return AG_ERR_INVALID;
        }
        yyjson_val *根 = yyjson_doc_get_root(文档);
        代理工具 *工具 = calloc(1, sizeof(*工具));
        if (!工具 || !工具从JSON(根, &工具->规格, 错误)) {
            free(工具);
            yyjson_doc_free(文档);
            return AG_ERR_INVALID;
        }
        工具->调用者 = 复制文本(调用者 ? 调用者 : "");
        工具->回调标识 = (uint32_t)取整(根, "callback", 0);
        工具->环境 = 环境;
        工具->下一个 = (代理工具 *)环境->工具列表;
        yyjson_doc_free(文档);
        if (!工具->调用者) {
            解码工具_释放(&工具->规格);
            free(工具);
            return AG_ERR_NOMEM;
        }
        ag_context 所有者 = 环境->取所有者
                                ? 环境->取所有者(环境->用户,
                                               调用者 ? 调用者 : "")
                                : 0;
        int 结果码 = 域->操作->添加工具
                         ? 域->操作->添加工具(域->状态, 所有者,
                                              &工具->规格.规格,
                                              代理工具执行, 工具, 错误)
                         : AG_ERR_UNSUPPORTED;
        if (结果码 != AG_OK) {
            解码工具_释放(&工具->规格);
            free(工具->调用者);
            free(工具);
        } else {
            环境->工具列表 = 工具;
        }
        return 结果码;
    }
    yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    域方法上下文 上下文 = {
        .环境 = 环境,
        .域 = 域,
        .调用者 = 调用者,
        .方法 = 方法,
        .根 = 根,
    };
    int 结果码 = AG_ERR_UNSUPPORTED;
    for (size_t 索引 = 0;
         索引 < sizeof(域方法表) / sizeof(域方法表[0]); 索引++) {
        if (strcmp(方法, 域方法表[索引].方法) == 0) {
            结果码 = 域方法表[索引].处理(&上下文, 响应, 错误);
            break;
        }
    }
    if (结果码 == AG_ERR_UNSUPPORTED &&
        (strncmp(方法, "session.", 8) == 0 ||
         strcmp(方法, "find_session_manager") == 0 ||
         strcmp(方法, "get_session_manager") == 0)) {
        结果码 = 域会话方法(环境, 域, 方法, 根, 响应, 错误);
    }
    yyjson_doc_free(文档);
    return 结果码;
}

static yyjson_mut_val *检查点信息到JSON(yyjson_mut_doc *文档,
                                      const ag_checkpoint_info *信息)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    添加串(文档, 对象, "id", 信息->标识);
    添加串(文档, 对象, "kind", 信息->类型);
    添加串(文档, 对象, "created_at", 信息->创建时间);
    yyjson_mut_obj_add_int(文档, 对象, "files", 信息->文件数);
    yyjson_mut_obj_add_bool(文档, 对象, "session", 信息->有会话);
    添加串(文档, 对象, "session_id", 信息->会话标识);
    yyjson_mut_obj_add_int(文档, 对象, "turns",
                           信息->有轮次 ? 信息->轮次数 : -1);
    return 对象;
}

static int 服务检查点(远端服务环境 *环境, const char *方法,
                     const void *主体, size_t 长度, ag_buf *响应,
                     ag_error *错误)
{
    const ag_checkpoint_binding *绑定 =
        (const ag_checkpoint_binding *)环境->取接口(环境->用户,
                                                   "checkpoints");
    if (!绑定 || !绑定->操作 || !绑定->操作->列出) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "checkpoints unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    if (strcmp(方法, "list") != 0) {
        return AG_ERR_UNSUPPORTED;
    }
    yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    const char *工作区 = 取串(根, "workspace");
    const char *类型 = 取串(根, "kind");
    ag_checkpoint_info *列表 = NULL;
    size_t 数量 = 0;
    int 结果码 = 绑定->操作->列出(绑定->状态, 工作区, 类型,
                                  &列表, &数量, 错误);
    if (结果码 == AG_OK) {
        yyjson_mut_doc *回包 = 新响应(NULL);
        if (!回包) {
            结果码 = AG_ERR_NOMEM;
        } else {
            yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
            yyjson_mut_val *数组 = yyjson_mut_arr(回包);
            for (size_t 索引 = 0; 索引 < 数量; 索引++) {
                yyjson_mut_arr_add_val(数组,
                                       检查点信息到JSON(回包, &列表[索引]));
            }
            yyjson_mut_obj_add_val(回包, 对象, "items", 数组);
            追加响应(响应, 回包, 错误);
        }
    }
    if (绑定->操作->释放列表) {
        绑定->操作->释放列表(列表, 数量);
    }
    yyjson_doc_free(文档);
    return 结果码;
}

typedef int (*远端服务入口)(远端服务环境 *环境, const char *调用者,
                            const char *方法, const void *主体, size_t 长度,
                            ag_buf *响应, ag_error *错误);

static int 服务工作区入口(远端服务环境 *环境, const char *调用者,
                        const char *方法, const void *主体, size_t 长度,
                        ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务工作区(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务配置入口(远端服务环境 *环境, const char *调用者,
                      const char *方法, const void *主体, size_t 长度,
                      ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务配置(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务任务入口(远端服务环境 *环境, const char *调用者,
                      const char *方法, const void *主体, size_t 长度,
                      ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务任务(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务运行时工具入口(远端服务环境 *环境, const char *调用者,
                            const char *方法, const void *主体, size_t 长度,
                            ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务运行时工具(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务设备控制入口(远端服务环境 *环境, const char *调用者,
                          const char *方法, const void *主体, size_t 长度,
                          ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务设备控制(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务浏览器控制入口(远端服务环境 *环境, const char *调用者,
                          const char *方法, const void *主体, size_t 长度,
                          ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务浏览器控制(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务设备输入入口(远端服务环境 *环境, const char *调用者,
                          const char *方法, const void *主体, size_t 长度,
                          ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务设备输入(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务感知媒体入口(远端服务环境 *环境, const char *调用者,
                          const char *方法, const void *主体, size_t 长度,
                          ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务感知媒体(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务设备访问入口(远端服务环境 *环境, const char *调用者,
                          const char *方法, const void *主体, size_t 长度,
                          ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务设备访问(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务后台控制入口(远端服务环境 *环境, const char *调用者,
                          const char *方法, const void *主体, size_t 长度,
                          ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务后台控制(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务用户输入入口(远端服务环境 *环境, const char *调用者,
                          const char *方法, const void *主体, size_t 长度,
                          ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务用户输入(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务检查点入口(远端服务环境 *环境, const char *调用者,
                        const char *方法, const void *主体, size_t 长度,
                        ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    return 服务检查点(环境, 方法, 主体, 长度, 响应, 错误);
}

static int 服务会话运行时入口(远端服务环境 *环境, const char *调用者,
                            const char *方法, const void *主体, size_t 长度,
                            ag_buf *响应, ag_error *错误)
{
    return 服务会话运行时(环境, 调用者, 方法, 主体, 长度, 响应, 错误);
}

static int 服务域入口(远端服务环境 *环境, const char *调用者,
                    const char *方法, const void *主体, size_t 长度,
                    ag_buf *响应, ag_error *错误)
{
    return 服务域(环境, 调用者, 方法, 主体, 长度, 响应, 错误);
}

static int 服务提示入口(远端服务环境 *环境, const char *调用者,
                      const char *方法, const void *主体, size_t 长度,
                      ag_buf *响应, ag_error *错误)
{
    (void)调用者;
    const 远端调用者 *提示调用者 =
        (const 远端调用者 *)环境->取接口(环境->用户, "agent.prompt");
    if (!提示调用者) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                "dynamic prompt provider is unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 远端提示_分发((远端调用者 *)提示调用者, 方法, 主体, 长度,
                         响应, 错误);
}

typedef struct 远端服务表项 {
    const char *接口;
    远端服务入口 处理;
} 远端服务表项;

static const 远端服务表项 远端服务表[] = {
    {"workspace", 服务工作区入口},
    {"agent.config", 服务配置入口},
    {"jobs", 服务任务入口},
    {"runtime-tools", 服务运行时工具入口},
    {"device.control", 服务设备控制入口},
    {"browser.control", 服务浏览器控制入口},
    {"device.input", 服务设备输入入口},
    {"perception.media", 服务感知媒体入口},
    {"device.access", 服务设备访问入口},
    {"background.control", 服务后台控制入口},
    {"user-input", 服务用户输入入口},
    {"checkpoints", 服务检查点入口},
    {"session-runtime", 服务会话运行时入口},
    {"agent.domain", 服务域入口},
    {"agent.prompt", 服务提示入口},
};

int 远端服务_分发(远端服务环境 *环境, const char *调用者, const char *接口,
                  const char *方法, const void *主体, size_t 长度,
                  ag_buf *响应, ag_error *错误)
{
    if (!环境 || !接口 || !方法) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote service call");
        return AG_ERR_INVALID;
    }
    for (size_t 索引 = 0;
         索引 < sizeof(远端服务表) / sizeof(远端服务表[0]); 索引++) {
        if (strcmp(接口, 远端服务表[索引].接口) == 0) {
            return 远端服务表[索引].处理(环境, 调用者, 方法, 主体, 长度,
                                         响应, 错误);
        }
    }
    设置错误(错误, AG_ERR_UNSUPPORTED, "remote interface %s is not "
                                      "supported", 接口);
    return AG_ERR_UNSUPPORTED;
}

void 远端服务_初始化(远端服务环境 *环境, void *用户,
                    const void *(*取接口)(void *, const char *),
                    ag_context (*取所有者)(void *, const char *),
                    bool (*反向调用)(void *, const char *, const char *,
                                     const char *, const void *, size_t,
                                     ag_buf *, ag_error *))
{
    if (!环境) {
        return;
    }
    memset(环境, 0, sizeof(*环境));
    环境->用户 = 用户;
    环境->取接口 = 取接口;
    环境->取所有者 = 取所有者;
    环境->反向调用 = 反向调用;
    环境->下一代理 = 0;
    环境->代理表 = NULL;
}

/* 服务端工具列表需要一个稳定的根；让 服务域 使用环境内的代理表旁路。 */
/* ------------------------------------------------------------------ */
/* 客户端绑定                                                          */
/* ------------------------------------------------------------------ */

typedef struct 远端接口状态 {
    远端调用者 *调用者;
    const char *需求;
} 远端接口状态;

static bool 调用远端(远端调用者 *调用者, const char *需求,
                     const char *接口, const char *方法, const void *请求,
                     size_t 长度, ag_buf *响应, ag_error *错误)
{
    if (!调用者 || !调用者->发送) {
        设置错误(错误, AG_ERR_IO, "remote caller is not connected");
        return false;
    }
    return 调用者->发送(调用者->状态, 需求, 接口, 方法, 请求, 长度,
                        响应, 错误);
}

static bool 调用JSON(远端调用者 *调用者, const char *需求,
                     const char *接口, const char *方法,
                     yyjson_mut_doc *文档, ag_buf *响应, ag_error *错误)
{
    size_t 长度 = 0;
    char *文本 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    bool 成功 = 调用远端(调用者, 需求, 接口, 方法, 文本, 长度, 响应,
                          错误);
    free(文本);
    return 成功;
}

static bool 取JSON响应(const ag_buf *响应, yyjson_doc **文档,
                      yyjson_val **根, ag_error *错误)
{
    if (!响应 || !响应->数据 || 响应->长度 == 0) {
        *文档 = yyjson_read("{}", 2, 0);
    } else {
        *文档 = yyjson_read(响应->数据, 响应->长度, 0);
    }
    if (!*文档) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote response");
        return false;
    }
    *根 = yyjson_doc_get_root(*文档);
    return true;
}

/* ---- 工作区 ---- */

static const char *远端工作区路径(void *状态)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    static _Thread_local char 缓冲[PATH_MAX];
    复制字符串(缓冲, ".", sizeof(缓冲));
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    if (调用远端(接口状态->调用者, "workspace", "workspace", "get",
                 "{}", 2, &响应, &错误)) {
        yyjson_doc *文档 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &文档, &根, &错误)) {
            const char *路径 = 取串(根, "path");
            if (路径) {
                复制字符串(缓冲, 路径, sizeof(缓冲));
            }
            yyjson_doc_free(文档);
        }
    }
    释放缓冲(&响应);
    return 缓冲;
}

static int 远端工作区设置(void *状态, const char *路径, ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    if (!路径) {
        设置错误(错误, AG_ERR_INVALID, "invalid workspace path");
        return AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    添加串(文档, yyjson_mut_doc_get_root(文档), "path", 路径);
    bool 成功 = 调用JSON(接口状态->调用者, "workspace", "workspace", "set",
                         文档, NULL, 错误);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static const ag_workspace_ops 远端工作区操作 = {
    .路径 = 远端工作区路径,
    .设置路径 = 远端工作区设置,
};

/* ---- 配置 ---- */

typedef struct 配置回收 {
    ag_config *配置;
    struct 配置回收 *下一个;
} 配置回收;

static const ag_config *远端配置取(void *状态)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    const ag_config *结果 = NULL;
    if (调用远端(调用者, "agent.config", "agent.config", "get", "{}", 2,
                 &响应, &错误)) {
        pthread_mutex_lock(&调用者->配置锁);
        bool 未变化 = 调用者->配置 && 调用者->配置快照 &&
                      调用者->配置快照长度 == 响应.长度 &&
                      (响应.长度 == 0 ||
                       memcmp(调用者->配置快照, 响应.数据,
                              响应.长度) == 0);
        const ag_config *现有 = 调用者->配置;
        pthread_mutex_unlock(&调用者->配置锁);
        if (未变化) {
            释放缓冲(&响应);
            return 现有;
        }
        ag_config *配置 = calloc(1, sizeof(*配置));
        if (配置) {
            初始化配置(配置);
            配置默认值(配置);
            if (解析配置文本(配置, 响应.数据, 响应.长度, &错误) != AG_OK) {
                释放配置(配置);
                free(配置);
            } else {
                char *快照 = 分配清零内存(响应.长度 + 1, 1);
                if (快照 && 响应.长度) {
                    memcpy(快照, 响应.数据, 响应.长度);
                }
                pthread_mutex_lock(&调用者->配置锁);
                配置回收 *回收 = calloc(1, sizeof(*回收));
                if (回收) {
                    回收->配置 = 调用者->配置;
                    回收->下一个 = (配置回收 *)调用者->配置回收;
                    调用者->配置回收 = 回收;
                }
                调用者->配置 = 配置;
                free(调用者->配置快照);
                调用者->配置快照 = 快照;
                调用者->配置快照长度 = 快照 ? 响应.长度 : 0;
                结果 = 调用者->配置;
                pthread_mutex_unlock(&调用者->配置锁);
            }
        }
    }
    释放缓冲(&响应);
    return 结果;
}

const ag_config *远端配置_取(远端调用者 *调用者)
{
    return 远端配置取(调用者);
}

static int 远端配置设置(void *状态, const ag_config *配置, ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "invalid config");
        return AG_ERR_INVALID;
    }
    char *文本 = 序列化配置(配置, 错误);
    if (!文本) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_NOMEM;
    }
    bool 成功 = 调用远端(调用者, "agent.config", "agent.config", "set",
                          文本, strlen(文本), NULL, 错误);
    free(文本);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static const ag_agent_config_ops 远端配置操作 = {
    .取 = 远端配置取,
    .设置 = 远端配置设置,
};

/* ---- 任务 ---- */

/* jobs 接口契约只传 ag_jobs_ops，状态参数由调用方传 NULL；远端代理
 * 需要发起调用的远端调用者，只能用同线程的临时上下文传递。 */
static _Thread_local 远端调用者 *远端任务调用者;

static 远端调用者 *取远端任务调用者(ag_error *错误)
{
    if (!远端任务调用者) {
        设置错误(错误, AG_ERR_INVALID, "jobs remote caller unavailable");
        return NULL;
    }
    return 远端任务调用者;
}

static int 远端任务启动(void *状态, const char *工作区, const char *命令,
                       const char *会话标识, char *任务标识, size_t 容量,
                       ag_error *错误)
{
    (void)状态;
    远端调用者 *调用者 = 取远端任务调用者(错误);
    if (!调用者) {
        return AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "command", 命令);
    添加串(文档, 根, "session", 会话标识);
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 调用JSON(调用者, "jobs", "jobs", "start", 文档,
                          &响应, 错误);
    if (成功) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            const char *标识 = 取串(回根, "id");
            if (标识) {
                复制字符串(任务标识, 标识, 容量);
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端任务状态(void *状态, const char *工作区, const char *任务标识,
                       ag_job_info *信息, ag_error *错误)
{
    (void)状态;
    远端调用者 *调用者 = 取远端任务调用者(错误);
    if (!调用者) {
        return AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "id", 任务标识);
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 调用JSON(调用者, "jobs", "jobs", "status", 文档,
                          &响应, 错误);
    if (成功) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            yyjson_val *任务 = yyjson_obj_get(回根, "job");
            if (任务) {
                任务信息从JSON(任务, 信息);
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端任务输出(void *状态, const char *工作区, const char *任务标识,
                       int64_t 偏移, char *输出, size_t 容量,
                       int64_t *新偏移, bool *有更多, bool *已完成,
                       ag_error *错误)
{
    (void)状态;
    远端调用者 *调用者 = 取远端任务调用者(错误);
    if (!调用者) {
        return AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "id", 任务标识);
    yyjson_mut_obj_add_int(文档, 根, "offset", 偏移);
    yyjson_mut_obj_add_uint(文档, 根, "capacity", 容量);
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 调用JSON(调用者, "jobs", "jobs", "output", 文档,
                          &响应, 错误);
    if (成功) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            const char *文本 = 取串(回根, "output");
            if (文本) {
                复制字符串(输出, 文本, 容量);
            }
            if (新偏移) *新偏移 = 取整(回根, "offset", 0);
            if (有更多) *有更多 = 取布尔(回根, "more", false);
            if (已完成) *已完成 = 取布尔(回根, "done", false);
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端任务终止(void *状态, const char *工作区, const char *任务标识,
                       ag_error *错误)
{
    (void)状态;
    远端调用者 *调用者 = 取远端任务调用者(错误);
    if (!调用者) {
        return AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "id", 任务标识);
    bool 成功 = 调用JSON(调用者, "jobs", "jobs", "kill", 文档,
                          NULL, 错误);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端任务列表(void *状态, const char *工作区,
                       ag_job_info **输出, size_t *数量, ag_error *错误)
{
    (void)状态;
    远端调用者 *调用者 = 取远端任务调用者(错误);
    if (!调用者) {
        return AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    添加串(文档, yyjson_mut_doc_get_root(文档), "workspace", 工作区);
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 调用JSON(调用者, "jobs", "jobs", "list", 文档,
                          &响应, 错误);
    if (!成功) {
        释放缓冲(&响应);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_doc *回包 = NULL;
    yyjson_val *回根 = NULL;
    *输出 = NULL;
    *数量 = 0;
    if (取JSON响应(&响应, &回包, &回根, 错误)) {
        yyjson_val *数组 = yyjson_obj_get(回根, "jobs");
        if (yyjson_is_arr(数组)) {
            size_t 长度 = yyjson_arr_size(数组);
            ag_job_info *列表 = 长度 ? calloc(长度, sizeof(*列表)) : NULL;
            if (列表) {
                for (size_t 索引 = 0; 索引 < 长度; 索引++) {
                    任务信息从JSON(yyjson_arr_get(数组, 索引),
                                   &列表[索引]);
                }
                *输出 = 列表;
                *数量 = 长度;
            }
        }
        yyjson_doc_free(回包);
    }
    释放缓冲(&响应);
    return AG_OK;
}

static void 远端任务释放列表(ag_job_info *列表, size_t 数量)
{
    (void)数量;
    free(列表);
}

static const ag_jobs_ops 远端任务操作 = {
    .启动 = 远端任务启动,
    .状态 = 远端任务状态,
    .输出 = 远端任务输出,
    .终止 = 远端任务终止,
    .列表 = 远端任务列表,
    .释放列表 = 远端任务释放列表,
};

/* ---- Agent 域 ---- */

static _Thread_local ag_tool_spec 远端工具缓存;
static _Thread_local char *远端工具名称;
static _Thread_local char *远端工具描述;
static _Thread_local char *远端工具参数;

static const ag_tool_spec *远端工具规格(yyjson_doc *文档, yyjson_val *根,
                                       const char *键)
{
    yyjson_val *值 = yyjson_obj_get(根, 键);
    if (!yyjson_is_obj(值)) {
        return NULL;
    }
    free(远端工具名称);
    free(远端工具描述);
    free(远端工具参数);
    远端工具名称 = 复制文本(取串(值, "name") ? 取串(值, "name") : "");
    远端工具描述 = 复制文本(取串(值, "description")
                                ? 取串(值, "description") : "");
    远端工具参数 = 复制文本(取串(值, "parameters")
                                ? 取串(值, "parameters") : "{}");
    远端工具缓存 = (ag_tool_spec){
        .名称 = 远端工具名称,
        .描述 = 远端工具描述,
        .参数JSON = 远端工具参数,
        .只读 = 取布尔(值, "read_only", false),
        .需要授权 = 取布尔(值, "requires_auth", true),
    };
    (void)文档;
    return &远端工具缓存;
}

static int 远端域添加工具(void *域状态, ag_context 所有者,
                         const ag_tool_spec *规格, ag_tool_execute_fn 执行,
                         void *用户, ag_error *错误)
{
    (void)所有者;
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    远端调用者 *调用者 = 接口状态->调用者;
    if (!规格 || !执行) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote tool");
        return AG_ERR_INVALID;
    }
    uint32_t 回调标识 = 0;
    if (!调用者->注册工具回调 ||
        !调用者->注册工具回调(调用者->状态, 规格, 执行, 用户,
                             &回调标识, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    yyjson_mut_obj_add_uint(文档, 根, "callback", 回调标识);
    添加串(文档, 根, "name", 规格->名称);
    添加串(文档, 根, "description", 规格->描述);
    添加串(文档, 根, "parameters", 规格->参数JSON);
    yyjson_mut_obj_add_bool(文档, 根, "read_only", 规格->只读);
    yyjson_mut_obj_add_bool(文档, 根, "requires_auth", 规格->需要授权);
    /* 这些字段跨进程必须一起带过去：漏掉 始终同步 会让 ask_user 被当成
     * 后台工具；漏掉 破坏性 会让自主模式跳过确认。 */
    yyjson_mut_obj_add_bool(文档, 根, "destructive", 规格->破坏性);
    yyjson_mut_obj_add_bool(文档, 根, "always_sync", 规格->始终同步);
    yyjson_mut_obj_add_bool(文档, 根, "enabled", !规格->已禁用);
    bool 成功 = 调用JSON(调用者, "agent.domain", "agent.domain", "add_tool",
                          文档, NULL, 错误);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static size_t 远端域工具数量(void *域状态)
{
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    size_t 数量 = 0;
    if (调用远端(接口状态->调用者, "agent.domain", "agent.domain",
                 "tool_count", "{}", 2, &响应, &错误)) {
        yyjson_doc *文档 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &文档, &根, &错误)) {
            数量 = (size_t)取整(根, "count", 0);
            yyjson_doc_free(文档);
        }
    }
    释放缓冲(&响应);
    return 数量;
}

static const ag_tool_spec *远端域工具(void *域状态, size_t 序号)
{
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_obj_add_uint(文档, yyjson_mut_doc_get_root(文档), "index",
                            序号);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    const ag_tool_spec *结果 = NULL;
    if (调用JSON(接口状态->调用者, "agent.domain", "agent.domain",
                 "get_tool", 文档, &响应, &错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &回包, &根, &错误)) {
            结果 = 远端工具规格(回包, 根, "tool");
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 结果;
}

static const ag_tool_spec *远端域查找工具(void *域状态, const char *名称)
{
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    if (!名称) {
        return NULL;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    添加串(文档, yyjson_mut_doc_get_root(文档), "name", 名称);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    const ag_tool_spec *结果 = NULL;
    if (调用JSON(接口状态->调用者, "agent.domain", "agent.domain",
                 "find_tool", 文档, &响应, &错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &回包, &根, &错误)) {
            结果 = 远端工具规格(回包, 根, "tool");
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 结果;
}

static const char *远端域工具所有者(void *域状态, const char *名称)
{
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    static _Thread_local char 缓冲[进程调用_标识最大];
    缓冲[0] = '\0';
    if (!名称) {
        return NULL;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    添加串(文档, yyjson_mut_doc_get_root(文档), "name", 名称);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    if (调用JSON(接口状态->调用者, "agent.domain", "agent.domain",
                 "tool_owner", 文档, &响应, &错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &回包, &根, &错误)) {
            const char *所有者 = 取串(根, "owner");
            if (所有者) {
                复制字符串(缓冲, 所有者, sizeof(缓冲));
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 缓冲[0] ? 缓冲 : NULL;
}

static int 远端域调用工具(void *域状态, const char *名称,
                         const char *参数JSON, const ag_tool_exec *执行,
                         ag_tool_output *输出, ag_error *错误)
{
    (void)执行;
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "name", 名称);
    添加串(文档, 根, "args", 参数JSON);
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 调用JSON(接口状态->调用者, "agent.domain", "agent.domain",
                          "call_tool", 文档, &响应, 错误);
    if (成功) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            int 状态 = (int)取整(回根, "status", AG_OK);
            const char *文本 = 取串(回根, "text");
            if (文本) {
                输出->文本 = 复制文本(文本);
            }
            输出->是错误 = 取布尔(回根, "is_error", false);
            成功 = 状态 == AG_OK;
            if (!成功) {
                设置错误(错误, (ag_status)状态, "%s",
                         文本 ? 文本 : "remote tool failed");
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端域执行命令(void *域状态, ag_agent_domain *调用者域,
                         const char *名称, ag_agent *代理,
                         const char *参数, ag_buf *输出,
                         ag_error *错误)
{
    (void)调用者域;
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    uint64_t 代理标识 = 代理 && 代理->状态
                            ? (uint64_t)(uintptr_t)代理->状态 : 0;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "name", 名称);
    添加串(文档, 根, "args", 参数);
    yyjson_mut_obj_add_uint(文档, 根, "agent", 代理标识);
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 调用JSON(接口状态->调用者, "agent.domain", "agent.domain",
                          "execute_command", 文档, &响应, 错误);
    int 结果码 = 成功 ? AG_OK
                     : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
    if (成功) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            int 命令状态 = (int)取整(回根, "status", AG_OK);
            const char *文本 = 取串(回根, "output");
            if (文本 && 输出) {
                缓冲追加(输出, 文本, strlen(文本));
            }
            if (命令状态 != AG_OK) {
                设置错误(错误, (ag_status)命令状态, "%s",
                         文本 && *文本 ? 文本 : "command failed");
                结果码 = 命令状态;
            }
            yyjson_doc_free(回包);
        } else {
            结果码 = 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
        }
    }
    释放缓冲(&响应);
    return 结果码;
}

/* 远端会话管理器 */
static int 远端会话列出(void *状态, ag_session_info **列表, size_t *数量,
                       ag_error *错误);
static int 远端会话列出目录(void *状态, const char *目录,
                           ag_session_info **列表, size_t *数量,
                           ag_error *错误);
static void 远端会话释放列表(void *状态, ag_session_info *列表, size_t 数量);
static int 远端会话创建(void *状态, char *标识, size_t 容量, ag_error *错误);
static int 远端会话打开(void *状态, const char *标识, ag_error *错误);
static int 远端会话删除(void *状态, const char *标识, ag_error *错误);
static int 远端会话重命名(void *状态, const char *标识, const char *标题,
                         ag_error *错误);
static int 远端会话当前(void *状态, ag_session_info *信息, ag_error *错误);
static int 远端会话路径(void *状态, char *路径, size_t 容量, ag_error *错误);
static int 远端会话从文件创建(void *状态, const char *源文件,
                             const char *标题, char *标识, size_t 容量,
                             ag_error *错误);
static int 远端会话截断(void *状态, const char *跳过内容, ag_error *错误);
static char *远端会话历史(void *状态, const char *工作区,
                         const char *会话标识, ag_error *错误);

static const ag_session_manager_ops 远端会话操作 = {
    .列出 = 远端会话列出,
    .列出目录 = 远端会话列出目录,
    .释放列表 = 远端会话释放列表,
    .创建 = 远端会话创建,
    .打开 = 远端会话打开,
    .删除 = 远端会话删除,
    .重命名 = 远端会话重命名,
    .当前 = 远端会话当前,
    .当前会话路径 = 远端会话路径,
    .从文件创建 = 远端会话从文件创建,
    .截断最后一轮 = 远端会话截断,
    .历史JSON = 远端会话历史,
};

static _Thread_local ag_session_manager 远端管理器;
static _Thread_local 远端接口状态 远端管理器状态;

static ag_session_manager *远端域取会话管理器(void *域状态, const char *名称)
{
    (void)名称;
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    bool 找到 = 调用远端(接口状态->调用者, "agent.domain", "agent.domain",
                          "find_session_manager", "{}", 2, &响应, &错误);
    if (找到) {
        yyjson_doc *文档 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &文档, &根, &错误)) {
            找到 = 取布尔(根, "found", false);
            yyjson_doc_free(文档);
        } else {
            找到 = false;
        }
    }
    释放缓冲(&响应);
    if (!找到) {
        return NULL;
    }
    远端管理器.操作 = &远端会话操作;
    /* 域状态是调用方栈上的临时绑定；管理器会活过这次调用，必须复制。 */
    远端管理器状态 = *接口状态;
    远端管理器.状态 = &远端管理器状态;
    return &远端管理器;
}

static int 远端会话请求(远端接口状态 *接口状态, const char *方法,
                        yyjson_mut_doc *文档, ag_buf *响应,
                        ag_error *错误)
{
    return 调用JSON(接口状态->调用者, "agent.domain", "agent.domain",
                    方法, 文档, 响应, 错误) ? AG_OK
                     : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端会话列表通用(远端接口状态 *接口状态, const char *方法,
                            const char *目录, ag_session_info **列表,
                            size_t *数量, ag_error *错误)
{
    *列表 = NULL;
    *数量 = 0;
    yyjson_mut_doc *文档 = 新响应(NULL);
    if (目录) {
        添加串(文档, yyjson_mut_doc_get_root(文档), "dir", 目录);
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    int 结果码 = 远端会话请求(接口状态, 方法, 文档, &响应, 错误);
    if (结果码 == AG_OK) {
        yyjson_doc *回包 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &回包, &根, 错误)) {
            yyjson_val *数组 = yyjson_obj_get(根, "sessions");
            if (yyjson_is_arr(数组)) {
                size_t 长度 = yyjson_arr_size(数组);
                ag_session_info *项 = 长度 ? calloc(长度, sizeof(*项))
                                            : NULL;
                if (项) {
                    for (size_t 索引 = 0; 索引 < 长度; 索引++) {
                        会话信息从JSON(yyjson_arr_get(数组, 索引),
                                       &项[索引]);
                    }
                    *列表 = 项;
                    *数量 = 长度;
                }
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 结果码;
}

static int 远端会话列出(void *状态, ag_session_info **列表, size_t *数量,
                       ag_error *错误)
{
    return 远端会话列表通用((远端接口状态 *)状态, "session.list", NULL,
                            列表, 数量, 错误);
}

static int 远端会话列出目录(void *状态, const char *目录,
                           ag_session_info **列表, size_t *数量,
                           ag_error *错误)
{
    return 远端会话列表通用((远端接口状态 *)状态, "session.list_dir", 目录,
                            列表, 数量, 错误);
}

static void 远端会话释放列表(void *状态, ag_session_info *列表, size_t 数量)
{
    (void)状态;
    (void)数量;
    free(列表);
}

static int 远端会话创建(void *状态, char *标识, size_t 容量, ag_error *错误)
{
    yyjson_mut_doc *文档 = 新响应(NULL);
    ag_buf 响应;
    初始化缓冲(&响应);
    int 结果码 = 远端会话请求((远端接口状态 *)状态, "session.create", 文档,
                              &响应, 错误);
    if (结果码 == AG_OK) {
        yyjson_doc *回包 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &回包, &根, 错误)) {
            const char *新标识 = 取串(根, "id");
            if (新标识) {
                复制字符串(标识, 新标识, 容量);
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 结果码;
}

static int 远端会话从文件创建(void *状态, const char *源文件,
                             const char *标题, char *标识, size_t 容量,
                             ag_error *错误)
{
    yyjson_mut_doc *文档 = 新响应(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "source", 源文件 ? 源文件 : "");
    添加串(文档, 根, "title", 标题 ? 标题 : "");
    ag_buf 响应;
    初始化缓冲(&响应);
    int 结果码 = 远端会话请求((远端接口状态 *)状态, "session.fork", 文档,
                              &响应, 错误);
    if (结果码 == AG_OK) {
        yyjson_doc *回包 = NULL;
        yyjson_val *响应根 = NULL;
        if (取JSON响应(&响应, &回包, &响应根, 错误)) {
            const char *新标识 = 取串(响应根, "id");
            if (新标识) {
                复制字符串(标识, 新标识, 容量);
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 结果码;
}

static int 远端会话标识方法(远端接口状态 *接口状态, const char *方法,
                            const char *标识, ag_error *错误)
{
    yyjson_mut_doc *文档 = 新响应(NULL);
    添加串(文档, yyjson_mut_doc_get_root(文档), "id", 标识);
    return 远端会话请求(接口状态, 方法, 文档, NULL, 错误);
}

static int 远端会话打开(void *状态, const char *标识, ag_error *错误)
{
    return 远端会话标识方法((远端接口状态 *)状态, "session.open", 标识,
                            错误);
}

static int 远端会话删除(void *状态, const char *标识, ag_error *错误)
{
    return 远端会话标识方法((远端接口状态 *)状态, "session.delete", 标识,
                            错误);
}

static int 远端会话重命名(void *状态, const char *标识, const char *标题,
                         ag_error *错误)
{
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "id", 标识);
    添加串(文档, 根, "title", 标题);
    return 远端会话请求((远端接口状态 *)状态, "session.rename", 文档, NULL,
                        错误);
}

static int 远端会话当前(void *状态, ag_session_info *信息, ag_error *错误)
{
    yyjson_mut_doc *文档 = 新响应(NULL);
    ag_buf 响应;
    初始化缓冲(&响应);
    int 结果码 = 远端会话请求((远端接口状态 *)状态, "session.current", 文档,
                              &响应, 错误);
    if (结果码 == AG_OK) {
        yyjson_doc *回包 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &回包, &根, 错误)) {
            yyjson_val *项 = yyjson_obj_get(根, "session");
            if (!项 || !会话信息从JSON(项, 信息)) {
                结果码 = AG_ERR_INVALID;
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 结果码;
}

static int 远端会话路径(void *状态, char *路径, size_t 容量, ag_error *错误)
{
    yyjson_mut_doc *文档 = 新响应(NULL);
    ag_buf 响应;
    初始化缓冲(&响应);
    int 结果码 = 远端会话请求((远端接口状态 *)状态, "session.path", 文档,
                              &响应, 错误);
    if (结果码 == AG_OK) {
        yyjson_doc *回包 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &回包, &根, 错误)) {
            const char *值 = 取串(根, "path");
            if (值) {
                复制字符串(路径, 值, 容量);
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 结果码;
}

static int 远端会话截断(void *状态, const char *跳过内容, ag_error *错误)
{
    yyjson_mut_doc *文档 = 新响应(NULL);
    添加串(文档, yyjson_mut_doc_get_root(文档), "skip", 跳过内容);
    return 远端会话请求((远端接口状态 *)状态, "session.truncate", 文档,
                         NULL, 错误);
}

static char *远端会话历史(void *状态, const char *工作区,
                         const char *会话标识, ag_error *错误)
{
    ag_buf 全文;
    初始化缓冲(&全文);
    size_t 偏移 = 0;
    bool 完成 = false;
    for (int 页 = 0; 页 < 4096; 页++) {
        yyjson_mut_doc *文档 = 新响应(NULL);
        if (!文档) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            break;
        }
        yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
        添加串(文档, 根, "workspace", 工作区);
        添加串(文档, 根, "session", 会话标识);
        yyjson_mut_obj_add_int(文档, 根, "offset", (int64_t)偏移);
        yyjson_mut_obj_add_int(文档, 根, "limit", 512 * 1024);
        ag_buf 响应;
        初始化缓冲(&响应);
        int 结果码 = 远端会话请求((远端接口状态 *)状态,
                                  "session.history_chunk", 文档, &响应,
                                  错误);
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (结果码 != AG_OK ||
            !取JSON响应(&响应, &回包, &回根, 错误)) {
            释放缓冲(&响应);
            break;
        }
        const char *块 = 取串(回根, "chunk");
        bool 本页完成 = 取布尔(回根, "done", false);
        int64_t 下一次 = 取整(回根, "next", 0);
        bool 追加成功 = 块 &&
            缓冲追加(&全文, 块, strlen(块));
        yyjson_doc_free(回包);
        释放缓冲(&响应);
        if (!追加成功) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            break;
        }
        if (本页完成) {
            完成 = true;
            break;
        }
        if (下一次 <= (int64_t)偏移) {
            设置错误(错误, AG_ERR_INVALID,
                     "session history chunk did not advance");
            break;
        }
        偏移 = (size_t)下一次;
    }
    char *结果 = NULL;
    if (完成) {
        结果 = malloc(全文.长度 + 1);
        if (结果) {
            if (全文.长度) {
                memcpy(结果, 全文.数据, 全文.长度);
            }
            结果[全文.长度] = '\0';
        } else {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
        }
    }
    释放缓冲(&全文);
    return 结果;
}

static ag_session_manager *远端域查找会话管理器(void *域状态)
{
    return 远端域取会话管理器(域状态, NULL);
}

/* ---- 动态提示段 ---- */

typedef struct 远端动态提示 {
    uint64_t 标识;
    ag_prompt_context_fn 提供;
    ag_prompt_context_v2_fn 提供上下文;
    void *用户;
    ag_effect_fn 释放;
    char 名称[128];
    struct 远端动态提示 *下一个;
} 远端动态提示;

static void 释放远端动态提示项(远端动态提示 *项)
{
    if (!项) {
        return;
    }
    if (项->释放) {
        项->释放(项->用户);
    }
    free(项);
}

static 远端动态提示 *查找远端动态提示(远端调用者 *调用者, uint64_t 标识)
{
    远端动态提示 *结果 = NULL;
    pthread_mutex_lock(&调用者->动态提示锁);
    for (远端动态提示 *项 = (远端动态提示 *)调用者->动态提示表; 项;
         项 = 项->下一个) {
        if (项->标识 == 标识) {
            结果 = 项;
            break;
        }
    }
    pthread_mutex_unlock(&调用者->动态提示锁);
    return 结果;
}

static char *远端域生成提示文本(void *域状态, ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    const ag_runtime_context *当前运行时 = 取线程运行时();
    if (当前运行时 && 当前运行时->工作区[0]) {
        添加串(文档, 根, "workspace", 当前运行时->工作区);
        添加串(文档, 根, "session", 当前运行时->会话标识);
    }
    ag_buf 响应;
    初始化缓冲(&响应);
    char *文本 = NULL;
    if (调用JSON(接口状态->调用者, "agent.domain", "agent.domain",
                 "prompt.generate", 文档, &响应, 错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &回包, &根, 错误)) {
            const char *结果 = 取串(根, "text");
            文本 = 复制文本(结果 ? 结果 : "");
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 文本;
}

static int 远端域添加动态提示段(void *域状态, ag_context 所有者,
                             const char *名称, int 顺序,
                             ag_prompt_context_fn 提供, void *用户,
                             ag_effect_fn 释放, ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    远端调用者 *调用者 = 接口状态->调用者;
    if (!名称 || !*名称 || !提供) {
        设置错误(错误, AG_ERR_INVALID, "invalid dynamic prompt section");
        return AG_ERR_INVALID;
    }
    if (!调用者->动态提示接口已注册) {
        int 注册码 = 添加上下文接口(所有者, "agent.prompt", 调用者, 错误);
        if (注册码 != AG_OK) {
            return 注册码;
        }
        调用者->动态提示接口已注册 = true;
    }
    远端动态提示 *项 = calloc(1, sizeof(*项));
    if (!项) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    项->提供 = 提供;
    项->用户 = 用户;
    项->释放 = 释放;
    复制字符串(项->名称, 名称, sizeof(项->名称));
    pthread_mutex_lock(&调用者->动态提示锁);
    项->标识 = ++调用者->下一动态提示;
    项->下一个 = (远端动态提示 *)调用者->动态提示表;
    调用者->动态提示表 = 项;
    uint64_t 标识 = 项->标识;
    pthread_mutex_unlock(&调用者->动态提示锁);

    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "name", 名称);
    yyjson_mut_obj_add_int(文档, 根, "order", 顺序);
    yyjson_mut_obj_add_uint(文档, 根, "provider", 标识);
    bool 成功 = 调用JSON(调用者, "agent.domain", "agent.domain",
                          "prompt.add_dynamic", 文档, NULL, 错误);
    if (!成功) {
        pthread_mutex_lock(&调用者->动态提示锁);
        for (远端动态提示 **游标 =
                 (远端动态提示 **)&调用者->动态提示表;
             *游标; 游标 = &(*游标)->下一个) {
            if (*游标 == 项) {
                *游标 = 项->下一个;
                break;
            }
        }
        pthread_mutex_unlock(&调用者->动态提示锁);
        释放远端动态提示项(项);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    return AG_OK;
}

static int 远端域添加动态提示段上下文(void *域状态, ag_context 所有者,
                                  const char *名称, int 顺序,
                                  ag_prompt_context_v2_fn 提供, void *用户,
                                  ag_effect_fn 释放, ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    远端调用者 *调用者 = 接口状态->调用者;
    if (!名称 || !*名称 || !提供) {
        设置错误(错误, AG_ERR_INVALID, "invalid dynamic prompt section");
        return AG_ERR_INVALID;
    }
    if (!调用者->动态提示接口已注册) {
        int 注册码 = 添加上下文接口(所有者, "agent.prompt", 调用者, 错误);
        if (注册码 != AG_OK) {
            return 注册码;
        }
        调用者->动态提示接口已注册 = true;
    }
    远端动态提示 *项 = calloc(1, sizeof(*项));
    if (!项) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    项->提供上下文 = 提供;
    项->用户 = 用户;
    项->释放 = 释放;
    复制字符串(项->名称, 名称, sizeof(项->名称));
    pthread_mutex_lock(&调用者->动态提示锁);
    项->标识 = ++调用者->下一动态提示;
    项->下一个 = (远端动态提示 *)调用者->动态提示表;
    调用者->动态提示表 = 项;
    uint64_t 标识 = 项->标识;
    pthread_mutex_unlock(&调用者->动态提示锁);

    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "name", 名称);
    yyjson_mut_obj_add_int(文档, 根, "order", 顺序);
    yyjson_mut_obj_add_uint(文档, 根, "provider", 标识);
    bool 成功 = 调用JSON(调用者, "agent.domain", "agent.domain",
                          "prompt.add_dynamic_context", 文档, NULL, 错误);
    if (!成功) {
        pthread_mutex_lock(&调用者->动态提示锁);
        for (远端动态提示 **游标 =
                 (远端动态提示 **)&调用者->动态提示表;
             *游标; 游标 = &(*游标)->下一个) {
            if (*游标 == 项) {
                *游标 = 项->下一个;
                break;
            }
        }
        pthread_mutex_unlock(&调用者->动态提示锁);
        释放远端动态提示项(项);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    return AG_OK;
}

static int 远端域添加运行时工具提供者(void *域状态, ag_context 所有者,
                                 const char *标识, ag_error *错误)
{
    (void)所有者;
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "id", 标识);
    return 调用JSON(接口状态->调用者, "agent.domain", "agent.domain",
                     "runtime_tools.add_provider", 文档, NULL, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static size_t 远端域运行时工具提供者数量(void *域状态)
{
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    size_t 数量 = 0;
    if (调用JSON(接口状态->调用者, "agent.domain", "agent.domain",
                 "runtime_tools.provider_count", 文档, &响应, &错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &回包, &根, &错误)) {
            数量 = (size_t)取整(根, "count", 0);
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 数量;
}

static int 远端域取运行时工具提供者标识(void *域状态, size_t 序号,
                                    char *输出, size_t 容量,
                                    ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)域状态;
    if (!输出 || 容量 == 0) {
        return AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    yyjson_mut_obj_add_uint(文档, 根, "index", 序号);
    ag_buf 响应;
    初始化缓冲(&响应);
    清空错误(错误);
    int 结果码 = AG_ERR_UNSUPPORTED;
    if (调用JSON(接口状态->调用者, "agent.domain", "agent.domain",
                 "runtime_tools.provider_id", 文档, &响应, 错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            const char *标识 = 取串(回根, "id");
            if (标识 && 复制字符串(输出, 标识, 容量) < 容量) {
                结果码 = AG_OK;
            } else {
                输出[0] = '\0';
                结果码 = AG_ERR_LIMIT;
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 结果码;
}

int 远端提示_分发(远端调用者 *调用者, const char *方法,
                 const void *主体, size_t 长度, ag_buf *响应,
                 ag_error *错误)
{
    if (!调用者 || !方法) {
        设置错误(错误, AG_ERR_INVALID, "invalid prompt call");
        return AG_ERR_INVALID;
    }
    yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    uint64_t 标识 = (uint64_t)取整(根, "provider", 0);
    int 结果码 = AG_ERR_UNSUPPORTED;
    if (strcmp(方法, "context") == 0) {
        远端动态提示 *项 = 查找远端动态提示(调用者, 标识);
        char *文本 = NULL;
        if (项) {
            ag_error 提供错误;
            清空错误(&提供错误);
            if (项->提供上下文) {
                文本 = 项->提供上下文(
                    项->用户, 取串(根, "workspace"),
                    取串(根, "session"), &提供错误);
            } else if (项->提供) {
                文本 = 项->提供(项->用户, &提供错误);
            }
        }
        yyjson_mut_doc *回包 = 新响应(NULL);
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        添加串(回包, 对象, "text", 文本 ? 文本 : "");
        free(文本);
        if (追加响应(响应, 回包, 错误)) {
            结果码 = AG_OK;
        }
    } else if (strcmp(方法, "release") == 0) {
        pthread_mutex_lock(&调用者->动态提示锁);
        远端动态提示 *被移除 = NULL;
        for (远端动态提示 **游标 =
                 (远端动态提示 **)&调用者->动态提示表;
             *游标; 游标 = &(*游标)->下一个) {
            if ((*游标)->标识 == 标识) {
                被移除 = *游标;
                *游标 = 被移除->下一个;
                break;
            }
        }
        pthread_mutex_unlock(&调用者->动态提示锁);
        释放远端动态提示项(被移除);
        结果码 = AG_OK;
    }
    yyjson_doc_free(文档);
    return 结果码;
}

static const ag_agent_domain_ops 远端域操作 = {
    .添加工具 = 远端域添加工具,
    .工具数量 = 远端域工具数量,
    .取工具 = 远端域工具,
    .查找工具 = 远端域查找工具,
    .取工具插件标识 = 远端域工具所有者,
    .调用工具 = 远端域调用工具,
    .添加动态提示段 = 远端域添加动态提示段,
    .添加动态提示段上下文 = 远端域添加动态提示段上下文,
    .添加运行时工具提供者 = 远端域添加运行时工具提供者,
    .运行时工具提供者数量 = 远端域运行时工具提供者数量,
    .取运行时工具提供者标识 = 远端域取运行时工具提供者标识,
    .生成提示文本 = 远端域生成提示文本,
    .取会话管理器 = 远端域取会话管理器,
    .查找会话管理器 = 远端域查找会话管理器,
    .执行命令 = 远端域执行命令,
    .版本 = NULL,
};

static int 远端域版本(void *状态)
{
    (void)状态;
    return 3;
}

/* ---- 运行时工具 ---- */

static _Thread_local ag_tool_spec 远端运行时工具缓存;
static _Thread_local char *远端运行时工具名称;
static _Thread_local char *远端运行时工具描述;
static _Thread_local char *远端运行时工具参数;

static size_t 远端运行时数量(void *状态, const char *工作区,
                            const char *会话标识)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    size_t 数量 = 0;
    if (调用JSON(接口状态->调用者, 接口状态->需求,
                 "runtime-tools", "count", 文档,
                 &响应, &错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, &错误)) {
            数量 = (size_t)取整(回根, "count", 0);
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 数量;
}

static const ag_tool_spec *远端运行时取(void *状态, const char *工作区,
                                       const char *会话标识, size_t 序号)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    yyjson_mut_obj_add_uint(文档, 根, "index", 序号);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    const ag_tool_spec *结果 = NULL;
    if (调用JSON(接口状态->调用者, 接口状态->需求,
                 "runtime-tools", "get", 文档,
                 &响应, &错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, &错误)) {
            yyjson_val *值 = yyjson_obj_get(回根, "tool");
            if (yyjson_is_obj(值)) {
                free(远端运行时工具名称);
                free(远端运行时工具描述);
                free(远端运行时工具参数);
                远端运行时工具名称 =
                    复制文本(取串(值, "name") ? 取串(值, "name") : "");
                远端运行时工具描述 =
                    复制文本(取串(值, "description")
                                ? 取串(值, "description") : "");
                远端运行时工具参数 =
                    复制文本(取串(值, "parameters")
                                ? 取串(值, "parameters") : "{}");
                远端运行时工具缓存 = (ag_tool_spec){
                    .名称 = 远端运行时工具名称,
                    .描述 = 远端运行时工具描述,
                    .参数JSON = 远端运行时工具参数,
                    .只读 = 取布尔(值, "read_only", false),
                    .需要授权 = 取布尔(值, "requires_auth", true),
                    .已禁用 = !取布尔(值, "enabled", true),
                    .破坏性 = 取布尔(值, "destructive", false),
                    .始终同步 = 取布尔(值, "always_sync", false),
                };
                结果 = &远端运行时工具缓存;
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 结果;
}

static bool 远端运行时拥有(void *状态, const char *工作区,
                          const char *会话标识, const char *工具名称)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    添加串(文档, 根, "name", 工具名称);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    bool 拥有 = false;
    if (调用JSON(接口状态->调用者, 接口状态->需求,
                 "runtime-tools", "owns", 文档,
                 &响应, &错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, &错误)) {
            拥有 = 取布尔(回根, "owns", false);
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 拥有;
}

static int 远端运行时调用(void *状态, const char *工作区,
                         const char *会话标识, const char *工具名称,
                         const char *参数JSON, ag_tool_output *输出,
                         const ag_tool_exec *执行, ag_error *错误)
{
    (void)执行;
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    添加串(文档, 根, "name", 工具名称);
    添加串(文档, 根, "args", 参数JSON);
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 调用JSON(接口状态->调用者, 接口状态->需求,
                          "runtime-tools", "call", 文档, &响应, 错误);
    if (成功) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            int 结果码 = (int)取整(回根, "status", AG_OK);
            const char *文本 = 取串(回根, "text");
            if (文本) {
                输出->文本 = 复制文本(文本);
            }
            输出->是错误 = 取布尔(回根, "is_error", false);
            成功 = 结果码 == AG_OK;
            if (!成功) {
                设置错误(错误, (ag_status)结果码, "%s",
                         文本 ? 文本 : "runtime tool failed");
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static const ag_runtime_tools_ops 远端运行时工具操作 = {
    .数量 = 远端运行时数量,
    .取 = 远端运行时取,
    .拥有 = 远端运行时拥有,
    .调用 = 远端运行时调用,
};

/* ---- 用户输入 ---- */

static bool 远端询问(void *状态, const char *会话标识, const char *提示,
                     const char *占位, const char *选项JSON, bool 多选,
                     char *输出, size_t 容量, ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "session", 会话标识);
    添加串(文档, 根, "prompt", 提示);
    添加串(文档, 根, "placeholder", 占位);
    添加串(文档, 根, "options", 选项JSON);
    yyjson_mut_obj_add_bool(文档, 根, "multiple", 多选);
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 调用JSON(接口状态->调用者, "host.android", "user-input",
                          "ask", 文档, &响应, 错误);
    bool 回答成功 = false;
    if (成功) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            回答成功 = 取布尔(回根, "ok", false);
            const char *回答 = 取串(回根, "answer");
            if (回答 && 容量) {
                复制字符串(输出, 回答, 容量);
            }
            if (!回答成功) {
                const char *消息 = 取串(回根, "error");
                if (消息) {
                    设置错误(错误, AG_ERR_CANCELLED, "%s", 消息);
                }
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 回答成功;
}

static const ag_user_input_ops 远端用户输入操作 = {
    .询问 = 远端询问,
};

/* ---- 设备控制 ---- */

static int 远端设备控制请求(void *状态, const char *请求JSON, ag_buf *响应,
                         ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    const char *请求 = 请求JSON && *请求JSON ? 请求JSON : "{}";
    ag_buf 临时;
    初始化缓冲(&临时);
    bool 成功 = 调用远端(接口状态->调用者, 接口状态->需求,
                         "device.control", "request", 请求,
                         strlen(请求), &临时, 错误);
    if (成功 && 响应) {
        缓冲追加(响应, 临时.数据, 临时.长度);
    }
    释放缓冲(&临时);
    return 成功 ? AG_OK
                : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static const ag_device_control_ops 远端设备控制操作 = {
    .请求 = 远端设备控制请求,
};

/* ---- 浏览器控制 ---- */

static int 远端浏览器控制请求(void *状态, const char *请求JSON,
                              ag_buf *响应, ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    const char *请求 = 请求JSON && *请求JSON ? 请求JSON : "{}";
    ag_buf 临时;
    初始化缓冲(&临时);
    bool 成功 = 调用远端(接口状态->调用者, 接口状态->需求,
                         "browser.control", "request", 请求,
                         strlen(请求), &临时, 错误);
    if (成功 && 响应) {
        缓冲追加(响应, 临时.数据, 临时.长度);
    }
    释放缓冲(&临时);
    return 成功 ? AG_OK
                : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static const ag_browser_control_ops 远端浏览器控制操作 = {
    .请求 = 远端浏览器控制请求,
};

/* ---- 原始输入 ---- */

static int 远端设备输入请求(void *状态, const char *请求JSON, ag_buf *响应,
                         ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    const char *请求 = 请求JSON && *请求JSON ? 请求JSON : "{}";
    ag_buf 临时;
    初始化缓冲(&临时);
    bool 成功 = 调用远端(接口状态->调用者, 接口状态->需求,
                         "device.input", "request", 请求,
                         strlen(请求), &临时, 错误);
    if (成功 && 响应) {
        缓冲追加(响应, 临时.数据, 临时.长度);
    }
    释放缓冲(&临时);
    return 成功 ? AG_OK
                : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static const ag_device_input_ops 远端设备输入操作 = {
    .请求 = 远端设备输入请求,
};

/* ---- 感知媒体 ---- */

static int 远端感知媒体取媒体(void *状态, const char *请求JSON,
                             ag_buf *响应, ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    const char *请求 = 请求JSON && *请求JSON ? 请求JSON : "{}";
    ag_buf 临时;
    初始化缓冲(&临时);
    bool 成功 = 调用远端(接口状态->调用者, 接口状态->需求,
                         "perception.media", "request", 请求,
                         strlen(请求), &临时, 错误);
    if (成功 && 响应) {
        缓冲追加(响应, 临时.数据, 临时.长度);
    }
    释放缓冲(&临时);
    return 成功 ? AG_OK
                : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static const ag_perception_media_ops 远端感知媒体操作 = {
    .取媒体 = 远端感知媒体取媒体,
};

/* ---- 设备权限/访问 ---- */

static int 远端设备访问状态(void *状态, const char *请求JSON, ag_buf *响应,
                         ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    const char *请求 = 请求JSON && *请求JSON ? 请求JSON : "{}";
    ag_buf 临时;
    初始化缓冲(&临时);
    bool 成功 = 调用远端(接口状态->调用者, 接口状态->需求,
                         "device.access", "status", 请求, strlen(请求),
                         &临时, 错误);
    if (成功 && 响应) {
        缓冲追加(响应, 临时.数据, 临时.长度);
    }
    释放缓冲(&临时);
    return 成功 ? AG_OK
                : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端设备访问请求(void *状态, const char *请求JSON, ag_buf *响应,
                         ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    const char *请求 = 请求JSON && *请求JSON ? 请求JSON : "{}";
    ag_buf 临时;
    初始化缓冲(&临时);
    bool 成功 = 调用远端(接口状态->调用者, 接口状态->需求,
                         "device.access", "request", 请求, strlen(请求),
                         &临时, 错误);
    if (成功 && 响应) {
        缓冲追加(响应, 临时.数据, 临时.长度);
    }
    释放缓冲(&临时);
    return 成功 ? AG_OK
                : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static const ag_device_access_ops 远端设备访问操作 = {
    .状态 = 远端设备访问状态,
    .请求 = 远端设备访问请求,
};

/* ---- 后台控制 ---- */

static int 远端后台控制请求(void *状态, const char *请求JSON, ag_buf *响应,
                         ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    const char *请求 = 请求JSON && *请求JSON ? 请求JSON : "{}";
    ag_buf 临时;
    初始化缓冲(&临时);
    bool 成功 = 调用远端(接口状态->调用者, 接口状态->需求,
                         "background.control", "request", 请求,
                         strlen(请求), &临时, 错误);
    if (成功 && 响应) {
        缓冲追加(响应, 临时.数据, 临时.长度);
    }
    释放缓冲(&临时);
    return 成功 ? AG_OK
                : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static const ag_background_control_ops 远端后台控制操作 = {
    .请求 = 远端后台控制请求,
};

/* ---- 会话运行时 ---- */

static int 远端运行时设置回调(void *状态, const ag_runtime_callbacks *回调,
                             ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    if (!回调) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime callbacks");
        return AG_ERR_INVALID;
    }
    调用者->运行时回调 = *回调;
    调用者->有运行时回调 = true;
    return 调用远端(调用者, "session.runtime", "session-runtime",
                     "set_callbacks", "{}", 2, NULL, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端运行时确保(void *状态, const char *工作区,
                         const char *会话标识, const char *会话路径,
                         ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    添加串(文档, 根, "path", 会话路径);
    return 调用JSON(调用者, "session.runtime", "session-runtime", "ensure",
                     文档, NULL, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端运行时启动(void *状态, const char *工作区,
                         const char *会话标识, const char *文本,
                         const ag_attachment *附件, size_t 附件数量,
                         ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    添加串(文档, 根, "text", 文本);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    for (size_t 索引 = 0; 索引 < 附件数量; 索引++) {
        yyjson_mut_val *项 = yyjson_mut_obj(文档);
        添加串(文档, 项, "path", 附件[索引].路径);
        添加串(文档, 项, "mime", 附件[索引].MIME);
        yyjson_mut_arr_add_val(数组, 项);
    }
    yyjson_mut_obj_add_val(文档, 根, "attachments", 数组);
    return 调用JSON(调用者, "session.runtime", "session-runtime", "start",
                     文档, NULL, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static void 远端运行时取消(void *状态, const char *工作区,
                          const char *会话标识)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    ag_error 错误;
    清空错误(&错误);
    调用JSON(调用者, "session.runtime", "session-runtime", "cancel", 文档,
              NULL, &错误);
}

static bool 远端运行时运行中(void *状态, const char *工作区,
                            const char *会话标识)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    bool 运行中 = false;
    if (调用JSON(调用者, "session.runtime", "session-runtime", "running",
                 文档, &响应, &错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, &错误)) {
            运行中 = 取布尔(回根, "running", false);
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 运行中;
}

static bool 远端运行时任意运行中(void *状态)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    bool 运行中 = false;
    if (调用远端(调用者, "session.runtime", "session-runtime",
                 "any_running", "{}", 2, &响应, &错误)) {
        yyjson_doc *文档 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &文档, &根, &错误)) {
            运行中 = 取布尔(根, "running", false);
            yyjson_doc_free(文档);
        }
    }
    释放缓冲(&响应);
    return 运行中;
}

typedef struct 远端代理句柄 {
    char *工作区;
    char *会话;
    ag_agent *代理;
    size_t 借用;
    struct 远端代理句柄 *下一个;
} 远端代理句柄;

static pthread_mutex_t 远端代理锁 = PTHREAD_MUTEX_INITIALIZER;

static ag_agent *远端运行时代理(void *状态, const char *工作区,
                               const char *会话标识)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    uint64_t 标识 = 0;
    if (调用JSON(调用者, "session.runtime", "session-runtime", "agent",
                 文档, &响应, &错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, &错误)) {
            标识 = (uint64_t)取整(回根, "agent", 0);
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    if (!标识) {
        return NULL;
    }
    远端代理句柄 *目标 = NULL;
    pthread_mutex_lock(&远端代理锁);
    远端代理句柄 **游标 = (远端代理句柄 **)&调用者->代理表;
    while (*游标) {
        if (strcmp((*游标)->工作区, 工作区 ? 工作区 : "") == 0 &&
            strcmp((*游标)->会话, 会话标识 ? 会话标识 : "") == 0) {
            目标 = *游标;
            break;
        }
        游标 = &(*游标)->下一个;
    }
    if (!目标) {
        目标 = calloc(1, sizeof(*目标));
        if (目标) {
            目标->工作区 = 复制文本(工作区 ? 工作区 : "");
            目标->会话 = 复制文本(会话标识 ? 会话标识 : "");
            目标->代理 = calloc(1, sizeof(*目标->代理));
            if (!目标->工作区 || !目标->会话 || !目标->代理) {
                free(目标->工作区);
                free(目标->会话);
                free(目标->代理);
                free(目标);
                目标 = NULL;
            } else {
                *游标 = 目标;
            }
        }
    }
    ag_agent *代理 = NULL;
    if (目标) {
        目标->代理->状态 = (void *)(uintptr_t)标识;
        目标->借用++;
        代理 = 目标->代理;
    }
    pthread_mutex_unlock(&远端代理锁);
    return 代理;
}

static void 释放远端代理表(远端调用者 *调用者)
{
    if (!调用者) {
        return;
    }
    pthread_mutex_lock(&远端代理锁);
    远端代理句柄 *项 = (远端代理句柄 *)调用者->代理表;
    调用者->代理表 = NULL;
    pthread_mutex_unlock(&远端代理锁);
    while (项) {
        远端代理句柄 *下一个 = 项->下一个;
        free(项->工作区);
        free(项->会话);
        free(项->代理);
        free(项);
        项 = 下一个;
    }
}

static int 远端运行时丢弃(void *状态, const char *工作区,
                         const char *会话标识, ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    return 调用JSON(调用者, "session.runtime", "session-runtime", "discard",
                     文档, NULL, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端运行时读模型(void *状态, const char *工作区,
                           const char *会话标识, char *档案, size_t 档案容量,
                           char *思考强度, size_t 思考容量, ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 调用JSON(调用者, "session.runtime", "session-runtime",
                          "read_model", 文档, &响应, 错误);
    if (成功) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            const char *值 = 取串(回根, "profile");
            if (值) {
                复制字符串(档案, 值, 档案容量);
            }
            值 = 取串(回根, "effort");
            if (值) {
                复制字符串(思考强度, 值, 思考容量);
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端运行时写模型(void *状态, const char *工作区,
                           const char *会话标识, const char *档案,
                           const char *思考强度, ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    添加串(文档, 根, "profile", 档案);
    添加串(文档, 根, "effort", 思考强度);
    return 调用JSON(调用者, "session.runtime", "session-runtime",
                     "set_model", 文档, NULL, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端运行时删模型(void *状态, const char *工作区,
                           const char *会话标识, ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    return 调用JSON(调用者, "session.runtime", "session-runtime",
                     "delete_model", 文档, NULL, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端运行时重建空闲(void *状态, ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    return 调用远端(调用者, "session.runtime", "session-runtime",
                     "rebuild_idle", "{}", 2, NULL, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static int 远端运行时设置内部(void *状态, const char *工作区,
                            const char *会话标识, bool 内部, ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    yyjson_mut_obj_add_bool(文档, 根, "internal", 内部);
    return 调用JSON(调用者, "session.runtime", "session-runtime",
                     "set_internal", 文档, NULL, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static size_t 远端运行时槽数量(void *状态)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    size_t 数量 = 0;
    if (调用远端(调用者, "session.runtime", "session-runtime",
                 "slot_count", "{}", 2, &响应, &错误)) {
        yyjson_doc *文档 = NULL;
        yyjson_val *根 = NULL;
        if (取JSON响应(&响应, &文档, &根, &错误)) {
            数量 = (size_t)取整(根, "count", 0);
            yyjson_doc_free(文档);
        }
    }
    释放缓冲(&响应);
    return 数量;
}

static int 远端运行时注册进程(void *状态, const char *工作区,
                             const char *会话标识, int 进程)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    yyjson_mut_obj_add_int(文档, 根, "pid", 进程);
    ag_error 错误;
    清空错误(&错误);
    bool 成功 = 调用JSON(调用者, "session.runtime", "session-runtime",
                          "register_process", 文档, NULL, &错误);
    return 成功 ? AG_OK : (错误.代码 ? 错误.代码 : AG_ERR_IO);
}

static void 远端运行时注销进程(void *状态, const char *工作区, int 进程)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    yyjson_mut_obj_add_int(文档, 根, "pid", 进程);
    ag_error 错误;
    清空错误(&错误);
    调用JSON(调用者, "session.runtime", "session-runtime",
              "unregister_process", 文档, NULL, &错误);
}

static bool 远端运行时查找进程(void *状态, const char *工作区, int 进程,
                               char *会话标识, size_t 容量)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    yyjson_mut_obj_add_int(文档, 根, "pid", 进程);
    ag_buf 响应;
    初始化缓冲(&响应);
    ag_error 错误;
    清空错误(&错误);
    bool 找到 = false;
    if (调用JSON(调用者, "session.runtime", "session-runtime",
                 "lookup_process", 文档, &响应, &错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, &错误)) {
            找到 = 取布尔(回根, "found", false);
            const char *值 = 取串(回根, "session");
            if (找到 && 值) {
                复制字符串(会话标识, 值, 容量);
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 找到;
}

static void 远端运行时释放代理(void *状态, const char *工作区,
                               const char *会话标识)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    if (!调用者) {
        return;
    }
    pthread_mutex_lock(&远端代理锁);
    远端代理句柄 **游标 = (远端代理句柄 **)&调用者->代理表;
    while (*游标) {
        远端代理句柄 *项 = *游标;
        if (strcmp(项->工作区, 工作区 ? 工作区 : "") == 0 &&
            strcmp(项->会话, 会话标识 ? 会话标识 : "") == 0) {
            if (项->借用 > 0) {
                项->借用--;
            }
            if (项->借用 == 0) {
                *游标 = 项->下一个;
                free(项->工作区);
                free(项->会话);
                free(项->代理);
                free(项);
            }
            break;
        }
        游标 = &项->下一个;
    }
    pthread_mutex_unlock(&远端代理锁);
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    ag_error 错误;
    清空错误(&错误);
    (void)调用JSON(调用者, "session.runtime", "session-runtime",
                  "release_agent", 文档, NULL, &错误);
}

static int 远端运行时追加界面事件(void *状态, const char *工作区,
                                const char *会话标识, const char *JSON,
                                ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    if (!JSON) {
        设置错误(错误, AG_ERR_INVALID, "missing UI event");
        return AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    添加串(文档, 根, "json", JSON);
    return 调用JSON(调用者, "session.runtime", "session-runtime",
                     "append_ui_event", 文档, NULL, 错误)
               ? AG_OK
               : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static char *远端运行时工具任务列表(void *状态, const char *工作区,
                                  const char *会话标识, ag_error *错误)
{
    远端调用者 *调用者 = (远端调用者 *)状态;
    yyjson_mut_doc *文档 = 新响应(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "session", 会话标识);
    ag_buf 响应;
    初始化缓冲(&响应);
    char *结果 = NULL;
    if (调用JSON(调用者, "session.runtime", "session-runtime",
                 "tool_tasks", 文档, &响应, 错误)) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            const char *JSON = 取串(回根, "json");
            结果 = 复制文本(JSON ? JSON : "[]");
            if (!结果) {
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
            }
            yyjson_doc_free(回包);
        }
    }
    释放缓冲(&响应);
    return 结果;
}

static const ag_session_runtime_ops 远端会话运行时操作 = {
    .设置回调 = 远端运行时设置回调,
    .确保会话 = 远端运行时确保,
    .启动回合 = 远端运行时启动,
    .取消 = 远端运行时取消,
    .运行中 = 远端运行时运行中,
    .任意运行中 = 远端运行时任意运行中,
    .代理 = 远端运行时代理,
    .释放代理 = 远端运行时释放代理,
    .丢弃会话 = 远端运行时丢弃,
    .读取模型配置 = 远端运行时读模型,
    .设置模型配置 = 远端运行时写模型,
    .删除模型配置 = 远端运行时删模型,
    .重建空闲 = 远端运行时重建空闲,
    .槽数量 = 远端运行时槽数量,
    .设置内部 = 远端运行时设置内部,
    .注册进程 = 远端运行时注册进程,
    .注销进程 = 远端运行时注销进程,
    .查找进程会话 = 远端运行时查找进程,
    .追加界面事件 = 远端运行时追加界面事件,
    .工具任务列表 = 远端运行时工具任务列表,
};

/* ---- 检查点 ---- */

static int 远端检查点列出(void *状态, const char *工作区, const char *类型,
                        ag_checkpoint_info **列表, size_t *数量,
                        ag_error *错误)
{
    远端接口状态 *接口状态 = (远端接口状态 *)状态;
    if (列表) {
        *列表 = NULL;
    }
    if (数量) {
        *数量 = 0;
    }
    if (!接口状态 || !列表 || !数量) {
        设置错误(错误, AG_ERR_INVALID, "invalid checkpoint request");
        return AG_ERR_INVALID;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    添加串(文档, 根, "workspace", 工作区);
    添加串(文档, 根, "kind", 类型 ? 类型 : "checkpoints");
    ag_buf 响应;
    初始化缓冲(&响应);
    bool 成功 = 调用JSON(接口状态->调用者, "checkpoints", "checkpoints",
                         "list", 文档, &响应, 错误);
    int 结果码 = 成功 ? AG_OK
                     : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
    if (成功) {
        yyjson_doc *回包 = NULL;
        yyjson_val *回根 = NULL;
        if (取JSON响应(&响应, &回包, &回根, 错误)) {
            yyjson_val *数组 = yyjson_obj_get(回根, "items");
            size_t 长度 = yyjson_is_arr(数组) ? yyjson_arr_size(数组) : 0;
            ag_checkpoint_info *项 = 长度 ? calloc(长度, sizeof(*项)) : NULL;
            if (长度 && !项) {
                结果码 = AG_ERR_NOMEM;
                设置错误(错误, 结果码, "out of memory");
            } else {
                for (size_t 索引 = 0; 索引 < 长度; 索引++) {
                    yyjson_val *值 = yyjson_arr_get(数组, 索引);
                    ag_checkpoint_info *信息 = &项[索引];
                    const char *标识 = 取串(值, "id");
                    const char *种类 = 取串(值, "kind");
                    const char *创建 = 取串(值, "created_at");
                    const char *会话 = 取串(值, "session_id");
                    if (标识) {
                        复制字符串(信息->标识, 标识,
                                   sizeof(信息->标识));
                    }
                    if (种类) {
                        复制字符串(信息->类型, 种类,
                                   sizeof(信息->类型));
                    }
                    if (创建) {
                        复制字符串(信息->创建时间, 创建,
                                   sizeof(信息->创建时间));
                    }
                    if (会话) {
                        复制字符串(信息->会话标识, 会话,
                                   sizeof(信息->会话标识));
                    }
                    信息->文件数 = 取整(值, "files", 0);
                    信息->有会话 = 取布尔(值, "session", false);
                    信息->轮次数 = 取整(值, "turns", -1);
                    信息->有轮次 = 信息->轮次数 >= 0;
                }
                *列表 = 项;
                *数量 = 长度;
            }
            yyjson_doc_free(回包);
        } else {
            结果码 = 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
        }
    }
    释放缓冲(&响应);
    return 结果码;
}

static void 远端检查点释放列表(ag_checkpoint_info *列表, size_t 数量)
{
    (void)数量;
    free(列表);
}

static const ag_checkpoint_ops 远端检查点操作 = {
    .列出 = 远端检查点列出,
    .释放列表 = 远端检查点释放列表,
};

/* ---- 绑定构造 ---- */

int 远端接口_调用(远端调用者 *调用者, const char *需求ID,
                  const char *接口标识,
                  ag_plugin_interface_call_fn 调用, void *用户,
                  ag_error *错误)
{
    if (!调用者 || !需求ID || !接口标识 || !调用) {
        设置错误(错误, AG_ERR_INVALID, "invalid remote interface call");
        return AG_ERR_INVALID;
    }
    远端接口状态 状态 = {.调用者 = 调用者, .需求 = 需求ID};
    if (strcmp(接口标识, "workspace") == 0) {
        ag_workspace_binding 绑定 = {
            .操作 = &远端工作区操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "agent.config") == 0) {
        ag_agent_config_binding 绑定 = {
            .操作 = &远端配置操作,
            .状态 = 调用者,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "agent.domain") == 0) {
        ag_agent_domain_ops 操作 = 远端域操作;
        操作.版本 = 远端域版本;
        ag_agent_domain_binding 绑定 = {
            .操作 = &操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "session-runtime") == 0) {
        ag_session_runtime_binding 绑定 = {
            .操作 = &远端会话运行时操作,
            .状态 = 调用者,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "jobs") == 0) {
        /* jobs 的公共接口不带状态，回调会以 NULL 调用操作表；远端实现
         * 通过同线程上下文拿到发起这次调用的远端调用者。 */
        远端调用者 *旧调用者 = 远端任务调用者;
        远端任务调用者 = 调用者;
        int 结果 = 调用(&远端任务操作, 用户, 错误);
        远端任务调用者 = 旧调用者;
        return 结果;
    }
    if (strcmp(接口标识, "runtime-tools") == 0) {
        ag_runtime_tools_binding 绑定 = {
            .操作 = &远端运行时工具操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "user-input") == 0) {
        ag_user_input_binding 绑定 = {
            .操作 = &远端用户输入操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "device.control") == 0) {
        ag_device_control_binding 绑定 = {
            .操作 = &远端设备控制操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "browser.control") == 0) {
        ag_browser_control_binding 绑定 = {
            .操作 = &远端浏览器控制操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "device.input") == 0) {
        ag_device_input_binding 绑定 = {
            .操作 = &远端设备输入操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "perception.media") == 0) {
        ag_perception_media_binding 绑定 = {
            .操作 = &远端感知媒体操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "device.access") == 0) {
        ag_device_access_binding 绑定 = {
            .操作 = &远端设备访问操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "background.control") == 0) {
        ag_background_control_binding 绑定 = {
            .操作 = &远端后台控制操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    if (strcmp(接口标识, "checkpoints") == 0) {
        ag_checkpoint_binding 绑定 = {
            .操作 = &远端检查点操作,
            .状态 = &状态,
        };
        return 调用(&绑定, 用户, 错误);
    }
    设置错误(错误, AG_ERR_UNSUPPORTED, "remote interface %s/%s is not "
                                      "supported", 需求ID, 接口标识);
    return AG_ERR_UNSUPPORTED;
}

/* ---- 反向会话回调 ---- */

int 远端会话回调_分发(远端调用者 *调用者, const char *方法,
                     const void *主体, size_t 长度, ag_buf *响应,
                     ag_error *错误)
{
    if (!调用者 || !调用者->有运行时回调) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "runtime callbacks are absent");
        return AG_ERR_UNSUPPORTED;
    }
    yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    const char *会话 = 取串(根, "session");
    int 结果码 = AG_OK;
    if (strcmp(方法, "event") == 0) {
        ag_event 事件;
        char *存储[5];
        if (!事件从JSON(yyjson_obj_get(根, "event"), &事件, 存储, 错误)) {
            yyjson_doc_free(文档);
            return AG_ERR_INVALID;
        }
        if (调用者->运行时回调.事件) {
            调用者->运行时回调.事件(调用者->运行时回调.用户,
                                     会话 ? 会话 : "", &事件);
        }
        for (size_t 索引 = 0; 索引 < 5; 索引++) {
            free(存储[索引]);
        }
    } else if (strcmp(方法, "permission") == 0) {
        解码工具 工具;
        memset(&工具, 0, sizeof(工具));
        char 消息[1024] = {0};
        bool 允许 = false;
        if (!工具从JSON(yyjson_obj_get(根, "tool"), &工具, 错误)) {
            /* 权限回包必须始终有响应；无效工具直接拒绝，不能把未初始化
             * 的指针交给释放函数。 */
            复制字符串(消息, "invalid remote tool", sizeof(消息));
        } else if (调用者->运行时回调.授权) {
            允许 = 调用者->运行时回调.授权(
                调用者->运行时回调.用户, 会话 ? 会话 : "",
                &工具.规格, 取串(根, "args"), 消息, sizeof(消息));
        }
        解码工具_释放(&工具);
        yyjson_mut_doc *回包 = 新响应(NULL);
        if (!回包) {
            yyjson_doc_free(文档);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        yyjson_mut_val *对象 = yyjson_mut_doc_get_root(回包);
        yyjson_mut_obj_add_bool(回包, 对象, "allow", 允许);
        添加串(回包, 对象, "message", 消息);
        追加响应(响应, 回包, 错误);
    } else if (strcmp(方法, "done") == 0) {
        if (调用者->运行时回调.完成) {
            调用者->运行时回调.完成(调用者->运行时回调.用户,
                                     会话 ? 会话 : "",
                                     (int)取整(根, "status", AG_OK),
                                     取串(根, "error"),
                                     取布尔(根, "model_ended", false));
        }
    } else {
        结果码 = AG_ERR_UNSUPPORTED;
    }
    yyjson_doc_free(文档);
    return 结果码;
}

/* ---- 钩子事件 ---- */

bool 远端钩子_编码(const char *事件, const void *载荷, ag_buf *输出,
                   ag_error *错误)
{
    if (!事件 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid hook event");
        return false;
    }
    yyjson_mut_doc *文档 = 新响应(NULL);
    yyjson_mut_val *根 = yyjson_mut_doc_get_root(文档);
    if ((strcmp(事件, AG_RUNTIME_SESSION_START_EVENT) == 0 ||
         strcmp(事件, AG_RUNTIME_SESSION_END_EVENT) == 0) && 载荷) {
        const ag_runtime_session_event *会话 =
            (const ag_runtime_session_event *)载荷;
        添加串(文档, 根, "workspace", 会话->工作区);
        添加串(文档, 根, "session", 会话->会话标识);
    } else if (strcmp(事件, AG_RUNTIME_SESSION_TURN_END_EVENT) == 0 &&
               载荷) {
        const ag_runtime_session_turn_event *回合 =
            (const ag_runtime_session_turn_event *)载荷;
        添加串(文档, 根, "workspace", 回合->工作区);
        添加串(文档, 根, "session", 回合->会话标识);
        yyjson_mut_obj_add_int(文档, 根, "status", 回合->结果码);
        yyjson_mut_obj_add_bool(文档, 根, "model_ended", 回合->模型结束);
        添加串(文档, 根, "error", 回合->错误消息);
    } else if (strcmp(事件, AG_EVENT_FS_CHANGED) == 0 && 载荷) {
        const ag_fs_change_event *变化 = (const ag_fs_change_event *)载荷;
        添加串(文档, 根, "path", 变化->路径);
        添加串(文档, 根, "diff", 变化->差异);
        yyjson_mut_obj_add_bool(文档, 根, "created", 变化->创建);
        yyjson_mut_obj_add_bool(文档, 根, "deleted", 变化->删除);
        添加串(文档, 根, "workspace", 变化->工作区);
        添加串(文档, 根, "session", 变化->会话标识);
        添加串(文档, 根, "source", 变化->来源);
    } else if (strcmp(事件, AG_EVENT_FS_RESTORED) == 0 && 载荷) {
        const ag_restore_event *恢复 = (const ag_restore_event *)载荷;
        yyjson_mut_obj_add_uint(文档, 根, "files", 恢复->文件数);
        添加串(文档, 根, "operation", 恢复->操作);
    }
    return 追加响应(输出, 文档, 错误);
}

static char *钩子串(yyjson_val *根, const char *键)
{
    return 复制文本(取串(根, 键) ? 取串(根, 键) : "");
}

void 远端钩子载荷_释放(远端钩子载荷 *载荷)
{
    if (!载荷) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 8; 索引++) {
        free(载荷->字段[索引]);
        载荷->字段[索引] = NULL;
    }
    memset(载荷, 0, sizeof(*载荷));
}

bool 远端钩子_解码(const char *事件, const void *主体, size_t 长度,
                   void *载荷存储, void **载荷, ag_error *错误)
{
    if (载荷) {
        *载荷 = NULL;
    }
    if (!事件 || !载荷) {
        return true;
    }
    yyjson_doc *文档 = 解析主体(主体, 长度, 错误);
    if (!文档) {
        return false;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    远端钩子载荷 *存储 = (远端钩子载荷 *)载荷存储;
    if (strcmp(事件, AG_RUNTIME_SESSION_START_EVENT) == 0 ||
        strcmp(事件, AG_RUNTIME_SESSION_END_EVENT) == 0) {
        存储->字段[0] = 钩子串(根, "workspace");
        存储->字段[1] = 钩子串(根, "session");
        存储->会话 = (ag_runtime_session_event){
            .工作区 = 存储->字段[0],
            .会话标识 = 存储->字段[1],
        };
        *载荷 = &存储->会话;
    } else if (strcmp(事件, AG_RUNTIME_SESSION_TURN_END_EVENT) == 0) {
        存储->字段[0] = 钩子串(根, "workspace");
        存储->字段[1] = 钩子串(根, "session");
        存储->字段[2] = 钩子串(根, "error");
        存储->回合完成 = (ag_runtime_session_turn_event){
            .工作区 = 存储->字段[0],
            .会话标识 = 存储->字段[1],
            .结果码 = (int)取整(根, "status", AG_OK),
            .模型结束 = 取布尔(根, "model_ended", false),
            .错误消息 = 存储->字段[2],
        };
        *载荷 = &存储->回合完成;
    } else if (strcmp(事件, AG_EVENT_FS_CHANGED) == 0) {
        for (size_t 索引 = 0; 索引 < 5; 索引++) {
            const char *键[] = {"path", "diff", "workspace", "session",
                                "source"};
            存储->字段[索引] = 钩子串(根, 键[索引]);
        }
        存储->变化 = (ag_fs_change_event){
            .路径 = 存储->字段[0],
            .差异 = 存储->字段[1],
            .创建 = 取布尔(根, "created", false),
            .删除 = 取布尔(根, "deleted", false),
            .工作区 = 存储->字段[2],
            .会话标识 = 存储->字段[3],
            .来源 = 存储->字段[4],
        };
        *载荷 = &存储->变化;
    } else if (strcmp(事件, AG_EVENT_FS_RESTORED) == 0) {
        存储->字段[0] = 钩子串(根, "operation");
        存储->恢复 = (ag_restore_event){
            .文件数 = (size_t)取整(根, "files", 0),
            .操作 = 存储->字段[0],
        };
        *载荷 = &存储->恢复;
    }
    yyjson_doc_free(文档);
    return true;
}

void 远端服务_销毁(远端服务环境 *环境)
{
    if (!环境) {
        return;
    }
    释放服务代理(环境);
    代理工具 *工具 = (代理工具 *)环境->工具列表;
    while (工具) {
        代理工具 *下一个 = 工具->下一个;
        解码工具_释放(&工具->规格);
        free(工具->调用者);
        free(工具);
        工具 = 下一个;
    }
    环境->工具列表 = NULL;
}

void 远端调用者_初始化(远端调用者 *调用者, void *状态, ag_context 上下文,
                       bool (*发送)(void *, const char *, const char *,
                                    const char *, const void *, size_t,
                                    ag_buf *, ag_error *),
                       bool (*注册工具回调)(void *, const ag_tool_spec *,
                                          ag_tool_execute_fn, void *,
                                          uint32_t *, ag_error *))
{
    if (!调用者) {
        return;
    }
    memset(调用者, 0, sizeof(*调用者));
    调用者->状态 = 状态;
    调用者->上下文 = 上下文;
    调用者->发送 = 发送;
    调用者->注册工具回调 = 注册工具回调;
    pthread_mutex_init(&调用者->配置锁, NULL);
    pthread_mutex_init(&调用者->动态提示锁, NULL);
}

void 远端调用者_销毁(远端调用者 *调用者)
{
    if (!调用者) {
        return;
    }
    if (调用者->配置) {
        释放配置(调用者->配置);
        free(调用者->配置);
        调用者->配置 = NULL;
    }
    配置回收 *回收 = (配置回收 *)调用者->配置回收;
    while (回收) {
        配置回收 *下一个 = 回收->下一个;
        if (回收->配置) {
            释放配置(回收->配置);
            free(回收->配置);
        }
        free(回收);
        回收 = 下一个;
    }
    调用者->配置回收 = NULL;
    free(调用者->配置快照);
    调用者->配置快照 = NULL;
    调用者->配置快照长度 = 0;
    释放远端代理表(调用者);
    远端动态提示 *提示 = (远端动态提示 *)调用者->动态提示表;
    while (提示) {
        远端动态提示 *下一个 = 提示->下一个;
        释放远端动态提示项(提示);
        提示 = 下一个;
    }
    调用者->动态提示表 = NULL;
    pthread_mutex_destroy(&调用者->动态提示锁);
    pthread_mutex_destroy(&调用者->配置锁);
}
