/* frontend.android 的 UI 组件目录：纯数据 + 序列化，不依赖宿主状态。 */
#include "frontend_ui_catalog.h"

#include <yyjson.h>

static const 界面组件定义 组件列表[] = {
    {"ui.android.theme", "dev.androidagent.ThemeUiPlugin",
     "none", "Android UI 主题和视觉 token。"},
    {"ui.android.shell", "dev.androidagent.ShellUiPlugin",
     "top", "Android Toolbar 和全局入口。"},
    {"ui.android.chat", "dev.androidagent.ChatUiPlugin",
     "content", "聊天消息列表和流式渲染。"},
    {"ui.android.composer",
     "dev.androidagent.ComposerUiPlugin",
     "bottom", "输入框、附件、模型和工作模式控制。"},
    {"ui.android.usage", "dev.androidagent.UsageUiPlugin",
     "overlay", "上下文用量环和用量面板入口。"},
    {"ui.android.sessions",
     "dev.androidagent.SessionsUiPlugin",
     "none", "会话列表和项目分组。"},
    {"ui.android.trace", "dev.androidagent.TraceUiPlugin",
     "none", "运行轨迹面板。"},
    {"ui.android.jobs", "dev.androidagent.JobsUiPlugin",
     "none", "后台任务面板。"},
    {"ui.android.sense", "dev.androidagent.SenseUiPlugin",
     "none", "设备感知事件面板。"},
    {"ui.android.attachment_preview",
     "dev.androidagent.PreviewUiPlugin", "none",
     "图片和文本附件预览。"},
    {"ui.android.permission",
     "dev.androidagent.PermissionUiPlugin", "none",
     "工具授权对话框。"},
    {"ui.android.ask_user",
     "dev.androidagent.AskUserUiPlugin", "none",
     "模型提问和选项输入。"},
    {"ui.android.settings",
     "dev.androidagent.SettingsUiPlugin", "none",
     "设置页入口。"},
    {"ui.android.settings.provider",
     "dev.androidagent.ProviderSettingsUiPlugin", "none",
     "Provider、模型、Key 和上下文窗口设置。"},
    {"ui.android.settings.plugins",
     "dev.androidagent.PluginSettingsUiPlugin", "none",
     "插件管理分组。"},
    {"ui.android.settings.workspace",
     "dev.androidagent.WorkspaceSettingsUiPlugin", "none",
     "工作区和环境设置。"},
    {"ui.android.settings.device",
     "dev.androidagent.DeviceSettingsUiPlugin", "none",
     "设备权限、设备控制和后台运行设置。"},
};

const 界面组件定义 *前端界面组件列表(size_t *数量)
{
    if (数量) {
        *数量 = sizeof(组件列表) / sizeof(组件列表[0]);
    }
    return 组件列表;
}

char *前端界面组件JSON(void)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_arr(文档);
    yyjson_mut_doc_set_root(文档, 根);
    size_t 数量 = 0;
    const 界面组件定义 *列表 = 前端界面组件列表(&数量);
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        const 界面组件定义 *定义 = &列表[索引];
        yyjson_mut_val *项 = yyjson_mut_arr_add_obj(文档, 根);
        yyjson_mut_obj_add_str(文档, 项, "id", 定义->标识);
        yyjson_mut_obj_add_str(文档, 项, "class", 定义->Java类);
        yyjson_mut_obj_add_str(文档, 项, "slot", 定义->槽位);
    }
    size_t 长度 = 0;
    char *结果 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    return 结果;
}
