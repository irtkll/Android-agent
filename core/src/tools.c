#include "agent/tools.h"

#include "插件宿主/util.h"

#include <stdlib.h>

bool 设置工具输出(ag_tool_hook_info *信息, const char *文本, bool 是错误)
{
    if (!信息 || !信息->输出) {
        return false;
    }
    char *副本 = 复制文本(文本 ? 文本 : "");
    if (!副本) {
        return false;
    }
    free(信息->输出->文本);
    信息->输出->文本 = 副本;
    信息->输出->是错误 = 是错误;
    return true;
}

void 释放工具输出(ag_tool_output *输出)
{
    if (输出) {
        free(输出->文本);
        输出->文本 = NULL;
        输出->是错误 = false;
    }
}
