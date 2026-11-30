#ifndef AGENT_UI_PLUGIN_CATALOG_H
#define AGENT_UI_PLUGIN_CATALOG_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 界面插件的只读元数据。Android 原生 UI 不加载 ui_plugin_v1，
 * 但设置页仍需要枚举并管理 disabled_ui_plugins。 */
typedef struct ui_plugin_metadata {
    const char *标识;
    const char *名称;
    const char *版本;
    const char *描述;
} ui_plugin_metadata;

size_t 内置界面插件元数据数量(void);
const ui_plugin_metadata *内置界面插件元数据(size_t 序号);

#ifdef __cplusplus
}
#endif

#endif
