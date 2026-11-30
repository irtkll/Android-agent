#ifndef AGENT_PERCEPTION_MEDIA_H
#define AGENT_PERCEPTION_MEDIA_H

#include "插件宿主/error.h"
#include "插件宿主/util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 感知媒体提供者：把两次模型请求之间采集到的音频等媒体交给 Agent 循环，
 * 自动附加到下一条模型请求。模型主动调用 device_audio 只用于回忆更早的
 * 区间；当前区间不再需要工具调用。
 *
 * 请求：{"op":"take_audio","since_ms":<毫秒>}
 * 响应：{"ok":true,"clips":[{"path":"...","mime":"audio/wav",
 *                            "source":"mic|system"}]}
 * 没有新媒体时返回空 clips，属于正常结果。 */
typedef struct ag_perception_media_ops {
    int (*取媒体)(void *状态, const char *请求JSON, ag_buf *响应,
                  ag_error *错误);
} ag_perception_media_ops;

typedef struct ag_perception_media_binding {
    const ag_perception_media_ops *操作;
    void *状态;
} ag_perception_media_binding;

#ifdef __cplusplus
}
#endif

#endif
