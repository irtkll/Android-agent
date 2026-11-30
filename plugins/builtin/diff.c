#include "diff.h"

#include "agent/util_compat.h"
#include "插件宿主/util.h"

#include <stdlib.h>
#include <string.h>

typedef struct 差异行 {
    const char *数据;
    size_t 长度;
} 差异行;

static bool 拆行(const char *文本, size_t 长度, 差异行 **输出,
                size_t *数量, size_t 上限)
{
    *输出 = NULL;
    *数量 = 0;
    if (!文本 || 长度 == 0) {
        return true;
    }
    if (memchr(文本, '\0', 长度)) {
        return false;
    }
    size_t 行数 = 0;
    size_t 位置 = 0;
    while (位置 < 长度) {
        行数++;
        if (行数 > 上限) {
            return false;
        }
        const char *换行 = memchr(文本 + 位置, '\n', 长度 - 位置);
        位置 = 换行 ? (size_t)(换行 - 文本) + 1 : 长度;
    }
    差异行 *行 = 分配内存(行数 * sizeof(差异行));
    if (!行) {
        return false;
    }
    位置 = 0;
    size_t 索引 = 0;
    while (位置 < 长度) {
        const char *换行 = memchr(文本 + 位置, '\n', 长度 - 位置);
        size_t 结束 = 换行 ? (size_t)(换行 - 文本) + 1 : 长度;
        行[索引++] = (差异行){
            .数据 = 文本 + 位置,
            .长度 = 结束 - 位置,
        };
        位置 = 结束;
    }
    *输出 = 行;
    *数量 = 行数;
    return true;
}

static bool 行相等(const 差异行 *左, const 差异行 *右)
{
    return 左->长度 == 右->长度 &&
           memcmp(左->数据, 右->数据, 左->长度) == 0;
}

static bool 追加差异行(ag_buf *缓冲, char 前缀, const 差异行 *行,
                       size_t 最大输出)
{
    size_t 需要 = 1 + 行->长度 + 1;
    if (缓冲->长度 + 需要 > 最大输出) {
        if (缓冲->长度 + 20 <= 最大输出) {
            缓冲追加字符串(缓冲, "…（diff 已截断）\n");
        }
        return false;
    }
    缓冲追加字符(缓冲, 前缀);
    缓冲追加(缓冲, 行->数据, 行->长度);
    if (行->长度 == 0 || 行->数据[行->长度 - 1] != '\n') {
        缓冲追加字符(缓冲, '\n');
    }
    return true;
}

static size_t 统计行数(const char *文本, size_t 长度)
{
    if (!文本 || 长度 == 0) {
        return 0;
    }
    size_t 行数 = 0;
    for (size_t 索引 = 0; 索引 < 长度; 索引++) {
        if (文本[索引] == '\n') {
            行数++;
        }
    }
    if (文本[长度 - 1] != '\n') {
        行数++;
    }
    return 行数;
}

static size_t 行起点(const char *文本, size_t 尾)
{
    size_t 起 = 尾;
    if (起 > 0 && 文本[起 - 1] == '\n') {
        起--;
    }
    while (起 > 0 && 文本[起 - 1] != '\n') {
        起--;
    }
    return 起;
}

bool 统计统一差异行(const char *旧文本, size_t 旧长度,
                    const char *新文本, size_t 新长度,
                    size_t *增加, size_t *删除)
{
    if (!增加 || !删除 || (!旧文本 && 旧长度) || (!新文本 && 新长度)) {
        return false;
    }
    *增加 = 0;
    *删除 = 0;
    const char *旧 = 旧文本 ? 旧文本 : "";
    const char *新 = 新文本 ? 新文本 : "";
    size_t 旧总行数 = 统计行数(旧, 旧长度);
    size_t 新总行数 = 统计行数(新, 新长度);
    size_t 旧位置 = 0;
    size_t 新位置 = 0;
    size_t 前缀 = 0;
    while (旧位置 < 旧长度 && 新位置 < 新长度) {
        const char *旧换行 = memchr(旧 + 旧位置, '\n', 旧长度 - 旧位置);
        const char *新换行 = memchr(新 + 新位置, '\n', 新长度 - 新位置);
        size_t 旧行尾 = 旧换行 ? (size_t)(旧换行 - 旧) + 1 : 旧长度;
        size_t 新行尾 = 新换行 ? (size_t)(新换行 - 新) + 1 : 新长度;
        size_t 旧行长 = 旧行尾 - 旧位置;
        size_t 新行长 = 新行尾 - 新位置;
        if (旧行长 != 新行长 ||
            memcmp(旧 + 旧位置, 新 + 新位置, 旧行长) != 0) {
            break;
        }
        前缀++;
        旧位置 = 旧行尾;
        新位置 = 新行尾;
    }
    size_t 旧尾 = 旧长度;
    size_t 新尾 = 新长度;
    size_t 后缀 = 0;
    while (旧尾 > 旧位置 && 新尾 > 新位置) {
        size_t 旧起 = 行起点(旧, 旧尾);
        size_t 新起 = 行起点(新, 新尾);
        if (旧起 < 旧位置 || 新起 < 新位置) {
            break;
        }
        size_t 旧行长 = 旧尾 - 旧起;
        size_t 新行长 = 新尾 - 新起;
        if (旧行长 != 新行长 ||
            memcmp(旧 + 旧起, 新 + 新起, 旧行长) != 0) {
            break;
        }
        后缀++;
        旧尾 = 旧起;
        新尾 = 新起;
    }
    *删除 = 旧总行数 > 前缀 + 后缀 ? 旧总行数 - 前缀 - 后缀 : 0;
    *增加 = 新总行数 > 前缀 + 后缀 ? 新总行数 - 前缀 - 后缀 : 0;
    return true;
}

char *生成统一差异(const char *旧文本, size_t 旧长度,
                   const char *新文本, size_t 新长度,
                   const char *路径, size_t 最大输出)
{
    if (最大输出 == 0) {
        最大输出 = 64 * 1024;
    }
    差异行 *旧行 = NULL;
    差异行 *新行 = NULL;
    size_t 旧行数 = 0;
    size_t 新行数 = 0;
    bool 成功 = 拆行(旧文本, 旧长度, &旧行, &旧行数, 50000) &&
                拆行(新文本, 新长度, &新行, &新行数, 50000);
    if (!成功) {
        free(旧行);
        free(新行);
        return NULL;
    }

    size_t 前缀 = 0;
    while (前缀 < 旧行数 && 前缀 < 新行数 &&
           行相等(&旧行[前缀], &新行[前缀])) {
        前缀++;
    }
    size_t 后缀 = 0;
    while (后缀 < 旧行数 - 前缀 && 后缀 < 新行数 - 前缀 &&
           行相等(&旧行[旧行数 - 1 - 后缀],
                  &新行[新行数 - 1 - 后缀])) {
        后缀++;
    }
    if (前缀 == 旧行数 && 前缀 == 新行数) {
        free(旧行);
        free(新行);
        return NULL;
    }

    const size_t 上下文 = 3;
    size_t 旧起 = 前缀 > 上下文 ? 前缀 - 上下文 : 0;
    size_t 新起 = 旧起;
    size_t 旧尾 = 旧行数 - 后缀 + 上下文;
    size_t 新尾 = 新行数 - 后缀 + 上下文;
    if (旧尾 > 旧行数) 旧尾 = 旧行数;
    if (新尾 > 新行数) 新尾 = 新行数;
    if (旧尾 < 旧起) 旧尾 = 旧起;
    if (新尾 < 新起) 新尾 = 新起;

    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    const char *名称 = 路径 && *路径 ? 路径 : "file";
    缓冲追加格式(&缓冲, "--- a/%s\n+++ b/%s\n", 名称, 名称);
    size_t 旧计数 = 旧尾 - 旧起;
    size_t 新计数 = 新尾 - 新起;
    缓冲追加格式(&缓冲, "@@ -%zu,%zu +%zu,%zu @@\n",
                 旧计数 ? 旧起 + 1 : 0, 旧计数,
                 新计数 ? 新起 + 1 : 0, 新计数);

    for (size_t 索引 = 旧起; 索引 < 前缀 && 索引 < 旧尾; 索引++) {
        if (!追加差异行(&缓冲, ' ', &旧行[索引], 最大输出)) {
            break;
        }
    }
    for (size_t 索引 = 前缀; 索引 < 旧行数 - 后缀; 索引++) {
        if (!追加差异行(&缓冲, '-', &旧行[索引], 最大输出)) {
            break;
        }
    }
    for (size_t 索引 = 前缀; 索引 < 新行数 - 后缀; 索引++) {
        if (!追加差异行(&缓冲, '+', &新行[索引], 最大输出)) {
            break;
        }
    }
    for (size_t 索引 = 旧行数 - 后缀; 索引 < 旧尾; 索引++) {
        if (!追加差异行(&缓冲, ' ', &旧行[索引], 最大输出)) {
            break;
        }
    }

    free(旧行);
    free(新行);
    if (缓冲.长度 == 0) {
        释放缓冲(&缓冲);
        return NULL;
    }
    return 取出缓冲(&缓冲);
}
