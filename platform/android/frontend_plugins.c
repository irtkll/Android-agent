/* frontend.android 的插件管理：宿主插件列表/启停/工作区动态插件。 */
#include "frontend_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int 管理请求(const char *方法, const char *参数JSON,
                    ag_buf *输出, ag_error *错误)
{
    return 调用插件管理(前端.上下文, 方法, 参数JSON, 输出, 错误);
}

static char *管理请求字符串(const char *方法, const char *参数JSON)
{
    ag_buf 输出;
    初始化缓冲(&输出);
    ag_error 错误;
    清空错误(&错误);
    if (管理请求(方法, 参数JSON, &输出, &错误) != AG_OK) {
        释放缓冲(&输出);
        return NULL;
    }
    return 取出缓冲(&输出);
}

static bool 管理请求布尔(const char *方法, const char *参数JSON)
{
    ag_buf 输出;
    初始化缓冲(&输出);
    ag_error 错误;
    清空错误(&错误);
    if (管理请求(方法, 参数JSON, &输出, &错误) != AG_OK) {
        释放缓冲(&输出);
        return false;
    }
    释放缓冲(&输出);
    return true;
}

static char *管理参数(const char *键, const char *值)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    if (键 && 值) {
        yyjson_mut_obj_add_strcpy(文档, 根, 键, 值);
    }
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    return JSON;
}

char *生成插件JSON(void)
{
    /* 只返回宿主插件。ui.android.* 是 frontend.android 内部组件，
     * 不是插件，不能出现在插件面板里。 */
    return 管理请求字符串("list", "{}");
}

/* ---------- 作业 ---------- */

/* ---------- 会话列表 ---------- */


void 卸载工作区动态插件(void)
{
    char *列表JSON = 管理请求字符串("list", "{}");
    if (!列表JSON) {
        return;
    }
    yyjson_doc *文档 = yyjson_read(列表JSON, strlen(列表JSON), 0);
    free(列表JSON);
    if (!文档) {
        return;
    }
    static const char 标记[] = "/.agent/plugins/.verified/";
    yyjson_val *根 = yyjson_doc_get_root(文档);
    yyjson_val *插件数组 = yyjson_obj_get(根, "plugins");
    if (yyjson_is_arr(插件数组)) {
        size_t 数量 = yyjson_arr_size(插件数组);
        for (size_t 索引 = 数量; 索引 > 0; 索引--) {
            yyjson_val *项 = yyjson_arr_get(插件数组, 索引 - 1);
            const char *来源 = 取字符串(项, "source");
            const char *标识 = 取字符串(项, "id");
            if (!来源 || !strstr(来源, 标记) || !标识) {
                continue;
            }
            char *参数 = 管理参数("id", 标识);
            if (参数) {
                (void)管理请求布尔("unload", 参数);
                free(参数);
            }
        }
    }
    yyjson_doc_free(文档);
}

void 加载工作区动态插件(void)
{
    char 清单路径[PATH_MAX];
    if (拼接路径(清单路径, sizeof(清单路径), 前端.工作区,
                   ".agent/plugins.json") &&
        文件存在(清单路径)) {
        char *参数 = 管理参数("path", 清单路径);
        if (参数) {
            (void)管理请求布尔("load_manifest", 参数);
            free(参数);
        }
    }
    char 插件目录[PATH_MAX];
    if (拼接路径(插件目录, sizeof(插件目录), 前端.工作区,
                   ".agent/plugins") &&
        是目录(插件目录)) {
        char *参数 = 管理参数("path", 插件目录);
        if (参数) {
            (void)管理请求布尔("load_dir", 参数);
            free(参数);
        }
    }
}

/* 工作区相关的内置插件都在每次调用时通过运行时工作区解析路径，
 * 切换工作区只需要更新 workspace 接口，不需要重载插件；重载会碰到
 * 刚销毁 Agent 尚未释放的使用记录而 busy，反而阻断切换。 */

/* ---------- 请求处理 ---------- */

void 回复布尔(uint64_t 标识, bool 值)
{
    yyjson_mut_doc *响应 = yyjson_mut_doc_new(NULL);
    if (!响应) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(响应);
    yyjson_mut_doc_set_root(响应, 根);
    yyjson_mut_obj_add_uint(响应, 根, "id", 标识);
    yyjson_mut_obj_add_bool(响应, 根, "ok", true);
    yyjson_mut_obj_add_bool(响应, 根, "result", 值);
    发送文档(响应);
}

void 回复字符串(uint64_t 标识, const char *文本)
{
    yyjson_mut_doc *响应 = yyjson_mut_doc_new(NULL);
    if (!响应) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(响应);
    yyjson_mut_doc_set_root(响应, 根);
    yyjson_mut_obj_add_uint(响应, 根, "id", 标识);
    yyjson_mut_obj_add_bool(响应, 根, "ok", true);
    if (文本) {
        yyjson_mut_obj_add_str(响应, 根, "result", 文本);
    } else {
        yyjson_mut_obj_add_null(响应, 根, "result");
    }
    发送文档(响应);
}

void 回复错误(uint64_t 标识, const char *消息)
{
    yyjson_mut_doc *响应 = yyjson_mut_doc_new(NULL);
    if (!响应) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(响应);
    yyjson_mut_doc_set_root(响应, 根);
    yyjson_mut_obj_add_uint(响应, 根, "id", 标识);
    yyjson_mut_obj_add_bool(响应, 根, "ok", false);
    yyjson_mut_obj_add_str(响应, 根, "error",
                            消息 && *消息 ? 消息 : "failed");
    发送文档(响应);
}

const char *取字符串(yyjson_val *参数, const char *键)
{
    if (!参数 || !yyjson_is_obj(参数)) {
        return NULL;
    }
    yyjson_val *值 = yyjson_obj_get(参数, 键);
    return yyjson_is_str(值) ? yyjson_get_str(值) : NULL;
}

int64_t 取整数(yyjson_val *参数, const char *键, int64_t 默认值)
{
    if (!参数 || !yyjson_is_obj(参数)) {
        return 默认值;
    }
    yyjson_val *值 = yyjson_obj_get(参数, 键);
    return yyjson_is_int(值) ? yyjson_get_int(值) : 默认值;
}

bool 取布尔(yyjson_val *参数, const char *键, bool 默认值)
{
    if (!参数 || !yyjson_is_obj(参数)) {
        return 默认值;
    }
    yyjson_val *值 = yyjson_obj_get(参数, 键);
    return yyjson_is_bool(值) ? yyjson_get_bool(值) : 默认值;
}

/* 思考档位策略只在 SDK 里；前端只把当前档案或调用方显式给出的
 * provider/model/base_url 交给纯函数，再序列化成 UI 协议。 */

void 处理插件开关结果(uint64_t 标识, yyjson_val *参数)
{
    const char *插件标识 = 取字符串(参数, "id");
    bool 启用 = 取布尔(参数, "enabled", true);
    if (!插件标识 || !*插件标识) {
        回复字符串(标识, "{\"ok\":false,\"error\":\"missing plugin id\"}");
        return;
    }
    char *请求参数 = 管理参数("id", 插件标识);
    if (!请求参数) {
        回复字符串(标识, "{\"ok\":false,\"error\":\"out of memory\"}");
        return;
    }
    ag_buf 输出;
    初始化缓冲(&输出);
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 管理请求(启用 ? "enable" : "disable", 请求参数,
                          &输出, &错误);
    free(请求参数);
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        回复字符串(标识,
                   "{\"ok\":false,\"error\":\"out of memory\"}");
        释放缓冲(&输出);
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_bool(文档, 根, "ok", 结果码 == AG_OK);
    yyjson_mut_obj_add_strcpy(文档, 根, "id", 插件标识);
    yyjson_mut_obj_add_bool(文档, 根, "enabled", 启用);
    if (结果码 != AG_OK) {
        yyjson_mut_obj_add_strcpy(
            文档, 根, "error",
            错误.消息[0] ? 错误.消息 : "plugin toggle failed");
    } else if (错误.消息[0]) {
        yyjson_mut_obj_add_strcpy(文档, 根, "warning", 错误.消息);
    }
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (JSON) {
        回复字符串(标识, JSON);
        free(JSON);
    } else {
        回复字符串(标识,
                   "{\"ok\":false,\"error\":\"plugin toggle failed\"}");
    }
    释放缓冲(&输出);
}

/* 用 reload 语义写入插件配置；host 会持久化写回 host.json。 */
void 处理插件配置结果(uint64_t 标识, yyjson_val *参数)
{
    const char *插件标识 = 取字符串(参数, "id");
    yyjson_val *配置 = yyjson_obj_get(参数, "config");
    if (!插件标识 || !*插件标识 || !配置 || !yyjson_is_obj(配置)) {
        回复字符串(标识,
                   "{\"ok\":false,\"error\":\"plugin id and config object "
                   "are required\"}");
        return;
    }
    yyjson_mut_doc *请求文档 = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *请求根 = 请求文档 ? yyjson_mut_obj(请求文档) : NULL;
    yyjson_mut_val *配置副本 = 请求文档
        ? yyjson_val_mut_copy(请求文档, 配置) : NULL;
    if (!请求文档 || !请求根 || !配置副本 ||
        !yyjson_mut_obj_add_strcpy(请求文档, 请求根, "id", 插件标识) ||
        !yyjson_mut_obj_add_val(请求文档, 请求根, "config", 配置副本)) {
        if (请求文档) {
            yyjson_mut_doc_free(请求文档);
        }
        回复字符串(标识,
                   "{\"ok\":false,\"error\":\"out of memory\"}");
        return;
    }
    yyjson_mut_doc_set_root(请求文档, 请求根);
    size_t 请求长度 = 0;
    char *请求 = yyjson_mut_write(请求文档, YYJSON_WRITE_NOFLAG,
                                  &请求长度);
    yyjson_mut_doc_free(请求文档);
    if (!请求) {
        回复字符串(标识,
                   "{\"ok\":false,\"error\":\"out of memory\"}");
        return;
    }
    ag_buf 输出;
    初始化缓冲(&输出);
    ag_error 错误;
    清空错误(&错误);
    int 结果码 = 管理请求("reload", 请求, &输出, &错误);
    free(请求);
    yyjson_mut_doc *响应文档 = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *响应根 = 响应文档 ? yyjson_mut_obj(响应文档) : NULL;
    if (!响应文档 || !响应根) {
        if (响应文档) yyjson_mut_doc_free(响应文档);
        释放缓冲(&输出);
        回复字符串(标识,
                   "{\"ok\":false,\"error\":\"out of memory\"}");
        return;
    }
    yyjson_mut_doc_set_root(响应文档, 响应根);
    yyjson_mut_obj_add_bool(响应文档, 响应根, "ok", 结果码 == AG_OK);
    yyjson_mut_obj_add_strcpy(响应文档, 响应根, "id", 插件标识);
    if (结果码 != AG_OK) {
        yyjson_mut_obj_add_strcpy(
            响应文档, 响应根, "error",
            错误.消息[0] ? 错误.消息 : "plugin reload failed");
    } else if (错误.消息[0]) {
        yyjson_mut_obj_add_strcpy(响应文档, 响应根, "warning", 错误.消息);
    }
    size_t 响应长度 = 0;
    char *JSON = yyjson_mut_write(响应文档, YYJSON_WRITE_NOFLAG,
                                  &响应长度);
    yyjson_mut_doc_free(响应文档);
    释放缓冲(&输出);
    if (JSON) {
        回复字符串(标识, JSON);
        free(JSON);
    } else {
        回复字符串(标识,
                   "{\"ok\":false,\"error\":\"plugin reload failed\"}");
    }
}


/* 读取插件当前持久化/运行配置；UI 先读再 merge，不能整体覆盖。 */
void 处理插件配置查询(uint64_t 标识, yyjson_val *参数)
{
    const char *插件标识 = 取字符串(参数, "id");
    if (!插件标识 || !*插件标识) {
        回复字符串(标识, "{\"ok\":false,\"error\":\"missing id\"}");
        return;
    }
    char *请求参数 = 管理参数("id", 插件标识);
    if (!请求参数) {
        回复字符串(标识, "{\"ok\":false,\"error\":\"out of memory\"}");
        return;
    }
    char *配置 = 管理请求字符串("config", 请求参数);
    free(请求参数);
    回复字符串(标识, 配置 ? 配置 : "{}");
    free(配置);
}
