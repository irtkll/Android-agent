#ifndef AGENT_USER_INPUT_H
#define AGENT_USER_INPUT_H

#include "插件宿主/error.h"

#include <stdbool.h>
#include <stddef.h>

/* 组合根提供的用户问答服务；工具调用线程会阻塞到用户回答或取消。
 * 选项JSON 为字符串数组（可为 NULL），多选时 多选=true。 */
typedef struct ag_user_input_ops {
    bool (*询问)(void *用户, const char *会话标识, const char *提示,
                 const char *占位, const char *选项JSON, bool 多选,
                 char *输出, size_t 容量, ag_error *错误);
} ag_user_input_ops;

typedef struct ag_user_input_binding {
    const ag_user_input_ops *操作;
    void *状态;
} ag_user_input_binding;

#endif
