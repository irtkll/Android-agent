/* frontend.android 的斜杠命令入口：/rollback、/switch、/fork-checkpoint
 * 等需要独占工作区；其余命令在活动会话上执行。 */
#include "frontend_internal.h"

#include "agent/command.h"

#include <stdlib.h>
#include <string.h>

void 处理命令(uint64_t 标识, yyjson_val *参数)
{
    const char *名称原始 = 取字符串(参数, "name");
    const char *参数文本 = 取字符串(参数, "args");
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        回复错误(标识, "out of memory");
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    const char *检查名称 = 名称原始 ? 名称原始 : "";
    while (*检查名称 == '/') {
        检查名称++;
    }
    bool 需要独占工作区 =
        strcmp(检查名称, "rollback") == 0 ||
        strcmp(检查名称, "switch") == 0 ||
        strcmp(检查名称, "fork-checkpoint") == 0;
    bool 其他会话运行 = 需要独占工作区 && 运行时任意运行中();
    if (!名称原始 || !前端.活动会话[0] ||
        会话运行中(前端.活动会话) || 其他会话运行) {
        yyjson_mut_obj_add_int(文档, 根, "status", AG_ERR_INVALID);
        yyjson_mut_obj_add_bool(文档, 根, "ok", false);
        yyjson_mut_obj_add_str(文档, 根, "output", "");
        yyjson_mut_obj_add_str(文档, 根, "error",
                                会话运行中(前端.活动会话)
                                    ? "agent is running"
                                    : (其他会话运行
                                           ? "another session is running"
                                           : "agent is not ready"));
        yyjson_mut_obj_add_bool(文档, 根, "reloaded", false);
    } else {
        ag_agent *代理 = 运行时代理(前端.工作区, 前端.活动会话);
        const char *名称 = 名称原始;
        while (*名称 == '/') {
            名称++;
        }
        ag_buf 输出;
        初始化缓冲(&输出);
        ag_error 错误;
        清空错误(&错误);
        int 结果码 = 代理 ? 执行命令(
                               前端.域, 名称, 代理,
                               参数文本 ? 参数文本 : "", &输出,
                               &错误)
                          : AG_ERR_INVALID;
        if (!代理) {
            设置错误(&错误, AG_ERR_INVALID, "agent is not ready");
        } else {
            运行时释放代理(前端.工作区, 前端.活动会话);
        }
        bool 需要重载 = 结果码 == AG_OK &&
                        (strcmp(名称, "rollback") == 0 ||
                         strcmp(名称, "switch") == 0 ||
                         strcmp(名称, "fork-checkpoint") == 0);
        bool 已重载 = false;
        if (需要重载) {
            if (前端.活动会话[0]) {
                ag_error 丢弃错误;
                清空错误(&丢弃错误);
                (void)运行时丢弃会话(前端.工作区, 前端.活动会话,
                                      &丢弃错误);
            }
            已重载 = 确保活动会话();
            if (!已重载) {
                结果码 = AG_ERR_INVALID;
            }
        }
        yyjson_mut_obj_add_int(文档, 根, "status", 结果码);
        yyjson_mut_obj_add_bool(文档, 根, "ok", 结果码 == AG_OK);
        yyjson_mut_obj_add_strcpy(文档, 根, "output",
                                  输出.数据 ? 输出.数据 : "");
        yyjson_mut_obj_add_strcpy(文档, 根, "error",
                                  错误.代码 != AG_OK ? 错误.消息 : "");
        yyjson_mut_obj_add_bool(文档, 根, "reloaded", 已重载);
        释放缓冲(&输出);
    }
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    回复字符串(标识, JSON);
    free(JSON);
}

