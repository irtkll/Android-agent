#include "ui_plugin.h"

static bool 上下文动作可见(ui_context *上下文)
{
    const ag_config *配置 = 取界面配置(上下文);
    return 配置 && 配置->接口密钥 && *配置->接口密钥;
}

static void 上下文动作触发(ui_context *上下文)
{
    打开界面上下文选择器(上下文);
}

static const ui_composer_action 上下文动作 = {
    .标题 = "添加上下文",
    .可见 = 上下文动作可见,
    .触发 = 上下文动作触发,
};

static int 应用输入动作(ui_context *上下文, ag_error *错误)
{
    return 添加上下文输入动作(上下文, &上下文动作, 错误);
}

const ui_plugin_v1 ag_ui_plugin_composer_context = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.composer_context",
    .名称 = "上下文文件动作",
    .版本 = "1.0.0",
    .描述 = "通过系统文件选择器把文本或图片加入上下文。",
    .应用 = 应用输入动作,
};
