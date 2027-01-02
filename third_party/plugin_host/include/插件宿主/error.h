#ifndef PLUGIN_HOST_ERROR_H
#define PLUGIN_HOST_ERROR_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ag_status {
    AG_OK = 0,
    AG_ERR_INVALID = -1,
    AG_ERR_NOMEM = -2,
    AG_ERR_IO = -3,
    /* -4..-6：错误码数值稳定，不复用。 */
    AG_ERR_CANCELLED = -7,
    AG_ERR_PERMISSION = -8,
    /* -9：错误码数值稳定，不复用。 */
    AG_ERR_LIMIT = -10,
    AG_ERR_UNSUPPORTED = -11,
    AG_ERR_BUSY = -12,
    AG_ERR_CONFLICT = -13
} ag_status;

typedef struct ag_error {
    ag_status 代码;
    char 消息[1024];
} ag_error;

void 清空错误(ag_error *错误);
void 设置错误(ag_error *错误, ag_status 代码, const char *格式, ...);

#ifdef __cplusplus
}
#endif

#endif
