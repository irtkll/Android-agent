# DSH 理念对照：一切皆插件

> 我们学习的是 DSH 的**理念**，不是复刻 Cordis 的实现。
>
> 要学：
>
> - 微内核：内核只做插件宿主、生命周期、扩展点、配置和安全边界。
> - 一切能力皆插件：工具、Provider、Agent 循环、Prompt、Session、UI 扩展、命令、MCP。
> - 注册是 effect：插件卸载时自动回收；组合由配置/加载器完成。
>
> 不照搬：Cordis 的 TypeScript Context/Fiber/Service API、YAML loader、npm bundle、HMR、Web Client slot 的具体实现。它们是 DSH 在 Node/Web 下的实现方式。
>
> 本地核对版本：DSH `0.2.0-rc.2`，`@deepseek-ai/cordis 4.0.4`。

## 1. DSH 的实际模型

### Cordis

- `Context`：依赖容器和插件作用域。
- `ctx.plugin()`：创建 Fiber，插件独立生命周期。
- `Service`：命名能力，注册到 context。
- `inject`：声明依赖；依赖不满足不启动。
- `ctx.effect()`、`ctx.on()`：注册资源，归当前 fiber，卸载回收。

### Loader / bundle / patch

- Loader entry：`id / name / config / group / disabled / inject`。
- include/group：嵌套插件树。
- bundle：npm 包声明 `dsh.bundle.patch`，patch 插入插件行。
- profile：bundle 列表 + 用户 `cordis.patch.yml`；按 id 覆盖行配置。
- plugin manager：安装/启用/禁用/卸载 bundle。

### 扩展点

- `ctx.tools.register/restrict/guard`；`tools/pre-execute/execute/post-execute/result`。
- `ctx.systemPrompt.section/variable`；`system-prompt/assemble`。
- `agent/pre-step`、`agent/request`、`agent/request-error`、`agent/turn-stopping` 等。
- UI slots：`ctx.slots.inject/register`。
- Session log 是唯一事实源，投影/缓存/重放从日志派生。

## 2. 当前 AndroidAgent 实现（v2）

内核：

- plugin host/context/effect
- capability registries：tools/providers/sessions/prompts/agent-loops/commands
- hooks（工具 pre/post/result + agent turn/step/request）
- 静态 module 注册 + 动态 `.so`
- HTTP/TLS/SSE、消息、配置、路径/取消原语

能力插件：

| 能力 | 插件 | 状态 |
| --- | --- | --- |
| Agent 域 | `agent.domain` | 已插件化；通过 `agent.domain` 接口和 `ag_agent_domain` 句柄调用 |
| Agent 配置 | `agent.config` | 已插件化；进程配置服务通过 `agent.config` 接口暴露 |
| 工具 | `tools.fs` / `shell` / `time` | 已插件化 |
| Provider | `provider.openai` / `provider.anthropic` | 已插件化 |
| Agent 循环 | `agent.react` | 已插件化 |
| Prompt | `prompt.default` | 已插件化 |
| Session | `session.memory` / `session.jsonl` | 已插件化；JSONL 同时提供会话管理器 |
| Hook | 任意插件 `添加上下文钩子` | 工具 hook + Agent hook |
| Checkpoint | `checkpoints` | 检查点/回滚/分支；工作区 + 会话 |
| Observability | `observe` | 文件 trace、inotify、子进程 stdout/stderr |
| UI 扩展 | — | UI 宿主 + 设置/聊天/输入动作/授权提示 slot，SDL 后端也由插件提供 |
| Command/Skill/MCP | — | Command/Skill/MCP 均已实现（MCP 支持 stdio/HTTP/SSE） |

与 DSH 的关键差异：

| 能力 | DSH | 当前 |
| --- | --- | --- |
| 依赖注入 | Cordis Service + inject | 简化 inject capability 检查 |
| 生命周期 | Fiber/effect，细粒度 update | 通用插件宿主 + Agent/UI 域，启动装配 + 配置热更新 + 运行期卸载/重载 |
| 配置 | Config schema + loader patch/bundle | manifest/profile/include/patch 和 SHA-256 插件目录已实现 |
| 工具 pipeline | pre/guards/execute/post/result + restrict/guard | pre/post/result hook；restrict/guard 未做 |
| Prompt | section/variable/waterfall | section + 动态上下文 |
| Agent hooks | pre-step/request/error/turn-stopping | pre-step/request/request-error/turn-end 已实现 |
| UI | Host/Client 插件 + slots | UI 宿主 + 设置/聊天/输入动作/授权提示/授权面板/字体后端 slot |
| Session | append-only log + 投影 | JSONL append-only + 投影/压缩/分叉/检查点；ULID 等更完整日志模型未做 |
| 动态安装 | bundle/profile/plugin manager | Agent/UI `.so` loader 已实现；Android 由 App `fork/exec` 宿主子进程并通过 IPC 驱动 |
| 热更新 | loader/HMR | 设置实时热更新；Agent/UI 插件卸载/重载已实现（有活动使用或 Agent 时拒绝） |
| 工作区写入策略 | sandbox mode + approval preset；fs 围栏 + 子进程 OS 沙箱 | `workspace` 工作模式：只暴露 fs_* 和只读工具；Android 无 OS 沙箱，Shell/MCP fail-closed |
| 推理强度 | 模型能力，在模型选择器中选择；设置页不编辑 | 模型档案保存，输入栏思考控制选择；设置页已移除 |

### DSH workspace-write 的实现

DSH 0.2.0-rc.2 没有单一的“禁用终端”开关，而是把写入策略拆成 sandbox mode 与 approval policy，再用 permission preset 组合：

- `dsh-sandbox` 定义 `read-only` / `workspace-write` / `danger-full-access`，策略逐调用传递，后端不可用时返回 `SANDBOX_UNAVAILABLE`，绝不无隔离放行。
- `dsh-fs-sandbox` 在进程内对 `write`/`edit` 的目标做规范化，`workspace-write` 只允许工作区根和平台临时目录；读取不受限制。
- `dsh-bash-sandbox` 把每条 Bash 命令交给 OS 沙箱：Linux 优先 bubblewrap（只读 bind 根文件系统、bind 工作区、tmpfs `/tmp`），其次 Landlock；macOS 用 Seatbelt；Windows 用 ACL restricted-token。被拒绝的命令返回结构化拒绝标记和一次性升权提示。
- 权限 preset 默认把 `workspace-write` 与 `ask` 绑定，`danger-full-access` 与 `never` 绑定；用户可以切换 preset，而不是分别切换“终端开关”。

当前 AndroidAgent 的 `workspace` 模式只实现第一部分的安全子集：fs 工具本来就有工作区路径边界，因此只暴露只读工具和 `fs_*`；Shell/MCP 能绕过该边界，所以在该模式下隐藏/拒绝。Android 没有可用的 OS 沙箱，不能安全地“允许 Shell 但限制写入”，因此选择 fail-closed。Linux 若要支持 DSH 式 workspace-write Shell，需要补 Landlock/bubblewrap 执行器和逐调用策略/升权流程。

### 推理强度

DSH 的设置页模型编辑刻意没有 reasoning-effort 控件：effort 是具体模型的能力，模型选择器/输入栏提供该模型公布的档位，设置页只编辑 provider、地址、模型和凭据。当前 AndroidAgent 已移除设置页的思考强度控件，保留输入栏思考控制与模型档案中的保存值。

## 3. C 版设计取舍

- 不引入 JS 运行时；插件是 C ABI。
- 用 context/effect 模拟 Cordis 的 owner/Disposable，但不做完整 Fiber update。
- 配置使用 JSON，不引入 YAML/Schemastery。
- 插件能力通过显式注册函数，而不是 JS 装饰器/声明合并。
- 动态插件依赖 host 导出符号；Android 工作区动态插件通过 `.verified/` + `.so.sig` 校验。
- UI 是宿主应用；`ui_plugin_v1` 已实现设置分组、聊天渲染、输入栏动作、授权提示、完整授权面板和字体提供者 slot，`ui_backend_v1` 把窗口/事件循环/IME/滚动/编辑也插件化。

## 4. 已完成的迁移

1. 早期只返回工具的插件协议 → `ag_plugin_v2`（应用 + 上下文）。
2. 工具注册表 → 内核工具能力。
3. OpenAI Provider 从 core 移到 `provider.openai`，并新增 `provider.anthropic`。
4. Agent 循环从 core 移到 `agent.react`。
5. System prompt 从硬编码字符串 → `prompt.default` sections。
6. 消息存储 → `session.memory` / `session.jsonl`。
7. UI/CLI 组合根只创建插件运行时/加载插件/创建代理，不再持有注册表/Provider。
8. JSONL append-only 会话 + 加载投影 + 自动/手动压缩 + 分叉。
9. Command、Checkpoint、Skill、MCP 插件；检查点回滚工作区和会话。
10. UI 宿主 slot 化，SDL 窗口/事件/IME/滚动/编辑由 `ui.sdl_backend` 插件提供。
11. 多模型档案（Provider/地址/模型/Key/窗口）保存与切换；上下文七类 token 用量和 tok/s 由 Provider usage + 插件侧估算提供。
12. 宿主插件按 `--config` 的 `plugins[]` / `disabled_plugins[]` 加载；设置页通过内核插件管理扩展点/CLI 运行中启停并写回配置。Android 宿主子进程只加载启用的外部模块，App 进程不包含能力实现；`ui.android.*` 是 `frontend.android` 的内部 UI 组件，不是插件。
13. 进程插件：宿主 fork 子进程，子进程不 exec，初始化共享 IPC 区后 `dlopen` 插件；每插件共享内存 SPSC 环 + 全局完成位图/可 poll 唤醒 pipe；生产零自旋、无 `futex_waitv`/epoll/socket/MPK 回退，宿主主循环批量泵完成位；manifest 插件全部进程化，runner 崩溃不影响 host。Android 插件清单改为单一 `assets/agent.plugins.json`，`agent_jni.c` 不再硬编码列表。

## 5. 剩余路线图

### A. Loader / bundle / patch

- manifest/profile/include/patch 和 SHA-256 插件目录已实现。
- 剩余：bundle 级安装/卸载管理；更完整的插件信任策略（当前为 SHA-256 + Android APK 签名证书）。

### B. Agent / tool pipeline

- `agent/turn-start`、`agent/pre-step`、`agent/request`、`agent/request-error`、`agent/turn-end` 已实现。
- 剩余：`agent/turn-stopping`、`tools/restrict`、`tools/guard`、工具超时/重试包装。

### C. Session log

- JSONL append-only log、投影、恢复、压缩、fork、检查点和命名分支已实现。
- 剩余：更严格的 ULID/事务日志、跨分支合并、外部 Session 后端。

### D. UI slots

- `settings.section`、`chat.message`、`composer.panel`、`composer.action`、`permission.note`、`permission.panel`、`font.provider`、动态 UI 已实现（`plugins/ui/`）。
- `ui_backend_v1` 已接管窗口/事件循环/IME/滚动/编辑。
- 剩余：更多 composer dock 位置、主题抽象、Android 动态 UI 插件安装签名校验。

### E. Command/Skill/MCP

- Command、Checkpoint、Skill 文件系统、MCP client 已实现。
- 剩余：MCP sampling/roots、MCP 工具级授权策略、Skill 依赖/版本管理。

## 6. 验收标准

- 新能力以插件形式加入，不改 `agent_react.c` 的具体工具分支。
- 插件卸载后无残留 tool/provider/session/prompt/hook。
- Linux CLI 与 Android APK 均可构建并跑完整回合。
- 公共 ABI 保持版本化；动态插件入口与第三方符号保留 ASCII，项目其余标识符中文。
