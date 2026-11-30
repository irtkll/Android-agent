#include "ui_text.h"

#include "插件宿主/util.h"

#include <stdlib.h>
#include <string.h>

void 初始化布局(ui_layout *布局)
{
    if (布局) {
        memset(布局, 0, sizeof(*布局));
    }
}

void 释放布局(ui_layout *布局)
{
    if (!布局) {
        return;
    }
    free(布局->行起点);
    free(布局->行长);
    memset(布局, 0, sizeof(*布局));
}

static bool 添加行(ui_layout *布局, size_t 起点, size_t 长度)
{
    if (布局->行数 == 布局->容量) {
        size_t 容量 = 布局->容量 ? 布局->容量 * 2 : 16;
        size_t *起点数组 = 重新分配内存(布局->行起点, 容量 * sizeof(size_t));
        if (!起点数组) {
            return false;
        }
        布局->行起点 = 起点数组;
        size_t *长度数组 = 重新分配内存(布局->行长, 容量 * sizeof(size_t));
        if (!长度数组) {
            return false;
        }
        布局->行长 = 长度数组;
        布局->容量 = 容量;
    }
    布局->行起点[布局->行数] = 起点;
    布局->行长[布局->行数] = 长度;
    布局->行数++;
    return true;
}

static float 单字前进(ui_font *字体, uint32_t 码点)
{
    if (码点 == '\t') {
        const ui_glyph *空格 = 获取字形(字体, ' ');
        float 空格宽 = 空格 ? 空格->步进 : (float)字体->像素大小 * 0.5f;
        return 空格宽 * 4.0f;
    }
    if (码点 < 0x20) {
        return 0.0f;
    }
    const ui_glyph *字形 = 获取字形(字体, 码点);
    return 字形 ? 字形->步进 : (float)字体->像素大小 * 0.5f;
}

bool 构建布局(ui_layout *布局, ui_font *字体, const char *文本,
              size_t 长度, float 最大宽度)
{
    if (!布局 || !字体) {
        return false;
    }
    布局->行数 = 0;
    布局->高度 = 0.0f;
    布局->最大宽度 = 最大宽度;
    if (!文本 || 长度 == 0) {
        return true;
    }
    if (最大宽度 < 1.0f) {
        最大宽度 = 1.0f;
    }

    size_t 行起 = 0;
    size_t 位置 = 0;
    size_t 最近空格 = 0;
    bool 有空格 = false;
    float 行宽 = 0.0f;

    while (位置 < 长度) {
        uint32_t 码点 = 0;
        int 步长 = UTF8解码(文本 + 位置, 长度 - 位置, &码点);
        if (步长 <= 0) {
            break;
        }
        if (码点 == '\r') {
            位置 += (size_t)步长;
            continue;
        }
        if (码点 == '\n') {
            if (!添加行(布局, 行起, 位置 - 行起)) {
                return false;
            }
            位置 += (size_t)步长;
            行起 = 位置;
            行宽 = 0.0f;
            有空格 = false;
            continue;
        }
        float 前进 = 单字前进(字体, 码点);
        if (行宽 + 前进 > 最大宽度 && 位置 > 行起) {
            if (有空格 && 最近空格 > 行起) {
                size_t 断点 = 最近空格;
                while (断点 > 行起 && 文本[断点 - 1] == ' ') {
                    断点--;
                }
                if (!添加行(布局, 行起, 断点 - 行起)) {
                    return false;
                }
                行起 = 最近空格;
                行宽 = 测量文本(字体, 文本 + 行起, 位置 - 行起);
                有空格 = false;
            } else {
                if (!添加行(布局, 行起, 位置 - 行起)) {
                    return false;
                }
                行起 = 位置;
                行宽 = 0.0f;
                有空格 = false;
            }
        }
        行宽 += 前进;
        if (码点 == ' ') {
            最近空格 = 位置 + (size_t)步长;
            有空格 = true;
        }
        位置 += (size_t)步长;
    }

    if (位置 > 行起) {
        if (!添加行(布局, 行起, 位置 - 行起)) {
            return false;
        }
    }
    布局->高度 = (float)布局->行数 * 字体->行高;
    return true;
}
