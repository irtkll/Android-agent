/* frontend.android 的检查点/分支列表：把 App 的 list 请求翻译成
 * checkpoints 插件接口。 */
#include "frontend_internal.h"

#include "agent/checkpoint.h"

#include <stdlib.h>
#include <string.h>

typedef struct 检查点列表请求 {
    const char *工作区;
    const char *类型;
    /* 绑定本身可能是远端调用栈上的临时对象；只保存静态 ops 表指针，
     * 回调返回后不能再解引用绑定。 */
    const ag_checkpoint_ops *操作;
    ag_checkpoint_info *列表;
    size_t 数量;
} 检查点列表请求;

static int 检查点列表回调(const void *接口, void *用户, ag_error *错误)
{
    const ag_checkpoint_binding *绑定 = (const ag_checkpoint_binding *)接口;
    检查点列表请求 *请求 = (检查点列表请求 *)用户;
    if (!绑定 || !绑定->操作 || !绑定->操作->列出 || !请求) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "checkpoint interface unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    请求->操作 = 绑定->操作;
    return 绑定->操作->列出(绑定->状态, 请求->工作区, 请求->类型,
                            &请求->列表, &请求->数量, 错误);
}

char *前端检查点列表JSON(const char *类型)
{
    检查点列表请求 请求 = {
        .工作区 = 前端.工作区,
        .类型 = 类型,
    };
    ag_error 错误;
    清空错误(&错误);
    if (!前端.上下文 ||
        调用插件接口(前端.上下文, "checkpoints", "checkpoints",
                     检查点列表回调, &请求, &错误) != AG_OK) {
        请求.列表 = NULL;
        请求.数量 = 0;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        if (请求.操作 && 请求.操作->释放列表) {
            请求.操作->释放列表(请求.列表, 请求.数量);
        }
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    for (size_t 索引 = 0; 索引 < 请求.数量; 索引++) {
        const ag_checkpoint_info *信息 = &请求.列表[索引];
        yyjson_mut_val *条目 = yyjson_mut_obj(文档);
        yyjson_mut_obj_add_strcpy(文档, 条目, "id", 信息->标识);
        yyjson_mut_obj_add_strcpy(文档, 条目, "kind", 信息->类型);
        yyjson_mut_obj_add_strcpy(文档, 条目, "created_at", 信息->创建时间);
        yyjson_mut_obj_add_uint(文档, 条目, "files",
                                (uint64_t)信息->文件数);
        yyjson_mut_obj_add_bool(文档, 条目, "session", 信息->有会话);
        yyjson_mut_obj_add_strcpy(文档, 条目, "session_id",
                                  信息->会话标识);
        yyjson_mut_obj_add_int(文档, 条目, "turns",
                               信息->有轮次 ? 信息->轮次数 : -1);
        yyjson_mut_arr_append(数组, 条目);
    }
    yyjson_mut_obj_add_val(文档, 根, "items", 数组);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (请求.操作 && 请求.操作->释放列表) {
        请求.操作->释放列表(请求.列表, 请求.数量);
    }
    return JSON;
}

