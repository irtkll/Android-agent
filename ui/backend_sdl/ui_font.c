#include "ui_font.h"

#include "插件宿主/util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint32_t 码点哈希(uint32_t 码点)
{
    uint32_t 值 = 码点;
    值 ^= 值 >> 16;
    值 *= 0x7feb352du;
    值 ^= 值 >> 15;
    值 *= 0x846ca68bu;
    值 ^= 值 >> 16;
    return 值;
}

static bool 选择字面(FT_Library 库, const char *路径, FT_Face *输出)
{
    FT_Face 首选 = NULL;
    FT_Face 候选 = NULL;
    if (FT_New_Face(库, 路径, 0, &首选) != 0) {
        return false;
    }
    long 字面数量 = 首选->num_faces > 0 ? 首选->num_faces : 1;
    int 选中 = 0;
    for (long 序号 = 2; 序号 < 字面数量; 序号++) {
        if (FT_New_Face(库, 路径, 序号, &候选) != 0) {
            continue;
        }
        const char *族名 = 候选->family_name;
        bool 是简体 = 族名 && (strstr(族名, " SC") || strstr(族名, "Simplified") ||
                               strstr(族名, "SC "));
        FT_Done_Face(候选);
        候选 = NULL;
        if (是简体) {
            选中 = (int)序号;
            break;
        }
    }
    if (选中 != 0) {
        FT_Done_Face(首选);
        if (FT_New_Face(库, 路径, 选中, &首选) != 0) {
            return false;
        }
    }
    FT_Select_Charmap(首选, FT_ENCODING_UNICODE);
    *输出 = 首选;
    return true;
}

static void 图集重置(ui_font *字体)
{
    memset(字体->像素, 0, (size_t)字体->图集宽 * 字体->图集高 * 4);
    memset(字体->缓存, 0, 字体->缓存容量 * sizeof(ui_glyph));
    字体->缓存数量 = 0;
    字体->货架x = 1;
    字体->货架y = 1;
    字体->货架行高 = 0;
    字体->有脏区 = true;
    字体->脏区 = (SDL_Rect){0, 0, 字体->图集宽, 字体->图集高};
    SDL_UpdateTexture(字体->图集, NULL, 字体->像素, 字体->图集宽 * 4);
}

static bool 图集腾位(ui_font *字体, int 宽, int 高)
{
    if (宽 + 2 > 字体->图集宽 || 高 + 2 > 字体->图集高) {
        return false;
    }
    if (字体->货架x + 宽 + 1 > 字体->图集宽) {
        字体->货架x = 1;
        字体->货架y += 字体->货架行高 + 1;
        字体->货架行高 = 0;
    }
    if (字体->货架y + 高 + 1 > 字体->图集高) {
        图集重置(字体);
        return false;
    }
    return true;
}

static ui_glyph *缓存槽(ui_font *字体, uint32_t 码点, bool 创建)
{
    if (字体->缓存容量 == 0) {
        return NULL;
    }
    size_t 掩码 = 字体->缓存容量 - 1;
    size_t 位置 = 码点哈希(码点) & 掩码;
    for (size_t 探测 = 0; 探测 < 字体->缓存容量; 探测++) {
        ui_glyph *槽 = &字体->缓存[位置];
        if (槽->码点 == 码点) {
            return 槽;
        }
        if (槽->码点 == 0) {
            if (!创建) {
                return NULL;
            }
            槽->码点 = 码点;
            字体->缓存数量++;
            return 槽;
        }
        位置 = (位置 + 1) & 掩码;
    }
    return NULL;
}

static bool 初始化字体图集(ui_font *字体, int 图集尺寸,
                         SDL_Renderer *渲染器)
{
    字体->渲染器 = 渲染器;
    字体->图集宽 = 图集尺寸;
    字体->图集高 = 图集尺寸;
    字体->像素 = calloc((size_t)图集尺寸 * 图集尺寸, 4);
    字体->缓存容量 = 16384;
    字体->缓存 = calloc(字体->缓存容量, sizeof(ui_glyph));
    字体->图集 = SDL_CreateTexture(渲染器, SDL_PIXELFORMAT_RGBA32,
                                   SDL_TEXTUREACCESS_STREAMING,
                                   图集尺寸, 图集尺寸);
    if (!字体->像素 || !字体->缓存 || !字体->图集) {
        销毁字体(字体);
        return false;
    }
    SDL_SetTextureBlendMode(字体->图集, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(字体->图集, SDL_SCALEMODE_LINEAR);
    字体->货架x = 1;
    字体->货架y = 1;
    图集重置(字体);
    return true;
}

bool 加载字体(ui_font *字体, FT_Library 库, const char *路径,
                  int 像素大小, int 图集尺寸, SDL_Renderer *渲染器)
{
    memset(字体, 0, sizeof(*字体));
    if (!路径 || !渲染器 || 像素大小 <= 0) {
        return false;
    }
    if (!选择字面(库, 路径, &字体->字体)) {
        return false;
    }
    if (FT_Set_Pixel_Sizes(字体->字体, 0, (FT_UInt)像素大小) != 0) {
        FT_Done_Face(字体->字体);
        memset(字体, 0, sizeof(*字体));
        return false;
    }
    字体->像素大小 = 像素大小;
    字体->行高 = (float)(字体->字体->size->metrics.height >> 6);
    字体->基线 = (float)(字体->字体->size->metrics.ascender >> 6);
    if (字体->行高 < 字体->基线) {
        字体->行高 = 字体->基线 + 4.0f;
    }
    return 初始化字体图集(字体, 图集尺寸, 渲染器);
}

bool 加载插件字体(ui_font *字体, const ui_font_provider *提供者,
                      void *提供者状态, ui_font_kind 种类,
                      int 像素大小, int 图集尺寸, SDL_Renderer *渲染器)
{
    memset(字体, 0, sizeof(*字体));
    if (!提供者 || !渲染器 || 像素大小 <= 0) {
        return false;
    }
    float 行高 = 0.0f;
    float 基线 = 0.0f;
    if (!提供者->度量(提供者状态, 种类, &行高, &基线)) {
        return false;
    }
    字体->提供者 = 提供者;
    字体->提供者状态 = 提供者状态;
    字体->种类 = 种类;
    字体->像素大小 = 像素大小;
    字体->行高 = 行高;
    字体->基线 = 基线;
    if (字体->行高 < 字体->基线) {
        字体->行高 = 字体->基线 + 4.0f;
    }
    return 初始化字体图集(字体, 图集尺寸, 渲染器);
}

void 销毁字体(ui_font *字体)
{
    if (!字体) {
        return;
    }
    if (字体->图集) {
        SDL_DestroyTexture(字体->图集);
    }
    if (字体->字体) {
        FT_Done_Face(字体->字体);
    }
    free(字体->像素);
    free(字体->缓存);
    memset(字体, 0, sizeof(*字体));
}

static ui_glyph *生成字形(ui_font *字体, uint32_t 码点)
{
    int 宽 = 0;
    int 高 = 0;
    int 左移 = 0;
    int 上移 = 0;
    int 行跨度 = 0;
    float 步进 = 0.0f;
    const uint8_t *位图 = NULL;

    if (字体->提供者) {
        ui_font_glyph 字形;
        memset(&字形, 0, sizeof(字形));
        if (!字体->提供者->取字形(字体->提供者状态, 字体->种类,
                                    码点, &字形)) {
            return NULL;
        }
        宽 = 字形.宽;
        高 = 字形.高;
        左移 = 字形.左移;
        上移 = 字形.上移;
        行跨度 = 字形.行跨度;
        步进 = 字形.步进;
        位图 = 字形.位图;
    } else {
        FT_UInt 索引 = FT_Get_Char_Index(字体->字体, 码点);
        if (索引 == 0) {
            if (码点 != '?') {
                索引 = FT_Get_Char_Index(字体->字体, '?');
                码点 = '?';
            }
            if (索引 == 0) {
                return 缓存槽(字体, ' ', true);
            }
        }
        if (FT_Load_Glyph(字体->字体, 索引,
                          FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) {
            return NULL;
        }
        FT_GlyphSlot 字形 = 字体->字体->glyph;
        宽 = (int)字形->bitmap.width;
        高 = (int)字形->bitmap.rows;
        左移 = 字形->bitmap_left;
        上移 = 字形->bitmap_top;
        行跨度 = 字形->bitmap.pitch;
        步进 = (float)字形->advance.x / 64.0f;
        位图 = 字形->bitmap.buffer;
    }

    ui_glyph *槽 = 缓存槽(字体, 码点, true);
    if (!槽) {
        return NULL;
    }
    *槽 = (ui_glyph){
        .码点 = 码点,
        .宽 = 宽,
        .高 = 高,
        .左移 = 左移,
        .上移 = 上移,
        .步进 = 步进,
    };
    if (宽 <= 0 || 高 <= 0) {
        return 槽;
    }
    if (!位图 || 行跨度 <= 0 || 宽 > 字体->图集宽 ||
        高 > 字体->图集高) {
        return NULL;
    }
    if (!图集腾位(字体, 宽, 高)) {
        /* 图集腾位同时用 false 表示“已重置，可重试”和“这个字形永远放不下”。
         * 后者必须直接失败，否则递归会无限增长。 */
        if (宽 + 2 > 字体->图集宽 || 高 + 2 > 字体->图集高) {
            return NULL;
        }
        /* The atlas was reset; the slot we just wrote is gone. */
        return 生成字形(字体, 码点);
    }
    int 横坐标 = 字体->货架x;
    int 纵坐标 = 字体->货架y;
    字体->货架x += 宽 + 1;
    if (高 > 字体->货架行高) {
        字体->货架行高 = 高;
    }
    for (int 行 = 0; 行 < 高; 行++) {
        const uint8_t *来源 = 位图 + 行 * 行跨度;
        uint8_t *目标 = 字体->像素 + ((size_t)(纵坐标 + 行) * 字体->图集宽 + 横坐标) * 4;
        for (int 列 = 0; 列 < 宽; 列++) {
            uint8_t 覆盖 = 来源[列];
            目标[列 * 4 + 0] = 255;
            目标[列 * 4 + 1] = 255;
            目标[列 * 4 + 2] = 255;
            目标[列 * 4 + 3] = 覆盖;
        }
    }
    if (字体->有脏区) {
        int 右 = AG_MAX(字体->脏区.x + 字体->脏区.w, 横坐标 + 宽);
        int 下 = AG_MAX(字体->脏区.y + 字体->脏区.h, 纵坐标 + 高);
        字体->脏区.x = AG_MIN(字体->脏区.x, 横坐标);
        字体->脏区.y = AG_MIN(字体->脏区.y, 纵坐标);
        字体->脏区.w = 右 - 字体->脏区.x;
        字体->脏区.h = 下 - 字体->脏区.y;
    } else {
        字体->脏区 = (SDL_Rect){横坐标, 纵坐标, 宽, 高};
        字体->有脏区 = true;
    }    槽->图集x = 横坐标;
    槽->图集y = 纵坐标;
    return 槽;
}

const ui_glyph *获取字形(ui_font *字体, uint32_t 码点)
{
    if (!字体 || 码点 == 0) {
        return NULL;
    }
    ui_glyph *槽 = 缓存槽(字体, 码点, false);
    if (槽) {
        return 槽;
    }
    return 生成字形(字体, 码点);
}

float 测量文本(ui_font *字体, const char *文本, size_t 长度)
{
    if (!字体 || !文本) {
        return 0.0f;
    }
    float 宽 = 0.0f;
    size_t 位置 = 0;
    while (位置 < 长度) {
        uint32_t 码点 = 0;
        int 步长 = UTF8解码(文本 + 位置, 长度 - 位置, &码点);
        if (步长 <= 0) {
            break;
        }
        if (码点 == '\n' || 码点 == '\r') {
            break;
        }
        if (码点 == '\t') {
            for (int 索引 = 0; 索引 < 4; 索引++) {
                const ui_glyph *空格 = 获取字形(字体, ' ');
                宽 += 空格 ? 空格->步进 : 字体->像素大小 * 0.5f;
            }
        } else if (码点 >= 0x20) {
            const ui_glyph *字形 = 获取字形(字体, 码点);
            宽 += 字形 ? 字形->步进 : 字体->像素大小 * 0.5f;
        }
        位置 += (size_t)步长;
    }
    return 宽;
}

void 绘制文本(ui_font *字体, const char *文本, size_t 长度,
                  float 横坐标, float 基线y, SDL_Color 颜色)
{
    if (!字体 || !文本) {
        return;
    }
    刷新字体图集(字体);
    SDL_SetTextureColorMod(字体->图集, 颜色.r, 颜色.g, 颜色.b);
    SDL_SetTextureAlphaMod(字体->图集, 颜色.a);
    float 笔x = 横坐标;
    size_t 位置 = 0;
    while (位置 < 长度) {
        uint32_t 码点 = 0;
        int 步长 = UTF8解码(文本 + 位置, 长度 - 位置, &码点);
        if (步长 <= 0) {
            break;
        }
        if (码点 == '\n' || 码点 == '\r') {
            break;
        }
        if (码点 == '\t') {
            const ui_glyph *空格 = 获取字形(字体, ' ');
            for (int 索引 = 0; 索引 < 4; 索引++) {
                笔x += 空格 ? 空格->步进 : 字体->像素大小 * 0.5f;
            }
        } else if (码点 >= 0x20) {
            const ui_glyph *字形 = 获取字形(字体, 码点);
            if (!字形) {
                位置 += (size_t)步长;
                continue;
            }
            if (字形->宽 > 0 && 字形->高 > 0) {
                SDL_FRect 目标 = {
                    .x = 笔x + (float)字形->左移,
                    .y = 基线y - (float)字形->上移,
                    .w = (float)字形->宽,
                    .h = (float)字形->高,
                };
                SDL_FRect 来源 = {
                    .x = (float)字形->图集x,
                    .y = (float)字形->图集y,
                    .w = (float)字形->宽,
                    .h = (float)字形->高,
                };
                SDL_RenderTexture(字体->渲染器, 字体->图集, &来源, &目标);
            }
            笔x += 字形->步进;
        }
        位置 += (size_t)步长;
    }
    SDL_SetTextureColorMod(字体->图集, 255, 255, 255);
    SDL_SetTextureAlphaMod(字体->图集, 255);
}

void 刷新字体图集(ui_font *字体)
{
    if (!字体 || !字体->有脏区) {
        return;
    }
    SDL_Rect 区域 = 字体->脏区;
    uint8_t *起点 = 字体->像素 + ((size_t)区域.y * 字体->图集宽 + 区域.x) * 4;
    SDL_UpdateTexture(字体->图集, &区域, 起点, 字体->图集宽 * 4);
    字体->有脏区 = false;
}

const char *默认字体路径(void)
{
    static const char *候选[] = {
#if defined(__ANDROID__)
        "/system/fonts/NotoSansCJK-Regular.ttc",
        "/system/fonts/NotoSansCJK.ttc",
        "/system/fonts/NotoSansSC-Regular.otf",
        "/system/fonts/DroidSansFallback.ttf",
        "/system/fonts/Roboto-Regular.ttf",
#endif
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
    };
    for (size_t 索引 = 0; 索引 < AG_ARRAY_LEN(候选); 索引++) {
        if (access(候选[索引], R_OK) == 0) {
            return 候选[索引];
        }
    }
    return NULL;
}
