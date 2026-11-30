#include "ui_plugin.h"

#include "agent/util_compat.h"
#include "插件宿主/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum 配置字段 {
    字段_档案名称 = 0,
    字段_提供者,
    字段_基础地址,
    字段_模型,
    字段_接口密钥,
    字段_上下文窗口,
} 配置字段;

static const char *读取字段(ui_context *上下文, 配置字段 字段)
{
    const ag_config *配置 = 取界面配置(上下文);
    if (!配置) {
        return "";
    }
    switch (字段) {
    case 字段_档案名称: {
        const ag_model_profile *档案 = 取当前模型档案(配置);
        return 档案 && 档案->名称 ? 档案->名称 : "";
    }
    case 字段_提供者:
        return 配置->提供者名称 ? 配置->提供者名称 : "";
    case 字段_基础地址:
        return 配置->基础地址 ? 配置->基础地址 : "";
    case 字段_模型:
        return 配置->模型 ? 配置->模型 : "";
    case 字段_接口密钥:
        return 配置->接口密钥 ? 配置->接口密钥 : "";
    case 字段_上下文窗口:
        break;
    }
    return "";
}

static const char *读取上下文窗口(ui_context *上下文)
{
    static char 缓冲[32];
    const ag_config *配置 = 取界面配置(上下文);
    snprintf(缓冲, sizeof(缓冲), "%d", 配置 ? 配置->上下文窗口 : 0);
    return 缓冲;
}

static int 写入字段(ui_context *上下文, 配置字段 字段, const char *文本,
                      ag_error *错误)
{
    char *值 = 复制文本(文本 ? 文本 : "");
    if (!值) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    去空白(值);

    if (字段 == 字段_基础地址 &&
        (!*值 || (!以开头(值, "https://") && !以开头(值, "http://")))) {
        设置错误(错误, AG_ERR_INVALID,
                 "接口地址必须以 https:// 或 http:// 开头");
        free(值);
        return AG_ERR_INVALID;
    }
    if (字段 == 字段_模型 && !*值) {
        设置错误(错误, AG_ERR_INVALID, "模型不能为空");
        free(值);
        return AG_ERR_INVALID;
    }
    if (字段 == 字段_提供者 && !*值) {
        设置错误(错误, AG_ERR_INVALID, "提供者不能为空");
        free(值);
        return AG_ERR_INVALID;
    }
    if (字段 == 字段_档案名称 && !*值) {
        设置错误(错误, AG_ERR_INVALID, "档案名称不能为空");
        free(值);
        return AG_ERR_INVALID;
    }

    const ag_config *当前 = 取界面配置(上下文);
    ag_config *配置 = 复制配置(当前);
    if (!配置) {
        free(值);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }

    if (字段 == 字段_档案名称) {
        int 结果码 = 重命名当前模型档案(配置, 值, 错误);
        free(值);
        if (结果码 == AG_OK) {
            结果码 = 应用界面配置(上下文, 配置, 错误);
        }
        释放配置(配置);
        free(配置);
        return 结果码;
    }
    if (字段 == 字段_上下文窗口) {
        char *结尾 = NULL;
        double 数值 = strtod(值, &结尾);
        double 倍数 = 1.0;
        if (结尾 && 结尾 != 值 && (*结尾 == 'k' || *结尾 == 'K')) {
            倍数 = 1000.0;
            结尾++;
        } else if (结尾 && 结尾 != 值 && (*结尾 == 'm' || *结尾 == 'M')) {
            倍数 = 1000000.0;
            结尾++;
        }
        double 窗口 = 数值 * 倍数;
        int 有效 = 结尾 && 结尾 != 值 && !*结尾 && 数值 >= 0.0 &&
                   窗口 <= 10000000.0;
        free(值);
        if (!有效) {
            设置错误(错误, AG_ERR_INVALID,
                     "上下文窗口请填 0、128000、128k 或 1M");
            释放配置(配置);
            free(配置);
            return AG_ERR_INVALID;
        }
        配置->上下文窗口 = (int)(窗口 + 0.5);
        int 结果码 = 应用界面配置(上下文, 配置, 错误);
        释放配置(配置);
        free(配置);
        return 结果码;
    }

    char **目标 = NULL;
    switch (字段) {
    case 字段_提供者:
        目标 = &配置->提供者名称;
        break;
    case 字段_基础地址:
        目标 = &配置->基础地址;
        break;
    case 字段_模型:
        目标 = &配置->模型;
        break;
    case 字段_接口密钥:
        目标 = &配置->接口密钥;
        break;
    case 字段_档案名称:
    case 字段_上下文窗口:
        break;
    }
    if (!目标) {
        free(值);
        释放配置(配置);
        free(配置);
        设置错误(错误, AG_ERR_INVALID, "未知配置字段");
        return AG_ERR_INVALID;
    }
    free(*目标);
    *目标 = 值;

    int 结果码 = 应用界面配置(上下文, 配置, 错误);
    释放配置(配置);
    free(配置);
    return 结果码;
}

static const char *读取基础地址(ui_context *上下文)
{
    return 读取字段(上下文, 字段_基础地址);
}

static const char *读取档案名称(ui_context *上下文)
{
    return 读取字段(上下文, 字段_档案名称);
}

static const char *读取模型(ui_context *上下文)
{
    return 读取字段(上下文, 字段_模型);
}

static const char *读取接口密钥(ui_context *上下文)
{
    return 读取字段(上下文, 字段_接口密钥);
}

static int 写入基础地址(ui_context *上下文, const char *文本, ag_error *错误)
{
    return 写入字段(上下文, 字段_基础地址, 文本, 错误);
}

static int 写入档案名称(ui_context *上下文, const char *文本, ag_error *错误)
{
    return 写入字段(上下文, 字段_档案名称, 文本, 错误);
}

static int 写入模型(ui_context *上下文, const char *文本, ag_error *错误)
{
    return 写入字段(上下文, 字段_模型, 文本, 错误);
}

static int 写入接口密钥(ui_context *上下文, const char *文本, ag_error *错误)
{
    return 写入字段(上下文, 字段_接口密钥, 文本, 错误);
}

static int 写入上下文窗口(ui_context *上下文, const char *文本,
                          ag_error *错误)
{
    return 写入字段(上下文, 字段_上下文窗口, 文本, 错误);
}

static const char *const 接口格式[] = {
    "openai",
    "anthropic",
};

static const char *const 接口格式名称[] = {
    "OpenAI 兼容",
    "Anthropic",
};

static size_t 读取格式数量(ui_context *上下文)
{
    (void)上下文;
    return sizeof(接口格式) / sizeof(接口格式[0]);
}

static const char *读取格式文本(ui_context *上下文, size_t 序号)
{
    (void)上下文;
    if (序号 >= sizeof(接口格式名称) / sizeof(接口格式名称[0])) {
        return "";
    }
    return 接口格式名称[序号];
}

static size_t 读取格式(ui_context *上下文)
{
    const ag_config *配置 = 取界面配置(上下文);
    const char *提供者 = 配置 && 配置->提供者名称
                             ? 配置->提供者名称
                             : "openai";
    if (strcmp(提供者, "anthropic") == 0 ||
        strcmp(提供者, "claude") == 0) {
        return 1;
    }
    return 0;
}

static int 写入格式(ui_context *上下文, size_t 序号, ag_error *错误)
{
    if (序号 >= sizeof(接口格式) / sizeof(接口格式[0])) {
        设置错误(错误, AG_ERR_INVALID, "未知接口格式");
        return AG_ERR_INVALID;
    }
    const ag_config *当前 = 取界面配置(上下文);
    ag_config *配置 = 复制配置(当前);
    if (!配置) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    char *提供者 = 复制文本(接口格式[序号]);
    if (!提供者) {
        释放配置(配置);
        free(配置);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    free(配置->提供者名称);
    配置->提供者名称 = 提供者;

    int 结果码 = 应用界面配置(上下文, 配置, 错误);
    释放配置(配置);
    free(配置);
    return 结果码;
}

static size_t 读取档案数量(ui_context *上下文)
{
    const ag_config *配置 = 取界面配置(上下文);
    return 配置 ? 配置->模型档案数量 : 0;
}

static const char *读取档案文本(ui_context *上下文, size_t 序号)
{
    const ag_config *配置 = 取界面配置(上下文);
    if (!配置 || 序号 >= 配置->模型档案数量) {
        return "";
    }
    const ag_model_profile *档案 = &配置->模型档案[序号];
    return 档案->名称 ? 档案->名称 : "";
}

static size_t 读取当前档案(ui_context *上下文)
{
    const ag_config *配置 = 取界面配置(上下文);
    if (!配置) {
        return 0;
    }
    const ag_model_profile *当前 = 取当前模型档案(配置);
    if (!当前) {
        return 0;
    }
    for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
        if (&配置->模型档案[索引] == 当前) {
            return 索引;
        }
    }
    return 0;
}

static int 写入当前档案(ui_context *上下文, size_t 序号, ag_error *错误)
{
    const ag_config *当前 = 取界面配置(上下文);
    ag_config *配置 = 复制配置(当前);
    if (!配置) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    int 结果码 = 选择模型档案(配置, 序号, 错误);
    if (结果码 == AG_OK) {
        结果码 = 应用界面配置(上下文, 配置, 错误);
    }
    释放配置(配置);
    free(配置);
    return 结果码;
}

static int 新建模型档案操作(ui_context *上下文, ag_error *错误)
{
    ag_config *配置 = 复制配置(取界面配置(上下文));
    if (!配置) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    int 结果码 = 新增模型档案(配置, NULL, 错误);
    if (结果码 == AG_OK) {
        结果码 = 应用界面配置(上下文, 配置, 错误);
    }
    释放配置(配置);
    free(配置);
    return 结果码;
}

static int 删除模型档案操作(ui_context *上下文, ag_error *错误)
{
    ag_config *配置 = 复制配置(取界面配置(上下文));
    if (!配置) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    int 结果码 = 删除模型档案(配置, 读取当前档案(上下文), 错误);
    if (结果码 == AG_OK) {
        结果码 = 应用界面配置(上下文, 配置, 错误);
    }
    释放配置(配置);
    free(配置);
    return 结果码;
}

static const ui_setting_item 模型项目[] = {
    {
        .标题 = "当前模型档案",
        .类型 = UI_SETTING_CHOICE,
        .选项数量 = 读取档案数量,
        .选项文本 = 读取档案文本,
        .读取选项 = 读取当前档案,
        .写入选项 = 写入当前档案,
    },
    {
        .标题 = "档案名称",
        .占位 = "默认",
        .类型 = UI_SETTING_TEXT,
        .读取文本 = 读取档案名称,
        .写入文本 = 写入档案名称,
    },
    {
        .标题 = "接口格式",
        .类型 = UI_SETTING_CHOICE,
        .选项数量 = 读取格式数量,
        .选项文本 = 读取格式文本,
        .读取选项 = 读取格式,
        .写入选项 = 写入格式,
    },
    {
        .标题 = "API 地址",
        .占位 = "https://api.deepseek.com/v1",
        .类型 = UI_SETTING_TEXT,
        .读取文本 = 读取基础地址,
        .写入文本 = 写入基础地址,
    },
    {
        .标题 = "模型",
        .占位 = "deepseek-chat",
        .类型 = UI_SETTING_TEXT,
        .读取文本 = 读取模型,
        .写入文本 = 写入模型,
    },
    {
        .标题 = "API Key",
        .占位 = "sk-…",
        .类型 = UI_SETTING_PASSWORD,
        .读取文本 = 读取接口密钥,
        .写入文本 = 写入接口密钥,
    },
    {
        .标题 = "上下文窗口",
        .说明 = "0 表示未知；例如 128000",
        .占位 = "128000",
        .类型 = UI_SETTING_TEXT,
        .读取文本 = 读取上下文窗口,
        .写入文本 = 写入上下文窗口,
    },
    {
        .标题 = "新建模型档案",
        .类型 = UI_SETTING_ACTION,
        .执行 = 新建模型档案操作,
    },
    {
        .标题 = "删除当前模型档案",
        .类型 = UI_SETTING_ACTION,
        .执行 = 删除模型档案操作,
    },
};

static const ui_settings_section 模型分组 = {
    .标题 = "模型",
    .项目 = 模型项目,
    .项目数量 = sizeof(模型项目) / sizeof(模型项目[0]),
};

static int 应用提供者设置(ui_context *上下文, ag_error *错误)
{
    return 添加上下文设置分组(上下文, &模型分组, 错误);
}

const ui_plugin_v1 ag_ui_plugin_provider_settings = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.provider_settings",
    .名称 = "Provider 设置",
    .版本 = "1.0.0",
    .描述 = "API 地址、模型和密钥设置。",
    .应用 = 应用提供者设置,
};
