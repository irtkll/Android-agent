#include "agent/config.h"

#include "插件宿主/util.h"
#include "yyjson.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *复制或空(const char *字符串)
{
    return 字符串 ? 复制文本(字符串) : NULL;
}

static void 设置字符串(char **目标, const char *值)
{
    if (!值) {
        return;
    }
    char *副本 = 复制文本(值);
    if (!副本) {
        return;
    }
    free(*目标);
    *目标 = 副本;
}

static void 释放模型档案(ag_model_profile *档案)
{
    if (!档案) {
        return;
    }
    free(档案->名称);
    free(档案->提供者名称);
    free(档案->基础地址);
    free(档案->模型);
    free(档案->接口密钥);
    free(档案->思考强度);
    memset(档案, 0, sizeof(*档案));
}

static void 释放字符串数组(char **列表, size_t 数量)
{
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        free(列表[索引]);
    }
    free(列表);
}

static bool 复制字符串数组(char ***目标, size_t *目标数量,
                            char *const *来源, size_t 来源数量)
{
    if (!目标 || !目标数量) {
        return false;
    }
    *目标 = NULL;
    *目标数量 = 0;
    if (!来源 || 来源数量 == 0) {
        return true;
    }
    char **副本 = 分配清零内存(来源数量, sizeof(*副本));
    if (!副本) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < 来源数量; 索引++) {
        *目标数量 = 索引 + 1;
        副本[索引] = 复制文本(来源[索引] ? 来源[索引] : "");
        if (!副本[索引]) {
            释放字符串数组(副本, *目标数量);
            *目标数量 = 0;
            return false;
        }
    }
    *目标 = 副本;
    return true;
}

static bool 复制模型档案(ag_model_profile *目标,
                          const ag_model_profile *来源)
{
    if (!目标 || !来源) {
        return false;
    }
    memset(目标, 0, sizeof(*目标));
    目标->名称 = 复制或空(来源->名称);
    目标->提供者名称 = 复制或空(来源->提供者名称);
    目标->基础地址 = 复制或空(来源->基础地址);
    目标->模型 = 复制或空(来源->模型);
    目标->接口密钥 = 复制或空(来源->接口密钥);
    目标->上下文窗口 = 来源->上下文窗口;
    目标->最大令牌 = 来源->最大令牌;
    目标->思考强度 = 复制或空(来源->思考强度);
    if (!目标->名称 || !目标->提供者名称 || !目标->基础地址 ||
        !目标->模型 || !目标->接口密钥) {
        释放模型档案(目标);
        return false;
    }
    return true;
}

static bool 确保档案容量(ag_config *配置, size_t 需要)
{
    if (!配置 || 需要 <= 配置->模型档案容量) {
        return true;
    }
    size_t 容量 = 配置->模型档案容量 ? 配置->模型档案容量 : 4;
    while (容量 < 需要) {
        容量 *= 2;
    }
    ag_model_profile *列表 =
        重新分配内存(配置->模型档案, 容量 * sizeof(*列表));
    if (!列表) {
        return false;
    }
    配置->模型档案 = 列表;
    配置->模型档案容量 = 容量;
    return true;
}

static bool 档案名称存在(const ag_config *配置, const char *名称,
                          size_t 忽略序号)
{
    if (!配置 || !名称 || !*名称) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
        if (索引 == 忽略序号) {
            continue;
        }
        const ag_model_profile *档案 = &配置->模型档案[索引];
        if (档案->名称 && strcmp(档案->名称, 名称) == 0) {
            return true;
        }
    }
    return false;
}

static bool 生成档案名称(const ag_config *配置, char *输出,
                          size_t 容量)
{
    if (!配置 || !输出 || 容量 == 0) {
        return false;
    }
    for (size_t 序号 = 1; 序号 < 10000; 序号++) {
        snprintf(输出, 容量, "模型 %zu", 序号);
        if (!档案名称存在(配置, 输出, (size_t)-1)) {
            return true;
        }
    }
    return false;
}

static ag_model_profile *追加空档案(ag_config *配置)
{
    if (!配置 || !确保档案容量(配置, 配置->模型档案数量 + 1)) {
        return NULL;
    }
    ag_model_profile *档案 = &配置->模型档案[配置->模型档案数量++];
    memset(档案, 0, sizeof(*档案));
    return 档案;
}

static void 从活动配置填充档案(ag_config *配置, ag_model_profile *档案)
{
    if (!配置 || !档案) {
        return;
    }
    设置字符串(&档案->提供者名称, 配置->提供者名称);
    设置字符串(&档案->基础地址, 配置->基础地址);
    设置字符串(&档案->模型, 配置->模型);
    设置字符串(&档案->接口密钥, 配置->接口密钥);
    档案->上下文窗口 = 配置->上下文窗口;
    档案->最大令牌 = 配置->最大令牌;
    设置字符串(&档案->思考强度,
               配置->思考强度 ? 配置->思考强度 : "auto");
}

static void 从档案填充活动配置(ag_config *配置,
                                const ag_model_profile *档案)
{
    if (!配置 || !档案) {
        return;
    }
    /* 档案是会话级覆盖：空字段沿用当前顶层配置，尤其是 API Key。 */
    if (档案->提供者名称 && *档案->提供者名称) {
        设置字符串(&配置->提供者名称, 档案->提供者名称);
    }
    if (档案->基础地址 && *档案->基础地址) {
        设置字符串(&配置->基础地址, 档案->基础地址);
    }
    if (档案->模型 && *档案->模型) {
        设置字符串(&配置->模型, 档案->模型);
    }
    if (档案->接口密钥 && *档案->接口密钥) {
        设置字符串(&配置->接口密钥, 档案->接口密钥);
    }
    if (档案->上下文窗口 > 0) {
        配置->上下文窗口 = 档案->上下文窗口;
    }
    if (档案->最大令牌 > 0) {
        配置->最大令牌 = 档案->最大令牌;
    }
    设置字符串(&配置->思考强度,
               档案->思考强度 ? 档案->思考强度 : "auto");
    设置字符串(&配置->当前模型档案,
               档案->名称 ? 档案->名称 : "默认");
}

void 初始化配置(ag_config *配置)
{
    if (!配置) {
        return;
    }
    memset(配置, 0, sizeof(*配置));
}

void 释放配置(ag_config *配置)
{
    if (!配置) {
        return;
    }
    free(配置->基础地址);
    free(配置->接口密钥);
    free(配置->模型);
    free(配置->系统提示);
    free(配置->证书包);
    free(配置->提供者名称);
    free(配置->代理循环名称);
    free(配置->会话名称);
    free(配置->工作模式);
    free(配置->思考强度);
    for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
        释放模型档案(&配置->模型档案[索引]);
    }
    free(配置->模型档案);
    free(配置->当前模型档案);
    释放字符串数组(配置->禁用插件, 配置->禁用插件数量);
    释放字符串数组(配置->禁用界面插件, 配置->禁用界面插件数量);
    memset(配置, 0, sizeof(*配置));
}

void 配置默认值(ag_config *配置)
{
    if (!配置) {
        return;
    }
    释放配置(配置);
    配置->基础地址 = 复制文本("");
    配置->接口密钥 = 复制文本("");
    配置->模型 = 复制文本("");
    配置->系统提示 = 复制文本("");
    配置->证书包 = 复制文本("");
    配置->提供者名称 = 复制文本("");
    配置->代理循环名称 = 复制文本("");
    配置->会话名称 = 复制文本("");
    配置->工作模式 = 复制文本("auto");
    配置->思考强度 = 复制文本("auto");
    配置->最大令牌 = 4096;
    配置->上下文窗口 = 0;
    配置->温度 = 0.3;
    新增模型档案(配置, "默认", NULL);
}

static void 填充产品默认字符串(char **目标, const char *默认值)
{
    if (!目标 || (*目标 && **目标)) {
        return;
    }
    char *副本 = 复制文本(默认值);
    if (!副本) {
        return;
    }
    free(*目标);
    *目标 = 副本;
}

void 配置产品默认值(ag_config *配置)
{
    if (!配置) {
        return;
    }
    填充产品默认字符串(&配置->基础地址, "https://api.deepseek.com/v1");
    填充产品默认字符串(&配置->模型, "deepseek-chat");
    填充产品默认字符串(&配置->提供者名称, "openai");
    填充产品默认字符串(&配置->代理循环名称, "react");
    填充产品默认字符串(&配置->会话名称, "jsonl");

    for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
        ag_model_profile *档案 = &配置->模型档案[索引];
        bool 空档案 = (!档案->提供者名称 || !*档案->提供者名称) &&
                      (!档案->基础地址 || !*档案->基础地址) &&
                      (!档案->模型 || !*档案->模型);
        if (!空档案) {
            continue;
        }
        填充产品默认字符串(&档案->提供者名称, "openai");
        填充产品默认字符串(&档案->基础地址,
                            "https://api.deepseek.com/v1");
        填充产品默认字符串(&档案->模型, "deepseek-chat");
    }
}

ag_config *复制配置(const ag_config *配置)
{
    if (!配置) {
        return NULL;
    }
    ag_config *副本 = 分配清零内存(1, sizeof(*副本));
    if (!副本) {
        return NULL;
    }
    副本->基础地址 = 复制或空(配置->基础地址);
    副本->接口密钥 = 复制或空(配置->接口密钥);
    副本->模型 = 复制或空(配置->模型);
    副本->系统提示 = 复制或空(配置->系统提示);
    副本->证书包 = 复制或空(配置->证书包);
    副本->提供者名称 = 复制或空(配置->提供者名称);
    副本->代理循环名称 = 复制或空(配置->代理循环名称);
    副本->会话名称 = 复制或空(配置->会话名称);
    副本->工作模式 = 复制或空(配置->工作模式);
    副本->思考强度 = 复制或空(配置->思考强度);
    副本->最大令牌 = 配置->最大令牌;
    副本->上下文窗口 = 配置->上下文窗口;
    副本->温度 = 配置->温度;
    副本->当前模型档案 = 复制或空(配置->当前模型档案);
    if (配置->模型档案数量 > 0) {
        副本->模型档案 = 分配清零内存(配置->模型档案数量,
                                      sizeof(*副本->模型档案));
        if (!副本->模型档案) {
            释放配置(副本);
            free(副本);
            return NULL;
        }
        副本->模型档案容量 = 配置->模型档案数量;
        for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
            副本->模型档案数量 = 索引 + 1;
            if (!复制模型档案(&副本->模型档案[索引],
                               &配置->模型档案[索引])) {
                释放配置(副本);
                free(副本);
                return NULL;
            }
        }
    }
    if (!复制字符串数组(&副本->禁用插件, &副本->禁用插件数量,
                         配置->禁用插件, 配置->禁用插件数量) ||
        !复制字符串数组(&副本->禁用界面插件, &副本->禁用界面插件数量,
                         配置->禁用界面插件, 配置->禁用界面插件数量)) {
        释放配置(副本);
        free(副本);
        return NULL;
    }
    if (!副本->基础地址 || !副本->接口密钥 || !副本->模型 || !副本->系统提示 ||
        !副本->证书包 ||
        !副本->提供者名称 || !副本->代理循环名称 || !副本->会话名称 ||
        !副本->工作模式 || !副本->思考强度 ||
        (配置->当前模型档案 && !副本->当前模型档案)) {
        释放配置(副本);
        free(副本);
        return NULL;
    }
    return 副本;
}

const ag_model_profile *取当前模型档案(const ag_config *配置)
{
    if (!配置 || 配置->模型档案数量 == 0) {
        return NULL;
    }
    if (配置->当前模型档案) {
        for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
            const ag_model_profile *档案 = &配置->模型档案[索引];
            if (档案->名称 &&
                strcmp(档案->名称, 配置->当前模型档案) == 0) {
                return 档案;
            }
        }
    }
    return &配置->模型档案[0];
}

const ag_model_profile *按名称取模型档案(const ag_config *配置,
                                          const char *名称)
{
    if (!配置 || !名称 || !*名称) {
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
        const ag_model_profile *档案 = &配置->模型档案[索引];
        if (档案->名称 && strcmp(档案->名称, 名称) == 0) {
            return 档案;
        }
    }
    return NULL;
}

void 同步当前模型档案(ag_config *配置)
{
    if (!配置) {
        return;
    }
    if (配置->模型档案数量 == 0) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
        ag_model_profile *档案 = &配置->模型档案[索引];
        if ((配置->当前模型档案 && 档案->名称 &&
             strcmp(档案->名称, 配置->当前模型档案) == 0) ||
            (!配置->当前模型档案 && 索引 == 0)) {
            从活动配置填充档案(配置, 档案);
            if (!配置->当前模型档案) {
                设置字符串(&配置->当前模型档案, 档案->名称);
            }
            return;
        }
    }
}

int 应用模型档案(ag_config *配置, const ag_model_profile *档案,
                 ag_error *错误)
{
    if (!配置 || !档案) {
        设置错误(错误, AG_ERR_INVALID, "invalid model profile");
        return AG_ERR_INVALID;
    }
    /* 会话级覆盖只替换档案里真正提供的字段；空字段沿用当前顶层配置，
     * 避免旧档案或测试配置丢掉 API Key/地址。 */
    if (档案->提供者名称 && *档案->提供者名称) {
        设置字符串(&配置->提供者名称, 档案->提供者名称);
    }
    if (档案->基础地址 && *档案->基础地址) {
        设置字符串(&配置->基础地址, 档案->基础地址);
    }
    if (档案->模型 && *档案->模型) {
        设置字符串(&配置->模型, 档案->模型);
    }
    if (档案->接口密钥 && *档案->接口密钥) {
        设置字符串(&配置->接口密钥, 档案->接口密钥);
    }
    if (档案->上下文窗口 > 0) {
        配置->上下文窗口 = 档案->上下文窗口;
    }
    if (档案->最大令牌 > 0) {
        配置->最大令牌 = 档案->最大令牌;
    }
    if (档案->思考强度 && *档案->思考强度) {
        设置字符串(&配置->思考强度, 档案->思考强度);
    }
    设置字符串(&配置->当前模型档案,
               档案->名称 ? 档案->名称 : "默认");
    return AG_OK;
}

int 选择模型档案(ag_config *配置, size_t 序号, ag_error *错误)
{
    if (!配置 || 序号 >= 配置->模型档案数量) {
        设置错误(错误, AG_ERR_INVALID, "模型档案不存在");
        return AG_ERR_INVALID;
    }
    从档案填充活动配置(配置, &配置->模型档案[序号]);
    return AG_OK;
}

int 新增模型档案(ag_config *配置, const char *名称, ag_error *错误)
{
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "invalid config");
        return AG_ERR_INVALID;
    }
    char 自动名称[64];
    const char *目标名称 = 名称 && *名称 ? 名称 : NULL;
    if (!目标名称) {
        if (!生成档案名称(配置, 自动名称, sizeof(自动名称))) {
            设置错误(错误, AG_ERR_NOMEM, "无法生成模型档案名称");
            return AG_ERR_NOMEM;
        }
        目标名称 = 自动名称;
    }
    if (档案名称存在(配置, 目标名称, (size_t)-1)) {
        设置错误(错误, AG_ERR_INVALID, "模型档案名称已存在：%s",
                 目标名称);
        return AG_ERR_INVALID;
    }
    ag_model_profile *档案 = 追加空档案(配置);
    if (!档案) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    设置字符串(&档案->名称, 目标名称);
    从活动配置填充档案(配置, 档案);
    if (!档案->名称 || !档案->提供者名称 || !档案->基础地址 ||
        !档案->模型 || !档案->接口密钥) {
        释放模型档案(档案);
        配置->模型档案数量--;
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    设置字符串(&配置->当前模型档案, 档案->名称);
    return AG_OK;
}

int 删除模型档案(ag_config *配置, size_t 序号, ag_error *错误)
{
    if (!配置 || 序号 >= 配置->模型档案数量) {
        设置错误(错误, AG_ERR_INVALID, "模型档案不存在");
        return AG_ERR_INVALID;
    }
    if (配置->模型档案数量 <= 1) {
        设置错误(错误, AG_ERR_INVALID, "至少保留一个模型档案");
        return AG_ERR_INVALID;
    }
    const char *当前 =
        配置->当前模型档案 && *配置->当前模型档案
            ? 配置->当前模型档案
            : NULL;
    bool 删除当前 =
        !当前 || (配置->模型档案[序号].名称 &&
                   strcmp(当前, 配置->模型档案[序号].名称) == 0);
    释放模型档案(&配置->模型档案[序号]);
    for (size_t 索引 = 序号 + 1; 索引 < 配置->模型档案数量; 索引++) {
        配置->模型档案[索引 - 1] = 配置->模型档案[索引];
    }
    配置->模型档案数量--;
    if (!删除当前) {
        /* 删除非当前档案不能改写顶层 provider/model/api_key。 */
        return AG_OK;
    }
    size_t 新序号 = 序号 < 配置->模型档案数量
                        ? 序号
                        : 配置->模型档案数量 - 1;
    从档案填充活动配置(配置, &配置->模型档案[新序号]);
    return AG_OK;
}

int 重命名当前模型档案(ag_config *配置, const char *名称,
                       ag_error *错误)
{
    if (!配置 || !名称 || !*名称) {
        设置错误(错误, AG_ERR_INVALID, "模型档案名称不能为空");
        return AG_ERR_INVALID;
    }
    if (配置->模型档案数量 == 0) {
        设置错误(错误, AG_ERR_INVALID, "没有可重命名的模型档案");
        return AG_ERR_INVALID;
    }
    size_t 当前序号 = 0;
    for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
        if ((配置->当前模型档案 &&
             配置->模型档案[索引].名称 &&
             strcmp(配置->模型档案[索引].名称,
                    配置->当前模型档案) == 0) ||
            (!配置->当前模型档案 && 索引 == 0)) {
            当前序号 = 索引;
            break;
        }
    }
    if (档案名称存在(配置, 名称, 当前序号)) {
        设置错误(错误, AG_ERR_INVALID, "模型档案名称已存在：%s", 名称);
        return AG_ERR_INVALID;
    }
    设置字符串(&配置->模型档案[当前序号].名称, 名称);
    设置字符串(&配置->当前模型档案, 名称);
    return AG_OK;
}

bool 配置插件已禁用(const ag_config *配置, const char *标识, bool 界面)
{
    if (!配置 || !标识 || !*标识) {
        return false;
    }
    char *const *列表 = 界面 ? 配置->禁用界面插件 : 配置->禁用插件;
    size_t 数量 = 界面 ? 配置->禁用界面插件数量 : 配置->禁用插件数量;
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        if (列表[索引] && strcmp(列表[索引], 标识) == 0) {
            return true;
        }
    }
    return false;
}

int 配置设置插件禁用(ag_config *配置, const char *标识, bool 界面,
                     bool 禁用, ag_error *错误)
{
    if (!配置 || !标识 || !*标识) {
        设置错误(错误, AG_ERR_INVALID, "插件标识不能为空");
        return AG_ERR_INVALID;
    }
    char ***列表 = 界面 ? &配置->禁用界面插件 : &配置->禁用插件;
    size_t *数量 = 界面 ? &配置->禁用界面插件数量 : &配置->禁用插件数量;
    size_t 位置 = *数量;
    for (size_t 索引 = 0; 索引 < *数量; 索引++) {
        if ((*列表)[索引] && strcmp((*列表)[索引], 标识) == 0) {
            位置 = 索引;
            break;
        }
    }
    if (禁用) {
        if (位置 < *数量) {
            return AG_OK;
        }
        char **新列表 = 重新分配内存(*列表, (*数量 + 1) * sizeof(*新列表));
        if (!新列表) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        *列表 = 新列表;
        char *副本 = 复制文本(标识);
        if (!副本) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        (*列表)[(*数量)++] = 副本;
        return AG_OK;
    }
    if (位置 >= *数量) {
        return AG_OK;
    }
    free((*列表)[位置]);
    for (size_t 索引 = 位置 + 1; 索引 < *数量; 索引++) {
        (*列表)[索引 - 1] = (*列表)[索引];
    }
    (*数量)--;
    if (*数量 == 0) {
        free(*列表);
        *列表 = NULL;
    }
    return AG_OK;
}

int 配置设置插件禁用列表(ag_config *配置, const char *文本,
                         ag_error *错误)
{
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "invalid config");
        return AG_ERR_INVALID;
    }
    释放字符串数组(配置->禁用插件, 配置->禁用插件数量);
    配置->禁用插件 = NULL;
    配置->禁用插件数量 = 0;
    释放字符串数组(配置->禁用界面插件, 配置->禁用界面插件数量);
    配置->禁用界面插件 = NULL;
    配置->禁用界面插件数量 = 0;
    if (!文本 || !*文本) {
        return AG_OK;
    }

    char 标识[256];
    size_t 写入 = 0;
    for (size_t 位置 = 0;; 位置++) {
        char 字符 = 文本[位置];
        bool 分隔 = 字符 == '\0' || 字符 == ',' || 字符 == '\n' ||
                    字符 == '\r' || 字符 == ' ' || 字符 == '\t';
        if (!分隔) {
            if (写入 + 1 < sizeof(标识)) {
                标识[写入++] = 字符;
            }
            continue;
        }
        标识[写入] = '\0';
        if (写入 > 0) {
            bool 界面 = 写入 > 3 && strncmp(标识, "ui:", 3) == 0;
            const char *名称 = 界面 ? 标识 + 3 : 标识;
            if (*名称) {
                int 结果码 = 配置设置插件禁用(配置, 名称, 界面, true,
                                             错误);
                if (结果码 != AG_OK) {
                    return 结果码;
                }
            }
        }
        写入 = 0;
        if (字符 == '\0') {
            break;
        }
    }
    return AG_OK;
}

static const char *取JSON字符串(yyjson_val *对象, const char *键, const char *默认值)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    if (!值 || !yyjson_is_str(值)) {
        return 默认值;
    }
    return yyjson_get_str(值);
}

static int 取JSON整数(yyjson_val *对象, const char *键, int 默认值)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    if (!值 || !yyjson_is_int(值)) {
        return 默认值;
    }
    int64_t 数量 = yyjson_get_sint(值);
    if (数量 < -1000000 || 数量 > 1000000) {
        return 默认值;
    }
    return (int)数量;
}

static double 取JSON小数(yyjson_val *对象, const char *键, double 默认值)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    if (!值 || !yyjson_is_num(值)) {
        return 默认值;
    }
    double 数值 = yyjson_get_real(值);
    if (!(数值 >= -1e6 && 数值 <= 1e6)) {
        return 默认值;
    }
    return 数值;
}

/* 解析已读取的配置文档；负责释放 文档 和 缓冲。 */
static int 应用配置文档(ag_config *配置, yyjson_doc *文档, ag_buf *缓冲,
                        ag_error *错误)
{
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (!yyjson_is_obj(根)) {
        设置错误(错误, AG_ERR_INVALID, "config root must be an object");
        yyjson_doc_free(文档);
        释放缓冲(缓冲);
        return AG_ERR_INVALID;
    }

    设置字符串(&配置->基础地址, 取JSON字符串(根, "base_url", NULL));
    设置字符串(&配置->接口密钥, 取JSON字符串(根, "api_key", NULL));
    设置字符串(&配置->模型, 取JSON字符串(根, "model", NULL));
    设置字符串(&配置->系统提示, 取JSON字符串(根, "system_prompt", NULL));
    设置字符串(&配置->证书包, 取JSON字符串(根, "ca_bundle", NULL));
    设置字符串(&配置->提供者名称, 取JSON字符串(根, "provider", NULL));
    设置字符串(&配置->代理循环名称, 取JSON字符串(根, "agent_loop", NULL));
    设置字符串(&配置->会话名称, 取JSON字符串(根, "session", NULL));
    设置字符串(&配置->工作模式, 取JSON字符串(根, "work_mode", NULL));
    设置字符串(&配置->思考强度, 取JSON字符串(根, "reasoning_effort", NULL));

    int 令牌数 = 取JSON整数(根, "max_tokens", 配置->最大令牌);
    if (令牌数 >= 64 && 令牌数 <= 131072) {
        配置->最大令牌 = 令牌数;
    }
    int 窗口 = 取JSON整数(根, "context_window", 配置->上下文窗口);
    if (窗口 >= 0 && 窗口 <= 10000000) {
        配置->上下文窗口 = 窗口;
    }
    double 温度 = 取JSON小数(根, "temperature", 配置->温度);
    if (温度 >= 0.0 && 温度 <= 2.0) {
        配置->温度 = 温度;
    }

    if (!配置->基础地址) {
        配置->基础地址 = 复制文本("");
    }
    if (!配置->接口密钥) {
        配置->接口密钥 = 复制文本("");
    }
    if (!配置->模型) {
        配置->模型 = 复制文本("");
    }
    if (!配置->系统提示) {
        配置->系统提示 = 复制文本("");
    }
    if (!配置->证书包) {
        配置->证书包 = 复制文本("");
    }
    if (!配置->提供者名称) {
        配置->提供者名称 = 复制文本("");
    }
    if (!配置->代理循环名称) {
        配置->代理循环名称 = 复制文本("");
    }
    if (!配置->会话名称) {
        配置->会话名称 = 复制文本("");
    }
    if (!配置->工作模式) {
        配置->工作模式 = 复制文本("auto");
    }
    if (!配置->思考强度) {
        配置->思考强度 = 复制文本("auto");
    }

    for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
        释放模型档案(&配置->模型档案[索引]);
    }
    配置->模型档案数量 = 0;
    free(配置->当前模型档案);
    配置->当前模型档案 = NULL;

    yyjson_val *档案列表 = yyjson_obj_get(根, "profiles");
    if (yyjson_is_arr(档案列表)) {
        size_t 数量 = yyjson_arr_size(档案列表);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_val *条目 = yyjson_arr_get(档案列表, 索引);
            if (!yyjson_is_obj(条目)) {
                continue;
            }
            ag_model_profile *档案 = 追加空档案(配置);
            if (!档案) {
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                yyjson_doc_free(文档);
                释放缓冲(缓冲);
                return AG_ERR_NOMEM;
            }
            const char *名称 = 取JSON字符串(条目, "name", NULL);
            char 自动名称[64];
            if (!名称 || !*名称 ||
                档案名称存在(配置, 名称, 配置->模型档案数量 - 1)) {
                if (!生成档案名称(配置, 自动名称, sizeof(自动名称))) {
                    释放模型档案(档案);
                    配置->模型档案数量--;
                    设置错误(错误, AG_ERR_NOMEM,
                             "无法生成模型档案名称");
                    yyjson_doc_free(文档);
                    释放缓冲(缓冲);
                    return AG_ERR_NOMEM;
                }
                名称 = 自动名称;
            }
            设置字符串(&档案->名称, 名称);
            设置字符串(&档案->提供者名称,
                       取JSON字符串(条目, "provider",
                                      配置->提供者名称));
            设置字符串(&档案->基础地址,
                       取JSON字符串(条目, "base_url",
                                      配置->基础地址));
            设置字符串(&档案->模型,
                       取JSON字符串(条目, "model", 配置->模型));
            设置字符串(&档案->接口密钥,
                       取JSON字符串(条目, "api_key",
                                   配置->接口密钥 ? 配置->接口密钥 : ""));
            设置字符串(&档案->思考强度,
                       取JSON字符串(条目, "reasoning_effort",
                                   配置->思考强度 ? 配置->思考强度 : "auto"));
            int 档案窗口 = 取JSON整数(条目, "context_window",
                                     配置->上下文窗口);
            if (档案窗口 >= 0 && 档案窗口 <= 10000000) {
                档案->上下文窗口 = 档案窗口;
            }
            int 档案令牌 = 取JSON整数(条目, "max_tokens",
                                     配置->最大令牌);
            if (档案令牌 >= 64 && 档案令牌 <= 131072) {
                档案->最大令牌 = 档案令牌;
            } else {
                档案->最大令牌 = 配置->最大令牌;
            }
            if (!档案->名称 || !档案->提供者名称 || !档案->基础地址 ||
                !档案->模型 || !档案->接口密钥) {
                释放模型档案(档案);
                配置->模型档案数量--;
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                yyjson_doc_free(文档);
                释放缓冲(缓冲);
                return AG_ERR_NOMEM;
            }
        }
    }

    if (配置->模型档案数量 == 0) {
        if (新增模型档案(配置, "默认", 错误) != AG_OK) {
            yyjson_doc_free(文档);
            释放缓冲(缓冲);
            return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_NOMEM;
        }
    } else {
        const char *当前名称 = 取JSON字符串(根, "current_profile", NULL);
        size_t 选择序号 = 0;
        if (当前名称) {
            for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
                if (配置->模型档案[索引].名称 &&
                    strcmp(配置->模型档案[索引].名称, 当前名称) == 0) {
                    选择序号 = 索引;
                    break;
                }
            }
        }
        int 选择结果 = 选择模型档案(配置, 选择序号, 错误);
        if (选择结果 != AG_OK) {
            yyjson_doc_free(文档);
            释放缓冲(缓冲);
            return 选择结果;
        }
    }

    释放字符串数组(配置->禁用插件, 配置->禁用插件数量);
    配置->禁用插件 = NULL;
    配置->禁用插件数量 = 0;
    释放字符串数组(配置->禁用界面插件, 配置->禁用界面插件数量);
    配置->禁用界面插件 = NULL;
    配置->禁用界面插件数量 = 0;
    const char *数组键[] = {"disabled_plugins", "disabled_ui_plugins"};
    for (size_t 组 = 0; 组 < 2; 组++) {
        yyjson_val *列表 = yyjson_obj_get(根, 数组键[组]);
        if (!yyjson_is_arr(列表)) {
            continue;
        }
        size_t 数量 = yyjson_arr_size(列表);
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            yyjson_val *项 = yyjson_arr_get(列表, 索引);
            if (!yyjson_is_str(项)) {
                continue;
            }
            const char *标识 = yyjson_get_str(项);
            if (配置设置插件禁用(配置, 标识, 组 == 1, true, 错误) !=
                AG_OK) {
                yyjson_doc_free(文档);
                释放缓冲(缓冲);
                return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_NOMEM;
            }
        }
    }

    yyjson_doc_free(文档);
    释放缓冲(缓冲);
    return AG_OK;
}

int 加载配置(ag_config *配置, const char *路径, ag_error *错误)
{
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "invalid config");
        return AG_ERR_INVALID;
    }
    if (!路径 || access(路径, R_OK) != 0) {
        return AG_OK;
    }
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    if (!文件读取(路径, &缓冲, 1024 * 1024, 错误)) {
        释放缓冲(&缓冲);
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    if (缓冲.长度 == 0) {
        释放缓冲(&缓冲);
        return AG_OK;
    }
    yyjson_doc *文档 = yyjson_read(缓冲.数据, 缓冲.长度, 0);
    if (!文档) {
        设置错误(错误, AG_ERR_INVALID, "invalid JSON in %s", 路径);
        释放缓冲(&缓冲);
        return AG_ERR_INVALID;
    }
    return 应用配置文档(配置, 文档, &缓冲, 错误);
}

int 解析配置文本(ag_config *配置, const char *文本, size_t 长度,
                  ag_error *错误)
{
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "invalid config");
        return AG_ERR_INVALID;
    }
    if (!文本 || 长度 == 0) {
        return AG_OK;
    }
    yyjson_doc *文档 = yyjson_read(文本, 长度, 0);
    if (!文档) {
        设置错误(错误, AG_ERR_INVALID, "invalid config JSON");
        return AG_ERR_INVALID;
    }
    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    if (!缓冲追加(&缓冲, 文本, 长度)) {
        yyjson_doc_free(文档);
        释放缓冲(&缓冲);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    return 应用配置文档(配置, 文档, &缓冲, 错误);
}

char *序列化配置(const ag_config *配置, ag_error *错误)
{
    if (!配置) {
        设置错误(错误, AG_ERR_INVALID, "invalid config");
        return NULL;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);

    yyjson_mut_obj_add_str(文档, 根, "base_url", 配置->基础地址 ? 配置->基础地址 : "");
    yyjson_mut_obj_add_str(文档, 根, "api_key", 配置->接口密钥 ? 配置->接口密钥 : "");
    yyjson_mut_obj_add_str(文档, 根, "model", 配置->模型 ? 配置->模型 : "");
    yyjson_mut_obj_add_str(文档, 根, "system_prompt",
                           配置->系统提示 ? 配置->系统提示 : "");
    yyjson_mut_obj_add_str(文档, 根, "ca_bundle", 配置->证书包 ? 配置->证书包 : "");
    yyjson_mut_obj_add_str(文档, 根, "provider",
                           配置->提供者名称 ? 配置->提供者名称 : "");
    yyjson_mut_obj_add_str(文档, 根, "agent_loop",
                           配置->代理循环名称 ? 配置->代理循环名称 : "");
    yyjson_mut_obj_add_str(文档, 根, "session",
                           配置->会话名称 ? 配置->会话名称 : "");
    yyjson_mut_obj_add_str(文档, 根, "work_mode",
                           配置->工作模式 ? 配置->工作模式 : "auto");
    yyjson_mut_obj_add_str(文档, 根, "reasoning_effort",
                           配置->思考强度 ? 配置->思考强度 : "auto");
    yyjson_mut_obj_add_int(文档, 根, "max_tokens", 配置->最大令牌);
    yyjson_mut_obj_add_int(文档, 根, "context_window", 配置->上下文窗口);
    yyjson_mut_obj_add_real(文档, 根, "temperature", 配置->温度);

    if (配置->模型档案数量 > 0) {
        yyjson_mut_val *档案数组 = yyjson_mut_arr(文档);
        for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
            const ag_model_profile *档案 = &配置->模型档案[索引];
            bool 当前 = 档案->名称 && 配置->当前模型档案 &&
                        strcmp(档案->名称, 配置->当前模型档案) == 0;
            yyjson_mut_val *条目 = yyjson_mut_arr_add_obj(文档, 档案数组);
            if (!条目) {
                continue;
            }
            yyjson_mut_obj_add_str(文档, 条目, "name",
                                   档案->名称 ? 档案->名称 : "");
            yyjson_mut_obj_add_str(
                文档, 条目, "provider",
                当前 ? (配置->提供者名称 ? 配置->提供者名称 : "")
                     : (档案->提供者名称 ? 档案->提供者名称 : ""));
            yyjson_mut_obj_add_str(
                文档, 条目, "base_url",
                当前 ? (配置->基础地址 ? 配置->基础地址 : "")
                     : (档案->基础地址 ? 档案->基础地址 : ""));
            yyjson_mut_obj_add_str(
                文档, 条目, "model",
                当前 ? (配置->模型 ? 配置->模型 : "")
                     : (档案->模型 ? 档案->模型 : ""));
            yyjson_mut_obj_add_str(
                文档, 条目, "api_key",
                当前 ? (配置->接口密钥 ? 配置->接口密钥 : "")
                     : (档案->接口密钥 ? 档案->接口密钥 : ""));
            yyjson_mut_obj_add_int(
                文档, 条目, "context_window",
                当前 ? 配置->上下文窗口 : 档案->上下文窗口);
            yyjson_mut_obj_add_int(
                文档, 条目, "max_tokens",
                当前 ? 配置->最大令牌 : 档案->最大令牌);
            yyjson_mut_obj_add_str(
                文档, 条目, "reasoning_effort",
                当前 ? (配置->思考强度 ? 配置->思考强度 : "auto")
                     : (档案->思考强度 ? 档案->思考强度 : "auto"));
        }
        yyjson_mut_obj_add_val(文档, 根, "profiles", 档案数组);
        const char *当前名称 = 配置->当前模型档案;
        if (!当前名称 && 配置->模型档案[0].名称) {
            当前名称 = 配置->模型档案[0].名称;
        }
        yyjson_mut_obj_add_str(文档, 根, "current_profile",
                               当前名称 ? 当前名称 : "");
    }

    yyjson_mut_val *禁用数组 = yyjson_mut_arr(文档);
    for (size_t 索引 = 0; 索引 < 配置->禁用插件数量; 索引++) {
        yyjson_mut_arr_add_str(文档, 禁用数组,
                               配置->禁用插件[索引]
                                   ? 配置->禁用插件[索引] : "");
    }
    yyjson_mut_obj_add_val(文档, 根, "disabled_plugins", 禁用数组);
    yyjson_mut_val *禁用界面数组 = yyjson_mut_arr(文档);
    for (size_t 索引 = 0; 索引 < 配置->禁用界面插件数量; 索引++) {
        yyjson_mut_arr_add_str(文档, 禁用界面数组,
                               配置->禁用界面插件[索引]
                                   ? 配置->禁用界面插件[索引] : "");
    }
    yyjson_mut_obj_add_val(文档, 根, "disabled_ui_plugins", 禁用界面数组);

    yyjson_write_err 写入错误;
    char *JSON = yyjson_mut_write_opts(
        文档, YYJSON_WRITE_PRETTY | YYJSON_WRITE_NEWLINE_AT_END, NULL, NULL,
        &写入错误);
    if (!JSON) {
        设置错误(错误, AG_ERR_INVALID, "cannot serialize config: %s",
                     写入错误.msg);
    }
    yyjson_mut_doc_free(文档);
    return JSON;
}

int 保存配置(const ag_config *配置, const char *路径, ag_error *错误)
{
    if (!配置 || !路径) {
        设置错误(错误, AG_ERR_INVALID, "invalid config save request");
        return AG_ERR_INVALID;
    }
    char *JSON = 序列化配置(配置, 错误);
    if (!JSON) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    bool 成功 = 原子写文件(路径, JSON, strlen(JSON), 错误);
    free(JSON);
    return 成功 ? AG_OK : (错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO);
}

static void 环境覆盖(char **目标, const char *名称)
{
    const char *值 = getenv(名称);
    if (值 && *值) {
        设置字符串(目标, 值);
    }
}

void 应用配置环境(ag_config *配置)
{
    if (!配置) {
        return;
    }
    环境覆盖(&配置->基础地址, "AGENT_BASE_URL");
    环境覆盖(&配置->模型, "AGENT_MODEL");
    环境覆盖(&配置->证书包, "AGENT_CA_BUNDLE");
    const char *键 = getenv("AGENT_API_KEY");
    if (!键 || !*键) 键 = getenv("DEEPSEEK_API_KEY");
    if (!键 || !*键) 键 = getenv("OPENAI_API_KEY");
    if (键 && *键) {
        设置字符串(&配置->接口密钥, 键);
    }
}

/* 插件 ID 依赖是 SDK 契约，不属于进程配置服务实现。 */
const char *const 代理配置依赖[] = {"agent.config", NULL};
