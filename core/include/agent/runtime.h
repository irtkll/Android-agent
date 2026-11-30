#ifndef AGENT_BUILTIN_RUNTIME_H
#define AGENT_BUILTIN_RUNTIME_H

#include "插件宿主/error.h"
#include "agent/kernel.h"
#include "agent/session.h"
#include "agent/workspace.h"

#include <limits.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Per-session runtime context.  It is deliberately owned by the plugin /
 * composition layer, not by the kernel.  A session worker thread sets it
 * before creating/running its agent and clears it afterwards. */
typedef struct ag_runtime_context {
    char 会话标识[AG_SESSION_ID_MAX];
    char 工作区[PATH_MAX];
    char 会话路径[PATH_MAX];
} ag_runtime_context;

int 设置线程运行时(const ag_runtime_context *上下文, ag_error *错误);
void 清除线程运行时(void);
const ag_runtime_context *取线程运行时(void);
const char *运行时工作区(void);
const char *运行时工作区或插件(ag_context 调用者);
const char *运行时会话标识(void);
const char *运行时会话路径(void);

#ifdef __cplusplus
}
#endif

#endif
