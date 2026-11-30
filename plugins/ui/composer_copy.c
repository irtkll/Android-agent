#include "ui_plugin.h"

static bool 复制动作可见(ui_context *上下文)
{
    const ag_config *配置 = 取界面配置(上下文);
    return 配置 && 配置->接口密钥 && *配置->接口密钥;
}

static void 复制动作触发(ui_context *上下文)
{
    复制界面输入(上下文);
}

static const ui_composer_action 复制动作 = {
    .标题 = "复制",
    .可见 = 复制动作可见,
    .触发 = 复制动作触发,
};

static int 应用输入动作(ui_context *上下文, ag_error *错误)
{
    return 添加上下文输入动作(上下文, &复制动作, 错误);
}

const ui_plugin_v1 ag_ui_plugin_composer_copy = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.composer_copy",
    .名称 = "复制输入动作",
    .版本 = "1.0.0",
    .描述 = "把当前输入框文本复制到系统剪贴板。",
    .应用 = 应用输入动作,
};
