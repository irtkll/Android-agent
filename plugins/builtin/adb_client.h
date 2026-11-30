#ifndef AGENT_ADB_CLIENT_H
#define AGENT_ADB_CLIENT_H

#include "插件宿主/error.h"
#include "插件宿主/util.h"

#include <limits.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 内置 ADB TCP 客户端：不依赖 adb 可执行文件，直接连 127.0.0.1:5555
 * 或配置的 host:port。用于 Android 上无法安装 adb 二进制的普通手机。
 * 使用TLS 为 true 时连接 Android 11 无线调试的 TLS 端点（配对后免 AUTH）。 */
typedef struct adb持久 adb持久;

typedef struct adb客户端 {
    char 主机[128];
    int 端口;
    char 密钥路径[PATH_MAX];
    bool 使用TLS;
    /* 复用一个 ADB transport，避免每条 shell 命令重连导致系统反复弹出
     * “已连接到无线调试”。 */
    adb持久 *持久;
} adb客户端;

/* 执行一条 adb shell 命令，输出合并 stdout/stderr，退出码通过包装命令获取。 */
int adb执行(adb客户端 *客户端, const char *命令, int64_t 超时毫秒,
            size_t 输出上限, ag_buf *输出, int *退出码, ag_error *错误);

/* 执行原始 ADB service，例如 exec:screencap -p。 */
int adb原始服务(adb客户端 *客户端, const char *服务, int64_t 超时毫秒,
                size_t 输出上限, ag_buf *输出, ag_error *错误);

/* 当前线程的取消检查；用户停止时让阻塞中的 ADB 读立即返回。 */
typedef bool (*adb取消检查)(void *用户);
void adb设置取消检查(adb取消检查 检查, void *用户);

/* 关闭并释放持久 ADB 连接。 */
void adb客户端关闭连接(adb客户端 *客户端);

#ifdef __cplusplus
}
#endif

#endif
