#include "agent/agent.h"
#include "agent/http.h"

#include "agent/plugin.h"

#include <stdlib.h>

int 运行代理(ag_agent *代理, const char *用户文本, ag_error *错误)
{
    if (!代理 || !代理->操作 || !代理->操作->运行) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent");
        return AG_ERR_INVALID;
    }
    return 代理->操作->运行(代理, 用户文本, 错误);
}

int 运行代理带附件(ag_agent *代理, const char *用户文本,
                   const ag_attachment *附件, size_t 附件数量,
                   ag_error *错误)
{
    if (!代理 || !代理->操作) {
        设置错误(错误, AG_ERR_INVALID, "invalid agent");
        return AG_ERR_INVALID;
    }
    if (代理->操作->运行带附件) {
        return 代理->操作->运行带附件(代理, 用户文本, 附件, 附件数量,
                                      错误);
    }
    if (附件数量 > 0) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "agent loop does not support attachments");
        return AG_ERR_UNSUPPORTED;
    }
    return 运行代理(代理, 用户文本, 错误);
}

void 取消代理(ag_agent *代理)
{
    if (代理 && 代理->操作 && 代理->操作->取消) {
        代理->操作->取消(代理);
    }
    /* 具体 Agent 循环在自己的线程里负责打断该会话的 HTTP socket；
     * 这里不能再无条件关闭全局 socket，否则会误伤并发会话。 */
}

bool 代理已取消(const ag_agent *代理)
{
    if (!代理 || !代理->操作 || !代理->操作->取消检查) {
        return false;
    }
    return 代理->操作->取消检查(代理);
}

void 重置代理(ag_agent *代理)
{
    if (代理 && 代理->操作 && 代理->操作->重置) {
        代理->操作->重置(代理);
    }
}

void 销毁代理(ag_agent *代理)
{
    if (!代理) {
        return;
    }
    if (代理->操作 && 代理->操作->销毁) {
        代理->操作->销毁(代理);
    }
    if (代理->注销实例) {
        代理->注销实例(代理);
    }
    free(代理);
}

const ag_message_list *取代理消息(const ag_agent *代理)
{
    if (!代理 || !代理->操作 || !代理->操作->消息列表) {
        return NULL;
    }
    return 代理->操作->消息列表(代理);
}

int 压缩代理(ag_agent *代理, ag_error *错误)
{
    if (!代理 || !代理->操作 || !代理->操作->压缩) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent does not support compaction");
        return AG_ERR_UNSUPPORTED;
    }
    return 代理->操作->压缩(代理, 错误);
}

int 分叉代理(ag_agent *代理, const char *名称, char *输出,
             size_t 容量, ag_error *错误)
{
    if (!代理 || !代理->操作 || !代理->操作->分叉) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "agent does not support fork");
        return AG_ERR_UNSUPPORTED;
    }
    return 代理->操作->分叉(代理, 名称, 输出, 容量, 错误);
}
