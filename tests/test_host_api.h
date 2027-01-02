#ifndef AGENT_TEST_HOST_API_H
#define AGENT_TEST_HOST_API_H

/* 预编译通用插件宿主的测试内核接口。AndroidAgent 只消费仓库内
 * third_party/plugin_host 的预编译产物，不依赖宿主源码或内部头文件；
 * 这里声明测试用到的少量稳定入口。 */

#include "插件宿主/error.h"
#include "插件宿主/plugin_metadata.h"
#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int 初始化插件运行时(ag_error *错误);
bool 插件已注册(const char *插件ID);
int 启用插件(const char *插件ID, const char *配置JSON, ag_error *错误);
int 停用插件(const char *插件ID, ag_error *错误);
int 重载插件(const char *插件ID, const char *配置JSON, ag_error *错误);
int 卸载插件(const char *插件ID, ag_error *错误);
bool 插件已启用(const char *插件ID);

typedef struct ag_process_plugin_spec {
    const char *路径;
    const char *期望标识;
    char *输出标识;
    size_t 输出容量;
    const char *期望摘要;
    char *输出摘要;
    size_t 输出摘要容量;
} ag_process_plugin_spec;

int 批量注册进程插件(const ag_process_plugin_spec *条目, size_t 数量,
                     ag_error *错误);
int 进程插件_注册调度(ag_error *错误);
void 关闭进程插件管理器(void);

int 进程插件_调用方法(const char *目标标识, const char *接口,
                     const char *方法, const void *请求, size_t 长度,
                     ag_buf *响应, int 超时毫秒, ag_error *错误);

int 读取插件元数据(const char *路径, ag_plugin_metadata_v2 *元数据,
                   ag_error *错误);

#ifdef __cplusplus
}
#endif

#endif
