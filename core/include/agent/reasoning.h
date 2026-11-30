#ifndef AGENT_REASONING_H
#define AGENT_REASONING_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Provider/模型对应的思考强度档位。标签是给 UI 的显示文本，值是协议值。 */
typedef struct ag_reasoning_option {
    const char *标签;
    const char *值;
} ag_reasoning_option;

typedef struct ag_reasoning_profile {
    const char *默认值;
    const ag_reasoning_option *选项;
    size_t 数量;
} ag_reasoning_profile;

/* 按提供者和模型选择档位；base_url 用于识别 DeepSeek 兼容端点。 */
const ag_reasoning_profile *选择思考档位(const char *提供者,
                                          const char *模型,
                                          const char *基础地址);

/* 把任意历史/外部值归一到档位内的值；未知值返回默认值。 */
const char *规范化思考强度(const ag_reasoning_profile *档位, const char *值);

#ifdef __cplusplus
}
#endif

#endif
