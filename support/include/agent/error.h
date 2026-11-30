#ifndef AGENT_ERROR_H
#define AGENT_ERROR_H

#include "插件宿主/error.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Agent 域的补充状态码。
 *
 * 通用宿主只保留平台无关的错误；TLS、HTTP、Provider 和工具失败属于
 * Agent 应用语义，由 SDK 自己定义。数值避开宿主已用和保留的区间
 * （-4..-6 与 -9 是宿主明确保留不复用的值），也不会传给宿主的
 * 状态名称查询。 */
#define AGENT_ERR_TLS ((ag_status)-14)
#define AGENT_ERR_HTTP ((ag_status)-15)
#define AGENT_ERR_PROVIDER ((ag_status)-16)
#define AGENT_ERR_TOOL ((ag_status)-17)

#ifdef __cplusplus
}
#endif

#endif
