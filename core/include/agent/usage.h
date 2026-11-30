#ifndef AGENT_USAGE_H
#define AGENT_USAGE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ag_usage_category {
    AG_USAGE_SYSTEM = 0,
    AG_USAGE_USER,
    AG_USAGE_ASSISTANT,
    AG_USAGE_TOOL_CALL,
    AG_USAGE_TOOL_RESULT,
    AG_USAGE_REASONING,
    AG_USAGE_TOOL_SCHEMA,
    AG_USAGE_CATEGORY_COUNT
} ag_usage_category;

/* Provider -> Agent -> UI 的纯数据契约；分类估算属于插件逻辑。 */
typedef struct ag_usage {
    int64_t 输入令牌;
    int64_t 输出令牌;
    int64_t 缓存读取令牌;
    int64_t 缓存写入令牌;
    double 缓存命中率;
    /* 回合开始到发出 API 请求的准备时间（检查点快照、工具/提示刷新、
     * 上下文构建）；用于区分“本地卡住”和“网络/模型慢”。 */
    int64_t 准备毫秒;
    /* DNS/TLS/请求体上传耗时；首令牌毫秒从请求体写完后开始计，与服务端
     * 首 token 延迟口径一致。总时长仍从请求开始计。 */
    int64_t 传输毫秒;
    int64_t 首令牌毫秒;
    int64_t 生成毫秒;
    int64_t 总时长毫秒;
    int64_t 分类令牌[AG_USAGE_CATEGORY_COUNT];
    bool 输入精确;
    bool 输出精确;
    bool 分类估算;
    bool 缓存命中率有效;
    bool 有效;
} ag_usage;

#ifdef __cplusplus
}
#endif

#endif
