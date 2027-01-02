#ifndef PLUGIN_HOST_PROCESS_PROTOCOL_H
#define PLUGIN_HOST_PROCESS_PROTOCOL_H

#include "插件宿主/abi.h"
#include "插件宿主/error.h"
#include "插件宿主/trace.h"
#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 进程插件协议的小型编码器。描述符先写 ABI版本，再写长度前缀字符串；
 * 依赖列表用 '\n' 分隔。共享区里只放 offset/length 和字节，不放进程内
 * 指针。 */

typedef struct 进程描述符 {
    uint32_t ABI版本; /* 必须等于 AG_PLUGIN_ABI_VERSION */
    char *标识;
    char *名称;
    char *版本;
    char *描述;
    char *配置模式;
    char **依赖;
    size_t 依赖数量;
    char **可选依赖;
    size_t 可选依赖数量;
    char **提供;
    size_t 提供数量;
    char **平替;
    size_t 平替数量;
} 进程描述符;

void 进程描述符_释放(进程描述符 *描述符);
bool 进程描述符_编码(const 进程描述符 *描述符, ag_buf *输出,
                     ag_error *错误);
bool 进程描述符_解码(const void *数据, size_t 长度, 进程描述符 *输出,
                     ag_error *错误);

bool 进程字符串_编码(const char *文本, ag_buf *输出, ag_error *错误);
bool 进程字符串_解码(const void *数据, size_t 长度, char **输出,
                     ag_error *错误);

/* 通用方法转发头。宿主只读取 ID/接口/方法，主体字节原样转发。
 * 内存结构保持固定数组，线上使用紧凑线头 + 变长字符串。
 * 下面的最大值是字段容量（含结尾 NUL）；线上长度必须严格小于容量，
 * 这样解码到固定数组后最后一个字节仍能补 NUL。 */
#define 进程调用_标识最大 160u
#define 进程调用_接口最大 64u
#define 进程调用_方法最大 64u
#define 进程调用_头大小 480u
#define 进程调用_线头大小 16u
/* 协议里单个字符串/段的硬上限；插件 apply 配置文本也受它约束，必须在
 * 写回配置前拒绝超限内容，避免“能持久化但无法启用”。 */
#define 进程协议_字符串上限 (1024u * 1024u)

typedef struct 进程调用头 {
    char 调用者[进程调用_标识最大];
    char 目标[进程调用_标识最大];
    char 接口[进程调用_接口最大];
    char 方法[进程调用_方法最大];
    int32_t 状态;
    uint32_t 主体长度;
    uint8_t 对齐填充[24];
} 进程调用头;

_Static_assert(sizeof(进程调用头) == 进程调用_头大小,
               "进程调用头必须是 480 字节");

/* 线上格式：固定 16B 线头，后接 调用者|目标|接口|方法|主体。 */
typedef struct 进程调用线头 {
    uint16_t 调用者长度;
    uint16_t 目标长度;
    uint8_t 接口长度;
    uint8_t 方法长度;
    int32_t 状态;
    uint32_t 主体长度;
} 进程调用线头;

_Static_assert(sizeof(进程调用线头) == 进程调用_线头大小,
               "进程调用线头必须是 16 字节");

/* 进程插件方法/事件的保留名字。宿主与插件客户端共用同一组常量，避免
 * 两边手写字符串漂移。 */
#define 进程目标_宿主 "plugin.host"
#define 进程接口_管理 "plugin.management"
#define 进程接口_钩子 "plugin.hook"
#define 进程接口_跟踪 "plugin.trace"
#define 进程接口_生命周期 "plugin.lifecycle"
#define 进程方法_添加钩子 "hook.add"
#define 进程方法_添加观察者 "observer.add"
#define 进程方法_添加生命周期 "lifecycle.add"
#define 进程方法_跟踪 "trace"
#define 进程方法_打开边 "edge.open"

/* 生命周期广播 topic 载荷：
 * 4 字节状态 + 160 字节插件 ID，共 164 字节固定线格式。
 * 状态值：0=注册，1=启用，2=停用，3=卸载。 */
#define 进程生命周期_标识最大 进程调用_标识最大

typedef struct 进程生命周期事件 {
    uint32_t 状态;
    char 标识[进程生命周期_标识最大];
} 进程生命周期事件;

_Static_assert(sizeof(进程生命周期事件) == 164u,
               "进程生命周期事件必须是 164 字节");

bool 进程生命周期_编码(const 进程生命周期事件 *事件, ag_buf *输出,
                       ag_error *错误);
bool 进程生命周期_解码(const void *数据, size_t 长度,
                       进程生命周期事件 *事件, ag_error *错误);

bool 进程调用线头_初始化(进程调用线头 *头, const char *调用者,
                         const char *目标, const char *接口,
                         const char *方法, uint32_t 主体长度,
                         ag_error *错误);

bool 进程调用头_初始化(进程调用头 *头, const char *调用者,
                       const char *目标, const char *接口,
                       const char *方法);
bool 进程调用_编码(const 进程调用头 *头, const void *主体, size_t 长度,
                   ag_buf *输出, ag_error *错误);
/* 解码时 主体 指向输入数据内部，不分配；调用方保证输入在句柄生命周期内
 * 有效（共享区数据在 进程区_释放 前有效）。 */
bool 进程调用_解码(const void *数据, size_t 长度, 进程调用头 *头,
                   const void **主体, size_t *主体长度, ag_error *错误);

/* trace 事件线格式。宿主和插件客户端共用同一份编码，避免两边手写布局。 */
bool 进程跟踪_编码(const ag_trace_event *事件, ag_buf *输出,
                   ag_error *错误);
bool 进程跟踪_解码(const void *数据, size_t 长度, ag_trace_event *事件,
                   char **存储, ag_error *错误);

#ifdef __cplusplus
}
#endif

#endif
