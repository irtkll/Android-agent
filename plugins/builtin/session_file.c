/* JSONL Session：投影、自动/手动压缩、分叉。 */
#include "agent/kernel.h"

#include "插件宿主/util.h"
#include "agent/runtime.h"
#include "agent/workspace.h"
#include "context_archive.h"
#include "utf8.h"
#include "yyjson.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define 会话读取上限 (64u * 1024u * 1024u)

/* 会话工厂拿不到插件上下文，配置回退使用插件自己的上下文。 */
static ag_context JSONL插件上下文;

/* 会话列表的标题/指纹缓存：按路径 + size + mtime 失效，避免每次刷新
 * 都把每个会话文件从头读一遍。 */
typedef struct 会话信息缓存 {
    char 路径[PATH_MAX];
    off_t 大小;
    struct timespec 修改时间;
    char 指纹[AG_SESSION_FINGERPRINT_MAX];
    char *标题;
    struct 会话信息缓存 *下一个;
} 会话信息缓存;

static pthread_mutex_t 会话缓存锁 = PTHREAD_MUTEX_INITIALIZER;
static 会话信息缓存 *会话缓存列表;
static size_t 会话缓存数量;

static bool 会话缓存查询(const char *路径, const struct stat *信息,
                         char *指纹, size_t 容量, char **标题)
{
    if (标题) {
        *标题 = NULL;
    }
    if (!路径 || !信息) {
        return false;
    }
    bool 命中 = false;
    pthread_mutex_lock(&会话缓存锁);
    for (会话信息缓存 *项 = 会话缓存列表; 项; 项 = 项->下一个) {
        if (strcmp(项->路径, 路径) != 0 ||
            项->大小 != 信息->st_size ||
            项->修改时间.tv_sec != 信息->st_mtim.tv_sec ||
            项->修改时间.tv_nsec != 信息->st_mtim.tv_nsec) {
            continue;
        }
        if (指纹 && 容量) {
            复制字符串(指纹, 项->指纹, 容量);
        }
        if (标题 && 项->标题) {
            *标题 = 复制文本(项->标题);
        }
        命中 = true;
        break;
    }
    pthread_mutex_unlock(&会话缓存锁);
    return 命中;
}

static void 会话缓存写入(const char *路径, const struct stat *信息,
                         const char *指纹, const char *标题)
{
    if (!路径 || !信息 || !指纹) {
        return;
    }
    pthread_mutex_lock(&会话缓存锁);
    会话信息缓存 *项 = NULL;
    for (会话信息缓存 *当前 = 会话缓存列表; 当前; 当前 = 当前->下一个) {
        if (strcmp(当前->路径, 路径) == 0) {
            项 = 当前;
            break;
        }
    }
    if (!项) {
        项 = 分配清零内存(1, sizeof(*项));
        if (!项) {
            pthread_mutex_unlock(&会话缓存锁);
            return;
        }
        复制字符串(项->路径, 路径, sizeof(项->路径));
        项->下一个 = 会话缓存列表;
        会话缓存列表 = 项;
        会话缓存数量++;
    }
    free(项->标题);
    项->标题 = 标题 ? 复制文本(标题) : NULL;
    项->大小 = 信息->st_size;
    项->修改时间 = 信息->st_mtim;
    复制字符串(项->指纹, 指纹, sizeof(项->指纹));
    if (会话缓存数量 > 256) {
        会话信息缓存 *前一个 = NULL;
        会话信息缓存 *末尾 = 会话缓存列表;
        while (末尾 && 末尾->下一个) {
            前一个 = 末尾;
            末尾 = 末尾->下一个;
        }
        if (末尾) {
            if (前一个) {
                前一个->下一个 = NULL;
            } else {
                会话缓存列表 = NULL;
            }
            free(末尾->标题);
            free(末尾);
            会话缓存数量--;
        }
    }
    pthread_mutex_unlock(&会话缓存锁);
}

static void 清空会话信息缓存(void *用户)
{
    (void)用户;
    pthread_mutex_lock(&会话缓存锁);
    会话信息缓存 *项 = 会话缓存列表;
    会话缓存列表 = NULL;
    会话缓存数量 = 0;
    pthread_mutex_unlock(&会话缓存锁);
    while (项) {
        会话信息缓存 *下一个 = 项->下一个;
        free(项->标题);
        free(项);
        项 = 下一个;
    }
}

typedef struct jsonl_session {
    ag_message_list 消息列表;
    const ag_config *配置;
    pthread_mutex_t 锁; /* 保护 已同步/需要重写/已删除 与文件追加 */
    char *目录;
    char *分叉目录;
    char *路径;
    size_t 已同步;
    bool 需要重写;
    uint64_t 末条指纹;
    bool 末条指纹有效;
    /* 最近一次压缩后，新消息从这个下标开始；压缩前的用量不能继续触发
     * 下一次自动压缩。 */
    size_t 压缩基线;
    struct jsonl_session *注册下一个;
    _Atomic bool 已删除;
    /* 只进历史投影、不进模型上下文的界面事件（role=diff）。 */
    struct jsonl_ui_event *界面事件头;
    struct jsonl_ui_event *界面事件尾;
} jsonl_session;

typedef struct jsonl_ui_event {
    char *JSON;
    size_t after; /* 在多少条消息之后 */
    struct jsonl_ui_event *下一个;
} jsonl_ui_event;

static void 记录界面事件(jsonl_session *会话, const char *行, size_t 长度,
                       size_t after)
{
    if (!会话 || !行 || 长度 == 0) {
        return;
    }
    jsonl_ui_event *事件 = 分配清零内存(1, sizeof(*事件));
    if (!事件) {
        return;
    }
    事件->JSON = 分配内存(长度 + 1);
    if (!事件->JSON) {
        free(事件);
        return;
    }
    memcpy(事件->JSON, 行, 长度);
    事件->JSON[长度] = '\0';
    事件->after = after;
    if (会话->界面事件尾) {
        会话->界面事件尾->下一个 = 事件;
    } else {
        会话->界面事件头 = 事件;
    }
    会话->界面事件尾 = 事件;
}

/* 管理器删除一个会话文件时，可能还有后台会话对象在内存里；必须让它们
 * 停止追加，否则下次同步会用 "ab" 把已删除的文件重建出来。 */
static pthread_mutex_t 会话注册锁 = PTHREAD_MUTEX_INITIALIZER;
static jsonl_session *会话注册表;

static void 注册会话(jsonl_session *会话)
{
    if (!会话) {
        return;
    }
    pthread_mutex_lock(&会话注册锁);
    会话->注册下一个 = 会话注册表;
    会话注册表 = 会话;
    pthread_mutex_unlock(&会话注册锁);
}

static void 注销会话(jsonl_session *会话)
{
    if (!会话) {
        return;
    }
    pthread_mutex_lock(&会话注册锁);
    jsonl_session **游标 = &会话注册表;
    while (*游标 && *游标 != 会话) {
        游标 = &(*游标)->注册下一个;
    }
    if (*游标 == 会话) {
        *游标 = 会话->注册下一个;
    }
    会话->注册下一个 = NULL;
    pthread_mutex_unlock(&会话注册锁);
}

static void 标记会话文件已删除(const char *路径)
{
    if (!路径 || !*路径) {
        return;
    }
    pthread_mutex_lock(&会话注册锁);
    for (jsonl_session *会话 = 会话注册表; 会话;
         会话 = 会话->注册下一个) {
        if (会话->路径 && strcmp(会话->路径, 路径) == 0) {
            pthread_mutex_lock(&会话->锁);
            atomic_store(&会话->已删除, true);
            会话->已同步 = 0;
            会话->需要重写 = false;
            pthread_mutex_unlock(&会话->锁);
        }
    }
    pthread_mutex_unlock(&会话注册锁);
}

static void 释放JSONL会话(jsonl_session *会话)
{
    if (!会话) {
        return;
    }
    注销会话(会话);
    /* 等仍在追加文件/改写状态的同步线程退出，再释放消息列表和锁。 */
    pthread_mutex_lock(&会话->锁);
    释放消息列表(&会话->消息列表);
    free(会话->目录);
    free(会话->分叉目录);
    free(会话->路径);
    jsonl_ui_event *界面事件 = 会话->界面事件头;
    while (界面事件) {
        jsonl_ui_event *下一个 = 界面事件->下一个;
        free(界面事件->JSON);
        free(界面事件);
        界面事件 = 下一个;
    }
    pthread_mutex_unlock(&会话->锁);
    pthread_mutex_destroy(&会话->锁);
    free(会话);
}

static void 读取用量JSON(yyjson_val *根, ag_message *消息)
{
    if (!根 || !消息) {
        return;
    }
    yyjson_val *用量 = yyjson_obj_get(根, "usage");
    if (!yyjson_is_obj(用量)) {
        return;
    }
    ag_usage *目标 = &消息->用量;
    yyjson_val *值 = yyjson_obj_get(用量, "input");
    if (yyjson_is_int(值)) 目标->输入令牌 = yyjson_get_sint(值);
    值 = yyjson_obj_get(用量, "output");
    if (yyjson_is_int(值)) 目标->输出令牌 = yyjson_get_sint(值);
    值 = yyjson_obj_get(用量, "cache_read");
    if (yyjson_is_int(值)) 目标->缓存读取令牌 = yyjson_get_sint(值);
    值 = yyjson_obj_get(用量, "cache_write");
    if (yyjson_is_int(值)) 目标->缓存写入令牌 = yyjson_get_sint(值);
    值 = yyjson_obj_get(用量, "cache_rate");
    if (yyjson_is_real(值) || yyjson_is_int(值)) {
        目标->缓存命中率 = yyjson_get_real(值);
    }
    值 = yyjson_obj_get(用量, "cache_valid");
    if (yyjson_is_bool(值)) 目标->缓存命中率有效 = yyjson_get_bool(值);
    值 = yyjson_obj_get(用量, "prepare_ms");
    if (yyjson_is_int(值)) 目标->准备毫秒 = yyjson_get_sint(值);
    值 = yyjson_obj_get(用量, "transmit_ms");
    if (yyjson_is_int(值)) 目标->传输毫秒 = yyjson_get_sint(值);
    值 = yyjson_obj_get(用量, "first_token_ms");
    if (yyjson_is_int(值)) 目标->首令牌毫秒 = yyjson_get_sint(值);
    值 = yyjson_obj_get(用量, "generation_ms");
    if (yyjson_is_int(值)) 目标->生成毫秒 = yyjson_get_sint(值);
    值 = yyjson_obj_get(用量, "total_ms");
    if (yyjson_is_int(值)) 目标->总时长毫秒 = yyjson_get_sint(值);
    值 = yyjson_obj_get(用量, "input_exact");
    if (yyjson_is_bool(值)) 目标->输入精确 = yyjson_get_bool(值);
    值 = yyjson_obj_get(用量, "output_exact");
    if (yyjson_is_bool(值)) 目标->输出精确 = yyjson_get_bool(值);
    值 = yyjson_obj_get(用量, "estimated");
    if (yyjson_is_bool(值)) 目标->分类估算 = yyjson_get_bool(值);
    值 = yyjson_obj_get(用量, "valid");
    if (yyjson_is_bool(值)) 目标->有效 = yyjson_get_bool(值);
    yyjson_val *分类 = yyjson_obj_get(用量, "categories");
    if (yyjson_is_arr(分类)) {
        size_t 数量 = yyjson_arr_size(分类);
        if (数量 > AG_USAGE_CATEGORY_COUNT) {
            数量 = AG_USAGE_CATEGORY_COUNT;
        }
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_val *项 = yyjson_arr_get(分类, 索引);
            if (yyjson_is_int(项)) {
                目标->分类令牌[索引] = yyjson_get_sint(项);
            }
        }
    }
    消息->有用量 = true;
}

static void 读取回合状态JSON(yyjson_val *根, ag_message *消息)
{
    if (!根 || !消息) {
        return;
    }
    yyjson_val *状态 = yyjson_obj_get(根, "turn_state");
    if (!yyjson_is_obj(状态)) {
        return;
    }
    yyjson_val *值 = yyjson_obj_get(状态, "can_continue");
    if (yyjson_is_bool(值)) {
        消息->可继续 = yyjson_get_bool(值);
    }
    值 = yyjson_obj_get(状态, "retryable");
    if (yyjson_is_bool(值)) {
        消息->可重试 = yyjson_get_bool(值);
    }
    值 = yyjson_obj_get(状态, "error");
    if (yyjson_is_str(值)) {
        char *副本 = 复制文本(yyjson_get_str(值));
        if (副本) {
            free(消息->回合错误);
            消息->回合错误 = 副本;
        }
    }
    消息->有回合状态 = true;
}

/* 返回 true 表示丢弃了旧格式写入的续写哨兵，调用方需要重写会话文件。 */
static bool 追加消息到列表(ag_message_list *列表, yyjson_val *根)
{
    if (!列表 || !根 || !yyjson_is_obj(根)) {
        return false;
    }
    yyjson_val *角色值 = yyjson_obj_get(根, "role");
    if (!yyjson_is_str(角色值)) {
        /* 流式 journal 记录（type=text/reasoning/start）不是消息。 */
        return false;
    }
    const char *角色名 = yyjson_get_str(角色值);
    /* role=diff 是界面事件，不是模型消息；由 管理器历史JSON 原样输出。 */
    if (strcmp(角色名, "diff") == 0) {
        return false;
    }
    ag_role 角色 = 名称转角色(角色名);
    yyjson_val *内容值 = yyjson_obj_get(根, "content");
    const char *内容 = yyjson_is_str(内容值) ? yyjson_get_str(内容值) : "";
    /* 旧版本把续写哨兵当普通用户消息写进了 history；丢弃并重写文件，
     * 之后历史里不会再出现这条记录。 */
    if (角色 == AG_ROLE_USER && strcmp(内容, AGENT_CONTINUE_TEXT) == 0) {
        return true;
    }
    ag_message *消息 = 消息列表追加(列表, 角色, 内容);
    if (!消息) {
        return false;
    }
    yyjson_val *推理值 = yyjson_obj_get(根, "reasoning");
    if (yyjson_is_str(推理值)) {
        消息设置推理(消息, yyjson_get_str(推理值));
    }
    yyjson_val *推理签名值 = yyjson_obj_get(根, "reasoning_signature");
    if (yyjson_is_str(推理签名值)) {
        消息设置推理签名(消息, yyjson_get_str(推理签名值));
    }
    yyjson_val *调用标识值 = yyjson_obj_get(根, "tool_call_id");
    if (yyjson_is_str(调用标识值)) {
        消息设置工具调用ID(消息, yyjson_get_str(调用标识值));
    }
    yyjson_val *消息标识值 = yyjson_obj_get(根, "id");
    if (yyjson_is_str(消息标识值)) {
        消息设置标识(消息, yyjson_get_str(消息标识值));
    }
    yyjson_val *工具耗时值 = yyjson_obj_get(根, "tool_ms");
    if (yyjson_is_int(工具耗时值)) {
        消息->工具耗时毫秒 = yyjson_get_sint(工具耗时值);
    }
    yyjson_val *工具错误值 = yyjson_obj_get(根, "tool_error");
    if (yyjson_is_bool(工具错误值)) {
        消息->工具错误 = yyjson_get_bool(工具错误值);
    }
    yyjson_val *调用数组 = yyjson_obj_get(根, "tool_calls");
    if (yyjson_is_arr(调用数组)) {
        size_t 数量 = yyjson_arr_size(调用数组);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_val *调用 = yyjson_arr_get(调用数组, 索引);
            yyjson_val *标识 = yyjson_obj_get(调用, "id");
            yyjson_val *名称 = yyjson_obj_get(调用, "name");
            yyjson_val *参数 = yyjson_obj_get(调用, "arguments");
            消息添加工具调用(
                消息, yyjson_is_str(标识) ? yyjson_get_str(标识) : "",
                yyjson_is_str(名称) ? yyjson_get_str(名称) : "",
                yyjson_is_str(参数) ? yyjson_get_str(参数) : "{}");
        }
    }
    yyjson_val *附件数组 = yyjson_obj_get(根, "attachments");
    if (yyjson_is_arr(附件数组)) {
        size_t 数量 = yyjson_arr_size(附件数组);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_val *附件 = yyjson_arr_get(附件数组, 索引);
            if (!yyjson_is_obj(附件)) {
                continue;
            }
            yyjson_val *路径 = yyjson_obj_get(附件, "path");
            yyjson_val *MIME = yyjson_obj_get(附件, "mime");
            if (yyjson_is_str(路径)) {
                消息添加附件(消息, yyjson_get_str(路径),
                             yyjson_is_str(MIME) ? yyjson_get_str(MIME)
                                                  : "");
            }
        }
    }
    读取用量JSON(根, 消息);
    读取回合状态JSON(根, 消息);
    return false;
}

static bool 写消息(FILE *文件, ag_message *消息);

static bool 归档路径(jsonl_session *会话, char *输出, size_t 容量)
{
    if (!会话 || !会话->路径 || !输出) {
        return false;
    }
    int 长度 = snprintf(输出, 容量, "%s.archive.jsonl", 会话->路径);
    return 长度 > 0 && 长度 < (int)容量;
}

static size_t 估算文本令牌(const char *文本)
{
    if (!文本) {
        return 0;
    }
    size_t ascii = 0;
    size_t 宽字符 = 0;
    for (size_t 位置 = 0; 文本[位置];) {
        unsigned char 字符 = (unsigned char)文本[位置];
        if (字符 < 0x80) {
            ascii++;
            位置++;
        } else {
            宽字符++;
            位置++;
            while (文本[位置] &&
                   ((unsigned char)文本[位置] & 0xC0) == 0x80) {
                位置++;
            }
        }
    }
    return (ascii + 3) / 4 + 宽字符;
}

static size_t 估算消息令牌(const ag_message *消息)
{
    if (!消息) {
        return 0;
    }
    size_t 令牌 = 4;
    令牌 += 估算文本令牌(消息->内容);
    令牌 += 估算文本令牌(消息->推理);
    令牌 += 估算文本令牌(消息->工具调用标识);
    令牌 += 估算文本令牌(消息->回合错误);
    for (size_t 索引 = 0; 索引 < 消息->工具调用数量; 索引++) {
        令牌 += 4;
        令牌 += 估算文本令牌(消息->工具调用[索引].名称);
        令牌 += 估算文本令牌(消息->工具调用[索引].参数);
    }
    for (size_t 索引 = 0; 索引 < 消息->附件数量; 索引++) {
        令牌 += 4;
        令牌 += 估算文本令牌(消息->附件[索引].路径);
        令牌 += 估算文本令牌(消息->附件[索引].MIME);
    }
    return 令牌;
}

static size_t 估算列表令牌(const ag_message_list *列表)
{
    if (!列表) {
        return 0;
    }
    size_t 令牌 = 0;
    for (size_t 索引 = 0; 索引 < 列表->长度; 索引++) {
        令牌 += 估算消息令牌(&列表->项目[索引]);
    }
    return 令牌;
}

static bool 归档范围(jsonl_session *会话, ag_message_list *列表,
                        size_t 开始, size_t 结束, size_t *数量输出)
{
    if (数量输出) {
        *数量输出 = 0;
    }
    if (!会话 || !列表 || 开始 >= 结束) {
        return true;
    }
    char 路径[PATH_MAX];
    if (!归档路径(会话, 路径, sizeof(路径))) {
        return false;
    }
    FILE *文件 = fopen(路径, "ab");
    if (!文件) {
        写日志(AG_LOG_WARN, "session archive: cannot open %s", 路径);
        return false;
    }
    size_t 数量 = 0;
    bool 成功 = true;
    for (size_t 索引 = 开始; 索引 < 结束 && 索引 < 列表->长度; 索引++) {
        if (列表->项目[索引].角色 == AG_ROLE_SYSTEM) {
            continue;
        }
        if (!写消息(文件, &列表->项目[索引])) {
            成功 = false;
            break;
        }
        数量++;
    }
    fflush(文件);
    fclose(文件);
    if (数量输出) {
        *数量输出 = 数量;
    }
    return 成功;
}

static void 应用裁剪(jsonl_session *会话, size_t 开始, size_t 归档数量)
{
    ag_message_list 旧列表 = 会话->消息列表;
    ag_message_list 新列表;
    初始化消息列表(&新列表);
    bool 有系统 = 旧列表.长度 > 0 &&
                  旧列表.项目[0].角色 == AG_ROLE_SYSTEM;
    if (有系统) {
        消息列表压入(&新列表, &旧列表.项目[0]);
        if (开始 == 0) {
            开始 = 1;
        }
    }
    if (归档数量 > 0) {
        char 通知[512];
        snprintf(通知, sizeof(通知),
                 "[Context archive] %zu earlier messages were archived "
                 "to fit the context window. Use memory_recall on your own "
                 "initiative when you need earlier details.",
                 归档数量);
        消息列表追加(&新列表, AG_ROLE_SYSTEM, 通知);
    }
    for (size_t 索引 = 开始; 索引 < 旧列表.长度; 索引++) {
        消息列表压入(&新列表, &旧列表.项目[索引]);
    }
    释放消息列表(&旧列表);
    会话->消息列表 = 新列表;
    会话->已同步 = 0;
    会话->需要重写 = true;
    会话->压缩基线 = 会话->消息列表.长度;
}

/* 裁剪起点必须落在完整的工具调用组边界上：一条 assistant(tool_calls)
 * 和它后面的全部 tool 消息要么一起保留，要么一起归档，否则下一轮请求
 * 会因为孤立 tool_calls/tool 结果直接 400。 */
static size_t 对齐工具消息起点(ag_message_list *列表, size_t 下限,
                                size_t 开始)
{
    if (!列表 || 开始 >= 列表->长度) {
        return 开始;
    }
    if (列表->项目[开始].角色 != AG_ROLE_TOOL) {
        return 开始;
    }
    size_t 组首 = 开始;
    while (组首 > 下限 && 列表->项目[组首 - 1].角色 == AG_ROLE_TOOL) {
        组首--;
    }
    if (组首 > 下限 &&
        列表->项目[组首 - 1].角色 == AG_ROLE_ASSISTANT &&
        列表->项目[组首 - 1].工具调用数量 > 0) {
        return 组首 - 1;
    }
    /* 找不到对应的 assistant（历史已损坏）：丢弃整组 tool 结果，
     * 至少不要生成孤立的 tool 消息。 */
    size_t 下一组 = 开始;
    while (下一组 < 列表->长度 &&
           列表->项目[下一组].角色 == AG_ROLE_TOOL) {
        下一组++;
    }
    return 下一组;
}

static void 压缩到令牌预算(jsonl_session *会话, size_t 预算)
{
    if (!会话 || 会话->消息列表.长度 < 2) {
        return;
    }
    ag_message_list *旧列表 = &会话->消息列表;
    bool 有系统 = 旧列表->项目[0].角色 == AG_ROLE_SYSTEM;
    size_t 下限 = 有系统 ? 1 : 0;
    size_t 已用 = 有系统 ? 估算消息令牌(&旧列表->项目[0]) : 0;
    size_t 开始 = 旧列表->长度;
    for (size_t 索引 = 旧列表->长度; 索引 > 下限; 索引--) {
        size_t 令牌 = 估算消息令牌(&旧列表->项目[索引 - 1]);
        if (开始 < 旧列表->长度 && 已用 + 令牌 > 预算) {
            break;
        }
        已用 += 令牌;
        开始 = 索引 - 1;
    }
    if (开始 == 旧列表->长度 && 旧列表->长度 > 下限) {
        开始 = 旧列表->长度 - 1;
    }
    开始 = 对齐工具消息起点(旧列表, 下限, 开始);
    size_t 归档数量 = 0;
    if (!归档范围(会话, 旧列表, 下限, 开始, &归档数量)) {
        /* 归档写失败时不能把消息从上下文删掉，否则两边都没有。 */
        写日志(AG_LOG_WARN,
               "session compaction skipped: archive write failed");
        return;
    }
    应用裁剪(会话, 开始, 归档数量);
}

static int 当前上下文窗口(jsonl_session *会话)
{
    if (!会话) {
        return 0;
    }
    if (会话->配置) {
        return 会话->配置->上下文窗口;
    }
    if (!JSONL插件上下文) {
        return 0;
    }
    const ag_config *配置 = 取代理配置(JSONL插件上下文);
    return 配置 ? 配置->上下文窗口 : 0;
}

static int64_t 最后输入令牌(jsonl_session *会话)
{
    if (!会话) {
        return 0;
    }
    size_t 起点 = 会话->压缩基线;
    if (起点 > 会话->消息列表.长度) {
        起点 = 会话->消息列表.长度;
    }
    for (size_t 索引 = 会话->消息列表.长度; 索引 > 起点; 索引--) {
        const ag_message *消息 = &会话->消息列表.项目[索引 - 1];
        if (消息->有用量 && 消息->用量.输入令牌 > 0) {
            return 消息->用量.输入令牌;
        }
    }
    return 0;
}

static bool 自动压缩会话(jsonl_session *会话, bool 手动)
{
    if (!会话) {
        return false;
    }
    int 窗口 = 当前上下文窗口(会话);
    if (窗口 > 0) {
        size_t 使用 = 0;
        int64_t 实际 = 最后输入令牌(会话);
        if (实际 > 0) {
            使用 = (size_t)实际;
        } else {
            使用 = 估算列表令牌(&会话->消息列表);
        }
        if (手动 || (uint64_t)使用 * 100 >= (uint64_t)窗口 * 97) {
            size_t 预算 = (size_t)窗口 * 5 / 100;
            if (预算 == 0) {
                预算 = 1;
            }
            压缩到令牌预算(会话, 预算);
            return true;
        }
        return false;
    }
    if (!手动) {
        /* 没有配置上下文窗口时不做自动裁剪。 */
        return false;
    }
    size_t 估算 = 估算列表令牌(&会话->消息列表);
    if (估算 == 0) {
        return false;
    }
    size_t 预算 = 估算 * 5 / 100;
    if (预算 == 0) {
        预算 = 1;
    }
    压缩到令牌预算(会话, 预算);
    return true;
}

static bool 读取会话数据(const char *路径, ag_buf *数据)
{
    FILE *文件 = fopen(路径, "rb");
    if (!文件) {
        return false;
    }
    char *行 = NULL;
    size_t 行容量 = 0;
    size_t 总数 = 0;
    bool 成功 = true;
    for (;;) {
        ssize_t 长度 = getline(&行, &行容量, 文件);
        if (长度 < 0) {
            break;
        }
        if (总数 + (size_t)长度 > 会话读取上限) {
            写日志(AG_LOG_WARN,
                   "session file %s exceeds %u bytes; history truncated",
                   路径, 会话读取上限);
            break;
        }
        if (!缓冲追加(数据, 行, (size_t)长度)) {
            成功 = false;
            break;
        }
        总数 += (size_t)长度;
    }
    if (ferror(文件)) {
        成功 = false;
    }
    free(行);
    fclose(文件);
    if (!成功) {
        return false;
    }
    ag_trace_event 事件 = {
        .类型 = AG_TRACE_FILE_READ,
        .路径 = 路径,
        .字节数 = 总数,
        .成功 = true,
    };
    记录跟踪(&事件);
    return true;
}

static void JSONL会话同步(void *状态);

/* 进程在工具执行中途被杀时，JSONL 里会留下只有 tool_calls 的 assistant
 * 消息。加载时补齐缺失的 tool 结果，否则后续每轮请求都会被 provider 拒绝。 */
/* 只读预检：没有缺失结果时绝不能搬移消息，因为 消息列表压入() 会
 * reset 源消息。 */
static bool 存在缺失工具结果(ag_message_list *列表)
{
    if (!列表) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < 列表->长度; 索引++) {
        ag_message *消息 = &列表->项目[索引];
        if (消息->角色 != AG_ROLE_ASSISTANT ||
            消息->工具调用数量 == 0) {
            continue;
        }
        size_t 组尾 = 索引 + 1;
        while (组尾 < 列表->长度 &&
               列表->项目[组尾].角色 == AG_ROLE_TOOL) {
            组尾++;
        }
        for (size_t 调用 = 0; 调用 < 消息->工具调用数量; 调用++) {
            const char *标识 = 消息->工具调用[调用].标识;
            if (!标识) {
                标识 = "";
            }
            bool 已有 = false;
            for (size_t 位置 = 索引 + 1; 位置 < 组尾; 位置++) {
                const char *结果标识 =
                    列表->项目[位置].工具调用标识;
                if (结果标识 && strcmp(结果标识, 标识) == 0) {
                    已有 = true;
                    break;
                }
            }
            if (!已有) {
                return true;
            }
        }
    }
    return false;
}

static bool 修复工具配对(jsonl_session *会话)
{
    if (!会话 || 会话->消息列表.长度 == 0) {
        return false;
    }
    if (!存在缺失工具结果(&会话->消息列表)) {
        return false;
    }
    ag_message_list 旧 = 会话->消息列表;
    ag_message_list 新;
    初始化消息列表(&新);
    bool 修改 = false;
    size_t 索引 = 0;
    while (索引 < 旧.长度) {
        ag_message *消息 = &旧.项目[索引];
        size_t 调用数量 =
            消息->角色 == AG_ROLE_ASSISTANT ? 消息->工具调用数量 : 0;
        size_t 组尾 = 索引 + 1;
        while (组尾 < 旧.长度 && 旧.项目[组尾].角色 == AG_ROLE_TOOL) {
            组尾++;
        }
        bool *已有 = NULL;
        char **标识 = NULL;
        size_t 标识数量 = 0;
        if (调用数量 > 0) {
            已有 = 分配清零内存(调用数量, sizeof(bool));
            标识 = 分配清零内存(调用数量, sizeof(char *));
            if (!已有 || !标识) {
                free(已有);
                free(标识);
                已有 = NULL;
                标识 = NULL;
                调用数量 = 0;
            } else {
                标识数量 = 调用数量;
                for (size_t 调用 = 0; 调用 < 调用数量; 调用++) {
                    标识[调用] = 复制文本(
                        消息->工具调用[调用].标识
                            ? 消息->工具调用[调用].标识 : "");
                    if (!标识[调用]) {
                        调用数量 = 0;
                        break;
                    }
                }
            }
        }
        if (调用数量 > 0) {
            for (size_t 位置 = 索引 + 1; 位置 < 组尾; 位置++) {
                const char *结果标识 = 旧.项目[位置].工具调用标识;
                if (!结果标识) {
                    continue;
                }
                for (size_t 调用 = 0; 调用 < 调用数量; 调用++) {
                    if (标识[调用] && strcmp(结果标识, 标识[调用]) == 0) {
                        已有[调用] = true;
                    }
                }
            }
        }
        消息列表压入(&新, 消息);
        for (size_t 位置 = 索引 + 1; 位置 < 组尾; 位置++) {
            消息列表压入(&新, &旧.项目[位置]);
        }
        if (调用数量 > 0) {
            for (size_t 调用 = 0; 调用 < 调用数量; 调用++) {
                if (已有[调用]) {
                    continue;
                }
                ag_message *补齐 = 消息列表追加(
                    &新, AG_ROLE_TOOL,
                    "Tool execution was interrupted before a result was "
                    "recorded; treat this call as failed.");
                if (补齐) {
                    (void)消息设置工具调用ID(补齐, 标识[调用]);
                    修改 = true;
                }
            }
        }
        if (标识) {
            for (size_t 调用 = 0; 调用 < 标识数量; 调用++) {
                free(标识[调用]);
            }
        }
        free(标识);
        free(已有);
        索引 = 组尾;
    }
    if (!修改) {
        /* 补齐消息分配失败：旧列表已经被搬空，保留搬移后的完整列表，
         * 不能回退到已被 reset 的旧列表。 */
        释放消息列表(&旧);
        会话->消息列表 = 新;
        return false;
    }
    释放消息列表(&旧);
    会话->消息列表 = 新;
    return true;
}

typedef struct 流式记录 {
    char *标识;
    ag_buf 文本;
    ag_buf 推理;
} 流式记录;

/* 从 JSONL 里的 type=text/reasoning/start 记录重建未完成的 assistant。
 * 是否已经存在用消息 ID 判断；流式记录之后若已有同 ID 正式消息，则忽略。 */
static bool 加载流式记录(jsonl_session *会话, const ag_buf *数据)
{
    if (!会话 || !数据) {
        return false;
    }
    流式记录 *记录 = NULL;
    size_t 数量 = 0;
    size_t 容量 = 0;
    bool 存在记录 = false;
    size_t 位置 = 0;
    while (位置 < 数据->长度) {
        const char *行 = 数据->数据 + 位置;
        const char *换行 = memchr(行, '\n', 数据->长度 - 位置);
        size_t 行长 = 换行 ? (size_t)(换行 - 行)
                           : 数据->长度 - 位置;
        if (行长 > 0) {
            yyjson_doc *文档 = yyjson_read(行, 行长, 0);
            if (文档) {
                yyjson_val *根 = yyjson_doc_get_root(文档);
                yyjson_val *标识值 = yyjson_obj_get(根, "id");
                yyjson_val *角色值 = yyjson_obj_get(根, "role");
                yyjson_val *类型值 = yyjson_obj_get(根, "type");
                yyjson_val *文本值 = yyjson_obj_get(根, "text");
                if (!yyjson_is_str(角色值) && yyjson_is_str(标识值) &&
                    yyjson_is_str(类型值)) {
                    const char *标识 = yyjson_get_str(标识值);
                    const char *类型 = yyjson_get_str(类型值);
                    if (*标识 && (strcmp(类型, "start") == 0 ||
                                   strcmp(类型, "text") == 0 ||
                                   strcmp(类型, "reasoning") == 0)) {
                        流式记录 *项 = NULL;
                        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
                            if (strcmp(记录[索引].标识, 标识) == 0) {
                                项 = &记录[索引];
                                break;
                            }
                        }
                        if (!项) {
                            if (数量 == 容量) {
                                size_t 新容量 = 容量 ? 容量 * 2 : 8;
                                流式记录 *新记录 = realloc(
                                    记录, 新容量 * sizeof(*记录));
                                if (!新记录) {
                                    yyjson_doc_free(文档);
                                    break;
                                }
                                记录 = 新记录;
                                容量 = 新容量;
                            }
                            项 = &记录[数量++];
                            memset(项, 0, sizeof(*项));
                            项->标识 = 复制文本(标识);
                            初始化缓冲(&项->文本);
                            初始化缓冲(&项->推理);
                            存在记录 = true;
                        }
                        if (项 && yyjson_is_str(文本值) &&
                            (strcmp(类型, "text") == 0 ||
                             strcmp(类型, "reasoning") == 0)) {
                            ag_buf *目标 = strcmp(类型, "reasoning") == 0
                                               ? &项->推理 : &项->文本;
                            缓冲追加字符串(目标, yyjson_get_str(文本值));
                        }
                    }
                }
                yyjson_doc_free(文档);
            }
        }
        if (!换行) {
            break;
        }
        位置 += 行长 + 1;
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        流式记录 *项 = &记录[索引];
        bool 已有正式消息 = false;
        for (size_t 消息索引 = 0;
             消息索引 < 会话->消息列表.长度; 消息索引++) {
            ag_message *消息 = &会话->消息列表.项目[消息索引];
            if (消息->角色 != AG_ROLE_ASSISTANT) {
                continue;
            }
            if (消息->消息标识 && strcmp(消息->消息标识,
                                         项->标识) == 0) {
                已有正式消息 = true;
                break;
            }
        }
        if (!已有正式消息 && (项->文本.长度 || 项->推理.长度)) {
            ag_message *消息 = 消息列表追加(
                &会话->消息列表, AG_ROLE_ASSISTANT,
                项->文本.数据 ? 项->文本.数据 : "");
            if (消息) {
                if (项->推理.长度) {
                    消息设置推理(消息, 项->推理.数据);
                }
                消息设置标识(消息, 项->标识);
                char *错误文本 = 复制文本(
                    "上次响应被中断，已恢复模型已生成的部分内容");
                if (错误文本) {
                    free(消息->回合错误);
                    消息->回合错误 = 错误文本;
                }
                消息->可继续 = true;
                消息->可重试 = true;
                消息->有回合状态 = true;
            }
        }
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        free(记录[索引].标识);
        释放缓冲(&记录[索引].文本);
        释放缓冲(&记录[索引].推理);
    }
    free(记录);
    return 存在记录;
}

/* 旧版会话没有 turn_state。加载时按回合最后一条补一个迁移到新格式：
 * 旧数据没有“模型是否主动收尾”的信息，统一标成可继续，避免误判隐藏；
 * 迁移结果立即写回文件，之后统一按新格式读取。 */
static bool 补旧回合状态(ag_message *消息)
{
    if (!消息 || 消息->角色 == AG_ROLE_SYSTEM) {
        return false;
    }
    if (!消息->有回合状态) {
        消息->有回合状态 = true;
        消息->可继续 = true;
        消息->可重试 = false;
        free(消息->回合错误);
        消息->回合错误 = NULL;
        return true;
    }
    /* 旧规则只在 assistant 结尾时允许 can_continue=true；非 assistant
     * 结尾的 false 实际是停止/中断，迁移为 true。 */
    if (!消息->可继续 && 消息->角色 != AG_ROLE_ASSISTANT) {
        消息->可继续 = true;
        return true;
    }
    return false;
}

static bool 迁移旧回合状态(ag_message_list *列表)
{
    if (!列表) {
        return false;
    }
    bool 改动 = false;
    ag_message *上一非系统 = NULL;
    for (size_t 索引 = 0; 索引 < 列表->长度; 索引++) {
        ag_message *消息 = &列表->项目[索引];
        if (消息->角色 == AG_ROLE_SYSTEM) {
            continue;
        }
        if (消息->角色 == AG_ROLE_USER && 上一非系统) {
            改动 = 补旧回合状态(上一非系统) || 改动;
        }
        上一非系统 = 消息;
    }
    if (上一非系统) {
        改动 = 补旧回合状态(上一非系统) || 改动;
    }
    return 改动;
}

static void 加载JSONL(jsonl_session *会话)
{
    if (!会话 || !会话->路径 || !文件存在(会话->路径)) {
        return;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    if (!读取会话数据(会话->路径, &数据)) {
        释放缓冲(&数据);
        return;
    }
    size_t 位置 = 0;
    bool 丢弃旧哨兵 = false;
    while (位置 < 数据.长度) {
        const char *行 = 数据.数据 + 位置;
        const char *换行 = memchr(行, '\n', 数据.长度 - 位置);
        size_t 行长 = 换行 ? (size_t)(换行 - 行) : 数据.长度 - 位置;
        if (行长 > 0) {
            yyjson_doc *文档 = yyjson_read(行, 行长, 0);
            if (文档) {
                yyjson_val *根 = yyjson_doc_get_root(文档);
                yyjson_val *角色值 = yyjson_obj_get(根, "role");
                const char *角色 = yyjson_is_str(角色值)
                                       ? yyjson_get_str(角色值) : NULL;
                if (角色 && strcmp(角色, "diff") == 0) {
                    记录界面事件(会话, 行, 行长,
                                 会话->消息列表.长度);
                } else {
                    丢弃旧哨兵 =
                        追加消息到列表(&会话->消息列表, 根) || 丢弃旧哨兵;
                }
                yyjson_doc_free(文档);
            }
        }
        if (!换行) {
            break;
        }
        位置 += 行长 + 1;
    }
    bool 有流式记录 = 加载流式记录(会话, &数据);
    会话->已同步 = 会话->消息列表.长度;
    if (修复工具配对(会话)) {
        /* 修复出来的 tool 结果还没落盘，下一次同步重写整个文件。 */
        会话->已同步 = 0;
        会话->需要重写 = true;
    }
    if (有流式记录) {
        /* 重建出的 assistant 已经进入消息列表；下一次同步用原子重写
         * 丢掉 JSONL 里的流式记录。 */
        会话->已同步 = 0;
        会话->需要重写 = true;
    }
    释放缓冲(&数据);
    if (迁移旧回合状态(&会话->消息列表) || 丢弃旧哨兵) {
        会话->已同步 = 0;
        会话->需要重写 = true;
        JSONL会话同步(会话);
    }
    自动压缩会话(会话, false);
}

static void 添加用量JSON(yyjson_mut_doc *文档, yyjson_mut_val *根,
                        const ag_usage *用量)
{
    if (!文档 || !根 || !用量) {
        return;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_int(文档, 对象, "input", 用量->输入令牌);
    yyjson_mut_obj_add_int(文档, 对象, "output", 用量->输出令牌);
    yyjson_mut_obj_add_int(文档, 对象, "cache_read", 用量->缓存读取令牌);
    yyjson_mut_obj_add_int(文档, 对象, "cache_write", 用量->缓存写入令牌);
    yyjson_mut_obj_add_real(文档, 对象, "cache_rate", 用量->缓存命中率);
    yyjson_mut_obj_add_bool(文档, 对象, "cache_valid",
                             用量->缓存命中率有效);
    yyjson_mut_obj_add_int(文档, 对象, "prepare_ms", 用量->准备毫秒);
    yyjson_mut_obj_add_int(文档, 对象, "transmit_ms", 用量->传输毫秒);
    yyjson_mut_obj_add_int(文档, 对象, "first_token_ms", 用量->首令牌毫秒);
    yyjson_mut_obj_add_int(文档, 对象, "generation_ms", 用量->生成毫秒);
    yyjson_mut_obj_add_int(文档, 对象, "total_ms", 用量->总时长毫秒);
    yyjson_mut_obj_add_bool(文档, 对象, "input_exact", 用量->输入精确);
    yyjson_mut_obj_add_bool(文档, 对象, "output_exact", 用量->输出精确);
    yyjson_mut_obj_add_bool(文档, 对象, "estimated", 用量->分类估算);
    yyjson_mut_obj_add_bool(文档, 对象, "valid", 用量->有效);
    yyjson_mut_val *分类 = yyjson_mut_arr(文档);
    for (size_t 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
        yyjson_mut_arr_add_int(文档, 分类, 用量->分类令牌[索引]);
    }
    yyjson_mut_obj_add_val(文档, 对象, "categories", 分类);
    yyjson_mut_obj_add_val(文档, 根, "usage", 对象);
}

static bool 添加清洗字符串(yyjson_mut_doc *文档, yyjson_mut_val *对象,
                            const char *键, const char *值);

static void 添加回合状态JSON(yyjson_mut_doc *文档, yyjson_mut_val *根,
                            const ag_message *消息)
{
    if (!文档 || !根 || !消息) {
        return;
    }
    yyjson_mut_val *状态 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_bool(文档, 状态, "can_continue", 消息->可继续);
    yyjson_mut_obj_add_bool(文档, 状态, "retryable", 消息->可重试);
    添加清洗字符串(文档, 状态, "error",
                   消息->回合错误 ? 消息->回合错误 : "");
    yyjson_mut_obj_add_val(文档, 根, "turn_state", 状态);
}

/* 工具输出可能带任意字节（shell 日志、被截断的多字节字符）。JSONL 写入
 * 遇到非法 UTF-8 会直接失败，所以落盘前统一替换成 U+FFFD。 */
static bool 添加清洗字符串(yyjson_mut_doc *文档, yyjson_mut_val *对象,
                            const char *键, const char *值)
{
    if (!值) {
        值 = "";
    }
    char *清洗 = 清洗UTF8(值, strlen(值));
    if (!清洗) {
        return false;
    }
    bool 成功 = yyjson_mut_obj_add_strcpy(文档, 对象, 键, 清洗);
    free(清洗);
    return 成功;
}

static bool 写消息(FILE *文件, ag_message *消息)
{
    if (!文件 || !消息) {
        return false;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "role", 角色名称(消息->角色));
    if (消息->消息标识 && *消息->消息标识) {
        添加清洗字符串(文档, 根, "id", 消息->消息标识);
    }
    添加清洗字符串(文档, 根, "content",
                   消息->内容 ? 消息->内容 : "");
    if (消息->有用量) {
        添加用量JSON(文档, 根, &消息->用量);
    }
    if (消息->有回合状态) {
        添加回合状态JSON(文档, 根, 消息);
    }
    if (消息->推理 && *消息->推理) {
        添加清洗字符串(文档, 根, "reasoning", 消息->推理);
    }
    if (消息->推理签名 && *消息->推理签名) {
        添加清洗字符串(文档, 根, "reasoning_signature",
                       消息->推理签名);
    }
    if (消息->工具调用标识 && *消息->工具调用标识) {
        添加清洗字符串(文档, 根, "tool_call_id",
                       消息->工具调用标识);
    }
    if (消息->工具耗时毫秒 > 0) {
        yyjson_mut_obj_add_int(文档, 根, "tool_ms", 消息->工具耗时毫秒);
    }
    if (消息->工具错误) {
        yyjson_mut_obj_add_bool(文档, 根, "tool_error", true);
    }
    if (消息->工具调用数量 > 0) {
        yyjson_mut_val *调用数组 = yyjson_mut_arr(文档);
        for (size_t 调用 = 0; 调用 < 消息->工具调用数量; 调用++) {
            yyjson_mut_val *项 = yyjson_mut_obj(文档);
            添加清洗字符串(文档, 项, "id",
                            消息->工具调用[调用].标识
                                ? 消息->工具调用[调用].标识 : "");
            添加清洗字符串(文档, 项, "name",
                            消息->工具调用[调用].名称
                                ? 消息->工具调用[调用].名称 : "");
            添加清洗字符串(文档, 项, "arguments",
                            消息->工具调用[调用].参数
                                ? 消息->工具调用[调用].参数 : "{}");
            yyjson_mut_arr_add_val(调用数组, 项);
        }
        yyjson_mut_obj_add_val(文档, 根, "tool_calls", 调用数组);
    }
    if (消息->附件数量 > 0) {
        yyjson_mut_val *附件数组 = yyjson_mut_arr(文档);
        for (size_t 索引 = 0; 索引 < 消息->附件数量; 索引++) {
            yyjson_mut_val *项 = yyjson_mut_arr_add_obj(文档, 附件数组);
            添加清洗字符串(文档, 项, "path",
                            消息->附件[索引].路径
                                ? 消息->附件[索引].路径 : "");
            添加清洗字符串(文档, 项, "mime",
                            消息->附件[索引].MIME
                                ? 消息->附件[索引].MIME : "");
        }
        yyjson_mut_obj_add_val(文档, 根, "attachments", 附件数组);
    }
    size_t 长度 = 0;
    char *行 = yyjson_mut_write(文档, 0, &长度);
    bool 成功 = false;
    if (行) {
        成功 = fwrite(行, 1, 长度, 文件) == 长度 && fputc('\n', 文件) != EOF;
        free(行);
    }
    yyjson_mut_doc_free(文档);
    return 成功;
}

static void 同步父目录(const char *路径)
{
    if (!路径) {
        return;
    }
    char 目录[PATH_MAX];
    复制字符串(目录, 路径, sizeof(目录));
    char *斜杠 = strrchr(目录, '/');
    if (斜杠 == 目录) {
        斜杠[1] = '\0';
    } else if (斜杠) {
        *斜杠 = '\0';
    } else {
        复制字符串(目录, ".", sizeof(目录));
    }
    int 描述符 = open(目录, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (描述符 >= 0) {
        (void)fsync(描述符);
        close(描述符);
    }
}

static uint64_t 指纹追加(uint64_t 值, const char *文本)
{
    值 ^= 0xff;
    值 *= 1099511628211ull;
    for (const unsigned char *游标 = (const unsigned char *)文本;
         游标 && *游标; 游标++) {
        值 ^= *游标;
        值 *= 1099511628211ull;
    }
    值 ^= 0xfe;
    值 *= 1099511628211ull;
    return 值;
}

static uint64_t 消息指纹(const ag_message *消息)
{
    if (!消息) {
        return 0;
    }
    uint64_t 值 = 1469598103934665603ull;
    值 ^= (uint64_t)消息->角色;
    值 *= 1099511628211ull;
    值 = 指纹追加(值, 消息->内容 ? 消息->内容 : "");
    值 = 指纹追加(值, 消息->推理 ? 消息->推理 : "");
    值 = 指纹追加(值, 消息->工具调用标识 ? 消息->工具调用标识 : "");
    值 = 指纹追加(值, 消息->消息标识 ? 消息->消息标识 : "");
    /* 回合状态/用量也是持久化字段；不纳入指纹会导致 记录回合状态 后
     * 同步直接 return，turn_state 永远不落盘。 */
    值 = 指纹追加(值, 消息->回合错误 ? 消息->回合错误 : "");
    值 ^= (uint64_t)消息->可继续;
    值 *= 1099511628211ull;
    值 ^= (uint64_t)消息->可重试;
    值 *= 1099511628211ull;
    值 ^= (uint64_t)消息->有回合状态;
    值 *= 1099511628211ull;
    值 ^= (uint64_t)消息->有用量;
    值 *= 1099511628211ull;
    if (消息->有用量) {
        值 ^= (uint64_t)消息->用量.输入令牌;
        值 *= 1099511628211ull;
        值 ^= (uint64_t)消息->用量.输出令牌;
        值 *= 1099511628211ull;
    }
    for (size_t 索引 = 0; 索引 < 消息->工具调用数量; 索引++) {
        值 = 指纹追加(值, 消息->工具调用[索引].标识);
        值 = 指纹追加(值, 消息->工具调用[索引].名称);
        值 = 指纹追加(值, 消息->工具调用[索引].参数);
    }
    return 值;
}

static void 更新末条指纹(jsonl_session *会话)
{
    if (!会话) {
        return;
    }
    if (会话->消息列表.长度 == 0) {
        会话->末条指纹 = 0;
        会话->末条指纹有效 = false;
        return;
    }
    会话->末条指纹 =
        消息指纹(&会话->消息列表.项目[会话->消息列表.长度 - 1]);
    会话->末条指纹有效 = true;
}

static bool 写界面事件(FILE *文件, const char *JSON)
{
    return 文件 && JSON && fputs(JSON, 文件) != EOF &&
           fputc('\n', 文件) != EOF;
}

static bool 重写日志(jsonl_session *会话)
{
    if (!会话 || !会话->路径) {
        return false;
    }
    char 临时[PATH_MAX];
    int 长度 = snprintf(临时, sizeof(临时), "%s.tmp", 会话->路径);
    if (长度 < 0 || (size_t)长度 >= sizeof(临时)) {
        会话->需要重写 = true;
        return false;
    }
    FILE *文件 = fopen(临时, "wb");
    if (!文件) {
        会话->需要重写 = true;
        return false;
    }
    size_t 写入数量 = 0;
    bool 成功 = true;
    jsonl_ui_event *界面事件 = 会话->界面事件头;
    for (size_t 索引 = 0; 索引 < 会话->消息列表.长度; 索引++) {
        while (界面事件 && 界面事件->after <= 索引) {
            if (!写界面事件(文件, 界面事件->JSON)) {
                成功 = false;
                break;
            }
            界面事件 = 界面事件->下一个;
        }
        if (!成功 || !写消息(文件, &会话->消息列表.项目[索引])) {
            成功 = false;
            break;
        }
        写入数量++;
    }
    while (成功 && 界面事件) {
        if (!写界面事件(文件, 界面事件->JSON)) {
            成功 = false;
            break;
        }
        界面事件 = 界面事件->下一个;
    }
    if (成功 && fflush(文件) != 0) {
        成功 = false;
    }
    if (成功 && fsync(fileno(文件)) != 0) {
        成功 = false;
    }
    if (fclose(文件) != 0) {
        成功 = false;
    }
    if (!成功 || 写入数量 != 会话->消息列表.长度) {
        (void)unlink(临时);
        会话->需要重写 = true;
        return false;
    }
    if (rename(临时, 会话->路径) != 0) {
        (void)unlink(临时);
        会话->需要重写 = true;
        return false;
    }
    同步父目录(会话->路径);
    会话->已同步 = 写入数量;
    会话->需要重写 = false;
    更新末条指纹(会话);
    return true;
}

static int JSONL会话压缩(void *状态, ag_error *错误)
{
    jsonl_session *会话 = (jsonl_session *)状态;
    if (!会话) {
        设置错误(错误, AG_ERR_INVALID, "invalid session");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&会话->锁);
    自动压缩会话(会话, true);
    会话->需要重写 = true;
    bool 成功 = 重写日志(会话);
    pthread_mutex_unlock(&会话->锁);
    if (!成功) {
        设置错误(错误, AG_ERR_IO, "cannot rewrite session log");
        return AG_ERR_IO;
    }
    return AG_OK;
}

static void JSONL会话同步(void *状态);

static int JSONL会话分叉(void *状态, const char *名称, char *输出,
                          size_t 容量, ag_error *错误)
{
    jsonl_session *会话 = (jsonl_session *)状态;
    if (!会话 || !会话->分叉目录) {
        设置错误(错误, AG_ERR_INVALID, "invalid session");
        return AG_ERR_INVALID;
    }
    char 安全名称[128];
    size_t 写入 = 0;
    const char *来源 = 名称 && *名称 ? 名称 : "fork";
    for (size_t 索引 = 0; 来源[索引] && 写入 + 1 < sizeof(安全名称);
         索引++) {
        char 字符 = 来源[索引];
        if ((字符 >= 'a' && 字符 <= 'z') ||
            (字符 >= 'A' && 字符 <= 'Z') ||
            (字符 >= '0' && 字符 <= '9') ||
            字符 == '-' || 字符 == '_') {
            安全名称[写入++] = 字符;
        }
    }
    if (写入 == 0) {
        复制字符串(安全名称, "fork", sizeof(安全名称));
    } else {
        安全名称[写入] = '\0';
    }
    if (!创建目录(会话->分叉目录, 错误)) {
        return AG_ERR_IO;
    }
    char 文件名[256];
    snprintf(文件名, sizeof(文件名), "%s.jsonl", 安全名称);
    char 路径[PATH_MAX];
    if (!拼接路径(路径, sizeof(路径), 会话->分叉目录, 文件名)) {
        设置错误(错误, AG_ERR_IO, "fork path too long");
        return AG_ERR_IO;
    }
    if (文件存在(路径)) {
        设置错误(错误, AG_ERR_INVALID, "fork already exists: %s", 文件名);
        return AG_ERR_INVALID;
    }
    JSONL会话同步(会话);
    ag_buf 数据;
    初始化缓冲(&数据);
    if (文件存在(会话->路径)) {
        if (!文件读取(会话->路径, &数据, 64u * 1024u * 1024u, 错误)) {
            释放缓冲(&数据);
            return AG_ERR_IO;
        }
        if (!原子写文件(路径, 数据.数据, 数据.长度, 错误)) {
            释放缓冲(&数据);
            return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
        }
    } else if (!原子写文件(路径, "", 0, 错误)) {
        释放缓冲(&数据);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    释放缓冲(&数据);
    char 归档源[PATH_MAX];
    char 归档目标[PATH_MAX];
    if (归档路径(会话, 归档源, sizeof(归档源)) &&
        snprintf(归档目标, sizeof(归档目标), "%s.archive.jsonl", 路径) <
            (int)sizeof(归档目标) &&
        文件存在(归档源)) {
        ag_buf 归档数据;
        初始化缓冲(&归档数据);
        ag_error 归档错误;
        清空错误(&归档错误);
        if (文件读取(归档源, &归档数据, 64u * 1024u * 1024u,
                     &归档错误)) {
            原子写文件(归档目标, 归档数据.数据, 归档数据.长度,
                       &归档错误);
        }
        释放缓冲(&归档数据);
    }
    if (输出 && 容量) {
        复制字符串(输出, 路径, 容量);
    }
    return AG_OK;
}

static void JSONL会话同步锁定(jsonl_session *会话)
{
    if (!会话 || !会话->路径 || atomic_load(&会话->已删除)) {
        return;
    }
    if (会话->需要重写) {
        重写日志(会话);
        return;
    }
    if (会话->已同步 > 会话->消息列表.长度) {
        会话->已同步 = 0;
    }
    if (会话->已同步 == 会话->消息列表.长度) {
        /* 续写会把新内容合并进已落盘的最后一条 assistant；长度不变，
         * 必须用内容指纹发现这次修改并整文件重写。 */
        if (会话->消息列表.长度 > 0 && 会话->末条指纹有效) {
            uint64_t 新指纹 = 消息指纹(
                &会话->消息列表.项目[会话->消息列表.长度 - 1]);
            if (新指纹 != 会话->末条指纹) {
                会话->需要重写 = true;
                重写日志(会话);
            }
        }
        return;
    }
    FILE *文件 = fopen(会话->路径, "ab");
    if (!文件) {
        会话->需要重写 = true;
        return;
    }
    off_t 起始 = lseek(fileno(文件), 0, SEEK_END);
    if (起始 < 0) {
        fclose(文件);
        会话->需要重写 = true;
        return;
    }
    /* 上次进程在 fwrite 和 fputc('\n') 之间被杀时，文件末尾没有换行；
     * 直接追加会和残行拼成一条非法 JSON。 */
    bool 需要补换行 = false;
    int 检查 = open(会话->路径, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (检查 >= 0) {
        off_t 大小 = lseek(检查, 0, SEEK_END);
        char 末尾 = '\n';
        if (大小 > 0 && pread(检查, &末尾, 1, 大小 - 1) == 1 &&
            末尾 != '\n') {
            需要补换行 = true;
        }
        close(检查);
    }
    bool 成功 = true;
    if (需要补换行 && fputc('\n', 文件) == EOF) {
        成功 = false;
    }
    size_t 写入数量 = 会话->已同步;
    if (成功) {
        for (size_t 索引 = 会话->已同步;
             索引 < 会话->消息列表.长度; 索引++) {
            if (!写消息(文件, &会话->消息列表.项目[索引])) {
                成功 = false;
                break;
            }
            写入数量++;
        }
    }
    if (成功 && fflush(文件) != 0) {
        成功 = false;
    }
    if (成功 && fsync(fileno(文件)) != 0) {
        成功 = false;
    }
    if (!成功) {
        (void)ftruncate(fileno(文件), 起始);
    }
    if (fclose(文件) != 0) {
        成功 = false;
    }
    if (!成功) {
        会话->需要重写 = true;
        return;
    }
    会话->已同步 = 写入数量;
    更新末条指纹(会话);
    if (自动压缩会话(会话, false)) {
        重写日志(会话);
    }
}

static void JSONL会话同步(void *状态)
{
    jsonl_session *会话 = (jsonl_session *)状态;
    if (!会话) {
        return;
    }
    pthread_mutex_lock(&会话->锁);
    JSONL会话同步锁定(会话);
    pthread_mutex_unlock(&会话->锁);
}

static int JSONL会话追加界面事件(void *状态, const char *JSON,
                                ag_error *错误)
{
    jsonl_session *会话 = (jsonl_session *)状态;
    if (!会话 || !会话->路径 || !JSON || !*JSON) {
        设置错误(错误, AG_ERR_INVALID, "invalid UI event");
        return AG_ERR_INVALID;
    }
    yyjson_doc *文档 = yyjson_read(JSON, strlen(JSON), 0);
    if (!文档 || !yyjson_is_obj(yyjson_doc_get_root(文档))) {
        if (文档) {
            yyjson_doc_free(文档);
        }
        设置错误(错误, AG_ERR_INVALID, "UI event is not a JSON object");
        return AG_ERR_INVALID;
    }
    yyjson_val *角色值 = yyjson_obj_get(yyjson_doc_get_root(文档), "role");
    bool 是diff = yyjson_is_str(角色值) &&
                  strcmp(yyjson_get_str(角色值), "diff") == 0;
    yyjson_doc_free(文档);
    if (!是diff) {
        设置错误(错误, AG_ERR_INVALID, "UI event role must be diff");
        return AG_ERR_INVALID;
    }

    pthread_mutex_lock(&会话->锁);
    if (atomic_load(&会话->已删除)) {
        pthread_mutex_unlock(&会话->锁);
        设置错误(错误, AG_ERR_BUSY, "session is deleted");
        return AG_ERR_BUSY;
    }
    /* 先把未落盘的消息追加到日志，保证 diff 记录在消息之后。 */
    JSONL会话同步锁定(会话);
    FILE *文件 = fopen(会话->路径, "ab");
    if (!文件) {
        pthread_mutex_unlock(&会话->锁);
        设置错误(错误, AG_ERR_IO, "cannot open session log: %s",
                 strerror(errno));
        return AG_ERR_IO;
    }
    bool 成功 = fputs(JSON, 文件) != EOF && fputc('\n', 文件) != EOF;
    if (成功 && fflush(文件) != 0) {
        成功 = false;
    }
    if (成功 && fsync(fileno(文件)) != 0) {
        成功 = false;
    }
    if (fclose(文件) != 0) {
        成功 = false;
    }
    if (成功) {
        记录界面事件(会话, JSON, strlen(JSON), 会话->消息列表.长度);
    }
    pthread_mutex_unlock(&会话->锁);
    if (!成功) {
        设置错误(错误, AG_ERR_IO, "cannot append UI event");
        return AG_ERR_IO;
    }
    return AG_OK;
}

static ag_message_list *JSONL会话消息(void *状态)
{
    jsonl_session *会话 = (jsonl_session *)状态;
    return 会话 ? &会话->消息列表 : NULL;
}

static void JSONL会话标记重写(void *状态)
{
    jsonl_session *会话 = (jsonl_session *)状态;
    if (!会话 || atomic_load(&会话->已删除)) {
        return;
    }
    pthread_mutex_lock(&会话->锁);
    会话->需要重写 = true;
    pthread_mutex_unlock(&会话->锁);
}

static void JSONL会话重置(void *状态)
{
    jsonl_session *会话 = (jsonl_session *)状态;
    if (!会话 || atomic_load(&会话->已删除)) {
        return;
    }
    pthread_mutex_lock(&会话->锁);
    重置消息列表(&会话->消息列表);
    会话->已同步 = 0;
    会话->需要重写 = false;
    会话->末条指纹 = 0;
    会话->末条指纹有效 = false;
    if (会话->路径) {
        ag_error 写错误;
        清空错误(&写错误);
        (void)原子写文件(会话->路径, "", 0, &写错误);
    }
    char 归档[PATH_MAX];
    if (归档路径(会话, 归档, sizeof(归档))) {
        unlink(归档);
    }
    pthread_mutex_unlock(&会话->锁);
}

static void JSONL会话销毁(void *状态)
{
    释放JSONL会话((jsonl_session *)状态);
}

static ag_context JSONL插件上下文 = 0;

static void 清除JSONL插件上下文(void *用户)
{
    if (JSONL插件上下文 == (ag_context)(uintptr_t)用户) {
        JSONL插件上下文 = 0;
    }
}

static void JSONL会话设置配置(void *状态, const ag_config *配置)
{
    jsonl_session *会话 = (jsonl_session *)状态;
    if (会话) {
        pthread_mutex_lock(&会话->锁);
        会话->配置 = 配置;
        pthread_mutex_unlock(&会话->锁);
    }
}

static ag_session *JSONL会话工厂(const ag_config *配置, ag_error *错误)
{
    jsonl_session *状态 = 分配清零内存(1, sizeof(*状态));
    ag_session *会话 = 分配清零内存(1, sizeof(*会话));
    if (!状态 || !会话) {
        free(状态);
        free(会话);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    初始化消息列表(&状态->消息列表);
    if (pthread_mutex_init(&状态->锁, NULL) != 0) {
        free(状态);
        free(会话);
        设置错误(错误, AG_ERR_NOMEM, "cannot initialize session lock");
        return NULL;
    }
    状态->配置 = 配置;

    char 目录[PATH_MAX];
    char 分叉目录[PATH_MAX];
    char 路径[PATH_MAX];
    const char *根 = 运行时工作区或插件(JSONL插件上下文);
    if (!拼接路径(目录, sizeof(目录), 根, ".agent") ||
        !创建目录(目录, 错误) ||
        !拼接路径(分叉目录, sizeof(分叉目录), 目录, "forks")) {
        释放JSONL会话(状态);
        free(会话);
        return NULL;
    }
    const char *运行时会话 = 运行时会话路径();
    if (运行时会话 && *运行时会话) {
        复制字符串(路径, 运行时会话, sizeof(路径));
        char 父目录[PATH_MAX];
        if (!路径目录(父目录, sizeof(父目录), 路径) ||
            !创建目录(父目录, 错误)) {
            释放JSONL会话(状态);
            free(会话);
            return NULL;
        }
    } else if (!拼接路径(路径, sizeof(路径), 目录, "session.jsonl")) {
        释放JSONL会话(状态);
        free(会话);
        return NULL;
    }
    状态->目录 = 复制文本(目录);
    状态->分叉目录 = 复制文本(分叉目录);
    状态->路径 = 复制文本(路径);
    if (!状态->目录 || !状态->分叉目录 || !状态->路径) {
        释放JSONL会话(状态);
        free(会话);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    注册会话(状态);
    加载JSONL(状态);

    static const ag_session_ops 操作 = {
        .消息列表 = JSONL会话消息,
        .重置 = JSONL会话重置,
        .同步 = JSONL会话同步,
        .标记重写 = JSONL会话标记重写,
        .压缩 = JSONL会话压缩,
        .分叉 = JSONL会话分叉,
        .销毁 = JSONL会话销毁,
        .设置配置 = JSONL会话设置配置,
        .追加界面事件 = JSONL会话追加界面事件,
    };
    会话->操作 = &操作;
    会话->状态 = 状态;
    return 会话;
}

typedef struct jsonl_manager {
    ag_context 上下文;
    char 工作区[PATH_MAX];
    pthread_mutex_t 锁;
    bool 锁已就绪;
} jsonl_manager;

static bool 管理器工作区(jsonl_manager *状态, char *输出, size_t 容量)
{
    const char *候选 = 状态 && 状态->上下文
                           ? 运行时工作区或插件(状态->上下文)
                           : (状态 && 状态->工作区[0] ? 状态->工作区
                                                      : ".");
    return 复制字符串(输出, 候选, 容量) < 容量;
}

static bool 管理器会话目录(jsonl_manager *状态, char *输出, size_t 容量)
{
    char 工作区[PATH_MAX];
    return 管理器工作区(状态, 工作区, sizeof(工作区)) &&
           snprintf(输出, 容量, "%s/.agent/sessions", 工作区) <
               (int)容量;
}

static bool 管理器活动路径(jsonl_manager *状态, char *输出, size_t 容量)
{
    char 工作区[PATH_MAX];
    return 管理器工作区(状态, 工作区, sizeof(工作区)) &&
           snprintf(输出, 容量, "%s/.agent/session.jsonl", 工作区) <
               (int)容量;
}

static bool 管理器合法标识(const char *标识)
{
    if (!标识 || !*标识) {
        return false;
    }
    size_t 长度 = strlen(标识);
    if (长度 < 7 || 长度 >= AG_SESSION_ID_MAX ||
        strcmp(标识 + 长度 - 6, ".jsonl") != 0) {
        return false;
    }
    static const char 归档后缀[] = ".archive.jsonl";
    if (长度 >= sizeof(归档后缀) - 1 &&
        strcmp(标识 + 长度 - (sizeof(归档后缀) - 1), 归档后缀) == 0) {
        return false;
    }
    for (const char *指针 = 标识; *指针; 指针++) {
        if (!((*指针 >= 'a' && *指针 <= 'z') ||
              (*指针 >= 'A' && *指针 <= 'Z') ||
              (*指针 >= '0' && *指针 <= '9') ||
              *指针 == '.' || *指针 == '-' || *指针 == '_')) {
            return false;
        }
    }
    return true;
}

static bool 管理器文件路径(jsonl_manager *状态, const char *标识,
                            char *输出, size_t 容量)
{
    char 目录[PATH_MAX];
    return 管理器合法标识(标识) &&
           管理器会话目录(状态, 目录, sizeof(目录)) &&
           snprintf(输出, 容量, "%s/%s", 目录, 标识) < (int)容量;
}

static bool 管理器元数据路径(jsonl_manager *状态, const char *标识,
                              char *输出, size_t 容量)
{
    char 目录[PATH_MAX];
    return 管理器合法标识(标识) &&
           管理器会话目录(状态, 目录, sizeof(目录)) &&
           snprintf(输出, 容量, "%s/%s.meta.json", 目录, 标识) <
               (int)容量;
}

static bool 管理器读取当前(jsonl_manager *状态, char *输出, size_t 容量)
{
    char 目录[PATH_MAX];
    if (!管理器会话目录(状态, 目录, sizeof(目录))) {
        return false;
    }
    char 路径[PATH_MAX];
    if (snprintf(路径, sizeof(路径), "%s/.current", 目录) >=
        (int)sizeof(路径)) {
        return false;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 错误;
    清空错误(&错误);
    if (!文件读取(路径, &数据, 1024, &错误)) {
        释放缓冲(&数据);
        return false;
    }
    while (数据.长度 > 0 &&
           (数据.数据[数据.长度 - 1] == '\n' ||
            数据.数据[数据.长度 - 1] == '\r' ||
            数据.数据[数据.长度 - 1] == ' ' ||
            数据.数据[数据.长度 - 1] == '\t')) {
        数据.数据[--数据.长度] = '\0';
    }
    bool 有效 = 管理器合法标识(数据.数据) &&
                数据.长度 < 容量;
    if (有效) {
        复制字符串(输出, 数据.数据, 容量);
    }
    释放缓冲(&数据);
    return 有效;
}

static bool 管理器写当前(jsonl_manager *状态, const char *标识,
                          ag_error *错误)
{
    char 目录[PATH_MAX];
    if (!管理器合法标识(标识) ||
        !管理器会话目录(状态, 目录, sizeof(目录)) ||
        !创建目录(目录, 错误)) {
        return false;
    }
    char 路径[PATH_MAX];
    if (snprintf(路径, sizeof(路径), "%s/.current", 目录) >=
        (int)sizeof(路径)) {
        设置错误(错误, AG_ERR_INVALID, "session index path too long");
        return false;
    }
    return 原子写文件(路径, 标识, strlen(标识), 错误);
}

static bool 管理器生成标识(jsonl_manager *状态, const char *排除,
                            char *输出, size_t 容量)
{
    char 目录[PATH_MAX];
    if (!管理器会话目录(状态, 目录, sizeof(目录))) {
        return false;
    }
    time_t 现在 = time(NULL);
    struct tm 本地;
    localtime_r(&现在, &本地);
    char 时间戳[64];
    strftime(时间戳, sizeof(时间戳), "session-%Y%m%d-%H%M%S", &本地);
    for (size_t 序号 = 0; 序号 < 1000; 序号++) {
        char 候选[AG_SESSION_ID_MAX];
        if (snprintf(候选, sizeof(候选), "%s-%03zu.jsonl", 时间戳,
                     序号) >= (int)sizeof(候选) ||
            strlen(候选) >= 容量) {
            return false;
        }
        if (排除 && strcmp(候选, 排除) == 0) {
            continue;
        }
        char 路径[PATH_MAX];
        if (snprintf(路径, sizeof(路径), "%s/%s", 目录, 候选) >=
            (int)sizeof(路径)) {
            return false;
        }
        if (access(路径, F_OK) != 0) {
            复制字符串(输出, 候选, 容量);
            return true;
        }
    }
    return false;
}

static bool 管理器保存活动(jsonl_manager *状态, const char *标识,
                            ag_error *错误)
{
    char 活动[PATH_MAX];
    char 目标[PATH_MAX];
    if (!管理器活动路径(状态, 活动, sizeof(活动)) ||
        !管理器文件路径(状态, 标识, 目标, sizeof(目标))) {
        设置错误(错误, AG_ERR_INVALID, "invalid session path");
        return false;
    }
    if (文件大小(活动) <= 0) {
        return true;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    bool 成功 = 文件读取(活动, &数据, 64u * 1024u * 1024u, 错误) &&
                原子写文件(目标, 数据.数据, 数据.长度, 错误);
    释放缓冲(&数据);
    return 成功;
}

static bool 管理器恢复活动(jsonl_manager *状态, const char *标识,
                            ag_error *错误)
{
    char 活动[PATH_MAX];
    char 源[PATH_MAX];
    if (!管理器活动路径(状态, 活动, sizeof(活动)) ||
        !管理器文件路径(状态, 标识, 源, sizeof(源))) {
        设置错误(错误, AG_ERR_INVALID, "invalid session path");
        return false;
    }
    if (文件大小(活动) > 0 || 文件大小(源) <= 0) {
        return true;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    bool 成功 = 文件读取(源, &数据, 64u * 1024u * 1024u, 错误) &&
                原子写文件(活动, 数据.数据, 数据.长度, 错误);
    释放缓冲(&数据);
    return 成功;
}

static bool 管理器活动较新(const char *活动, const char *目标)
{
    struct stat 活动信息;
    struct stat 目标信息;
    if (文件大小(活动) <= 0) {
        return false;
    }
    if (stat(目标, &目标信息) != 0 ||
        !S_ISREG(目标信息.st_mode) || 目标信息.st_size == 0) {
        return true;
    }
    if (stat(活动, &活动信息) != 0) {
        return false;
    }
    if (活动信息.st_mtim.tv_sec != 目标信息.st_mtim.tv_sec) {
        return 活动信息.st_mtim.tv_sec > 目标信息.st_mtim.tv_sec;
    }
    return 活动信息.st_mtim.tv_nsec > 目标信息.st_mtim.tv_nsec;
}

/* 旧版桌面/测试直接写活动文件；Android 并发运行时直接写会话文件。
 * 只在活动文件确实更新时回填目标，避免覆盖后台会话正在写的内容。 */
static bool 管理器同步活动到目标(jsonl_manager *状态, const char *标识,
                                  ag_error *错误)
{
    char 活动[PATH_MAX];
    char 目标[PATH_MAX];
    if (!管理器活动路径(状态, 活动, sizeof(活动)) ||
        !管理器文件路径(状态, 标识, 目标, sizeof(目标))) {
        设置错误(错误, AG_ERR_INVALID, "invalid session path");
        return false;
    }
    if (!管理器活动较新(活动, 目标)) {
        return true;
    }
    /* 目标是空会话时，只有活动文件比它更晚才可能是旧版运行时刚写入
     * 的内容；否则活动文件属于之前的会话，不能用来填充空会话。 */
    if (文件大小(目标) == 0) {
        struct stat 目标信息;
        struct stat 活动信息;
        if (stat(目标, &目标信息) != 0 ||
            stat(活动, &活动信息) != 0 ||
            活动信息.st_size <= 0 ||
            活动信息.st_mtim.tv_sec < 目标信息.st_mtim.tv_sec ||
            (活动信息.st_mtim.tv_sec == 目标信息.st_mtim.tv_sec &&
             活动信息.st_mtim.tv_nsec <= 目标信息.st_mtim.tv_nsec)) {
            return true;
        }
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    bool 成功 = 文件读取(活动, &数据, 64u * 1024u * 1024u, 错误) &&
                原子写文件(目标, 数据.数据, 数据.长度, 错误);
    释放缓冲(&数据);
    return 成功;
}

static bool 管理器当前读取路径(jsonl_manager *状态, const char *标识,
                                char *输出, size_t 容量)
{
    char 目标[PATH_MAX];
    char 活动[PATH_MAX];
    if (!管理器文件路径(状态, 标识, 目标, sizeof(目标)) ||
        !管理器活动路径(状态, 活动, sizeof(活动))) {
        return false;
    }
    const char *选择 = 活动;
    struct stat 目标信息;
    struct stat 活动信息;
    if (stat(目标, &目标信息) == 0 && S_ISREG(目标信息.st_mode)) {
        bool 有活动 =
            stat(活动, &活动信息) == 0 && 活动信息.st_size > 0;
        bool 活动更新 =
            有活动 &&
            (活动信息.st_mtim.tv_sec > 目标信息.st_mtim.tv_sec ||
             (活动信息.st_mtim.tv_sec == 目标信息.st_mtim.tv_sec &&
              活动信息.st_mtim.tv_nsec > 目标信息.st_mtim.tv_nsec));
        /* 空会话默认以会话文件为准；只有活动文件确实更晚时才当作旧版
         * 运行时的写入，避免把上一个会话的内容带进新会话。 */
        if (!活动更新) {
            选择 = 目标;
        }
    }
    return 复制字符串(输出, 选择, 容量) < 容量;
}

static bool 管理器确保当前(jsonl_manager *状态, char *输出, size_t 容量)
{
    char 目录[PATH_MAX];
    if (!管理器会话目录(状态, 目录, sizeof(目录))) {
        return false;
    }
    ag_error 错误;
    清空错误(&错误);
    if (!创建目录(目录, &错误)) {
        return false;
    }
    char 标识[AG_SESSION_ID_MAX];
    if (管理器读取当前(状态, 标识, sizeof(标识))) {
        if (!管理器恢复活动(状态, 标识, &错误)) {
            return false;
        }
        char 目标[PATH_MAX];
        if (!管理器文件路径(状态, 标识, 目标, sizeof(目标))) {
            return false;
        }
        /* 只保证会话文件存在；绝不能把活动文件里的旧会话内容复制进
         * 当前空会话，否则重启后新会话会显示上一段对话。 */
        if (文件大小(目标) < 0 && !原子写文件(目标, "", 0, &错误)) {
            return false;
        }
        复制字符串(输出, 标识, 容量);
        return true;
    }
    if (!管理器生成标识(状态, NULL, 标识, sizeof(标识))) {
        return false;
    }
    char 活动[PATH_MAX];
    if (管理器活动路径(状态, 活动, sizeof(活动)) &&
        文件大小(活动) > 0 &&
        !管理器保存活动(状态, 标识, &错误)) {
        return false;
    }
    if (!管理器写当前(状态, 标识, &错误)) {
        return false;
    }
    复制字符串(输出, 标识, 容量);
    return true;
}

static char *管理器读取标题覆盖(jsonl_manager *状态, const char *标识)
{
    char 路径[PATH_MAX];
    if (!管理器元数据路径(状态, 标识, 路径, sizeof(路径))) {
        return NULL;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 错误;
    清空错误(&错误);
    if (!文件读取(路径, &数据, 64u * 1024u, &错误)) {
        释放缓冲(&数据);
        return NULL;
    }
    yyjson_doc *文档 = yyjson_read(数据.数据 ? 数据.数据 : "",
                                   数据.长度, 0);
    char *标题 = NULL;
    if (文档) {
        yyjson_val *根 = yyjson_doc_get_root(文档);
        yyjson_val *值 = yyjson_obj_get(根, "title");
        if (yyjson_is_str(值) && *yyjson_get_str(值)) {
            标题 = 复制文本(yyjson_get_str(值));
        }
        yyjson_doc_free(文档);
    }
    释放缓冲(&数据);
    return 标题;
}

static bool 管理器写标题覆盖(jsonl_manager *状态, const char *标识,
                              const char *标题, ag_error *错误)
{
    char 路径[PATH_MAX];
    if (!管理器元数据路径(状态, 标识, 路径, sizeof(路径))) {
        设置错误(错误, AG_ERR_INVALID, "invalid session id");
        return false;
    }
    if (!标题 || !*标题) {
        if (unlink(路径) != 0 && errno != ENOENT) {
            设置错误(错误, AG_ERR_IO, "unlink %s: %s", 路径,
                     strerror(errno));
            return false;
        }
        return true;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_str(文档, 根, "title", 标题);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    bool 成功 = 原子写文件(路径, JSON, 长度, 错误);
    free(JSON);
    return 成功;
}

static char *管理器提取标题(const char *内容)
{
    if (!内容) {
        return NULL;
    }
    const char *位置 = 内容;
    while (*位置) {
        const char *换行 = strchr(位置, '\n');
        size_t 长度 = 换行 ? (size_t)(换行 - 位置) : strlen(位置);
        if (长度 > 0) {
            yyjson_doc *文档 = yyjson_read(位置, 长度, 0);
            if (文档) {
                yyjson_val *根 = yyjson_doc_get_root(文档);
                yyjson_val *角色 = yyjson_obj_get(根, "role");
                yyjson_val *正文 = yyjson_obj_get(根, "content");
                if (yyjson_is_str(角色) && yyjson_is_str(正文) &&
                    strcmp(yyjson_get_str(角色), "user") == 0 &&
                    *yyjson_get_str(正文)) {
                    char *标题 = 复制文本(yyjson_get_str(正文));
                    yyjson_doc_free(文档);
                    return 标题;
                }
                yyjson_doc_free(文档);
            }
        }
        if (!换行) {
            break;
        }
        位置 = 换行 + 1;
    }
    return NULL;
}

static uint64_t 管理器内容哈希(const char *数据, size_t 长度)
{
    uint64_t 哈希 = 1469598103934665603ULL;
    for (size_t 索引 = 0; 索引 < 长度; 索引++) {
        哈希 ^= (unsigned char)数据[索引];
        哈希 *= 1099511628211ULL;
    }
    return 哈希;
}

static void 管理器填充信息(jsonl_manager *状态, ag_session_info *信息,
                            const char *标识, const char *路径, bool 当前)
{
    if (!信息) {
        return;
    }
    memset(信息, 0, sizeof(*信息));
    复制字符串(信息->标识, 标识, sizeof(信息->标识));
    信息->当前 = 当前;
    char *标题 = 管理器读取标题覆盖(状态, 标识);
    struct stat 文件信息;
    if (stat(路径, &文件信息) == 0 && S_ISREG(文件信息.st_mode)) {
        信息->字节数 = (uint64_t)文件信息.st_size;
        struct tm 本地;
        localtime_r(&文件信息.st_mtime, &本地);
        strftime(信息->创建时间, sizeof(信息->创建时间),
                 "%Y-%m-%dT%H:%M:%S%z", &本地);
        char *缓存标题 = NULL;
        if (会话缓存查询(路径, &文件信息, 信息->指纹,
                        sizeof(信息->指纹), &缓存标题)) {
            if (!标题) {
                标题 = 缓存标题;
                缓存标题 = NULL;
            }
            free(缓存标题);
        } else if ((uint64_t)文件信息.st_size <= 8 * 1024 * 1024) {
            ag_buf 数据;
            初始化缓冲(&数据);
            ag_error 错误;
            清空错误(&错误);
            if (文件读取(路径, &数据, 8u * 1024u * 1024u, &错误)) {
                snprintf(信息->指纹, sizeof(信息->指纹), "%016llx",
                         (unsigned long long)管理器内容哈希(
                             数据.数据, 数据.长度));
                char *文件标题 = 管理器提取标题(数据.数据);
                会话缓存写入(路径, &文件信息, 信息->指纹, 文件标题);
                if (!标题) {
                    标题 = 文件标题;
                    文件标题 = NULL;
                }
                free(文件标题);
            }
            释放缓冲(&数据);
        }
    }
    if (标题) {
        /* 标题来自 JSONL 首条用户消息，可能远超标题缓冲区。直接按字节
         * 截断会把多字节 UTF-8 字符切成半个，后续序列化整个会话列表时
         * yyjson_mut_write 会失败，UI 只看到空列表。先清洗非法字节，再
         * 按合法 UTF-8 前缀截断。 */
        char *清洗 = 清洗UTF8(标题, strlen(标题));
        if (清洗) {
            size_t 上限 = sizeof(信息->标题) - 1;
            size_t 长度 = strlen(清洗);
            if (长度 > 上限) {
                长度 = UTF8有效前缀(清洗, 上限);
            }
            memcpy(信息->标题, 清洗, 长度);
            信息->标题[长度] = '\0';
            free(清洗);
        }
        free(标题);
    }
}

static int 比较会话名称降序(const void *甲, const void *乙)
{
    const char *甲名称 = *(const char *const *)甲;
    const char *乙名称 = *(const char *const *)乙;
    return -strcmp(甲名称, 乙名称);
}

static void 管理器释放名称列表(char **列表, size_t 数量)
{
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        free(列表[索引]);
    }
    free(列表);
}

static int 管理器列出内部(jsonl_manager *状态,
                            ag_session_info **列表输出,
                            size_t *数量输出, ag_error *错误)
{
    if (!状态 || !列表输出 || !数量输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid session list request");
        return AG_ERR_INVALID;
    }
    *列表输出 = NULL;
    *数量输出 = 0;
    char 目录[PATH_MAX];
    if (!管理器会话目录(状态, 目录, sizeof(目录))) {
        return AG_ERR_IO;
    }
    char 当前标识[AG_SESSION_ID_MAX] = "";
    bool 有当前 = 管理器读取当前(状态, 当前标识, sizeof(当前标识));

    char **名称 = NULL;
    size_t 数量 = 0;
    size_t 容量 = 0;
    DIR *句柄 = opendir(目录);
    bool 目录已打开 = 句柄 != NULL;
    if (句柄) {
        struct dirent *项目;
        while ((项目 = readdir(句柄)) != NULL && 数量 < 1024) {
            if (!管理器合法标识(项目->d_name)) {
                continue;
            }
            char 路径[PATH_MAX];
            struct stat 信息;
            if (snprintf(路径, sizeof(路径), "%s/%s", 目录,
                         项目->d_name) >= (int)sizeof(路径) ||
                lstat(路径, &信息) != 0 || !S_ISREG(信息.st_mode)) {
                continue;
            }
            if (数量 == 容量) {
                size_t 新容量 = 容量 ? 容量 * 2 : 16;
                char **新列表 = 重新分配内存(名称,
                                             新容量 * sizeof(*名称));
                if (!新列表) {
                    break;
                }
                名称 = 新列表;
                容量 = 新容量;
            }
            char *副本 = strdup(项目->d_name);
            if (!副本) {
                break;
            }
            名称[数量++] = 副本;
        }
        closedir(句柄);
    }
    if (!目录已打开 || 数量 == 0) {
        fprintf(stderr, "session list dir=%s count=%zu current=%s%s\n",
                目录, 数量, 有当前 ? 当前标识 : "-",
                目录已打开 ? "" : " (opendir failed)");
    }
    if (数量 > 1) {
        qsort(名称, 数量, sizeof(*名称), 比较会话名称降序);
    }
    bool 找到当前 = false;
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        if (有当前 && strcmp(名称[索引], 当前标识) == 0) {
            找到当前 = true;
            break;
        }
    }
    bool 需要合成当前 = false;
    char 活动[PATH_MAX];
    if (有当前 && !找到当前 &&
        管理器活动路径(状态, 活动, sizeof(活动)) &&
        文件大小(活动) > 0) {
        需要合成当前 = true;
    }
    size_t 总数量 = 数量 + (需要合成当前 ? 1 : 0);
    ag_session_info *列表 = NULL;
    if (总数量 > 0) {
        列表 = 分配清零内存(总数量, sizeof(*列表));
        if (!列表) {
            管理器释放名称列表(名称, 数量);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        char 路径[PATH_MAX];
        char 当前路径[PATH_MAX];
        if (snprintf(路径, sizeof(路径), "%s/%s", 目录,
                     名称[索引]) < (int)sizeof(路径)) {
            bool 当前 = 有当前 &&
                        strcmp(名称[索引], 当前标识) == 0;
            const char *读取路径 = 路径;
            if (当前 &&
                管理器当前读取路径(状态, 名称[索引], 当前路径,
                                   sizeof(当前路径))) {
                读取路径 = 当前路径;
            }
            管理器填充信息(状态, &列表[索引], 名称[索引], 读取路径,
                            当前);
        }
    }
    if (需要合成当前) {
        管理器填充信息(状态, &列表[数量], 当前标识, 活动, true);
    }
    管理器释放名称列表(名称, 数量);
    *列表输出 = 列表;
    *数量输出 = 总数量;
    return AG_OK;
}

static int 管理器列出(void *用户, ag_session_info **列表输出,
                        size_t *数量输出, ag_error *错误)
{
    jsonl_manager *状态 = (jsonl_manager *)用户;
    if (!状态) {
        设置错误(错误, AG_ERR_INVALID, "invalid session manager");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    int 结果 = 管理器列出内部(状态, 列表输出, 数量输出, 错误);
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 管理器列出工作区(void *用户, const char *工作区,
                             ag_session_info **列表输出,
                             size_t *数量输出, ag_error *错误)
{
    (void)用户;
    if (!列表输出 || !数量输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid session catalog request");
        return AG_ERR_INVALID;
    }
    *列表输出 = NULL;
    *数量输出 = 0;
    char 绝对[PATH_MAX];
    if (!工作区 || !*工作区 || !realpath(工作区, 绝对)) {
        return AG_OK;
    }
    struct stat 信息;
    if (stat(绝对, &信息) != 0 || !S_ISDIR(信息.st_mode)) {
        return AG_OK;
    }
    jsonl_manager 查看器;
    memset(&查看器, 0, sizeof(查看器));
    复制字符串(查看器.工作区, 绝对, sizeof(查看器.工作区));
    return 管理器列出内部(&查看器, 列表输出, 数量输出, 错误);
}

static void 管理器释放列表(void *用户, ag_session_info *列表, size_t 数量)
{
    (void)用户;
    (void)数量;
    free(列表);
}

/* .current 可能已经指向一个新建的空会话，而活动文件里仍是上一段
 * 未归档的对话；新建下一个会话会清空活动文件，所以先把这段内容
 * 落成一个独立的恢复会话，避免历史只留在检查点里。 */
static bool 管理器保留未归档活动(jsonl_manager *状态, const char *排除,
                                  const char *保留标识, ag_error *错误)
{
    char 活动[PATH_MAX];
    if (!管理器活动路径(状态, 活动, sizeof(活动))) {
        return true;
    }
    if (文件大小(活动) <= 0) {
        return true;
    }
    if (排除 && *排除) {
        char 当前目标[PATH_MAX];
        if (管理器文件路径(状态, 排除, 当前目标, sizeof(当前目标)) &&
            文件大小(当前目标) > 0) {
            return true;
        }
    }
    char 恢复标识[AG_SESSION_ID_MAX];
    char 恢复路径[PATH_MAX];
    if (!管理器生成标识(状态, 保留标识, 恢复标识, sizeof(恢复标识)) ||
        !管理器文件路径(状态, 恢复标识, 恢复路径, sizeof(恢复路径))) {
        设置错误(错误, AG_ERR_IO, "cannot allocate recovery session");
        return false;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    bool 成功 = 文件读取(活动, &数据, 64u * 1024u * 1024u, 错误) &&
                原子写文件(恢复路径, 数据.数据, 数据.长度, 错误);
    释放缓冲(&数据);
    return 成功;
}

static int 管理器创建(void *用户, char *标识, size_t 容量,
                        ag_error *错误)
{
    jsonl_manager *状态 = (jsonl_manager *)用户;
    if (!状态 || !标识 || 容量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid session create request");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    char 旧标识[AG_SESSION_ID_MAX];
    bool 有旧 = 管理器确保当前(状态, 旧标识, sizeof(旧标识));
    char 新标识[AG_SESSION_ID_MAX];
    if (!有旧 || !管理器生成标识(状态, 旧标识, 新标识,
                                  sizeof(新标识))) {
        设置错误(错误, AG_ERR_IO, "cannot allocate session id");
        pthread_mutex_unlock(&状态->锁);
        return AG_ERR_IO;
    }
    if (!管理器同步活动到目标(状态, 旧标识, 错误) ||
        !管理器保留未归档活动(状态, 旧标识, 新标识, 错误) ||
        !管理器写当前(状态, 新标识, 错误)) {
        pthread_mutex_unlock(&状态->锁);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    char 活动[PATH_MAX];
    char 新路径[PATH_MAX];
    if (!管理器活动路径(状态, 活动, sizeof(活动)) ||
        !管理器文件路径(状态, 新标识, 新路径, sizeof(新路径)) ||
        !原子写文件(活动, "", 0, 错误) ||
        !原子写文件(新路径, "", 0, 错误)) {
        ag_error 回滚错误;
        清空错误(&回滚错误);
        管理器写当前(状态, 旧标识, &回滚错误);
        pthread_mutex_unlock(&状态->锁);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    复制字符串(标识, 新标识, 容量);
    pthread_mutex_unlock(&状态->锁);
    return AG_OK;
}

static int 管理器打开(void *用户, const char *标识, ag_error *错误)
{
    jsonl_manager *状态 = (jsonl_manager *)用户;
    if (!状态 || !管理器合法标识(标识)) {
        设置错误(错误, AG_ERR_INVALID, "invalid session id");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    char 当前标识[AG_SESSION_ID_MAX];
    if (!管理器确保当前(状态, 当前标识, sizeof(当前标识))) {
        设置错误(错误, AG_ERR_IO, "cannot resolve current session");
        pthread_mutex_unlock(&状态->锁);
        return AG_ERR_IO;
    }
    if (strcmp(当前标识, 标识) == 0) {
        bool 恢复 = 管理器同步活动到目标(状态, 标识, 错误) &&
                    管理器恢复活动(状态, 标识, 错误);
        pthread_mutex_unlock(&状态->锁);
        return 恢复 ? AG_OK : AG_ERR_IO;
    }
    if (!管理器同步活动到目标(状态, 当前标识, 错误)) {
        pthread_mutex_unlock(&状态->锁);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    char 源[PATH_MAX];
    char 活动[PATH_MAX];
    if (!管理器文件路径(状态, 标识, 源, sizeof(源)) ||
        !管理器活动路径(状态, 活动, sizeof(活动))) {
        设置错误(错误, AG_ERR_INVALID, "invalid session path");
        pthread_mutex_unlock(&状态->锁);
        return AG_ERR_INVALID;
    }
    struct stat 信息;
    if (lstat(源, &信息) != 0 || !S_ISREG(信息.st_mode)) {
        设置错误(错误, AG_ERR_IO, "session not found: %s", 标识);
        pthread_mutex_unlock(&状态->锁);
        return AG_ERR_IO;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    bool 成功 = 文件读取(源, &数据, 64u * 1024u * 1024u, 错误) &&
                原子写文件(活动, 数据.数据, 数据.长度, 错误) &&
                管理器写当前(状态, 标识, 错误);
    释放缓冲(&数据);
    if (!成功) {
        pthread_mutex_unlock(&状态->锁);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    pthread_mutex_unlock(&状态->锁);
    return AG_OK;
}

static bool 管理器最近其他(jsonl_manager *状态, const char *排除,
                            char *输出, size_t 容量)
{
    char 目录[PATH_MAX];
    if (!管理器会话目录(状态, 目录, sizeof(目录))) {
        return false;
    }
    DIR *句柄 = opendir(目录);
    if (!句柄) {
        return false;
    }
    char 最优[AG_SESSION_ID_MAX] = "";
    struct dirent *项目;
    while ((项目 = readdir(句柄)) != NULL) {
        if (!管理器合法标识(项目->d_name) ||
            strcmp(项目->d_name, 排除) == 0) {
            continue;
        }
        if (!最优[0] || strcmp(项目->d_name, 最优) > 0) {
            复制字符串(最优, 项目->d_name, sizeof(最优));
        }
    }
    closedir(句柄);
    if (!最优[0]) {
        return false;
    }
    复制字符串(输出, 最优, 容量);
    return true;
}

static int 管理器删除(void *用户, const char *标识, ag_error *错误)
{
    jsonl_manager *状态 = (jsonl_manager *)用户;
    if (!状态 || !管理器合法标识(标识)) {
        设置错误(错误, AG_ERR_INVALID, "invalid session id");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    char 当前标识[AG_SESSION_ID_MAX] = "";
    bool 有当前 = 管理器确保当前(状态, 当前标识, sizeof(当前标识));
    char 目标[PATH_MAX];
    char 活动[PATH_MAX];
    if (!管理器文件路径(状态, 标识, 目标, sizeof(目标)) ||
        !管理器活动路径(状态, 活动, sizeof(活动))) {
        设置错误(错误, AG_ERR_INVALID, "invalid session path");
        pthread_mutex_unlock(&状态->锁);
        return AG_ERR_INVALID;
    }
    if (有当前 && strcmp(当前标识, 标识) == 0) {
        char 替代[AG_SESSION_ID_MAX];
        if (管理器最近其他(状态, 标识, 替代, sizeof(替代))) {
            char 替代路径[PATH_MAX];
            ag_buf 数据;
            初始化缓冲(&数据);
            bool 切换成功 =
                管理器文件路径(状态, 替代, 替代路径,
                               sizeof(替代路径)) &&
                文件读取(替代路径, &数据, 64u * 1024u * 1024u, 错误) &&
                原子写文件(活动, 数据.数据, 数据.长度, 错误) &&
                管理器写当前(状态, 替代, 错误);
            释放缓冲(&数据);
            if (!切换成功) {
                pthread_mutex_unlock(&状态->锁);
                return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
            }
        } else {
            char 新标识[AG_SESSION_ID_MAX];
            if (!管理器生成标识(状态, 标识, 新标识,
                                sizeof(新标识)) ||
                !管理器写当前(状态, 新标识, 错误) ||
                !原子写文件(活动, "", 0, 错误)) {
                pthread_mutex_unlock(&状态->锁);
                return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
            }
        }
    }
    /* 先标记再 unlink：同步线程在拿到会话锁后看到 已删除 就不会再 append；
     * 若先 unlink 再标记，已经通过入口检查的同步线程会把文件建回来。 */
    标记会话文件已删除(目标);
    int 结果 = AG_OK;
    if (unlink(目标) != 0 && errno != ENOENT) {
        设置错误(错误, AG_ERR_IO, "unlink %s: %s", 目标,
                 strerror(errno));
        结果 = AG_ERR_IO;
    }
    char 元数据[PATH_MAX];
    if (管理器元数据路径(状态, 标识, 元数据, sizeof(元数据)) &&
        unlink(元数据) != 0 && errno != ENOENT && 结果 == AG_OK) {
        设置错误(错误, AG_ERR_IO, "unlink %s: %s", 元数据,
                 strerror(errno));
        结果 = AG_ERR_IO;
    }
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 管理器重命名(void *用户, const char *标识, const char *标题,
                          ag_error *错误)
{
    jsonl_manager *状态 = (jsonl_manager *)用户;
    if (!状态 || !管理器合法标识(标识) || !标题) {
        设置错误(错误, AG_ERR_INVALID, "invalid session rename request");
        return AG_ERR_INVALID;
    }
    char 清理[AG_SESSION_TITLE_MAX];
    size_t 写入 = 0;
    for (size_t 索引 = 0; 标题[索引] && 写入 + 1 < sizeof(清理);
         索引++) {
        char 字符 = 标题[索引];
        if (字符 == '\n' || 字符 == '\r' || 字符 == '\t') {
            字符 = ' ';
        }
        if ((unsigned char)字符 < 0x20) {
            continue;
        }
        清理[写入++] = 字符;
    }
    while (写入 > 0 && 清理[写入 - 1] == ' ') {
        写入--;
    }
    清理[写入] = '\0';
    if (写入 == 0) {
        设置错误(错误, AG_ERR_INVALID, "session title is empty");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    int 结果 = 管理器写标题覆盖(状态, 标识, 清理, 错误) ? AG_OK
                                                         : AG_ERR_IO;
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 管理器当前(void *用户, ag_session_info *信息,
                        ag_error *错误)
{
    jsonl_manager *状态 = (jsonl_manager *)用户;
    if (!状态 || !信息) {
        设置错误(错误, AG_ERR_INVALID, "invalid current session request");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    char 标识[AG_SESSION_ID_MAX];
    char 路径[PATH_MAX];
    if (!管理器确保当前(状态, 标识, sizeof(标识)) ||
        !管理器当前读取路径(状态, 标识, 路径, sizeof(路径))) {
        设置错误(错误, AG_ERR_IO, "cannot resolve current session");
        pthread_mutex_unlock(&状态->锁);
        return AG_ERR_IO;
    }
    管理器填充信息(状态, 信息, 标识, 路径, true);
    pthread_mutex_unlock(&状态->锁);
    return AG_OK;
}

static int 管理器当前会话路径(void *用户, char *路径, size_t 容量,
                               ag_error *错误)
{
    const char *运行时会话 = 运行时会话路径();
    if (运行时会话 && *运行时会话 &&
        复制字符串(路径, 运行时会话, 容量) < 容量) {
        return AG_OK;
    }
    jsonl_manager *状态 = (jsonl_manager *)用户;
    if (!状态) {
        设置错误(错误, AG_ERR_INVALID, "invalid session path request");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    char 标识[AG_SESSION_ID_MAX];
    char 目标[PATH_MAX];
    if (管理器确保当前(状态, 标识, sizeof(标识)) &&
        管理器当前读取路径(状态, 标识, 目标, sizeof(目标))) {
        pthread_mutex_unlock(&状态->锁);
        if (复制字符串(路径, 目标, 容量) >= 容量) {
            设置错误(错误, AG_ERR_LIMIT, "session path is too long");
            return AG_ERR_LIMIT;
        }
        return AG_OK;
    }
    bool 成功 = 管理器活动路径(状态, 路径, 容量);
    pthread_mutex_unlock(&状态->锁);
    if (!成功) {
        设置错误(错误, AG_ERR_INVALID, "invalid session path request");
        return AG_ERR_INVALID;
    }
    return AG_OK;
}

static int 截断会话文件(const char *路径, const char *跳过内容,
                         ag_error *错误)
{
    ag_buf 数据;
    初始化缓冲(&数据);
    if (!文件读取(路径, &数据, 64u * 1024u * 1024u, 错误)) {
        释放缓冲(&数据);
        return AG_ERR_IO;
    }
    size_t 位置 = 0;
    size_t 最后用户起点 = (size_t)-1;
    while (位置 < 数据.长度) {
        const char *行 = 数据.数据 + 位置;
        const char *换行 = memchr(行, '\n', 数据.长度 - 位置);
        size_t 行长 = 换行 ? (size_t)(换行 - 行)
                           : 数据.长度 - 位置;
        if (行长 > 0) {
            yyjson_doc *文档 = yyjson_read(行, 行长, 0);
            if (文档) {
                yyjson_val *根 = yyjson_doc_get_root(文档);
                yyjson_val *角色 = yyjson_obj_get(根, "role");
                yyjson_val *内容 = yyjson_obj_get(根, "content");
                bool 跳过 = 跳过内容 && *跳过内容 &&
                            yyjson_is_str(内容) &&
                            strcmp(yyjson_get_str(内容), 跳过内容) == 0;
                bool 内部消息 = yyjson_is_str(内容) &&
                                yyjson_get_str(内容)[0] == '\x01';
                if (!跳过 && !内部消息 && yyjson_is_str(角色) &&
                    strcmp(yyjson_get_str(角色), "user") == 0) {
                    最后用户起点 = 位置;
                }
                yyjson_doc_free(文档);
            }
        }
        if (!换行) {
            break;
        }
        位置 = (size_t)(换行 - 数据.数据) + 1;
    }
    if (最后用户起点 == (size_t)-1) {
        释放缓冲(&数据);
        设置错误(错误, AG_ERR_INVALID, "no user turn to truncate");
        return AG_ERR_INVALID;
    }
    bool 成功 = 原子写文件(路径, 数据.数据, 最后用户起点, 错误);
    释放缓冲(&数据);
    return 成功 ? AG_OK : AG_ERR_IO;
}

static int 管理器截断最后一轮(void *用户, const char *跳过内容,
                               ag_error *错误)
{
    jsonl_manager *状态 = (jsonl_manager *)用户;
    if (!状态) {
        设置错误(错误, AG_ERR_INVALID, "invalid session manager");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    char 路径[PATH_MAX];
    char 活动[PATH_MAX];
    if (!管理器活动路径(状态, 活动, sizeof(活动))) {
        设置错误(错误, AG_ERR_INVALID, "invalid session path");
        pthread_mutex_unlock(&状态->锁);
        return AG_ERR_INVALID;
    }
    const char *运行时会话 = 运行时会话路径();
    bool 使用运行时 = 运行时会话 && *运行时会话;
    if (使用运行时) {
        复制字符串(路径, 运行时会话, sizeof(路径));
    } else {
        char 标识[AG_SESSION_ID_MAX];
        if (!管理器确保当前(状态, 标识, sizeof(标识)) ||
            !管理器文件路径(状态, 标识, 路径, sizeof(路径))) {
            if (!管理器活动路径(状态, 路径, sizeof(路径))) {
                设置错误(错误, AG_ERR_INVALID, "invalid session path");
                pthread_mutex_unlock(&状态->锁);
                return AG_ERR_INVALID;
            }
        }
    }
    int 结果 = 截断会话文件(路径, 跳过内容, 错误);
    /* 只有旧版无 runtime 上下文路径才需要同步活动副本；后台会话不能
     * 顺带改掉前台/旧版会话文件。 */
    if (结果 == AG_OK && !使用运行时 && strcmp(路径, 活动) != 0 &&
        文件存在(活动)) {
        ag_error 活动错误;
        清空错误(&活动错误);
        截断会话文件(活动, 跳过内容, &活动错误);
    }
    pthread_mutex_unlock(&状态->锁);
    return 结果;
}

static int 会话错误码(const ag_error *错误)
{
    return 错误 && 错误->代码 != AG_OK ? (int)错误->代码 : AG_ERR_IO;
}

static int 管理器从文件创建(void *用户, const char *源文件, const char *标题,
                             char *输出, size_t 容量, ag_error *错误)
{
    jsonl_manager *状态 = (jsonl_manager *)用户;
    if (!状态 || !源文件 || !*源文件 || !输出 || 容量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "invalid session fork request");
        return AG_ERR_INVALID;
    }
    pthread_mutex_lock(&状态->锁);
    char 目录[PATH_MAX];
    if (!管理器会话目录(状态, 目录, sizeof(目录)) ||
        !创建目录(目录, 错误)) {
        pthread_mutex_unlock(&状态->锁);
        return 会话错误码(错误);
    }
    char 标识[AG_SESSION_ID_MAX];
    if (!管理器生成标识(状态, NULL, 标识, sizeof(标识))) {
        设置错误(错误, AG_ERR_IO, "cannot allocate session id");
        pthread_mutex_unlock(&状态->锁);
        return AG_ERR_IO;
    }
    char 目标[PATH_MAX];
    if (!管理器文件路径(状态, 标识, 目标, sizeof(目标))) {
        设置错误(错误, AG_ERR_INVALID, "invalid session path");
        pthread_mutex_unlock(&状态->锁);
        return AG_ERR_INVALID;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    if (!文件读取(源文件, &数据, 64u * 1024u * 1024u, 错误)) {
        释放缓冲(&数据);
        pthread_mutex_unlock(&状态->锁);
        return 会话错误码(错误);
    }
    bool 写入成功 = 原子写文件(目标, 数据.数据 ? 数据.数据 : "",
                               数据.长度, 错误);
    释放缓冲(&数据);
    if (!写入成功) {
        unlink(目标);
        pthread_mutex_unlock(&状态->锁);
        return 会话错误码(错误);
    }
    const char *来源标题 = 标题 && *标题 ? 标题 : "分支";
    char 清理标题[AG_SESSION_TITLE_MAX];
    size_t 写入 = 0;
    for (size_t 索引 = 0; 来源标题[索引] && 写入 + 1 < sizeof(清理标题);
         索引++) {
        char 字符 = 来源标题[索引];
        if (字符 == '\n' || 字符 == '\r' || 字符 == '\t') {
            字符 = ' ';
        }
        if ((unsigned char)字符 < 0x20) {
            continue;
        }
        清理标题[写入++] = 字符;
    }
    while (写入 > 0 && 清理标题[写入 - 1] == ' ') {
        写入--;
    }
    清理标题[写入] = '\0';
    if (写入 == 0) {
        复制字符串(清理标题, "分支", sizeof(清理标题));
    }
    if (!管理器写标题覆盖(状态, 标识, 清理标题, 错误) ||
        !管理器写当前(状态, 标识, 错误)) {
        unlink(目标);
        pthread_mutex_unlock(&状态->锁);
        return 会话错误码(错误);
    }
    复制字符串(输出, 标识, 容量);
    pthread_mutex_unlock(&状态->锁);
    return AG_OK;
}

static bool 管理器历史路径(jsonl_manager *状态, const char *工作区,
                           const char *会话标识, char *输出, size_t 容量)
{
    char 根[PATH_MAX];
    const char *候选 = 工作区 && *工作区 ? 工作区 : NULL;
    if (候选) {
        复制字符串(根, 候选, sizeof(根));
    } else if (!管理器工作区(状态, 根, sizeof(根))) {
        return false;
    }
    if (会话标识 && *会话标识 && 管理器合法标识(会话标识)) {
        char 会话路径[PATH_MAX];
        if (snprintf(会话路径, sizeof(会话路径), "%s/.agent/sessions/%s",
                     根, 会话标识) < (int)sizeof(会话路径) &&
            文件大小(会话路径) > 0) {
            return 复制字符串(输出, 会话路径, 容量) < 容量;
        }
    }
    return snprintf(输出, 容量, "%s/.agent/session.jsonl", 根) <
           (int)容量;
}

static void 历史追加流式记录(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                            const ag_buf *数据)
{
    if (!文档 || !数组 || !数据) {
        return;
    }
    typedef struct 历史流式记录 {
        char 标识[128];
        ag_buf 文本;
        ag_buf 推理;
    } 历史流式记录;
    历史流式记录 记录[32];
    size_t 数量 = 0;
    memset(记录, 0, sizeof(记录));
    size_t 位置 = 0;
    while (位置 < 数据->长度) {
        const char *行 = 数据->数据 + 位置;
        const char *换行 = memchr(行, '\n', 数据->长度 - 位置);
        size_t 行长 = 换行 ? (size_t)(换行 - 行)
                           : 数据->长度 - 位置;
        if (行长 > 0) {
            yyjson_doc *行文档 = yyjson_read(行, 行长, 0);
            if (行文档) {
                yyjson_val *根 = yyjson_doc_get_root(行文档);
                yyjson_val *标识值 = yyjson_obj_get(根, "id");
                yyjson_val *角色值 = yyjson_obj_get(根, "role");
                yyjson_val *类型值 = yyjson_obj_get(根, "type");
                yyjson_val *文本值 = yyjson_obj_get(根, "text");
                if (!yyjson_is_str(角色值) && yyjson_is_str(标识值) &&
                    yyjson_is_str(类型值)) {
                    const char *标识 = yyjson_get_str(标识值);
                    const char *类型 = yyjson_get_str(类型值);
                    if (*标识 && (strcmp(类型, "start") == 0 ||
                                   strcmp(类型, "text") == 0 ||
                                   strcmp(类型, "reasoning") == 0)) {
                        历史流式记录 *项 = NULL;
                        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
                            if (strcmp(记录[索引].标识, 标识) == 0) {
                                项 = &记录[索引];
                                break;
                            }
                        }
                        if (!项 && 数量 < sizeof(记录) / sizeof(记录[0])) {
                            项 = &记录[数量++];
                            复制字符串(项->标识, 标识,
                                        sizeof(项->标识));
                            初始化缓冲(&项->文本);
                            初始化缓冲(&项->推理);
                        }
                        if (项 && yyjson_is_str(文本值) &&
                            (strcmp(类型, "text") == 0 ||
                             strcmp(类型, "reasoning") == 0)) {
                            ag_buf *目标 = strcmp(类型, "reasoning") == 0
                                               ? &项->推理 : &项->文本;
                            缓冲追加字符串(目标, yyjson_get_str(文本值));
                        }
                    }
                }
                yyjson_doc_free(行文档);
            }
        }
        if (!换行) {
            break;
        }
        位置 += 行长 + 1;
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        历史流式记录 *项 = &记录[索引];
        if (!项->文本.长度 && !项->推理.长度) {
            continue;
        }
        bool 已有正式消息 = false;
        size_t 消息数量 = yyjson_mut_arr_size(数组);
        for (size_t 消息索引 = 0; 消息索引 < 消息数量; 消息索引++) {
            yyjson_mut_val *消息 = yyjson_mut_arr_get(数组, 消息索引);
            yyjson_mut_val *标识值 = yyjson_mut_obj_get(消息, "id");
            if (yyjson_mut_is_str(标识值) &&
                strcmp(yyjson_mut_get_str(标识值), 项->标识) == 0) {
                已有正式消息 = true;
                break;
            }
        }
        if (!已有正式消息) {
            yyjson_mut_val *消息 = yyjson_mut_obj(文档);
            if (消息) {
                yyjson_mut_obj_add_strcpy(文档, 消息, "id", 项->标识);
                yyjson_mut_obj_add_strcpy(文档, 消息, "role", "assistant");
                yyjson_mut_obj_add_strcpy(文档, 消息, "content",
                                           项->文本.数据 ? 项->文本.数据
                                                          : "");
                yyjson_mut_obj_add_strcpy(文档, 消息, "reasoning",
                                           项->推理.数据 ? 项->推理.数据
                                                          : "");
                yyjson_mut_obj_add_bool(文档, 消息, "interrupted", true);
                yyjson_mut_arr_add_val(数组, 消息);
            }
        }
    }
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        释放缓冲(&记录[索引].文本);
        释放缓冲(&记录[索引].推理);
    }
}

static char *管理器历史JSON(void *用户, const char *工作区,
                            const char *会话标识, ag_error *错误)
{
    jsonl_manager *状态 = (jsonl_manager *)用户;
    char 路径[PATH_MAX];
    if (!管理器历史路径(状态, 工作区, 会话标识, 路径, sizeof(路径))) {
        return 复制文本("{\"messages\":[]}");
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    yyjson_mut_obj_add_val(文档, 根, "messages", 数组);
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 读取错误;
    清空错误(&读取错误);
    if (文件读取(路径, &数据, 64u * 1024u * 1024u, &读取错误)) {
        size_t 位置 = 0;
        while (位置 < 数据.长度) {
            const char *行 = 数据.数据 + 位置;
            const char *换行 = memchr(行, '\n', 数据.长度 - 位置);
            size_t 行长 = 换行 ? (size_t)(换行 - 行)
                               : 数据.长度 - 位置;
            if (行长 > 0) {
                yyjson_doc *行文档 = yyjson_read(行, 行长, 0);
                if (行文档) {
                    yyjson_val *行根 = yyjson_doc_get_root(行文档);
                    yyjson_val *角色 = yyjson_obj_get(行根, "role");
                    const char *角色名 = yyjson_is_str(角色)
                                            ? yyjson_get_str(角色) : "";
                    if (yyjson_is_obj(行根) && yyjson_is_str(角色) &&
                        strcmp(角色名, "system") != 0) {
                        yyjson_mut_val *副本 =
                            yyjson_val_mut_copy(文档, 行根);
                        if (副本) {
                            yyjson_mut_val *调用数组 =
                                yyjson_mut_obj_get(副本, "tool_calls");
                            if (yyjson_mut_is_arr(调用数组)) {
                                size_t 调用数量 =
                                    yyjson_mut_arr_size(调用数组);
                                for (size_t 调用 = 0; 调用 < 调用数量;
                                     调用++) {
                                    yyjson_mut_val *调用项 =
                                        yyjson_mut_arr_get(调用数组, 调用);
                                    if (!yyjson_mut_is_obj(调用项) ||
                                        yyjson_mut_obj_get(调用项, "args")) {
                                        continue;
                                    }
                                    yyjson_mut_val *参数 =
                                        yyjson_mut_obj_get(调用项,
                                                           "arguments");
                                    if (yyjson_mut_is_str(参数)) {
                                        yyjson_mut_obj_add_strcpy(
                                            文档, 调用项, "args",
                                            yyjson_mut_get_str(参数));
                                    }
                                }
                            }
                            yyjson_mut_arr_add_val(数组, 副本);
                        }
                    }
                    yyjson_doc_free(行文档);
                }
            }
            if (!换行) {
                break;
            }
            位置 += 行长 + 1;
        }
        历史追加流式记录(文档, 数组, &数据);
        释放缓冲(&数据);
    } else {
        释放缓冲(&数据);
    }
    size_t 长度 = 0;
    char *结果 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!结果) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    return 结果;
}

static const ag_session_manager_ops JSONL会话管理器操作 = {
    .列出 = 管理器列出,
    .列出目录 = 管理器列出工作区,
    .释放列表 = 管理器释放列表,
    .创建 = 管理器创建,
    .打开 = 管理器打开,
    .删除 = 管理器删除,
    .重命名 = 管理器重命名,
    .当前 = 管理器当前,
    .当前会话路径 = 管理器当前会话路径,
    .从文件创建 = 管理器从文件创建,
    .截断最后一轮 = 管理器截断最后一轮,
    .历史JSON = 管理器历史JSON,
};

static void 销毁JSONL管理器(void *用户)
{
    jsonl_manager *状态 = (jsonl_manager *)用户;
    if (!状态) {
        return;
    }
    if (状态->锁已就绪) {
        pthread_mutex_destroy(&状态->锁);
    }
    free(状态);
}

static jsonl_manager *创建JSONL管理器(ag_context 上下文)
{
    jsonl_manager *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        return NULL;
    }
    状态->上下文 = 上下文;
    if (pthread_mutex_init(&状态->锁, NULL) != 0) {
        free(状态);
        return NULL;
    }
   状态->锁已就绪 = true;
    复制字符串(状态->工作区, 内置工作区(状态->上下文),
               sizeof(状态->工作区));
    char 标识[AG_SESSION_ID_MAX];
    ag_error 错误;
    清空错误(&错误);
    if (!管理器确保当前(状态, 标识, sizeof(标识))) {
        写日志(AG_LOG_WARN, "session manager index: %s",
              错误.消息[0] ? 错误.消息 : "unavailable");
    }
    return 状态;
}

static bool 包含查询(const char *文本, const char *查询)
{
    if (!查询 || !*查询) {
        return true;
    }
    if (!文本) {
        return false;
    }
    size_t 查询长度 = strlen(查询);
    for (const char *位置 = 文本; *位置; 位置++) {
        size_t 匹配 = 0;
        while (匹配 < 查询长度 && 位置[匹配] &&
               tolower((unsigned char)位置[匹配]) ==
                   tolower((unsigned char)查询[匹配])) {
            匹配++;
        }
        if (匹配 == 查询长度) {
            return true;
        }
    }
    return false;
}

static void 追加限长(ag_buf *输出, const char *文本, size_t 上限)
{
    if (!输出 || !文本) {
        return;
    }
    size_t 长度 = strlen(文本);
    if (长度 <= 上限) {
        缓冲追加(输出, 文本, 长度);
        return;
    }
    /* 按字节截断会把多字节字符切成非法 UTF-8，后续 JSON 序列化会失败。 */
    size_t 截断 = UTF8有效前缀(文本, 上限);
    缓冲追加(输出, 文本, 截断);
    缓冲追加字符串(输出, "\n…（已截断）\n");
}

static bool 是ASCII词字符(char 字符)
{
    return (字符 >= 'a' && 字符 <= 'z') ||
           (字符 >= 'A' && 字符 <= 'Z') ||
           (字符 >= '0' && 字符 <= '9') ||
           字符 == '_';
}

static bool 常见查询片段(const char *片段)
{
    static const char *const 列表[] = {
        "the", "and", "for", "was", "were", "what", "with", "that",
        "this", "from", "have", "has", "are", "you", "your", "about",
        "into", "when", "where", "which", "how", "why", "can", "could",
        "would", "should", "please", "tell", "me", "my", "our", "it",
        "is", "of", "to", "in", "on", "at", "as", "an", "be", "or",
        "if", "do", "does", "did", "not", "no", "yes",
        "什么", "怎么", "为什", "可以", "帮我", "一下", "这个", "那个",
        "就是", "不是", "有没", "没有", "现在", "然后", "所以", "因为",
        "但是", "如果", "以及", "一个", "我们", "你们", "他们", "的话",
        "还是", "已经", "需要", "告诉", "之前", "刚才", "上次", "继续",
    };
    for (size_t 索引 = 0;
         索引 < sizeof(列表) / sizeof(列表[0]); 索引++) {
        if (strcmp(片段, 列表[索引]) == 0) {
            return true;
        }
    }
    return false;
}

static int 查询得分(const char *文本, const char *查询)
{
    if (!文本 || !查询 || !*查询) {
        return 0;
    }
    int 得分 = 0;
    if (包含查询(文本, 查询)) {
        得分 += 10;
    }
    size_t 位置 = 0;
    while (查询[位置]) {
        if (!是ASCII词字符(查询[位置])) {
            位置++;
            continue;
        }
        size_t 起点 = 位置;
        while (查询[位置] && 是ASCII词字符(查询[位置])) {
            位置++;
        }
        size_t 长度 = 位置 - 起点;
        if (长度 >= 2 && 长度 < 64) {
            char 词[64];
            memcpy(词, 查询 + 起点, 长度);
            词[长度] = '\0';
            if (!常见查询片段(词) && 包含查询(文本, 词)) {
                得分++;
            }
        }
    }
    size_t 字节位置 = 0;
    size_t 查询长度 = strlen(查询);
    uint32_t 上个码点 = 0;
    size_t 上个起点 = 0;
    size_t 上个长度 = 0;
    while (字节位置 < 查询长度) {
        uint32_t 码点 = 0;
        int 长度 = UTF8解码(查询 + 字节位置, 查询长度 - 字节位置,
                            &码点);
        if (长度 <= 0) {
            break;
        }
        bool 中文 = 码点 >= 0x2E80;
        if (中文 && 上个码点 >= 0x2E80) {
            char 组合[16];
            size_t 合计 = 上个长度 + (size_t)长度;
            if (合计 < sizeof(组合)) {
                memcpy(组合, 查询 + 上个起点, 上个长度);
                memcpy(组合 + 上个长度, 查询 + 字节位置, (size_t)长度);
                组合[合计] = '\0';
                if (!常见查询片段(组合) && 包含查询(文本, 组合)) {
                    得分++;
                }
            }
        }
        上个码点 = 码点;
        上个起点 = 字节位置;
        上个长度 = (size_t)长度;
        字节位置 += (size_t)长度;
    }
    return 得分;
}

typedef struct 归档匹配 {
    const char *行;
    size_t 长度;
    int 得分;
    size_t 顺序;
} 归档匹配;

static int 归档匹配比较(const void *左值, const void *右值)
{
    const 归档匹配 *左 = (const 归档匹配 *)左值;
    const 归档匹配 *右 = (const 归档匹配 *)右值;
    if (左->得分 != 右->得分) {
        return 左->得分 > 右->得分 ? -1 : 1;
    }
    if (左->顺序 != 右->顺序) {
        return 左->顺序 > 右->顺序 ? -1 : 1;
    }
    return 0;
}

static int 搜索归档(void *状态, const char *工作区, const char *会话路径,
                     const char *查询, size_t 限制, ag_buf *输出,
                     ag_error *错误)
{
    (void)状态;
    if (!输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid archive output");
        return AG_ERR_INVALID;
    }
    if (限制 == 0) {
        限制 = 1;
    }
    if (限制 > 20) {
        限制 = 20;
    }
    char 归档路径[PATH_MAX];
    char 活动路径[PATH_MAX];
    归档路径[0] = '\0';
    活动路径[0] = '\0';
    if (会话路径 && *会话路径) {
        int 长度 = snprintf(归档路径, sizeof(归档路径),
                            "%s.archive.jsonl", 会话路径);
        if (长度 <= 0 || 长度 >= (int)sizeof(归档路径) ||
            snprintf(活动路径, sizeof(活动路径), "%s", 会话路径) >=
                (int)sizeof(活动路径)) {
            设置错误(错误, AG_ERR_INVALID, "archive path too long");
            return AG_ERR_INVALID;
        }
    } else {
        if (!拼接路径(活动路径, sizeof(活动路径), 工作区,
                       ".agent/session.jsonl")) {
            设置错误(错误, AG_ERR_INVALID, "invalid workspace");
            return AG_ERR_INVALID;
        }
        int 长度 = snprintf(归档路径, sizeof(归档路径),
                            "%s.archive.jsonl", 活动路径);
        if (长度 <= 0 || 长度 >= (int)sizeof(归档路径)) {
            设置错误(错误, AG_ERR_INVALID, "archive path too long");
            return AG_ERR_INVALID;
        }
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    const char *候选路径[] = {归档路径, 活动路径};
    for (size_t 索引 = 0; 索引 < AG_ARRAY_LEN(候选路径); 索引++) {
        if (!候选路径[索引][0] || !文件存在(候选路径[索引])) {
            continue;
        }
        ag_buf 片段;
        初始化缓冲(&片段);
        ag_error 读取错误;
        清空错误(&读取错误);
        if (文件读取(候选路径[索引], &片段, 8 * 1024 * 1024,
                     &读取错误) &&
            (片段.长度 == 0 ||
             缓冲追加(&数据, 片段.数据, 片段.长度))) {
            if (数据.长度 &&
                数据.数据[数据.长度 - 1] != '\n') {
                缓冲追加字符(&数据, '\n');
            }
        }
        释放缓冲(&片段);
    }
    if (数据.长度 == 0) {
        释放缓冲(&数据);
        return AG_OK;
    }

    归档匹配 *匹配 = NULL;
    size_t 匹配数量 = 0;
    size_t 匹配容量 = 0;
    size_t 位置 = 0;
    while (位置 < 数据.长度) {
        const char *行 = 数据.数据 + 位置;
        const char *换行 = memchr(行, '\n', 数据.长度 - 位置);
        size_t 行长 = 换行 ? (size_t)(换行 - 行) : 数据.长度 - 位置;
        if (行长 > 0) {
            yyjson_doc *文档 = yyjson_read(行, 行长, 0);
            if (文档) {
                yyjson_val *根 = yyjson_doc_get_root(文档);
                yyjson_val *角色值 = yyjson_obj_get(根, "role");
                yyjson_val *内容值 = yyjson_obj_get(根, "content");
                yyjson_val *推理值 = yyjson_obj_get(根, "reasoning");
                const char *角色 = yyjson_is_str(角色值)
                                       ? yyjson_get_str(角色值) : "";
                const char *内容 = yyjson_is_str(内容值)
                                       ? yyjson_get_str(内容值) : "";
                const char *推理 = yyjson_is_str(推理值)
                                       ? yyjson_get_str(推理值) : "";
                int 得分 = 0;
                bool 命中;
                if (!查询 || !*查询) {
                    命中 = true;
                } else {
                    得分 = 查询得分(角色, 查询) +
                           查询得分(内容, 查询) +
                           查询得分(推理, 查询);
                    yyjson_val *调用数组 = yyjson_obj_get(根, "tool_calls");
                    if (yyjson_is_arr(调用数组)) {
                        size_t 调用数量 = yyjson_arr_size(调用数组);
                        for (size_t 索引 = 0; 索引 < 调用数量;
                             索引++) {
                            yyjson_val *调用 = yyjson_arr_get(调用数组,
                                                                 索引);
                            得分 += 查询得分(
                                yyjson_get_str(yyjson_obj_get(调用,
                                                              "name")),
                                查询);
                            得分 += 查询得分(
                                yyjson_get_str(yyjson_obj_get(调用,
                                                              "arguments")),
                                查询);
                        }
                    }
                    命中 = 得分 > 0;
                }
                if (命中) {
                    if (匹配数量 == 匹配容量) {
                        size_t 新容量 = 匹配容量 ? 匹配容量 * 2 : 16;
                        归档匹配 *新匹配 = (归档匹配 *)realloc(
                            匹配, 新容量 * sizeof(*新匹配));
                        if (!新匹配) {
                            yyjson_doc_free(文档);
                            free(匹配);
                            释放缓冲(&数据);
                            设置错误(错误, AG_ERR_NOMEM,
                                     "out of memory");
                            return AG_ERR_NOMEM;
                        }
                        匹配 = 新匹配;
                        匹配容量 = 新容量;
                    }
                    匹配[匹配数量].行 = 行;
                    匹配[匹配数量].长度 = 行长;
                    匹配[匹配数量].得分 = 得分;
                    匹配[匹配数量].顺序 = 匹配数量;
                    匹配数量++;
                }
                yyjson_doc_free(文档);
            }
        }
        if (!换行) {
            break;
        }
        位置 += 行长 + 1;
    }

    if (匹配数量 > 1) {
        qsort(匹配, 匹配数量, sizeof(*匹配), 归档匹配比较);
    }
    size_t 输出数量 = 匹配数量 > 限制 ? 限制 : 匹配数量;
    for (size_t 索引 = 0; 索引 < 输出数量; 索引++) {
        if (输出->长度 > 64 * 1024) {
            缓冲追加字符串(输出, "…（更多归档内容已省略）\n");
            break;
        }
        yyjson_doc *文档 = yyjson_read(匹配[索引].行,
                                        匹配[索引].长度, 0);
        if (!文档) {
            continue;
        }
        yyjson_val *根 = yyjson_doc_get_root(文档);
        yyjson_val *角色值 = yyjson_obj_get(根, "role");
        yyjson_val *内容值 = yyjson_obj_get(根, "content");
        yyjson_val *推理值 = yyjson_obj_get(根, "reasoning");
        const char *角色 = yyjson_is_str(角色值)
                               ? yyjson_get_str(角色值) : "unknown";
        缓冲追加格式(输出, "[memory match %zu] role=%s score=%d\n",
                     索引 + 1, 角色, 匹配[索引].得分);
        if (yyjson_is_str(内容值) && *yyjson_get_str(内容值)) {
            缓冲追加字符串(输出, "content:\n");
            追加限长(输出, yyjson_get_str(内容值), 4000);
            缓冲追加字符(输出, '\n');
        }
        if (yyjson_is_str(推理值) && *yyjson_get_str(推理值)) {
            缓冲追加字符串(输出, "reasoning:\n");
            追加限长(输出, yyjson_get_str(推理值), 4000);
            缓冲追加字符(输出, '\n');
        }
        yyjson_val *调用数组 = yyjson_obj_get(根, "tool_calls");
        if (yyjson_is_arr(调用数组)) {
            size_t 调用数量 = yyjson_arr_size(调用数组);
            for (size_t 调用索引 = 0; 调用索引 < 调用数量;
                 调用索引++) {
                yyjson_val *调用 = yyjson_arr_get(调用数组, 调用索引);
                yyjson_val *名称 = yyjson_obj_get(调用, "name");
                yyjson_val *参数 = yyjson_obj_get(调用, "arguments");
                缓冲追加格式(输出, "tool_call: %s ",
                              yyjson_is_str(名称)
                                  ? yyjson_get_str(名称) : "");
                追加限长(输出, yyjson_is_str(参数)
                                   ? yyjson_get_str(参数) : "", 2000);
                缓冲追加字符(输出, '\n');
            }
        }
        缓冲追加字符(输出, '\n');
        yyjson_doc_free(文档);
    }
    if (匹配数量 > 输出数量) {
        缓冲追加格式(输出, "…（另有 %zu 条归档匹配未显示）\n",
                     匹配数量 - 输出数量);
    }
    free(匹配);
    释放缓冲(&数据);
    return AG_OK;
}

static const ag_context_archive_ops 归档操作 = {
    .搜索 = 搜索归档,
};

static int JSONL插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    (void)配置JSON;
    JSONL插件上下文 = 上下文;
    int 结果码 = 添加上下文清理(上下文, 清除JSONL插件上下文,
                                 (void *)(uintptr_t)上下文, 错误);
    if (结果码 != AG_OK) {
        JSONL插件上下文 = 0;
        return 结果码;
    }
    结果码 = 添加上下文清理(上下文, 清空会话信息缓存, NULL, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    jsonl_manager *管理器 = 创建JSONL管理器(上下文);
    if (!管理器) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    结果码 = 添加上下文清理(上下文, 销毁JSONL管理器, 管理器, 错误);
    if (结果码 != AG_OK) {
        销毁JSONL管理器(管理器);
        return 结果码;
    }
    结果码 = 添加上下文接口(上下文, "context-archive", &归档操作, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    结果码 = 添加上下文会话工厂(域, "jsonl", JSONL会话工厂, 错误);
    if (结果码 != AG_OK) {
        释放代理域(域);
        return 结果码;
    }
    结果码 = 添加上下文会话管理器(域, "jsonl",
                                 &JSONL会话管理器操作, 管理器, 错误);
    释放代理域(域);
    return 结果码;
}

const ag_plugin_v2 ag_plugin_session_jsonl = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "session.jsonl",
    .名称 = "JSONL session",
    .版本 = "1.0.0",
    .描述 = "Append-only JSONL session log in the workspace.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 工作区依赖,
    .应用 = JSONL插件应用,
};
