#include "ui_plugin.h"

#include <stdio.h>
#include <string.h>

static void 更新差异类型(const char *行, size_t 长度, int *类型)
{
    if (长度 >= 2 && 行[0] == '+' && 行[1] == ' ') {
        *类型 = 1;
    } else if (长度 >= 2 && 行[0] == '-' && 行[1] == ' ') {
        *类型 = 2;
    } else if (长度 >= 2 && 行[0] == ' ' && 行[1] == ' ') {
        *类型 = 3;
    } else if (长度 >= 3 && memcmp(行, "⋯", 3) == 0) {
        *类型 = 0;
    }
}

static void 绘制正文行(ui_context *上下文, const ui_draw_ops *绘制,
                       const ui_chat_message_view *消息, const char *文本,
                       size_t 起始行, size_t 结束行,
                       float 横坐标, float 顶部, ui_color 颜色)
{
    (void)上下文;
    float 基线 = 绘制->基线(绘制->用户, 消息->字体);
    float 行高 = 绘制->行高(绘制->用户, 消息->字体);
    if (结束行 > 消息->行数) {
        结束行 = 消息->行数;
    }
    int 差异类型 = 0;
    if (消息->是差异) {
        for (size_t 索引 = 0; 索引 < 起始行 && 索引 < 消息->行数; 索引++) {
            更新差异类型(文本 + 消息->行起点[索引],
                         消息->行长[索引], &差异类型);
        }
    }
    ui_color 增加背景 = 绘制->主题颜色(绘制->用户, UI_THEME_ACCENT);
    ui_color 删除背景 = 绘制->主题颜色(绘制->用户, UI_THEME_ERROR);
    增加背景.a = 32;
    删除背景.a = 32;
    for (size_t 索引 = 起始行; 索引 < 结束行; 索引++) {
        const char *行 = 文本 + 消息->行起点[索引];
        size_t 长度 = 消息->行长[索引];
        ui_color 行颜色 = 颜色;
        if (消息->是差异) {
            更新差异类型(行, 长度, &差异类型);
            if (差异类型 == 1 || 差异类型 == 2) {
                float 行顶 = 顶部 + (float)索引 * 行高;
                float 背景宽 = 消息->聊天宽 - 消息->边距 - 横坐标 -
                               4.0f * 消息->缩放;
                if (背景宽 > 0.0f) {
                    绘制->填充圆角矩形(
                        绘制->用户,
                        (ui_rect){横坐标, 行顶, 背景宽, 行高},
                        4.0f * 消息->缩放,
                        差异类型 == 1 ? 增加背景 : 删除背景);
                    绘制->填充矩形(
                        绘制->用户,
                        (ui_rect){横坐标, 行顶,
                                  3.0f * 消息->缩放, 行高},
                        差异类型 == 1
                            ? 绘制->主题颜色(绘制->用户, UI_THEME_ACCENT)
                            : 绘制->主题颜色(绘制->用户, UI_THEME_ERROR));
                }
            }
            if (差异类型 == 1) {
                行颜色 = 绘制->主题颜色(绘制->用户, UI_THEME_ACCENT);
            } else if (差异类型 == 2) {
                行颜色 = 绘制->主题颜色(绘制->用户, UI_THEME_ERROR);
            } else if (差异类型 == 3) {
                行颜色 = 绘制->主题颜色(绘制->用户, UI_THEME_MUTED);
            } else if (长度 >= 3 && memcmp(行, "⋯", 3) == 0) {
                行颜色 = 绘制->主题颜色(绘制->用户, UI_THEME_MUTED);
            }
            if (消息->差异高亮 && 消息->差异高亮数量) {
                size_t 行起 = 消息->行起点[索引];
                size_t 行终 = 行起 + 长度;
                for (size_t 范围 = 0; 范围 < 消息->差异高亮数量; 范围++) {
                    const ui_text_span *span = &消息->差异高亮[范围];
                    size_t 起 = span->起点 > 行起 ? span->起点 : 行起;
                    size_t 终 = span->起点 + span->长度;
                    if (终 > 行终) {
                        终 = 行终;
                    }
                    if (终 <= 起) {
                        continue;
                    }
                    float 前缀宽 = 绘制->测量文本(
                        绘制->用户, 消息->字体, 行, 起 - 行起);
                    float 高亮宽 = 绘制->测量文本(
                        绘制->用户, 消息->字体,
                        文本 + 起, 终 - 起);
                    ui_color 深色 = span->类型 == 1
                                        ? 绘制->主题颜色(
                                             绘制->用户, UI_THEME_ACCENT)
                                        : 绘制->主题颜色(
                                             绘制->用户, UI_THEME_ERROR);
                    深色.a = 90;
                    绘制->填充圆角矩形(
                        绘制->用户,
                        (ui_rect){横坐标 + 前缀宽,
                                  顶部 + (float)索引 * 行高,
                                  高亮宽, 行高},
                        3.0f * 消息->缩放, 深色);
                }
            }
        }
        绘制->绘制文本(绘制->用户, 消息->字体, 行, 长度,
                      横坐标, 顶部 + 基线 + (float)索引 * 行高, 行颜色);
    }
}

static bool 匹配全部(ui_context *上下文, ui_chat_role 角色)
{
    (void)上下文;
    (void)角色;
    return true;
}

static void 绘制头像(const ui_chat_message_view *消息,
                     const ui_draw_ops *绘制, float x, float y)
{
    float 直径 = 28.0f * 消息->缩放;
    float 圆心x = x + 直径 * 0.5f;
    float 圆心y = y + 直径 * 0.5f;
    绘制->填充圆形(
        绘制->用户, 圆心x, 圆心y, 直径 * 0.5f,
        绘制->主题颜色(绘制->用户, UI_THEME_PRIMARY_CONTAINER));
    绘制->绘制图标(
        绘制->用户, UI_ICON_SPARKLE,
        (ui_rect){x + 6.0f * 消息->缩放, y + 6.0f * 消息->缩放,
                  直径 - 12.0f * 消息->缩放,
                  直径 - 12.0f * 消息->缩放},
        1.7f * 消息->缩放,
        绘制->主题颜色(绘制->用户, UI_THEME_ON_PRIMARY_CONTAINER));
}

static void 绘制卡片标题(const ui_chat_message_view *消息,
                         const ui_draw_ops *绘制, float x, float y,
                         ui_icon 图标, ui_color 颜色, ui_color 图标色)
{
    float 小 = 消息->缩放;
    float 图标边 = 18.0f * 小;
    if (图标 != UI_ICON_MORE) {
        绘制->绘制图标(
            绘制->用户, 图标,
            (ui_rect){x, y + 2.0f * 小, 图标边, 图标边},
            1.6f * 小, 图标色);
    }
    绘制->绘制文本(
        绘制->用户, UI_FONT_SMALL, 消息->标题, strlen(消息->标题),
        x + (图标 != UI_ICON_MORE ? 26.0f * 小 : 0.0f),
        y + 绘制->基线(绘制->用户, UI_FONT_SMALL) + 2.0f * 小,
        颜色);
}

static void 绘制操作按钮(const ui_chat_message_view *消息,
                         const ui_draw_ops *绘制)
{
    if (!消息->显示操作 || 消息->操作按钮.w <= 0.0f) {
        return;
    }
    float 内 = 6.0f * 消息->缩放;
    绘制->绘制图标(
        绘制->用户, UI_ICON_COPY,
        (ui_rect){消息->操作按钮.x + 内, 消息->操作按钮.y + 内,
                  消息->操作按钮.w - 内 * 2.0f,
                  消息->操作按钮.h - 内 * 2.0f},
        1.2f * 消息->缩放,
        绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
}

static void 绘制消息(ui_context *上下文,
                     const ui_chat_message_view *消息,
                     const ui_draw_ops *绘制)
{
    (void)上下文;
    if (!消息 || !绘制) {
        return;
    }
    float 小 = 消息->缩放;
    float 内边距 = (消息->角色 == UI_CHAT_USER ||
                    消息->角色 == UI_CHAT_ASSISTANT)
                       ? 14.0f * 小
                       : 16.0f * 小;
    const char *文本 = 消息->正文 ? 消息->正文 : "";
    float 小行高 = 绘制->行高(绘制->用户, UI_FONT_SMALL);
    float 标题高 = (消息->标题 && *消息->标题)
                       ? 小行高 + 10.0f * 小
                       : 0.0f;
    float 正文顶部 = 消息->纵坐标 + 内边距 + 标题高;
    if (消息->角色 == UI_CHAT_TOOL_OUTPUT) {
        正文顶部 -= 消息->滚动;
    }

    if (消息->角色 == UI_CHAT_USER) {
        float 左 = 消息->聊天宽 - 消息->边距 - 消息->气泡宽;
        绘制->绘制阴影(
            绘制->用户,
            (ui_rect){左, 消息->纵坐标, 消息->气泡宽, 消息->高度},
            20.0f * 小, 4.0f * 小, (ui_color){0, 0, 0, 90});
        绘制->填充圆角矩形(
            绘制->用户,
            (ui_rect){左, 消息->纵坐标, 消息->气泡宽, 消息->高度},
            20.0f * 小,
            绘制->主题颜色(绘制->用户, UI_THEME_USER));
        绘制正文行(上下文, 绘制, 消息, 文本, 0, 消息->行数,
                   左 + 内边距, 正文顶部,
                   绘制->主题颜色(绘制->用户,
                                  UI_THEME_ON_PRIMARY_CONTAINER));
        return;
    }

    if (消息->角色 == UI_CHAT_ASSISTANT) {
        float 头像x = 消息->边距 + 2.0f * 小;
        float 头像y = 消息->纵坐标 + 4.0f * 小;
        绘制头像(消息, 绘制, 头像x, 头像y);
        float 横坐标 = 消息->边距 + 34.0f * 小 + 内边距;
        绘制操作按钮(消息, 绘制);
        if (消息->标题 && *消息->标题) {
            绘制->绘制文本(
                绘制->用户, UI_FONT_SMALL, 消息->标题,
                strlen(消息->标题), 横坐标,
                消息->纵坐标 + 内边距 +
                    绘制->基线(绘制->用户, UI_FONT_SMALL),
                绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
        }
        绘制正文行(上下文, 绘制, 消息, 文本, 0, 消息->行数,
                   横坐标, 正文顶部,
                   绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
        return;
    }

    if (消息->角色 == UI_CHAT_TIP) {
        for (size_t 索引 = 0; 索引 < 消息->行数; 索引++) {
            float 行宽 = 绘制->测量文本(
                绘制->用户, 消息->字体, 文本 + 消息->行起点[索引],
                消息->行长[索引]);
            float 横坐标 = (消息->聊天宽 - 行宽) * 0.5f;
            绘制->绘制文本(
                绘制->用户, 消息->字体,
                文本 + 消息->行起点[索引], 消息->行长[索引],
                横坐标, 正文顶部 +
                    绘制->基线(绘制->用户, 消息->字体) +
                    (float)索引 * 绘制->行高(绘制->用户, 消息->字体),
                绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
        }
        return;
    }

    float 左 = 消息->边距;
    float 宽 = 消息->聊天宽 - 2.0f * 消息->边距;
    ui_color 背景 = 绘制->主题颜色(绘制->用户, UI_THEME_PANEL);
    ui_color 标题色 = 绘制->主题颜色(绘制->用户, UI_THEME_ACCENT);
    ui_color 正文色 = 绘制->主题颜色(绘制->用户, UI_THEME_TEXT);
    ui_icon 图标 = UI_ICON_TOOL;
    if (消息->角色 == UI_CHAT_REASONING) {
        背景 = 绘制->主题颜色(绘制->用户, UI_THEME_HINT_BG);
        标题色 = 绘制->主题颜色(绘制->用户, UI_THEME_MUTED);
        正文色 = 绘制->主题颜色(绘制->用户, UI_THEME_MUTED);
        图标 = UI_ICON_SPARKLE;
    } else if (消息->角色 == UI_CHAT_TOOL) {
        标题色 = 消息->是错误
                     ? 绘制->主题颜色(绘制->用户, UI_THEME_ERROR)
                     : 绘制->主题颜色(绘制->用户, UI_THEME_ACCENT);
    } else if (消息->角色 == UI_CHAT_TOOL_OUTPUT) {
        背景 = 绘制->主题颜色(绘制->用户, UI_THEME_SURFACE_LOW);
        标题色 = 消息->是错误
                     ? 绘制->主题颜色(绘制->用户, UI_THEME_ERROR)
                     : 绘制->主题颜色(绘制->用户, UI_THEME_MUTED);
    } else if (消息->角色 == UI_CHAT_ERROR) {
        背景 = 绘制->主题颜色(绘制->用户, UI_THEME_ERROR_BG);
        标题色 = 绘制->主题颜色(绘制->用户, UI_THEME_ERROR);
        图标 = UI_ICON_ERROR;
    }

    绘制->绘制阴影(
        绘制->用户,
        (ui_rect){左, 消息->纵坐标, 宽, 消息->高度},
        20.0f * 小, 6.0f * 小, (ui_color){0, 0, 0, 80});
    绘制->填充圆角矩形(
        绘制->用户,
        (ui_rect){左, 消息->纵坐标, 宽, 消息->高度},
        20.0f * 小, 背景);

    float 文本x = 左 + 内边距;
    绘制操作按钮(消息, 绘制);
    if (消息->标题 && *消息->标题) {
        绘制卡片标题(消息, 绘制, 文本x, 消息->纵坐标 + 内边距,
                     图标, 标题色, 标题色);
    }
    bool 裁剪输出 = 消息->角色 == UI_CHAT_TOOL_OUTPUT &&
                    绘制->设置裁剪 && 绘制->清除裁剪;
    size_t 起始行 = 0;
    size_t 结束行 = 消息->行数;
    if (裁剪输出) {
        绘制->设置裁剪(
            绘制->用户,
            (ui_rect){文本x, 消息->纵坐标 + 内边距 + 标题高,
                      宽 - 2.0f * 内边距,
                      消息->高度 - 2.0f * 内边距 - 标题高});
        float 行高 = 绘制->行高(绘制->用户, 消息->字体);
        if (行高 > 0.1f) {
            起始行 = (size_t)(消息->滚动 / 行高);
            float 正文高 = 消息->高度 - 2.0f * 内边距 - 标题高;
            结束行 = 起始行 + (size_t)(正文高 / 行高) + 2;
            if (起始行 > 消息->行数) {
                起始行 = 消息->行数;
            }
            if (结束行 > 消息->行数) {
                结束行 = 消息->行数;
            }
        }
    }
    绘制正文行(上下文, 绘制, 消息, 文本, 起始行, 结束行,
               文本x, 正文顶部, 正文色);
    if (裁剪输出) {
        绘制->清除裁剪(绘制->用户);
    }
}

static const ui_chat_renderer 聊天渲染器 = {
    .标识 = "ui.chat_renderer",
    .匹配 = 匹配全部,
    .绘制 = 绘制消息,
};

static int 应用聊天渲染器(ui_context *上下文, ag_error *错误)
{
    return 添加上下文聊天渲染器(上下文, &聊天渲染器, 错误);
}

const ui_plugin_v1 ag_ui_plugin_chat_renderer = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.chat_renderer",
    .名称 = "聊天渲染器",
    .版本 = "2.0.0",
    .描述 = "通过宿主绘制服务渲染 Material 风格聊天消息。",
    .应用 = 应用聊天渲染器,
};
