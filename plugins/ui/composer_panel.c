#include "ui_plugin.h"

#include "插件宿主/util.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum 弹出类型 {
    弹出_无 = 0,
    弹出_模型,
    弹出_上下文,
    弹出_思考,
    弹出_模式,
} 弹出类型;

static 弹出类型 当前弹出 = 弹出_无;
static ui_rect 模型行[24];
static size_t 模型行数量 = 0;
static ui_rect 选项行[8];
static size_t 选项行数量 = 0;
static size_t 选项当前 = 0;
static ui_rect 上一页按钮;
static ui_rect 下一页按钮;
static bool 弹层按下 = false;
static float 弹层按下x = 0.0f;
static float 弹层按下y = 0.0f;
static 弹出类型 动画类型 = 弹出_无;
static int64_t 动画开始时间 = 0;
static float 弹层动画 = 1.0f;
static ui_rect 弹出面板;
static size_t 模型起始 = 0;
static size_t 模型每页 = 0;
static char 弹出错误[160];
static ui_rect 附件删除区[4];
static size_t 附件删除数量 = 0;

static void 绘制文本截断(const ui_draw_ops *绘制, ui_font_kind 字体,
                         const char *文本, float x, float 基线,
                         float 最大宽, ui_color 颜色);

static void 绘制附件区(ui_context *上下文,
                       const ui_composer_view *视图,
                       const ui_draw_ops *绘制)
{
    (void)上下文;
    附件删除数量 = 0;
    if (!视图->附件 || 视图->附件数量 == 0 ||
        视图->附件区.w <= 0.0f || 视图->附件区.h <= 0.0f) {
        return;
    }
    float 缩放 = 视图->缩放;
    size_t 数量 = 视图->附件数量;
    if (数量 > 4) {
        数量 = 4;
    }
    float 间距 = 8.0f * 缩放;
    float 卡宽 = (视图->附件区.w - 间距 * (float)(数量 - 1)) /
                 (float)数量;
    if (卡宽 > 230.0f * 缩放) {
        卡宽 = 230.0f * 缩放;
    }
    float 卡高 = 视图->附件区.h;
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        const ui_attachment_view *附件 = &视图->附件[索引];
        float x = 视图->附件区.x + (float)索引 * (卡宽 + 间距);
        ui_rect 卡片 = {x, 视图->附件区.y, 卡宽, 卡高};
        绘制->填充圆角矩形(绘制->用户, 卡片, 16.0f * 缩放,
                           绘制->主题颜色(绘制->用户,
                                          UI_THEME_PANEL_LIGHT));
        float 缩略 = 48.0f * 缩放;
        ui_rect 图像区 = {x + 8.0f * 缩放, 视图->附件区.y +
                               (卡高 - 缩略) * 0.5f,
                          缩略, 缩略};
        if (附件->图像) {
            绘制->绘制纹理(绘制->用户, 附件->图像, 图像区);
        } else {
            绘制->填充圆角矩形(绘制->用户, 图像区, 12.0f * 缩放,
                               绘制->主题颜色(绘制->用户,
                                              UI_THEME_PANEL));
            const char *类型 = 附件->类型 ? 附件->类型 : "FILE";
            float 类型宽 = 绘制->测量文本(绘制->用户, UI_FONT_SMALL,
                                          类型, strlen(类型));
            float 类型基线 = 图像区.y +
                             (图像区.h -
                              绘制->行高(绘制->用户, UI_FONT_SMALL)) *
                                 0.5f +
                             绘制->基线(绘制->用户, UI_FONT_SMALL);
            绘制文本截断(绘制, UI_FONT_SMALL, 类型,
                         图像区.x + (图像区.w - 类型宽) * 0.5f,
                         类型基线, 图像区.w - 6.0f * 缩放,
                         绘制->主题颜色(绘制->用户, UI_THEME_ACCENT));
        }
        float 文本x = 图像区.x + 图像区.w + 8.0f * 缩放;
        float 文本宽 = 卡片.x + 卡片.w - 文本x - 26.0f * 缩放;
        绘制文本截断(绘制, UI_FONT_SMALL,
                     附件->名称 ? 附件->名称 : "附件",
                     文本x,
                     视图->附件区.y + 21.0f * 缩放,
                     文本宽,
                     绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
        char 类型行[48];
        snprintf(类型行, sizeof(类型行), "%s 上下文",
                 附件->类型 ? 附件->类型 : "FILE");
        绘制文本截断(绘制, UI_FONT_SMALL, 类型行, 文本x,
                     视图->附件区.y + 45.0f * 缩放,
                     文本宽,
                     绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
        ui_rect 删除 = {卡片.x + 卡片.w - 28.0f * 缩放,
                        卡片.y + 6.0f * 缩放,
                        22.0f * 缩放, 22.0f * 缩放};
        附件删除区[附件删除数量++] = 删除;
        绘制->填充圆形(绘制->用户, 删除.x + 删除.w * 0.5f,
                       删除.y + 删除.h * 0.5f, 删除.w * 0.5f,
                       绘制->主题颜色(绘制->用户, UI_THEME_PANEL));
        绘制->绘制图标(
            绘制->用户, UI_ICON_CLOSE,
            (ui_rect){删除.x + 5.0f * 缩放, 删除.y + 5.0f * 缩放,
                      删除.w - 10.0f * 缩放, 删除.h - 10.0f * 缩放},
            1.6f * 缩放,
            绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
    }
}

static const char *const 思考值[] = {
    "auto",
    "low",
    "medium",
    "high",
};

static const char *const 思考名称[] = {
    "自动",
    "低",
    "中",
    "高",
};

static const char *const 模式值[] = {
    "auto",
    "workspace",
    "full",
    "plan",
    "confirm",
};

static const char *const 模式名称[] = {
    "自主",
    "仅修改工作区",
    "完全访问",
    "计划",
    "确认",
};

static const char *const 分类名称[] = {
    "系统提示",
    "用户消息",
    "助手回复",
    "工具调用",
    "工具结果",
    "推理",
    "工具定义",
};

static const ui_color 分类颜色[] = {
    {64, 205, 190, 255},
    {76, 175, 120, 255},
    {90, 150, 230, 255},
    {224, 166, 82, 255},
    {80, 190, 205, 255},
    {170, 130, 220, 255},
    {150, 150, 160, 255},
};

static size_t 当前思考序号(const ag_config *配置)
{
    const char *强度 = 配置 && 配置->思考强度 ? 配置->思考强度 : "auto";
    for (size_t 索引 = 0; 索引 < sizeof(思考值) / sizeof(思考值[0]);
         索引++) {
        if (strcmp(强度, 思考值[索引]) == 0) {
            return 索引;
        }
    }
    return 0;
}

static size_t 当前模式序号(const ag_config *配置)
{
    const char *模式 = 配置 && 配置->工作模式 ? 配置->工作模式 : "auto";
    for (size_t 索引 = 0; 索引 < sizeof(模式值) / sizeof(模式值[0]);
         索引++) {
        if (strcmp(模式, 模式值[索引]) == 0) {
            return 索引;
        }
    }
    return 0;
}

static const ag_model_profile *当前档案(const ag_config *配置)
{
    return 取当前模型档案(配置);
}

static size_t 当前档案序号(const ag_config *配置)
{
    if (!配置 || !配置->模型档案) {
        return 0;
    }
    const ag_model_profile *当前 = 当前档案(配置);
    if (!当前) {
        return 0;
    }
    for (size_t 索引 = 0; 索引 < 配置->模型档案数量; 索引++) {
        if (&配置->模型档案[索引] == 当前) {
            return 索引;
        }
    }
    return 0;
}

static void 绘制文本截断(const ui_draw_ops *绘制, ui_font_kind 字体,
                         const char *文本, float x, float 基线,
                         float 最大宽, ui_color 颜色)
{
    if (!绘制 || !文本) {
        return;
    }
    size_t 长度 = strlen(文本);
    if (绘制->测量文本(绘制->用户, 字体, 文本, 长度) <= 最大宽) {
        绘制->绘制文本(绘制->用户, 字体, 文本, 长度, x, 基线, 颜色);
        return;
    }
    char 缓冲[256];
    size_t 写入 = 0;
    while (写入 < sizeof(缓冲) - 4 && 写入 < 长度) {
        缓冲[写入] = 文本[写入];
        写入++;
        缓冲[写入] = '\0';
        if (绘制->测量文本(绘制->用户, 字体, 缓冲, 写入) > 最大宽) {
            写入--;
            while (写入 > 0 &&
                   ((unsigned char)缓冲[写入] & 0xC0) == 0x80) {
                写入--;
            }
            break;
        }
    }
    if (写入 + 4 < sizeof(缓冲)) {
        memcpy(缓冲 + 写入, "…", strlen("…"));
        写入 += strlen("…");
        缓冲[写入] = '\0';
    }
    绘制->绘制文本(绘制->用户, 字体, 缓冲, 写入, x, 基线, 颜色);
}

static void 截断字符串(const ui_draw_ops *绘制, ui_font_kind 字体,
                        const char *文本, float 最大宽, char *输出,
                        size_t 容量)
{
    if (!绘制 || !文本 || !输出 || 容量 == 0) {
        return;
    }
    size_t 长度 = strlen(文本);
    if (绘制->测量文本(绘制->用户, 字体, 文本, 长度) <= 最大宽) {
        snprintf(输出, 容量, "%s", 文本);
        return;
    }
    size_t 写入 = 0;
    while (写入 < 长度 && 写入 + 4 < 容量) {
        输出[写入] = 文本[写入];
        写入++;
        输出[写入] = '\0';
        if (绘制->测量文本(绘制->用户, 字体, 输出, 写入) > 最大宽) {
            写入--;
            while (写入 > 0 &&
                   ((unsigned char)输出[写入] & 0xC0) == 0x80) {
                写入--;
            }
            break;
        }
    }
    memcpy(输出 + 写入, "…", strlen("…"));
    写入 += strlen("…");
    输出[写入] = '\0';
}

static void 格式化数量(int64_t 数值, char *输出, size_t 容量)
{
    if (!输出 || 容量 == 0) {
        return;
    }
    if (数值 >= 1000000) {
        snprintf(输出, 容量, "%.1fM", (double)数值 / 1000000.0);
    } else if (数值 >= 10000) {
        snprintf(输出, 容量, "%.0fk", (double)数值 / 1000.0);
    } else if (数值 >= 1000) {
        snprintf(输出, 容量, "%.1fk", (double)数值 / 1000.0);
    } else {
        snprintf(输出, 容量, "%lld", (long long)数值);
    }
}

static void 绘制控制按钮(ui_context *上下文, const ui_draw_ops *绘制,
                          ui_rect 区域, const char *文本, bool 强调)
{
    (void)上下文;
    if (!绘制 || !文本) {
        return;
    }
    绘制->填充圆角矩形(
        绘制->用户, 区域, 区域.h * 0.5f,
        绘制->主题颜色(
            绘制->用户,
            强调 ? UI_THEME_PRIMARY_CONTAINER : UI_THEME_PANEL_LIGHT));
    float 基线 = 区域.y +
                 (区域.h - 绘制->行高(绘制->用户, UI_FONT_SMALL)) * 0.5f +
                 绘制->基线(绘制->用户, UI_FONT_SMALL);
    绘制文本截断(
        绘制, UI_FONT_SMALL, 文本, 区域.x + 14.0f,
        基线, 区域.w - 34.0f,
        绘制->主题颜色(
            绘制->用户,
            强调 ? UI_THEME_ON_PRIMARY_CONTAINER : UI_THEME_TEXT));
    绘制->绘制图标(
        绘制->用户, UI_ICON_CHEVRON_DOWN,
        (ui_rect){区域.x + 区域.w - 22.0f, 区域.y + 区域.h * 0.5f - 7.0f,
                  14.0f, 14.0f},
        1.5f,
        绘制->主题颜色(
            绘制->用户,
            强调 ? UI_THEME_ON_PRIMARY_CONTAINER : UI_THEME_MUTED));
}

static void 设置弹出错误(const char *消息)
{
    snprintf(弹出错误, sizeof(弹出错误), "%.*s",
             (int)(sizeof(弹出错误) - 1), 消息 ? 消息 : "");
}

static void 应用新配置(ui_context *上下文, ag_config *配置)
{
    ag_error 错误;
    清空错误(&错误);
    if (应用界面配置(上下文, 配置, &错误) != AG_OK) {
        设置弹出错误(错误.消息[0] ? 错误.消息 : "配置应用失败");
    }
    释放配置(配置);
    free(配置);
}

static void 选择档案(ui_context *上下文, size_t 序号)
{
    const ag_config *配置 = 取界面配置(上下文);
    ag_config *副本 = 复制配置(配置);
    if (!副本) {
        return;
    }
    ag_error 错误;
    清空错误(&错误);
    if (选择模型档案(副本, 序号, &错误) != AG_OK) {
        设置弹出错误(错误.消息[0] ? 错误.消息 : "无法切换模型档案");
        释放配置(副本);
        free(副本);
        return;
    }
    应用新配置(上下文, 副本);
}

static void 选择思考序号(ui_context *上下文, size_t 序号)
{
    if (序号 >= sizeof(思考值) / sizeof(思考值[0])) {
        return;
    }
    ag_config *副本 = 复制配置(取界面配置(上下文));
    if (!副本) {
        return;
    }
    char *值 = 复制文本(思考值[序号]);
    if (!值) {
        释放配置(副本);
        free(副本);
        return;
    }
    free(副本->思考强度);
    副本->思考强度 = 值;
    应用新配置(上下文, 副本);
}

static void 选择模式序号(ui_context *上下文, size_t 序号)
{
    if (序号 >= sizeof(模式值) / sizeof(模式值[0])) {
        return;
    }
    ag_config *副本 = 复制配置(取界面配置(上下文));
    if (!副本) {
        return;
    }
    char *值 = 复制文本(模式值[序号]);
    if (!值) {
        释放配置(副本);
        free(副本);
        return;
    }
    free(副本->工作模式);
    副本->工作模式 = 值;
    应用新配置(上下文, 副本);
}

static void 绘制输入框部分(ui_context *上下文,
                           const ui_composer_view *视图,
                           const ui_draw_ops *绘制)
{
    (void)上下文;
    float 半径 = 视图->输入框.h * 0.5f;
    绘制->填充圆角矩形(
        绘制->用户, 视图->输入框, 半径,
        绘制->主题颜色(绘制->用户, UI_THEME_PANEL_LIGHT));
    if (视图->聚焦) {
        绘制->绘制圆角边框(
            绘制->用户, 视图->输入框, 半径, 2.0f * 视图->缩放,
            绘制->主题颜色(绘制->用户, UI_THEME_ACCENT),
            (ui_color){0, 0, 0, 0});
    }

    ui_color 按钮色 = 视图->运行中
                           ? 绘制->主题颜色(绘制->用户, UI_THEME_ERROR)
                           : (视图->可发送
                                  ? 绘制->主题颜色(绘制->用户, UI_THEME_ACCENT)
                                  : 绘制->主题颜色(绘制->用户,
                                                   UI_THEME_PANEL_LIGHT));
    ui_color 图标色 = 视图->可发送
                          ? 绘制->主题颜色(绘制->用户, UI_THEME_DARK_TEXT)
                          : 绘制->主题颜色(绘制->用户, UI_THEME_MUTED);
    绘制->填充圆形(
        绘制->用户, 视图->发送按钮.x + 视图->发送按钮.w * 0.5f,
        视图->发送按钮.y + 视图->发送按钮.h * 0.5f,
        视图->发送按钮.w * 0.5f, 按钮色);
    float 图标边 = 视图->发送按钮.w * 0.46f;
    绘制->绘制图标(
        绘制->用户, 视图->运行中 ? UI_ICON_STOP : UI_ICON_SEND,
        (ui_rect){视图->发送按钮.x + (视图->发送按钮.w - 图标边) * 0.5f,
                  视图->发送按钮.y + (视图->发送按钮.h - 图标边) * 0.5f,
                  图标边, 图标边},
        2.2f * 视图->缩放, 图标色);

    float 内边距 = 12.0f * 视图->缩放;
    float 文本x = 视图->输入框.x + 内边距;
    float 文本基线 = 视图->输入框.y +
                     (视图->输入框.h -
                      绘制->行高(绘制->用户, UI_FONT_BODY)) *
                         0.5f +
                     绘制->基线(绘制->用户, UI_FONT_BODY);
    const char *文本 = 视图->文本 ? 视图->文本 : "";
    float 可用宽 = 视图->输入框.w - 内边距 * 2.0f;
    float 偏移 = 0.0f;
    if (视图->聚焦 && 视图->光标横坐标 > 0.0f) {
        float 光标宽 = 视图->光标横坐标 - 文本x;
        if (光标宽 > 可用宽 - 4.0f * 视图->缩放) {
            偏移 = 光标宽 - 可用宽 + 4.0f * 视图->缩放;
        }
    }
    绘制->设置裁剪(
        绘制->用户,
        (ui_rect){视图->输入框.x + 内边距,
                  视图->输入框.y + 4.0f * 视图->缩放,
                  可用宽,
                  视图->输入框.h - 8.0f * 视图->缩放});
    if (*文本) {
        绘制->绘制文本(绘制->用户, UI_FONT_BODY, 文本, strlen(文本),
                       文本x - 偏移, 文本基线,
                       绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
    } else {
        const char *占位 = 视图->占位 ? 视图->占位 : "";
        绘制->绘制文本(绘制->用户, UI_FONT_BODY, 占位, strlen(占位),
                       文本x, 文本基线,
                       绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
    }
    if (视图->聚焦 && 视图->显示光标) {
        绘制->填充矩形(
            绘制->用户,
            (ui_rect){视图->光标横坐标 - 偏移,
                      视图->输入框.y + 10.0f * 视图->缩放,
                      2.0f * 视图->缩放,
                      视图->输入框.h - 20.0f * 视图->缩放},
            绘制->主题颜色(绘制->用户, UI_THEME_ACCENT));
    }
    绘制->清除裁剪(绘制->用户);
}

static void 绘制用量摘要(ui_context *上下文,
                         const ui_composer_view *视图,
                         const ui_draw_ops *绘制)
{
    (void)上下文;
    if (!视图->用量 && !视图->速度有效) {
        return;
    }
    float 中心x = 视图->用量按钮.x + 视图->用量按钮.w -
                  16.0f * 视图->缩放;
    float 中心y = 视图->用量按钮.y + 视图->用量按钮.h * 0.5f;
    float 半径 = 11.0f * 视图->缩放;
    float 线宽 = 3.0f * 视图->缩放;
    绘制->绘制圆弧(绘制->用户, 中心x, 中心y, 半径, 线宽,
                   0.0f, 6.28318530717958647692f,
                   绘制->主题颜色(绘制->用户, UI_THEME_OUTLINE_VARIANT));
    if (视图->用量) {
        int64_t 上下文令牌 = 视图->用量->输入令牌 + 视图->用量->输出令牌;
        if (视图->上下文窗口 > 0 && 上下文令牌 > 0) {
            float 比例 = (float)上下文令牌 /
                         (float)视图->上下文窗口;
            if (比例 > 1.0f) {
                比例 = 1.0f;
            }
            if (比例 > 0.001f) {
                绘制->绘制圆弧(
                    绘制->用户, 中心x, 中心y, 半径, 线宽,
                    -1.57079632679489661923f,
                    6.28318530717958647692f * 比例,
                    绘制->主题颜色(绘制->用户, UI_THEME_ACCENT));
            }
            char 占比[24];
            double 百分比 = (double)比例 * 100.0;
            if (百分比 > 0.0 && 百分比 < 0.1) {
                snprintf(占比, sizeof(占比), "<0.1%%");
            } else {
                snprintf(占比, sizeof(占比), "%.1f%%", 百分比);
            }
            float 文本右 = 中心x - 半径 - 7.0f * 视图->缩放;
            float 文本左 = 视图->用量按钮.x + 4.0f * 视图->缩放;
            float 最大宽 = 文本右 - 文本左;
            float 文字宽 = 绘制->测量文本(绘制->用户, UI_FONT_SMALL,
                                          占比, strlen(占比));
            float 文本x = 文字宽 <= 最大宽
                              ? 文本右 - 文字宽
                              : 文本左;
            绘制文本截断(
                绘制, UI_FONT_SMALL, 占比, 文本x,
                中心y - 绘制->行高(绘制->用户, UI_FONT_SMALL) * 0.5f +
                    绘制->基线(绘制->用户, UI_FONT_SMALL),
                最大宽,
                绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
        } else {
            const char *空 = "—";
            float 文字宽 = 绘制->测量文本(绘制->用户, UI_FONT_SMALL,
                                          空, strlen(空));
            绘制->绘制文本(
                绘制->用户, UI_FONT_SMALL, 空, strlen(空),
                中心x - 半径 - 7.0f * 视图->缩放 - 文字宽,
                中心y - 绘制->行高(绘制->用户, UI_FONT_SMALL) * 0.5f +
                    绘制->基线(绘制->用户, UI_FONT_SMALL),
                绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
        }
    }
}

static float 绘制模型面板(ui_context *上下文,
                          const ui_composer_view *视图,
                          const ui_draw_ops *绘制)
{
    const ag_config *配置 = 取界面配置(上下文);
    if (!配置 || 配置->模型档案数量 == 0) {
        return 0.0f;
    }
    float 缩放 = 视图->缩放;
    float 内边距 = 12.0f * 缩放;
    float 行高 = 52.0f * 缩放;
    float 头高 = 36.0f * 缩放;
    float 脚高 = 40.0f * 缩放;
    float 面板宽 = 视图->控制区.w;
    float 底 = 视图->输入框.y - 8.0f * 缩放;
    float 最大高 = 底 - 80.0f * 缩放;
    size_t 可显示 = (size_t)((最大高 - 头高 - 脚高 - 内边距 * 2.0f -
                              24.0f * 缩放) /
                             行高);
    if (可显示 < 2) {
        可显示 = 2;
    }
    if (可显示 > sizeof(模型行) / sizeof(模型行[0])) {
        可显示 = sizeof(模型行) / sizeof(模型行[0]);
    }
    模型每页 = 可显示;
    size_t 总数 = 配置->模型档案数量;
    if (模型起始 >= 总数) {
        模型起始 = 0;
    }
    size_t 末 = 模型起始 + 可显示 < 总数
                   ? 模型起始 + 可显示
                   : 总数;
    float 完整高 = 内边距 * 2.0f + 头高 +
                   (float)(末 - 模型起始) * 行高 + 脚高;
    float 面板高 = 完整高 * 弹层动画;
    float 顶 = 底 - 面板高;
    if (顶 < 80.0f * 缩放) {
        顶 = 80.0f * 缩放;
    }
    弹出面板 = (ui_rect){视图->控制区.x, 顶, 面板宽, 底 - 顶};
    绘制->绘制阴影(绘制->用户, 弹出面板, 28.0f * 缩放,
                   12.0f * 缩放, (ui_color){0, 0, 0, 110});
    绘制->填充圆角矩形(绘制->用户, 弹出面板, 28.0f * 缩放,
                      绘制->主题颜色(绘制->用户, UI_THEME_PANEL));
    绘制->设置裁剪(绘制->用户, 弹出面板);

    float 左 = 弹出面板.x + 内边距;
    float 右 = 弹出面板.x + 弹出面板.w - 内边距;
    float 宽 = 右 - 左;
    float 纵 = 弹出面板.y + 内边距;
    绘制->绘制文本(绘制->用户, UI_FONT_BODY, "模型档案", strlen("模型档案"),
                   左, 纵 + 绘制->基线(绘制->用户, UI_FONT_BODY),
                   绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
    char 页码[64];
    snprintf(页码, sizeof(页码), "%zu-%zu / %zu",
             末 ? 模型起始 + 1 : 0, 末, 总数);
    float 页码宽 = 绘制->测量文本(绘制->用户, UI_FONT_SMALL, 页码,
                                  strlen(页码));
    绘制->绘制文本(绘制->用户, UI_FONT_SMALL, 页码, strlen(页码),
                   右 - 页码宽, 纵 +
                      绘制->基线(绘制->用户, UI_FONT_SMALL),
                   绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
    纵 += 头高;

    模型行数量 = 0;
    size_t 当前序号 = 当前档案序号(配置);
    for (size_t 索引 = 模型起始; 索引 < 末; 索引++) {
        const ag_model_profile *档案 = &配置->模型档案[索引];
        ui_rect 行 = {左, 纵, 宽, 行高 - 4.0f * 缩放};
        模型行[模型行数量++] = 行;
        bool 选中 = 索引 == 当前序号;
        if (选中) {
            绘制->填充圆角矩形(绘制->用户, 行, 14.0f * 缩放,
                               绘制->主题颜色(绘制->用户,
                                              UI_THEME_PANEL_LIGHT));
            绘制->绘制图标(
                绘制->用户, UI_ICON_CHECK,
                (ui_rect){行.x + 10.0f * 缩放, 行.y + 17.0f * 缩放,
                          18.0f * 缩放, 18.0f * 缩放},
                1.8f * 缩放,
                绘制->主题颜色(绘制->用户, UI_THEME_ACCENT));
        }
        float 文本左 = 行.x + (选中 ? 36.0f : 14.0f) * 缩放;
        float 文本宽 = 行.x + 行.w - 文本左 - 12.0f * 缩放;
        float 名称基线 = 行.y + 22.0f * 缩放;
        绘制文本截断(
            绘制, UI_FONT_BODY, 档案->名称 ? 档案->名称 : "(未命名)",
            文本左, 名称基线, 文本宽,
            绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
        char 详情[256];
        snprintf(详情, sizeof(详情), "%s  ·  %s",
                 档案->提供者名称 ? 档案->提供者名称 : "openai",
                 档案->模型 ? 档案->模型 : "");
        绘制文本截断(
            绘制, UI_FONT_SMALL, 详情, 文本左,
            行.y + 40.0f * 缩放, 文本宽,
            绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
        纵 += 行高;
    }
    if (模型行数量 == 0) {
        绘制->绘制文本(绘制->用户, UI_FONT_SMALL, "没有模型档案",
                       strlen("没有模型档案"), 左,
                       纵 + 绘制->基线(绘制->用户, UI_FONT_SMALL),
                       绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
    }

    float 脚顶 = 弹出面板.y + 弹出面板.h - 内边距 - 脚高 + 4.0f * 缩放;
    float 按钮高 = 30.0f * 缩放;
    float 文字基线 = 脚顶 + (按钮高 -
                            绘制->行高(绘制->用户, UI_FONT_SMALL)) *
                                0.5f +
                     绘制->基线(绘制->用户, UI_FONT_SMALL);
    绘制文本截断(绘制, UI_FONT_SMALL, "在设置中管理模型档案",
                 左, 文字基线, 宽 - 130.0f * 缩放,
                 绘制->主题颜色(绘制->用户, UI_THEME_ACCENT));

    float 翻页宽 = 58.0f * 缩放;
    上一页按钮 = (ui_rect){右 - 翻页宽 * 2.0f - 8.0f * 缩放, 脚顶,
                           翻页宽, 按钮高};
    下一页按钮 = (ui_rect){右 - 翻页宽, 脚顶, 翻页宽, 按钮高};
    if (模型起始 > 0) {
        绘制->填充圆角矩形(绘制->用户, 上一页按钮,
                           上一页按钮.h * 0.5f,
                           绘制->主题颜色(绘制->用户,
                                          UI_THEME_PRIMARY_CONTAINER));
        float 页码宽 = 绘制->测量文本(绘制->用户, UI_FONT_SMALL,
                                       "上一页", strlen("上一页"));
        绘制->绘制文本(绘制->用户, UI_FONT_SMALL, "上一页",
                       strlen("上一页"),
                       上一页按钮.x + (上一页按钮.w - 页码宽) * 0.5f,
                       文字基线,
                       绘制->主题颜色(绘制->用户,
                                      UI_THEME_ON_PRIMARY_CONTAINER));
    }
    if (末 < 总数) {
        绘制->填充圆角矩形(绘制->用户, 下一页按钮,
                           下一页按钮.h * 0.5f,
                           绘制->主题颜色(绘制->用户,
                                          UI_THEME_PRIMARY_CONTAINER));
        float 页码宽 = 绘制->测量文本(绘制->用户, UI_FONT_SMALL,
                                       "下一页", strlen("下一页"));
        绘制->绘制文本(绘制->用户, UI_FONT_SMALL, "下一页",
                       strlen("下一页"),
                       下一页按钮.x + (下一页按钮.w - 页码宽) * 0.5f,
                       文字基线,
                       绘制->主题颜色(绘制->用户,
                                      UI_THEME_ON_PRIMARY_CONTAINER));
    }
    if (弹出错误[0]) {
        绘制文本截断(绘制, UI_FONT_SMALL, 弹出错误, 左,
                     弹出面板.y + 弹出面板.h - 8.0f * 缩放,
                     宽, 绘制->主题颜色(绘制->用户, UI_THEME_ERROR));
    }
    绘制->清除裁剪(绘制->用户);
    return 面板高;
}

static float 绘制选项面板(ui_context *上下文,
                          const ui_composer_view *视图,
                          const ui_draw_ops *绘制,
                          const char *标题,
                          const char *const *名称,
                          size_t 数量, size_t 当前)
{
    (void)上下文;
    float 缩放 = 视图->缩放;
    float 内边距 = 12.0f * 缩放;
    float 头高 = 36.0f * 缩放;
    float 行高 = 48.0f * 缩放;
    float 面板宽 = 视图->控制区.w;
    float 底 = 视图->输入框.y - 8.0f * 缩放;
    float 完整高 = 内边距 * 2.0f + 头高 + (float)数量 * 行高;
    float 面板高 = 完整高 * 弹层动画;
    float 顶 = 底 - 面板高;
    if (顶 < 80.0f * 缩放) {
        顶 = 80.0f * 缩放;
    }
    弹出面板 = (ui_rect){视图->控制区.x, 顶, 面板宽, 底 - 顶};
    绘制->绘制阴影(绘制->用户, 弹出面板, 28.0f * 缩放,
                   12.0f * 缩放, (ui_color){0, 0, 0, 110});
    绘制->填充圆角矩形(绘制->用户, 弹出面板, 28.0f * 缩放,
                      绘制->主题颜色(绘制->用户, UI_THEME_PANEL));
    绘制->设置裁剪(绘制->用户, 弹出面板);
    float 左 = 弹出面板.x + 内边距;
    float 右 = 弹出面板.x + 弹出面板.w - 内边距;
    float 宽 = 右 - 左;
    float 纵 = 弹出面板.y + 内边距;
    绘制->绘制文本(绘制->用户, UI_FONT_BODY, 标题, strlen(标题),
                   左, 纵 + 绘制->基线(绘制->用户, UI_FONT_BODY),
                   绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
    纵 += 头高;
    选项行数量 = 0;
    选项当前 = 当前;
    for (size_t 索引 = 0; 索引 < 数量; 索引++) {
        ui_rect 行 = {左, 纵, 宽, 行高 - 4.0f * 缩放};
        选项行[选项行数量++] = 行;
        if (索引 == 当前) {
            绘制->填充圆角矩形(绘制->用户, 行, 14.0f * 缩放,
                               绘制->主题颜色(绘制->用户,
                                              UI_THEME_PANEL_LIGHT));
            绘制->绘制图标(
                绘制->用户, UI_ICON_CHECK,
                (ui_rect){行.x + 10.0f * 缩放, 行.y + 15.0f * 缩放,
                          18.0f * 缩放, 18.0f * 缩放},
                1.8f * 缩放,
                绘制->主题颜色(绘制->用户, UI_THEME_ACCENT));
        }
        float 基线 = 行.y + 27.0f * 缩放;
        绘制文本截断(
            绘制, UI_FONT_BODY, 名称[索引] ? 名称[索引] : "",
            行.x + (索引 == 当前 ? 36.0f : 14.0f) * 缩放,
            基线, 宽 - 60.0f * 缩放,
            绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
        纵 += 行高;
    }
    绘制->清除裁剪(绘制->用户);
    return 面板高;
}

static float 绘制上下文面板(ui_context *上下文,
                            const ui_composer_view *视图,
                            const ui_draw_ops *绘制)
{
    if (!视图->用量) {
        return 0.0f;
    }
    float 缩放 = 视图->缩放;
    float 内边距 = 16.0f * 缩放;
    float 行高 = 27.0f * 缩放;
    float 面板宽 = 视图->控制区.w;
    float 底 = 视图->输入框.y - 8.0f * 缩放;
    float 完整高 = 内边距 * 2.0f + 30.0f * 缩放 +
                   14.0f * 缩放 + 7.0f * 行高 + 27.0f * 缩放 +
                   36.0f * 缩放;
    float 面板高 = 完整高 * 弹层动画;
    float 顶 = 底 - 面板高;
    if (顶 < 80.0f * 缩放) {
        顶 = 80.0f * 缩放;
    }
    弹出面板 = (ui_rect){视图->控制区.x, 顶, 面板宽, 底 - 顶};
    绘制->绘制阴影(绘制->用户, 弹出面板, 28.0f * 缩放,
                   12.0f * 缩放, (ui_color){0, 0, 0, 110});
    绘制->填充圆角矩形(绘制->用户, 弹出面板, 28.0f * 缩放,
                      绘制->主题颜色(绘制->用户, UI_THEME_PANEL));
    绘制->设置裁剪(绘制->用户, 弹出面板);

    float 左 = 弹出面板.x + 内边距;
    float 右 = 弹出面板.x + 弹出面板.w - 内边距;
    float 宽 = 右 - 左;
    float 纵 = 弹出面板.y + 内边距;
    int64_t 分类[AG_USAGE_CATEGORY_COUNT];
    for (size_t 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
        分类[索引] = 视图->用量->分类令牌[索引];
    }
    分类[AG_USAGE_ASSISTANT] += 视图->用量->输出令牌;
    int64_t 总数 = 视图->用量->输入令牌 + 视图->用量->输出令牌;
    if (总数 <= 0) {
        总数 = 1;
    }
    char 头部[192];
    char 输入[32];
    格式化数量(总数, 输入, sizeof(输入));
    if (视图->上下文窗口 > 0) {
        char 上限[32];
        格式化数量(视图->上下文窗口, 上限, sizeof(上限));
        snprintf(头部, sizeof(头部), "上下文 %s / %s", 输入, 上限);
    } else {
        snprintf(头部, sizeof(头部), "上下文 %s", 输入);
    }
    绘制->绘制文本(绘制->用户, UI_FONT_SMALL, 头部, strlen(头部), 左,
                   纵 + 绘制->基线(绘制->用户, UI_FONT_SMALL),
                   绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
    if (视图->用量->分类估算) {
        const char *估算 = "分类为估算值";
        float 估算宽 = 绘制->测量文本(绘制->用户, UI_FONT_SMALL, 估算,
                                      strlen(估算));
        绘制->绘制文本(绘制->用户, UI_FONT_SMALL, 估算, strlen(估算),
                       右 - 估算宽,
                       纵 + 绘制->基线(绘制->用户, UI_FONT_SMALL),
                       绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
    }
    纵 += 30.0f * 缩放;

    float 条高 = 9.0f * 缩放;
    float 条x = 左;
    float 条宽 = 宽;
    for (size_t 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
        int64_t 数量 = 分类[索引];
        if (数量 <= 0) {
            continue;
        }
        float 段宽 = 条宽 * (float)数量 / (float)总数;
        if (段宽 < 1.0f && 数量 > 0) {
            段宽 = 1.0f;
        }
        绘制->填充矩形(绘制->用户,
                      (ui_rect){条x, 纵, 段宽, 条高},
                      分类颜色[索引]);
        条x += 段宽;
    }
    纵 += 条高 + 12.0f * 缩放;

    for (size_t 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
        int64_t 数量 = 分类[索引];
        double 百分比 = (double)数量 * 100.0 / (double)总数;
        绘制->填充圆形(绘制->用户, 左 + 4.0f * 缩放,
                       纵 + 行高 * 0.45f, 3.5f * 缩放,
                       分类颜色[索引]);
        绘制->绘制文本(绘制->用户, UI_FONT_SMALL, 分类名称[索引],
                       strlen(分类名称[索引]), 左 + 14.0f * 缩放,
                       纵 + 绘制->基线(绘制->用户, UI_FONT_SMALL),
                       绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
        char 占比[32];
        snprintf(占比, sizeof(占比), "%.1f%%", 百分比);
        绘制->绘制文本(绘制->用户, UI_FONT_SMALL, 占比, strlen(占比),
                       左 + 宽 * 0.40f,
                       纵 + 绘制->基线(绘制->用户, UI_FONT_SMALL),
                       绘制->主题颜色(绘制->用户, UI_THEME_TEXT));
        char 令牌[32];
        格式化数量(数量, 令牌, sizeof(令牌));
        绘制文本截断(绘制, UI_FONT_SMALL, 令牌, 左 + 宽 * 0.62f,
                     纵 + 绘制->基线(绘制->用户, UI_FONT_SMALL),
                     宽 * 0.38f,
                     绘制->主题颜色(绘制->用户, UI_THEME_MUTED));
        纵 += 行高;
    }

    char 缓存行[192];
    if (视图->用量->缓存命中率有效) {
        char 读取[32];
        char 写入[32];
        格式化数量(视图->用量->缓存读取令牌, 读取, sizeof(读取));
        格式化数量(视图->用量->缓存写入令牌, 写入, sizeof(写入));
        snprintf(缓存行, sizeof(缓存行),
                 "缓存命中 %.1f%% · 读 %s · 写 %s",
                 (double)视图->用量->缓存命中率, 读取, 写入);
    } else {
        snprintf(缓存行, sizeof(缓存行), "缓存命中 --");
    }
    float 底部基线 = 弹出面板.y + 弹出面板.h - 内边距 -
                     绘制->行高(绘制->用户, UI_FONT_SMALL) +
                     绘制->基线(绘制->用户, UI_FONT_SMALL);
    绘制文本截断(绘制, UI_FONT_SMALL, 缓存行, 左,
                 底部基线 - 27.0f * 缩放, 宽,
                 绘制->主题颜色(绘制->用户, UI_THEME_MUTED));

    char 底部[224];
    size_t 写入 = 0;
    if (视图->速度有效 && 视图->每秒令牌 > 0.0f) {
        写入 = (size_t)snprintf(底部, sizeof(底部), "%.1f tok/s",
                                (double)视图->每秒令牌);
    }
    if (视图->用量->生成毫秒 > 0) {
        if (写入 > 0) {
            写入 += (size_t)snprintf(底部 + 写入,
                                     sizeof(底部) - 写入, " · ");
        }
        写入 += (size_t)snprintf(
            底部 + 写入, sizeof(底部) - 写入,
            "输入 %lld · 输出 %lld · %lldms",
            (long long)视图->用量->输入令牌,
            (long long)视图->用量->输出令牌,
            (long long)视图->用量->生成毫秒);
    }
    if (写入 > 0) {
        绘制文本截断(绘制, UI_FONT_SMALL, 底部, 左,
                     底部基线, 宽,
                     绘制->主题颜色(绘制->用户, UI_THEME_ACCENT));
    }
    绘制->清除裁剪(绘制->用户);
    return 面板高;
}

static void 绘制输入面板(ui_context *上下文,
                         const ui_composer_view *视图,
                         const ui_draw_ops *绘制)
{
    if (!视图 || !绘制) {
        return;
    }
    if (当前弹出 != 动画类型) {
        动画类型 = 当前弹出;
        动画开始时间 = 当前毫秒();
        弹层动画 = 0.01f;
    }
    if (当前弹出 != 弹出_无) {
        int64_t 经过 = 当前毫秒() - 动画开始时间;
        if (经过 < 0) {
            经过 = 0;
        }
        if (经过 >= 220) {
            弹层动画 = 1.0f;
        } else {
            float 进度 = (float)经过 / 220.0f;
            float 反 = 1.0f - 进度;
            弹层动画 = 0.01f + 0.99f *
                                  (1.0f - 反 * 反 * 反);
        }
    } else {
        弹层动画 = 1.0f;
    }
    绘制附件区(上下文, 视图, 绘制);

    const ag_config *配置 = 取界面配置(上下文);
    char 模型标签[160];
    char 思考标签[32];
    char 模式标签[48];
    snprintf(模型标签, sizeof(模型标签), "模型 %s",
             配置 && 配置->模型 ? 配置->模型 : "(未设置)");
    float 模型可用 = 视图->模型按钮.w - 14.0f * 视图->缩放;
    char 模型显示[160];
    截断字符串(绘制, UI_FONT_SMALL, 模型标签, 模型可用,
               模型显示, sizeof(模型显示));
    绘制控制按钮(上下文, 绘制, 视图->模型按钮, 模型显示, false);
    snprintf(思考标签, sizeof(思考标签), "思考 %s",
             思考名称[当前思考序号(配置)]);
    绘制控制按钮(上下文, 绘制, 视图->思考按钮, 思考标签, false);
    size_t 模式序号 = 当前模式序号(配置);
    snprintf(模式标签, sizeof(模式标签), "模式 %s", 模式名称[模式序号]);
    绘制控制按钮(上下文, 绘制, 视图->模式按钮, 模式标签,
                 模式序号 != 0);
    绘制用量摘要(上下文, 视图, 绘制);

    if (当前弹出 == 弹出_模型) {
        绘制模型面板(上下文, 视图, 绘制);
    } else if (当前弹出 == 弹出_上下文) {
        绘制上下文面板(上下文, 视图, 绘制);
    } else if (当前弹出 == 弹出_思考) {
        const ag_config *配置 = 取界面配置(上下文);
        绘制选项面板(上下文, 视图, 绘制, "思考强度",
                     思考名称,
                     sizeof(思考名称) / sizeof(思考名称[0]),
                     当前思考序号(配置));
    } else if (当前弹出 == 弹出_模式) {
        const ag_config *配置 = 取界面配置(上下文);
        绘制选项面板(上下文, 视图, 绘制, "工作模式",
                     模式名称,
                     sizeof(模式名称) / sizeof(模式名称[0]),
                     当前模式序号(配置));
    }
    绘制输入框部分(上下文, 视图, 绘制);
}

static bool 点击模型面板(ui_context *上下文,
                         const ui_composer_view *视图,
                         float 横坐标, float 纵坐标)
{
    if (横坐标 < 弹出面板.x || 横坐标 > 弹出面板.x + 弹出面板.w ||
        纵坐标 < 弹出面板.y || 纵坐标 > 弹出面板.y + 弹出面板.h) {
        当前弹出 = 弹出_无;
        return true;
    }
    for (size_t 索引 = 0; 索引 < 模型行数量; 索引++) {
        ui_rect 行 = 模型行[索引];
        if (横坐标 >= 行.x && 横坐标 <= 行.x + 行.w &&
            纵坐标 >= 行.y && 纵坐标 <= 行.y + 行.h) {
            const ag_config *配置 = 取界面配置(上下文);
            size_t 目标 = 模型起始 + 索引;
            if (配置 && 目标 < 配置->模型档案数量 &&
                目标 != 当前档案序号(配置)) {
                选择档案(上下文, 目标);
            }
            当前弹出 = 弹出_无;
            return true;
        }
    }
    if (横坐标 >= 上一页按钮.x &&
        横坐标 <= 上一页按钮.x + 上一页按钮.w &&
        纵坐标 >= 上一页按钮.y &&
        纵坐标 <= 上一页按钮.y + 上一页按钮.h) {
        模型起始 = 模型起始 > 模型每页 ? 模型起始 - 模型每页 : 0;
        return true;
    }
    if (横坐标 >= 下一页按钮.x &&
        横坐标 <= 下一页按钮.x + 下一页按钮.w &&
        纵坐标 >= 下一页按钮.y &&
        纵坐标 <= 下一页按钮.y + 下一页按钮.h) {
        const ag_config *配置 = 取界面配置(上下文);
        if (配置 && 模型起始 + 模型每页 < 配置->模型档案数量) {
            模型起始 += 模型每页;
        }
        return true;
    }
    return true;
}

static bool 点击选项面板(ui_context *上下文,
                         const ui_composer_view *视图,
                         float 横坐标, float 纵坐标)
{
    (void)视图;
    if (横坐标 < 弹出面板.x || 横坐标 > 弹出面板.x + 弹出面板.w ||
        纵坐标 < 弹出面板.y || 纵坐标 > 弹出面板.y + 弹出面板.h) {
        当前弹出 = 弹出_无;
        return true;
    }
    for (size_t 索引 = 0; 索引 < 选项行数量; 索引++) {
        ui_rect 行 = 选项行[索引];
        if (横坐标 >= 行.x && 横坐标 <= 行.x + 行.w &&
            纵坐标 >= 行.y && 纵坐标 <= 行.y + 行.h) {
            if (当前弹出 == 弹出_思考) {
                选择思考序号(上下文, 索引);
            } else if (当前弹出 == 弹出_模式) {
                选择模式序号(上下文, 索引);
            }
            当前弹出 = 弹出_无;
            return true;
        }
    }
    return true;
}

static bool 点击输入面板(ui_context *上下文,
                         const ui_composer_view *视图,
                         float 横坐标, float 纵坐标)
{
    if (!上下文 || !视图) {
        return false;
    }
    if (当前弹出 != 弹出_无) {
        弹层按下 = true;
        弹层按下x = 横坐标;
        弹层按下y = 纵坐标;
        if (当前弹出 == 弹出_模型) {
            for (size_t 索引 = 0; 索引 < 模型行数量; 索引++) {
                ui_rect 行 = 模型行[索引];
                if (横坐标 >= 行.x && 横坐标 <= 行.x + 行.w &&
                    纵坐标 >= 行.y && 纵坐标 <= 行.y + 行.h) {
                    开始界面按压(上下文, 行, 14.0f * 视图->缩放);
                    break;
                }
            }
        } else if (当前弹出 == 弹出_思考 ||
                   当前弹出 == 弹出_模式) {
            for (size_t 索引 = 0; 索引 < 选项行数量; 索引++) {
                ui_rect 行 = 选项行[索引];
                if (横坐标 >= 行.x && 横坐标 <= 行.x + 行.w &&
                    纵坐标 >= 行.y && 纵坐标 <= 行.y + 行.h) {
                    开始界面按压(上下文, 行, 14.0f * 视图->缩放);
                    break;
                }
            }
        }
        return true;
    }
    for (size_t 索引 = 0; 索引 < 附件删除数量; 索引++) {
        ui_rect 区域 = 附件删除区[索引];
        if (横坐标 >= 区域.x && 横坐标 <= 区域.x + 区域.w &&
            纵坐标 >= 区域.y && 纵坐标 <= 区域.y + 区域.h) {
            移除界面上下文附件(上下文, 索引);
            return true;
        }
    }
    if (横坐标 >= 视图->模型按钮.x &&
        横坐标 <= 视图->模型按钮.x + 视图->模型按钮.w &&
        纵坐标 >= 视图->模型按钮.y &&
        纵坐标 <= 视图->模型按钮.y + 视图->模型按钮.h) {
        开始界面按压(上下文, 视图->模型按钮,
                     视图->模型按钮.h * 0.5f);
        if (!视图->运行中) {
            弹出错误[0] = '\0';
            当前弹出 = 弹出_模型;
            模型起始 = 0;
        }
        return true;
    }
    if (视图->用量 && 横坐标 >= 视图->用量按钮.x &&
        横坐标 <= 视图->用量按钮.x + 视图->用量按钮.w &&
        纵坐标 >= 视图->用量按钮.y &&
        纵坐标 <= 视图->用量按钮.y + 视图->用量按钮.h) {
        开始界面按压(上下文, 视图->用量按钮,
                     视图->用量按钮.h * 0.5f);
        当前弹出 = 弹出_上下文;
        return true;
    }
    if (横坐标 >= 视图->思考按钮.x &&
        横坐标 <= 视图->思考按钮.x + 视图->思考按钮.w &&
        纵坐标 >= 视图->思考按钮.y &&
        纵坐标 <= 视图->思考按钮.y + 视图->思考按钮.h) {
        开始界面按压(上下文, 视图->思考按钮,
                     视图->思考按钮.h * 0.5f);
        if (!视图->运行中) {
            当前弹出 = 弹出_思考;
        }
        return true;
    }
    if (横坐标 >= 视图->模式按钮.x &&
        横坐标 <= 视图->模式按钮.x + 视图->模式按钮.w &&
        纵坐标 >= 视图->模式按钮.y &&
        纵坐标 <= 视图->模式按钮.y + 视图->模式按钮.h) {
        开始界面按压(上下文, 视图->模式按钮,
                     视图->模式按钮.h * 0.5f);
        if (!视图->运行中) {
            当前弹出 = 弹出_模式;
        }
        return true;
    }
    if (横坐标 >= 视图->发送按钮.x &&
        横坐标 <= 视图->发送按钮.x + 视图->发送按钮.w &&
        纵坐标 >= 视图->发送按钮.y &&
        纵坐标 <= 视图->发送按钮.y + 视图->发送按钮.h) {
        开始界面按压(上下文, 视图->发送按钮,
                     视图->发送按钮.w * 0.5f);
        if (视图->运行中) {
            取消界面回合(上下文);
        } else {
            发送界面输入(上下文);
        }
        return true;
    }
    if (横坐标 >= 视图->输入框.x &&
        横坐标 <= 视图->输入框.x + 视图->输入框.w &&
        纵坐标 >= 视图->输入框.y &&
        纵坐标 <= 视图->输入框.y + 视图->输入框.h) {
        设置界面输入光标位置(上下文, 横坐标);
        return false;
    }
    return false;
}

static void 输入面板抬起(ui_context *上下文,
                         const ui_composer_view *视图,
                         float 横坐标, float 纵坐标)
{
    bool 菜单中 = 当前弹出 != 弹出_无;
    if (菜单中) {
        取消界面按压(上下文);
    } else {
        结束界面按压(上下文);
    }
    if (!上下文 || !视图 || !弹层按下) {
        return;
    }
    弹层按下 = false;
    float 横差 = 横坐标 - 弹层按下x;
    float 纵差 = 纵坐标 - 弹层按下y;
    if (横差 * 横差 + 纵差 * 纵差 >
        (12.0f * 视图->缩放) * (12.0f * 视图->缩放)) {
        return;
    }
    if (当前弹出 == 弹出_模型) {
        点击模型面板(上下文, 视图, 横坐标, 纵坐标);
    } else if (当前弹出 == 弹出_思考 || 当前弹出 == 弹出_模式) {
        点击选项面板(上下文, 视图, 横坐标, 纵坐标);
    } else if (当前弹出 == 弹出_上下文) {
        if (横坐标 < 弹出面板.x || 横坐标 > 弹出面板.x + 弹出面板.w ||
            纵坐标 < 弹出面板.y || 纵坐标 > 弹出面板.y + 弹出面板.h) {
            当前弹出 = 弹出_无;
        }
    }
}

static void 重置输入面板(ui_context *上下文)
{
    当前弹出 = 弹出_无;
    弹层按下 = false;
    取消界面按压(上下文);
    弹出错误[0] = '\0';
}

static const ui_composer_panel 输入面板插件 = {
    .标识 = "ui.composer_panel",
    .绘制 = 绘制输入面板,
    .点击 = 点击输入面板,
    .抬起 = 输入面板抬起,
    .重置 = 重置输入面板,
};

static int 应用输入面板(ui_context *上下文, ag_error *错误)
{
    return 添加上下文输入面板(上下文, &输入面板插件, 错误);
}

const ui_plugin_v1 ag_ui_plugin_composer_panel = {
    .ABI版本 = UI_PLUGIN_ABI_VERSION,
    .标识 = "ui.composer_panel",
    .名称 = "输入面板",
    .版本 = "1.2.0",
    .描述 = "绘制输入框、模型档案、思考强度、工作模式和上下文用量。",
    .应用 = 应用输入面板,
};
