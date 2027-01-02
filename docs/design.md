# 核心设计理念

> **微内核，一切能力皆插件。**
>
> **不做向下兼容。** 新代码保持单一路径，不保留双分支或旧格式兜底；确实需要兼容旧数据时，写成一次性迁移（读取旧格式 → 转换 → 删除旧数据），迁移完成后删除迁移代码。
>
> **感知必须事件驱动，禁止轮询。** 设备感知只能使用系统事件回调（`AccessibilityService`、`NotificationListenerService`，或常驻 `UiAutomation` 事件监听）；禁止用定时 `uiautomator dump`、`dumpsys`、截图或 ADB 命令轮询作为感知来源。ADB 只承担控制、按需读取和用户显式操作。设备感知默认不得采集本应用自己的界面和通知：模型聊天、工具输出、Provider 错误不是外部设备事件，回灌会形成自反馈并泄露基础设施错误；只有用户在设置里显式打开“接收本应用自身事件”调试开关后才允许。Provider/传输错误只属于用户提示与运行日志，不得进入模型上下文。
>
> **不擅自回退。** 未经用户明确同意，不得删除、回退或禁用已交付的能力/架构；先修根因，不拿回退当兜底。
>
> 0.4.3 起内核只保存插件 ID 注册表、插件实例和依赖/提供/平替；旧通用能力注册表已删除，Agent 域在 `agent_domain.c`、跨插件能力在插件接口表、UI slot 由 UI host 自己维护，详见 [kernel-refactor.md](kernel-refactor.md)。
>
> 内核只做插件宿主、生命周期、插件 ID 依赖/冲突、配置、安全原语和最小调度；工具、Provider、Agent 循环、Prompt、Session 都是插件。Android Activity / SDL 启动器只保留最小入口壳，UI 实现本身通过细粒度 UI 插件接入。

当前实现状态：

- 已插件化：工具、Provider、Agent 循环、Prompt section、Session。
- 内核保留：plugin host/context、插件 ID 注册表、依赖/提供/平替、effect、hooks、消息/配置契约、取消原语。
- UI：设置、聊天、输入栏、授权、字体以及整个 SDL 窗口/事件循环/IME/滚动/编辑后端均已插件化；启动层只保留入口与插件加载。内置 SDL 后端采用 Google Material 3 深色设计语言，UI 插件通过 `ui_draw_ops` 使用统一主题、图标、阴影和字体原语。Android 把 Java + AndroidX/Material 原生前端收敛到 `frontend.android` 聚合宿主插件，内部包含 17 个 `ui.android.*` UI 组件；这些组件不单独启停，`NativeAgentActivity` 只保留槽位和 IPC 启动壳；SDL 后端保留为 Linux 实现。
- 未完成：UI slot 插件字体提供者替换后的完整重绘策略、跨分支合并、bundle 级安装管理；所有能力插件（包括 `agent.core` 聚合插件和 frontend）都在独立子进程中运行，剩余工作是进程调用依赖门/使用租约的完整对齐和 Android 工作区插件管理。

参考 DSH 的是**理念**，不是 Cordis 的 TypeScript 实现细节。对照见 [dsh-alignment.md](dsh-alignment.md)。

## 1. 为什么是微内核

Agent 的能力会持续增长：模型适配、工具、搜索、MCP、子代理、计划模式、UI 组件。如果每种能力都改 `agent_react.c` 或 UI 主文件，系统会变成不可维护的分支集合。

因此：

- 具体能力不进入内核；内核只定义“插件如何注册、启用、依赖、卸载和回收”，Agent/UI 域各自解释插件注册的内容。
- 新增工具不改 Agent 循环；新增 Provider 不改 UI；新增 Prompt 段不改循环；新增 Session 实现不改工具。
- 能力必须通过插件模块注册；产品宿主不静态链接能力实现，测试可以为了方便直接编译/链接被测代码。

## 2. 内核边界

```text
../通用插件宿主/
  源码/主程序.c/宿主.c/配置.c  通用插件宿主可执行文件：main、主循环、内核配置文件
  源码/核心/                 插件管理模块：插件表、依赖、上下文、生命周期、
                             使用记录、效果、接口调用、运行时
  源码/来源/               可选插件来源：清单、目录、ELF 元数据、SHA-256
  源码/包含/agent/             插件 ABI 和来源模块头文件
  源码/支撑/                宿主基础库：错误/缓冲/文件/路径/时间/trace/
                              控制客户端/进程 IPC/SHA-256

core/
  agent_domain.c  `agent.domain` 插件的 Agent 域：工具/Provider/Session/提示段/循环/命令 + typed API
  config.c        Agent 配置类型与默认值/序列化
  config_service.c 进程配置服务与 ag_host_config_ops 实现（只链接进 agent.config 插件）
  agent_handle.c  通用 Agent 句柄（run/cancel/reset/messages 转发到 loop 插件）
  session.c       Session 接口包装
  message.c       Agent 消息契约

构建目标：
  plugin_host         通用插件宿主可执行文件（../通用插件宿主/源码/）
  agent_sdk            Agent SDK：数据契约/消息/配置类型/Agent 句柄/接口助手
  agent_domain_impl    域实现（只链接进 agent.core 聚合插件）
  agent_config_service 进程配置服务（只链接进 agent.core 聚合插件）
  agent_plugin_sdk     插件/UI 共享纯辅助（线程运行时/token 估算/diff/Base64）
  agent_plugin_<name>  16 个宿主插件模块（agent.core 聚合 + tools/jobs/skills/mcp/observe/sense/access/frontend）
  （测试不再有静态插件集合；只有纯库测试和 .so 进程插件测试）

support/
  http.c/sse.c/path_safety.c  Agent 专用基础库
  通用基础库只在 ../通用插件宿主/源码/支撑/，不依赖 core、插件或 UI
```

进程插件 IPC（生产）：

- 每个 runner 一块独立 `memfd` 共享区：host→runner 命令环、runner→host 响应环、2 MiB arena、控制块；1024 项 × 64B。
- 命令方向 runner 等自己的队列 seq futex；完成方向所有 runner 共用一个全局完成位图 + 可 poll 唤醒 pipe；宿主主循环只 poll 这个读端，然后批量扫描完成位。
- 生产代码零自旋：没有 `IPC_自旋次数`、`pause`/`yield` 循环；没有 `futex_waitv`、epoll/eventfd、io_uring、socket 回退；Linux/Android 同一路径。完成唤醒使用 pipe，不使用 eventfd。
- 每插件独立共享区，不存在跨插件 ring/arena 竞态；host 的 domain/registry/插件表/堆不进入共享区，也不映射给 runner。共享区只放该插件的 IPC 数据；插件能读写自己的 IPC 区，读不到 host 状态和其他插件。
- 不使用 MPK/POE/pkey：x86 MPK 仅限 x86；ARM POE 要求 Armv8.9/9.4 + Linux 6.12+，Android 没有 pkey ABI 且 seccomp 拦截；MTE 是内存标签检测，不是按页保护域。隔离由进程边界保证。`bench/ipc` 只保留为独立基准，不 include/链接进 host/runner。

内核提供：

- 插件描述符校验、静态注册、启用/停用/卸载/重载、失败回滚；动态 `.so`、清单、目录校验/签名由 `../通用插件宿主/源码/来源/` 的可选插件来源提供
- 上下文/清理器，注册物自动回收
- 插件 ID 注册表；`依赖` / `提供` / `平替` 都由插件 ID 表达，内核不解析插件内部能力
- 每个插件一张接口表（`添加上下文接口` / `调用插件接口`），可注册多个 `(标识, 指针)` 表项；调用者必须是插件且 `依赖`/`可选依赖` 包含需求插件 ID（自调用除外），内核按 exact → `提供` → `平替` 解析实际提供者，根上下文不存在，内核只保存表项
- 使用记录：`(目标插件, 调用者插件)` 计数由内核在定向调用、钩子/观察器回调期间维护；停用检查使用记录，Agent 配置检查只关心是否存在活动 Agent（配置更新自身经过插件接口产生的短暂使用不算）
- 插件条目独立分配；内核**不创建线程**，创建运行时的线程就是调度线程。所有内核状态/内存修改由调度线程通过 `泵内核调度` 串行执行，公共入口通过无锁提交环（`源码/运行时/提交队列.c`）提交栈上命令；内核内没有 pthread 互斥锁/条件变量，也没有 `pthread_create`/`pthread_join`。进程插件完成 pipe 和 CLI fd 都由 `运行宿主` 统一 poll，futex 只用于睡眠唤醒。
- `调用插件接口` 和 trace 观察器在调用方线程执行实际回调，调度线程只负责解析接口/进入使用记录和退出使用记录，保留 `_Thread_local` 会话/工作区上下文
- 事件/观察器在使用记录固定所有者后执行；通用 hook 与内核观察器分发由效果模块统一处理。
- 内核自有内存只走 `third_party/内存池/内存管理.c`（原始单任务池，窗口 1GiB，Android 8GiB 起 / 桌面 32TiB 起）+ `源码/内存/内核内存.c` 唯一入口；池达不到的请求返回 NULL，不回退 libc；内核 JSON 由 `源码/来源/JSON值.c` 自实现并池分配，不使用 yyjson；插件来源的路径/`dlopen` 临时保留 libc
- 配置、消息、取消接口、JSON 基础机制；通用错误/缓冲/文件/路径/时间/trace/HTTP/SSE 在独立 `support/` 基础库

内核不提供：

- 具体工具名（`fs_read`、`shell_run` 等）
- 工具/Provider/Session/UI 的具体接口类型；这些在 Agent/UI 域
- OpenAI/DeepSeek 请求逻辑
- ReAct 循环
- System prompt 文案
- 消息存储实现
- 具体 UI 页面

## 3. 能力插件

| 能力 | 扩展点 | 当前插件 |
| --- | --- | --- |
| Agent 配置 | `agent.config` 接口 | `agent.config`（进程配置服务的插件接口） |
| Agent 域 | `添加上下文工具/提供者/会话/提示段/循环/命令` | `agent.domain`（所有能力插件依赖它） |
| 工具 | `添加上下文工具` | `tools.fs` / `shell` / `time` / `browser`（App 内系统 WebView DOM 控制）；`tools.time`、`tools.fs` 当前由宿主 fork 的子进程加载 |
| Provider | `添加上下文提供者` | `provider.openai`（OpenAI 兼容/DeepSeek）、`provider.anthropic` |
| Agent 循环 | `添加上下文代理循环` | `agent.react` |
| Prompt | `添加上下文提示段` / `添加上下文动态提示段` | `prompt.default`、`device.sense`（实时设备活动摘要） |
| Session | `添加上下文会话工厂` | `session.memory` / `session.jsonl` |
| Session 管理 | `添加上下文会话管理器` | `session.jsonl`（列出/新建/打开/重命名/删除/截断） |
| 并发会话 | `session-runtime` 接口 + `ag_session_runtime_ops` | `session.runtime`（每会话 Agent/Worker/取消） |
| 运行时工具 | `runtime-tools` 接口 + `ag_runtime_tools_ops`（多提供者） | `mcp`（每工作区+会话工具表）、`agent.team`（团队工具，与 MCP 合并） |
| Hook | `添加上下文钩子` | 任意插件 |
| Command | `添加上下文命令` | `command.core` / `checkpoints` |
| Checkpoint | Command + Agent/tool hooks | `checkpoints`（工作区 + 会话快照、回滚、分支） |
| Observability | `添加上下文观察器` + `记录跟踪` | `observe`（文件 trace、inotify、子进程 I/O） |
| 设备感知 | `device_activity` 工具 + 动态提示段 + `perception.media` 接口 | `device.sense`（触摸/键鼠/输入/窗口/通知/屏幕/视觉变化/麦克风与系统音频；Android App 采集 + `device.input` ADB/root 原始输入） |
| 设备权限 | `device.access` 接口 + `device_permissions` 工具 | `device.access`（无障碍/通知/root/ADB/后台状态与授权入口） |
| UI slot | 设置、聊天、输入栏面板/动作、授权提示/面板、字体、动态 UI | `plugins/ui/` |
| Android UI | 17 个 `ui.android.*` 前端目录条目：theme/shell/chat/composer/usage/sessions/trace/jobs/sense/attachment_preview/permission/ask_user/settings* + device 设置分组 | `platform/android/frontend_android.c` + Java `AndroidUiHost` |
| Skill/MCP | 已实现 | `skills` / `mcp` |
| UI 后端 | `ui_backend_v1` | `ui.sdl_backend` |

插件在 `应用(上下文, 配置JSON)` 中注册能力。注册物归属于该插件的上下文；插件被销毁时自动移除，插件状态的释放通过 `添加上下文清理` 注册。

Android UI 走聚合宿主插件模型：`frontend.android` 是唯一的 Android UI 宿主插件，内部维护 17 个 `ui.android.*` UI 组件的 Java 类名和槽位；这些组件不是宿主插件，不单独启停，始终按前端布局挂载。`nativeInit` 把组件目录交给 `AndroidUiHost.register`，`AndroidUiHost` 只按类名实例化渲染器。`NativeAgentActivity` 只创建 `top/content/bottom/overlay` 槽和 IPC 启动壳，真正的 Toolbar、聊天、输入栏、用量环等视图由各 UI 渲染类创建。App 进程不再创建插件运行时，Agent 能力插件全部在 `libagent_host_exec.so` 子进程里运行。

多会话并发不是内核能力：内核仍然只管理插件生命周期、插件 ID 依赖和接口表。`session.runtime` 作为普通插件拥有每会话槽、Agent 和 Worker，并在调用插件前设置 `ag_runtime_context`（会话标识、工作区、会话路径，`_Thread_local`）；fs/shell/skills/agent/provider/session/command/checkpoint 从该上下文读取路径。这样同一进程只有一个内核，也能让同一工作区或不同工作区的多个会话并行运行。JNI/UI 只是组合根：按事件中的会话标识路由，前台只显示一个会话，后台会话继续运行。`agent.team` 是独立插件，复用 `session.runtime` 的隐藏内部会话与 `session/turn-complete` 事件实现多代理团队的身份/消息/任务/角色/组织与治理原语；它与 `mcp` 都注册 `runtime-tools` 提供者，由 Agent 循环按会话合并。

能力插件全部是外部模块：当前产物是 16 个宿主 `.so`，其中 `agent.core` 聚合 Agent 域/配置/工作区/prompt/session/provider/react/command/checkpoint/session.runtime 子插件，其余 tools/jobs/skills/mcp/agent.team/observe/device.sense/device.access/runtime.background/frontend 各自独立；每个宿主插件导出 `插件客户端_运行` 和 `ag_plugin_metadata`，由产品 manifest 加载。宿主不保存能力清单，也不规定一个插件实现多少能力。域实现只在 `agent.core` 内（`agent_domain.c`），配置服务也只在聚合插件内（`config_service.c`）；其他插件只链接官方 `plugin_host_sdk` 和 `agent_sdk`/`agent_plugin_sdk`。插件启停由内核插件管理扩展点/CLI 执行，状态写回宿主 `--config` 文件。SDL 后端目录目前是休眠实现，不进入产品可执行目标。

## 4. 插件 ABI

2026-11-17 起宿主只支持进程插件：宿主不加载同进程插件，也不导出 `ag_context`/插件接口表。插件 `.so` 必须导出：

```c
AG_PLUGIN_METADATA_FULL("tools.time", "Clock", "2.0.0", "...",
                        "agent.domain", "", "", "");
AG_PLUGIN_API int 插件客户端_运行(const ag_process_plugin_host *宿主);
```

`插件客户端_运行` 由本项目的 `sdk/plugin_client` 提供，内部调用官方 SDK 的 `插件SDK_运行`；`agent.core` 自己实现同一入口。官方 SDK 位于 `../通用插件宿主/sdk`（`libplugin_host_sdk.a`），负责 ABI 校验、共享区映射、描述符发送、配置应用、宿主方法/钩子/观察器分发和依赖边映射。插件不再链接宿主可执行文件或宿主 `源码/支撑/`。

Agent 侧仍保留 `ag_plugin_v2` 描述符，但它是**插件进程内**的应用顺序/接口归属描述（`core/include/agent/plugin.h`），不进入宿主 ABI；`ag_plugin_descriptor` 由 CMake 的 descriptor 包装文件生成，供适配层读取。依赖/提供/平替由 `ag_plugin_metadata` 表达，宿主按元数据建依赖边。

Agent 的 `ag_config` 由 `agent/config.h` 定义 `agent.config` 插件接口，`agent.config` 把 `core/源码/config_service.c` 的进程配置服务注册为提供者；能力插件通过 `取代理配置(调用者)` / `设置代理配置(调用者, ...)` 使用，调用者必须声明 `agent.config` 依赖。进程配置服务使用 `agent/config_service.h` 定义的 `ag_host_config_ops`（`复制` / `释放`）管理 `ag_config`，通用宿主不持有 Agent 配置也不解析字段；`设置代理配置` 每次发布完整的新配置对象，旧对象延迟到进程配置清除时回收，已取得的指针在运行时销毁前保持有效。组合根不是插件上下文，创建运行时后用 `设置进程配置` 写入启动配置。使用记录按插件 ID 归属，消费者只在定向调用或回调期间持有使用记录。

生命周期：

```text
注册进程插件(.so)
  → 宿主读取 ELF 元数据（ID/依赖/提供/平替）
  → spawn runner；runner dlopen 插件并调用 插件客户端_运行
  → 官方 SDK 映射 IPC 共享区、发送进程描述符

启用插件(插件ID, 配置JSON)
  → 宿主检查依赖/平替
  → 宿主发送配置；官方 SDK 调用 Agent 描述符的 应用(上下文, 配置JSON)
  → 能力插件通过适配层向 agent.core 的依赖边注册工具/Provider/...
  → 宿主广播 ENABLED

停用插件 / 卸载插件 / 重载插件
  → 宿主停止 runner；广播 DISABLED/UNLOADED
  → agent.core 回收该插件 ID 的注册；进程内清理链逆序执行
```

规则：

- `应用` 只注册到自己的 `ag_context`；跨进程注册和能力调用走 `agent.core` 依赖边，不再经过宿主中转。
- 需要跨 `应用` 持有的状态，使用 `添加上下文清理` 注册释放器。
- 插件入口 `插件客户端_运行`、元数据 `ag_plugin_metadata`、Agent 描述符 `ag_plugin_descriptor`/`ag_plugin_v2` 和 `main`/`SDL_main` 保留 ASCII；项目函数、字段和局部变量使用中文。
- 公共符号边界：`plugin_host`/`agent_host_exec` 以 hidden visibility 编译，不导出插件 API 或控制面符号；插件端符号由官方 `libplugin_host_sdk.a` 在插件进程内部提供，Agent 语义在 `sdk/plugin_client` 适配层。Agent 构建和测试都不定义 `PLUGIN_HOST_INPROCESS_TEST`，也不链接静态插件集合；测试只允许纯库测试和 `.so` 进程插件测试。`插件表_*`、`上下文_*`、`依赖_*`、`提交队列_*`、`内存管理_*` 等内部实现不得进入动态符号表。
- `ag_context` 是 Agent 适配层的本地不透明值句柄，0 表示无效；上下文记录（插件描述符、接口表、清理链、钩子表）在适配层私有表中，通用宿主不解释它。
- 宿主管理调用（`plugin.management`）只在插件已经 ENABLED 后、且不在 SDK 主线程上执行；SDK 的 `应用` 回调里调用管理会返回 BUSY。
- 修改宿主 ABI 必须递增 `../通用插件宿主/源码/包含/插件宿主/abi.h` 的 `AG_PLUGIN_ABI_VERSION`；`scripts/检查插件ABI.sh` 和 `agent_test_plugin_abi_*` 必须通过。

## 5. 组合与运行时

组合根：

- 产品桌面：`plugin_host`（`PLUGIN_HOST_SOURCES`），manifest 唯一入口。
- Android：App 只做 JNI/IPC 客户端；`libagent_host_exec.so` 由 App `fork/exec`，加载同一份 `PLUGIN_HOST_SOURCES`，插件清单来自 APK `assets/agent.plugins.json` 复制出的 `files/plugins.json`。
- 进程插件：宿主 fork 后，子进程不 exec；子进程初始化 IPC 区，`dlopen` 插件 `.so`；插件链接官方 `plugin_host_sdk`，由 SDK 完成握手/描述符/方法分发，Agent 适配层再把 `ag_context` 注册翻译成 `agent.core` 依赖边调用。宿主侧没有管理器线程：完成 pipe 由 `运行宿主` poll，`进程插件_泵` 批量处理完成位。
- 旧 SDL/CLI 组合根已删除；`ui/` 只保留 UI slot 宿主和绘制辅助，不再创建插件运行时。

插件管理器状态是进程级唯一实例：`创建插件运行时` 只初始化该实例，再次创建返回 `AG_ERR_BUSY`；`销毁插件运行时` 由创建方调用一次。注册、启停、接口、事件、内省等宿主 API 直接使用这个唯一实例，不接收也不暴露运行时句柄。

流程：

```text
创建插件运行时(错误)   /* 只初始化进程级唯一实例 */
  → manifest 加载
  → 按 manifest 启用(插件ID, 配置)
      prompt.default
      session.memory
      session.jsonl
      tools.fs
      tools.time
      tools.shell（始终加载，按工作模式动态启用）
      provider.openai
      provider.anthropic
      agent.react
      command.core
      checkpoints
      observe
      skills
      mcp
  → 创建代理(内核, 事件回调, 权限回调)
      agent.react 插件创建提供者 + 会话
      快照工具列表，安装系统消息
  → UI/CLI 使用通用 ag_agent 接口
```

设置修改分两类：Key、模型、工作模式等字段通过 `设置代理配置` 发布新配置对象，Provider 在每次请求时读取当前配置，Agent 在每回合开始时刷新启用工具列表和系统提示；`提供者名称` / `会话名称` / `代理循环名称` 需要重建 Agent，存在活动 Agent 时配置检查会拒绝，调用方先销毁 Agent 再更新和重建。配置更新自身通过 `agent.config` 接口调用，调用链持有的使用记录仍然有效（更新期间配置插件和调用方不能被卸载），但它是更新操作自身，不是需要稳定旧选择的外部消费者，因此不作为拒绝条件。设置界面不再需要“保存并重启”。插件集合按启动顺序装配，也支持运行期卸载/重载：`卸载插件` / `重载插件` 会检查活动使用、当前配置引用和剩余插件依赖；调用方先销毁 Agent，完成替换后重建。Android JNI 的配置应用通过 `session.runtime` 丢弃空闲 Agent 后更新配置；新建/打开会话只切换活动会话槽，不销毁后台会话；工作区通过 `更新工作区` 改服务路径，空闲时重载缓存路径的插件，不再销毁插件运行时。工作区不属于 `ag_config`，也不属于内核；`workspace` 把它注册为通用 `workspace` 服务，插件按需查找。插件到插件的调用走宿主按元数据依赖图预建的边共享区，不再经过宿主中转；`sdk/plugin_client/transport.c` 在官方 SDK 的边视图上负责同步调用、嵌套调用泵送和失败边回收。

模型配置是会话级的：运行时为每个会话槽复制全局配置并应用该会话的模型档案，再通过 `创建代理带配置` / `创建提供者带配置` / `创建会话带配置` 交给实例；会话之间不共享可变的模型字段。内核全局配置只提供新会话默认值和非模型设置。

## 6. Agent 插件

`agent.react` 实现 `ag_agent_ops`（运行/取消/重置/取消息/销毁），并注册为 `react` 循环。

它负责：

- 从会话槽配置创建提供者（`配置->提供者名称`）和会话（`配置->会话名称`）
- 组装系统提示：提示段 + 工作区/平台/时间 + 工具列表 + AGENTS.md + 自定义提示
- 调用提供者流式请求
- 执行 tool_calls：权限 → `调用工具`（含钩子）→ 追加工具消息
- 维护会话消息、取消状态

核心 `ag_agent` 只是句柄，不含循环逻辑。替换 `代理循环名称` 可切换不同循环插件。

## 7. 工具管道

```text
agent.react 找到工具规格
  → 权限回调（Worker 线程串行，一次一个授权窗）
  → 投递到后台工具执行器（8 个工作线程并行）
      → 设置线程运行时上下文（工作区/会话）
      → 调用工具
          tools/pre-execute 钩子（可拒绝）
          → 插件执行函数
          → tools/post-execute 钩子
          → tools/result 钩子
      → 结果入完成队列
  → 2 秒同步窗口：窗口内完成的工具直接写真实 tool 消息（用户/模型无感异步）
  → 超过窗口的写占位 tool 消息（"仍在后台运行，结果自动送达"），模型继续干别的
  → 回合可以立即结束，不在回合里等后台工具
  → 后台工具完成时：真实结果以 user 消息写入会话；若此刻 agent 已空闲，
    ReAct 自己用续写哨兵再发起一轮请求，模型随即看到结果
```

一次模型请求返回 N 个 tool_calls 时，N 个工具并行执行而不是串行累加。**2 秒以内的工具走同步路径**，用户和模型看到的都是普通 tool 结果，没有异步痕迹；**超过 2 秒的才转后台**，占位 tool 消息完成协议配对后模型可以立即继续推理或处理其它事，结果完成后主动进入会话上下文，不需要模型主动查询。

同步窗口由 `后台同步窗口毫秒`（2000）控制，整批共享一个窗口、全部完成即提前返回，不做逐工具等待。窗口是"用户感知"阈值而不是协议要求：短工具异步化只会让模型多一轮无意义推理，所以留在同步路径。

系统提示（`prompt.default` 的 rules 段）明确告诉模型：工具结果若说仍在后台运行，不要等待、不要重复调用、不要轮询，继续做别的步骤，结果会自动作为后续消息到达。

`agent.react` 持有一个固定大小（8）的后台工具工作线程池，生命周期绑定 Agent。工作线程只执行工具本体并把输出入队；**写会话、发事件、记录耗时/错误、追加截图一律回到 Worker 线程做**，因此会话消息列表仍只有单线程写，不需要加锁。投递任务时复制工具调用、配置快照和 `_Thread_local` 运行时上下文，工作线程执行前恢复自己的运行时上下文——fs/shell/checkpoints 靠它拿工作区路径。

协议细节：assistant 的 tool_calls 必须与 tool 消息一一配对。提交阶段为每个调用写一条占位 tool 消息完成配对（内容告知模型工具在后台运行、结果会自动送达、不要重复调用或轮询），真实结果因为 call_id 已被占位消息占用，以 user 消息承载（带 `[Background tool finished]` 标记、工具名、call_id、状态）。这样既保持历史合法，又让模型看到真实结果。

后台结果即一次新请求：回合结束后，后台工具完成时若 agent 空闲，后台线程用 `AGENT_CONTINUE_TEXT` **通过 `session-runtime` 接口发起一轮正式回合**（回合线程是 done 事件、取消和排队的唯一入口）；若 agent 仍在运行，当前回合的下一步会自然消费结果。结果必须在运行代数递增前消费，否则会被当成过期结果丢弃（`运行ReAct内部` 在 CAS 成功后、代数递增前消费）。只有单测/离线宿主没有会话运行时时才退回就地续跑，且必须在带 `_Thread_local` 运行时上下文的线程上。

工具中途输出（任务未完成时的日志）：工具进程每读到一块 stdout/stderr 就发一条 `AG_TRACE_PROCESS_OUTPUT`，事件的 `说明` 字段携带 `会话标识/call_id`（由 `ag_tool_exec.工具调用标识` 经 IPC 传入）。agent.core 作为聚合插件订阅观察器，在 `核心事件处理` 里解码 trace，按 call_id 找到对应 Agent，调用 `ReAct追加工具输出` 累积到增量缓冲。累积到 4 KiB 且距上次推送超过 2 秒、且 Agent 空闲时，只有当前线程带 Agent 运行时上下文才发起续写；trace 观察器回调跑在插件 SDK 分发线程上，没有上下文，**绝不能在该线程就地跑回合**，否则 agent.domain 的所有工具调用都会排队到远程调用超时。否则在下次模型请求前由 `消费增量输出` 作为一条 `[Tool output while running in the background]` user 消息附进上下文。core 子插件不能直接注册 trace 观察器（`agent_core.c` 的 `添加上下文观察器` 是硬拒绝），所以由聚合插件这一层转发。

### 执行模型约束（避免一个慢调用拖垮全站）

- **插件分发线程是同步的**：每个 runner 的 SDK 线程一次处理一条入站调用。工具插件、`agent.domain` 都必须假设"一条慢调用会占住本 runner"，不能在分发线程上做无界等待。
- **事件回调只做有界工作**：trace/hook 回调里不得做同步远程调用、跑回合或长时间持锁。所有广播 topic（hook/trace/lifecycle）环满时一视同仁：宿主复用原来的写判断 `if (尾-最小 < 环容量 && 空闲 >= 长度)`，每轮先判，通过就写；不通过才清掉最旧（推进落后订阅者的游标、回收），`continue` 回到同一个判断再判；清不动就丢弃本条并返回错误。不摘除、不失败停用插件，不新增共享字段；订阅者以自己的 `槽->游标` 为恢复点，落后就跳过。
- **控制面不排数据面**：设置页状态查询（`device_permissions`/`device_adb_status`/插件列表）用短超时。`device.access` 调前端/工具的状态查询通过 `设置插件调用超时`（3 秒/2 秒）限制，tools.device 被长工具占住时快速返回"不可用"，不占住设备访问插件的分发线程。App 侧 `nativeDeviceToolTimeout` 再兜一层（20 秒），设置页总开关始终可点。

主动查询：每次工具调用在全局 `输出目标表` 里有一条记录（`call_id`、工具名、状态、累积输出，上限 64 条，输出上限 256 KiB）。记录在投递时创建、任务完成时标记状态（保留供查询）、Agent 销毁时清理。`agent.react` 注册 `tool_output` 工具，模型可以随时按 call_id 或列出本会话全部调用，看到 `running/finished/error` 和已累积输出。自动推送和主动查询读的是同一份记录。

取消/重置/销毁：取消检查是原子量，工作线程里的长任务像前台一样轮询；重置递增运行代数丢弃过期结果；销毁先置取消并 join 工作线程，再释放状态。

工具输出用 `malloc`/`分配内存`，Agent 用 `释放工具输出` 释放。工具插件通过 `ag_tool_exec` 获取内核/配置/工作区/取消回调；Shell 等长任务轮询取消。

## 8. Provider / Session / Prompt 插件

- Provider 插件注册 `ag_provider_factory_fn`；调用方按传入配置的 `配置->提供者名称` 创建。
- Session 插件注册 `ag_session_factory_fn`；Agent 循环按传入配置的 `配置->会话名称` 创建。
- Prompt 插件注册有序提示段；Agent 循环调用 `生成提示文本` 取基础文本，再追加动态上下文。
- 这些都可由新插件替换；核心不 include 具体实现。

## 9. 安全边界

- 文件工具使用基础库 `agent/path_safety.h`：`解析路径` 做 realpath + 词法规范化；读写/遍历/搜引用 `安全打开路径`/`安全读取文件`/`安全原子写文件`，Linux 走 `openat2(RESOLVE_BENEATH)`，把校验和打开合成一步，消除 realpath→open 的 TOCTOU；不支持的平台回退到 `O_NOFOLLOW`。
- 写文件原子化：目标目录 fd 内 `openat` 临时文件 + `fsync` + `renameat` + 目录 `fsync`。
- 变更工具必须授权；只读工具明确标记。
- TLS 系统 CA 校验，SNI，TLS 1.2+；明文只允许本机/模拟器宿主。
- Shell 同 UID，不提供 root；它是能力，不是提权。
- 动态插件是受信原生代码，不是沙箱；Android 默认只加载 APK 能力插件。

## 10. 性能与可移植

- C23；热路径 SSE 行扫描使用 NEON/SSE2 汇编 + C fallback。
- HTTP/SSE 边读边解析，yyjson in-situ 解析。
- 插件注册/查找在启动阶段完成；运行期工具查找是小数组线性扫描（工具数量少）。
- Release O3+LTO；Android arm64/x86_64 均构建。
- 内核、插件、CLI 可在普通 Linux 编译；Android 只多平台 UI/IME 适配。

## 11. 命名

- 项目自有函数、结构体字段、参数、局部变量、静态函数一律使用中文标识符。
- 结构体类型名保留 `ag_`/`ui_` 前缀以便识别接口层次；枚举值、宏和 JSON 字段保留 ASCII。
- 必须保留 ASCII 的只有：`main`、`SDL_main`、动态插件入口 `ag_plugin_descriptor`、C 标准库/POSIX/SDL/mbedTLS/yyjson 等第三方 API。
- 工具名、Provider 名、事件名（如 `fs_read`、`tools/pre-execute`）是外部协议标识，保持 ASCII。

## 12. 新增能力的正确做法

### 新工具

1. 实现 `ag_plugin_v2`，在 `应用` 里 `添加上下文工具`。
2. 声明 `ag_tool_spec`（JSON Schema、只读、需要授权）。
3. 路径经 `agent/path_safety.h` 的 `解析路径`；输出有上限；长任务轮询取消。
4. 静态插件加入 `plugins/CMakeLists.txt` 和 `builtin/catalog.c`；动态插件导出 `ag_plugin_descriptor`。
5. 测试：正常、错误参数、越界路径、钩子、分配/释放。

### 新 Provider

实现工厂函数，`添加上下文提供者(上下文, "名称", 工厂, 错误)`；配置字段 `provider` 选择。

### 新 Agent 循环

实现 `ag_agent_factory_fn` + `ag_agent_ops`，`添加上下文代理循环(上下文, "名称", 工厂, 错误)`；配置字段 `agent_loop` 选择。

### 新 Session

实现 `ag_session_ops` + 工厂函数，`添加上下文会话工厂`；配置字段 `session` 选择。需要多会话 UI 时再实现 `ag_session_manager_ops`，用 `添加上下文会话管理器` 注册；文件布局、当前会话和标题元数据只能留在 Session 插件里。

### 新 Prompt 段

`添加上下文提示段(上下文, 名称, 顺序, 文本, 错误)`；不要改 Agent 循环的提示拼接逻辑。

## 13. 禁止事项

- 不要在 `agent_react.c` 里硬编码新的具体工具。
- 不要在 `core/` 里 include SDL/JNI/Android 或具体插件头。
- 不要绕过插件上下文直接向内核注册无所有者的资源。
- 不要在插件卸载后保留指向规格/状态的指针。
- 不要把插件 allocator 结果交给不同 free 路径。
- 不要新增第二套插件协议；先扩展 `ag_plugin_v2`/context 能力。
- 不要把新的设置项、聊天角色渲染、输入栏动作或授权提示继续堆进 `ui_draw.c`；这些必须走 `ui_plugin_v1`。
- 不要把新的 Android 界面功能继续堆进 `NativeAgentActivity`；新增 UI 表面应在 `frontend.android` 的 UI 组件目录中增加条目，Java 侧不得实现插件依赖解析、冲突判断或启停状态机。

## 14. 代码地图

| 关注点 | 位置 |
| --- | --- |
| 通用插件 ABI、context、插件数组、hooks | `../通用插件宿主/源码/包含/插件宿主/host.h`、`../通用插件宿主/源码/核心/`；可选来源在 `../通用插件宿主/源码/来源/` |
| 单调度线程命令队列 | `../通用插件宿主/源码/运行时/提交队列.c`、`../通用插件宿主/源码/运行时/命令队列.c` |
| 内核内存 | `../通用插件宿主/源码/内存/内存管理.c`、`../通用插件宿主/源码/内存/内核内存.c` |
| 内核 JSON | `../通用插件宿主/源码/来源/JSON值.c` |
| Agent 域 typed API | `core/include/agent/kernel.h`、`core/源码/agent_domain.c` |
| 通用 Agent 句柄 | `core/源码/agent_handle.c` |
| Provider/Session/Prompt 接口 | `core/include/agent/{provider,session,prompt,tools}.h` |
| HTTP/TLS/SSE | `support/源码/http.c`、`sse.c` |
| 能力插件 | `plugins/builtin/`（每个独立 `.so`） |
| 动态插件示例 | `plugins/example/echo.c` |
| 插件目录 | `plugins/builtin/catalog.c` |
| 组合根 | `plugin_host` / `agent_host_exec`（共用 `PLUGIN_HOST_SOURCES`）、fork 子进程加载进程插件 |
| UI 宿主 | `ui/ui_plugin.c` UI 域 facade + `plugins/ui/` slot 插件；`ui/backend_sdl/` 为休眠实现 |
| Android UI 组件 | `platform/android/frontend_android.c`（聚合插件内组件目录）、`AndroidUiHost.java` / `AndroidUiPlugin.java`、`AndroidUiPlugins.java`（17 个组件渲染类） |
| Android 适配 | `platform/android/`、`ui/backend_sdl/ui_android_insets.c` |
| 测试 | `tests/`（25 个 CTest：纯库/单模块测试 + `.so` 进程插件测试 + 宿主边界/ABI/唯一宿主检查；不再有静态插件集合或进程内插件执行路径） |
