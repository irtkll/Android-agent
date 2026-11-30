#ifndef AGENT_UI_PLUGIN_H
#define AGENT_UI_PLUGIN_H

#include "agent/config.h"
#include "插件宿主/error.h"
#include "agent/plugin.h"
#include "agent/usage.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 公共 UI 插件 ABI：只有本头文件声明的接口允许被动态 UI 插件解析。
 * SDL 后端、布局、输入框和滚动状态实现符号在编译时隐藏。 */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define UI_PLUGIN_ABI_VERSION 12u

typedef struct ui_plugin_host ui_plugin_host;
typedef struct ui_context ui_context;

typedef enum ui_setting_kind {
    UI_SETTING_TEXT = 0,
    UI_SETTING_PASSWORD,
    UI_SETTING_TOGGLE,
    UI_SETTING_LABEL,
    UI_SETTING_CHOICE,
    UI_SETTING_ACTION,
} ui_setting_kind;

typedef struct ui_setting_item {
    const char *标题;
    const char *说明;
    const char *占位;
    ui_setting_kind 类型;
    const char *(*读取文本)(ui_context *上下文);
    int (*写入文本)(ui_context *上下文, const char *文本, ag_error *错误);
    bool (*读取开关)(ui_context *上下文);
    int (*写入开关)(ui_context *上下文, bool 值, ag_error *错误);
    size_t (*选项数量)(ui_context *上下文);
    const char *(*选项文本)(ui_context *上下文, size_t 序号);
    size_t (*读取选项)(ui_context *上下文);
    int (*写入选项)(ui_context *上下文, size_t 序号, ag_error *错误);
    int (*执行)(ui_context *上下文, ag_error *错误);
} ui_setting_item;


typedef struct ui_rect {
    float x;
    float y;
    float w;
    float h;
} ui_rect;

typedef struct ui_color {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
} ui_color;

typedef enum ui_font_kind {
    UI_FONT_BODY = 0,
    UI_FONT_SMALL,
    UI_FONT_TITLE,
    UI_FONT_MONO,
} ui_font_kind;

typedef enum ui_theme_color {
    UI_THEME_BACKGROUND = 0,
    UI_THEME_PANEL,
    UI_THEME_PANEL_LIGHT,
    UI_THEME_BORDER,
    UI_THEME_TEXT,
    UI_THEME_MUTED,
    UI_THEME_ACCENT,
    UI_THEME_USER,
    UI_THEME_ERROR,
    UI_THEME_ERROR_BG,
    UI_THEME_DARK_TEXT,
    UI_THEME_HINT_BG,
    UI_THEME_ACCENT_DARK,
    UI_THEME_SURFACE_LOW,
    UI_THEME_PRIMARY_CONTAINER,
    UI_THEME_ON_PRIMARY_CONTAINER,
    UI_THEME_OUTLINE_VARIANT,
    UI_THEME_SCRIM,
} ui_theme_color;

typedef enum ui_icon {
    UI_ICON_BACK = 0,
    UI_ICON_SETTINGS,
    UI_ICON_NEW_CHAT,
    UI_ICON_SEND,
    UI_ICON_STOP,
    UI_ICON_CLOSE,
    UI_ICON_ATTACH,
    UI_ICON_CHEVRON_DOWN,
    UI_ICON_CHECK,
    UI_ICON_COPY,
    UI_ICON_SPARKLE,
    UI_ICON_TOOL,
    UI_ICON_ERROR,
    UI_ICON_MORE,
    UI_ICON_SUMMARY,
    UI_ICON_DELETE,
} ui_icon;

typedef struct ui_draw_ops {
    void *用户;
    float (*测量文本)(void *用户, ui_font_kind 字体,
                      const char *文本, size_t 长度);
    float (*行高)(void *用户, ui_font_kind 字体);
    float (*基线)(void *用户, ui_font_kind 字体);
    void (*绘制文本)(void *用户, ui_font_kind 字体,
                     const char *文本, size_t 长度,
                     float x, float 基线, ui_color 颜色);
    void (*填充矩形)(void *用户, ui_rect 区域, ui_color 颜色);
    void (*填充圆角矩形)(void *用户, ui_rect 区域, float 半径,
                        ui_color 颜色);
    void (*绘制圆角边框)(void *用户, ui_rect 区域, float 半径,
                        float 线宽, ui_color 边框, ui_color 填充);
    void (*填充圆形)(void *用户, float 圆心横坐标, float 圆心纵坐标,
                     float 半径, ui_color 颜色);
    void (*绘制圆弧)(void *用户, float 圆心横坐标, float 圆心纵坐标,
                     float 半径, float 线宽, float 起角, float 扫角,
                     ui_color 颜色);
    void (*绘制纹理)(void *用户, void *纹理, ui_rect 区域);
    void (*绘制图标)(void *用户, ui_icon 图标, ui_rect 区域,
                     float 线宽, ui_color 颜色);
    void (*绘制阴影)(void *用户, ui_rect 区域, float 半径,
                     float 高度, ui_color 颜色);
    void (*开始按压)(void *用户, ui_rect 区域, float 圆角);
    void (*结束按压)(void *用户);
    void (*取消按压)(void *用户);
    ui_color (*主题颜色)(void *用户, ui_theme_color 颜色);
    void (*设置裁剪)(void *用户, ui_rect 区域);
    void (*清除裁剪)(void *用户);
} ui_draw_ops;

typedef struct ui_font_glyph {
    int 宽;
    int 高;
    int 左移;
    int 上移;
    int 行跨度;
    float 步进;
    const uint8_t *位图;
} ui_font_glyph;

typedef struct ui_font_provider {
    const char *标识;
    bool (*初始化)(void *状态, int 正文像素, int 小号像素,
                    int 标题像素, int 等宽像素, ag_error *错误);
    bool (*度量)(void *状态, ui_font_kind 字体, float *行高, float *基线);
    bool (*取字形)(void *状态, ui_font_kind 字体, uint32_t 码点,
                  ui_font_glyph *字形);
    void (*销毁)(void *状态);
} ui_font_provider;

int 添加上下文字体提供者(ui_context *上下文,
                          const ui_font_provider *提供者, void *状态,
                          ag_error *错误);
const ui_font_provider *取界面字体提供者(const ui_plugin_host *宿主,
                                          void **状态);
void 设置界面绘制操作(ui_plugin_host *宿主,
                       const ui_draw_ops *绘制);
void 设置界面字体刷新回调(ui_plugin_host *宿主,
                          bool (*刷新字体)(void *用户), void *用户);


typedef enum ui_chat_role {
    UI_CHAT_USER = 0,
    UI_CHAT_ASSISTANT,
    UI_CHAT_REASONING,
    UI_CHAT_TOOL,
    UI_CHAT_ERROR,
    UI_CHAT_TIP,
    UI_CHAT_TOOL_OUTPUT,
} ui_chat_role;

typedef struct ui_text_span {
    size_t 起点;
    size_t 长度;
    int 类型; /* 1 = added, 2 = removed */
} ui_text_span;

typedef struct ui_chat_message_view {
    ui_chat_role 角色;
    const char *标题;
    const char *正文;
    bool 是错误;
    bool 是差异;
    float 纵坐标;
    float 高度;
    float 气泡宽;
    float 聊天宽;
    float 边距;
    float 缩放;
    float 滚动;
    ui_font_kind 字体;
    const size_t *行起点;
    const size_t *行长;
    size_t 行数;
    const ui_text_span *差异高亮;
    size_t 差异高亮数量;
    ui_rect 操作按钮;
    bool 显示操作;
} ui_chat_message_view;

typedef struct ui_chat_renderer {
    const char *标识;
    bool (*匹配)(ui_context *上下文, ui_chat_role 角色);
    void (*绘制)(ui_context *上下文,
                 const ui_chat_message_view *消息,
                 const ui_draw_ops *绘制);
} ui_chat_renderer;

int 添加上下文聊天渲染器(ui_context *上下文,
                          const ui_chat_renderer *渲染器, ag_error *错误);

typedef struct ui_attachment_view {
    const char *路径;
    const char *名称;
    const char *类型;
    void *图像;
} ui_attachment_view;

typedef struct ui_composer_view {
    const char *文本;
    const char *占位;
    bool 聚焦;
    bool 运行中;
    bool 取消中;
    bool 有密钥;
    bool 可发送;
    bool 显示光标;
    float 光标横坐标;
    ui_rect 输入框;
    ui_rect 发送按钮;
    ui_rect 控制区;
    ui_rect 模型按钮;
    ui_rect 思考按钮;
    ui_rect 模式按钮;
    ui_rect 用量按钮;
    ui_rect 附件区;
    const ui_attachment_view *附件;
    size_t 附件数量;
    const ag_usage *用量;
    int 上下文窗口;
    float 每秒令牌;
    bool 速度有效;
    bool 速度估算;
    float 缩放;
} ui_composer_view;

typedef struct ui_composer_panel {
    const char *标识;
    void (*绘制)(ui_context *上下文, const ui_composer_view *视图,
                 const ui_draw_ops *绘制);
    bool (*点击)(ui_context *上下文, const ui_composer_view *视图,
                 float 横坐标, float 纵坐标);
    void (*抬起)(ui_context *上下文, const ui_composer_view *视图,
                 float 横坐标, float 纵坐标);
    void (*重置)(ui_context *上下文);
} ui_composer_panel;

int 添加上下文输入面板(ui_context *上下文,
                        const ui_composer_panel *面板, ag_error *错误);
const ui_composer_panel *取界面输入面板(const ui_plugin_host *宿主,
                                        ui_context **上下文);
void 设置界面输入面板回调(ui_plugin_host *宿主,
                           void (*聚焦输入)(void *用户),
                           void (*发送输入)(void *用户),
                           void (*取消回合)(void *用户));
int 聚焦界面输入(ui_context *上下文);
int 发送界面输入(ui_context *上下文);
int 取消界面回合(ui_context *上下文);

typedef struct ui_permission_view {
    const char *工具名;
    const char *参数;
    const char *提示;
    const size_t *参数行起点;
    const size_t *参数行长;
    size_t 参数行数;
    float 参数高度;
    float 窗口宽;
    float 有效底;
    float 安全区顶;
    float 边距;
    float 缩放;
} ui_permission_view;

typedef struct ui_permission_panel {
    const char *标识;
    void (*绘制)(ui_context *上下文, const ui_permission_view *视图,
                 const ui_draw_ops *绘制);
    bool (*点击)(ui_context *上下文, const ui_permission_view *视图,
                 const ui_draw_ops *绘制, float 横坐标, float 纵坐标);
} ui_permission_panel;

int 添加上下文权限面板(ui_context *上下文,
                        const ui_permission_panel *面板, ag_error *错误);
int 回答界面授权(ui_context *上下文, bool 允许);
const ui_permission_panel *取界面权限面板(const ui_plugin_host *宿主,
                                          ui_context **上下文);

typedef struct ui_permission_note {
    const char *标识;
    const char *(*文本)(ui_context *上下文, const char *工具名,
                        const char *参数);
} ui_permission_note;

int 添加上下文授权提示(ui_context *上下文,
                        const ui_permission_note *提示, ag_error *错误);
bool 取界面授权提示(const ui_plugin_host *宿主, const char *工具名,
                    const char *参数, char *输出, size_t 容量);

typedef struct ui_composer_action {
    const char *标题;
    bool (*可见)(ui_context *上下文);
    void (*触发)(ui_context *上下文);
} ui_composer_action;

int 添加上下文输入动作(ui_context *上下文,
                          const ui_composer_action *动作, ag_error *错误);
int 设置界面输入文本(ui_context *上下文, const char *文本);
void 打开界面上下文选择器(ui_context *上下文);
void 移除界面上下文附件(ui_context *上下文, size_t 序号);
void 设置界面输入光标位置(ui_context *上下文, float 横坐标);
void 复制界面输入(ui_context *上下文);
void 开始界面按压(ui_context *上下文, ui_rect 区域, float 圆角);
void 结束界面按压(ui_context *上下文);
void 取消界面按压(ui_context *上下文);

typedef struct ui_settings_section {
    const char *标题;
    const ui_setting_item *项目;
    size_t 项目数量;
} ui_settings_section;

typedef const struct ui_plugin_v1 *(*ui_plugin_descriptor_fn)(void);

typedef struct ui_plugin_v1 {
    uint32_t ABI版本;
    const char *标识;
    const char *名称;
    const char *版本;
    const char *描述;
    int (*应用)(ui_context *上下文, ag_error *错误);
} ui_plugin_v1;

/* 插件上下文能力：设置分组注册与配置读写。 */
int 添加上下文设置分组(ui_context *上下文, const ui_settings_section *分组,
                        ag_error *错误);
const ag_config *取界面配置(ui_context *上下文);
const char *取界面工作区(ui_context *上下文);
int 应用界面配置(ui_context *上下文, const ag_config *配置, ag_error *错误);

/* 宿主侧接口：组合根创建宿主并加载静态 UI 插件。 */
ui_plugin_host *创建界面插件宿主(
    void *用户,
    const ui_draw_ops *绘制,
    const ag_config *(*取配置)(void *用户),
    const char *(*取工作区)(void *用户),
    int (*应用配置)(void *用户, const ag_config *配置, ag_error *错误),
    void (*设置输入)(void *用户, const char *文本),
    void (*回答授权)(void *用户, bool 允许),
    void (*选择上下文文件)(void *用户),
    void (*移除上下文附件)(void *用户, size_t 序号),
    void (*设置输入光标位置)(void *用户, float 横坐标),
    void (*复制输入)(void *用户));
void 销毁界面插件宿主(ui_plugin_host *宿主);
int 加载界面插件(ui_plugin_host *宿主, const ui_plugin_v1 *插件,
                  ag_error *错误);
int 加载内置界面插件(ui_plugin_host *宿主, const ag_config *配置,
                      ag_error *错误);
int 加载动态界面插件(ui_plugin_host *宿主, const char *路径,
                      ag_error *错误);
int 卸载界面插件(ui_plugin_host *宿主, const char *标识, ag_error *错误);
int 重载界面插件(ui_plugin_host *宿主, const char *标识, ag_error *错误);

size_t 界面设置分组数量(const ui_plugin_host *宿主);
const ui_settings_section *取界面设置分组(const ui_plugin_host *宿主,
                                          size_t 序号);
ui_context *取界面设置分组上下文(const ui_plugin_host *宿主, size_t 序号);
const ui_draw_ops *取界面绘制操作(const ui_plugin_host *宿主);
const ui_chat_renderer *查找界面聊天渲染器(const ui_plugin_host *宿主,
                                            ui_chat_role 角色,
                                            ui_context **上下文);
size_t 界面输入动作数量(const ui_plugin_host *宿主);
const ui_composer_action *取界面输入动作(const ui_plugin_host *宿主,
                                          size_t 序号);
ui_context *取界面输入动作上下文(const ui_plugin_host *宿主, size_t 序号);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
