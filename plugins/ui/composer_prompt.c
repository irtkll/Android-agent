#include "ui_plugin.h"

static bool 总结可见(ui_context *上下文)
{
    const ag_config *配置 = 取界面配置(上下文);
    return 配置 && 配置->接口密钥 && *配置->接口密钥;
}

static void 总结触发(ui_context *上下文)
{
    设置界面输入文本(上下文, "总结当前对话和工作区状态。");
}

static const ui_composer_action 总结动作 = {
    .标题 = "总结",
    .可见 = 总结可见,
    .触发 = 总结触发,
};

static int 应用输入动作(ui_context *上下文, ag_error *错误)
{
    return 添加上下文输入动作(上下文, &总结动作, 错误);
}

const ui_plugin_v1 ag_ui_plugin_composer_prompt = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.composer_prompt",
    .名称 = "输入栏动作",
    .版本 = "1.0.0",
    .描述 = "在输入栏提供常用提示动作。",
    .应用 = 应用输入动作,
};
