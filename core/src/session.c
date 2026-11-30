#include "agent/session.h"

#include <stdlib.h>

ag_message_list *取会话消息(ag_session *会话)
{
    if (!会话 || !会话->操作 || !会话->操作->消息列表) {
        return NULL;
    }
    return 会话->操作->消息列表(会话->状态);
}

void 重置会话(ag_session *会话)
{
    if (会话 && 会话->操作 && 会话->操作->重置) {
        会话->操作->重置(会话->状态);
    }
}

void 同步会话(ag_session *会话)
{
    if (会话 && 会话->操作 && 会话->操作->同步) {
        会话->操作->同步(会话->状态);
    }
}

void 设置会话配置(ag_session *会话, const ag_config *配置)
{
    if (会话 && 会话->操作 && 会话->操作->设置配置) {
        会话->操作->设置配置(会话->状态, 配置);
    }
}

int 压缩会话(ag_session *会话, ag_error *错误)
{
    if (!会话 || !会话->操作 || !会话->操作->压缩) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session does not support compaction");
        return AG_ERR_UNSUPPORTED;
    }
    return 会话->操作->压缩(会话->状态, 错误);
}

int 分叉会话(ag_session *会话, const char *名称, char *输出,
             size_t 容量, ag_error *错误)
{
    if (!会话 || !会话->操作 || !会话->操作->分叉) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session does not support fork");
        return AG_ERR_UNSUPPORTED;
    }
    return 会话->操作->分叉(会话->状态, 名称, 输出, 容量, 错误);
}

void 销毁会话(ag_session *会话)
{
    if (!会话) {
        return;
    }
    if (会话->操作 && 会话->操作->销毁) {
        会话->操作->销毁(会话->状态);
    }
    free(会话);
}
