#ifndef AGENT_UI_INTERNAL_H
#define AGENT_UI_INTERNAL_H

#include "agent/agent.h"
#include "agent/config.h"
#include "agent/kernel.h"
#include "catalog.h"
#include "ui_font.h"
#include "ui_plugin.h"
#include "ui_queue.h"
#include "ui_text.h"

#include <SDL3/SDL.h>

#include <stdbool.h>
#include <stddef.h>

typedef enum 聊天角色 {
    聊天_用户 = 0,
    聊天_助手,
    聊天_推理,
    聊天_工具,
    聊天_错误,
    聊天_提示,
    聊天_工具输出,
} 聊天角色;

typedef struct 滚动物理 {
    bool 惯性;
    Uint64 开始;
    double 起点;
    double 终点;
    double 距离;
    float 时长;
    bool 回弹;
    Uint64 回弹开始;
    double 回弹起点;
    float 回弹时长;
} 滚动物理;

typedef struct 聊天消息 {
    聊天角色 角色;
    char *标题;
    char *正文;
    char *完整正文;
    size_t 原始长度;
    bool 可折叠;
    bool 折叠;
    bool 错误;
    bool 差异;
    ui_text_span *差异高亮;
    size_t 差异高亮数量;
    bool 脏;
    ui_layout 布局;
    float 高度;
    float 气泡宽;
    float 滚动;
    float 最大滚动;
    float 滚动速度;
    Uint64 上次滚动时间;
    SDL_FRect 操作按钮;
    bool 显示操作;
    SDL_FRect 区域;
    滚动物理 物理;
} 聊天消息;

typedef struct 聊天列表 {
    聊天消息 *项目;
    size_t 数量;
    size_t 容量;
} 聊天列表;

typedef struct 输入框 {
    char *文本;
    size_t 长度;
    size_t 容量;
    size_t 光标;
    bool 聚焦;
} 输入框;

typedef struct 设置项视图 {
    const ui_setting_item *项目;
    ui_context *上下文;
    const char *分组标题;
    输入框 输入;
    bool 开关值;
    bool 密码;
    size_t 选项值;
    size_t 选项显示数量;
    SDL_FRect 选项按钮[8];
    SDL_FRect 行;
    SDL_FRect 输入框区域;
    SDL_FRect 开关;
    float 开关动画;
} 设置项视图;

typedef struct 设置状态 {
    bool 显示;
    设置项视图 *项目;
    size_t 项目数量;
    long 活动;
    char 错误[512];
    SDL_FRect 返回按钮;
    float 滚动;
    float 最大滚动;
    float 滚动速度;
    Uint64 上次滚动时间;
    Uint64 进入开始;
    bool 关闭中;
    Uint64 离开开始;
    bool 拖动中;
    滚动物理 物理;
    bool 指针按下;
    bool 已拖动;
    long 按下项;
    float 按下x;
    float 按下y;
    float 上次指针y;
} 设置状态;

typedef struct 输入动作视图 {
    const ui_composer_action *动作;
    ui_context *上下文;
    SDL_FRect 区域;
    bool 可见;
} 输入动作视图;

typedef struct 上下文附件 {
    char *路径;
    char *名称;
    char *类型;
    char *MIME;
    void *图像;
} 上下文附件;

typedef struct 权限状态 {
    SDL_Mutex *锁;
    SDL_Condition *条件;
    bool 等待中;
    bool 已答复;
    bool 允许;
    bool 显示;
    char *工具名;
    char *参数;
    char 提示[256];
    ui_layout 布局;
    bool 布局脏;
    SDL_FRect 允许按钮;
    SDL_FRect 拒绝按钮;
} 权限状态;

typedef struct 应用 {
    SDL_Window *窗口;
    SDL_Renderer *渲染器;
    FT_Library 字体库;
    ui_font 正文字体;
    ui_font 小字体;
    ui_font 标题字体;
    ui_font 等宽字体;
    bool 字体就绪;
    ui_draw_ops 绘制操作;
    SDL_Rect 裁剪栈[8];
    bool 裁剪栈有效[8];
    int 裁剪深度;

    float 缩放;
    int 宽;
    int 高;
    float 边距;
    SDL_Rect 安全区;
    int 键盘高;
    float 有效底;
    float 顶栏高;
    float 输入区高;
    SDL_FRect 聊天区;
    SDL_FRect 新对话按钮;
    SDL_FRect 设置按钮;
    SDL_FRect 输入框区域;
    SDL_FRect 发送按钮;
    SDL_FRect 控制区;
    SDL_FRect 模型按钮;
    SDL_FRect 思考按钮;
    SDL_FRect 模式按钮;
    SDL_FRect 用量按钮;
    SDL_FRect 附件区;
    SDL_FRect 输入动作区域;
    bool 有输入动作;

    char *数据目录;
    char *配置路径;
    char *工作区;
    ag_config 配置;

    ag_context 宿主上下文;
    ag_agent_domain *域;
    ag_agent *代理;
    bool 运行时可用;
    ui_plugin_host *界面插件;

    SDL_Thread *工作线程;
    bool 运行中;
    bool 取消中;
    ui_queue 队列;

    聊天列表 聊天;
    输入框 输入;
    上下文附件 附件列表[4];
    size_t 附件数量;
    ui_attachment_view 附件视图[4];
    输入动作视图 *输入动作;
    size_t 输入动作数量;
    设置状态 设置;
    权限状态 权限;

    long 当前助手;
    long 当前推理;
    long 当前工具;

    ag_usage 上次用量;
    bool 有用量;
    float 每秒令牌;
    bool 速度有效;
    bool 速度估算;
    Uint64 实时开始;
    size_t 实时令牌;
    float 实时速度;

    double 滚动;
    double 最大滚动;
    double 内容高;
    float 滚动速度;
    Uint64 上次滚动时间;
    bool 自动底部;
    滚动物理 物理;
    bool 滚动恢复等待;
    double 恢复滚动;
    bool 恢复到底部;
    bool 滚动状态脏;
    Uint64 滚动保存时间;
    bool 拖动中;
    bool 拖动待定;
    float 拖动起点y;
    bool 工具滚动中;
    long 工具滚动消息;
    bool 手指活动;
    SDL_FingerID 手指标识;
    float 上次指针y;
    bool 涟漪活动;
    float 涟漪x;
    float 涟漪y;
    Uint64 涟漪开始;
    bool 按压有效;
    SDL_FRect 按压区域;
    float 按压圆角;
    Uint64 按压结束;
    bool 看到错误;
    bool 看到取消;
    bool 退出;
    bool 显示回到底部;
    char 轻提示[192];
    Uint64 轻提示到期;
    SDL_FRect 回到底部按钮;
    SDL_FRect 建议按钮[3];
    size_t 建议数量;

    int 上次宽;
    int 上次高;
} 应用;

int SDL界面运行(void);
int 获取键盘高度(void);
void 隐藏Android键盘(void);
void 显示Android键盘(void);
void 轻触反馈(void);

void 初始化绘制操作(ui_draw_ops *操作, 应用 *界面);
void 填充权限视图(应用 *界面, ui_permission_view *视图);
void 填充输入面板视图(应用 *界面, ui_composer_view *视图);
void 更新布局(应用 *界面);
void 绘制界面(应用 *界面);

long 添加聊天(应用 *界面, 聊天角色 角色, const char *标题,
              const char *正文, bool 错误);
void 追加聊天文本(应用 *界面, long 索引, const char *文本);
void 清空聊天(应用 *界面);
void 添加欢迎(应用 *界面);
void 保存界面滚动状态(应用 *界面);
void 读取界面滚动状态(应用 *界面);

void 输入框初始化(输入框 *框, const char *初始);
void 输入框销毁(输入框 *框);
void 输入框设置(输入框 *框, const char *文本);
void 输入框插入(输入框 *框, const char *文本);
bool 输入框退格(输入框 *框);
bool 输入框删除(输入框 *框);
void 输入框左移(输入框 *框);
void 输入框右移(输入框 *框);
void 输入框行首(输入框 *框);
void 输入框行尾(输入框 *框);
void 输入框粘贴(输入框 *框, const char *文本);

void 打开设置(应用 *界面);
void 关闭设置(应用 *界面);
void 释放设置视图(应用 *界面);
bool 重建设置视图(应用 *界面);
void 聚焦设置项(应用 *界面, size_t 序号);
void 聚焦聊天输入(应用 *界面);
void 停止输入法(应用 *界面);
void 应用设置项文本(应用 *界面);
void 应用设置项开关(应用 *界面, size_t 序号);
void 重建输入动作视图(应用 *界面);
void 释放输入动作视图(应用 *界面);
size_t 更新输入动作可见性(应用 *界面);

int 加载字体界面插件(ui_plugin_host *宿主, const ag_config *配置,
                      ag_error *错误);

#endif
