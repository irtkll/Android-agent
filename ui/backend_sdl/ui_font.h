#ifndef AGENT_UI_FONT_H
#define AGENT_UI_FONT_H

#include "ui_plugin.h"

#include <SDL3/SDL.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct ui_glyph {
    uint32_t 码点;
    int 图集x;
    int 图集y;
    int 宽;
    int 高;
    int 左移;
    int 上移;
    float 步进;
} ui_glyph;

typedef struct ui_font {
    FT_Face 字体;
    const ui_font_provider *提供者;
    void *提供者状态;
    ui_font_kind 种类;
    SDL_Renderer *渲染器;
    SDL_Texture *图集;
    uint8_t *像素;
    int 图集宽;
    int 图集高;
    int 货架x;
    int 货架y;
    int 货架行高;
    SDL_Rect 脏区;
    bool 有脏区;
    bool 图集失效;
    int 像素大小;
    float 行高;
    float 基线;
    ui_glyph *缓存;
    size_t 缓存容量;
    size_t 缓存数量;
} ui_font;

bool 加载字体(ui_font *字体, FT_Library 库, const char *路径,
                  int 像素大小, int 图集尺寸, SDL_Renderer *渲染器);
bool 加载插件字体(ui_font *字体, const ui_font_provider *提供者,
                      void *提供者状态, ui_font_kind 种类,
                      int 像素大小, int 图集尺寸, SDL_Renderer *渲染器);
void 销毁字体(ui_font *字体);

const ui_glyph *获取字形(ui_font *字体, uint32_t 码点);
float 测量文本(ui_font *字体, const char *文本, size_t 长度);
void 绘制文本(ui_font *字体, const char *文本, size_t 长度,
                  float 横坐标, float 基线y, SDL_Color 颜色);
void 刷新字体图集(ui_font *字体);

const char *默认字体路径(void);

#endif
