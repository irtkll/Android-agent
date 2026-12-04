#ifndef AGENT_ADB_PAIRING_H
#define AGENT_ADB_PAIRING_H

#include "插件宿主/error.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct adb配对选项 {
    char 密钥路径[PATH_MAX];
    char 配对主机[128]; /* 空则使用 127.0.0.1 */
    int 配对端口;       /* 0 表示通过 mDNS 自动发现 */
    char 配对码[64];
    int 连接端口;       /* 0 表示配对成功后通过 mDNS 自动发现 */
    int 超时毫秒;       /* 0 表示默认 30 秒；端口扫描试探用更短值 */
} adb配对选项;

typedef struct adb配对结果 {
    char 设备GUID[128];
    char 连接主机[128];
    int 连接端口;
    bool 端口已发现;
} adb配对结果;

/* Android 11 无线调试配对：TLS1.3 + SPAKE2 + AES-128-GCM PeerInfo。 */
int adb配对(const adb配对选项 *选项, adb配对结果 *结果, ag_error *错误);

/* 查询 mDNS 服务端口，服务类型形如 "_adb-tls-pairing._tcp.local"。 */
int adb发现端口(const char *服务类型, int 超时毫秒, int *端口,
                char *实例, size_t 实例容量, ag_error *错误);

/* 只返回本机 loopback 能连上的端口；用于同一台设备上刷新无线调试端口，
 * 可跳过 mDNS 缓存里的旧端口。 */
int adb发现本机端口(const char *服务类型, int 超时毫秒, int *端口,
                    char *实例, size_t 实例容量, ag_error *错误);

/* Android 上 adbd 把当前 TLS 连接端口写在 service.adb.tls.port；
 * 这是本机最可靠的端口来源，读不到时返回 0。 */
int adb系统无线端口(void);

extern const char adb配对服务类型[];
extern const char adb连接服务类型[];

/* 无线 ADB 的持久化状态，保存在 ADB 密钥同目录。 */
typedef struct adb无线配置 {
    bool 已配置;
    char 授权[16]; /* "classic" 或 "wireless" */
    char 主机[128];
    int 端口;
    char 设备GUID[128];
} adb无线配置;

int adb读取无线配置(const char *密钥路径, adb无线配置 *配置,
                    ag_error *错误);
int adb写入无线配置(const char *密钥路径, const adb无线配置 *配置,
                    ag_error *错误);

#ifdef __cplusplus
}
#endif

#endif
