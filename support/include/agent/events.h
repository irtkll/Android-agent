#ifndef AGENT_EVENTS_H
#define AGENT_EVENTS_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Agent 域钩子事件。
 *
 * 宿主只定义插件生命周期事件和 trace；文件变化和恢复属于 Agent 应用
 * 事件，载荷类型由 SDK 持有，插件和前端都按这里的契约解释。 */
#define AG_EVENT_FS_CHANGED "filesystem/changed"
#define AG_EVENT_FS_RESTORED "filesystem/restored"

/* 带归属信息的文件变化事件。工作区为空表示未知；会话为空表示外部进程
 * 或平台没有 PID 归属能力。来源用于区分 fs/fanotify/inotify。 */
typedef struct ag_fs_change_event {
    const char *路径;
    const char *差异;
    bool 创建;
    bool 删除;
    const char *工作区;
    const char *会话标识;
    const char *来源;
} ag_fs_change_event;

typedef struct ag_restore_event {
    size_t 文件数;
    const char *操作;
} ag_restore_event;

#ifdef __cplusplus
}
#endif

#endif
