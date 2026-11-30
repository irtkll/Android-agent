#include "ui_plugin.h"

#include "插件宿主/util.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    字体_正文 = 0,
    字体_小号,
    字体_标题,
    字体_等宽,
    字体数量,
};

typedef struct 字体状态 {
    FT_Library 库;
    FT_Face 主字体[字体数量];
    FT_Face 备选字体[字体数量];
    bool 已初始化;
} 字体状态;

static const char *const 拉丁候选[] = {
#if defined(__ANDROID__)
    "/system/fonts/Roboto-Regular.ttf",
    "/system/fonts/RobotoStatic-Regular.ttf",
#endif
    "/usr/share/fonts/truetype/roboto/Roboto-Regular.ttf",
    "/usr/share/fonts/truetype/roboto/unhinted/RobotoTTF/Roboto-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
};

static const char *const 中文候选[] = {
#if defined(__ANDROID__)
    "/system/fonts/NotoSansCJK-Regular.ttc",
    "/system/fonts/NotoSansCJK.ttc",
    "/system/fonts/NotoSansSC-Regular.otf",
    "/system/fonts/DroidSansFallback.ttf",
#endif
    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
};

static const char *const 等宽候选[] = {
#if defined(__ANDROID__)
    "/system/fonts/RobotoMono-Regular.ttf",
    "/system/fonts/DroidSansMono.ttf",
    "/system/fonts/CutiveMono.ttf",
#endif
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
    "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf",
};

static const char *查找路径(const char *const *候选, size_t 数量)
{
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        if (access(候选[索引], R_OK) == 0) {
            return 候选[索引];
        }
    }
    return NULL;
}

static long 选择简体字面(FT_Library 库, const char *路径)
{
    FT_Face 探测 = NULL;
    if (FT_New_Face(库, 路径, 0, &探测) != 0) {
        return 0;
    }
    long 字面数量 = 探测->num_faces;
    FT_Done_Face(探测);
    for (long 序号 = 1; 序号 < 字面数量; 序号++) {
        FT_Face 候选 = NULL;
        if (FT_New_Face(库, 路径, 序号, &候选) != 0) {
            continue;
        }
        const char *族名 = 候选->family_name;
        bool 是简体 = 族名 && (strstr(族名, " SC") ||
                               strstr(族名, "Simplified") ||
                               strstr(族名, "SC "));
        FT_Done_Face(候选);
        if (是简体) {
            return 序号;
        }
    }
    return 0;
}

static FT_Face 打开字面(FT_Library 库, const char *路径, int 像素,
                        bool 选简体)
{
    if (!路径) {
        return NULL;
    }
    long 字面 = 选简体 ? 选择简体字面(库, 路径) : 0;
    FT_Face 字体 = NULL;
    if (FT_New_Face(库, 路径, 字面, &字体) != 0) {
        return NULL;
    }
    if (FT_Set_Pixel_Sizes(字体, 0, (FT_UInt)像素) != 0) {
        FT_Done_Face(字体);
        return NULL;
    }
    FT_Select_Charmap(字体, FT_ENCODING_UNICODE);
    return 字体;
}

static void 释放字体状态(字体状态 *状态)
{
    if (!状态) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 字体数量; 索引++) {
        if (状态->主字体[索引]) {
            FT_Done_Face(状态->主字体[索引]);
           状态->主字体[索引] = NULL;
        }
        if (状态->备选字体[索引]) {
            FT_Done_Face(状态->备选字体[索引]);
            状态->备选字体[索引] = NULL;
        }
    }
    if (状态->库) {
        FT_Done_FreeType(状态->库);
        状态->库 = NULL;
    }
    状态->已初始化 = false;
}

static void 销毁字体状态(void *用户)
{
    字体状态 *状态 = (字体状态 *)用户;
    if (!状态) {
        return;
    }
    释放字体状态(状态);
    free(状态);
}

static bool 初始化字体(void *用户, int 正文像素, int 小号像素,
                        int 标题像素, int 等宽像素, ag_error *错误)
{
    字体状态 *状态 = (字体状态 *)用户;
    if (!状态) {
        设置错误(错误, AG_ERR_INVALID, "invalid font state");
        return false;
    }
    const char *拉丁 = 查找路径(拉丁候选,
                                AG_ARRAY_LEN(拉丁候选));
    const char *中文 = 查找路径(中文候选,
                                AG_ARRAY_LEN(中文候选));
    const char *等宽 = 查找路径(等宽候选,
                                AG_ARRAY_LEN(等宽候选));
    if (!拉丁) {
        拉丁 = 中文;
    }
    if (!拉丁) {
        设置错误(错误, AG_ERR_IO, "no usable system font");
        return false;
    }
    if (FT_Init_FreeType(&状态->库) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot initialize FreeType");
        return false;
    }
    int 像素[] = {正文像素, 小号像素, 标题像素, 等宽像素};
    const char *首选[] = {拉丁, 拉丁, 拉丁, 等宽 ? 等宽 : 拉丁};
    for (size_t 索引 = 0; 索引 < 字体数量; 索引++) {
        状态->主字体[索引] = 打开字面(
            状态->库, 首选[索引], 像素[索引], false);
        if (!状态->主字体[索引]) {
            设置错误(错误, AG_ERR_IO, "cannot load font face");
            释放字体状态(状态);
            return false;
        }
        if (中文 && 中文 != 首选[索引]) {
            bool 选简体 = strstr(中文, "CJK") || strstr(中文, ".ttc");
            状态->备选字体[索引] = 打开字面(
                状态->库, 中文, 像素[索引], 选简体);
        }
    }
    状态->已初始化 = true;
    return true;
}

static bool 字体度量(void *用户, ui_font_kind 种类,
                      float *行高, float *基线)
{
    字体状态 *状态 = (字体状态 *)用户;
    if (!状态 || !状态->已初始化 || (size_t)种类 >= 字体数量 ||
        !状态->主字体[种类]) {
        return false;
    }
    *行高 = (float)(状态->主字体[种类]->size->metrics.height >> 6);
    *基线 = (float)(状态->主字体[种类]->size->metrics.ascender >> 6);
    return true;
}

static bool 取字形(void *用户, ui_font_kind 种类, uint32_t 码点,
                    ui_font_glyph *字形)
{
    字体状态 *状态 = (字体状态 *)用户;
    if (!状态 || !字形 || (size_t)种类 >= 字体数量 ||
        !状态->主字体[种类]) {
        return false;
    }
    FT_Face 字体 = 状态->主字体[种类];
    FT_UInt 索引 = FT_Get_Char_Index(字体, 码点);
    if (索引 == 0 && 状态->备选字体[种类]) {
        字体 = 状态->备选字体[种类];
        索引 = FT_Get_Char_Index(字体, 码点);
    }
    if (索引 == 0) {
        字体 = 状态->主字体[种类];
        索引 = FT_Get_Char_Index(字体, '?');
        if (索引 == 0) {
            return false;
        }
    }
    if (FT_Load_Glyph(字体, 索引,
                      FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) {
        return false;
    }
    FT_GlyphSlot 槽 = 字体->glyph;
    *字形 = (ui_font_glyph){
        .宽 = (int)槽->bitmap.width,
        .高 = (int)槽->bitmap.rows,
        .左移 = 槽->bitmap_left,
        .上移 = 槽->bitmap_top,
        .行跨度 = 槽->bitmap.pitch,
        .步进 = (float)槽->advance.x / 64.0f,
        .位图 = 槽->bitmap.buffer,
    };
    return true;
}

static const ui_font_provider 字体提供者 = {
    .标识 = "ui.freetype_font",
    .初始化 = 初始化字体,
    .度量 = 字体度量,
    .取字形 = 取字形,
    .销毁 = 销毁字体状态,
};

static int 应用字体插件(ui_context *上下文, ag_error *错误)
{
    字体状态 *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    int 结果码 = 添加上下文字体提供者(
        上下文, &字体提供者, 状态, 错误);
    if (结果码 != AG_OK) {
        free(状态);
    }
    return 结果码;
}

const ui_plugin_v1 ag_ui_plugin_freetype_font = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.freetype_font",
    .名称 = "FreeType 字体",
    .版本 = "2.0.0",
    .描述 = "提供 Roboto/中文回退字体、度量与字形栅格化。",
    .应用 = 应用字体插件,
};

int 加载字体界面插件(ui_plugin_host *宿主, const ag_config *配置,
                      ag_error *错误)
{
    if (配置 && 配置插件已禁用(配置, ag_ui_plugin_freetype_font.标识, true)) {
        return AG_OK;
    }
    return 加载界面插件(宿主, &ag_ui_plugin_freetype_font, 错误);
}
