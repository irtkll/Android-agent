#ifndef AGENT_FRONTEND_UI_CATALOG_H
#define AGENT_FRONTEND_UI_CATALOG_H

#include <stddef.h>

/* frontend.android 内部的 UI 组件目录。这些不是宿主插件，不能单独启停；
 * Java 侧 AndroidUiHost 只按 class/slot 实例化渲染器。 */
typedef struct 界面组件定义 {
    const char *标识;
    const char *Java类;
    const char *槽位;
    const char *描述;
} 界面组件定义;

const 界面组件定义 *前端界面组件列表(size_t *数量);

/* 序列化成 [{"id","class","slot"}]；调用方 free。 */
char *前端界面组件JSON(void);

#endif
