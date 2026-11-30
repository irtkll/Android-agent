#include "ui_plugin.h"

static const char *读取工作区(ui_context *上下文)
{
    return 取界面工作区(上下文);
}

static const ui_setting_item 环境项目[] = {
    {
        .标题 = "工作区",
        .类型 = UI_SETTING_LABEL,
        .读取文本 = 读取工作区,
    },
};

static const ui_settings_section 环境分组 = {
    .标题 = "环境",
    .项目 = 环境项目,
    .项目数量 = sizeof(环境项目) / sizeof(环境项目[0]),
};

static int 应用环境设置(ui_context *上下文, ag_error *错误)
{
    return 添加上下文设置分组(上下文, &环境分组, 错误);
}

const ui_plugin_v1 ag_ui_plugin_workspace_settings = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.workspace_settings",
    .名称 = "工作区信息",
    .版本 = "1.0.0",
    .描述 = "展示当前工作区路径。",
    .应用 = 应用环境设置,
};
