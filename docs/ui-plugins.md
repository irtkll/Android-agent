# UI 插件

> 模块化是“把代码拆成边界清晰的模块”；插件化是“宿主通过稳定 ABI 在启动时装配能力，新增能力不改宿主”。两者可以同时存在，但不是同一件事。
>
> 当前 UI ABI：`UI_PLUGIN_ABI_VERSION = 12`。视觉语言为 Google Material 3 / Material You 深色体系：Roboto 主字体 + Noto Sans CJK 回退、圆角表面、填充/描边组件、圆形图标按钮、M3 开关和菜单。

## Android 原生前端（0.3.0+）

Android 安装包默认启动 `dev.androidagent.NativeAgentActivity`，不再经过 SDL：

- `NativeAgentActivity`、`NativeSettingsActivity`、`MessageAdapter`、`UsageRingView` 使用 Java + AndroidX `RecyclerView` + Material Components + Markwon。
- `platform/android/agent_jni.c` 提供 `libagentnative.so`，只负责 `fork/exec` 宿主子进程和 IPC；Agent 能力在 `libagent_host_exec.so` 进程内运行，事件通过 `AgentBridge.Listener.onEvent(JSON)` 回传给 Java 线程。
- 原生前端获得系统级 `RecyclerView` 惯性、Material ripple、IME、焦点、系统弹窗和原生 Markdown 渲染。
- 设置页通过 IPC 读写宿主配置并在空闲时热重建 Agent；密钥只存在应用私有配置，不进入日志。
- `nativeCommand` 把斜杠命令、请求级检查点和对话入口转发给宿主内的 command 插件；`nativeList` 返回检查点/分支元数据。回滚或切换分支后宿主重建 Agent 并重新加载 JSONL 会话。
- 检查点采用 VS Code Chat 的请求级交互：每条用户请求左侧有检查点按钮，打开后提供“恢复检查点”和“Fork Conversation”；恢复会回滚工作区并移除该请求之后的会话。顶栏下方是会话条（当前对话/分支/保存对话），而不是单独的检查点列表页面。
- 流式运行状态显示在聊天区底部（转圈 + `正在思考/输出/运行工具`），完成即移除；顶栏不再显示运行状态。
- 横屏/平板：Activity 不再锁定竖屏，`configChanges` 处理旋转；聊天和设置按 `screenWidthDp` 限制最大内容宽度（聊天 840dp、设置 720dp）并居中，横屏可用。
- C core 不依赖 Java；SDL 后端和 `ui_plugin_v1` slot 仍保留，供 Linux 桌面和回退使用。

**边界说明**：原生前端是 Android 专属 UI 适配层，不走 `ui_draw_ops`；SDL/UI slot 插件仍是可替换的自绘后端。新增 Android 原生页面时在 Java 侧实现，Agent 逻辑只能放在宿主插件里；App 通过 `AgentBridge` 的 IPC 调用，不要把 Agent/Provider/Tool/Session 逻辑放进 Java。

## Material 设计系统

视觉令牌集中在 `ui/backend_sdl/ui_draw.c`，通过 `ui_theme_color` 暴露给插件：

| 角色 | 用途 |
| --- | --- |
| `BACKGROUND` / `PANEL` / `PANEL_LIGHT` | surface / surfaceContainer / surfaceContainerHigh |
| `TEXT` / `MUTED` | onSurface / onSurfaceVariant |
| `ACCENT` / `USER` / `DARK_TEXT` | primary / primaryContainer / onPrimary |
| `ERROR` / `ERROR_BG` | error / errorContainer |
| `OUTLINE_VARIANT` / `SCRIM` | 描边、遮罩 |

组件由宿主和插件共同使用同一套绘制原语：

- `填充圆角矩形`、`绘制圆角边框`（填充色 alpha=0 时为纯描边）、`填充圆形`、`绘制圆弧`
- `绘制图标`：返回/设置/新对话/发送/停止/关闭/附件/下拉/勾选/复制/思考/工具/错误/更多/总结/删除
- `绘制阴影`：卡片、菜单、FAB 和授权弹窗的 elevation
- `绘制纹理`：图片附件缩略图
- `设置裁剪` / `清除裁剪`：工具输出滚动和输入框水平滚动
- `开始界面按压` / `结束界面按压` / `取消界面按压`：所有 slot 共用的按压状态层；按下时宿主绘制白色 state layer，松手后 220ms 淡出，菜单项关闭时直接取消避免残影。设置行、菜单行、聊天卡片、Filter Chip 和输入栏按钮都走这一套。

字体提供者现在返回四档字体：正文、辅助、标题、等宽（工具输出）。`ui.freetype_font` 优先加载 Roboto/系统拉丁字体，再对中文逐字回退到 Noto Sans CJK；桌面端使用 Roboto/Liberation/DejaVu + Noto/WQY 回退。

## 交互结构

- 顶栏：64dp 大标题 + 状态行，右上角为圆形图标按钮（新对话、设置）。
- 聊天：用户消息为 primaryContainer 气泡；助手消息使用头像 + 无边框正文；推理、工具、错误为 20dp 圆角卡片；工具输出使用等宽字体和内部滚动。
- 消息操作：助手/工具/错误卡片右上角提供复制按钮，写入系统剪贴板并显示 Snackbar。
- 空状态：消息较少时显示“查看工作区 / 写一个文件 / 运行命令”建议胶囊，点击填入输入框并聚焦。
- 滚动：离开底部 260dp 以上显示圆形“回到底部”按钮。
- 输入栏：28dp 大圆角输入表面、圆形 primary 发送/停止按钮、底部 M3 Assist Chip（模型/思考/模式）、右上角用量环。
- 设置：左对齐返回图标 + 大标题、分组标签、独立圆角卡片、M3 填充输入框、Filter Chip、TONAL/危险操作按钮、M3 开关。
- 菜单：28dp 圆角 surfaceContainer、阴影、48/52dp 行高、选中行使用 surfaceContainerHigh + primary check；打开时 220ms ease-out 向上展开，滑动超过 12dp 不选中。
- 授权：遮罩 + 28dp 圆角提示卡，工具图标、代码块、52dp 圆形按钮（拒绝 tonal / 允许 filled primary）。

## 动效与手感

动效状态在 `ui/backend_sdl/ui_app.c` 的 `更新动效` 中统一推进，不依赖固定帧延迟：

- 帧循环跟随 vsync；移除旧的 8ms `SDL_Delay`，120Hz 屏幕可跑到约 9.5ms 帧间隔。
- 聊天、设置和工具输出共用 `滚动物理`：拖动时记录瞬时速度，松手后按 AOSP `Scroller` 的 `DECELERATION_RATE`/`INFLEXION`/spline 表和 `ViewConfiguration` 的 0.015 滚阻继续滚动；`ppi = 160 × UI 缩放`，目标位置按边界裁剪。越界使用 0.35 阻尼，随后临界回弹。
- 手指按下期间禁用惯性/弹簧更新；设置页只有点中 `输入框区域` 才聚焦，点标签或卡片边缘不会弹键盘。
- 触摸按下启动径向涟漪；拖动/滚动超过阈值立即取消，避免全屏白圈。Android 端同时触发 `HapticFeedbackConstants.VIRTUAL_KEY`。
- 菜单展开 220ms ease-out；设置页进入 260ms、退出 220ms，24dp 水平滑入/滑出，不显示底层聊天内容。
- 列表行、Filter Chip、动作按钮在按下时显示 26/255 的白色 state layer，松手后 220ms 淡出；设置行和菜单行都会高亮当前按压项。
- M3 Switch 的轨道颜色和滑块位置按帧插值；滚动条在停止滚动 1.2s 后淡出。
- 所有动画使用时间戳而不是固定帧数，掉帧时不会改变动画时长。

## UI 后端插件

整个 SDL UI 运行时也是一个可替换插件：

```c
typedef struct ui_backend_v1 {
    uint32_t ABI版本;
    const char *标识;
    const char *名称;
    const char *版本;
    const char *描述;
    int (*运行)(void);
} ui_backend_v1;
```

内置后端 `ui.sdl_backend` 负责窗口/渲染器、事件循环、IME、安全区、文本换行、滚动、输入框编辑状态和 UI slot 宿主。启动层只保留 `main` + `ui_backend.c` 的插件加载；设置 `AGENT_UI_BACKEND=/path/lib.so` 可替换后端。

当前 UI 架构：

```text
ui/
  ├── ui.h                 启动入口声明
  ├── ui_backend.h         UI 后端 ABI
  ├── ui_backend.c         后端选择/加载器（启动层）
  ├── desktop_main.c       桌面入口
  ├── ui_plugin.h          UI slot 插件 ABI（不暴露 SDL）
  ├── ui_plugin.c          slot 宿主、设置分组注册、配置读写
  └── backend_sdl/         ui.sdl_backend 实现
      ├── ui_backend_sdl.c 后端描述符
      ├── ui_app.c         窗口、事件循环、IME、滚动、输入编辑、Agent 宿主
      ├── ui_draw.c        字体/圆角/开关/聊天布局与绘制
      ├── ui_font.c/h      FreeType 字形缓存
      ├── ui_text.c/h      UTF-8 文本布局
      ├── ui_input.c       输入框编辑
      ├── ui_scroll_state.c 聊天滚动位置持久化
      ├── ui_queue.c/h     工作线程 → UI 事件队列
      ├── ui_android_insets.c Android IME 高度/安全区
      └── ui_internal.h    后端内部状态（不对外暴露）

plugins/ui/               静态 UI slot 插件
  ├── provider_settings.c 模型档案设置（名称/格式/地址/模型/密钥/上下文窗口）
  ├── plugin_settings.c   能力插件禁用列表
  ├── workspace_settings.c 工作区信息分组
  ├── chat_renderer.c     聊天消息渲染器
  ├── composer_context.c  “添加上下文”动作，打开系统文件选择器
  ├── composer_prompt.c   输入栏动作
  ├── permission_notes.c  授权风险提示
  ├── permission_panel.c  完整授权面板
  ├── composer_panel.c    输入框/发送按钮/模型档案/用量环/附件预览
  ├── font_provider.c     FreeType 字体提供者
  └── catalog.c           内置 UI 插件目录
```

CMake 目标：

- `agent_ui_host`：`ui_plugin.c`，不依赖 SDL/FreeType
- `agent_ui_plugins`：`plugins/ui/*`，slot 插件
- `agent_ui_sdl_backend`：`ui/backend_sdl/*`，可替换的 SDL 后端
- `agentui`：只包含 `ui_backend.c` 的启动加载器，链接上述目标

启动链现在是 `main → 启动界面 → ui_backend_v1 → 运行`，启动层不再直接包含聊天、窗口或布局实现。

## 边界

- 普通 UI 插件只能用 `ui_plugin.h`，不能 include SDL/FreeType/JNI。
- `font.provider` 是平台字体后端，允许使用 FreeType；SDL 窗口/纹理仍由宿主管理。
- UI 宿主负责字体、绘制、输入法、安全区、屏幕布局、消息换行和事件分发。
- 设置项是声明式的：插件声明标题、说明、占位文本和读写回调；宿主统一绘制。
- 聊天渲染器通过 `ui_draw_ops` 绘制，字体/换行布局、消息滚动和裁剪区域由宿主提供；插件不接触 SDL。
- `ui_draw_ops` 的 `设置裁剪/清除裁剪` 让插件在工具输出卡片内部绘制滚动内容；`ui_chat_message_view.滚动` 给出当前输出卡片的滚动偏移。
- 输入栏动作是宿主绘制的按钮，点击回调由插件提供。
- 授权提示是宿主绘制的一行风险说明，由插件按工具名生成。
- 插件通过 `取界面配置`/`应用界面配置` 读取和热更新配置，宿主负责保存与内核热更新。
- 插件不能直接操作 SDL 窗口或 Android 输入法。

## 通用插件宿主

UI slot 插件和 Agent 插件共用 `ag_host` 的加载/注册/清理/卸载生命周期，但使用不同的能力域：

- `创建界面插件宿主(ag_host *内核, ...)` 绑定通用宿主。
- `加载界面插件` 把 `ui_plugin_v1` 适配成 `ag_plugin_v2`；适配器创建 `ui_context`，插件通过 `添加上下文设置分组/聊天渲染器/输入动作/授权提示/授权面板/字体提供者/输入面板` 注册到 `ui.settings`、`ui.chat`、`ui.composer.action`、`ui.permission.note`、`ui.permission.panel`、`ui.font`、`ui.composer.panel` 等域。
- `ui_plugin_host` 保留 slot 缓存供绘制层快速读取；`卸载界面插件` / `重载界面插件` 会调用通用 `卸载插件` / `重载插件`，然后从宿主能力重建缓存。
- 销毁顺序：先 `销毁插件运行时`（释放 UI 插件上下文、UI 上下文和字体状态），再 `销毁界面插件宿主`（释放缓存、适配器和动态句柄）。UI 插件不能在自己的 `应用` 之外持有已卸载的 `ui_context`。

## 插件描述符

```c
typedef struct ui_plugin_v1 {
    uint32_t ABI版本;
    const char *标识;
    const char *名称;
    const char *版本;
    const char *描述;
    int (*应用)(ui_context *上下文, ag_error *错误);
} ui_plugin_v1;
```

## 设置分组

```c
typedef struct ui_setting_item {
    const char *标题;
    const char *说明;
    const char *占位;
    ui_setting_kind 类型;      /* TEXT / PASSWORD / TOGGLE / LABEL */
    const char *(*读取文本)(ui_context *上下文);
    int (*写入文本)(ui_context *上下文, const char *文本, ag_error *错误);
    bool (*读取开关)(ui_context *上下文);
    int (*写入开关)(ui_context *上下文, bool 值, ag_error *错误);
} ui_setting_item;

typedef struct ui_settings_section {
    const char *标题;
    const ui_setting_item *项目;
    size_t 项目数量;
} ui_settings_section;

int 添加上下文设置分组(ui_context *上下文,
                        const ui_settings_section *分组, ag_error *错误);
```

示例：

```c
static const ui_setting_item 项目[] = {
    {
        .标题 = "显示工具耗时",
        .说明 = "仅影响界面展示，不改变 Agent 能力",
        .类型 = UI_SETTING_TOGGLE,
        .读取开关 = 读取显示耗时,
        .写入开关 = 写入显示耗时,
    },
};

static const ui_settings_section 分组 = {
    .标题 = "显示",
    .项目 = 项目,
    .项目数量 = 1,
};

static int 应用插件(ui_context *上下文, ag_error *错误)
{
    return 添加上下文设置分组(上下文, &分组, 错误);
}
```

写入回调应复制配置、修改字段、调用 `应用界面配置`；宿主会同步到内核并持久化。设置修改立即生效，不需要保存或重启。

## 聊天渲染器

```c
typedef struct ui_chat_renderer {
    const char *标识;
    bool (*匹配)(ui_context *上下文, ui_chat_role 角色);
    void (*绘制)(ui_context *上下文,
                 const ui_chat_message_view *消息,
                 const ui_draw_ops *绘制);
} ui_chat_renderer;

int 添加上下文聊天渲染器(ui_context *上下文,
                          const ui_chat_renderer *渲染器, ag_error *错误);
```

宿主先把消息排版成行起点/行长度，插件通过 `ui_draw_ops` 的测量、文本、矩形、圆角、圆形、图标、阴影和主题颜色接口绘制。`ui.chat_renderer` 匹配所有角色，因此聊天气泡、推理卡、工具命令卡、工具输出卡（`UI_CHAT_TOOL_OUTPUT`）、错误卡和提示行都由插件渲染；宿主保留 fallback。

## 字体提供者

```c
typedef struct ui_font_provider {
    const char *标识;
    bool (*初始化)(void *状态, int 正文像素, int 小号像素,
                    int 标题像素, int 等宽像素, ag_error *错误);
    bool (*度量)(void *状态, ui_font_kind 字体,
                 float *行高, float *基线);
    bool (*取字形)(void *状态, ui_font_kind 字体, uint32_t 码点,
                  ui_font_glyph *字形);
    void (*销毁)(void *状态);
} ui_font_provider;
```

`ui.freetype_font` 负责选择系统拉丁字体与 CJK 回退字体、设置四档字号、FreeType 字形栅格化；宿主只负责字形图集缓存、纹理上传和绘制。这样字体后端可替换，宿主不写死字体路径/字号。运行期替换字体提供者时，`ui_plugin_host` 检测 provider/state 变化并调用 `设置界面字体刷新回调` 注册的回调；SDL 后端会销毁旧字体并重新 `初始化字体`，首次加载在字体就绪前不会重复初始化。

## 输入栏动作

```c
typedef struct ui_composer_action {
    const char *标题;
    bool (*可见)(ui_context *上下文);
    void (*触发)(ui_context *上下文);
} ui_composer_action;

int 添加上下文输入动作(ui_context *上下文,
                          const ui_composer_action *动作, ag_error *错误);
int 设置界面输入文本(ui_context *上下文, const char *文本);
```

`ui.composer_prompt` 注册“总结”按钮，点击后通过 `设置界面输入文本` 填入提示。宿主负责布局、绘制和点击命中。

## 授权提示

```c
typedef struct ui_permission_note {
    const char *标识;
    const char *(*文本)(ui_context *上下文, const char *工具名,
                        const char *参数);
} ui_permission_note;

int 添加上下文授权提示(ui_context *上下文,
                        const ui_permission_note *提示, ag_error *错误);
```

`ui.permission_notes` 对 `fs_write` 和 `shell_run` 返回风险提示，宿主把提示画在授权弹窗按钮上方。

## 当前 slot 状态

| Slot | 状态 |
| --- | --- |
| `settings.section` | 已实现；模型档案/插件/环境设置由 UI 插件提供 |
| `chat.message` | 已实现；`ui.chat_renderer` 渲染全部消息 |
| `composer.action` | 已实现；宿主绘制按钮，插件提供动作 |
| `permission.note` | 已实现；授权弹窗中的风险提示由插件提供 |
| `permission.panel` | 已实现；完整授权面板和允许/拒绝按钮由插件绘制/处理 |
| `composer.panel` | 已实现；输入框、发送/停止、模型档案弹层和上下文用量弹层由插件绘制/处理 |
| `font.provider` | 已实现；字体路径、字号、度量、字形栅格化由插件提供 |

`ui.composer_panel` 使用 `ui_composer_view` 中的 `用量`、`每秒令牌`、`上下文窗口` 和 `用量按钮` 绘制右下角小环与百分比；点击小环才展开七类上下文占比、缓存命中率和 tok/s。宿主在 Provider 未回传 usage、或新会话尚未产生回合时，会用 agent 消息做本地估算兜底；占比小于 0.1% 显示 `<0.1%`。模型、思考强度、工作模式按钮都打开选项弹层，弹层在指针抬起且位移小于 12px 时才应用选项，滑动不会误选；弹层有 220ms ease-out 展开动画。模型弹层只负责选择档案，新增/删除在设置页。`附件` / `附件数量` / `附件区` 提供已选文件，图片通过 `绘制纹理` 显示缩略图，文本文件显示类型卡片；附件通过 Agent 附件通道发送，不修改输入框文本，`移除界面上下文附件` 只删除附件记录。`ui.composer_context` 只负责触发 `打开界面上下文选择器`，宿主在 main thread 调用 SDL 文件选择器并导入工作区附件。`ui.plugin_settings` 提供一个文本字段，格式为逗号分隔的插件标识，`ui:` 前缀表示 UI 插件；写入配置后重启生效。设置页支持从任意行起手拖拽滚动，内容裁剪在标题下方；`UI_SETTING_ACTION` 用于新建/删除模型档案。

所有 UI 业务和平台行为都在插件内：SDL 后端插件负责窗口/渲染器、事件循环、IME、文本换行、滚动和输入框编辑状态；UI slot 插件负责设置、聊天、输入栏、授权和字体。进程内只剩最小启动层（`main` + 后端加载器 + 动态库加载）。

## 静态与动态

内置 UI 插件随 `agentui` 编译，属于“静态链接但仍然是插件”。`ui.catalog` 在加载时检查 `ag_config.disabled_ui_plugins`，命中的插件（包括字体提供者）不会被加载；设置页“插件”字段写入同一列表，重启生效。桌面/Linux 还支持动态 UI 插件：

```c
const ui_plugin_v1 *ui_plugin_descriptor(void);
```

设置 `AGENT_UI_PLUGIN=/path/to/libexample_ui.so` 后，宿主会 `dlopen`、解析描述符并注册。动态 UI 插件依赖宿主导出符号，需要 `-rdynamic`；Android 动态 UI 插件仍需要签名/来源校验，暂未开放。
