#include "ui_plugin.h"

#include "插件宿主/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char 禁用文本[1536];

static const char *读取禁用列表(ui_context *上下文)
{
    const ag_config *配置 = 取界面配置(上下文);
    if (!配置) {
        return "";
    }
    size_t 写入 = 0;
    禁用文本[0] = '\0';
    for (size_t 组 = 0; 组 < 2; 组++) {
        char *const *列表 = 组 ? 配置->禁用界面插件 : 配置->禁用插件;
        size_t 数量 = 组 ? 配置->禁用界面插件数量 : 配置->禁用插件数量;
        for (size_t 索引 = 0; 索引 < 数量; 索引++) {
            if (!列表[索引] || !*列表[索引]) {
                continue;
            }
            if (写入 > 0 && 写入 + 2 < sizeof(禁用文本)) {
                memcpy(禁用文本 + 写入, ", ", 2);
                写入 += 2;
            }
            if (组 && 写入 + 3 < sizeof(禁用文本)) {
                memcpy(禁用文本 + 写入, "ui:", 3);
                写入 += 3;
            }
            size_t 长度 = strlen(列表[索引]);
            if (写入 + 长度 + 1 >= sizeof(禁用文本)) {
                长度 = sizeof(禁用文本) - 写入 - 1;
            }
            memcpy(禁用文本 + 写入, 列表[索引], 长度);
            写入 += 长度;
            禁用文本[写入] = '\0';
        }
    }
    return 禁用文本;
}

static int 写入禁用列表(ui_context *上下文, const char *文本,
                        ag_error *错误)
{
    const ag_config *当前 = 取界面配置(上下文);
    ag_config *配置 = 复制配置(当前);
    if (!配置) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    int 结果码 = 配置设置插件禁用列表(配置, 文本, 错误);
    if (结果码 == AG_OK) {
        结果码 = 应用界面配置(上下文, 配置, 错误);
    }
    释放配置(配置);
    free(配置);
    return 结果码;
}

static const ui_setting_item 插件项目[] = {
    {
        .标题 = "禁用插件（逗号分隔，重启生效）",
        .占位 = "tools.shell, ui:ui.composer_panel",
        .类型 = UI_SETTING_TEXT,
        .读取文本 = 读取禁用列表,
        .写入文本 = 写入禁用列表,
    },
};

static const ui_settings_section 插件分组 = {
    .标题 = "插件",
    .项目 = 插件项目,
    .项目数量 = sizeof(插件项目) / sizeof(插件项目[0]),
};

static int 应用插件设置(ui_context *上下文, ag_error *错误)
{
    return 添加上下文设置分组(上下文, &插件分组, 错误);
}

const ui_plugin_v1 ag_ui_plugin_plugin_settings = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.plugin_settings",
    .名称 = "插件设置",
    .版本 = "1.0.0",
    .描述 = "查看和编辑可卸载的内置插件列表。",
    .应用 = 应用插件设置,
};
