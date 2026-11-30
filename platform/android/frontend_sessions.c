/* frontend.android 的会话域：管理器查询、活动会话、历史/列表 JSON 和
 * 会话操作。只依赖 frontend_internal.h 的共享状态与 runtime API。 */
#include "frontend_internal.h"

#include "agent/session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ag_session_manager *会话管理器(void)
{
    return 前端.域 ? 查找会话管理器(前端.域) : NULL;
}

static bool 会话操作可用(ag_session_manager *管理器)
{
    return 管理器 && 管理器->操作;
}

bool 会话运行中(const char *标识)
{
    return 运行时运行中(标识);
}

static bool 激活会话(const char *标识)
{
    if (!标识 || !*标识) {
        return false;
    }
    ag_error 错误;
    清空错误(&错误);
    if (!运行时确保会话(前端.工作区, 标识, NULL, &错误)) {
        fprintf(stderr, "activate session failed %s: %s\n", 标识,
                错误.消息[0] ? 错误.消息 : "none");
        return false;
    }
    复制字符串(前端.活动会话, 标识, sizeof(前端.活动会话));
    return true;
}

static bool 恢复最近有内容会话(ag_session_manager *管理器)
{
    if (!会话操作可用(管理器) || !管理器->操作->列出 ||
        !管理器->操作->打开) {
        return false;
    }
    ag_session_info *列表 = NULL;
    size_t 数量 = 0;
    ag_error 错误;
    清空错误(&错误);
    if (管理器->操作->列出(管理器->状态, &列表, &数量, &错误) != AG_OK) {
        return false;
    }
    bool 成功 = false;
    /* 管理器按标识倒序返回；第一个有内容的会话就是最近创建的会话。 */
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        if (列表[索引].字节数 == 0) {
            continue;
        }
        char 标识[AG_SESSION_ID_MAX];
        复制字符串(标识, 列表[索引].标识, sizeof(标识));
        if (管理器->操作->打开(管理器->状态, 标识, &错误) == AG_OK) {
            成功 = 激活会话(标识);
        }
        break;
    }
    if (管理器->操作->释放列表) {
        管理器->操作->释放列表(管理器->状态, 列表, 数量);
    }
    return 成功;
}

bool 确保活动会话(void)
{
    if (!前端.上下文) {
        return false;
    }
    if (前端.活动会话[0] && 激活会话(前端.活动会话)) {
        return true;
    }
    ag_session_manager *管理器 = 会话管理器();
    ag_session_info 信息;
    ag_error 错误;
    清空错误(&错误);
    if (会话操作可用(管理器) && 管理器->操作->当前 &&
        管理器->操作->当前(管理器->状态, &信息, &错误) == AG_OK) {
        if (信息.字节数 > 0 || !恢复最近有内容会话(管理器)) {
            return 激活会话(信息.标识);
        }
        return true;
    }
    if (!会话操作可用(管理器) || !管理器->操作->创建) {
        return false;
    }
    char 标识[AG_SESSION_ID_MAX];
    清空错误(&错误);
    if (管理器->操作->创建(管理器->状态, 标识, sizeof(标识),
                            &错误) != AG_OK) {
        return false;
    }
    return 激活会话(标识);
}


char *生成历史JSON(void)
{
    ag_session_manager *管理器 = 会话管理器();
    if (!会话操作可用(管理器) || !管理器->操作->历史JSON) {
        fprintf(stderr, "history unavailable\n");
        return 复制文本("{\"messages\":[]}");
    }
    ag_error 错误;
    清空错误(&错误);
    char *JSON = 管理器->操作->历史JSON(管理器->状态, 前端.工作区,
                                       前端.活动会话, &错误);
    if (!JSON) {
        fprintf(stderr, "history failed: %s\n",
                错误.消息[0] ? 错误.消息 : "unavailable");
        return 复制文本("{\"messages\":[]}");
    }
    return JSON;
}


static void 添加会话信息对象(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                              const ag_session_info *信息)
{
    yyjson_mut_val *条目 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_strcpy(文档, 条目, "id", 信息->标识);
    yyjson_mut_obj_add_str(文档, 条目, "kind", "session");
    yyjson_mut_obj_add_strcpy(文档, 条目, "created_at", 信息->创建时间);
    yyjson_mut_obj_add_uint(文档, 条目, "files", 信息->字节数);
    yyjson_mut_obj_add_bool(文档, 条目, "session", true);
    yyjson_mut_obj_add_bool(文档, 条目, "current", 信息->当前);
    if (信息->标题[0]) {
        yyjson_mut_obj_add_strcpy(文档, 条目, "title", 信息->标题);
    }
    if (信息->指纹[0]) {
        yyjson_mut_obj_add_strcpy(文档, 条目, "fingerprint", 信息->指纹);
    }
    yyjson_mut_arr_append(数组, 条目);
}

char *从会话列表生成JSON(ag_session_info *列表, size_t 数量)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    const char *当前标识 = "";
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        添加会话信息对象(文档, 数组, &列表[索引]);
        if (列表[索引].当前) {
            当前标识 = 列表[索引].标识;
        }
    }
    yyjson_mut_obj_add_strcpy(文档, 根, "current", 当前标识);
    yyjson_mut_obj_add_val(文档, 根, "items", 数组);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    return JSON;
}

static void 释放会话列表(ag_session_manager *管理器,
                        ag_session_info *列表, size_t 数量)
{
    if (!列表) {
        return;
    }
    if (管理器 && 管理器->操作 && 管理器->操作->释放列表) {
        管理器->操作->释放列表(管理器->状态, 列表, 数量);
    } else {
        free(列表);
    }
}

char *生成会话列表JSON(void)
{
    ag_session_manager *管理器 = 会话管理器();
    ag_session_info *显式列表 = NULL;
    size_t 显式数量 = 0;
    ag_session_info *默认列表 = NULL;
    size_t 默认数量 = 0;
    ag_error 显式错误;
    ag_error 默认错误;
    清空错误(&显式错误);
    清空错误(&默认错误);
    /* 两条路都查：显式目录代表前端当前工作区；管理器默认视图代表
     * agent.core 解析出的工作区。两边偶尔会因切换项目/挂载路径不同
     * 得到不同结果，取更完整的一份，避免只显示当前会话。 */
    int 显式码 = AG_ERR_UNSUPPORTED;
    if (会话操作可用(管理器) && 管理器->操作->列出目录 &&
        前端.工作区[0]) {
        显式码 = 管理器->操作->列出目录(管理器->状态, 前端.工作区,
                                         &显式列表, &显式数量,
                                         &显式错误);
    }
    int 默认码 = AG_ERR_UNSUPPORTED;
    if (会话操作可用(管理器) && 管理器->操作->列出) {
        默认码 = 管理器->操作->列出(管理器->状态, &默认列表, &默认数量,
                                     &默认错误);
    }
    if (显式码 != AG_OK) {
        显式数量 = 0;
    }
    if (默认码 != AG_OK) {
        默认数量 = 0;
    }
    ag_session_info *列表 = 显式数量 >= 默认数量 ? 显式列表 : 默认列表;
    size_t 数量 = 显式数量 >= 默认数量 ? 显式数量 : 默认数量;
    if (!列表 && 数量 == 0) {
        fprintf(stderr, "session list empty workspace=%s explicit=%d "
                        "default=%d\n",
                前端.工作区, 显式码, 默认码);
    }
    char *结果 = 从会话列表生成JSON(列表, 数量);
    释放会话列表(管理器, 显式列表, 显式数量);
    释放会话列表(管理器, 默认列表, 默认数量);
    return 结果;
}


void 处理会话操作(uint64_t 标识, const char *方法,
                        yyjson_val *参数)
{
    ag_session_manager *管理器 = 会话管理器();
    const char *会话 = 取字符串(参数, "id");
    if (strcmp(方法, "new_chat") == 0) {
        if (!会话操作可用(管理器) || !管理器->操作->创建) {
            回复布尔(标识, false);
            return;
        }
        char 新标识[AG_SESSION_ID_MAX];
        char 继承档案[128] = {0};
        char 继承思考[32] = {0};
        if (前端.活动会话[0]) {
            ag_error 错误;
            清空错误(&错误);
            (void)运行时读取模型配置(
                前端.工作区, 前端.活动会话, 继承档案, sizeof(继承档案),
                继承思考, sizeof(继承思考), &错误);
        }
        ag_error 错误;
        清空错误(&错误);
        int 创建码 = 管理器->操作->创建(
            管理器->状态, 新标识, sizeof(新标识), &错误);
        bool 激活成功 = 创建码 == AG_OK && 激活会话(新标识);
        if (!激活成功) {
            fprintf(stderr,
                    "new_chat failed create=%d activate=%d err=%s\n",
                    创建码, 激活成功 ? 1 : 0,
                    错误.消息[0] ? 错误.消息 : "none");
            回复布尔(标识, false);
            return;
        }
        if (继承档案[0]) {
            清空错误(&错误);
            (void)运行时设置模型配置(
                前端.工作区, 新标识, 继承档案,
                继承思考[0] ? 继承思考 : NULL, &错误);
        }
        回复布尔(标识, true);
        return;
    }
    if (!会话 || !*会话) {
        回复布尔(标识, false);
        return;
    }
    if (strcmp(方法, "open_session") == 0) {
        if (!会话操作可用(管理器) || !管理器->操作->打开) {
            回复布尔(标识, false);
            return;
        }
        ag_error 错误;
        清空错误(&错误);
        char 副本[AG_SESSION_ID_MAX];
        复制字符串(副本, 会话, sizeof(副本));
        bool 成功 = 管理器->操作->打开(管理器->状态, 会话,
                                        &错误) == AG_OK;
        回复布尔(标识, 成功 && 激活会话(副本));
        return;
    }
    if (strcmp(方法, "delete_session") == 0) {
        if (!会话操作可用(管理器) || !管理器->操作->删除 ||
            会话运行中(会话)) {
            回复布尔(标识, false);
            return;
        }
        ag_error 错误;
        清空错误(&错误);
        bool 成功 = 管理器->操作->删除(管理器->状态, 会话,
                                        &错误) == AG_OK;
        if (成功) {
            运行时丢弃会话(前端.工作区, 会话, &错误);
            运行时删除模型配置(前端.工作区, 会话, &错误);
            if (strcmp(前端.活动会话, 会话) == 0) {
                前端.活动会话[0] = '\0';
                成功 = 确保活动会话();
            }
        }
        回复布尔(标识, 成功);
        return;
    }
    if (strcmp(方法, "rename_session") == 0) {
        const char *标题 = 取字符串(参数, "title");
        if (!会话操作可用(管理器) || !管理器->操作->重命名 || !标题) {
            回复布尔(标识, false);
            return;
        }
        ag_error 错误;
        清空错误(&错误);
        回复布尔(标识, 管理器->操作->重命名(
                          管理器->状态, 会话, 标题, &错误) == AG_OK);
        return;
    }
    回复错误(标识, "unknown session operation");
}


void 处理丢弃回合(uint64_t 标识, yyjson_val *参数)
{
    ag_session_manager *管理器 = 会话管理器();
    if (!会话操作可用(管理器) || !管理器->操作->截断最后一轮 ||
        !前端.活动会话[0] || 会话运行中(前端.活动会话)) {
        回复布尔(标识, false);
        return;
    }
    const char *跳过 = 取字符串(参数, "skip");
    ag_error 错误;
    清空错误(&错误);
    if (管理器->操作->截断最后一轮(管理器->状态, 跳过 ? 跳过 : "",
                                    &错误) != AG_OK) {
        回复布尔(标识, false);
        return;
    }
    ag_error 丢弃错误;
    清空错误(&丢弃错误);
    if (运行时丢弃会话(前端.工作区, 前端.活动会话,
                        &丢弃错误) != AG_OK) {
        回复布尔(标识, false);
        return;
    }
    回复布尔(标识, 确保活动会话());
}

void 处理当前会话(uint64_t 标识)
{
    ag_session_manager *管理器 = 会话管理器();
    if (!会话操作可用(管理器) || !管理器->操作->当前) {
        回复错误(标识, "session manager unavailable");
        return;
    }
    ag_session_info 信息;
    ag_error 错误;
    清空错误(&错误);
    if (管理器->操作->当前(管理器->状态, &信息, &错误) != AG_OK) {
        回复错误(标识, 错误.消息[0] ? 错误.消息 : "no session");
        return;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        回复错误(标识, "out of memory");
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "id", 信息.标识);
    yyjson_mut_obj_add_strcpy(文档, 根, "title", 信息.标题);
    yyjson_mut_obj_add_strcpy(文档, 根, "fingerprint", 信息.指纹);
    yyjson_mut_obj_add_bool(文档, 根, "running", 会话运行中(信息.标识));
    yyjson_mut_obj_add_bool(文档, 根, "busy", 运行时任意运行中());
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    回复字符串(标识, JSON);
    free(JSON);
}

void 处理会话目录(uint64_t 标识, yyjson_val *参数)
{
    ag_session_manager *管理器 = 会话管理器();
    const char *路径 = 取字符串(参数, "path");
    /* agent.core 进程里的 session.jsonl 可能看不到 /data/user/0 这条
     * 绑定路径；先在前端进程解析成 realpath（默认项目会变成 /data/data/...）
     * 再交给它列目录，否则默认项目会静默返回空列表。 */
    char 目录[PATH_MAX];
    const char *读取路径 = 路径;
    if (路径 && realpath(路径, 目录)) {
        读取路径 = 目录;
    }
    ag_session_info *列表 = NULL;
    size_t 数量 = 0;
    int 结果 = AG_ERR_INVALID;
    if (会话操作可用(管理器) && 管理器->操作->列出目录 && 读取路径) {
        ag_error 错误;
        清空错误(&错误);
        结果 = 管理器->操作->列出目录(管理器->状态, 读取路径, &列表,
                                      &数量, &错误);
        if (结果 != AG_OK) {
            fprintf(stderr,
                    "workspace_sessions path=%s canonical=%s failed code=%d: %s\n",
                    路径 ? 路径 : "-", 读取路径, 结果,
                    错误.消息[0] ? 错误.消息 : "unknown error");
            列表 = NULL;
            数量 = 0;
        }
    } else {
        fprintf(stderr, "workspace_sessions unavailable path=%s\n",
                路径 ? 路径 : "-");
    }
    char *JSON = NULL;
    if (结果 == AG_OK && 数量 > 0) {
        JSON = 从会话列表生成JSON(列表, 数量);
    }
    if (!JSON) {
        JSON = 从会话列表生成JSON(NULL, 0);
    }
    if (列表 && 管理器 && 管理器->操作->释放列表) {
        管理器->操作->释放列表(管理器->状态, 列表, 数量);
    }
    回复字符串(标识, JSON);
    free(JSON);
}

