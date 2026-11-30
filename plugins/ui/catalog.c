#include "ui_plugin.h"

extern const ui_plugin_v1 ag_ui_plugin_provider_settings;
extern const ui_plugin_v1 ag_ui_plugin_plugin_settings;
extern const ui_plugin_v1 ag_ui_plugin_workspace_settings;
extern const ui_plugin_v1 ag_ui_plugin_chat_renderer;
extern const ui_plugin_v1 ag_ui_plugin_composer_prompt;
extern const ui_plugin_v1 ag_ui_plugin_composer_context;
extern const ui_plugin_v1 ag_ui_plugin_composer_copy;
extern const ui_plugin_v1 ag_ui_plugin_composer_panel;
extern const ui_plugin_v1 ag_ui_plugin_permission_notes;
extern const ui_plugin_v1 ag_ui_plugin_permission_panel;

int 加载内置界面插件(ui_plugin_host *宿主, const ag_config *配置,
                      ag_error *错误)
{
    const ui_plugin_v1 *插件列表[] = {
        &ag_ui_plugin_provider_settings,
        &ag_ui_plugin_plugin_settings,
        &ag_ui_plugin_workspace_settings,
        &ag_ui_plugin_chat_renderer,
        &ag_ui_plugin_composer_context,
        &ag_ui_plugin_composer_prompt,
        &ag_ui_plugin_composer_copy,
        &ag_ui_plugin_composer_panel,
        &ag_ui_plugin_permission_notes,
        &ag_ui_plugin_permission_panel,
    };
    for (size_t 索引 = 0; 索引 < sizeof(插件列表) / sizeof(插件列表[0]);
         索引++) {
        const ui_plugin_v1 *插件 = 插件列表[索引];
        if (配置 && 插件 && 插件->标识 &&
            配置插件已禁用(配置, 插件->标识, true)) {
            continue;
        }
        int 结果码 = 加载界面插件(宿主, 插件, 错误);
        if (结果码 != AG_OK) {
            return 结果码;
        }
    }
    return AG_OK;
}
