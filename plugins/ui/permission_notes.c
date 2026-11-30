#include "ui_plugin.h"

#include <string.h>

static const char *授权提示(ui_context *上下文, const char *工具名,
                           const char *参数)
{
    (void)上下文;
    (void)参数;
    if (!工具名) {
        return NULL;
    }
    if (strcmp(工具名, "shell_run") == 0) {
        return "Shell 命令会以应用身份执行，请确认命令可信。";
    }
    if (strcmp(工具名, "fs_write") == 0) {
        return "写入操作会修改工作区文件。";
    }
    return NULL;
}

static const ui_permission_note 提示 = {
    .标识 = "ui.permission_notes",
    .文本 = 授权提示,
};

static int 应用授权提示(ui_context *上下文, ag_error *错误)
{
    return 添加上下文授权提示(上下文, &提示, 错误);
}

const ui_plugin_v1 ag_ui_plugin_permission_notes = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.permission_notes",
    .名称 = "授权提示",
    .版本 = "1.0.0",
    .描述 = "为高风险工具增加授权提示。",
    .应用 = 应用授权提示,
};
