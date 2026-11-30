#include "agent/runtime.h"

#include "插件宿主/util.h"

#include <string.h>

static _Thread_local ag_runtime_context 当前运行时;
static _Thread_local bool 运行时已设置;

int 设置线程运行时(const ag_runtime_context *上下文, ag_error *错误)
{
    if (!上下文 || !上下文->工作区[0]) {
        设置错误(错误, AG_ERR_INVALID, "invalid runtime context");
        return AG_ERR_INVALID;
    }
    当前运行时 = *上下文;
    当前运行时.工作区[sizeof(当前运行时.工作区) - 1] = '\0';
    当前运行时.会话标识[sizeof(当前运行时.会话标识) - 1] = '\0';
    当前运行时.会话路径[sizeof(当前运行时.会话路径) - 1] = '\0';
    运行时已设置 = true;
    return AG_OK;
}

void 清除线程运行时(void)
{
    memset(&当前运行时, 0, sizeof(当前运行时));
    运行时已设置 = false;
}

const ag_runtime_context *取线程运行时(void)
{
    return 运行时已设置 ? &当前运行时 : NULL;
}

const char *运行时工作区(void)
{
    return 运行时已设置 && 当前运行时.工作区[0]
               ? 当前运行时.工作区
               : ".";
}

const char *运行时工作区或插件(ag_context 调用者)
{
    if (运行时已设置 && 当前运行时.工作区[0]) {
        return 当前运行时.工作区;
    }
    return 内置工作区(调用者);
}

const char *运行时会话标识(void)
{
    return 运行时已设置 ? 当前运行时.会话标识 : "";
}

const char *运行时会话路径(void)
{
    return 运行时已设置 ? 当前运行时.会话路径 : "";
}
