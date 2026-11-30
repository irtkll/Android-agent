# AndroidAgent

一个用 **C23** 实现的 Android 编码/自动化 Agent。设计哲学借鉴 DSH：**微内核 + 一切能力皆插件**。通用插件宿主是同级独立项目 `../通用插件宿主`，通过 `AGENT_HOST_ROOT` 引入；本项目只保留 Agent 域、能力插件、UI、Android 前端和 App。

宿主只负责进程插件 ID 注册表、生命周期、依赖/提供/平替、opaque 宿主配置、检查、使用记录和最小调度；具体能力由插件提供。Agent 工具/Provider/Session/Loop/Command/Prompt 由 `agent.domain` 插件持有的域注册表管理，Agent 配置在 `config.c`，跨插件能力走 `agent.core` 依赖边和 Agent 适配层接口表（`添加上下文接口` / `调用插件接口`），UI slot 由 UI host 直接持有：

| 能力 | 实现 |
| --- | --- |
| Agent 配置 | `agent.config` 插件：把进程配置服务暴露为 `agent.config` 接口 |
| 工具 | `tools.fs` / `shell` / `time` / `ask_user` / `device` + `jobs` 插件 |
| Provider | `provider.openai`（OpenAI 兼容/DeepSeek）+ `provider.anthropic`（Anthropic Messages） |
| Agent 循环 | `agent.react` 插件 |
| Prompt | `prompt.default` 插件 |
| Session / 多会话 | `session.jsonl`（工厂 + 管理器）+ `session.runtime`（每会话并发 Agent） |
| 工作区 | `workspace` 插件：注册通用 `workspace` 服务 |
| 命令 / 检查点 | `command.core`、`checkpoints` 插件 |
| 可观测性 | `observe`：按工作区 trace/inotify；Linux fanotify+PID，回退 inotify |
| MCP | `mcp`：按工作区+会话独立服务器/工具表，`runtime-tools` 接口 |
| UI | Android：Java + AndroidX/Material 原生前端（JNI IPC → 宿主子进程）；Linux/回退：`ui_backend_v1` + `ui_plugin_v1` slot |

当前版本包含：

- 微内核 + 官方 `plugin_host_sdk` 插件 ABI：宿主只保存进程插件 ID、依赖/提供/平替和生命周期，插件 `.so` 导出 `插件客户端_运行` + `ag_plugin_metadata`；Agent 侧的 `ag_plugin_v2` 描述应用顺序/接口归属，Agent 域维护自己的注册表，跨插件能力走 `agent.core` 依赖边，Android 的 17 个 UI 目录条目由宿主侧 `frontend.android` 管理，Java 只负责渲染
- 通用插件宿主 + Agent/UI 域：进程插件按 ID 注册/启用/停用/卸载，依赖必须是已启用插件（不会自动打开停用依赖），平替冲突可枚举；工具/Provider/Session 在 `agent_domain.c`，跨插件接口经 `agent.core` 依赖边和适配层接口表，UI slot 由 UI host 持有
- OpenAI-compatible 流式 Provider（HTTPS + SSE + tool calls + reasoning）
- 流式工具调用、权限、取消、事件
- 模型主动提问：`ask_user` 工具通过 `user-input` 接口弹出问题输入框，支持单选/多选 `options` 和自由输入补充，回答作为工具结果回给模型
- 工具授权对话框支持输入反馈：可以拒绝本次工具并把说明/问题交给模型继续沟通
- 受管后台任务：`shell_run` 的 `background=true` 立即返回 `job_id`，任务日志和状态写入工作区 `.agent/jobs/`；`job_status` / `job_output` / `job_kill` 查询、读取和终止任务，不阻塞当前对话；Android 工具栏“后台任务”面板显示状态、耗时、退出码和日志并支持终止；“仅修改工作区”和“计划”模式会隐藏这些终端相关工具
- 文件/搜索/时间/Shell 工具插件；`fs_edit`/`fs_multi_edit` 支持精确定点编辑，`fs_read` 支持行范围
- 提示段、Session 存储、Provider、Agent 循环扩展点
- 通用 hook（`tools/pre-execute`、`tools/post-execute`、`tools/result`）
- 桌面能力插件各自构建为独立 `.so`，由产品 manifest 和 `plugin_host` 运行时加载；宿主不链接任何能力实现；Android 由 App `fork/exec` 独立宿主进程，能力插件只在宿主子进程里加载，App 通过 IPC 通信
- 多实例会话并行：`session.runtime` 为每个“工作区 + 会话”维护独立 Agent/Worker；后台会话继续运行，前台只显示一个会话；同一会话拒绝重入，不同会话和不同工作区可以同时跑
- JSONL 会话记忆、斜杠命令、工作区 Skill、MCP stdio/HTTP/SSE 客户端
- 检查点/回滚/分支：工作区与 JSONL 会话一起快照、恢复和切换
- 输入框支持点击定位光标后在中间插入文本；输入栏有“复制”按钮，`Ctrl+C` 也可复制当前输入
- 工作模式：自主 / 仅修改工作区 / 完全访问 / 计划 / 确认；模型、思考强度和模式按钮都弹出选项列表选择，不再点一下循环；弹层带展开动画，滑动超过阈值不会误选
- 多模型档案：每个档案独立保存 Provider、API 地址、模型、Key、上下文窗口和最大输出；每个会话独立选择和持久化模型档案（`.model.json`），并发会话可以各用不同模型/窗口；档案的新增/删除和字段编辑在设置页“模型”分组
- 设置页支持从任意行起手拖拽滚动，不会误触输入框弹键盘
- Android 使用原生 View/Canvas 渲染界面；SDL3 只用于 Linux 桌面
- 上下文用量：常驻只显示一个很小的环形占比和百分比，点击后才展开输入/输出 token、首 Token 平均、缓存命中率、tok/s 与七类占比；面板打开期间随 `usage` 事件实时刷新，最后用量随 `ui_state.json` 持久化
- 上下文压缩与模型回忆：按当前会话模型档案的 `context_window` 计算（97% 触发，压到约 5%），旧消息归档到会话旁；每个会话的缓存命中面板和压缩读取同一份会话配置；窗口为 `0` 时不做自动压缩；`context.recall` 插件提供 `memory_recall` 能力，由模型自己判断何时调用；不按消息条数删除历史
- 工作过程折叠：实时回合结束后折叠为“工作过程 · N 步”；重启或切换会话从 JSONL 恢复历史时同样折叠。展开后是单分组紧凑时间线，思考/工具/中间回复各一行，工具参数和结果在行内展开
- 运行轨迹：按回合展示用户附件、模型响应和工具调用；用户附件显示图片缩略图或文件行并可点击预览；模型卡显示首 Token、总时长、吞吐、token 与缓存命中，工具卡显示参数、耗时、成功/失败并可展开结果；每条用户回合、模型响应和工具支持完整的“原始数据 / 预览”切换（用户回合含 attachments，模型含正文、推理、`tool_calls` 和完整 usage，工具含参数、结果和执行元信息），shell 输出会高亮 `status/exit_code/stdout/stderr`，文件工具附带的 unified diff 使用与“本轮修改”相同的行号/红绿高亮；轨迹可从会话 JSONL 重建
- 添加上下文：输入栏“添加上下文”按钮打开系统文件选择器；图片显示缩略图，文本/代码文件显示类型卡片，可以单独移除；发送后聊天和运行轨迹里保留可点击的附件预览行（图片缩略图、文本/代码/JSON 内容预览）；附件通过独立的 Agent 附件通道发送，不会把文件路径塞进输入框
- 多模态上下文：PNG/JPEG/GIF/WebP 图片通过 Anthropic image block 或 OpenAI image_url 发送，文本/代码/JSON 附件作为文本块发送；附件使用绝对路径，切换或打开外部项目后仍能被 Provider 读取；路径随 JSONL 会话持久化
- 设备感知：`device.sense` 通过无障碍、通知监听和 `tools.device` 的 ADB/root 后端（`dumpsys input` 精确坐标/按键）采集触摸、键鼠、输入文本、前台窗口、通知和屏幕变化；`device_activity` 工具可按序号分页读取或等待下一次变化（默认 30 条、最多 100 条），动态提示段在每次模型请求前刷新，只保留最近几次请求内的事件，之后遗忘并由模型按需回忆；顶部菜单“感知”可实时查看最近事件和状态。`device.access` 单独汇总无障碍/通知/root/ADB/后台状态并打开对应授权页
- 插件管理：设置页“插件”分组列出 14 个宿主插件（`agent.core` 聚合插件 + 各能力/协议插件），显示名称、标识、版本、描述、状态、`提供` / `平替` 与开关，并在顶部显示冲突对；开关通过内核插件管理扩展点立即生效，状态写回宿主 `--config` 文件；CLI 可通过 `plugin_host ctl` 管理运行中的宿主
- Android UI：`NativeAgentActivity` 只保留 top/content/bottom/overlay 槽和 JNI 启动壳；`frontend.android` 是唯一的 Android UI 宿主插件，内部包含 shell/chat/composer/usage/sessions/trace/jobs/sense/attachment_preview/permission/ask_user/settings 等 17 个 UI 组件，`AndroidUiHost` 只按组件目录实例化 Java 渲染器
- 运行期插件卸载/重载：Agent 和 UI slot 共用通用宿主；检查目标插件的活动使用、配置引用和剩余插件依赖；`停用插件` 保留注册、`卸载插件` 移除注册并关闭动态句柄、`重载插件` 用新配置重新应用；Agent 替换后重建代理，UI 替换后重建 slot 缓存，失败自动恢复旧配置
- 进程插件完整性：注册入口统一做 SHA-256 + `.verified/` 私有副本防 TOCTOU；已在 `.verified/` 且文件名等于内容摘要的普通文件直接复用；不做代码签名校验，不使用 `.so.sig`
- 工作区热切换：`更新工作区` 修改 workspace 接口路径；fs/shell/session/checkpoint/MCP 走运行时上下文，observe 按工作区独立 watcher，不再依赖整插件重载
- UI 字体热替换：字体提供者变更后宿主重新初始化字体，避免旧字形缓存失效
- 会话历史完整加载，不分页/截断；滚动位置按像素恢复
- 系统级文件 diff：观察器按工作区独立；Linux 优先 fanotify+PID 进程树归因，无权限/Android 回退 inotify 工作区级；监听不足时 5 秒全量对账兜底
- MCP 隔离：每个“工作区+会话”独立读取 `.agent/mcp.json`、启动服务器和工具表；Agent 只看到当前运行时的 MCP 工具
- 可观测性：`.agent/observability/events.jsonl` 记录文件读写（带 workspace/session）、工作区事件、子进程生命周期与 stdout/stderr
- `@relative/path` 把工作区文件作为上下文注入当前请求
- 模型体验：Shell 结果区分 `status/exit_code/stdout/stderr`，各流独立限额；Prompt 明确窄查询和截断后收窄范围
- 文件修改显示结构化 diff：路径和增删行统计、整行红/绿背景、左侧色条；相似行只加深实际变化片段，不显示原始 `---/+++` 头部
- 聊天滚动位置按像素持久化，重启后精确恢复
- Agent 级 hooks（pre-step/request/request-error/turn-end）
- 工具卡片用中文显示工具名和结果，长命令折叠、输出像终端一样在卡片内滚动，启动时恢复持久化聊天历史
- Android 原生 Java UI（宿主子进程 + IPC）和 Linux 桌面 UI
- 本地 mock Provider、CTest、真实 HTTPS 测试、性能基准

## 界面

Android 前端为 **Java + AndroidX/Material Components**：`RecyclerView` 聊天列表、`MaterialToolbar`、Material 文本输入框/按钮/对话框、响应式 38–44dp 上下文环、Markwon Markdown 渲染。App 进程只保留 Java UI 和 JNI IPC 客户端；`fork/exec` 出的 `libagent_host_exec.so` 运行通用插件宿主，加载 14 个宿主插件（含 `agent.core` 聚合插件和 `frontend.android`）。UI 组件目录由 `frontend.android` 提供，`AndroidUiHost` 只按组件目录实例化 Java 渲染器；UI 组件不单独启停。滚动、按压反馈、焦点和弹窗全部由 Android 原生 View 实现；Android 构建不包含 SDL/`SDLActivity`。

| 原生聊天 | 原生设置 | 原生模型菜单 |
| --- | --- | --- |
| ![native chat](docs/screenshots/native-chat.png) | ![native settings](docs/screenshots/native-settings.png) | ![native model menu](docs/screenshots/native-model-menu.png) |

- 聊天消息由原生 `RecyclerView` 渲染；用户消息是 primaryContainer 气泡，助手 Markdown 由 Markwon 排版，工具/推理/错误是 MaterialCardView。
- 工具卡片原生可点击并带 ripple，点击复制内容；长按文本可系统选择/复制。
- 输入栏是原生圆角 `EditText` + Material 发送/停止按钮；模型/思考/模式打开原生单选对话框。
- 设置页是原生 Material 表单：档案切换、新建、删除、接口格式 segmented button、API Key 密码框、1000000 上下文窗口。
- 环形用量由原生 Canvas 绘制，按屏宽 38/40/44dp，点击弹出用量详情；不再占用整行空间，也不会压住模式 chip。
- 设置页字段修改后自动保存并热重载 Agent，切换档案/离开页面时立即 flush，没有“保存并应用”按钮。
- `ctest` 的 C core 测试和 SDL 后端仍照常运行；Android 前端与 Agent 能力通过宿主子进程 IPC 隔离。

原生前端当前覆盖聊天、设置、授权、用量与首 Token 平均、运行轨迹、请求级检查点（恢复/分叉）、按工作目录分组的多会话管理（新建/打开/重命名/删除）和斜杠命令；附件选择、消息操作菜单仍在迁移中。

## 架构

```text
┌───────────────────────────────────────────────┐
│ UI：Android 原生 Java（IPC）/ Linux SDL3          │
│ 聊天、输入、设置、授权、IME/安全区              │
└───────────────┬───────────────────────────────┘
                │ IPC / 公共 Agent API / 事件
┌───────────────▼───────────────────────────────┐
│ 微内核                                         │
│ plugin host · plugin ID registry              │
│ depends/provides/conflicts · hooks · config   │
└───────┬───────────────────────────────┬────────┘
        │                               │
┌───────▼────────────┐          ┌───────▼───────────────┐
│ 能力插件            │          │ 能力插件               │
│ provider.openai    │          │ tools.fs/shell/time    │
│ provider.anthropic │          │ prompt.default         │
│ agent.react        │          │ command.core           │
│ session.jsonl      │          │ checkpoints / observe  │
└────────────────────┘          └───────────────────────┘
```

插件通过 `ag_context` 在自己的域里注册资源；注册物归当前插件上下文所有，插件卸载时自动回收。Provider、Agent 循环、Prompt、Session 也都是插件，不是内核硬编码分支。

详细设计：

- [核心设计理念](docs/design.md)
- [DSH 理念对照与剩余迁移](docs/dsh-alignment.md)
- [运行架构](docs/architecture.md)
- [插件开发](docs/plugins.md)
- [UI 插件与 slot](docs/ui-plugins.md)
- [工具调用展示](docs/tool-presentation.md)
- [本次变更清单](CHANGELOG.md)
- [性能](docs/performance.md)

## 目录

```text
../通用插件宿主/     独立通用插件宿主：src/ 宿主代码，src/support/ 通用 support
core/                Agent 域：消息/配置/句柄/Session 契约
support/             Agent 专用基础库：HTTP/SSE/路径沙箱
plugins/builtin/     能力插件源码（每个模块独立 .so）；plugins/agent.plugins.json 是产品 manifest
plugins/example/     Linux 动态插件示例（echo）
ui/                  UI 启动加载器 + slot 宿主；backend_sdl/ 是 SDL 后端插件
platform/android/    JNI IPC 客户端 + frontend.android 宿主协议插件
tools/agentcli/      Linux CLI（尚未重新接入构建）
tools/mockserver/    本地 OpenAI SSE mock 服务端
tests/               CTest（含 kernel 生命周期/注入/hook 测试）
bench/               核心性能基准
third_party/         SDL3 / FreeType / mbedTLS / yyjson（vendored）
.toolchains/         JDK/Gradle/NDK/CMake/SDK/模拟器等本地工具链
scripts/             环境、构建、测试、模拟器脚本
docs/                设计、架构、插件、性能文档与截图
```

## 工具链（项目内）

```sh
source scripts/env.sh
```

`env.sh` 会设置：

- `.toolchains/jdk-21`
- `.toolchains/gradle-9.8.2`
- `.toolchains/android-ndk-r30`
- `.toolchains/cmake`
- `.toolchains/ninja`
- `.toolchains/sdk`（platforms 35、build-tools 35、platform-tools、emulator、system image）
- `.toolchains/avd/AndroidAgent`
- `.toolchains/debug.keystore`

Gradle wrapper 的 distribution 也指向项目内 `.toolchains/gradle-9.8.2-bin.zip`；`GRADLE_USER_HOME` 默认在项目 `.gradle-home`。除宿主 C 编译器外，构建工具和 SDK 都在项目目录内。

## 构建

```sh
source scripts/env.sh
./scripts/test.sh
./scripts/build-desktop.sh
./scripts/build-android.sh debug
./scripts/build-android.sh release
```

通用插件宿主默认位于同级目录 `../通用插件宿主`；如果放在别处，构建时传
`-DAGENT_HOST_ROOT=<路径>`，或给脚本设置同名环境变量。

APK：

- Debug：`app/build/outputs/apk/debug/app-debug.apk`
- Release：`app/build/outputs/apk/release/app-release.apk`（项目内 debug keystore 签名，正式发布请替换）

真机（默认调试设备）：

- 用户的 `PGZ110`（Android 15），通过 Tailscale `100.88.189.89:5555` 连接，优先于模拟器。
- 连接、root 开启 adbd、安装和排障命令见 [docs/testing-device.md](docs/testing-device.md)。
- 所有 adb 命令显式使用 `-s 100.88.189.89:5555`，避免误操作同时存在的 `emulator-5554`。

模拟器：

```sh
./scripts/run-emulator.sh
./scripts/run-mock.sh
./scripts/install-apk.sh debug
```

Mock 服务端监听宿主 18080；脚本会 `adb reverse tcp:18080 tcp:18080`，Android 内 Base URL 使用 `http://127.0.0.1:18080`。

## 配置

Android 配置文件：`/data/data/dev.androidagent/files/config.json`，工作区：`/data/data/dev.androidagent/files/workspace`。

关键字段：

```json
{
  "base_url": "https://api.deepseek.com/v1",
  "model": "deepseek-chat",
  "api_key": "...",
  "provider": "openai",
  "agent_loop": "react",
  "session": "jsonl",
  "work_mode": "auto",
  "reasoning_effort": "auto"
}
```

- `provider` 是接口格式/Provider 插件名：`openai`（OpenAI 兼容、DeepSeek 等）或 `anthropic`（Anthropic Messages）。
- `work_mode`：`auto` 自主（默认全部放行，只对删除文件确认）、`workspace` 仅修改工作区（允许 `fs_*` 读写工作区内文件，隐藏 Shell 和 MCP）、`full` 完全访问、`plan` 计划（只读）、`confirm` 每次工具调用都确认。
- `reasoning_effort`：按模型能力取值，且每个模型档案独立保存。DeepSeek 使用 `none/low/high/max`：OpenAI 兼容 Provider 发送 `reasoning_effort`，Anthropic Messages Provider 发送 `thinking`（off 为 disabled，其余 enabled）和 `output_config.effort`。Claude 使用 `off/low/medium/high`（默认 `off`），`off` 发送 thinking disabled，低/中/高映射 thinking budget（1024/4096/8192）；GPT 推理模型使用 `minimal/low/medium/high`（默认 `medium`）。只有无法判断能力的通用 OpenAI 兼容模型保留 `auto` 表示不发送参数。思考强度在输入栏的模型/思考控制中选择，不放在设置页。
- 设置页的“接口格式”选择会写入该字段；切换后自动重建 Agent 句柄，JSONL 会话保留。
- `agent_loop` 选择已加载的 Agent 循环插件。
- `session` 选择已加载的 Session 插件。
- `profiles` / `current_profile`：全局模型档案列表；`current_profile` 是新会话的默认档案。每个会话在 `.model.json` 中保存自己的档案名和可选思考强度覆盖，顶层 `provider/base_url/model/api_key/context_window` 对应当前全局默认档案。
- `context_window`：模型档案里用户配置的上下文窗口 token 数；每个会话按自己选择的档案使用，缓存命中面板和压缩共用；`0` 表示未设置且不自动压缩；设置页也接受 `128k`、`1M` 写法。
- 插件状态由宿主 `--config` 文件维护：`plugins[]` 是应加载集合，`disabled_plugins[]` 是已注册但未启用的插件；管理命令原子写回。`ui.android.*` 不是插件，不进入该文件。
- `workspace` 不再属于 `config.json`，内核也没有工作区字段；`workspace` 插件把启动时的工作区注册成通用服务，其他插件通过 `workspace` 服务获取。

明文 HTTP 仅允许 localhost/127.0.0.1/::1/10.0.2.2；其余必须 HTTPS 并校验系统 CA。

## 已验证

- `ctest`：32/32 通过；包含宿主-only 边界、动态插件 ABI 符号导出检查、动态插件真实加载、动态插件校验/已验证副本复用、检查点/分支、可观测性、diff 与行内高亮、Anthropic SSE mock、token 估算、插件禁用、运行期卸载/重载、UI 插件、会话管理器、并发会话、进程归属和 MCP 会话隔离测试。
- Android debug 实测：启动恢复历史；`/checkpoint`、`/changes`、`/rollback` 同时恢复文件与会话；`/branch`、`/switch` 恢复分支文件与会话。
- Android release：覆盖安装后启动，JSONL 历史正常恢复。
- Android 0.3.1 原生前端实测：窄屏 360dp 下模型/思考/模式 chip 不换行遮挡，用量环不压按钮；设置字段修改后自动保存；长回复流式输出可被停止，停止后 2 秒内恢复“发送”状态，不再残留“正在生成…”顶栏状态。
- Android 0.3.2 实测：请求左侧检查点按钮打开“恢复检查点 / Fork Conversation”；恢复 `test123` 后该请求及后续内容被移除；Fork 从检查点生成 `fork1` 并出现在顶部会话条；`/checkpoints` 斜杠命令输出命令卡片。
- Android 0.3.4 实测：空 API Key 时发送立即显示错误而不会进入“正在思考”；设置页自动保存不会用空 Key 覆盖已有 Key；运行中工具栏和会话列表可操作；检查点操作使用消息锚定 PopupMenu，不再有贴在导航栏上方的恢复按钮。
- Android 0.3.5 实测：新建对话自动归档 `session.jsonl` 到 `.agent/sessions/`，顶部会话条直接出现历史对话，打开后 13 行会话记录恢复；不再有“保存当前对话”按钮。TLS live 测试 `example.com` 返回 200；TLS 握手改用 `mbedtls_net_recv_timeout` 并优先 IPv4，针对手机上的 `-0x004c NET_RECV_FAILED` 修复。
- Android 0.3.6 实测：工作区文件创建/修改通过 `filesystem/changed` 事件显示为 `path +N -M` 差异卡片，新增/删除行带绿/红背景；差异、工具命令和工具输出卡片可折叠；流式状态行显示 `25.5 tok/s`；向上滑动后自动跟随停止。
- 真实模型实测：OpenModel `https://api.openmodel.ai` + Anthropic Messages + `deepseek-v4.1-flash`，完成流式回复、`fs_write`、`fs_read`、`shell_run cat` 和最终总结；随后验证 `time_now`、环形上下文用量和 tok/s。
- 多模态实测：通过“添加上下文”选择 PNG，输入框保持干净、上方显示橙色缩略图；模型正确描述图片内容（橙色背景、深蓝边框、白色 `BRIGHT PREVIEW` 文字），附件 path/mime 写入 JSONL `attachments` 字段；展开用量面板显示 `缓存命中 0.0% · 读 0 · 写 0`。
- 多模型档案实测：新建第二份档案、切换当前档案、保存到 `profiles/current_profile`，重启后仍保持选择。
- 插件卸载实测：在设置页注入 `tools.time` 后重启，`/tools` 不再出现 `time_now`；清空禁用列表并重启后恢复。
- Android 字体插件：`ui.freetype_font` 负责系统 CJK 字体、字号和字形栅格化；完整授权面板由 `ui.permission_panel` 绘制和处理。
- 真实 HTTPS `https://example.com`。
- Linux CLI：加载动态 `echo` 插件，经 mock Provider 完成工具调用与第二轮总结。
- CLI 验证 MCP 插件从 `.agent/mcp.json` 加载服务器并通过运行时工具服务暴露代理工具。
- Android Emulator API 35 x86_64：debug 与 release APK 均完成启动 → 输入 → 流式 reasoning/文本 → `fs_write` → 授权弹窗 → 允许 → 文件落盘 → 第二轮总结。
- 设置实时生效：修改 API 地址/模型/密钥后立即写入配置并应用到运行中的内核，无需保存按钮或重启。
- arm64-v8a APK 包含 NEON 扫描汇编；x86_64 使用 SSE2。

性能基准（x86_64 Release）：

```text
scan: asm≈6.3 GB/s, libc≈5.8–6.4 GB/s
sse:  ≈3.0 GB/s
```

## 设计原则

- **微内核，一切能力皆插件**：内核不实现具体工具、Provider、循环、Prompt、Session 业务；UI 设置分组也通过 `ui_plugin_v1` 注册。
- **注册即 effect**：插件通过上下文注册能力；卸载时回收。
- **组合根集中**：内核、插件组合、Agent 创建在 UI/CLI 组合根完成。
- **稳定窄 ABI**：宿主侧是官方 `ag_plugin_metadata` + `插件客户端_运行`（`libplugin_host_sdk.a`）；Agent 侧 `ag_plugin_v2` + 中文上下文 API 只在插件进程内。插件只导出 ASCII 入口和元数据，宿主生命周期和内部符号不进入动态符号表，`scripts/检查插件ABI.sh` 检查导出边界。
- **命名**：项目自有函数、字段、参数、局部变量全部中文；类型名/第三方 API/外部协议标识保留 ASCII。
- **安全默认**：工作区 realpath 边界、原子写、变更工具授权、TLS 校验、同 UID Shell。
- **流式优先**：SSE 边读边解析、事件合并、UI 布局缓存、O3+LTO、热点汇编。

## 尚未完成

- Android 前端由 `frontend.android` 聚合宿主插件覆盖聊天、输入、用量、工具栏、会话、轨迹、后台任务、附件预览、授权、提问、设置及设置分组；这些是内部 UI 组件，不单独启停。App 只做 Java UI 与 IPC，宿主子进程加载全部 Agent 能力插件。
- Session 已支持 JSONL 加载投影、自动/手动压缩、`/fork`、检查点回滚、命名分支和多会话管理；跨分支合并未做。
- 工具 restrict/guard 的完整 DSH 式 pipeline；Agent 级 hooks 已支持 pre-step/request/request-error/turn-end。
- MCP 已支持 stdio 和 HTTP/SSE、分页、server 级 timeout/env/cwd；更复杂的 MCP 采样/roots 未做。
- bundle 级插件安装/卸载管理和更完整的插件信任策略尚未实现；当前动态插件使用 SHA-256 + `.verified/` 私有副本 + Android APK 签名证书。

## 第三方

见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
