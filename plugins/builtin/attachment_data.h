#ifndef AGENT_ATTACHMENT_DATA_H
#define AGENT_ATTACHMENT_DATA_H

#include "agent/message.h"
#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>

/* 读取工作区附件并编码为无换行 Base64；调用方 free 输出。 */
bool 读取附件Base64(const char *工作区, const ag_attachment *附件,
                     char **输出, size_t *输出长度);
/* 读取文本类附件；拒绝含 NUL 的二进制内容，超出上限时追加截断提示。 */
bool 读取附件文本(const char *工作区, const ag_attachment *附件,
                   ag_buf *输出, size_t 最大字节数);
char *编码Base64(const void *数据, size_t 长度, size_t *输出长度);

#endif
