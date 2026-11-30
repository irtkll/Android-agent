#include "agent/message.h"

#include "插件宿主/util.h"

#include <stdlib.h>
#include <string.h>

void 初始化消息(ag_message *消息)
{
    if (!消息) {
        return;
    }
    memset(消息, 0, sizeof(*消息));
}

void 释放消息(ag_message *消息)
{
    if (!消息) {
        return;
    }
    free(消息->内容);
    free(消息->推理);
    free(消息->推理签名);
    free(消息->工具调用标识);
    for (size_t 索引 = 0; 索引 < 消息->工具调用数量; 索引++) {
        free(消息->工具调用[索引].标识);
        free(消息->工具调用[索引].名称);
        free(消息->工具调用[索引].参数);
    }
    free(消息->工具调用);
    for (size_t 索引 = 0; 索引 < 消息->附件数量; 索引++) {
        free(消息->附件[索引].路径);
        free(消息->附件[索引].MIME);
    }
    free(消息->附件);
    free(消息->回合错误);
    free(消息->消息标识);
    memset(消息, 0, sizeof(*消息));
}

void 初始化消息列表(ag_message_list *列表)
{
    if (!列表) {
        return;
    }
    列表->项目 = NULL;
    列表->长度 = 0;
    列表->容量 = 0;
}

void 释放消息列表(ag_message_list *列表)
{
    if (!列表) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 列表->长度; 索引++) {
        释放消息(&列表->项目[索引]);
    }
    free(列表->项目);
    列表->项目 = NULL;
    列表->长度 = 0;
    列表->容量 = 0;
}

void 重置消息列表(ag_message_list *列表)
{
    if (!列表) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 列表->长度; 索引++) {
        释放消息(&列表->项目[索引]);
    }
    列表->长度 = 0;
}

static bool 消息列表扩容(ag_message_list *列表)
{
    if (列表->长度 < 列表->容量) {
        return true;
    }
    size_t 容量 = 列表->容量 ? 列表->容量 * 2 : 8;
    ag_message *项目 = 重新分配内存(列表->项目, 容量 * sizeof(ag_message));
    if (!项目) {
        return false;
    }
    列表->项目 = 项目;
    列表->容量 = 容量;
    return true;
}

ag_message *消息列表追加(ag_message_list *列表, ag_role 角色,
                                   const char *内容)
{
    if (!列表 || !消息列表扩容(列表)) {
        return NULL;
    }
    ag_message *消息 = &列表->项目[列表->长度++];
    初始化消息(消息);
    消息->角色 = 角色;
    if (内容) {
        消息->内容 = 复制文本(内容);
        if (!消息->内容) {
            列表->长度--;
            return NULL;
        }
    }
    return 消息;
}

ag_message *消息列表压入(ag_message_list *列表, ag_message *消息)
{
    if (!列表 || !消息 || !消息列表扩容(列表)) {
        return NULL;
    }
    ag_message *槽位 = &列表->项目[列表->长度++];
    *槽位 = *消息;
    初始化消息(消息);
    return 槽位;
}

ag_tool_call *消息添加工具调用(ag_message *消息, const char *标识,
                                       const char *名称, const char *参数)
{
    if (!消息) {
        return NULL;
    }
    if (消息->工具调用数量 == 消息->工具调用容量) {
        size_t 容量 = 消息->工具调用容量 ? 消息->工具调用容量 * 2 : 4;
        ag_tool_call *调用列表 = 重新分配内存(消息->工具调用, 容量 * sizeof(ag_tool_call));
        if (!调用列表) {
            return NULL;
        }
        消息->工具调用 = 调用列表;
        消息->工具调用容量 = 容量;
    }
    ag_tool_call *调用 = &消息->工具调用[消息->工具调用数量];
    memset(调用, 0, sizeof(*调用));
    调用->标识 = 复制文本(标识 ? 标识 : "");
    调用->名称 = 复制文本(名称 ? 名称 : "");
    调用->参数 = 复制文本(参数 ? 参数 : "{}");
    if (!调用->标识 || !调用->名称 || !调用->参数) {
        free(调用->标识);
        free(调用->名称);
        free(调用->参数);
        memset(调用, 0, sizeof(*调用));
        return NULL;
    }
    消息->工具调用数量++;
    return 调用;
}

bool 消息设置内容(ag_message *消息, const char *内容)
{
    if (!消息) {
        return false;
    }
    char *副本 = 复制文本(内容 ? 内容 : "");
    if (!副本) {
        return false;
    }
    free(消息->内容);
    消息->内容 = 副本;
    return true;
}

bool 消息设置推理(ag_message *消息, const char *推理)
{
    if (!消息) {
        return false;
    }
    char *副本 = 复制文本(推理 ? 推理 : "");
    if (!副本) {
        return false;
    }
    free(消息->推理);
    消息->推理 = 副本;
    return true;
}

bool 消息设置推理签名(ag_message *消息, const char *签名)
{
    if (!消息) {
        return false;
    }
    char *副本 = 复制文本(签名 ? 签名 : "");
    if (!副本) {
        return false;
    }
    free(消息->推理签名);
    消息->推理签名 = 副本;
    return true;
}

bool 消息设置标识(ag_message *消息, const char *标识)
{
    if (!消息) {
        return false;
    }
    char *副本 = 复制文本(标识 ? 标识 : "");
    if (!副本) {
        return false;
    }
    free(消息->消息标识);
    消息->消息标识 = 副本;
    return true;
}

bool 消息设置工具调用ID(ag_message *消息, const char *标识)
{
    if (!消息) {
        return false;
    }
    char *副本 = 复制文本(标识 ? 标识 : "");
    if (!副本) {
        return false;
    }
    free(消息->工具调用标识);
    消息->工具调用标识 = 副本;
    return true;
}

ag_attachment *消息添加附件(ag_message *消息, const char *路径,
                                    const char *MIME)
{
    if (!消息 || !路径 || !*路径) {
        return NULL;
    }
    if (消息->附件数量 == 消息->附件容量) {
        size_t 容量 = 消息->附件容量 ? 消息->附件容量 * 2 : 2;
        ag_attachment *附件 = 重新分配内存(
            消息->附件, 容量 * sizeof(*附件));
        if (!附件) {
            return NULL;
        }
        消息->附件 = 附件;
        消息->附件容量 = 容量;
    }
    ag_attachment *附件 = &消息->附件[消息->附件数量];
    memset(附件, 0, sizeof(*附件));
    附件->路径 = 复制文本(路径);
    附件->MIME = 复制文本(MIME && *MIME ? MIME : "application/octet-stream");
    if (!附件->路径 || !附件->MIME) {
        free(附件->路径);
        free(附件->MIME);
        memset(附件, 0, sizeof(*附件));
        return NULL;
    }
    消息->附件数量++;
    return 附件;
}

const char *角色名称(ag_role 角色)
{
    switch (角色) {
    case AG_ROLE_SYSTEM: return "system";
    case AG_ROLE_USER: return "user";
    case AG_ROLE_ASSISTANT: return "assistant";
    case AG_ROLE_TOOL: return "tool";
    default: return "user";
    }
}

ag_role 名称转角色(const char *名称)
{
    if (!名称) {
        return AG_ROLE_USER;
    }
    if (strcmp(名称, "system") == 0) return AG_ROLE_SYSTEM;
    if (strcmp(名称, "assistant") == 0) return AG_ROLE_ASSISTANT;
    if (strcmp(名称, "tool") == 0) return AG_ROLE_TOOL;
    return AG_ROLE_USER;
}
