# 架构

> 核心设计原则见 [design.md](design.md)。DSH 理念对照见 [dsh-alignment.md](dsh-alignment.md)。

## 模块依赖

```text
third_party/plugin_host/  预编译通用插件宿主：SDK 头文件、静态库、plugin_host、libagent_host_exec.so
  ├── 源码/核心/ 运行时/ 内存/ 来源   直接编进可执行程序，不生成宿主库
  └── 源码/支撑/        宿主基础库：错误/缓冲/文件/路径/时间/trace/进程 IPC/SHA-256

support/                  Agent 专用基础库：HTTP/SSE/path_safety
core/                     Agent SDK 契约 + `agent.domain` 域实现 + 配置服务
  ├── include/agent/      公共契约（消息/配置/工具/会话/跨插件接口头）
  ├── src/agent_domain.c  只链接进 `agent.core` 聚合插件
  └── src/config_service.c 只链接进 `agent.core` 的配置子插件
plugins/                  能力插件模块（每个宿主插件一个 ag_plugin_descriptor）
  ├── libagent_plugin_core.so        agent.core 聚合插件：domain/config/workspace/
  │                                  prompt/session/provider/react/command/checkpoint/session.runtime
  ├── libagent_plugin_tools_{fs,time,ask_user,shell,device}.so
  ├── libagent_plugin_{jobs,skills,mcp,team,observe,sense,access,runtime_background}.so
  ├── libagent_plugin_frontend_{android,desktop}.so
  ├── agent.plugins.json             桌面产品插件 manifest
  └── example/                       外部动态插件示例

app/                      Android 打包；App 进程只做 Java UI + IPC 客户端
  ├── agentnative         JNI IPC 客户端：spawn/wait 宿主，长度前缀 JSON 帧
  └── agent_host_exec     fork/exec 的通用插件宿主（libagent_host_exec.so）
        ├── 16 个 libagent_plugin_*.so  能力/协议插件，只在宿主子进程加载
        └── libagent_plugin_frontend_android.so  Android IPC 协议与 UI 目录

ui/                       UI slot 宿主（ui_plugin.c）与插件的静态库；SDL/FreeType
                          目录 `ui/backend_sdl/` 目前是休眠实现，未编进产品可执行目标。
```

单向依赖：

- `support/` 是 Agent 专用基础库，不依赖 core、插件或 UI；core 和插件都可以链接。
- 通用插件宿主是独立闭源项目；AndroidAgent 只消费 `third_party/plugin_host/` 的预编译 SDK、`plugin_host`、`libagent_host_exec.so` 和 `plugin_host_testkit`，不再编译宿主源码，也不访问其源码目录。
- 预编译宿主的边界由宿主项目自身保证：只认识进程插件 ID、元数据、依赖/提供/平替和生命周期，不 include Agent 类型。
- `agent_sdk` 是 Agent SDK：消息、配置类型/纯函数、Agent 句柄、`agent.domain` 接口调用助手；它不包含域实现、配置服务或宿主实现。
- `agent_domain_impl` 和 `agent_config_service` 只链接进 `agent.core` 聚合插件；其他能力插件只链接 `agent_sdk`/`agent_plugin_sdk`。
- 产品 manifest 当前是 16 个宿主插件：`agent.core` 聚合 domain/config/workspace/prompt/session/provider/react/command/checkpoint/session.runtime，其余 tools/jobs/skills/mcp/agent.team/observe/device.sense/device.access/runtime.background 与 frontend 各自独立 `.so`。`agent.core` 内部的子插件共享一个进程和上下文 shim，不单独启停。
- `app/agentnative` 只是 JNI IPC 客户端：命名 Unix socket + `fork/exec` 启动 `libagent_host_exec.so`，不链接 SDK 或能力插件；`agent_host_exec` 编译通用宿主源码并加载独立能力插件，`frontend.android` 插件自己连接 App 的 socket。
- 桌面 `plugin_host` 不链接任何能力实现，而是运行时加载 manifest 中的独立插件模块。
- 测试只有两种形态：纯库/单模块测试不链接宿主编排器；进程插件测试编译宿主进程管理源码、只通过 `.so` runner 加载插件。没有静态插件集合，也没有进程内插件执行路径。
- `ui/ui_plugin.c` 在本地适配 `ui_plugin_v1`，并直接维护设置/聊天/输入栏/授权/字体 slot 列表；它不把 UI 插件注册成宿主进程插件，也不依赖 SDL/FreeType。
- `app/` 只负责 Android 打包和 Java UI；`NativeAgentActivity` 是唯一 launcher，`AgentBridge` 是 IPC 客户端。

tools/agentcli/           CLI 组合根（当前未加入构建）
tools/mockserver/         测试服务端，不依赖 core
tests/                    纯库测试 + 进程插件测试；不链接静态插件集合
```

## 内核对象

```text
plugin_host
  ├── 进程插件条目  标识 → ELF 元数据/原始路径/配置/进程代理
  ├── 依赖/提供/平替 只使用插件 ID（或声明过的虚拟 ID）
  ├── 使用记录       (目标插件, 调用者插件) → 计数
  └── 生命周期/钩子/观察器/检查

Agent 适配层（每个插件进程内，含 agent.core）
  ├── ag_context/接口表/清理链/钩子表
  ├── 官方 plugin_host_sdk 的边视图和宿主回调
  └── 远端服务：agent.core 的域编解码和反向调用
```

运行时不再保存 Agent 配置：`agent.config` 插件把 `core/源码/config.c` 的进程配置服务注册成 `agent.config` 接口，能力插件通过 `取代理配置(调用者)` / `设置代理配置(调用者, ...)` 使用；组合根在启用插件前用 `设置进程配置` 写入启动配置。

宿主是单线程协程模型：内核不创建线程，管理/注册/启停通过协程串行执行；进程插件完成 pipe 和 CLI fd 由 `运行宿主` 统一 poll。插件进程内由官方 SDK 主循环加 `空闲` 回调泵依赖边；Agent 适配层的同步调用在 SDK 主线程上内联泵边，避免嵌套调用死锁。`ag_context` 不是宿主观影；上下文、接口表、清理链都在适配层或 `agent.core` 的子插件 shim 里。

`ag_context` 是 Agent 适配层的插件作用域：

- `agent.domain` 插件持有 Agent 工具/Provider/Session/Loop/Command/Prompt 的域注册表；能力插件依赖该插件，跨插件能力经 `agent.core` 依赖边和适配层接口表管理，UI slot 由 UI host 直接持有。
- Agent/UI 注册物挂在适配层上下文清理链上，卸载时自动回收。
- 每个插件有一张本地接口表，可注册多个 `(接口标识, 指针)` 表项；`调用插件接口` 先查本地接口，再按需求 ID 走依赖边到 `agent.core` 或其它提供者。
- 插件卸载：清理器逆序执行 → 移除所有者钩子/观察器 → 释放本地上下文；宿主随后广播生命周期并停止 runner。
- Android 宿主以 `frontend.android` 进程插件运行；SDL/UI slot host 只在本进程维护 slot。

## 插件加载

```text
注册进程插件(path.so)
  → 读取并校验 ELF 元数据（ID/依赖/提供/平替）
  → spawn plugin_host --plugin-runner；runner dlopen 插件
  → 官方 SDK 发送进程描述符、等待 ready
启用插件("tools.fs", 配置JSON, 错误)
  → 检查依赖/提供 ID：依赖方必须已经启用，不会自动启用停用插件
  → 检查平替冲突
  → 发送配置；插件 SDK 调用 Agent 描述符的 应用
  → 记录插件实例 + 来源 + 元数据
```

进程插件导出：

```c
AG_PLUGIN_METADATA_FULL(...)                        /* ag_plugin_metadata */
AG_PLUGIN_API int 插件客户端_运行(const ag_process_plugin_host *);
```

Agent 侧另有 CMake 生成的 `ag_plugin_descriptor()`，只在插件进程内给适配层读取 `ag_plugin_v2`，宿主不读取。

CLI 用 `--plugin path.so` 加载；Android 宿主通过生成的配置加载 APK 解压出的独立插件模块。

## 运行期卸载与热插拔

```text
卸载插件(标识, 错误)
  → 拒绝：目标插件有活动使用记录（定向调用/钩子/观察器）
  → 拒绝：剩余插件依赖的最后一个插件 ID/提供者会消失
  → 停止 runner；宿主广播 UNLOADED
  → agent.core 回收该插件 ID 注册的工具/Provider/...
  → 从插件表移除

重载插件(标识, 配置JSON, 错误)
  → 停用旧 runner（反向依赖/使用记录仍生效）
  → spawn 新 runner，用同一元数据按新配置重新应用
  → 校验所有插件依赖
  → 失败：移除新实例，恢复旧配置
```

调用方负责在卸载/重载前销毁 Agent，完成后重新 `创建代理`；内核不迁移运行中的 Agent。Android `frontend.android` 的组合根可以在运行时执行这一流程（管理调用只能从工作线程/CLI 进入），不需要重启宿主进程。UI slot 插件不再注册成宿主插件，`ui_plugin_host` 的 `卸载界面插件` / `重载界面插件` 直接运行本地适配器清理链并重建 slot 缓存。

`启用插件` / `停用插件` 是宿主控制流上的原子操作，插件对外只有 `已启用` / `已停用` 两个状态，没有可观察的中间状态。

- 启用：依赖/冲突检查通过后 spawn/唤醒 runner，发送配置并等待 SDK `应用`；应用失败停止 runner 并回滚到已停用。应用期间插件可以注册能力、调用依赖插件（如 `获取代理域`、`取代理配置`）。
- 停用：使用记录、反向依赖全部通过后停止 runner。从提交那一刻起插件不能再被依赖/接口解析到。

生命周期重入由使用记录统一拦截：`应用` 执行期持应用租约，每个清理回调执行期持清理租约，`停用` 的依赖检查期持验证租约；任何活动租约都会让 `停用/卸载/重载` 返回 `AG_ERR_BUSY`，已停用插件持有清理租约时 `启用` 也返回 `AG_ERR_BUSY`。插件保留注册信息，依赖方只能依赖已启用的插件，因此不会偷偷重新打开停用插件。`卸载插件` 才从注册表移除并停止同名子进程。

## 组合根

`manifest 加载` 注册当前能力插件：

```text
prompt.default
session.memory
session.jsonl
context.recall
tools.fs
tools.time
tools.ask_user
tools.shell
jobs
provider.openai
provider.anthropic
agent.react
command.core
checkpoints
observe
skills
mcp
agent.team
session.runtime
```

`按 manifest 启用` 按依赖顺序装载；`配置->禁用插件` 命中的条目会跳过：

```text
config → workspace → prompt → session(memory/jsonl) → tools(fs/time/shell)
      → provider(openai/anthropic) → agent-loop → command.core
      → checkpoints → observe → skills → mcp → agent.team → session.runtime
```

- `agent.config` 必须最先启用；它把 `core/源码/config.c` 的进程配置服务注册为 `agent.config` 接口。`agent.domain` 和所有依赖 Agent 域/工作区的能力插件都依赖它。

- `agent.react` 依赖 `workspace`；Agent 域（工具/Provider/Session/Prompt/Loop/Command）由 `agent_domain.c` 提供，不参与内核依赖解析。
- `session.runtime` 依赖 Agent 域已经就绪；它按会话创建 Agent/Worker，并注册 `session-runtime` 接口。
- `checkpoints` 依赖 `workspace`，注册检查点/分支命令并监听工具和 Agent 钩子。
- `observe` 依赖 `workspace`，订阅核心 trace 并启动工作区 inotify 监视；不使用 Agent 循环分支。
- Shell 插件未禁用时加载；`shell_run` 通过工具规格的 `启用` 回调按 `配置->工作模式` 暴露：`workspace` / `plan` 隐藏，`auto` / `full` / `confirm` 可用。

Android `创建代理运行时` / CLI 的流程：

```text
创建插件运行时
  → 设置进程配置（组合根写入启动配置）
  → manifest 加载
  → 按 manifest 启用（agent.config 第一个启用）
  → 可选动态插件
  → 创建代理
```

插件管理器状态是进程级唯一实例：`创建插件运行时` 只初始化该实例，再次创建返回 `AG_ERR_BUSY`，销毁由创建方负责一次。其余宿主 API（注册/启停/接口/事件/内省/调度泵）直接使用唯一实例，不接收也不暴露运行时句柄。

设置修改分两类：Key、模型、工作模式等字段通过 `设置代理配置` 原地热更新（旧字段延迟回收），Provider 下次请求读取新值，Agent 下一回合刷新工具列表和系统提示；`提供者名称` / `会话名称` / `代理循环名称` 需要重建 Agent，存在活动 Agent 时配置检查会拒绝，调用方必须先销毁 Agent，更新配置后再 `创建代理`。配置读写都走 `agent.config` 的 `agent.config` 接口；配置更新调用链持有的使用记录仍然有效（更新期间配置插件和调用方不能被卸载），但它是更新操作自身，不是需要稳定旧选择的外部消费者，因此不作为拒绝条件。Android JNI 的配置应用通过 `session.runtime` 的 `重建空闲` 丢弃空闲 Agent 后更新配置；新建/打开会话只切换活动会话槽，后台会话继续运行；回滚/切换分支重建当前会话 Agent；工作区通过 `更新工作区` 修改服务路径，fs/shell/session/checkpoint/MCP 走运行时上下文，observe 每工作区独立 watcher，不再依赖整插件重载。工作区由 `workspace` 注册为通用服务，内核不保存工作区。

模型配置是会话级而不是内核级：`session.runtime` 为每个槽从当前全局配置复制一份 `ag_config`，再应用该会话 `.model.json` 中的模型档案和思考强度覆盖；`创建代理带配置` / `创建提供者带配置` / `创建会话带配置` 把这份配置交给 ReAct、Provider 和 Session。不同会话的 Agent 各自持有自己的配置副本，因此并发运行时模型、Key、上下文窗口互不影响；全局 `profiles` 只是档案模板，`current_profile` 只作为新会话默认值。

## 一次 Agent 回合

```text
UI/CLI 运行代理
  → agent.react 的 运行（插件实现）
      → 展开用户文本中的 @path，追加上下文系统消息
      → 按工作模式过滤工具（plan 只读；workspace 只保留只读和 fs_* 工具，
        auto 开放工具并按删除操作确认，full 跳过授权，confirm 每次确认）
      → 追加用户消息到 Session 插件
      → 每一步：
          提示 = 提示段 + 运行期上下文 + 工作模式说明 + 工具列表 + AGENTS.md
          执行提供者请求（provider.openai / provider.anthropic 插件）
          → SSE 文本/推理事件
          → 助手消息（含工具调用）
          → 对每个工具调用：
              权限回调
              调用工具
                → tools/pre-execute 钩子
                → 工具插件执行函数
                → tools/post-execute / tools/result 钩子
              → 工具消息
          → 下一步
      → Session 保存完整消息
  → UI 事件队列渲染
```

`ag_agent` 只是通用句柄：

```c
struct ag_agent {
    const ag_agent_ops *操作;
    void *状态;
    void (*注销实例)(ag_agent *代理);
};
```

`运行/取消/重置/取消息/压缩/分叉/销毁` 转发给 Agent 循环插件。

## 工具管道

```text
调用工具(内核, 名称, 参数JSON, 执行, 输出, 错误)
  → 查找工具
  → 构造 ag_tool_hook_info
  → 发出 "tools/pre-execute"（钩子可拒绝）
  → 插件执行函数(用户, 参数JSON, 输出, 执行, 错误)
  → 发出 "tools/post-execute"
  → 发出 "tools/result"
```

- `执行` 提供内核、配置和取消回调。
- 输出所有权：插件 `malloc`/`分配内存`，调用方 `释放工具输出`。
- `tools/post-execute` 改写输出必须用 `设置工具输出(信息, 文本, 是错误)`；helper 负责释放旧文本，钩子不能直接 `free` 或赋值 `信息->输出->文本`。
- Agent 循环在调用前处理 `需要授权`/`只读` 权限。

## 工具展示

`ui/backend_sdl/ui_app.c` 把工具事件拆成两张卡片：

1. `聊天_工具`：命令卡片，显示完整命令/动作；命令摘要动态分配。超过 240 字节或 4 行时默认折叠，点击展开完整命令，再点收起。
2. `聊天_工具输出`：输出卡片，限制为约 6–8 行高度，像终端一样在卡片内部滚动；支持触摸拖动、鼠标拖动和滚轮，右侧绘制滚动条；超过 256 KiB 时明确显示截断字节数。失败输出使用错误色。

历史恢复按 `tool_call_id` 配对 Assistant 的工具调用和 Tool 结果，回滚/分支后仍保持“命令 → 输出”的顺序。详细规则见 [tool-presentation.md](tool-presentation.md)。

## 工作模式

`配置->工作模式` 由 `agent.react` 在每回合读取：

| 模式 | 工具/权限 | 提示 |
| --- | --- | --- |
| `auto` 自主 | 全部启用工具；默认全部放行，只有实际删除文件的操作授权 | 正常执行，删除文件前确认 |
| `workspace` 仅修改工作区 | 只读工具 + `fs_*`；Shell/MCP 不暴露 | 只改工作区文件，不运行 Shell/MCP |
| `full` 完全访问 | 全部启用工具；不弹授权 | 直接执行 |
| `plan` 计划 | 只读工具 | 先探索并输出实施计划，不改文件、不运行 Shell |
| `confirm` 确认 | 全部工具，每次调用都弹授权 | 每次工具调用前等待确认 |

工具列表在回合开始时刷新；模型如果仍然发起被禁用的工具，`执行工具` 会返回明确错误，不会真正执行。模型档案、思考强度、工作模式都在输入框下方的控制条直接切换；设置页编辑当前档案的 Provider、地址、模型、Key、上下文窗口，以及可禁用的能力插件列表，不再编辑思考强度。

## 上下文文件

用户文本中的 `@relative/path` 会被 `agent.react` 解析：路径经工作区边界校验，最多附加 4 个文件、单文件 64 KiB、总计 128 KiB，并以系统上下文消息写入会话；UI 只显示原始用户文本。该上下文会进入模型输入，但不会重复显示在聊天历史里。

## Provider 插件

Provider 插件按接口格式注册工厂：

- 能力插件按宿主 `--config` 的 `plugins[]` 顺序加载；`disabled_plugins[]` 中的标识会注册但保持停用。插件管理扩展点/CLI 可运行中启停并原子写回配置；`--config-json` 没有文件路径时只改运行时。
- `provider.openai`：注册 `openai` / `deepseek`，OpenAI Chat Completions 协议，HTTPS/SSE、tool_calls、reasoning；解析 `usage`（含 cached tokens）并回传 `ag_usage`。
- `provider.anthropic`：注册 `anthropic` / `claude`，Anthropic Messages 协议，thinking/text/tool_use 流式映射，`x-api-key` + `Authorization: Bearer` + `anthropic-version` 头；同时覆盖官方 Anthropic 与要求 Bearer 的兼容网关；解析 `message_start` / `message_delta` 的 usage。
- 两者都使用 `ag_config` 的提供者、基础地址、接口密钥、模型、证书包，不依赖 Agent 循环或工具实现。
- `ag_usage` 是 Provider → Agent → UI 的纯数据契约；分类估算在 `plugins/builtin/context_usage.c`，不在 `core/`。provider 回传输入/输出/缓存 token、缓存命中率和首 token/生成耗时，Agent 生成 `AG_EV_USAGE`，UI 显示上下文构成、缓存命中率和 tok/s。
- Provider 请求使用优化后的上下文视图：最近 3 条工具输出保持完整，更早的工具结果直接替换为省略标记，旧 assistant 的工具调用参数置为 `{}`；当前用户消息之前的旧 assistant thinking/signature 不再回传，当前回合工具循环内的 thinking 仍原样保留。完整消息仍保存在会话 JSONL，不影响历史查看。
- 模型档案保存在 `ag_config.profiles`；每个档案独立保存 Provider、地址、模型、Key、上下文窗口、最大输出和思考强度。顶层 `provider/base_url/model/api_key/context_window` 始终是当前档案的活动值。
- `reasoning_effort`：按模型能力取值，模型档案独立保存。档位选择与旧值归一只在 SDK 纯函数 `agent/reasoning.h` 中实现；Android 通过 `reasoning_options` 查询档位和别名映射，Java 不再维护 provider/model 判断表。DeepSeek 映射为 `none/low/high/max`：OpenAI 兼容 Provider 发送 `reasoning_effort`，Anthropic Messages Provider 发送 `thinking`（off disabled，其余 enabled）和 `output_config.effort`；Claude 的 `off/low/medium/high` 映射 `thinking` disabled 或 `thinking.budget_tokens`（1024/4096/8192）；GPT 推理模型使用 `minimal/low/medium/high`。旧 DeepSeek 的 `medium` 规范化为 `high`。Anthropic Messages 的 assistant 历史会把 `thinking` block 原样带回，并保存/回传流式 `signature`，否则 thinking 模式多轮请求会返回 400。
- 设置页“接口格式”选择对应 Provider 名称；切换后自动重建 Agent 句柄，JSONL 会话保留。

## Session 插件

`session.memory` 和 `session.jsonl`：

- 都注册 `ag_session_factory_fn`；由 `配置->会话名称` 选择。
- `session.memory` 只持有内存消息，适合测试/临时会话。
- `session.jsonl` 使用 `.agent/session.jsonl` 作为活动 append-only 日志，启动时完整加载投影；不设历史分页，避免分页拼接造成滚动位置跳变。
- 同一插件注册 `ag_session_manager_ops`：会话文件在 `.agent/sessions/`，当前会话指针在 `.current`，标题覆盖在 `*.meta.json`；旧 `.agent/session.jsonl` 启动时迁移。管理器目录跟随内核工作区动态解析，`当前会话路径` 优先使用线程运行时上下文中的会话路径。
- 支持 `同步`、`压缩`、`分叉`；配置 `context_window` 时按 token 预算自动压缩；自动压缩读取该会话所属 Agent 的配置副本（全局配置 + 会话模型档案），缓存命中面板通过 `nativeSessionModel` 读取同一个档案窗口。每个会话在 `<session>.model.json` 保存档案名和可选思考强度覆盖；窗口为 `0` 时不做自动压缩。
- 流式响应实时落盘：`agent.react` 每收到一个 text/reasoning 增量就追加一行到 `<session>.partial` 并 `fflush`；正常结束或同步会话后删除。进程在流式过程中被杀时，`session.jsonl` 加载会读取该草稿、恢复为带 `can_continue` 的 assistant 消息并写回会话，避免模型已生成内容丢失。
- `session.runtime` 为每个“工作区 + 会话”槽创建独立 Agent、Provider、Session 和 Worker；槽创建前设置插件层 `ag_runtime_context`（`_Thread_local`），fs/shell/skills/agent/provider/session/command/checkpoint 从上下文取工作区和会话文件。不同会话、同一或不同工作区可以并行运行；同一会话同时只允许一轮。
- Agent 循环只通过 `ag_session_ops` 访问，不依赖存储实现；UI/JNI 只通过 `ag_session_manager_ops` 做列表/切换/重命名/删除，`session.runtime` 通过 `ag_session_runtime_ops` 执行/取消回合并把事件带会话标识回传组合根。检查点通过管理器取活动会话路径。

## MCP 插件

`mcp` 不把远端工具注册到内核全局能力表，而是按“工作区 + 会话”保存服务器和工具，并注册可选的 `runtime-tools` 接口。Agent 循环刷新工具列表时，把当前 `ag_runtime_context` 对应的运行时工具合并进本 Agent 的列表；执行工具时先询问该接口是否拥有名称。`runtime-tools` 支持多提供者：`agent.team` 也注册同一接口，Agent 循环按会话依次询问 `agent.domain` 登记的提供者，因此 MCP 与团队工具可以共存，无需在 `agent.react` 中写死插件 ID。

- 每个会话独立读取本工作区的 `.agent/mcp.json`、启动独立的 stdio/HTTP 服务器和工具表；同名工具可以出现在不同会话。
- stdio 服务器进程登记到 `session-runtime` 的进程归属表，fanotify 可把其文件副作用归到会话。
- 执行前校验当前工作区/会话与工具登记键一致；直接绕过 Agent 的调用也拿不到别的会话服务器。
- MCP 工具名称保持 `mcp_<server>_<tool>`，但可见性由每个 Agent 的合并工具列表决定。

## 检查点与分支插件

`checkpoints` 不修改 Agent 循环，只通过公开扩展点工作：

- `agent/turn-start` 自动创建检查点（工作区快照 + 管理器返回的活动会话文件）；单文件 >8 MiB、总计 >64 MiB 或 >10000 文件时跳过/失败，不阻断回合，并跳过 `.git`、`node_modules`、`.gradle`、`.cache` 等目录。
- `tools/post-execute` 写 `.agent/checkpoints/journal.jsonl`，记录工具名、参数、拒绝状态、原因和结果。
- `/checkpoint`、`/rollback`、`/changes` 管理工作区和最新检查点。
- `/branch`、`/branches`、`/switch` 保存/恢复命名工作区分支。
- `/fork-checkpoint` 不走工作区快照：通过会话管理器 `从文件创建` 把检查点会话复制成 `.agent/sessions/` 下的新会话，写入标题并设为当前会话，再重建代理；工作区不变，原会话保留。
- 快照跳过 `.agent` 自身、符号链接和设备文件；名称拒绝 `..` 穿越。
- 回滚/切换/分叉后 UI 调用 `重建聊天与代理`，从恢复后的会话重新渲染聊天历史。

## Prompt 插件

`prompt.default`：

- `添加上下文提示段` 注册身份/规则。
- `生成提示文本` 按顺序/名称排序拼接。
- Agent 循环追加工作区/平台/时间/工具列表/AGENTS.md/自定义提示。
- 新插件可添加提示段，不需要改循环的拼接分支。

## Hook

当前通用事件：

| 事件 | 载荷 | 用途 |
| --- | --- | --- |
| `tools/pre-execute` | `ag_tool_hook_info` | 可设置 `拒绝`/`原因` |
| `tools/post-execute` | `ag_tool_hook_info` | 观察/修改输出 |
| `tools/result` | `ag_tool_hook_info` | 只读观察 |
| `agent/turn-start` | `ag_agent_hook_info` | 回合开始（检查点快照） |
| `agent/pre-step` | `ag_agent_hook_info` | 每步请求前 |
| `agent/request` | `ag_agent_hook_info` | 请求发出前 |
| `agent/request-error` | `ag_agent_hook_info` | 请求失败 |
| `agent/turn-end` | `ag_agent_hook_info` | 回合结束 |

钩子注册在插件上下文上，卸载自动移除。

## UI 宿主与 UI 插件

`ui/` 分成三层：`ui_backend.c` 只负责后端加载；`ui_plugin.c` 是 UI slot 宿主；`backend_sdl/` 是内置 SDL 后端插件，负责窗口/渲染器/输入/IME/安全区、聊天列表、输入栏、设置页 slot 渲染和授权弹窗。把 `运行代理` 放到工作线程，事件队列回到主线程。

UI 插件通过 `ui_plugin.h` 注册设置分组、聊天渲染器、输入栏面板/动作、授权提示、完整授权面板、字体提供者和动态 UI 插件。普通 UI 插件不依赖 SDL/FreeType/JNI；字体提供者作为平台字体后端使用 FreeType。整个 SDL 窗口/渲染器、事件循环/IME/文本换行/滚动/输入框编辑由 `ui.sdl_backend` 后端插件负责；UI slot 插件通过 `ui_draw_ops` 绘制消息、图片纹理、圆弧和授权面板，通过声明式设置项扩展设置页。启动层只加载后端并调用运行。当前 `plugins/ui/` 包含模型/插件/环境设置、聊天渲染器、添加上下文动作、总结动作、输入面板、附件预览、上下文用量环、风险提示、授权面板和 FreeType 字体后端。输入栏模型按钮打开档案列表，思考强度和模式按钮打开选项列表；模型档案的新建/删除在设置页“模型”分组。“添加上下文”打开系统文件选择器，图片生成缩略图，文本文件显示类型卡片；右下角小环显示窗口占用百分比，点击后才展开七类 token 占比、缓存命中率和 tok/s。设置页支持从任意行起手拖拽滚动，内容裁剪在标题下方，插件禁用列表在“插件”分组编辑并在重启后生效。UI 启动、回滚和分支切换后都会从 Session 消息列表重建聊天，工具卡片显示实际命令与结果。

聊天滚动位置保存在 `<workspace>/.agent/ui_state.json`，记录 float 像素偏移、`at_bottom` 和内容高度。启动时先重建聊天和布局，再应用保存偏移；不在底部时按像素恢复，在底部时恢复到底部。拖动结束立即保存，退出时再保存一次。

## Android 前端插件与 IPC

App 进程不再创建插件运行时。`AgentBridge.nativeInit` 通过 `dladdr` 找到 `libagentnative.so` 所在的原生库目录，从 APK `assets/agent.plugins.json` 复制出 `files/plugins.json`，据此生成宿主配置；App 在私有目录监听命名 Unix socket，`fork/exec` 同目录的 `libagent_host_exec.so`，`frontend.android` 启动后自己连接该 socket。宿主不继承、不传递 App fd。manifest 中所有插件都无条件 fork 子进程：子进程不 exec，初始化共享 IPC 区后 `dlopen` 插件；没有 `process` 字段，也没有 in-process 动态插件路径。宿主子进程和每个插件子进程都在 fork 后设置 `PR_SET_PDEATHSIG`（SIGKILL）；宿主正常关闭时 `关闭进程插件管理器` 也会杀掉剩余插件子进程。这样 App/宿主被强杀不会留下孤儿 `frontend.android` 去连接下一次启动的 UI socket。

协议是 4 字节大端长度 + UTF-8 JSON：

- App → 宿主：`{"id":N,"method":"init|send|history|plugins|...","params":{...}}`
- 宿主 → App：`{"id":N,"ok":true,"result":...}` 或 `{"id":N,"ok":false,"error":"..."}`
- 宿主 → App 事件：`{"event":"event","type":"turn_start|text|reasoning|tool_start|tool_end|usage|error|cancelled|done",...}`
- 同步回调：`{"event":"permission|ask_user","id":N,...}`，App 回 `{"reply":N,"result":...}`

`frontend.android` 在宿主工作线程里把请求翻译成 `agent.domain` / `agent.config` / `session.runtime` / `workspace` / `jobs` / `checkpoints` 接口调用；会话列表、历史 JSON 和检查点/分支列表分别走 session 管理器和 `checkpoints` 接口，前端不扫描会话或检查点目录。读线程只负责收帧和回包，因此工具授权、模型提问等待期间仍能处理取消与回包。事件、授权和提问请求从 Agent 工作线程直接写回 App。

Android UI 组件目录（17 个 `ui.android.*` 条目）在 `frontend.android` 里；它们是聚合宿主插件内部组件，不是独立插件，也不单独启停。`nativeInit` 拿到 `ui_components` 结果后通过 JNI 调用 `AndroidUiHost.register(id, class, slot)`。`AndroidUiHost` 只实例化 Java 渲染器；渲染类集中在 `AndroidUiPlugins.java`，`NativeAgentActivity` 只保留 activity 生命周期和 `top/content/bottom/overlay` 槽。

## 可观测性

`../通用插件宿主/源码/支撑/include/插件宿主/trace.h` 只提供轻量事件产生和单一接收器：`记录跟踪` 把事件交给内核设置的 sink，由内核按插件上下文分发观察器。文件 API 在 `文件读取`、`原子写文件` 内埋点；Shell 和 MCP 子进程发出进程开始、stdout/stderr、退出事件；UI 工作线程发出线程开始/结束事件。进程插件的 trace 转发开关在共享控制块里由宿主写，插件客户端 sink 只读；宿主自身 trace 通过效果模块的外发回调编码后广播给进程观察者。

`observe` 按工作区维护独立的观察状态和 `.agent/observability/events.jsonl`。Linux 优先使用 fanotify（通过 syscall，避免 NDK 缺符号），按 `/proc/<pid>/stat` 的父进程/进程组链把 PID 归到会话；Shell 和 MCP stdio 服务器在 `session-runtime` 的进程表登记根 PID。fs 工具的 `file.read/write` trace 直接携带当前线程运行时的 `workspace/session`，写操作由 trace 回调生成带归属的 diff，不依赖监听器猜归属。普通 Linux 用户无 `CAP_SYS_ADMIN`、或 Android 的 seccomp 禁止 `fanotify_init` 时，回退 inotify：插件为每个目录单独加 watch，新目录先加 watch 再扫描；事件只带 `workspace`，`session=null`，不会把外部/Shell 副作用强行算给前台会话。每 5 秒做一次全量对账，补 `max_user_watches` 不足或 `IN_Q_OVERFLOW` 的漏事件。`filesystem/changed` 是唯一文件变更事件，JNI/SDL 都消费 `agent/events.h` 的 `ag_fs_change_event` 并按工作区/会话过滤。

## Android 适配

- `platform/android/agent_jni.c`：App 侧 IPC 客户端；启动/停止宿主、请求/响应匹配、事件队列、授权/提问回调线程。
- `platform/android/frontend_android.c`：宿主侧 `frontend.android` 插件；会话/配置/插件面板/命令/作业/工作区/UI 目录和 JSON 帧协议。
- `app/CMakeLists.txt`：`agentnative` 只编 JNI 客户端；`agent_host_exec` 用桩目标占位后由 POST_BUILD 覆盖为 `third_party/plugin_host/android/<abi>/libagent_host_exec.so`，二者都不链接能力实现。
- `AndroidUiHost.java` / `AndroidUiPlugin.java` / `AndroidUiPlugins.java`：按宿主返回的启用 UI 目录创建 Toolbar、聊天、输入栏、用量环和各个面板。
- Android 构建不包含 SDL、`SDLActivity` 或 `libmain.so`；SDL UI 后端只在 Linux 桌面构建（`AGENT_BUILD_UI=ON`）中使用。

## 安全

1. 文件工具 realpath + 词法边界；阻止 `..` 和符号链接逃逸。
2. 写文件临时文件 + fsync + rename。
3. 变更工具授权；无权限回调默认拒绝。
4. TLS 系统 CA + SNI + TLS1.2+；明文仅本机/模拟器宿主。
5. Shell 同 UID，不 root。
6. 插件是受信原生代码；动态插件不是沙箱。

## 测试

- `agent_test_util`：UTF-8、路径、汇编扫描。
- `agent_test_config`：配置读写。
- `agent_test_sse`：分片 SSE。
- `agent_test_http`：chunked/HTTP/错误响应。
- `agent_test_openai`：OpenAI 兼容 Provider + SSE tool_calls 拼接。
- `agent_test_anthropic`：Anthropic Messages SSE、thinking、tool_use/tool_result 映射和 usage。
- `agent_test_usage`：UTF-8 token 估算、七类上下文构成和归一化。
- `agent_test_plugin_disable`：禁用内置工具插件后内核工具表不再出现该能力。
- `agent_test_agent`：内核 + 模拟 Provider 插件 + 测试工具插件 + ReAct 循环。
- `agent_test_kernel`：依赖、loader、上下文清理、工具钩子拒绝。
- `agent_test_kernel_manager`：新内核注册/启用、依赖已启用检查、`提供`/`平替` 解析、平替冲突、停用保护、配置传递和冲突枚举。
- `agent_test_plugin_store`：插件目录边界、SHA-256、`.verified` 副本和已验证副本复用。
- `agent_test_plugin_metadata`：ELF 固定元数据读取、无元数据/损坏文件拒绝。
- `agent_test_host_config`：配置解析/写回、`disabled_plugins` 唯一表示、`plugin_dirs` 不重复展开。
- `agent_test_checkpoints`：检查点快照/回滚/分支/日志和路径穿越拒绝。
- `agent_test_observe`：文件读写 trace、Shell 子进程 stdout/stderr 和进程生命周期。
- `agent_test_process_plugin`：进程插件管理、工具 RPC、会话管理 CRUD、检查点接口和崩溃隔离。
- `agent_test_jobs_regression`：后台任务启动/状态/输出/终止。
- `agent_test_diff`：unified diff 生成、未修改和新增文件。
- `agent_test_ui_diff`：diff 展示文本和字符级高亮范围。
- `agent_test_ui_plugin`：UI 设置分组、聊天渲染器、输入动作、授权提示/面板、字体/输入面板注册和配置热更新。
- `agent_test_https_live`：真实 HTTPS（手动运行）。
