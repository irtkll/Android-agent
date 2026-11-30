#include "plugin_catalog.h"

static const ui_plugin_metadata 界面插件元数据[] = {
    {"ui.provider_settings", "Provider 设置", "1.0.0",
     "API 地址、模型和密钥设置。"},
    {"ui.plugin_settings", "插件设置", "1.0.0",
     "查看和编辑可卸载的内置插件列表。"},
    {"ui.workspace_settings", "工作区信息", "1.0.0",
     "展示当前工作区路径。"},
    {"ui.chat_renderer", "聊天渲染器", "2.0.0",
     "通过宿主绘制服务渲染 Material 风格聊天消息。"},
    {"ui.composer_context", "上下文文件动作", "1.0.0",
     "通过系统文件选择器把文本或图片加入上下文。"},
    {"ui.composer_prompt", "输入栏动作", "1.0.0",
     "在输入栏提供常用提示动作。"},
    {"ui.composer_copy", "复制输入动作", "1.0.0",
     "把当前输入框文本复制到系统剪贴板。"},
    {"ui.composer_panel", "输入面板", "1.2.0",
     "绘制输入框、模型档案、思考强度、工作模式和上下文用量。"},
    {"ui.permission_notes", "授权提示", "1.0.0",
     "为高风险工具增加授权提示。"},
    {"ui.permission_panel", "授权面板", "1.0.0",
     "完整渲染授权弹窗并处理允许/拒绝。"},
    {"ui.freetype_font", "FreeType 字体", "2.0.0",
     "提供 Roboto/中文回退字体、度量与字形栅格化。"},
};

size_t 内置界面插件元数据数量(void)
{
    return sizeof(界面插件元数据) / sizeof(界面插件元数据[0]);
}

const ui_plugin_metadata *内置界面插件元数据(size_t 序号)
{
    if (序号 >= 内置界面插件元数据数量()) {
        return NULL;
    }
    return &界面插件元数据[序号];
}
