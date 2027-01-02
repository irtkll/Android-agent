# AndroidAgent 项目约定

> `docs/design.md` 是项目级硬约束，`docs/dsh-alignment.md` 记录 DSH 理念对照与剩余路线图。新增功能、拆模块、写插件前先读这两份文档。
>
> 核心哲学：**微内核，一切能力皆插件**。

## 开发阶段约定

- 当前软件处于开发阶段，**不考虑向后兼容**：可以直接删除或重命名旧配置项、旧插件接口、旧数据格式和旧安装数据；优先正确性、简单性和性能，不为旧版本保留兼容层。
- **不要为了兼容而兼容**：新代码保持单一路径，不保留双分支或旧格式兜底；确实需要兼容旧数据时，必须写成一次性迁移（读取旧格式 → 转换 → 删除旧数据），迁移完成后删除迁移代码。
- **感知必须事件驱动，禁止轮询**：`device.sense`/设备感知只能使用系统事件回调（`AccessibilityService`、`NotificationListenerService`，或常驻 `UiAutomation` 事件监听）；禁止定时 `uiautomator dump`、`dumpsys`、截图或 ADB 命令轮询作为感知来源。ADB 只用于控制、按需读取和用户显式发起的操作，不能变成后台感知轮询。**感知默认不得回读本应用自己的界面和通知**：模型聊天、工具输出、Provider 错误不是设备事件，回灌会形成自反馈并泄露基础设施错误；只有用户在设置里显式打开“接收本应用自身事件”调试开关后才允许采集。Provider/传输错误只属于用户提示和运行日志，不得进入模型上下文。
- **不擅自回退**：未经用户明确同意，不得删除、回退或禁用已交付的能力/架构；发现问题先修根因，不拿“回退”当兜底。

## 核心原则

- **微内核**：通用插件宿主是独立闭源项目；本项目只消费仓库内 `third_party/plugin_host/` 的预编译 SDK 头文件、静态库、`plugin_host` 和 `libagent_host_exec.so`，不读取宿主源码。宿主只保留插件表、依赖、上下文、生命周期、使用记录、效果、接口调用、运行时、调度、内存、插件来源、控制面和进程代理；不得 include 工具/Provider/Session/UI 类型、应用域配置头、`插件宿主/plugin_store.h`、`插件宿主/manifest.h`，也不得依赖 dlopen/JSON/SHA/签名或 SDL/JNI/Android/FreeType。宿主**只有一个编译目标 `plugin_host`**；管理器/调度/内存/插件来源全部直接编进这个可执行程序。`ag_plugin_runtime` / `创建插件运行时` 是插件管理器模块的运行时结构体，名字是历史误名；`通用插件宿主/源码/应用/宿主.c` 是入口/主循环。Agent 域名实现（`agent_domain.c`）只在 `agent.domain` 插件模块，进程配置服务（`config_service.c`）只在 `agent.config` 插件模块；`core/src` 的 SDK 只放数据契约/接口助手/纯函数。SDL UI slot 由 `ui/ui_plugin.c` 直接持有；Android 前端协议和 UI 目录在 `platform/android/frontend_android.c`，App 进程只做 JNI/IPC 客户端。Agent 专用 HTTP/SSE/路径沙箱在 `support/`，宿主不链接它们。
- **内核单调度线程**：进程内只允许一个 `ag_plugin_runtime`；内核**不创建线程**。创建运行时的线程是调度线程；会改内核状态/内核内存的公共入口通过 `通用插件宿主/源码/运行时/提交队列.c` 的无锁环提交，由调度线程通过 `泵内核调度` 执行；其他线程提交后等待。`plugin_host` 主线程跑 `运行宿主`（poll 内核 eventfd、进程完成 pipe、CLI fd）；Android 宿主子进程的主线程同样是调度线程，App 进程不持有内核；SDL 主循环每帧 `泵`。内核内不得使用 `pthread_mutex_t` / `pthread_cond_t`，也不得 `pthread_create` / `pthread_join`；futex 只用于睡眠唤醒，不能当锁。`调用插件接口` 和 trace 观察器在调用方线程执行回调，以保留 `_Thread_local` 会话/工作区上下文。
- **内核内存**：`通用插件宿主/third_party/内存池/内存管理.c` 是原始单任务尺寸类池（窗口 1GiB，Android 从 8GiB 起、桌面从 32TiB 起）；`通用插件宿主/源码/内存/分配器.c` 提供显式 `ag_allocator`，`内核内存.c` 是默认池实现。池达不到的请求返回 NULL，不再回退 libc。内核 JSON 由 `通用插件宿主/源码/来源/JSON值.c` 自实现，不使用 yyjson。管理器、运行时、宿主配置走池；插件来源的路径/`dlopen` 临时仍用 libc，但不进入内核池。
- **一切皆插件**：Agent 插件（工具、Provider、Agent 循环/策略、Prompt、Session）和 SDL UI 插件（`ui_plugin_v1` 经适配器转成 `ag_plugin_v2`）都由通用宿主加载；插件 `.so` 只导出 `插件客户端_运行` 和 `ag_plugin_metadata`，由官方 `plugin_host_sdk` 驱动握手、配置应用和回调分发。`ag_plugin_v2` 是 Agent 进程内描述符（应用顺序/接口归属），宿主不再解释它。`frontend.android` 是 Android UI 的聚合宿主插件；17 个 `ui.android.*` 是它内部的 UI 组件目录，不是独立宿主插件。UI 窗口/事件循环/IME/滚动/输入框编辑由 `ui_backend_v1` 后端插件提供，启动层只保留入口和插件加载。宿主运行时本身不是插件：不要为了拿 `ag_context` 把宿主注册进插件表，宿主只调用管理 API。
- **官方插件 SDK**：插件端握手、元数据/描述符、配置应用、宿主方法/钩子/观察器分发、依赖边映射由 `third_party/plugin_host/` 的 `libplugin_host_sdk.a` 提供；本项目的 `sdk/plugin_client` 只保留 Agent 语义适配（`ag_context`、域编解码、同步边调用）。禁止再复制宿主的传输/队列/协议实现，也不要把 Agent 类型加进通用宿主。
- **插件可停用/卸载**：所有能力插件与第三方插件走同一加载器；插件启停通过内核插件管理扩展点/CLI 立即生效，宿主 `--config` 文件保存插件状态；`--config-json` 只改运行时。宿主不保存能力清单；插件实现多少能力由插件自己决定。不要把具体能力逻辑塞进 `通用插件宿主/源码/核心/` 来绕过卸载边界；`ag_usage` 这类跨层结构只能是纯数据契约，token 估算放在 `plugins/builtin/context_usage.c`。
- **注册即 effect**：插件通过传入的 `ag_context` 注册资源；Agent 域的 `添加上下文工具/提供者/会话/...` 由 `agent.domain` 插件的域注册表实现，跨插件能力由插件接口表（`添加上下文接口` / `调用插件接口`）提供，UI slot 由 UI host 直接持有。内核不再有通用能力表，也不再有独立 service 注册表；不要绕过上下文直接改宿主全局表；资源卸载必须可回收。
- **模块化**：`通用插件宿主` / `core` / `plugins` / `ui` / `platform` / `app` 的依赖方向由 CMake 目标固定。
- **可移植**：`通用插件宿主/源码/`、`core/`、插件模块、CLI 必须能在普通 Linux 编译运行；Android 专有代码只在 `platform/android/` 或 `__ANDROID__` 适配文件。
- **设备控制 ADB/root**：`tools.device` 不再提供无障碍控制后端；`auto` 在 Android 上也走 ADB/root，App 无障碍服务只作为 `device.sense` 的可选增强，不是采集前置条件。现有设备工具统一用 `display` 选择物理屏（0/省略）或虚拟屏（`device_virtual open` 返回的 id）；`device_virtual` 只负责 open/state/return/close。
- **性能优先**：C23；热点允许 NEON/SSE2 汇编；避免无意义拷贝/每帧分配；Release `-O3 -flto`。
- **工具自包含**：JDK、Gradle、NDK、CMake、Ninja、SDK、模拟器、AVD、debug keystore 都在 `.toolchains/`；不要把新工具装到系统目录。
- **命名**：项目自有函数、结构体字段、参数、局部变量、静态函数一律中文；项目自有文件名、目录名和内部结构体名也用中文；只有 `main`、`SDL_main`、`ag_plugin_descriptor`、`ag_plugin_v2` 等公共 ABI 类型名、`agent/...` 公共头文件命名空间、`CMakeLists.txt`/`README.md` 等构建/文档约定名、第三方 API 和外部协议标识（工具名/事件名/JSON 字段）保留 ASCII。

## 当前能力插件

| 能力 | 插件 |
| --- | --- |
| Agent 域 | `agent.domain`（注册 `agent.domain` 接口，提供 `ag_agent_domain` 句柄） |
| Agent 配置 | `agent.config`（进程配置服务的插件接口） |
| 工具 | `tools.fs` / `shell` / `time` / `ask_user` / `device`（含 `display` 选择 + `device_virtual` 虚拟屏生命周期：ADB uiauto UI/Unicode 输入 + 单实例任务搬家/return 回切）/ `browser`（聊天浮层内的系统 WebView DOM snapshot/click/type/key/mouse/eval，点击走原生触摸）/ `pkg`；后台任务 `jobs` |
| Provider | `provider.openai` / `provider.anthropic` |
| Agent 循环 | `agent.react` |
| Prompt | `prompt.default` |
| Session | `session.memory` / `session.jsonl` |
| 会话管理 | `session.jsonl`（`ag_session_manager_ops`） |
| 并发会话 | `session.runtime`（每会话 Agent/线程/取消，`session-runtime` 接口） |
| 工作区服务 | `workspace`（通用 `workspace` 服务） |
| 上下文回忆 | `context.recall`（`memory_recall` 工具） |
| 设备感知 | `device.sense`（触摸/键鼠/输入/窗口/通知/屏幕事件、运动/环境传感器、输入设备/手柄/触控笔、摄像头 + `device_activity`/`device_sensors` + 动态提示段） |
| 设备权限 | `device.access`（无障碍/通知/root/ADB/后台状态聚合、打开授权设置；`device.input` 由 `tools.device` 提供 ADB/root 原始输入） |
| 命令 | `command.core` / `checkpoints` |
| Skill / MCP | `skills`（工作区 + 全局 `<filesDir>/skills`，仓库 `skills/` 随 APK 打包） / `mcp`（每工作区+会话服务器，`runtime-tools` 接口） |
| 多代理团队 | `agent.team`（隐藏成员会话、ECDSA 身份、消息/任务/角色/组织/选举/资源声明原语，25 个 `team_*` 工具经 `runtime-tools` 多提供者注入，按工作区+会话动态身份卡，`session/turn-complete` 事件驱动唤醒） |
| 可观测性 | `observe`（按工作区 watcher；Linux fanotify+PID，回退 inotify） |
| Android UI | `frontend.android` 聚合宿主插件，内部 17 个 UI 组件：theme/shell/chat/composer/usage/sessions/trace/jobs/sense/attachment_preview/permission/ask_user/settings + provider/plugins/workspace/device 4 个设置分组 |

进程插件：所有插件由宿主通过 `plugin_host --plugin-runner` 启动独立 runner，runner 再 `dlopen` 插件 `.so`；父宿主不 dlopen。`注册进程插件` 读取 `.so` 的 ELF 固定元数据（`插件宿主/plugin_metadata.h`）和 SHA-256，写入 `.verified` 私有副本防 TOCTOU；不再有 in-process 动态插件路径，也不做代码签名校验。插件 ID 在配置和 ELF 元数据中必须非空且一致。

## 构建

```sh
source scripts/env.sh
./scripts/test.sh
./scripts/build-android.sh debug
./scripts/build-desktop.sh
```

## 调试设备

- 默认调试真机是用户的实体手机（`PGZ110`，Android 15），优先于模拟器。用户已授权直接用于安装、启动、logcat、截图和 UI 检查。
- 通过 Tailscale IPv4 `100.88.189.89:5555` 连接；地址可能变化，先查 `tailscale status` 和 `adb devices -l`。所有 adb 命令必须带 `-s 100.88.189.89:5555`，不要误装到 `emulator-5554`。
- 蜂窝 IPv6 入站被运营商拦截；不要依赖。无线调试的 Wi-Fi 限制已由 root 开启 adbd TCP 绕过。
- 完整连接、root 重启 adbd、安装和排障命令见 [docs/testing-device.md](docs/testing-device.md)。
- 真实 API Key 只在应用私有配置中；禁止 pull、cat、写入文档/日志/截图，任何调试输出都不得包含密钥。

## 修改约束

- 源文件修改使用标准文件工具；不要用 shell 重定向覆盖源代码。
- 新 Agent 能力必须实现 Agent 侧 `ag_plugin_v2` 描述符（入口仍由 `插件客户端_运行` + 官方 SDK 提供），通过 `添加上下文*` 接口注册；不得在 `agent_react.c` 里加具体能力分支。Agent 域的数据契约/接口助手在 SDK，域实现只在 `agent.domain` 插件模块，不要加回通用宿主 `通用插件宿主/源码/核心/`。
- Agent 域能力必须通过 `ag_agent_domain` 句柄走 `agent.domain` 接口：插件在应用时 `获取代理域(上下文)`，清理时 `释放代理域`；能力插件不得直接链接 `agent_domain.c` 或直接调用域实现的 C 函数。
- 能力插件全部是外部模块：每个插件一个 `.so`（初始 24 个），由宿主 manifest 加载；宿主不链接任何能力实现，也不保存能力清单。`agent.domain` 实现只在域插件，`agent.config` 进程配置服务只在配置插件；其他插件只链接官方 `plugin_host_sdk` 和 `agent_sdk`/适配层。Android 由 App `fork/exec` 宿主子进程，能力插件只在子进程加载；`frontend.android` 作为外部协议插件随 Android 宿主配置加载。
- Agent 配置读写必须通过 `agent.config` 的 `agent.config` 接口（`取代理配置(调用者)` / `设置代理配置(调用者, ...)`），调用者要声明 `agent.config` 依赖；`core/src/config_service.c` 的进程配置服务只供组合根写入启动配置和该插件实现，不要新增绕过插件的全局配置访问器。
- 插件依赖使用插件 ID（如 `workspace`），或由 `提供` 声明的虚拟 ID；依赖必须在启用前已经启用，内核不会自动启用停用依赖。不要恢复 `域` / `域:名称` / `service:workspace` 这类能力键。
- 新设置项优先在插件清单条目的 `settings` 中声明（`title` / `description` / `config` / `file`），由 `NativeSettingsActivity` 的通用声明式渲染器绘制；SDL 侧实现 `ui_plugin_v1` 设置分组。Android 的 `ui.android.*` 仍是 `frontend.android` 内部组件目录，不是独立宿主插件；除通用渲染器自身外，不要再为单个插件新增 Java 设置页，也不得直接在 `ui_draw.c` / `NativeAgentActivity` 里堆字段。UI slot 由 `ui_plugin.c` 的宿主列表按插件所有者管理。普通 UI 插件不得 include SDL/FreeType/JNI；字体后端插件允许 FreeType，仍不得 include SDL/JNI。
- Android 是 **App 前端进程 + 宿主子进程**：`app/src/main/java/dev/androidagent` 和 `platform/android/agent_jni.c` 只做 Java UI 与长度前缀 JSON 帧的 IPC 客户端，不再创建插件运行时、不链接能力插件；`libagent_host_exec.so` 由 App `fork/exec`，在独立进程里加载 24 个能力插件和 `frontend.android` 协议插件。`frontend.android` 负责会话、配置、插件面板、授权/提问回调；17 个 `ui.android.*` 是它内部的 UI 组件目录，不单独启停。`NativeAgentActivity` 是唯一 launcher，`AndroidUiHost` 只按组件目录实例化 Java 渲染器。Java 不得实现插件依赖解析、冲突判断或启停状态机，也不得实现 Agent、Provider、Tool、Session 业务逻辑。Android 构建不包含 SDL、`SDLActivity` 或 `libmain.so`；SDL/UI slot 只服务于 Linux 桌面。
- 新工具必须声明 `ag_tool_spec`（JSON Schema、只读、需要授权）；路径经 `agent/path_safety.h` 的 `解析路径`；依赖工作区时声明 `workspace`。需要按会话隔离路径的插件从 `runtime.h` 的 `运行时工作区或内核` / `运行时会话路径` 取值，不要在插件应用期缓存工作区。
- 多会话并发由 `session.runtime` 管理：每会话一个 Agent/Worker，线程入口设置 `ag_runtime_context`；组合根只按事件里的会话标识路由。不要把会话/工作区语义加进内核或 `agent_react.c`。
- 需要按会话动态提供的工具使用 `runtime-tools` 接口（`plugins/builtin/runtime_tools.h`），不要在 Agent 运行期改内核全局能力表；MCP 服务器/工具按“工作区+会话”懒加载。
- 新 Provider/Session/Agent 循环必须实现对应工厂/操作表，并在 catalog/loader 中注册。
- 插件管理读取和变更都走内核扩展点 `调用插件管理(调用者, ...)`；宿主把管理方法提交到独立管理协程执行，可以等待 runner 启停。Android App 通过 `frontend.android` → `调用插件管理` 执行 enable/disable，不直接 include 宿主内部头，也不自己复制控制协议。读取/管理调用期间调用者持有自身租约；插件在 `应用`/清理器/钩子等调度线程回调里调用管理会直接返回 `AG_ERR_BUSY`。运行期插件热插拔必须走 `卸载插件`/`重载插件`；目标插件有活动使用记录、配置仍引用该插件、或剩余插件依赖会失效时宿主会拒绝。Agent 调用方先 `销毁代理`，替换后重新 `创建代理`；SDL UI slot 插件用 `卸载界面插件` / `重载界面插件` 让宿主重建 slot 缓存；不要绕过宿主直接 `dlclose`。
- `tools/post-execute` 改写输出必须用 `设置工具输出`；不得直接 `free` 或赋值 `ag_tool_hook_info.输出->文本`。
- `设置代理配置` 修改 `提供者名称` / `会话名称` / `代理循环名称` 前必须先销毁 Agent；存在活动 Agent 时配置插件返回 `AG_ERR_BUSY`（来自 Agent 域配置检查）。
- 修改公共 ABI 必须递增 `AG_PLUGIN_ABI_VERSION` 或新增版本化接口；动态插件不得依赖 core 未导出符号。
- 通用插件宿主核心与插件来源默认隐藏实现符号：`plugin_host`/`agent_host_exec` 以 hidden visibility 编译，不导出插件 API 或控制面符号；插件端符号由官方 `libplugin_host_sdk.a` 在插件进程内部提供，Agent 语义在 `sdk/plugin_client` 适配层。`插件表_*`、`上下文_*`、`依赖_*`、`提交队列_*`、`内存管理_*` 等内部符号不得进入动态符号表。Agent 构建和测试不定义 `PLUGIN_HOST_INPROCESS_TEST`，不链接静态插件集合；测试只允许纯库测试和 `.so` 进程插件测试。`调用插件接口`、`添加上下文接口/清理/钩子/观察器`、`发出事件` 是 Agent 适配层 API，不是宿主导出；新增导出必须同步更新 `scripts/检查插件ABI.sh` 并保证 `agent_test_plugin_abi_*` 通过。
- 新增插件必须更新 [docs/plugins.md](docs/plugins.md) 和测试；破坏依赖方向或上下文生命周期的改动直接拒绝。
- 不要在 `core/` 里直接调用 Android/Java。
