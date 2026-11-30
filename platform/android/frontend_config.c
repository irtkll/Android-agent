/* frontend.android 的配置域：读取/规范化/应用 config.json、模型档案与
 * 思考档位。 */
#include "frontend_internal.h"

#include "agent/config.h"
#include "agent/reasoning.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool 确保活动会话(void);
bool 运行时任意运行中(void);
int 运行时重建空闲(ag_error *错误);
int 运行时读取模型配置(const char *工作区, const char *标识,
                       char *档案, size_t 档案容量,
                       char *思考, size_t 思考容量, ag_error *错误);

int 读取配置文件(const char *路径, ag_config *目标)
{
    初始化配置(目标);
    配置默认值(目标);
    bool 存在 = access(路径, R_OK) == 0;
    if (存在) {
        ag_error 错误;
        清空错误(&错误);
        if (加载配置(目标, 路径, &错误) != AG_OK) {
            释放配置(目标);
            初始化配置(目标);
            配置默认值(目标);
            应用配置环境(目标);
            配置产品默认值(目标);
            return -1;
        }
    }
    应用配置环境(目标);
    配置产品默认值(目标);
    return 存在 ? 1 : 0;
}

int 读取运行配置(ag_config *目标)
{
    return 读取配置文件(前端.配置路径, 目标);
}

/* 旧版本写入的配置可能包含已删除字段；加载成功后按当前结构重写一次，
 * 磁盘上的配置只保留当前字段。 */
static void 规范化配置文件(void)
{
    ag_error 错误;
    清空错误(&错误);
    char *标准 = 序列化配置(&前端.配置, &错误);
    if (!标准) {
        return;
    }
    ag_buf 现有;
    初始化缓冲(&现有);
    bool 已读取 = 文件读取(前端.配置路径, &现有, 1024 * 1024, &错误);
    size_t 长度 = strlen(标准);
    bool 相同 = 已读取 && 现有.长度 == 长度 &&
                (长度 == 0 || memcmp(现有.数据, 标准, 长度) == 0);
    if (已读取 && !相同) {
        清空错误(&错误);
        (void)保存配置(&前端.配置, 前端.配置路径, &错误);
    }
    释放缓冲(&现有);
    free(标准);
}

void 加载运行配置(void)
{
    int 结果 = 读取运行配置(&前端.配置);
    char 真实[PATH_MAX];
    if (realpath(前端.工作区, 真实)) {
        复制字符串(前端.工作区, 真实, sizeof(前端.工作区));
    }
    if (结果 < 0) {
        fprintf(stderr, "load config failed: %s; keeping defaults and "
                        "preserving the existing file\n",
                前端.配置路径);
        return;
    }
    if (结果 == 0) {
        ag_error 错误;
        清空错误(&错误);
        保存配置(&前端.配置, 前端.配置路径, &错误);
        return;
    }
    规范化配置文件();
}


char *生成思考档位JSON(yyjson_val *参数)
{
    const ag_model_profile *档案 = 取当前模型档案(&前端.配置);
    const char *提供者 = 取字符串(参数, "provider");
    const char *模型 = 取字符串(参数, "model");
    const char *基础地址 = 取字符串(参数, "base_url");
    if (!提供者) {
        提供者 = 档案 ? 档案->提供者名称 : 前端.配置.提供者名称;
    }
    if (!模型) {
        模型 = 档案 ? 档案->模型 : 前端.配置.模型;
    }
    if (!基础地址) {
        基础地址 = 档案 ? 档案->基础地址 : 前端.配置.基础地址;
    }
    const ag_reasoning_profile *档位 =
        选择思考档位(提供者, 模型, 基础地址);
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return NULL;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "default", 档位->默认值);
    yyjson_mut_val *选项 = yyjson_mut_arr(文档);
    for (size_t 索引 = 0; 索引 < 档位->数量; 索引++) {
        yyjson_mut_val *项 = yyjson_mut_obj(文档);
        yyjson_mut_obj_add_strcpy(文档, 项, "label",
                                  档位->选项[索引].标签);
        yyjson_mut_obj_add_strcpy(文档, 项, "value",
                                  档位->选项[索引].值);
        yyjson_mut_arr_append(选项, 项);
    }
    yyjson_mut_obj_add_val(文档, 根, "options", 选项);
    yyjson_mut_val *别名 = yyjson_mut_obj(文档);
    static const char *const 候选[] = {
        "auto", "none", "off", "minimal", "low",
        "medium", "high", "max", "xhigh",
    };
    for (size_t 索引 = 0; 索引 < sizeof(候选) / sizeof(候选[0]); 索引++) {
        yyjson_mut_obj_add_strcpy(
            文档, 别名, 候选[索引],
            规范化思考强度(档位, 候选[索引]));
    }
    yyjson_mut_obj_add_val(文档, 根, "aliases", 别名);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    return JSON;
}


void 处理配置(uint64_t 标识)
{
    const ag_config *配置 = 取代理配置(前端.上下文);
    ag_error 错误;
    清空错误(&错误);
    char *JSON = 序列化配置(配置 ? 配置 : &前端.配置, &错误);
    if (!JSON) {
        回复错误(标识, 错误.消息[0] ? 错误.消息 : "cannot serialize config");
        return;
    }
    回复字符串(标识, JSON);
    free(JSON);
}

void 处理应用配置(uint64_t 标识, yyjson_val *参数)
{
    const char *JSON = 取字符串(参数, "json");
    if (!JSON) {
       回复布尔(标识, false);
        return;
    }
    size_t JSON长度 = strlen(JSON);
    yyjson_doc *校验 = yyjson_read(JSON, JSON长度, 0);
    if (!校验 || !yyjson_is_obj(yyjson_doc_get_root(校验))) {
        if (校验) {
            yyjson_doc_free(校验);
        }
        回复布尔(标识, false);
        return;
    }
    yyjson_doc_free(校验);

    /* 先写临时文件并完整解析，成功后才替换正式配置。旧实现直接覆盖
     * config.json，解析失败时读取方回退默认值，下一次保存会把空密钥写回。 */
    char 临时路径[PATH_MAX];
    if (snprintf(临时路径, sizeof(临时路径), "%s.new", 前端.配置路径) >=
        (int)sizeof(临时路径)) {
        回复布尔(标识, false);
        return;
    }
    ag_error 写错误;
    清空错误(&写错误);
    if (!原子写文件(临时路径, JSON, JSON长度, &写错误)) {
        回复布尔(标识, false);
        return;
    }
    ag_config 新配置;
    int 读取结果 = 读取配置文件(临时路径, &新配置);
    if (读取结果 != 1) {
        unlink(临时路径);
        释放配置(&新配置);
        回复布尔(标识, false);
        return;
    }
    if (运行时任意运行中()) {
        if (rename(临时路径, 前端.配置路径) != 0) {
            unlink(临时路径);
            释放配置(&新配置);
            回复布尔(标识, false);
            return;
        }
        释放配置(&新配置);
        atomic_store(&前端.配置待重载, true);
        回复布尔(标识, true);
        return;
    }
    ag_error 错误;
    清空错误(&错误);
    int 重建码 = 运行时重建空闲(&错误);
    if (重建码 != AG_OK) {
        fprintf(stderr, "apply_config rebuild failed: %d %s\n",
                重建码, 错误.消息[0] ? 错误.消息 : "-");
        释放配置(&新配置);
        unlink(临时路径);
        回复布尔(标识, false);
        return;
    }
    int 设置码 = 设置代理配置(前端.上下文, &新配置, &错误);
    if (设置码 != AG_OK) {
        fprintf(stderr, "apply_config set failed: %d %s\n",
                设置码, 错误.消息[0] ? 错误.消息 : "-");
        释放配置(&新配置);
        unlink(临时路径);
        回复布尔(标识, false);
        return;
    }
    bool 落盘 = rename(临时路径, 前端.配置路径) == 0;
    if (!落盘) {
        unlink(临时路径);
    }
    释放配置(&前端.配置);
    前端.配置 = 新配置;
    atomic_store(&前端.配置待重载, false);
    确保活动会话();
    回复布尔(标识, 落盘);
}


void 处理模型(uint64_t 标识, yyjson_val *参数)
{
    const char *会话 = 取字符串(参数, "id");
    if (!会话) {
        回复错误(标识, "missing session");
        return;
    }
    char 档案[128] = {0};
    char 思考强度[32] = {0};
    ag_error 错误;
    清空错误(&错误);
    if (运行时读取模型配置(前端.工作区, 会话, 档案, sizeof(档案),
                             思考强度, sizeof(思考强度),
                             &错误) != AG_OK) {
        回复错误(标识, 错误.消息[0] ? 错误.消息 : "cannot read model");
        return;
    }
    const ag_config *全局 = 取代理配置(前端.上下文);
    if (!全局) {
        回复错误(标识, "config unavailable");
        return;
    }
    const ag_model_profile *档案项 = 按名称取模型档案(全局, 档案);
    const char *模型 = 档案项 && 档案项->模型 ? 档案项->模型 : 全局->模型;
    const char *提供者 = 档案项 && 档案项->提供者名称
                             ? 档案项->提供者名称 : 全局->提供者名称;
    const char *思考 = 思考强度[0]
                           ? 思考强度
                           : (档案项 && 档案项->思考强度
                                  ? 档案项->思考强度 : 全局->思考强度);
    int 上下文窗口 = 档案项 ? 档案项->上下文窗口 : 全局->上下文窗口;
    int 最大令牌 = 档案项 ? 档案项->最大令牌 : 全局->最大令牌;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        回复错误(标识, "out of memory");
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "profile", 档案);
    yyjson_mut_obj_add_strcpy(文档, 根, "provider",
                              提供者 ? 提供者 : "");
    yyjson_mut_obj_add_strcpy(文档, 根, "model", 模型 ? 模型 : "");
    yyjson_mut_obj_add_int(文档, 根, "context_window", 上下文窗口);
    yyjson_mut_obj_add_int(文档, 根, "max_tokens", 最大令牌);
    yyjson_mut_obj_add_strcpy(文档, 根, "reasoning_effort",
                              思考 ? 思考 : "auto");
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    回复字符串(标识, JSON);
    free(JSON);
}

