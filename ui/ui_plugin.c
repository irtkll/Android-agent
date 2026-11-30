#include "ui_plugin.h"

#include "插件宿主/util.h"

#include <dlfcn.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

typedef struct ui_分组条目 {
    const ui_settings_section *分组;
    ui_context *上下文;
} ui_分组条目;

typedef struct ui_聊天条目 {
    const ui_chat_renderer *渲染器;
    ui_context *上下文;
} ui_聊天条目;

typedef struct ui_动作条目 {
    const ui_composer_action *动作;
    ui_context *上下文;
} ui_动作条目;

typedef struct ui_提示条目 {
    const ui_permission_note *提示;
    ui_context *上下文;
} ui_提示条目;

typedef struct ui_面板条目 {
    const ui_permission_panel *面板;
    ui_context *上下文;
} ui_面板条目;

typedef struct ui_输入面板条目 {
    const ui_composer_panel *面板;
    ui_context *上下文;
} ui_输入面板条目;

typedef struct ui_字体条目 {
    const ui_font_provider *提供者;
    void *状态;
    ui_context *上下文;
} ui_字体条目;

typedef struct ui_清理 {
    void (*函数)(void *用户);
    void *用户;
    struct ui_清理 *下一个;
} ui_清理;

typedef struct ui_适配器 {
    const ui_plugin_v1 *插件;
    ui_plugin_host *宿主;
    ui_清理 *清理表;
} ui_适配器;

struct ui_context {
    ui_plugin_host *宿主;
    const ui_plugin_v1 *插件;
    ag_context 能力上下文;
};

struct ui_plugin_host {
    void *用户;
    const ui_draw_ops *绘制;
    const ag_config *(*取配置)(void *用户);
    const char *(*取工作区)(void *用户);
    int (*应用配置)(void *用户, const ag_config *配置, ag_error *错误);
    void (*设置输入)(void *用户, const char *文本);
    void (*回答授权)(void *用户, bool 允许);
    void (*聚焦输入)(void *用户);
    void (*发送输入)(void *用户);
    void (*取消回合)(void *用户);
    void (*选择上下文文件)(void *用户);
    void (*移除上下文附件)(void *用户, size_t 序号);
    void (*设置输入光标位置)(void *用户, float 横坐标);
    void (*复制输入)(void *用户);
    bool (*刷新字体)(void *用户);
    void *刷新字体用户;

    ui_分组条目 *分组列表;
    size_t 分组数量;
    size_t 分组容量;

    ui_聊天条目 *聊天列表;
    size_t 聊天数量;
    size_t 聊天容量;

    ui_动作条目 *动作列表;
    size_t 动作数量;
    size_t 动作容量;

    ui_提示条目 *提示列表;
    size_t 提示数量;
    size_t 提示容量;

    ui_面板条目 *面板列表;
    size_t 面板数量;
    size_t 面板容量;

    ui_字体条目 *字体列表;
    size_t 字体数量;
    size_t 字体容量;

    ui_输入面板条目 *输入面板列表;
    size_t 输入面板数量;
    size_t 输入面板容量;

    void **句柄列表;
    size_t 句柄数量;
    size_t 句柄容量;

    ui_适配器 **适配器列表;
    size_t 适配器数量;
    size_t 适配器容量;
};

static bool 追加分组(ui_plugin_host *宿主, const ui_settings_section *分组,
                        ui_context *上下文)
{
    if (宿主->分组数量 == 宿主->分组容量) {
        size_t 容量 = 宿主->分组容量 ? 宿主->分组容量 * 2 : 8;
        ui_分组条目 *列表 = 重新分配内存(
            宿主->分组列表, 容量 * sizeof(ui_分组条目));
        if (!列表) {
            return false;
        }
        宿主->分组列表 = 列表;
        宿主->分组容量 = 容量;
    }
    宿主->分组列表[宿主->分组数量++] = (ui_分组条目){
        .分组 = 分组,
        .上下文 = 上下文,
    };
    return true;
}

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
    void (*复制输入)(void *用户))
{
    if (!取配置 || !应用配置) {
        return NULL;
    }
    ui_plugin_host *宿主 = 分配清零内存(1, sizeof(*宿主));
    if (!宿主) {
        return NULL;
    }
    宿主->用户 = 用户;
    宿主->绘制 = 绘制;
    宿主->取配置 = 取配置;
    宿主->取工作区 = 取工作区;
    宿主->应用配置 = 应用配置;
    宿主->设置输入 = 设置输入;
    宿主->回答授权 = 回答授权;
    宿主->选择上下文文件 = 选择上下文文件;
    宿主->移除上下文附件 = 移除上下文附件;
    宿主->设置输入光标位置 = 设置输入光标位置;
    宿主->复制输入 = 复制输入;
    return 宿主;
}

void 销毁界面插件宿主(ui_plugin_host *宿主)
{
    if (!宿主) {
        return;
    }
    /* UI 插件上下文由内核上下文持有；这里只释放 UI 宿主的缓存和适配器。 */
    free(宿主->分组列表);
    free(宿主->聊天列表);
    free(宿主->动作列表);
    free(宿主->提示列表);
    free(宿主->字体列表);
    free(宿主->输入面板列表);
    free(宿主->面板列表);
    for (size_t 索引 = 0; 索引 < 宿主->适配器数量; 索引++) {
        free(宿主->适配器列表[索引]);
    }
    free(宿主->适配器列表);
    for (size_t 索引 = 0; 索引 < 宿主->句柄数量; 索引++) {
        dlclose(宿主->句柄列表[索引]);
    }
    free(宿主->句柄列表);
    free(宿主);
}



static void 通知字体变化(ui_plugin_host *宿主,
                         const ui_font_provider *字体前, void *状态前);

int 加载动态界面插件(ui_plugin_host *宿主, const char *路径,
                      ag_error *错误)
{
    if (!宿主 || !路径) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui plugin path");
        return AG_ERR_INVALID;
    }
#if defined(__ANDROID__)
    char 真实路径[PATH_MAX];
    /* 先规范化再检查，否则 /.verified/../.. 或已验证目录里的符号链接
     * 都能绕过来源检查。 */
    if (!realpath(路径, 真实路径) ||
        !strstr(真实路径, "/.verified/")) {
        设置错误(错误, AG_ERR_PERMISSION,
                 "Android UI plugins must come from the verified plugin store");
        return AG_ERR_PERMISSION;
    }
#endif
    void *句柄 = dlopen(路径, RTLD_NOW | RTLD_LOCAL);
    if (!句柄) {
        设置错误(错误, AG_ERR_IO, "cannot load ui plugin: %s", dlerror());
        return AG_ERR_IO;
    }
    ui_plugin_descriptor_fn 描述符 =
        (ui_plugin_descriptor_fn)dlsym(句柄, "ui_plugin_descriptor");
    if (!描述符) {
        dlclose(句柄);
        设置错误(错误, AG_ERR_INVALID,
                 "ui_plugin_descriptor missing in %s", 路径);
        return AG_ERR_INVALID;
    }
    const ui_plugin_v1 *插件 = 描述符();
    /* 先扩容句柄表：插件一旦加载成功，slot 里的函数指针就指向这个
     * 模块；扩容失败再 dlclose 会造成悬垂代码指针。 */
    if (宿主->句柄数量 == 宿主->句柄容量) {
        size_t 容量 = 宿主->句柄容量 ? 宿主->句柄容量 * 2 : 4;
        void **列表 = 重新分配内存(
            宿主->句柄列表, 容量 * sizeof(void *));
        if (!列表) {
            dlclose(句柄);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        宿主->句柄列表 = 列表;
        宿主->句柄容量 = 容量;
    }
    int 结果码 = 加载界面插件(宿主, 插件, 错误);
    if (结果码 != AG_OK) {
        dlclose(句柄);
        return 结果码;
    }
    宿主->句柄列表[宿主->句柄数量++] = 句柄;
    return AG_OK;
}

static void 移除上下文槽位(ui_context *上下文)
{
    if (!上下文 || !上下文->宿主) {
        return;
    }
    ui_plugin_host *宿主 = 上下文->宿主;
    for (size_t 索引 = 宿主->分组数量; 索引 > 0; 索引--) {
        if (宿主->分组列表[索引 - 1].上下文 != 上下文) {
            continue;
        }
        for (size_t 移动 = 索引; 移动 < 宿主->分组数量; 移动++) {
            宿主->分组列表[移动 - 1] = 宿主->分组列表[移动];
        }
        宿主->分组数量--;
    }
    for (size_t 索引 = 宿主->聊天数量; 索引 > 0; 索引--) {
        if (宿主->聊天列表[索引 - 1].上下文 != 上下文) {
            continue;
        }
        for (size_t 移动 = 索引; 移动 < 宿主->聊天数量; 移动++) {
            宿主->聊天列表[移动 - 1] = 宿主->聊天列表[移动];
        }
        宿主->聊天数量--;
    }
    for (size_t 索引 = 宿主->动作数量; 索引 > 0; 索引--) {
        if (宿主->动作列表[索引 - 1].上下文 != 上下文) {
            continue;
        }
        for (size_t 移动 = 索引; 移动 < 宿主->动作数量; 移动++) {
            宿主->动作列表[移动 - 1] = 宿主->动作列表[移动];
        }
        宿主->动作数量--;
    }
    for (size_t 索引 = 宿主->提示数量; 索引 > 0; 索引--) {
        if (宿主->提示列表[索引 - 1].上下文 != 上下文) {
            continue;
        }
        for (size_t 移动 = 索引; 移动 < 宿主->提示数量; 移动++) {
            宿主->提示列表[移动 - 1] = 宿主->提示列表[移动];
        }
        宿主->提示数量--;
    }
    for (size_t 索引 = 宿主->面板数量; 索引 > 0; 索引--) {
        if (宿主->面板列表[索引 - 1].上下文 != 上下文) {
            continue;
        }
        for (size_t 移动 = 索引; 移动 < 宿主->面板数量; 移动++) {
            宿主->面板列表[移动 - 1] = 宿主->面板列表[移动];
        }
        宿主->面板数量--;
    }
    for (size_t 索引 = 宿主->字体数量; 索引 > 0; 索引--) {
        ui_字体条目 *条目 = &宿主->字体列表[索引 - 1];
        if (条目->上下文 != 上下文) {
            continue;
        }
        if (条目->提供者 && 条目->提供者->销毁 && 条目->状态) {
            条目->提供者->销毁(条目->状态);
        }
        for (size_t 移动 = 索引; 移动 < 宿主->字体数量; 移动++) {
            宿主->字体列表[移动 - 1] = 宿主->字体列表[移动];
        }
        宿主->字体数量--;
    }
    for (size_t 索引 = 宿主->输入面板数量; 索引 > 0; 索引--) {
        if (宿主->输入面板列表[索引 - 1].上下文 != 上下文) {
            continue;
        }
        for (size_t 移动 = 索引; 移动 < 宿主->输入面板数量; 移动++) {
            宿主->输入面板列表[移动 - 1] = 宿主->输入面板列表[移动];
        }
        宿主->输入面板数量--;
    }
}

static void 释放界面上下文(void *用户)
{
    ui_context *上下文 = (ui_context *)用户;
    if (上下文) {
        移除上下文槽位(上下文);
    }
    free(用户);
}

static int 添加界面清理(ui_适配器 *适配器, void (*函数)(void *用户),
                     void *用户, ag_error *错误)
{
    if (!适配器 || !函数) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui cleanup");
        return AG_ERR_INVALID;
    }
    ui_清理 *清理 = 分配清零内存(1, sizeof(*清理));
    if (!清理) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    清理->函数 = 函数;
    清理->用户 = 用户;
    清理->下一个 = 适配器->清理表;
    适配器->清理表 = 清理;
    return AG_OK;
}

static void 运行界面清理(ui_适配器 *适配器)
{
    if (!适配器) {
        return;
    }
    ui_清理 *清理 = 适配器->清理表;
    适配器->清理表 = NULL;
    while (清理) {
        ui_清理 *下一个 = 清理->下一个;
        if (清理->函数) {
            清理->函数(清理->用户);
        }
        free(清理);
        清理 = 下一个;
    }
}

static int 应用界面适配器(ag_context 能力上下文, const char *配置JSON,
                          ag_error *错误)
{
    (void)配置JSON;
    ui_适配器 *适配器 = (ui_适配器 *)(uintptr_t)能力上下文;
    if (!适配器 || !适配器->插件 || !适配器->宿主) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui plugin adapter");
        return AG_ERR_INVALID;
    }
    ui_context *上下文 = 分配清零内存(1, sizeof(*上下文));
    if (!上下文) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    上下文->宿主 = 适配器->宿主;
    上下文->插件 = 适配器->插件;
    上下文->能力上下文 = 能力上下文;
    int 结果码 = 添加界面清理(适配器, 释放界面上下文, 上下文, 错误);
    if (结果码 != AG_OK) {
        free(上下文);
        return 结果码;
    }
    return 适配器->插件->应用(上下文, 错误);
}

static bool 追加适配器(ui_plugin_host *宿主, ui_适配器 *适配器)
{
    if (宿主->适配器数量 == 宿主->适配器容量) {
        size_t 容量 = 宿主->适配器容量 ? 宿主->适配器容量 * 2 : 8;
        ui_适配器 **列表 = 重新分配内存(
            宿主->适配器列表, 容量 * sizeof(*列表));
        if (!列表) {
            return false;
        }
        宿主->适配器列表 = 列表;
        宿主->适配器容量 = 容量;
    }
    宿主->适配器列表[宿主->适配器数量++] = 适配器;
    return true;
}

int 加载界面插件(ui_plugin_host *宿主, const ui_plugin_v1 *插件,
                  ag_error *错误)
{
    if (!宿主 || !插件 || !插件->标识 || !插件->应用) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui plugin");
        return AG_ERR_INVALID;
    }
    if (插件->ABI版本 != UI_PLUGIN_ABI_VERSION) {
        设置错误(错误, AG_ERR_UNSUPPORTED,
                 "ui plugin %s ABI mismatch: %u", 插件->标识,
                 插件->ABI版本);
        return AG_ERR_UNSUPPORTED;
    }
    ui_适配器 *适配器 = 分配清零内存(1, sizeof(*适配器));
    if (!适配器) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    适配器->插件 = 插件;
    适配器->宿主 = 宿主;
    if (!追加适配器(宿主, 适配器)) {
        free(适配器);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    void *字体状态前 = NULL;
    const ui_font_provider *字体前 = 取界面字体提供者(宿主, &字体状态前);
    int 结果码 = 应用界面适配器((ag_context)(uintptr_t)适配器, "{}",
                                  错误);
    if (结果码 != AG_OK) {
        运行界面清理(适配器);
        宿主->适配器数量--;
        free(适配器);
        通知字体变化(宿主, 字体前, 字体状态前);
        return 结果码;
    }
    通知字体变化(宿主, 字体前, 字体状态前);
    return AG_OK;
}

static ui_适配器 *查找界面适配器(ui_plugin_host *宿主, const char *标识)
{
    if (!宿主 || !标识) {
        return NULL;
    }
    for (size_t 索引 = 0; 索引 < 宿主->适配器数量; 索引++) {
        ui_适配器 *适配器 = 宿主->适配器列表[索引];
        if (适配器 && 适配器->插件 && 适配器->插件->标识 &&
            strcmp(适配器->插件->标识, 标识) == 0) {
            return 适配器;
        }
    }
    return NULL;
}

static void 移除界面适配器(ui_plugin_host *宿主, ui_适配器 *适配器)
{
    if (!宿主 || !适配器) {
        return;
    }
    for (size_t 索引 = 0; 索引 < 宿主->适配器数量; 索引++) {
        if (宿主->适配器列表[索引] != 适配器) {
            continue;
        }
        for (size_t 移动 = 索引 + 1; 移动 < 宿主->适配器数量; 移动++) {
            宿主->适配器列表[移动 - 1] = 宿主->适配器列表[移动];
        }
        宿主->适配器数量--;
        free(适配器);
        return;
    }
}

int 卸载界面插件(ui_plugin_host *宿主, const char *标识, ag_error *错误)
{
    if (!宿主 || !标识 || !*标识) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui plugin unload request");
        return AG_ERR_INVALID;
    }
    ui_适配器 *适配器 = 查找界面适配器(宿主, 标识);
    if (!适配器) {
        设置错误(错误, AG_ERR_INVALID, "not a UI plugin: %s", 标识);
        return AG_ERR_INVALID;
    }
    void *字体状态前 = NULL;
    const ui_font_provider *字体前 = 取界面字体提供者(宿主, &字体状态前);
    运行界面清理(适配器);
    移除界面适配器(宿主, 适配器);
    通知字体变化(宿主, 字体前, 字体状态前);
    (void)错误;
    return AG_OK;
}

int 重载界面插件(ui_plugin_host *宿主, const char *标识, ag_error *错误)
{
    if (!宿主 || !标识 || !*标识) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui plugin reload request");
        return AG_ERR_INVALID;
    }
    ui_适配器 *适配器 = 查找界面适配器(宿主, 标识);
    if (!适配器) {
        设置错误(错误, AG_ERR_INVALID, "not a UI plugin: %s", 标识);
        return AG_ERR_INVALID;
    }
    void *字体状态前 = NULL;
    const ui_font_provider *字体前 = 取界面字体提供者(宿主, &字体状态前);
    运行界面清理(适配器);
    int 结果码 = 应用界面适配器((ag_context)(uintptr_t)适配器, "{}",
                                  错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    通知字体变化(宿主, 字体前, 字体状态前);
    return AG_OK;
}

int 添加上下文设置分组(ui_context *上下文, const ui_settings_section *分组,
                        ag_error *错误)
{
    if (!上下文 || !上下文->宿主 || !上下文->能力上下文 || !分组 ||
        !分组->标题) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui settings section");
        return AG_ERR_INVALID;
    }
    if (分组->项目数量 > 0 && !分组->项目) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui settings items");
        return AG_ERR_INVALID;
    }
    ui_plugin_host *宿主 = 上下文->宿主;
    if (!追加分组(宿主, 分组, 上下文)) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    return AG_OK;
}


int 添加上下文聊天渲染器(ui_context *上下文,
                          const ui_chat_renderer *渲染器, ag_error *错误)
{
    if (!上下文 || !上下文->宿主 || !上下文->能力上下文 || !渲染器 ||
        !渲染器->标识 || !渲染器->绘制) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui chat renderer");
        return AG_ERR_INVALID;
    }
    ui_plugin_host *宿主 = 上下文->宿主;
    if (宿主->聊天数量 == 宿主->聊天容量) {
        size_t 容量 = 宿主->聊天容量 ? 宿主->聊天容量 * 2 : 4;
        ui_聊天条目 *列表 = 重新分配内存(
            宿主->聊天列表, 容量 * sizeof(ui_聊天条目));
        if (!列表) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        宿主->聊天列表 = 列表;
        宿主->聊天容量 = 容量;
    }
    宿主->聊天列表[宿主->聊天数量++] = (ui_聊天条目){
        .渲染器 = 渲染器,
        .上下文 = 上下文,
    };
    return AG_OK;
}


int 添加上下文输入动作(ui_context *上下文,
                          const ui_composer_action *动作, ag_error *错误)
{
    if (!上下文 || !上下文->宿主 || !上下文->能力上下文 || !动作 ||
        !动作->标题 || !动作->触发) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui composer action");
        return AG_ERR_INVALID;
    }
    ui_plugin_host *宿主 = 上下文->宿主;
    if (宿主->动作数量 == 宿主->动作容量) {
        size_t 容量 = 宿主->动作容量 ? 宿主->动作容量 * 2 : 4;
        ui_动作条目 *列表 = 重新分配内存(
            宿主->动作列表, 容量 * sizeof(ui_动作条目));
        if (!列表) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        宿主->动作列表 = 列表;
        宿主->动作容量 = 容量;
    }
    宿主->动作列表[宿主->动作数量++] = (ui_动作条目){
        .动作 = 动作,
        .上下文 = 上下文,
    };
    return AG_OK;
}


int 添加上下文授权提示(ui_context *上下文,
                        const ui_permission_note *提示, ag_error *错误)
{
    if (!上下文 || !上下文->宿主 || !上下文->能力上下文 || !提示 ||
        !提示->标识 || !提示->文本) {
        设置错误(错误, AG_ERR_INVALID, "invalid permission note");
        return AG_ERR_INVALID;
    }
    ui_plugin_host *宿主 = 上下文->宿主;
    if (宿主->提示数量 == 宿主->提示容量) {
        size_t 容量 = 宿主->提示容量 ? 宿主->提示容量 * 2 : 4;
        ui_提示条目 *列表 = 重新分配内存(
            宿主->提示列表, 容量 * sizeof(ui_提示条目));
        if (!列表) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        宿主->提示列表 = 列表;
        宿主->提示容量 = 容量;
    }
    宿主->提示列表[宿主->提示数量++] = (ui_提示条目){
        .提示 = 提示,
        .上下文 = 上下文,
    };
    return AG_OK;
}



int 添加上下文字体提供者(ui_context *上下文,
                          const ui_font_provider *提供者, void *状态,
                          ag_error *错误)
{
    if (!上下文 || !上下文->宿主 || !上下文->能力上下文 || !提供者 ||
        !提供者->标识 || !提供者->初始化 || !提供者->度量 ||
        !提供者->取字形) {
        设置错误(错误, AG_ERR_INVALID, "invalid font provider");
        return AG_ERR_INVALID;
    }
    ui_plugin_host *宿主 = 上下文->宿主;
    if (宿主->字体数量 == 宿主->字体容量) {
        size_t 容量 = 宿主->字体容量 ? 宿主->字体容量 * 2 : 2;
        ui_字体条目 *列表 = 重新分配内存(
            宿主->字体列表, 容量 * sizeof(ui_字体条目));
        if (!列表) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        宿主->字体列表 = 列表;
        宿主->字体容量 = 容量;
    }
    宿主->字体列表[宿主->字体数量++] = (ui_字体条目){
        .提供者 = 提供者,
        .状态 = 状态,
        .上下文 = 上下文,
    };
    return AG_OK;
}

int 添加上下文权限面板(ui_context *上下文,
                        const ui_permission_panel *面板, ag_error *错误)
{
    if (!上下文 || !上下文->宿主 || !上下文->能力上下文 || !面板 ||
        !面板->标识 || !面板->绘制 || !面板->点击) {
        设置错误(错误, AG_ERR_INVALID, "invalid permission panel");
        return AG_ERR_INVALID;
    }
    ui_plugin_host *宿主 = 上下文->宿主;
    if (宿主->面板数量 == 宿主->面板容量) {
        size_t 容量 = 宿主->面板容量 ? 宿主->面板容量 * 2 : 2;
        ui_面板条目 *列表 = 重新分配内存(
            宿主->面板列表, 容量 * sizeof(ui_面板条目));
        if (!列表) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        宿主->面板列表 = 列表;
        宿主->面板容量 = 容量;
    }
    宿主->面板列表[宿主->面板数量++] = (ui_面板条目){
        .面板 = 面板,
        .上下文 = 上下文,
    };
    return AG_OK;
}

int 回答界面授权(ui_context *上下文, bool 允许)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->回答授权) {
        return AG_ERR_UNSUPPORTED;
    }
    上下文->宿主->回答授权(上下文->宿主->用户, 允许);
    return AG_OK;
}

int 设置界面输入文本(ui_context *上下文, const char *文本)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->设置输入) {
        return AG_ERR_UNSUPPORTED;
    }
    上下文->宿主->设置输入(上下文->宿主->用户, 文本 ? 文本 : "");
    return AG_OK;
}

void 打开界面上下文选择器(ui_context *上下文)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->选择上下文文件) {
        return;
    }
    上下文->宿主->选择上下文文件(上下文->宿主->用户);
}

void 移除界面上下文附件(ui_context *上下文, size_t 序号)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->移除上下文附件) {
        return;
    }
    上下文->宿主->移除上下文附件(上下文->宿主->用户, 序号);
}

void 设置界面输入光标位置(ui_context *上下文, float 横坐标)
{
    if (!上下文 || !上下文->宿主 ||
        !上下文->宿主->设置输入光标位置) {
        return;
    }
    上下文->宿主->设置输入光标位置(上下文->宿主->用户, 横坐标);
}

void 复制界面输入(ui_context *上下文)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->复制输入) {
        return;
    }
    上下文->宿主->复制输入(上下文->宿主->用户);
}

void 开始界面按压(ui_context *上下文, ui_rect 区域, float 圆角)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->绘制 ||
        !上下文->宿主->绘制->开始按压) {
        return;
    }
    上下文->宿主->绘制->开始按压(上下文->宿主->绘制->用户,
                                 区域, 圆角);
}

void 结束界面按压(ui_context *上下文)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->绘制 ||
        !上下文->宿主->绘制->结束按压) {
        return;
    }
    上下文->宿主->绘制->结束按压(上下文->宿主->绘制->用户);
}

void 取消界面按压(ui_context *上下文)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->绘制 ||
        !上下文->宿主->绘制->取消按压) {
        return;
    }
    上下文->宿主->绘制->取消按压(上下文->宿主->绘制->用户);
}

const ag_config *取界面配置(ui_context *上下文)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->取配置) {
        return NULL;
    }
    return 上下文->宿主->取配置(上下文->宿主->用户);
}

const char *取界面工作区(ui_context *上下文)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->取工作区) {
        return "";
    }
    const char *工作区 = 上下文->宿主->取工作区(上下文->宿主->用户);
    return 工作区 ? 工作区 : "";
}

int 应用界面配置(ui_context *上下文, const ag_config *配置, ag_error *错误)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->应用配置) {
        设置错误(错误, AG_ERR_INVALID, "invalid ui context");
        return AG_ERR_INVALID;
    }
    return 上下文->宿主->应用配置(上下文->宿主->用户, 配置, 错误);
}

size_t 界面设置分组数量(const ui_plugin_host *宿主)
{
    return 宿主 ? 宿主->分组数量 : 0;
}

const ui_settings_section *取界面设置分组(const ui_plugin_host *宿主,
                                          size_t 序号)
{
    if (!宿主 || 序号 >= 宿主->分组数量) {
        return NULL;
    }
    return 宿主->分组列表[序号].分组;
}

ui_context *取界面设置分组上下文(const ui_plugin_host *宿主, size_t 序号)
{
    if (!宿主 || 序号 >= 宿主->分组数量) {
        return NULL;
    }
    return 宿主->分组列表[序号].上下文;
}

size_t 界面输入动作数量(const ui_plugin_host *宿主)
{
    return 宿主 ? 宿主->动作数量 : 0;
}

const ui_composer_action *取界面输入动作(const ui_plugin_host *宿主,
                                          size_t 序号)
{
    if (!宿主 || 序号 >= 宿主->动作数量) {
        return NULL;
    }
    return 宿主->动作列表[序号].动作;
}

ui_context *取界面输入动作上下文(const ui_plugin_host *宿主, size_t 序号)
{
    if (!宿主 || 序号 >= 宿主->动作数量) {
        return NULL;
    }
    return 宿主->动作列表[序号].上下文;
}

bool 取界面授权提示(const ui_plugin_host *宿主, const char *工具名,
                    const char *参数, char *输出, size_t 容量)
{
    if (输出 && 容量) {
        输出[0] = '\0';
    }
    if (!宿主) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < 宿主->提示数量; 索引++) {
        const ui_permission_note *提示 = 宿主->提示列表[索引].提示;
        const char *文本 = 提示->文本(宿主->提示列表[索引].上下文,
                                      工具名, 参数);
        if (文本 && *文本) {
            if (输出 && 容量) {
                复制字符串(输出, 文本, 容量);
            }
            return true;
        }
    }
    return false;
}


int 添加上下文输入面板(ui_context *上下文,
                        const ui_composer_panel *面板, ag_error *错误)
{
    if (!上下文 || !上下文->宿主 || !上下文->能力上下文 || !面板 ||
        !面板->标识 || !面板->绘制 || !面板->点击) {
        设置错误(错误, AG_ERR_INVALID, "invalid composer panel");
        return AG_ERR_INVALID;
    }
    ui_plugin_host *宿主 = 上下文->宿主;
    if (宿主->输入面板数量 == 宿主->输入面板容量) {
        size_t 容量 = 宿主->输入面板容量 ? 宿主->输入面板容量 * 2 : 2;
        ui_输入面板条目 *列表 = 重新分配内存(
            宿主->输入面板列表, 容量 * sizeof(ui_输入面板条目));
        if (!列表) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        宿主->输入面板列表 = 列表;
        宿主->输入面板容量 = 容量;
    }
    宿主->输入面板列表[宿主->输入面板数量++] = (ui_输入面板条目){
        .面板 = 面板,
        .上下文 = 上下文,
    };
    return AG_OK;
}

void 设置界面输入面板回调(ui_plugin_host *宿主,
                           void (*聚焦输入)(void *用户),
                           void (*发送输入)(void *用户),
                           void (*取消回合)(void *用户))
{
    if (!宿主) {
        return;
    }
    宿主->聚焦输入 = 聚焦输入;
    宿主->发送输入 = 发送输入;
    宿主->取消回合 = 取消回合;
}

int 聚焦界面输入(ui_context *上下文)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->聚焦输入) {
        return AG_ERR_UNSUPPORTED;
    }
    上下文->宿主->聚焦输入(上下文->宿主->用户);
    return AG_OK;
}

int 发送界面输入(ui_context *上下文)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->发送输入) {
        return AG_ERR_UNSUPPORTED;
    }
    上下文->宿主->发送输入(上下文->宿主->用户);
    return AG_OK;
}

int 取消界面回合(ui_context *上下文)
{
    if (!上下文 || !上下文->宿主 || !上下文->宿主->取消回合) {
        return AG_ERR_UNSUPPORTED;
    }
    上下文->宿主->取消回合(上下文->宿主->用户);
    return AG_OK;
}

const ui_composer_panel *取界面输入面板(const ui_plugin_host *宿主,
                                        ui_context **上下文)
{
    if (上下文) {
        *上下文 = NULL;
    }
    if (!宿主 || 宿主->输入面板数量 == 0) {
        return NULL;
    }
    ui_输入面板条目 *条目 =
        &宿主->输入面板列表[宿主->输入面板数量 - 1];
    if (上下文) {
        *上下文 = 条目->上下文;
    }
    return 条目->面板;
}

const ui_font_provider *取界面字体提供者(const ui_plugin_host *宿主,
                                          void **状态)
{
    if (状态) {
        *状态 = NULL;
    }
    if (!宿主 || 宿主->字体数量 == 0) {
        return NULL;
    }
    ui_字体条目 *条目 = &宿主->字体列表[宿主->字体数量 - 1];
    if (状态) {
        *状态 = 条目->状态;
    }
    return 条目->提供者;
}

void 设置界面绘制操作(ui_plugin_host *宿主,
                       const ui_draw_ops *绘制)
{
    if (宿主) {
        宿主->绘制 = 绘制;
    }
}

void 设置界面字体刷新回调(ui_plugin_host *宿主,
                          bool (*刷新字体)(void *用户), void *用户)
{
    if (!宿主) {
        return;
    }
    宿主->刷新字体 = 刷新字体;
    宿主->刷新字体用户 = 用户;
}

static void 通知字体变化(ui_plugin_host *宿主,
                         const ui_font_provider *字体前, void *状态前)
{
    void *状态后 = NULL;
    const ui_font_provider *字体后 = 取界面字体提供者(宿主, &状态后);
    if (字体前 == 字体后 && 状态前 == 状态后) {
        return;
    }
    if (宿主->刷新字体) {
        宿主->刷新字体(宿主->刷新字体用户);
    }
}

const ui_permission_panel *取界面权限面板(const ui_plugin_host *宿主,
                                          ui_context **上下文)
{
    if (上下文) {
        *上下文 = NULL;
    }
    if (!宿主 || 宿主->面板数量 == 0) {
        return NULL;
    }
    ui_面板条目 *条目 = &宿主->面板列表[宿主->面板数量 - 1];
    if (上下文) {
        *上下文 = 条目->上下文;
    }
    return 条目->面板;
}

const ui_draw_ops *取界面绘制操作(const ui_plugin_host *宿主)
{
    return 宿主 ? 宿主->绘制 : NULL;
}

const ui_chat_renderer *查找界面聊天渲染器(const ui_plugin_host *宿主,
                                            ui_chat_role 角色,
                                            ui_context **上下文)
{
    if (上下文) {
        *上下文 = NULL;
    }
    if (!宿主) {
        return NULL;
    }
    for (size_t 索引 = 宿主->聊天数量; 索引 > 0; 索引--) {
        ui_聊天条目 *条目 = &宿主->聊天列表[索引 - 1];
        const ui_chat_renderer *渲染器 = 条目->渲染器;
        if (!渲染器->匹配 || 渲染器->匹配(条目->上下文, 角色)) {
            if (上下文) {
                *上下文 = 条目->上下文;
            }
            return 渲染器;
        }
    }
    return NULL;
}
