#include "ui_diff.h"

#include "agent/util_compat.h"
#include "插件宿主/util.h"

#include <stdlib.h>
#include <string.h>

typedef struct 原始差异行 {
    const char *数据;
    size_t 长度;
    char 类型;
    size_t 高亮起;
    size_t 高亮长;
} 原始差异行;

static const char *下一行(const char *位置, const char *结束)
{
    if (!位置 || 位置 >= 结束) {
        return 结束;
    }
    const char *换行 = memchr(位置, '\n', (size_t)(结束 - 位置));
    return 换行 ? 换行 + 1 : 结束;
}

static size_t 行长度(const char *位置, const char *结束)
{
    const char *换行 = memchr(位置, '\n', (size_t)(结束 - 位置));
    return 换行 ? (size_t)(换行 - 位置) : (size_t)(结束 - 位置);
}

static size_t 公共前缀(const char *左, size_t 左长,
                       const char *右, size_t 右长)
{
    size_t 上限 = 左长 < 右长 ? 左长 : 右长;
    size_t 位置 = 0;
    while (位置 < 上限 && 左[位置] == 右[位置]) {
        位置++;
    }
    while (位置 > 0 && 位置 < 左长 &&
           ((unsigned char)左[位置] & 0xC0) == 0x80) {
        位置--;
    }
    return 位置;
}

static size_t 公共后缀(const char *左, size_t 左长,
                       const char *右, size_t 右长)
{
    size_t 上限 = 左长 < 右长 ? 左长 : 右长;
    size_t 位置 = 0;
    while (位置 < 上限 && 左[左长 - 1 - 位置] == 右[右长 - 1 - 位置]) {
        位置++;
    }
    while (位置 > 0 &&
           ((unsigned char)左[左长 - 位置] & 0xC0) == 0x80) {
        位置--;
    }
    return 位置;
}

static void 计算行内差异(原始差异行 *旧行, 原始差异行 *新行)
{
    if (!旧行 || !新行 || 旧行->类型 != '-' || 新行->类型 != '+') {
        return;
    }
    size_t 前缀 = 公共前缀(旧行->数据, 旧行->长度,
                           新行->数据, 新行->长度);
    size_t 后缀 = 公共后缀(旧行->数据, 旧行->长度,
                           新行->数据, 新行->长度);
    if (前缀 + 后缀 > 旧行->长度) {
        后缀 = 旧行->长度 - 前缀;
    }
    if (前缀 + 后缀 > 新行->长度) {
        后缀 = 新行->长度 - 前缀;
    }
    size_t 最大 = 旧行->长度 > 新行->长度 ? 旧行->长度 : 新行->长度;
    if (最大 < 4 || 前缀 + 后缀 < 4 ||
        (前缀 + 后缀) * 2 < 最大) {
        return;
    }
    旧行->高亮起 = 前缀;
    旧行->高亮长 = 旧行->长度 - 前缀 - 后缀;
    新行->高亮起 = 前缀;
    新行->高亮长 = 新行->长度 - 前缀 - 后缀;
    if (旧行->高亮长 == 0) {
        旧行->高亮起 = 0;
    }
    if (新行->高亮长 == 0) {
        新行->高亮起 = 0;
    }
}

static bool 追加行(ag_buf *缓冲, char 前缀,
                   const char *数据, size_t 长度)
{
    if (!缓冲) {
        return false;
    }
    if (前缀) {
        if (!缓冲追加字符(缓冲, 前缀) ||
            !缓冲追加字符(缓冲, ' ')) {
            return false;
        }
    } else if (!缓冲追加字符串(缓冲, "  ")) {
        return false;
    }
    if (长度 && !缓冲追加(缓冲, 数据, 长度)) {
        return false;
    }
    return 缓冲追加字符(缓冲, '\n');
}

static bool 追加高亮(ui_text_span **高亮, size_t *数量, size_t *容量,
                     size_t 起点, size_t 长度, int 类型)
{
    if (!高亮 || !数量 || !容量 || 长度 == 0) {
        return true;
    }
    if (*数量 == *容量) {
        size_t 新容量 = *容量 ? *容量 * 2 : 16;
        ui_text_span *新的 = 重新分配内存(
            *高亮, 新容量 * sizeof(ui_text_span));
        if (!新的) {
            return false;
        }
        *高亮 = 新的;
        *容量 = 新容量;
    }
    (*高亮)[(*数量)++] = (ui_text_span){
        .起点 = 起点,
        .长度 = 长度,
        .类型 = 类型,
    };
    return true;
}

char *生成差异显示(const char *统一差异, ui_text_span **高亮,
                   size_t *高亮数量)
{
    if (高亮) {
        *高亮 = NULL;
    }
    if (高亮数量) {
        *高亮数量 = 0;
    }
    if (!统一差异 || !*统一差异) {
        return NULL;
    }
    const char *结束 = 统一差异 + strlen(统一差异);
    const char *路径 = NULL;
    size_t 路径长度 = 0;
    bool 已进入 = false;
    size_t 块序号 = 0;
    原始差异行 *行 = NULL;
    size_t 行数 = 0;
    size_t 行容量 = 0;
    size_t 增加 = 0;
    size_t 删除 = 0;

    for (const char *位置 = 统一差异; 位置 < 结束;
         位置 = 下一行(位置, 结束)) {
        size_t 长度 = 行长度(位置, 结束);
        if (!已进入) {
            if (长度 >= 4 && memcmp(位置, "+++ ", 4) == 0) {
                已进入 = true;
                const char *名称 = 位置 + 4;
                size_t 名称长 = 长度 - 4;
                if (名称长 > 2 && memcmp(名称, "b/", 2) == 0) {
                    名称 += 2;
                    名称长 -= 2;
                }
                路径 = 名称;
                路径长度 = 名称长;
            }
            continue;
        }
        if (长度 >= 4 && memcmp(位置, "+++ ", 4) == 0) {
            continue;
        }
        if (长度 >= 4 && memcmp(位置, "--- ", 4) == 0) {
            continue;
        }
        if (长度 >= 2 && memcmp(位置, "@@", 2) == 0) {
            if (块序号++ > 0) {
                if (行数 == 行容量) {
                    size_t 新容量 = 行容量 ? 行容量 * 2 : 64;
                    原始差异行 *新的 = 重新分配内存(
                        行, 新容量 * sizeof(原始差异行));
                    if (!新的) {
                        free(行);
                        return NULL;
                    }
                    行 = 新的;
                    行容量 = 新容量;
                }
                行[行数++] = (原始差异行){.类型 = 'G'};
            }
            continue;
        }
        char 类型 = 0;
        const char *数据 = NULL;
        size_t 数据长 = 0;
        if (长度 >= 1 && 位置[0] == '+') {
            类型 = '+';
            数据 = 位置 + 1;
            数据长 = 长度 - 1;
            增加++;
        } else if (长度 >= 1 && 位置[0] == '-') {
            类型 = '-';
            数据 = 位置 + 1;
            数据长 = 长度 - 1;
            删除++;
        } else if (长度 >= 1 && 位置[0] == ' ') {
            类型 = ' ';
            数据 = 位置 + 1;
            数据长 = 长度 - 1;
        } else {
            continue;
        }
        if (行数 == 行容量) {
            size_t 新容量 = 行容量 ? 行容量 * 2 : 64;
            原始差异行 *新的 = 重新分配内存(
                行, 新容量 * sizeof(原始差异行));
            if (!新的) {
                free(行);
                return NULL;
            }
            行 = 新的;
            行容量 = 新容量;
        }
        行[行数++] = (原始差异行){
            .数据 = 数据, .长度 = 数据长, .类型 = 类型};
    }
    if (!已进入 || !行数) {
        free(行);
        return NULL;
    }

    for (size_t 索引 = 0; 索引 < 行数;) {
        if (行[索引].类型 != '-') {
            索引++;
            continue;
        }
        size_t 删除起 = 索引;
        while (索引 < 行数 && 行[索引].类型 == '-') {
            索引++;
        }
        size_t 删除数 = 索引 - 删除起;
        size_t 增加起 = 索引;
        while (索引 < 行数 && 行[索引].类型 == '+') {
            索引++;
        }
        size_t 增加数 = 索引 - 增加起;
        size_t 配对 = 删除数 < 增加数 ? 删除数 : 增加数;
        for (size_t 序号 = 0; 序号 < 配对; 序号++) {
            计算行内差异(&行[删除起 + 序号], &行[增加起 + 序号]);
        }
    }

    ag_buf 缓冲;
    初始化缓冲(&缓冲);
    if (路径 && 路径长度) {
        缓冲追加(&缓冲, 路径, 路径长度);
    } else {
        缓冲追加字符串(&缓冲, "diff");
    }
    缓冲追加格式(&缓冲, "  +%zu -%zu\n", 增加, 删除);

    ui_text_span *范围 = NULL;
    size_t 范围数量 = 0;
    size_t 范围容量 = 0;
    for (size_t 索引 = 0; 索引 < 行数; 索引++) {
        if (行[索引].类型 == 'G') {
            缓冲追加字符串(&缓冲, "⋯\n");
            continue;
        }
        if (缓冲.长度 > 64 * 1024) {
            缓冲追加字符串(&缓冲, "⋯\n");
            break;
        }
        if (行[索引].类型 == ' ') {
            追加行(&缓冲, 0, 行[索引].数据, 行[索引].长度);
            continue;
        }
        char 前缀 = 行[索引].类型;
        size_t 起点 = 缓冲.长度 + 2;
        if (!追加行(&缓冲, 前缀, 行[索引].数据, 行[索引].长度)) {
            break;
        }
        if (行[索引].高亮长 &&
            !追加高亮(&范围, &范围数量, &范围容量,
                      起点 + 行[索引].高亮起, 行[索引].高亮长,
                      行[索引].类型 == '+' ? 1 : 2)) {
            free(范围);
            free(行);
            释放缓冲(&缓冲);
            return NULL;
        }
    }
    free(行);
    if (缓冲.长度 == 0) {
        free(范围);
        释放缓冲(&缓冲);
        return NULL;
    }
    if (高亮) {
        *高亮 = 范围;
    } else {
        free(范围);
    }
    if (高亮数量) {
        *高亮数量 = 范围数量;
    }
    return 取出缓冲(&缓冲);
}
