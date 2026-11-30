#include "ui_internal.h"

#include "插件宿主/util.h"
#include "context_usage.h"

#include "yyjson.h"

#include <limits.h>
#include <stdlib.h>

static bool 界面滚动状态路径(应用 *界面, char *输出, size_t 容量)
{
    if (!界面 || !界面->工作区 || !输出 || 容量 == 0) {
        return false;
    }
    char 目录[PATH_MAX];
    if (!拼接路径(目录, sizeof(目录), 界面->工作区, ".agent")) {
        return false;
    }
    return 拼接路径(输出, 容量, 目录, "ui_state.json");
}

static int64_t 取整数(yyjson_val *对象, const char *键, int64_t 默认值)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    return yyjson_is_int(值) ? yyjson_get_sint(值) : 默认值;
}

static bool 取布尔(yyjson_val *对象, const char *键, bool 默认值)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    return yyjson_is_bool(值) ? yyjson_get_bool(值) : 默认值;
}

void 保存界面滚动状态(应用 *界面)
{
    if (!界面 || 界面->滚动恢复等待) {
        return;
    }
    char 路径[PATH_MAX];
    if (!界面滚动状态路径(界面, 路径, sizeof(路径))) {
        return;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_real(文档, 根, "scroll", (double)界面->滚动);
    yyjson_mut_obj_add_bool(文档, 根, "at_bottom", 界面->自动底部);
    yyjson_mut_obj_add_real(文档, 根, "content_height",
                            (double)界面->内容高);
    if (界面->有用量) {
        yyjson_mut_val *用量 = yyjson_mut_obj(文档);
        yyjson_mut_obj_add_int(文档, 用量, "input",
                               界面->上次用量.输入令牌);
        yyjson_mut_obj_add_int(文档, 用量, "output",
                               界面->上次用量.输出令牌);
        yyjson_mut_obj_add_int(文档, 用量, "cache_read",
                               界面->上次用量.缓存读取令牌);
        yyjson_mut_obj_add_int(文档, 用量, "cache_write",
                               界面->上次用量.缓存写入令牌);
        yyjson_mut_obj_add_real(文档, 用量, "cache_rate",
                                界面->上次用量.缓存命中率);
        yyjson_mut_obj_add_bool(文档, 用量, "cache_rate_valid",
                                界面->上次用量.缓存命中率有效);
        yyjson_mut_obj_add_int(文档, 用量, "first_ms",
                               界面->上次用量.首令牌毫秒);
        yyjson_mut_obj_add_int(文档, 用量, "generation_ms",
                               界面->上次用量.生成毫秒);
        yyjson_mut_obj_add_int(文档, 用量, "total_ms",
                               界面->上次用量.总时长毫秒);
        yyjson_mut_obj_add_bool(文档, 用量, "input_exact",
                                界面->上次用量.输入精确);
        yyjson_mut_obj_add_bool(文档, 用量, "output_exact",
                                界面->上次用量.输出精确);
        yyjson_mut_obj_add_bool(文档, 用量, "estimated",
                                界面->上次用量.分类估算);
        yyjson_mut_obj_add_bool(文档, 用量, "valid", true);
        yyjson_mut_val *分类 = yyjson_mut_arr(文档);
        for (size_t 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
            yyjson_mut_arr_add_int(文档, 分类,
                                   界面->上次用量.分类令牌[索引]);
        }
        yyjson_mut_obj_add_val(文档, 用量, "categories", 分类);
        yyjson_mut_obj_add_val(文档, 根, "usage", 用量);
        yyjson_mut_obj_add_real(文档, 根, "tok_s",
                                (double)界面->每秒令牌);
    }
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, 0, &长度);
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        return;
    }
    ag_error 错误;
    清空错误(&错误);
    bool 成功 = 原子写文件(路径, JSON, 长度, &错误);
    free(JSON);
    if (成功) {
        界面->滚动状态脏 = false;
        界面->滚动保存时间 = SDL_GetTicks();
    }
}

void 读取界面滚动状态(应用 *界面)
{
    if (!界面) {
        return;
    }
    char 路径[PATH_MAX];
    if (!界面滚动状态路径(界面, 路径, sizeof(路径)) ||
        !文件存在(路径)) {
        return;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 错误;
    清空错误(&错误);
    if (!文件读取(路径, &数据, 64 * 1024, &错误)) {
        释放缓冲(&数据);
        return;
    }
    yyjson_doc *文档 = yyjson_read(数据.数据, 数据.长度, 0);
    释放缓冲(&数据);
    if (!文档) {
        return;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (根 && yyjson_is_obj(根)) {
        yyjson_val *滚动值 = yyjson_obj_get(根, "scroll");
        yyjson_val *到底部值 = yyjson_obj_get(根, "at_bottom");
        double 滚动 = yyjson_is_num(滚动值) ? yyjson_get_num(滚动值) : 0.0;
        if (滚动 < 0.0 || 滚动 > 1.0e9) {
            滚动 = 0.0;
        }
        界面->恢复滚动 = 滚动;
        界面->恢复到底部 = yyjson_is_bool(到底部值) &&
                           yyjson_get_bool(到底部值);
        界面->滚动恢复等待 = true;
        yyjson_val *用量 = yyjson_obj_get(根, "usage");
        if (yyjson_is_obj(用量) && 取布尔(用量, "valid", false)) {
            初始化用量(&界面->上次用量);
            界面->上次用量.输入令牌 = 取整数(用量, "input", 0);
            界面->上次用量.输出令牌 = 取整数(用量, "output", 0);
            界面->上次用量.缓存读取令牌 =
                取整数(用量, "cache_read", 0);
            界面->上次用量.缓存写入令牌 =
                取整数(用量, "cache_write", 0);
            yyjson_val *缓存率 = yyjson_obj_get(用量, "cache_rate");
            if (yyjson_is_num(缓存率)) {
                界面->上次用量.缓存命中率 = yyjson_get_num(缓存率);
            }
            界面->上次用量.缓存命中率有效 =
                取布尔(用量, "cache_rate_valid", false);
            界面->上次用量.首令牌毫秒 = 取整数(用量, "first_ms", 0);
            界面->上次用量.生成毫秒 =
                取整数(用量, "generation_ms", 0);
            界面->上次用量.总时长毫秒 = 取整数(用量, "total_ms", 0);
            界面->上次用量.输入精确 =
                取布尔(用量, "input_exact", false);
            界面->上次用量.输出精确 =
                取布尔(用量, "output_exact", false);
            界面->上次用量.分类估算 =
                取布尔(用量, "estimated", false);
            界面->上次用量.有效 = true;
            yyjson_val *分类 = yyjson_obj_get(用量, "categories");
            if (yyjson_is_arr(分类)) {
                size_t 数量 = yyjson_arr_size(分类);
                if (数量 > AG_USAGE_CATEGORY_COUNT) {
                    数量 = AG_USAGE_CATEGORY_COUNT;
                }
                for (size_t 索引 = 0; 索引 < 数量; 索引++) {
                    yyjson_val *项 = yyjson_arr_get(分类, 索引);
                    if (yyjson_is_int(项)) {
                        界面->上次用量.分类令牌[索引] =
                            yyjson_get_sint(项);
                    }
                }
            }
            界面->有用量 = true;
            yyjson_val *速度 = yyjson_obj_get(根, "tok_s");
            if (yyjson_is_num(速度) && yyjson_get_num(速度) > 0.0) {
                界面->每秒令牌 = (float)yyjson_get_num(速度);
                界面->速度有效 = true;
            }
            界面->速度估算 = !界面->上次用量.输出精确;
        }
    }
    yyjson_doc_free(文档);
}
