#ifndef AGENT_FRONTEND_INTERNAL_H
#define AGENT_FRONTEND_INTERNAL_H

/* frontend.android 内部模块共享的状态与协议助手。这不是宿主接口；只有
 * platform/android/frontend_*.c 包含它。 */

#include "agent/background_control.h"
#include "agent/browser_control.h"
#include "agent/config.h"
#include "agent/device_control.h"
#include "agent/domain.h"
#include "agent/session.h"
#include "agent/session_runtime.h"
#include "agent/user_input.h"
#include "agent/util_compat.h"
#include "插件宿主/util.h"

#include "yyjson.h"

#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

typedef struct 请求节点 请求节点;

typedef struct 等待项 {
    uint64_t 标识;
    bool 完成;
    bool 成功;
    bool 布尔值;
    char *文本;
    struct 等待项 *下一个;
} 等待项;

typedef struct 前端状态 {
    ag_context 上下文;
    ag_agent_domain *域;
    ag_config 配置;
    char 配置路径[PATH_MAX];
    char 工作区[PATH_MAX];
    char 活动会话[AG_SESSION_ID_MAX];
    char 套接字路径[PATH_MAX];
    int 套接字;
    int 监听;
    int 锁;
    bool 服务模式;
    uid_t 允许UID; /* root 宿主只接受 App UID 连接；0 表示不校验 */
    bool 已初始化;
    pthread_t 接受线程;
    pthread_t 读线程;
    pthread_t 工作线程;
    atomic_bool 运行中;
    atomic_bool 配置待重载;
    pthread_mutex_t 写锁;
    pthread_mutex_t 队列锁;
    pthread_cond_t 队列条件;
    请求节点 *请求队列头;
    请求节点 *请求队列尾;
    size_t 请求数量;
    pthread_mutex_t 等待锁;
    pthread_cond_t 等待条件;
    uint64_t 下一等待;
    size_t 活跃等待;
    bool 等待关闭;
    等待项 *等待列表;
    ag_device_control_binding 设备绑定;
    ag_background_control_binding 后台绑定;
    ag_browser_control_binding 浏览器绑定;
    pthread_mutex_t 设备工具锁;
    pthread_cond_t 设备工具条件;
    size_t 设备工具活跃;
    bool 设备工具关闭;
} 前端状态;

extern 前端状态 前端;

/* 请求/响应编解码助手。 */
const char *取字符串(yyjson_val *参数, const char *键);
int64_t 取整数(yyjson_val *参数, const char *键, int64_t 默认值);
bool 取布尔(yyjson_val *参数, const char *键, bool 默认值);
void 回复布尔(uint64_t 标识, bool 值);
void 回复字符串(uint64_t 标识, const char *文本);
void 回复错误(uint64_t 标识, const char *消息);


/* 帧协议：读线程、设备响应、授权/提问共用。 */
char *读帧(int 描述符);
等待项 *注册等待(uint64_t *标识);
void 注销等待(等待项 *项);
bool 等待回复(等待项 *项, struct timespec *截止);
void 取消全部等待(void);
void 处理回包(yyjson_val *根);

/* 帧发送/授权提问：runtime/device 模块用它们回写 App。 */
bool 发送文档(yyjson_mut_doc *文档);
bool 请求权限(const char *会话, const ag_tool_spec *工具,
              const char *参数JSON, char *用户消息, size_t 消息容量);
bool 请求提问(const char *会话, const char *提示, const char *占位,
              const char *选项JSON, bool 多选, char *输出, size_t 容量,
              ag_error *错误);

/* session-runtime 适配层。 */
bool 运行时运行中(const char *标识);
bool 运行时任意运行中(void);
bool 运行时确保会话(const char *工作区, const char *标识,
                    const char *会话路径, ag_error *错误);
bool 运行时设置回调(const ag_runtime_callbacks *回调, ag_error *错误);
void 运行时释放代理(const char *工作区, const char *标识);
int 运行时启动回合(const char *文本, const ag_attachment *附件,
                   size_t 附件数量, ag_error *错误);
void 运行时取消(const char *工作区, const char *标识);
int 运行时丢弃会话(const char *工作区, const char *标识, ag_error *错误);
int 运行时重建空闲(ag_error *错误);
int 运行时读取模型配置(const char *工作区, const char *标识,
                       char *档案, size_t 档案容量,
                       char *思考, size_t 思考容量, ag_error *错误);
int 运行时设置模型配置(const char *工作区, const char *标识,
                       const char *档案, const char *思考, ag_error *错误);
int 运行时删除模型配置(const char *工作区, const char *标识, ag_error *错误);
char *运行时工具任务列表(const char *工作区, const char *标识,
                          ag_error *错误);
ag_agent *运行时代理(const char *工作区, const char *标识);
void 运行时事件回调(void *用户, const char *会话, const ag_event *事件);
void 运行时完成回调(void *用户, const char *会话, int 结果码,
                    const char *错误消息, bool 模型结束);
bool 运行时授权回调(void *用户, const char *会话,
                    const ag_tool_spec *工具, const char *参数JSON,
                    char *用户消息, size_t 消息容量);

/* 观察器回调与 user-input 绑定。 */
extern const ag_user_input_binding 用户输入绑定;
bool 工作区恢复回调(void *用户, const char *事件, void *载荷, ag_error *错误);
bool 文件变化回调(void *用户, const char *事件, void *载荷, ag_error *错误);


/* 会话域：主文件/其它模块使用的入口。 */
bool 会话运行中(const char *标识);
bool 确保活动会话(void);
char *生成历史JSON(void);
char *生成会话列表JSON(void);
char *从会话列表生成JSON(ag_session_info *列表, size_t 数量);
void 处理会话操作(uint64_t 标识, const char *方法, yyjson_val *参数);
void 处理丢弃回合(uint64_t 标识, yyjson_val *参数);
void 处理当前会话(uint64_t 标识);
void 处理会话目录(uint64_t 标识, yyjson_val *参数);


/* 配置域：主文件/其它模块使用的入口。 */
int 读取配置文件(const char *路径, ag_config *目标);
int 读取运行配置(ag_config *目标);
void 加载运行配置(void);
char *生成思考档位JSON(yyjson_val *参数);
void 处理配置(uint64_t 标识);
void 处理应用配置(uint64_t 标识, yyjson_val *参数);
void 处理模型(uint64_t 标识, yyjson_val *参数);

/* 插件管理入口。 */
char *生成插件JSON(void);
void 卸载工作区动态插件(void);
void 加载工作区动态插件(void);
void 处理插件开关结果(uint64_t 标识, yyjson_val *参数);
void 处理插件配置结果(uint64_t 标识, yyjson_val *参数);
void 处理插件配置查询(uint64_t 标识, yyjson_val *参数);

/* 方法分发与请求入口。 */
void 处理方法(uint64_t 标识, const char *方法, yyjson_val *参数);
void 处理初始化(uint64_t 标识, yyjson_val *参数);
void 处理发送(uint64_t 标识, yyjson_val *参数);

/* 设备域：绑定由主文件注册，线程由工作线程启动。 */
extern const ag_device_control_ops 设备控制操作;
extern const ag_background_control_ops 后台控制操作;
extern const ag_browser_control_ops 浏览器控制操作;
void 处理设备工具(uint64_t 标识, yyjson_val *参数);
void *设备工具线程(void *用户);

/* 工作区入口。 */
void 回复工作区信息(uint64_t 标识);
void 处理工作区(uint64_t 标识, yyjson_val *参数);

/* 命令入口。 */
void 处理命令(uint64_t 标识, yyjson_val *参数);

/* jobs 模块对主文件暴露的入口。 */
void 前端处理作业(uint64_t 标识, const char *方法, yyjson_val *参数);

/* checkpoints/branches 列表；类型为 "checkpoints" 或 "branches"。 */
char *前端检查点列表JSON(const char *类型);

#endif
