#include "ui_plugin.h"

#include <string.h>

typedef struct 权限布局 {
    ui_rect 面板;
    ui_rect 拒绝按钮;
    ui_rect 允许按钮;
    float 内边距;
    float 标题高;
    float 工具高;
    float 参数高;
    float 按钮高;
} 权限布局;

static void 计算布局(const ui_permission_view *视图,
                     const ui_draw_ops *绘制, 权限布局 *布局)
{
    float 面板宽 = 视图->窗口宽 - 2.0f * 视图->边距;
    float 最大宽 = 620.0f * 视图->缩放;
    if (面板宽 > 最大宽) {
        面板宽 = 最大宽;
    }
    float 内边距 = 24.0f * 视图->缩放;
    float 标题高 = 绘制->行高(绘制->用户, UI_FONT_TITLE) +
                   12.0f * 视图->缩放;
    float 工具高 = 绘制->行高(绘制->用户, UI_FONT_SMALL) +
                   12.0f * 视图->缩放;
    float 参数高 = 视图->参数高度;
    float 最大参数高 = 260.0f * 视图->缩放;
    if (参数高 > 最大参数高) {
        参数高 = 最大参数高;
    }
    float 按钮高 = 52.0f * 视图->缩放;
    float 提示高 = 视图->提示 && *视图->提示
                       ? 绘制->行高(绘制->用户, UI_FONT_SMALL) +
                             12.0f * 视图->缩放
                       : 0.0f;
    float 面板高 = 内边距 * 2.0f + 标题高 + 工具高 + 参数高 +
                   28.0f * 视图->缩放 + 按钮高 + 18.0f * 视图->缩放 +
                   提示高;
    float 可用高 = 视图->有效底 - 视图->安全区顶;
    if (面板高 > 可用高 - 2.0f * 视图->边距) {
        面板高 = 可用高 - 2.0f * 视图->边距;
    }
    布局->内边距 = 内边距;
    布局->标题高 = 标题高;
    布局->工具高 = 工具高;
    布局->参数高 = 参数高;
    布局->按钮高 = 按钮高;
    布局->面板 = (ui_rect){
        .x = (视图->窗口宽 - 面板宽) * 0.5f,
        .y = 视图->安全区顶 + (可用高 - 面板高) * 0.5f,
        .w = 面板宽,
        .h = 面板高,
    };
    float 按钮宽 = (面板宽 - 内边距 * 2.0f - 12.0f * 视图->缩放) * 0.5f;
    float 按钮y = 布局->面板.y + 布局->面板.h - 内边距 - 按钮高;
    布局->拒绝按钮 = (ui_rect){
        布局->面板.x + 内边距, 按钮y, 按钮宽, 按钮高};
    布局->允许按钮 = (ui_rect){
        布局->面板.x + 内边距 + 按钮宽 + 12.0f * 视图->缩放,
        按钮y, 按钮宽, 按钮高};
}

static void 绘制参数(const ui_permission_view *视图,
                     const ui_draw_ops *绘制, float 横坐标, float 顶部,
                     float 高度)
{
    float 行高 = 绘制->行高(绘制->用户, UI_FONT_SMALL);
    float 基线 = 绘制->基线(绘制->用户, UI_FONT_SMALL);
    float 底部 = 顶部 + 高度;
    const char *文本 = 视图->参数 ? 视图->参数 : "";
    for (size_t 索引 = 0; 索引 < 视图->参数行数; 索引++) {
        float 行顶 = 顶部 + (float)索引 * 行高;
        if (行顶 + 行高 > 底部) {
            break;
        }
        绘制->绘制文本(
            绘制->用户, UI_FONT_SMALL,
            文本 + 视图->参数行起点[索引], 视图->参数行长[索引],
            横坐标, 行顶 + 基线,
            绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
    }
}

static void 绘制面板(ui_context *上下文,
                     const ui_permission_view *视图,
                     const ui_draw_ops *绘制)
{
    (void)上下文;
    if (!视图 || !绘制) {
        return;
    }
    权限布局 布局;
    计算布局(视图, 绘制, &布局);
    绘制->绘制阴影(绘制->用户, 布局.面板, 28.0f * 视图->缩放,
                   18.0f * 视图->缩放, (ui_color){0, 0, 0, 150});
    绘制->填充圆角矩形(
        绘制->用户, 布局.面板, 28.0f * 视图->缩放,
        绘制->主题颜色(绘制->用户, UI_THEME_PANEL_LIGHT));

    float 横坐标 = 布局.面板.x + 布局.内边距;
    float 纵坐标 = 布局.面板.y + 布局.内边距;
    const char *标题 = "允许工具运行？";
    绘制->绘制图标(
        绘制->用户, UI_ICON_TOOL,
        (ui_rect){横坐标, 纵坐标 + 2.0f * 视图->缩放,
                  24.0f * 视图->缩放, 24.0f * 视图->缩放},
        2.0f * 视图->缩放,
        绘制->主题颜色(绘制->用户, UI_THEME_ACCENT));
    绘制->绘制文本(
        绘制->用户, UI_FONT_TITLE, 标题, strlen(标题),
        横坐标 + 34.0f * 视图->缩放,
        纵坐标 + 绘制->基线(绘制->用户, UI_FONT_TITLE),
        绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
    纵坐标 += 布局.标题高;

    const char *工具名 = 视图->工具名 ? 视图->工具名 : "";
    绘制->绘制文本(
        绘制->用户, UI_FONT_SMALL, 工具名, strlen(工具名), 横坐标,
        纵坐标 + 绘制->基线(绘制->用户, UI_FONT_SMALL),
        绘制->主题颜色(绘制->用户, UI_THEME_ACCENT));
    纵坐标 += 布局.工具高;

    绘制->填充圆角矩形(
        绘制->用户,
        (ui_rect){横坐标 - 12.0f * 视图->缩放,
                  纵坐标 - 8.0f * 视图->缩放,
                  布局.面板.w - 布局.内边距 * 2.0f +
                      24.0f * 视图->缩放,
                  布局.参数高 + 16.0f * 视图->缩放},
        12.0f * 视图->缩放,
        绘制->主题颜色(绘制->用户, UI_THEME_SURFACE_LOW));
    绘制参数(视图, 绘制, 横坐标, 纵坐标, 布局.参数高);
    纵坐标 += 布局.参数高 + 14.0f * 视图->缩放;

    if (视图->提示 && *视图->提示) {
        float 提示y = 布局.面板.y + 布局.面板.h - 布局.内边距 -
                      布局.按钮高 - 10.0f * 视图->缩放 -
                      绘制->行高(绘制->用户, UI_FONT_SMALL);
        绘制->绘制文本(
            绘制->用户, UI_FONT_SMALL, 视图->提示, strlen(视图->提示),
            横坐标, 提示y + 绘制->基线(绘制->用户, UI_FONT_SMALL),
            绘制->主题颜色(绘制->用户, UI_THEME_ERROR));
    }

    绘制->填充圆角矩形(
        绘制->用户, 布局.拒绝按钮, 布局.按钮高 * 0.5f,
        绘制->主题颜色(绘制->用户, UI_THEME_PANEL));
    绘制->填充圆角矩形(
        绘制->用户, 布局.允许按钮, 布局.按钮高 * 0.5f,
        绘制->主题颜色(绘制->用户, UI_THEME_ACCENT));

    const char *拒绝 = "拒绝";
    const char *允许 = "允许";
    float 拒绝宽 = 绘制->测量文本(
        绘制->用户, UI_FONT_BODY, 拒绝, strlen(拒绝));
    float 允许宽 = 绘制->测量文本(
        绘制->用户, UI_FONT_BODY, 允许, strlen(允许));
    float 按钮基线 = 布局.拒绝按钮.y +
                     (布局.按钮高 -
                      绘制->行高(绘制->用户, UI_FONT_BODY)) *
                         0.5f +
                     绘制->基线(绘制->用户, UI_FONT_BODY);
    绘制->绘制文本(
        绘制->用户, UI_FONT_BODY, 拒绝, strlen(拒绝),
        布局.拒绝按钮.x + (布局.拒绝按钮.w - 拒绝宽) * 0.5f,
        按钮基线, 绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
    绘制->绘制文本(
        绘制->用户, UI_FONT_BODY, 允许, strlen(允许),
        布局.允许按钮.x + (布局.允许按钮.w - 允许宽) * 0.5f,
        按钮基线, 绘制->主题颜色(绘制->用户, UI_THEME_DARK_TEXT));
}

static bool 点击面板(ui_context *上下文,
                     const ui_permission_view *视图,
                     const ui_draw_ops *绘制,
                     float 横坐标, float 纵坐标)
{
    if (!上下文 || !视图 || !绘制) {
        return false;
    }
    权限布局 布局;
    计算布局(视图, 绘制, &布局);
    bool 在允许 = 横坐标 >= 布局.允许按钮.x &&
                  横坐标 <= 布局.允许按钮.x + 布局.允许按钮.w &&
                  纵坐标 >= 布局.允许按钮.y &&
                  纵坐标 <= 布局.允许按钮.y + 布局.允许按钮.h;
    bool 在拒绝 = 横坐标 >= 布局.拒绝按钮.x &&
                  横坐标 <= 布局.拒绝按钮.x + 布局.拒绝按钮.w &&
                  纵坐标 >= 布局.拒绝按钮.y &&
                  纵坐标 <= 布局.拒绝按钮.y + 布局.拒绝按钮.h;
    if (在允许) {
        回答界面授权(上下文, true);
        return true;
    }
    if (在拒绝) {
        回答界面授权(上下文, false);
        return true;
    }
    return 横坐标 >= 布局.面板.x &&
           横坐标 <= 布局.面板.x + 布局.面板.w &&
           纵坐标 >= 布局.面板.y &&
           纵坐标 <= 布局.面板.y + 布局.面板.h;
}

static const ui_permission_panel 权限面板 = {
    .标识 = "ui.permission_panel",
    .绘制 = 绘制面板,
    .点击 = 点击面板,
};

static int 应用权限面板(ui_context *上下文, ag_error *错误)
{
    return 添加上下文权限面板(上下文, &权限面板, 错误);
}

const ui_plugin_v1 ag_ui_plugin_permission_panel = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.permission_panel",
    .名称 = "授权面板",
    .版本 = "1.0.0",
    .描述 = "完整渲染授权弹窗并处理允许/拒绝。",
    .应用 = 应用权限面板,
};
