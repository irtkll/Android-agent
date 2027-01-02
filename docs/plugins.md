# 插件开发

> UI 设置分组插件的 ABI 与示例见 [ui-plugins.md](ui-plugins.md)。

> 先读 [design.md](design.md) 和 [architecture.md](architecture.md)。2026-11-17 起宿主插件 ABI 是官方 `ag_plugin_metadata` + `插件客户端_运行`，由 `third_party/plugin_host/` 的 `libplugin_host_sdk.a` 实现；`AG_PLUGIN_ABI_VERSION` 在宿主 `abi.h`（当前 47）。`ag_plugin_v2` 只是 Agent 进程内描述符，不再是宿主 ABI。通用插件宿主是独立闭源项目，本仓库只消费 `third_party/plugin_host/` 的预编译产物（`plugin_host`、SDK 静态库和 Android `libagent_host_exec.so`）；能力插件各自是独立 `.so`，由 manifest 加载；宿主通过 `plugin_host --plugin-runner` 启动独立 runner，在 runner 中加载插件。

## 插件描述符

```c
typedef struct ag_plugin_v2 {
    uint32_t ABI版本;                 /* AG_PLUGIN_ABI_VERSION */
    const char *标识;                 /* 全局唯一，如 "example.echo" */
    const char *名称;
    const char *版本;
    const char *描述;
    bool 订阅跟踪;                    /* 应用成功后订阅宿主 trace 广播 */
    const char *配置模式JSON;         /* 可选 */
    const char *const *依赖;          /* 插件 ID，NULL 结尾 */
    const char *const *可选依赖;      /* 可缺省的插件 ID，NULL 结尾 */
    const char *const *提供;          /* 本插件可满足的插件 ID，NULL 结尾 */
    const char *const *平替;          /* 本插件可替代的插件 ID；与原插件互斥，NULL 结尾 */
    void *用户;                       /* 宿主不解释；domain 适配器使用 */
    int (*应用)(ag_context 上下文, const char *配置JSON, ag_error *错误);
} ag_plugin_v2;
```

- `依赖`：启用前按需求插件 ID 检查：已启用且 ID 精确匹配的插件，或任意已启用的 `提供` / `平替` 插件。需求插件本身未注册/未启用不影响替代解析；三者都没有时启用失败，不会自动启用停用插件。
- `可选依赖`：可以缺省的插件 ID；缺失不阻止启用，但接口可用时才能取。适用于 jobs、MCP runtime-tools、context-archive、session-runtime、host 等可选能力。
- `提供`：本插件可以替代/满足的插件 ID；依赖解析可以用它替代，不产生冲突（例如一个实现同时提供 `example.storage` 和 `example.storage.v2`）。
- `平替`：本插件可以替代的插件 ID；与原插件互斥，同时启用返回 `AG_ERR_CONFLICT`；原插件未启用时，依赖解析和 `调用插件接口` 都可以落到它。
- `订阅跟踪`：为 true 时，官方插件 SDK 在应用成功后、主循环启动时自动发送 `observer.add`；插件仍需在 `应用` 中调用 `添加上下文观察器` 注册本地回调。不要在应用回调里同步订阅 trace，否则可能在主循环就绪前灌满环形广播。
- 内核不验证插件内部工具有没有注册成功，也不理解“能力名”；插件内部接口通过 `添加上下文接口` 注册到插件接口表，一个插件可注册多个表项；`调用插件接口` 只允许已声明需求插件 ID 依赖的插件调用（自调用除外），实际提供者由内核按 exact → `提供` → `平替` 解析。

### 插件接口

插件可以在 `应用` 中注册多个接口表项：

```c
static int 示例应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    (void)配置JSON;
    return 添加上下文接口(上下文, "example.ops", &示例操作, 错误);
}
```

消费方必须同时满足：

1. 在描述符的 `依赖` 或 `可选依赖` 里写需求插件 ID；实际提供者由内核按 exact → `提供` → `平替` 解析；
2. 自己是插件上下文；组合根不是插件上下文，必须包装成 `builtin.host.*` 插件；
3. 用 `调用插件接口(调用者上下文, 需求插件ID, "example.ops", 回调, 用户, 错误)` 在回调内使用表项；回调返回后表项指针失效。

内核只保存 `(接口标识, const void *)`，不解析类型；同一插件可以注册多个表项，依赖和使用记录都按插件 ID 计算。接口表项必须在 `应用` 中注册；插件启用后接口表固定，不能再添加。

需要内核记录调用时长的路径使用 `调用插件接口`：

```c
int 调用插件接口(ag_context 调用者,
                  const char *需求ID, const char *接口标识,
                  ag_plugin_interface_call_fn 调用, void *用户,
                  ag_error *错误);
```

内核解析提供者、记使用、执行回调、退出使用；回调返回后不要继续保存接口指针。`workspace`、`jobs`、`session-runtime`、`runtime-tools`、`context-archive`、`user-input` 全部通过该接口访问；裸指针 `取插件接口` 已删除。

动态插件导出：

```c
const ag_plugin_v2 *ag_plugin_descriptor(void);
```

`注册插件` 会深拷贝描述符里的名称、版本、描述、`配置模式JSON` 和依赖/可选依赖/提供/平替数组；注册返回后，调用方可以释放原描述符和其中的字符串（动态插件仍由内核在卸载时 `dlclose`）。

`应用` 中注册的一切都归属于传入的 `ag_context`。插件卸载时：

1. 逆序执行 `添加上下文清理` 注册的清理器（观察器、后台线程、子进程都在这里回收）。
2. 移除所有者为该上下文的工具、Provider、Session、会话管理器、提示段、Agent 循环、命令、服务和钩子。
3. 释放上下文；动态插件再 `dlclose`。

清理阶段会设置 teardown 栅栏：`添加上下文清理` / `钩子` / `观察器` / `检查` / `接口` 返回 `AG_ERR_BUSY`。清理器只应回收已有资源，不应再注册新资源，否则会造成清理链或观察器悬空。

因此不要保存已注册规格/状态到上下文之外，也不要在 `应用` 返回后继续使用临时缓冲。

## 通用宿主与领域

0.4.3 起内核不再保存能力表。2026-11-17 起宿主只管理进程插件：`../通用插件宿主/源码/核心/` 保存进程插件数组、插件 ID、依赖/提供/平替、生命周期、使用记录、钩子和检查；插件接口表、`ag_context`、清理链在 Agent 适配层（`sdk/plugin_client`）和 `agent.core` 进程内。

- `agent.config` 插件把 `core/src/config_service.c` 的进程配置服务注册为 `agent.config` 接口。能力插件通过 `取代理配置(调用者)` / `设置代理配置(调用者, ...)` 读写，调用者必须在 `依赖` 中声明 `agent.config`；组合根在启用插件后用宿主插件上下文写入启动配置。进程配置的所有权操作 `ag_host_config_ops` 由 `agent/config_service.h` 定义，通用宿主不认识 Agent 配置。
- `agent.domain` 插件注册 `agent.domain` 接口，接口表包含工具/Provider/Session/Prompt/Loop/Command 的注册与查询操作；注册物仍挂在所有者插件上下文上。能力插件在应用时 `获取代理域(上下文)` 得到 `ag_agent_domain` 句柄，之后通过 `添加上下文工具(域, ...)` / `创建代理(域, ...)` 等入口调用；句柄只保存调用者上下文，每次操作都走 `调用插件接口`。
- TLS、HTTP、Provider 和工具失败等应用错误码定义在 `agent/error.h`（`AGENT_ERR_*`），不占用宿主的 `ag_status` 命名空间；宿主只保留平台无关错误。
- Agent 域钩子事件 `filesystem/changed` / `filesystem/restored` 及 `ag_fs_change_event` / `ag_restore_event` 定义在 `agent/events.h`；宿主只定义插件生命周期事件和 trace。
- `../通用插件宿主/源码/核心/` 维护进程插件数组、插件 ID 表和生命周期；`../通用插件宿主/源码/来源/` 提供清单/目录校验等插件来源；跨插件能力走 `agent.core` 依赖边，Agent 适配层提供 `添加上下文接口` / `调用插件接口` 语义。
- `ui/ui_plugin.c` 由 UI host 直接维护 slot：`ui.settings`、`ui.chat`、`ui.composer.action`、`ui.composer.panel`、`ui.permission.note`、`ui.permission.panel`、`ui.font`；插件上下文清理时按 owner 移除，字体 provider 调用销毁回调。
- 宿主的卸载/使用记录/检查机制仍通用；Agent 和 UI 共用插件 ID 的加载、启停、清理和热插拔语义。

## 能力注册

### 工具

```c
typedef int (*ag_tool_execute_fn)(void *用户, const char *参数JSON,
                                  ag_tool_output *输出,
                                  const ag_tool_exec *执行,
                                  ag_error *错误);

int 添加上下文工具(ag_context 上下文, const ag_tool_spec *规格,
                   ag_tool_execute_fn 执行函数, void *用户, ag_error *错误);
```

`ag_tool_exec` 提供内核、配置和取消回调；工作区通过 `workspace` 注册的 `workspace` 服务获取（`内置工作区(执行->内核)`），不要从 `ag_config` 取。工具可以自己注册多个工具；不要依赖 `tool_name` 分派，每个工具一个执行回调更清晰。

示例：

```c
static int 回声工具执行(void *状态, const char *参数, ag_tool_output *输出,
                        const ag_tool_exec *执行, ag_error *错误)
{
    /* 解析参数，分配 输出->文本 = 复制文本(...) */
    return AG_OK;
}

static int 回声插件应用(ag_context 上下文, const char *配置JSON, ag_error *错误)
{
    return 添加上下文工具(上下文, &回声工具, 回声工具执行, NULL, 错误);
}
```

`ag_tool_spec`：

```c
typedef struct ag_tool_spec {
    const char *名称;              /* 模型可见，建议 snake_case */
    const char *描述;
    const char *参数JSON;          /* JSON Schema */
    bool 只读;
    bool 需要授权;
    bool (*启用)(const ag_config *配置); /* 可选；false 时不暴露给模型 */
    bool 已禁用;                   /* 跨进程规格由所有者按配置求值后置位 */
    bool 工作区工具;               /* 路径由 workspace 解析，可在工作区模式暴露 */
    bool 可附加媒体;               /* 输出可带 attach/path，作为视觉上下文 */
    bool 破坏性;                   /* 可能删除文件；自主模式仅在实际删除时确认 */
} ag_tool_spec;
```

权限由 Agent 循环执行：`只读` 自动允许；`需要授权` 只在 confirm 模式走权限回调；`full` 模式跳过所有授权；`auto` 模式默认全部放行，只有**本次调用确实会删除文件**才要求确认——`shell_run` / `device_shell` 检查 `command` 是否包含 `rm`/`rmdir`/`unlink`/`shred`/`find -delete` 等删除命令，`pkg` 检查 `remove`/`clean`/`-R`/`-c`，其他声明了 `破坏性` 的工具按工具名中的 delete/remove/drop/clear 等词判断。普通写文件、运行命令、浏览器操作、MCP 读写不会弹授权。`启用` 返回 false 时，内核的 `工具已启用` 返回 false，Agent 不会把该工具放进系统提示和请求的工具模式。Shell 插件用它按 `工作模式` 隐藏 `shell_run`（`workspace` / `plan` 不暴露）。

### Provider

```c
typedef ag_provider *(*ag_provider_factory_fn)(const ag_config *配置,
                                               ag_error *错误);
int 添加上下文提供者(ag_context 上下文, const char *名称,
                     ag_provider_factory_fn 工厂, ag_error *错误);
```

Provider 插件注册一个工厂名称；Agent 循环按 `配置->提供者名称` 创建。内置实现：`provider.openai`（OpenAI 兼容/DeepSeek）和 `provider.anthropic`（Anthropic Messages）。Provider 实现 `ag_provider` 的 `完成/销毁`：

```c
typedef struct ag_provider {
    uint32_t ABI版本;
    void *状态;
    int (*完成)(void *状态, const ag_message_list *消息列表,
                const ag_tool_spec *工具列表, size_t 工具数量,
                const ag_stream_sink *接收器, ag_message **助手,
                ag_error *错误);
    void (*销毁)(void *状态);
} ag_provider;
```

`ag_stream_sink` 增加 `用量回调(用户, const ag_usage *)`（Provider ABI 4）。Provider 解析上游 `usage`，报告输入/输出/缓存 token、首 token 时间和生成耗时；`ag_usage` 只是 `core` 中的数据契约，七类 token 估算由 `builtin` 的 `context_usage.c` 完成，`core/` 不包含估算逻辑。模型档案保存在 `ag_config.profiles`，Provider 只读取当前活动配置。用户消息的 `ag_attachment` 由 Provider 从 `workspace` 服务取工作区文件并编码 Base64：Anthropic 使用 `image/base64` block，OpenAI 使用 `image_url` data URL；附件不进入 system 文本上下文。

### Session

```c
typedef ag_session *(*ag_session_factory_fn)(const ag_config *配置,
                                             ag_error *错误);
int 添加上下文会话工厂(ag_context 上下文, const char *名称,
                       ag_session_factory_fn 工厂, ag_error *错误);
```

Session 实现 `ag_session_ops`：

```c
ag_message_list *(*消息列表)(void *状态);
void (*重置)(void *状态);
void (*同步)(void *状态);
int (*压缩)(void *状态, ag_error *错误);
int (*分叉)(void *状态, const char *名称, char *输出, size_t 容量,
           ag_error *错误);
void (*销毁)(void *状态);
```

Agent 循环按 `配置->会话名称` 创建；会话消息由 Session 插件持有。`session.jsonl` 通过这些操作实现追加日志、压缩和分支文件。`ag_message` 可携带该 Provider 步骤的 `ag_usage`（`用量/有用量`），工具结果消息还携带 `工具耗时毫秒/工具错误`；JSONL Session 负责把 `usage`、`tool_ms`、`tool_error` 写入和恢复到会话行，回滚与分支文件因此会自然带上每轮轨迹数据。

Session 插件还可以注册会话管理器，供 UI/JNI 和检查点插件做生命周期操作，不需要它们认识文件格式：

```c
typedef struct ag_session_manager_ops {
    int (*列出)(void *, ag_session_info **, size_t *, ag_error *);
    int (*列出目录)(void *, const char *目录,
                    ag_session_info **, size_t *, ag_error *);
    void (*释放列表)(void *, ag_session_info *, size_t);
    int (*创建)(void *, char *标识, size_t 容量, ag_error *);
    int (*打开)(void *, const char *标识, ag_error *);
    int (*删除)(void *, const char *标识, ag_error *);
    int (*重命名)(void *, const char *标识, const char *标题, ag_error *);
    int (*当前)(void *, ag_session_info *, ag_error *);
    int (*当前会话路径)(void *, char *路径, size_t 容量, ag_error *);
    int (*截断最后一轮)(void *, const char *跳过内容, ag_error *);
} ag_session_manager_ops;

int 添加上下文会话管理器(ag_context 上下文, const char *名称,
                          const ag_session_manager_ops *, void *, ag_error *);
ag_session_manager *查找会话管理器(ag_agent_domain *域);
```

`session.jsonl` 实现 `jsonl` 管理器：会话文件在 `.agent/sessions/`，当前会话指针在 `.current`，标题覆盖在 `*.meta.json`，旧 `.agent/session.jsonl` 自动迁移。`创建/打开/删除/截断` 会替换活动会话文件，调用方必须重建 Agent 才能重新加载消息；`从文件创建` 用于 `fork-checkpoint`，复制检查点会话到新会话、写标题并切换 `.current`，不改工作区；`重命名` 只写元数据。`列出目录` 是只读编目，不创建目录、不切换当前会话；`历史JSON` 由 Session 插件解析 JSONL、流式记录和 `.partial`，UI 只消费 `{"messages":[...]}`，不再直接读会话文件。检查点插件通过 `当前会话路径` 取活动文件，不再硬编码 `.agent/session.jsonl`。检查点列表通过 `checkpoints` 插件接口（`列出`/`释放列表`）查询，前端不扫描 `.agent/checkpoints` 或 `.agent/branches`。并发运行时下，`当前会话路径` 优先返回线程运行时上下文中的会话路径，管理器目录也跟随内核工作区动态解析，不依赖插件加载时缓存。

### 并发会话运行时

`session.runtime` 注册 `session-runtime` 接口，用 `plugins/builtin/session_runtime.h` 的 `ag_session_runtime_ops` 管理“每会话一个 Agent”。调用方通过 `查找会话运行时(调用者上下文)` 获取 `{操作, 状态}`，然后用 `确保会话/启动回合/取消/运行中/代理/丢弃会话/读取模型配置/设置模型配置/删除模型配置` 操作：

- 会话键是 `工作区 + 会话标识`；同一会话同时只运行一轮。运行中再次 `启动回合` 是 steer：消息进入 Agent 的注入队列，当前 HTTP 请求/工具继续跑完；在每个步骤结束后的下一次模型请求前插入同一轮，不结束当前回合。非 ReAct 循环退回排队（上限 32）。`取消` 停止当前回合并丢弃待处理消息。不同会话可以并行，同一工作区或不同工作区都可以。
- 每个槽在创建 Agent 前设置插件层线程运行时 `ag_runtime_context`（会话标识、工作区、会话路径），fs/shell/skills/agent/provider/session/command/checkpoint 都从该上下文取路径；会话文件直接写入 `<workspace>/.agent/sessions/<id>`，不再共享活动文件。
- 每个槽从全局配置复制一份 `ag_config`，再应用 `<session>.model.json` 中选择的模型档案和思考强度覆盖，通过 `创建代理带配置` 交给 ReAct/Provider/Session；不同会话可以并发使用不同模型和上下文窗口。
- 事件、授权请求和回合完成回调都带 `会话标识`；JNI 用它把 `text/tool/usage/done` 路由到对应会话，后台会话的 `done` 不会切换前台状态。
- `重建空闲` 只在没有任务运行时销毁所有空闲 Agent 和槽配置（用于配置热更新/工作区插件重载）；有任务运行时返回 `AG_ERR_BUSY`，不打断后台会话。
- `checkpoints` 为每个工作区维护独立的检查点状态；`agent/turn-start` 和 `tools/post-execute` 钩子按线程运行时工作区选择状态，不同工作区并发回合不会互相快照/回滚。后台任务工具（`job_status/job_output/job_kill`）在工具层按会话过滤，同一工作区的其他会话不能凭 job id 读取或终止任务；`jobs` 插件接口本身仍是工作区级，供 UI 展示全部任务。

### 多代理团队

`agent.team` 是独立能力插件，提供团队身份、消息、任务、角色、组织与治理原语：

- 团队成员是隐藏成员会话：通过 `session.runtime` 的内部会话能力创建并标记，跳过 UI 聊天流和完成回调；成员回合结束由 `session/turn-complete` 事件驱动收件箱和任务流转，不轮询会话状态。成员身份卡通过带会话上下文的动态提示段按工作区+会话注入。
- 使用 `runtime-tools` 多提供者向 Agent 暴露团队工具；`agent.react` 按会话询问 `agent.domain` 登记的运行时工具提供者，因此 MCP 与 `agent.team` 可以共存，无需在循环里硬编码插件 ID。团队不设预算约束。
- 身份使用 mbedtls 做 ECDSA 签名/验签；团队状态、运行时工具提供者和动态提示段均归插件上下文，卸载时随上下文回收。

### 跨插件接口

原 `service_registry` 与 `取内核服务` 已移除。`workspace`、`jobs`、`session-runtime`、`runtime-tools`、`context-archive`、`user-input` 都通过插件接口表暴露；调用方在 `依赖` 或 `可选依赖` 里声明需求插件 ID，再用 `调用插件接口` 在回调内访问。

`workspace` 是内置示例：它读取 `{"path":"..."}` 配置，注册 `workspace` 接口（binding 见 `plugins/builtin/workspace.h`）。其他插件通过 `内置工作区(调用者上下文)` 取值；`更新工作区(调用者上下文, 路径, 错误)` 会调用接口的 `设置路径`，用于运行期切换项目。需要工作区才能工作的插件应声明 `workspace` 依赖；没有 workspace 插件时它们会拒绝加载，而不是静默回退到 `.`。

### Prompt 提示段

```c
int 添加上下文提示段(ag_context 上下文, const char *名称,
                     int 顺序, const char *文本, ag_error *错误);
```

`顺序` 越小越靠前；Agent 循环通过 `生成提示文本` 取提示段文本，再追加运行期上下文和工具列表。

动态提示段在每次组装系统提示时调用提供函数，适合把实时状态（用户活动、设备状态、外部数据）带进模型上下文：

```c
typedef char *(*ag_prompt_context_fn)(void *用户, ag_error *错误);

int 添加上下文动态提示段(ag_agent_domain *域, const char *名称, int 顺序,
                          ag_prompt_context_fn 提供, void *用户,
                          ag_effect_fn 释放, ag_error *错误);
```

提供函数返回 `malloc` 字符串；返回 NULL 或空串表示本次不贡献内容，释放函数在段注销时回收用户状态。跨进程登记的动态段由 `agent.core` 通过 `agent.prompt` 反向调用插件主线程获取文本；提供函数必须在线程安全的前提下访问自己的状态。`agent.react` 在回合开始时刷新系统提示，并在同一回合的每个后续模型请求前再次刷新，因此动态段反映的是上一次请求到本次请求之间发生的变化；每次 Provider 请求仍然收到完整消息列表，system 消息只是其中被更新的一项。当前实现里 `device.sense` 用它注入手机上的用户活动摘要。

### Agent 循环

```c
typedef ag_agent *(*ag_agent_factory_fn)(const ag_config *配置,
                                         ag_event_cb 事件回调,
                                         void *事件用户,
                                         ag_permission_cb 权限回调,
                                         void *权限用户,
                                         ag_error *错误);

int 添加上下文代理循环(ag_context 上下文, const char *名称,
                       ag_agent_factory_fn 工厂, ag_error *错误);
```

Agent 循环实现 `ag_agent_ops`：

```c
int (*运行)(ag_agent*, const char *用户文本, ag_error*);
void (*取消)(ag_agent*);
bool (*取消检查)(const ag_agent*);
void (*重置)(ag_agent*);
const ag_message_list *(*消息列表)(const ag_agent*);
int (*压缩)(ag_agent*, ag_error*);
int (*分叉)(ag_agent*, const char *名称, char *输出, size_t 容量,
            ag_error*);
void (*销毁)(ag_agent*);
```

`ag_agent` 只是句柄；具体循环在插件里。Provider、Session、工具都通过内核 API 获取。

### Hook

```c
typedef bool (*ag_hook_fn)(void *用户, const char *事件, void *载荷,
                           ag_error *错误);
int 添加上下文钩子(ag_context 上下文, const char *事件, ag_hook_fn 钩子,
                   void *用户, ag_error *错误);
```

当前事件：

- `tools/pre-execute`：载荷 `ag_tool_hook_info *`，设置 `拒绝=true` 和 `原因` 可拒绝。
- `tools/post-execute`：可观察/改写输出，但必须调用 `设置工具输出`：

```c
bool 设置工具输出(ag_tool_hook_info *信息, const char *文本, bool 是错误);
```

  该函数负责释放旧文本并复制新文本；钩子不要直接 `free` 或赋值 `信息->输出->文本`，也不拥有输出缓冲区。`tools/result` 只读，不能改写。
- `tools/result`：只读观察。
- `agent/turn-start`：载荷 `ag_agent_hook_info *`，回合开始。
- `agent/pre-step`：每一步请求前。
- `agent/request`：请求发出前。
- `agent/request-error`：请求失败，`错误消息` 非空。
- `agent/turn-end`：回合结束。

钩子返回 false 会阻止后续钩子/调用（pre-execute）；不要依赖钩子顺序实现关键安全策略。

### Command

```c
typedef int (*ag_command_execute_fn)(ag_agent_domain *域, ag_agent *代理,
                                     const char *参数, ag_buf *输出,
                                     ag_error *错误);

typedef struct ag_command_spec {
    const char *名称;       /* 不带前导 / */
    const char *描述;
    ag_command_execute_fn 执行;
} ag_command_spec;

int 添加上下文命令(ag_context 上下文, const ag_command_spec *规格,
                   ag_error *错误);
```

UI/CLI 在发送前拦截 `/名称 参数`，调用 `执行命令`，把 `输出` 显示为聊天消息。命令注册物归插件上下文所有，卸载自动移除。

## 依赖声明

```c
static const char *const 依赖[] = {
    "workspace",
    "example.storage.v2",   /* 可由其他插件的 提供 满足 */
    NULL
};
```

依赖、提供、平替全部是插件 ID。内核只接受已经启用的依赖或已启用的 `提供` / `平替` 插件，不会为了启用某个插件而自动打开它停用的依赖；找不到时启用失败并回滚。Agent 域注册的工具/Provider/Session/Prompt/Loop/Command 由 `agent.domain` 插件管理，能力插件必须依赖它；原 service 注册表已并入插件接口表；插件内部接口由插件通过 `添加上下文接口` 注册，调用方必须是插件并在 `依赖` 或 `可选依赖` 中声明需求插件 ID，内核按 exact → `提供` → `平替` 解析实际提供者，根上下文不存在。默认组合按 `agent.config` → `agent.domain` → workspace → prompt → session → tools → provider → agent-loop → command → checkpoints → skills → mcp → session.runtime 的顺序显式启用；fs/shell/skills/mcp/session.jsonl/provider/observe/checkpoints/agent.react 依赖 `workspace` 和 `agent.domain`，并随工作区/域依赖间接要求 `agent.config`。

## 插件清单 / Profile / Patch

`加载插件清单(内核, 文件, 错误)` 支持：

```json
{
  "profile": "default",
  "profiles": {
    "default": {
      "include": ["base.json"],
      "entries": [
        {"name": "tools.fs", "config": {}, "disabled": false}
      ]
    }
  },
  "patch": {
    "tools.fs": {"config": {"root": "src"}}
  }
}
```

- `include` 相对清单文件目录递归加载，最大深度 8。
- `profiles` 按 `profile` 选择；没有 profiles 时直接读顶层 entries。
- `patch` 按插件名称覆盖 `config`/`disabled`。
- 入口 `name` 可以是模块名或 `.so` 路径。
- CLI：`--plugins FILE`；UI 自动读取 `<workspace>/.agent/plugins.json`。

## 插件目录 / 完整性与签名

`<workspace>/.agent/plugins/manifest.json`：

```json
{"plugins":[
  {"path":"libecho.so","sha256":"..."},
  {"path":"libui.so","sha256":"..."}
]}
```

- 路径必须落在插件目录内，拒绝 `..` 和符号链接逃逸。
- 文件必须存在且 SHA-256 匹配。
- manifest 只描述文件位置和完整性；插件类别、用途由加载它的上层决定，内核不解释。
- 进程插件统一从 `注册进程插件(路径, 期望标识, ...)` 进入：先读取 ELF 固定元数据（`插件宿主/plugin_metadata.h`）和 SHA-256，写入同目录 `.verified/<摘要>.so`，最后只加载已校验副本。
- 已在 `.verified/` 中、且文件名等于内容 SHA-256 的普通文件直接复用；符号链接不当作已验证副本。
- 不做代码签名校验，不使用 `.sig`；`.verified` 只是完整性/TOCTOU 缓存。
- Android 产品插件从 APK 解压出的原生库目录加载；工作区插件走 `.verified/` 副本。

## 运行期卸载与热插拔

```c
bool 插件已注册(const char *插件ID);
bool 插件已启用(const char *插件ID);
int 停用插件(const char *插件ID, ag_error *错误);
int 卸载插件(const char *插件ID, ag_error *错误);
int 重载插件(const char *插件ID,
             const char *配置JSON, ag_error *错误);
```

- 内核只按插件 ID 定位实例；重复注册同一 ID 返回 `AG_ERR_INVALID`。
- `停用插件` 执行上下文清理、移除该插件的 Agent/UI/接口/hook 注册，但保留注册表项，并记录 `已停用` 状态；之后可以显式 `启用插件` 恢复。
- 依赖插件必须已经启用；已停用的插件不会被依赖解析自动启用，启用依赖方会返回 `AG_ERR_UNSUPPORTED`。
- `停用插件` / `卸载插件` 在以下情况返回 `AG_ERR_BUSY`：目标插件有活动使用记录（定向调用、钩子或观察器回调）、剩余插件依赖的最后一个 ID/提供者会消失。
- `卸载插件` 在停用后从注册表移除并停止同名子进程。它是“把插件从插件图里删除”，不等于用户开关的停用。
- `重载插件` 用同一个描述符和句柄重新执行停用/启用并传入新配置，失败时恢复旧配置；它不会重新加载新代码，替换 `.so` 文件应先 `卸载插件` 再重新注册。
- `取插件状态` 只返回 `AG_PLUGIN_STATE_ENABLED`（已启用）或 `AG_PLUGIN_STATE_DISABLED`（已停用）。启用/停用由调度线程一次性完成，外部查询看不到中间状态。
- 启用：依赖/冲突检查通过后创建上下文并提交启用，再执行 `应用`；失败则销毁上下文、回滚为已停用。应用期间插件可以注册接口和调用依赖插件。
- 停用：使用记录、反向依赖通过后提交停用并销毁上下文；清理回调看到的已经是已停用，不能再注册新效果或调用扩展点。
- `插件已启用` 与 `取插件状态` 语义一致，只判断最终布尔状态。生命周期重入由使用记录拦截：应用期持应用租约，清理回调期持清理租约，停用依赖检查期持验证租约；有活动租约时停用/卸载/重载返回 `BUSY`，已停用插件有清理租约时启用返回 `BUSY`。
- 调用方必须先停止并销毁 Agent（`销毁代理`），完成卸载/重载后重新 `创建代理` 并重载 Session。内核不迁移运行中的 Agent。调用方缓存的工具规格、Provider/Session 管理器等指针也要在替换后重新获取。
- 运行期卸载不写 `disabled_plugins`；需要重启后仍然禁用，请写配置。
- UI slot 插件由 `ui_plugin_host` 直接维护，不再注册成宿主进程插件：`加载界面插件` 在本地适配器上调用 `ui_plugin_v1.应用`，`卸载界面插件` / `重载界面插件` 运行适配器清理链后移除或重新应用 slot。UI 插件 ABI 仍是 `ui_plugin_v1`，不经过宿主 `ag_plugin_v2`。

## 能力插件模块

1. 在 `plugins/builtin/` 新建 `.c`，实现 Agent 侧 `ag_plugin_v2`（源码不定义 `ag_plugin_descriptor`，由 CMake 在 descriptor 包装文件里生成 `ag_plugin_descriptor()`）；同一 `.so` 由 CMake 生成 `AG_PLUGIN_METADATA_FULL(...)`，`插件客户端_运行` 由 `agent_plugin_client` 提供并调用官方 `插件SDK_运行`。
2. 在 `plugins/CMakeLists.txt` 用 `add_agent_plugin(<target> <source> <descriptor变量>)` 生成独立 `.so`。
3. 把模块路径加入 `plugins/agent.plugins.json`（桌面产品 manifest）；Android 的模块清单在 `app/src/main/assets/agent.plugins.json` 维护。
4. 在 `tests/CMakeLists.txt` 增加进程插件测试：用 `add_agent_process_test` 编译宿主进程管理代码，测试只通过 `.so` runner 加载插件；运行 `./scripts/test.sh` 和 Android 构建。不要再把插件源码静态链接进测试二进制。

产品宿主只通过 manifest/宿主配置加载模块；测试同样只通过 `.so` 进程插件验证，不存在“内置插件”或进程内插件执行路径。业务逻辑仍只能放在插件里，不能写进 `core/`。

插件模块不是不可卸载能力：Android 设置页“插件”分组只列出 16 个宿主插件（`agent.core` 聚合插件 + 各能力/协议插件），显示名称、标识、版本、描述、状态、`依赖` / `提供` / `平替` 和开关；冲突对在面板顶部列出。`调用插件管理` 与 CLI 使用同一张方法表；宿主把管理方法提交到独立管理协程执行，因此 enable/disable/reload/load 可以等待 runner 启停。Android App 通过 `frontend.android` → `调用插件管理` 执行变更，不直接 include 宿主内部头，也不复制控制协议。开关在后台线程执行，宿主返回的错误原因直接显示在面板；成功后重新拉取列表，避免统计和依赖停留在旧快照。UI 不硬编码“核心插件”或依赖规则；能否停用完全由宿主的依赖图、使用租约和配置检查决定，失败原因原样回显。运行中立即生效，状态原子写回宿主 `--config` 文件；下次启动按 `plugins[]` / `disabled_plugins[]` 重建。`ui.android.*` 是 `frontend.android` 内部的 UI 组件，不是插件，不进入面板。

UI slot 插件使用同一原则：加入 `plugins/ui/catalog.c` 的静态插件清单和 `ui/CMakeLists.txt`，标识写入 `disabled_ui_plugins` 后即被跳过。

## Android UI 组件

Android 原生 UI 的 17 个 `ui.android.*` 组件条目由宿主侧 `frontend.android` 聚合插件维护（`platform/android/frontend_android.c`），Java 渲染类在 `NativeAgentActivity` 内部。App 进程不再创建插件运行时；`nativeInit` 通过 IPC 取得组件目录后调用 `AndroidUiHost.register`；组件始终全部挂载，不单独启停。

| 组件 ID | 渲染内容 |
| --- | --- |
| `ui.android.theme` | 主题/颜色/度量的占位组件 |
| `ui.android.shell` | Toolbar、会话/新对话/轨迹/后台任务/设置入口 |
| `ui.android.chat` | 聊天 RecyclerView、消息渲染、回到底部 |
| `ui.android.composer` | 输入框、发送/停止、附件入口、模型/思考/模式 chips |
| `ui.android.usage` | 上下文用量环 |
| `ui.android.sessions` | 会话列表入口和面板 |
| `ui.android.trace` | 运行轨迹面板 |
| `ui.android.jobs` | 后台任务面板 |
| `ui.android.sense` | 设备感知事件面板 |
| `ui.android.attachment_preview` | 图片/文本附件预览 |
| `ui.android.permission` | 工具授权对话框 |
| `ui.android.ask_user` | 模型提问对话框 |
| `ui.android.settings` | 设置页入口 |
| `ui.android.settings.provider` | Provider/模型/Key/上下文窗口分组 |
| `ui.android.settings.plugins` | 插件管理分组 |
| `ui.android.settings.workspace` | 工作区/环境分组 |
| `ui.android.settings.device` | 设置页“设备感知”总开关和状态；总开关只启停采集，不改变 `device.sense` 插件生命周期。子类别依赖 ADB/root 的 `device.input`（触摸/按键/鼠标/文本/界面）；无障碍只是可选增强。通知需要通知使用权，传感器/摄像头/声音不依赖这些。权限管理插件 `device.access` 无 UI，只提供统一状态/请求接口 |

### 声明式插件设置

插件可以在 Android 插件清单条目里写 `settings`，由 `NativeSettingsActivity`
通用渲染器绘制，不需要为每个插件新增 Java 类。本次 MCP 使用：

```json
"settings": {
  "title": "MCP 服务器",
  "config": [{"key":"allowed_workspace","type":"workspace_allow",...}],
  "file": {"path":".agent/mcp.json","item_key":"servers",
           "fields":[{"key":"name","type":"text","required":true}, ...]}
}
```

渲染器支持 `config` 开关（通过 `nativePluginConfig` 走宿主 `reload` 语义）
和 `file` 列表（通用字段表单增删改，原子写回工作区文件）。插件清单里的
`settings` 只给 App 用，JNI 生成宿主配置时会剔除，避免宿主拒绝未知
`plugins[]` 字段。Android 的 `ui.android.*` 仍是 `frontend.android` 内部
目录，不是独立宿主插件；通用渲染器是唯一新增的 Java 设置逻辑。

约束：

- UI 组件目录由 `frontend.android` 提供；`AndroidUiHost` 只按类名实例化渲染器，不做 Java 侧插件解析。UI 组件没有独立插件状态。
- 模型流式响应时输入框和发送按钮仍可用：有文字/附件时按钮显示“发送”，发送后消息在当前步骤完成后的下一步开始前插入同一轮（不打断正在执行的 HTTP 请求/工具，也不是等整轮结束）；输入为空时按钮显示“停止”，停止会取消当前回合并丢弃待插入消息，未插入的用户消息标记为“已停止，未发送”。
- 每个步骤结束发送 `step_end`（`duration_ms` 为从步骤开始到模型请求+该步工具调用结束的墙钟时间）；轨迹面板在模型条目标出“耗时”，会话的“工作过程 · N 步”摘要显示本轮总耗时。
- 每轮 `done` 在 App 不在前台或事件不属于当前会话时，由 `AgentRuntimeHost` 通过 `AgentNotifications` 发一条“已完成/出错”通知；用户主动停止不通知。
- `NativeAgentActivity` 只保留 `top/content/bottom/overlay` 槽和 IPC 启动逻辑；新增界面功能应新增 UI 目录条目，不要把视图继续堆进 Activity。
- SDL UI 插件只在 Linux 桌面构建中存在；Android UI 组件不参与插件启停。

## 进程插件

`plugin_host` 对 manifest 中的每个插件都 fork 子进程：插件 `.so` 不在父宿主进程 `dlopen`；子进程不 exec，先初始化共享 IPC 区，然后 `dlopen` 插件。manifest 不再有 `"process"` 字段。插件源码和 `ag_context` API 不变，调用仍是同步 C 调用。

```json
{"id": "tools.time", "path": "libagent_plugin_tools_time.so"}
```

- `agent.core` 是一个聚合插件/一个子进程，包含 config/domain/workspace/prompt/session/provider/react/command/checkpoints/context.recall；其余能力插件各自一个子进程。
- 插件 `.so` 必须导出 `插件客户端_运行` 和固定 ELF 元数据 `ag_plugin_metadata`；`ag_plugin_descriptor()` 是 Agent 适配层内部入口，由 CMake 生成，只用于取得 Agent 侧 `ag_plugin_v2` 应用顺序/接口归属，宿主不读取这个符号。

- 每个 runner 一块独立共享区：命令环、响应环、arena、控制块；命令方向 runner 等自己的 seq futex，完成方向所有 runner 共用一个全局完成位图 + 可 poll 唤醒 pipe。宿主主循环 poll 这个 pipe 并批量扫描完成位，没有进程插件管理器线程。
- 插件链接官方 `libplugin_host_sdk.a` 和 `sdk/plugin_client` 适配层；官方 SDK 负责握手/元数据/方法分发/依赖边映射，适配层负责 `ag_context`、域编解码和同步边调用。适配层使用 hidden/local 绑定（必要时 `-Bsymbolic`），不会被宿主导出的同名实现抢占。
- 宿主在代理 `应用` 时收集远程工具注册，通过 `添加上下文工具` 注册同规格代理；工具执行帧发给 runner，回调结果回传。
- 进程边界保护 host 的 domain/registry/插件表/堆；共享区只放该插件的 IPC 数据，不映射 host 状态。插件能读写自己的 IPC 区，不能读其他插件或 host 状态。
- 生产 IPC 零自旋：没有 `IPC_自旋次数`/`pause`/`yield`，没有 `futex_waitv`、epoll/eventfd、io_uring、socket 回退，也不使用 MPK/POE/pkey。ARM POE 要求 Armv8.9/9.4 + Linux 6.12+，Android 没有 pkey ABI 且 seccomp 拦截；MTE 只做内存标签检测。Linux/Android 同一路径。
- manifest 里的插件全部是进程插件；不存在父宿主 `dlopen` 的能力插件路径。

Android 的插件清单是单一 `app/src/main/assets/agent.plugins.json`，App 启动时复制到 `files/plugins.json`；`agent_jni.c` 不再硬编码插件列表。进程插件由宿主 fork 子进程加载，不再打包独立的 `libagent_plugin_runner.so`。

## 动态插件

```sh
cmake --build build --target agent_plugin_echo
./build/bin/plugin_host --plugin build/lib/libagent_plugin_echo.so --run-seconds 1
```

- 进程插件导出 `插件客户端_运行`（官方 SDK 入口）、`ag_plugin_metadata`（扫描用固定 ELF 元数据）和 `ag_plugin_descriptor`（适配层内部返回 `ag_plugin_v2*`）。
- `ag_context` 是 Agent 适配层的 `uint64_t` 值句柄（0 无效），插件只持有句柄；上下文记录在适配层私有表里，通用宿主不解释它。跨插件接口调用通过 `agent.core` 依赖边，不再经过宿主接口表。
- 宿主以 `-fvisibility=hidden` 编译，不导出插件 API 或控制面符号；插件端符号由官方 `libplugin_host_sdk.a` 在插件进程内部提供，Agent 语义在 `sdk/plugin_client` 适配层。Agent 构建和测试都不定义 `PLUGIN_HOST_INPROCESS_TEST`；`插件表_*`、`上下文_*`、`依赖_*`、`提交队列_*`、`内存管理_*` 等内部实现不会进入动态符号表。
- `scripts/检查插件ABI.sh` 对桌面 `plugin_host` 和 Android 的 `libagent_host_exec.so` 检查内部符号导出；CTest 中的 `agent_test_plugin_abi_*` 会在桌面宿主上自动执行。
- 进程插件统一走 `.verified/` 哈希副本；不做代码签名校验，不使用 `.so.sig`。APK 解压出的产品插件由宿主同目录、只读路径校验后直接加载，不需要在只读目录写 `.verified`。

## Command / Checkpoint / Skill / MCP

- `command.core`：注册 `/help`、`/tools`、`/config`、`/compact`、`/fork`；UI/CLI 在发送前拦截 `/` 命令。
- `checkpoints`：注册 `/checkpoint`、`/checkpoints`、`/rollback`、`/changes`、`/branch`、`/branches`、`/switch`；通过 `agent/turn-start` 自动快照，通过 `tools/post-execute` 记录 `.agent/checkpoints/journal.jsonl`。
- `skills`：从 `<工作区>/skills/*.md` 和配置的全局目录（Android 为
  `<filesDir>/skills`）发现技能，提供 `skill_list` / `skill_read` 工具；
  工作区同名文件优先，全局目录用于跨工作区的内置资料库（例如安卓操作手册）。
  内置资料库入口是 `安卓操作手册.md`，分册在 `安卓操作/` 子目录；APK 构建时
  由 Gradle `syncSkills` 把仓库 `skills/` 打进 assets，启动时复制到全局目录。
- `mcp`：按“工作区 + 会话”懒加载 `<工作区>/.agent/mcp.json`，每个会话启动独立的 stdio/HTTP 服务器和工具表；工具仍以 `mcp_<server>_<tool>` 命名，但只出现在当前会话的 Agent 工具列表中。它注册可选的 `runtime-tools` 接口；Agent 循环刷新工具列表时合并当前运行时的工具，执行时优先按 `工作区/会话` 选择接口。配置示例：

```json
{"servers":[{"name":"demo","command":"/usr/bin/python3","args":["server.py"]}]}
```

MCP 默认**不执行**工作区里的 `.agent/mcp.json`（其中的 command 等于任意代码执行）；需要在 `mcp` 插件配置里写入当前工作区路径 `{"allowed_workspace":"/abs/workspace"}`；设置页的“允许当前工作区 MCP 服务器”开关会写入该路径，切换工作区后需重新授权。Android 设置页的“插件设置”现在根据插件清单的声明式 `settings` 渲染 MCP 分组：允许工作区服务器开关、服务器列表增删改，以及写回 `.agent/mcp.json`；开关通过宿主 `reload` 语义持久化插件配置。MCP 支持 stdio/HTTP/SSE、分页和 server 级 timeout/env/cwd（详细配置见 `.agent/mcp.json`）。同一工作区的不同会话也各自拥有服务器进程和工具表；服务器进程登记到 `session-runtime` 的进程归属表，Linux fanotify 可把这些进程造成的文件改动归到对应会话。检查点/分支目录：

```text
.agent/checkpoints/<id>/files/       工作区快照
.agent/checkpoints/<id>/session.jsonl
.agent/checkpoints/journal.jsonl     工具操作日志
.agent/branches/<name>/files/        命名分支快照
.agent/branches/<name>/session.jsonl
```

- `agent.team`：多代理团队插件。团队成员是隐藏成员会话，使用 `session.runtime` 的内部会话能力，跳过 UI 聊天流与完成回调，通过 `session/turn-complete` 事件驱动收件箱和任务流转，不轮询会话状态；提供身份、消息、任务、角色、组织与治理原语，身份使用 mbedtls 做 ECDSA 签名；注册 `runtime-tools` 多提供者按会话暴露团队工具，可与 MCP 共存，且不设预算约束（详见“多代理团队”）。

## Observability

核心 trace API：

```c
typedef struct ag_trace_event {
    ag_trace_kind 类型;
    int64_t 时间毫秒;
    int32_t 线程标识;
    int32_t 进程标识;
    int32_t 子进程标识;
    const char *路径;
    const char *命令;
    const char *流;
    const char *数据;
    size_t 数据长度;
    size_t 字节数;
    int 状态;
    bool 成功;
    const char *说明;
} ag_trace_event;

int 添加上下文观察器(ag_context 上下文, const char *标识,
                     ag_trace_observe_fn 函数, void *用户, ag_error *错误);
```

事件字符串只在回调期间有效；需要保留时必须复制。观察器回调应快速入队，避免在回调里做慢 I/O 或重新注册观察器。

`observe` 是独立可观测性插件，不修改工具或 Agent 循环：

- 按工作区维护独立的观察状态：每个工作区有自己的 `.agent/observability/events.jsonl`、文件缓存和 watcher；运行时出现新工作区时通过 `session/runtime-start` 钩子懒加载。
- 通过 `添加上下文观察器` 订阅核心 trace 事件：
  - `AG_TRACE_FILE_READ` / `WRITE`：路径、字节数、成功/失败、线程 ID、运行时 `workspace/session`
  - `AG_TRACE_PROCESS_START` / `OUTPUT` / `EXIT`：子进程 PID、命令、stdout/stderr、退出码
  - `AG_TRACE_THREAD_START` / `END`：Agent 工作线程
- Linux 优先使用 fanotify（`fanotify_init`/`fanotify_mark` syscall）监听工作区所在 mount；事件 PID 先与登记的根 PID 比较，再用 `getpgid` 比较进程组（Shell/MCP 根进程是组长，普通 make/cc 子进程继承 pgid），只有跨进程组时才读 `/proc/<pid>/stat` 的父进程链兜底。Shell 和 MCP stdio server 启动时登记根进程，退出时注销。
- Android 的 seccomp 会以 `SIGSYS` 杀死 `fanotify_init`，当前真机内核还配置为 `CONFIG_FANOTIFY is not set`（syscall 返回 ENOSYS），因此 Android 明确回退 inotify；普通 Linux 用户没有 `CAP_SYS_ADMIN` 时同样回退。回退模式事件带 `workspace`、`session=null`，不把外部/Shell 副作用强塞给当前前台会话。
- fs 工具的读写 trace 在会话 Worker 线程执行，直接带 `workspace/session`；写操作通过 trace 回调生成 `filesystem/changed`，不依赖监听器猜归属。
- inotify 递归监视仍为每个目录单独加 watch；新目录先 `inotify_add_watch` 再扫描；每 5 秒全量对账补漏。
- 缓存工作区文本内容；`close_write/moved_to/delete` 时生成 unified diff，发出唯一的 `filesystem/changed` 事件（`agent/events.h` 的 `ag_fs_change_event` 携带 `workspace/session/source`）。
- 跳过 `.agent` 和临时文件（`.tmp.`），避免日志/原子写临时文件回环。

核心只提供 `插件宿主/trace.h` 的事件产生和 `记录跟踪`；内核把事件分发给按上下文注册的观察器，`support` 不直接调用插件。文件 API 在 `文件读取` / `原子写文件` 中埋点。JNI/SDL 消费 `filesystem/changed`，按 `workspace/session` 过滤；没有无归属的兼容分支。
`frontend.android` 通过 `添加上下文钩子` 订阅 `AG_EVENT_FS_CHANGED`，把 diff 作为 `file_diff` 事件发给 App，聊天里显示 diff 卡片和回合结束的“本轮修改”摘要。订阅必须走 `插件SDK_订阅钩子` 的内部调用 ID，否则宿主回传的事件环 fd 不会被 SDK 登记（`transport.c` 已修复）。

## 配置

每个条目的 `配置JSON` 会原样传给 `应用`。插件自己解析/校验配置；`配置模式JSON` 是可选的元数据。清单 loader 已支持 profile/include/patch，见下文。

`core/` 的 `配置默认值` 只提供通用默认（工作模式、令牌上限等），不写死任何 Provider/模型/Agent 循环/Session 名称。组合根在加载配置后调用 `plugins/builtin/catalog.h` 的 `配置产品默认值`，只填充空字段；产品默认值因此留在 builtin，而不是内核。

运行期设置通过 `agent.config` 的 `设置代理配置(调用者, ...)` 热更新，组合根用 `设置进程配置` 写入启动配置：配置结构体地址不变，Provider 可持有 `ag_config *` 并读取最新字段；旧字段内存延迟到配置对象释放时回收，所以并发请求里已经取得的字段指针在释放前保持有效。没有 `更新` 回调的配置走写时复制，旧配置对象延迟到销毁插件运行时时释放，已取得的旧指针保持有效但可能读到旧值。Agent 每回合刷新工具列表，所以工作模式等字段不需要重启。工作区不在 `ag_config`，也不在内核对象里；`workspace` 把启动配置中的 `path` 注册成 `workspace` 接口，其他插件通过 `内置工作区(调用者上下文)` 取值。切换工作区不再重建内核：调用 `更新工作区(调用者上下文, 路径, 错误)` 修改接口路径；没有后台任务时先 `重建空闲` 丢弃 Agent，再重载需要清理的插件、卸载旧工作区的 `.verified` 动态插件并加载新工作区 `.agent/plugins`，最后创建新活动会话的 Agent。有后台任务时只更新 workspace 接口路径；fs/shell/session/checkpoint/MCP 使用运行时上下文，observe 已按工作区独立维护 watcher，不需要整插件重载。

## 安全清单

- 路径必须经 `support/include/agent/path_safety.h` 的 `解析路径`；不要直接 `open(用户路径)`。
- 写文件用 `原子写文件`。
- 输出设上限；长任务轮询 `执行->取消检查`。
- 变更工具声明 `需要授权`。
- 插件是进程内受信代码，不假设沙箱。
- 不要跨分配器释放；使用 `分配内存` 与 `free` 时保持一致。

## tools.pkg（设备端工具链）

`tools.pkg` 提供两个工具：

- `net_fetch`：HTTPS/HTTP 下载（跟随重定向）到工作区，支持 `sha256` 校验和 `max_bytes` 上限；也接受 `file://` 或本地路径。
- `pkg`：yay/pacman 风格的按需工具链管理，参数放 `args`，例如 `-Sy --repo <url>`、`-Ss python`、`-Si python`、`-S busybox`、`-Q`、`-Ql busybox`、`-R busybox`、`-Syu`、`-Sc`。

安装根目录是 App 级共享目录，不再每个工作区一份：Android 由 App 在插件配置里注入 `root = <filesDir>/toolchain`；桌面回退 `$XDG_DATA_HOME/androidagent/toolchain` 或 `$HOME/.local/share/androidagent/toolchain`。

```text
<root>/
├── repo.json          # 仓库索引
├── repo.url           # 最近一次同步源
├── installed.json     # 已安装清单
├── cache/<name>/<version>.tar.gz
├── pkg/<name>-<version>/
├── home/ tmp/
└── bin/<命令>          # 包装脚本
```

Android 上 `tools.shell`、`jobs`、`tools.pkg` 的 runner 共用同一个执行垫片
（App 启动时从 `nativeLibraryDir` 复制到 `<filesDir>/execshim/`，APK 更新后
路径不变）。包装脚本把垫片路径写进 `LD_PRELOAD`，再由一个子 `sh` 转交：

```sh
sh /data/user/0/dev.androidagent/files/toolchain/bin/python3 script.py
# 也可以直接执行包装脚本；内部等价于：
# exec /system/bin/sh -c 'exec "$0" "$@"' <真实路径> "$@"
```

垫片（`platform/android/exec_shim.c`）在 App 私有目录内拦截
`execve`/`execv`/`execvp`/`execl*`/`posix_spawn*`：

- ELF（含 Termux 预编译 PIE）改走 `/system/bin/linker64`，由它
  `mmap(PROT_EXEC)` 加载，不需要 App 对数据文件 `execve`；
- `#!` 脚本交给 `/system/bin/sh` 读取；Termux 绝对前缀的 shebang 映射到
  当前包根，`#!/usr/bin/env python3` 按 `PATH` 解析；
- 工具链根目录和当前 workspace 里的编译产物、venv 都适用；子进程继承
  `LD_PRELOAD`，所以 `make`、编译器 driver、git helper 的再派生也能启动。

Android 只禁止 App 对自己数据目录里的文件 `execve`；`linker64` 是系统
二进制，不需要 root、ADB 或修改 targetSdk。桌面/Linux 直接 `exec` 包装
脚本里的工具，不加载垫片。

仓库索引示例（`repo.json`）：

```json
{
  "packages": [
    {
      "name": "oniguruma",
      "version": "6.9.10-1",
      "arch": "arm64-v8a",
      "dir": "usr",
      "url": "https://…/oniguruma-6.9.10-1.tar.gz",
      "sha256": "…",
      "size": 204169,
      "bin": ["bin/onig-config"],
      "deps": [],
      "env": ["LD_LIBRARY_PATH=@{PREFIX}/lib"]
    },
    {
      "name": "jq",
      "version": "1.8.2",
      "arch": "arm64-v8a",
      "dir": "usr",
      "url": "https://…/jq-1.8.2.tar.gz",
      "sha256": "…",
      "size": 164588,
      "bin": ["bin/jq"],
      "deps": ["oniguruma"],
      "env": ["LD_LIBRARY_PATH=@{PREFIX}/lib"],
      "description": "jq 1.8.2 JSON processor"
    }
  ]
}
```

- 包归档是 `.tar.gz`，内容以包根为基准（如 `bin/jq`、`lib/libonig.so`）。
- `dir` 可选：带 `dir` 的包安装到共享前缀（转换包统一 `usr`），多个包合并；
  不带 `dir` 的包安装到独立的 `pkg/<name>-<version>`。
- `deps` 是包名列表，安装时 DFS 先装依赖；`-R` 会拒绝卸载仍被其他已安装包
  依赖的包。共享包的文件列表写入 `installed.json`，卸载只删除本包拥有且
  未被其他包共用的文件。
- 下载顺序：`url` 是默认地址，放蓝奏云镜像；失败后再试 `fallback`（或兼容
  字段 `mirror`）里的上游地址。两者校验同一个 `sha256`。
- `env` 里的 `@{PREFIX}` 在安装时替换成该包的绝对根目录；用于
  `PYTHONHOME`、`GIT_EXEC_PATH`、`LD_LIBRARY_PATH` 等。包装脚本还会
  自动导出 `PREFIX`、`PATH`、`HOME`、`TMPDIR` 和垫片变量。
- 安装前强制校验 `sha256`；解包前拒绝绝对路径、绝对链接目标和逃出包根的
  `..`；包内指向上级目录但仍在包内的符号链接（`lib/terminfo -> ../share/...`）
  允许。
- `arch` 为空/`any` 或等于当前 ABI 才安装；当前支持 `arm64-v8a`、`x86_64`、`armeabi-v7a`、`x86`。
- 插件配置可写 `{"repo_url":"…"}`，省掉每次 `--repo`；`root`/`shim` 由
  App 注入。Android 和桌面清单默认都指向 Gitee 索引。
- 蓝奏云支持：`url` 直接写分享页链接，密码放 fragment，例如
  `https://wwbqu.lanzoum.com/i7osD4i2af6b#pwd=7gv0`。`pkg` 会计算
  `acw_sc__v2` 反爬 Cookie、从分享页提取 `isngis`/文件 ID、调用
  `apifile2.woozooo.com/ajaxfile.php` 换直链，再下载；HTTP 层的 gzip 响应
  自动解压。蓝奏云对高频下载可能返回“网络异常”验证页，此时会明确报错并
  转到 `fallback`。`.json` 不允许上传，索引文件实际名为 `repo.json.txt`。
- 当前公共仓库：
  - Gitee 索引 `https://gitee.com/eeeeei/androidagent-toolchain/raw/master/repo.json`
  - Gitee Release `https://gitee.com/eeeeei/androidagent-toolchain/releases/tag/toolchain-v2`
    （59 个包的直链；`toolchain-v1` 保留旧 bundle）
  - 蓝奏云文件夹 `https://wwbqu.lanzoum.com/b004jxqwub`（密码 `arck`），
    仅覆盖早期 bundle；拆分包目前直接走 Gitee
- 预编译包：busybox 1.38.0、git 2.56.1、CPython 3.14.10、bash 5.3.20、
  coreutils 9.12、curl 8.23.0、jq 1.8.2、less 710、nano 9.3、openssh 10.6p2、
  tree 2.3.2、proot 5.1.107 及其依赖包，共 52 个 Termux 转换包，另有 `gcc` / `gcc-mingw64` / `gcc-mingw32` /
  `gcc-linux64` / `gcc-linux32` / `gcc-linux-arm64` / `gcc-linux-armhf` 宿主包。全部由
  `scripts/build-toolchain-bundles.py`/GCC 构建流程生成；需要跨架构时再补 x86_64 包。
  `make` 暂未打包。
- 生成/转换工具：`scripts/build-toolchain-bundles.py`（默认清华 Termux 镜像；
  用 `--mirror`/`TERMUX_MIRROR` 换镜像，`LANZOU_BASE`/`FALLBACK_BASE` 生成
  Gitee 精选包的地址）。重新生成会改变归档哈希，需要重新上传并更新
  `repo.json`。
- 单元测试：`agent_test_pkg` 覆盖同步、搜索、信息、打印、安装（SHA-256 +
  tar.gz + 包装脚本 + 环境变量）、查询、卸载和清理；设置
  `AGENT_TEST_LANZOU_URL='https://…/iXXXX#pwd=…'` 时额外做蓝奏云联网下载冒烟。

### 从 Termux 包生成我们的包

`pkg` 只解析我们的 `repo.json` 和 `.tar.gz`，不读取 `.deb`。Termux 包先由
`scripts/build-toolchain-bundles.py` 转换：它解析 `Packages.gz` 的
`Depends`/`Pre-Depends`/`Provides`，把闭包里的每个包各自转成我们的
`<name>-<version>.tar.gz`，并在 `repo.json` 里写入我们认识的 `deps` 边。
所有包安装到共享前缀 `<toolchain>/usr`，所以 `jq` 和它的 `oniguruma` 是
两个独立包，可以单独安装、升级和卸载。

```text
python3 scripts/build-toolchain-bundles.py \
  --package jq --package tree \
  --output /tmp/aa-repo \
  --mirror https://packages.termux.dev/apt/termux-main

pkg -Sy --repo file:///tmp/aa-repo/repo.json
pkg -S --needed jq tree
```

- `--package` 可重复；不写时构建 Gitee 上那套精选包。
- `--output` 指定输出仓库目录；不写时是 `dist/toolchain`。
- `--base-url` 写入 `repo.json` 的下载地址前缀。不写时 `--package` 模式用
  `file://<输出目录>`，精选模式用 Gitee/Lanzou；上传 CDN 后指到 CDN 即可。
- `--no-trim` 保留 man/doc/locale；默认会裁掉以减小体积。
- 依赖写成我们的 `deps`：`jq` 的 entry 依赖 `oniguruma`，`openssh` 依赖
  `openssl`/`libedit`/`openssh-sftp-server` 等。`pkg -S jq` 会先装
  `oniguruma`，`pkg -S oniguruma` 也可以单独安装。
- 转换阶段已经改写 Termux 绝对符号链接，`pkg` 安装时只面对相对链接。
- 旧 `toolchain-v1` 的 bundle 与拆分包同名同版本时，`-Syu` 不会自动迁移；
  需要 `pkg -S <name>` 强制重装一次，`pkg` 会删除旧的独立包目录并改走共享
  `usr`。

### 预转换的常用工具

Gitee 仓库提供：`busybox`、`git`、`python`、`bash`、`coreutils`、`curl`、
`jq`、`less`、`nano`、`openssh`、`tree`，以及它们各自的依赖包。全部由同一
转换脚本从 Termux aarch64 `.deb` 生成，安装到共享 `<toolchain>/usr`。

另外提供 `gcc` 16.2.0：真正的 GCC（不是 Clang wrapper）Android bionic 动态
宿主版，包含 `cc1`、`as`、`ld`、binutils、bionic sysroot 和 compiler-rt
builtins。当前只启用 C 前端，暂不支持 C++，也不是静态版；通过执行垫片的
`linker64` 运行，不依赖 root/ADB。`gcc-mingw64` / `gcc-mingw32` 是同一宿主
上的 Windows 交叉 GCC，target 分别为 `x86_64-w64-mingw32` /
`i686-w64-mingw32`，直接生成 PE `.exe`。`gcc-linux64` / `gcc-linux32` /
`gcc-linux-arm64` / `gcc-linux-armhf` 是 Linux 交叉 GCC，target 分别为
`x86_64-linux-gnu` / `i686-linux-gnu` / `aarch64-linux-gnu` /
`arm-linux-gnueabihf`；每包自带目标 binutils、私有 glibc sysroot（x86_64/i686
用宿主机 glibc 2.42，arm64/armhf 用 Debian 2.43）和配套 libgcc/CRT，生成对应
架构的 Linux ELF，命令为
`<target>-gcc`。`pkg` 会为每个包解到独立 `pkg/<name>-<version>` 目录；包内的
`as`/`ld` 放在 `libexec/gcc/<target>/16.2.0/tools/`，驱动为
`bin/xgcc-<target>`，因此四个包和 Android `gcc`、MinGW 包可以同时安装。

`proot` 包从 Termux 转换，依赖 `libtalloc` 和 `libandroid-shmem`；`pkg -S proot`
后命令在 `<toolchain>/bin/proot`。它没有 root 也能运行 aarch64 Linux rootfs：

```sh
proot -0 -r /path/to/alpine-rootfs -w / /bin/sh
```

包的环境里预置了 `PROOT_LOADER=@{PREFIX}/libexec/proot/loader` 和
`PROOT_TMP_DIR=@{PREFIX}/../tmp`，不需要 Termux 的目录。PROOT 只做路径/权限
虚拟化，不做 CPU 模拟：ARM 手机上只能运行 aarch64/arm Linux 程序，x86_64
Linux 二进制仍需 qemu-user 或桌面环境。

## tools.device（手机控制）

> 设备控制只使用 ADB/root；无障碍只是 `device.sense` 的可选增强，不是采集前置条件，也不再作为设备控制后端。

`tools.device` 提供 computer-use 风格的手机操作：读取 UI 层级、坐标点击、
滑动、按键、输入文本、启动应用和截屏。操作陌生 ROM 前，模型可先
`skill_read` 内置的 `安卓操作手册.md` 和对应品牌分册。后端按配置选择：

| backend | 适用场景 | 说明 |
| --- | --- | --- |
| `accessibility` | Android 普通手机 | 免 root；App 内 `DeviceAccessibilityService` 通过 `frontend.android` 的 `device.control` 接口执行 |
| `adb` | 桌面宿主 / Android 无线 ADB | 设备控制的默认/唯一基础后端：纯 adb + 内嵌 UiAutomation 助手，多窗口 dump、`ACTION_SET_TEXT`、选区删除、多段/停留手势；助手不可用时回退 `uiautomator dump`/`input`。有 `adb` 可执行文件时走 adb；没有时走内置客户端，按 `adb_auth` 分为经典 TCP 和 Android 11 无线调试 TLS |
| `su` | 已 root 的 Android | 纯 adb（root shell）：`su -c` 执行 `uiautomator`/`input`/`screencap`，不调用无障碍 |

设备控制不再提供 `accessibility` 后端；无障碍只是 `device.sense` 的可选增强，不参与设备操作。`auto` 在 Android 上也走 ADB/root。

所有屏幕操作工具都支持 `display` 参数：省略或 `0` 是物理屏，`device_virtual open` 返回的 id 是虚拟屏。`device_ui`、`device_screenshot`、`device_tap`、`device_long_press`、`device_swipe`、`device_scroll`、`device_type`、`device_key`、`device_open`、`device_tap_text`、`device_wait` 共用同一套参数，不再需要单独的虚拟屏操作工具。
| `auto` | 默认 | Android 只接受 accessibility；服务被系统关闭时明确报错，不再静默切 adb；桌面用 adb |

### device_system（普通 App 系统能力）

`device_system` 不依赖 root、ADB 或无障碍后端，直接在 App 进程里调用普通
Android API：

- `volume_get` / `volume_set` / `volume_adjust`：AudioManager，直接改媒体/
  闹钟/通知/铃声/系统音量，不弹音量面板。
- `alarm_set`：`AlarmClock.ACTION_SET_ALARM`，默认 `SKIP_UI=true`；支持
  `hour`/`minute`/`days`/`message`/`vibrate`。标准闹钟 API 只保证新增。
- `timer_set`：`AlarmClock.ACTION_SET_TIMER`，`seconds`，默认 `SKIP_UI=true`。
- `calendar_list` / `calendar_events` / `calendar_add` / `calendar_update` /
  `calendar_delete`：CalendarContract。需要 `READ_CALENDAR`/`WRITE_CALENDAR`
  运行时权限；缺权限时先调用 `calendar_request`，用户在系统对话框授权一次，
  之后直接读写，不打开日历界面。
- `dial` / `sms_compose` / `settings_open`：公开 Intent，按语义会打开系统
  界面；不需要 root，但不会静默完成。

`calendar_events` 用 `begin_ms`/`end_ms`（epoch 毫秒）查实例；`calendar_add`
需要 `title`、`begin_ms`、`end_ms`，可选 `calendar_id`、`timezone`、
`description`、`location`、`all_day`、`reminder_minutes`；不传
`calendar_id` 时自动选第一个可写日历。`calendar_update`/`calendar_delete`
用 `event_id`。修改/删除时钟 App 里已有的闹钟不属于标准 API，不能用这套
普通权限完成。

Android 设置页把设备控制拆成三个模式：经典 ADB、无线调试、Root；
并有一个独立的“启用设备控制”开关。选择模式只保存选择，不立即切后端；
打开开关时才调用 `device_backend` 激活。激活失败（经典
adbd 不可达、无线调试没配对/Root 不可用）时开关自动回到关闭状态，设备工具
返回明确错误；不再有“无障碍例外”，设备控制不使用无障碍服务。
返回后自动激活；如果返回时服务仍未开启，开关会关回。关闭开关调用
`device_backend mode=off`，普通设备工具在
`准备后端` 阶段直接返回“device control is disabled”，但 `device_adb_*`
和 `device_backend` 仍可用于重新配置和启用。无线调试模式下，已配对时直接
发现连接端口再启用；未配对时打开开关会自动跳系统无线调试页，同时显示
配对码通知和 App 内配对对话框（部分 ROM 的通知不支持 RemoteInput）。
ADB/无线调试流程不调用 `su`：只有 `WRITE_SECURE_SETTINGS` 已授予时才自动
写系统开关，未授予就让用户手动打开；Root 后端才是 root-only 路径。
`device_adb_status` 额外返回 `enabled` 表示插件运行时的开关状态。

配置示例（Android 普通手机）：

```json
{"id":"tools.device","path":"libagent_plugin_tools_device.so",
 "config":{"backend":"auto"}}
```

无线 ADB 有两种授权模式，由 `adb_auth` 选择：

- `classic`（默认）：内置客户端直接说 ADB wire protocol（CNXN/AUTH/OPEN/WRTE/CLSE），
  默认连 `127.0.0.1:5555`。首次连接会生成 RSA 密钥并触发手机上的“允许 USB 调试”
  确认。端口来自 `adb_host`/`adb_port`，或 `serial` 写成 `host:port`。
- `wireless`：面向 Android 11+ 的“无线调试”。用 `device_adb_pair` 提交系统页面
  的 6 位配对码，客户端完成 TLS 1.3 + SPAKE2 + AES-128-GCM PeerInfo 交换，把
  ADB 公钥写进设备授权列表；之后用同一把 RSA 密钥生成自签名证书连接无线调试
  端口。配对端口是裸 TLS；连接端口先说明文 `CNXN`，adbd 回 `STLS`，客户端回
  `STLS` 后再升级 TLS（AOSP 的 `A_STLS` 流程），之后由 adbd 主动发 `CNXN`。
  配对/连接端口可用 mDNS（`_adb-tls-pairing._tcp` / `_adb-tls-connect._tcp`）
  自动发现，也可手动填 `IP:端口`。状态保存在 ADB 密钥同目录的
  `adb_wireless.json`。TLS 运行时加载系统 `libssl`（Android 上是 BoringSSL，
  与 adbd/adb 客户端同一实现），证书和私钥由 mbedTLS 生成。

`device_adb_status` 返回当前 `auth`/`paired`/端口/GUID；`device_adb_config`
用 `{"auth":"classic"}` 或 `{"auth":"wireless"}` 切换授权方式，
`{"action":"discover"}` 重新发现连接端口，`{"action":"forget"}` 清除配对。
系统侧注意：`AdbDebuggingManager` 的 Wi-Fi 判断可能被两类东西破坏：

1. 开着 Tailscale 等 VPN 时 `getActiveNetworkInfo()` 返回 VPN 类型，日志报
   `Not connected to any wireless network`；临时断开 VPN 即可。
2. LSPosed 模块如果 hook 了系统进程的 `WifiServiceImpl.getConnectionInfo`
   （例如 Portal `moe.fuqiuluo.portal` 的 `WlanHook` 在“模拟 Wi-Fi”开启时
   给系统包返回 MAC/BSSID=`02:00:00:00:00:00`、没有 networkId 的假
   `WifiInfo`），`AdbDebuggingManager` 会认为没连 Wi-Fi，并立刻把
   `adb_wifi_enabled` 写回 0，系统开关打不开。

第 2 种不是本插件的问题。处理方法是去掉该模块的 `system` 作用域（或在模块
里关闭模拟 Wi-Fi），然后重启；Portal 仍可对其它 App 生效。普通手机没有这类
hook 时系统开关正常。设置页配对对话框提供“打开系统设置”和前台服务通知卡：
用户可在系统“使用配对码配对设备”弹窗打开时，下拉通知栏直接输入 6 位码，
不需要切走系统弹窗。无线调试关闭再打开后 adbd 端口会变化；App 监听
`adb_wifi_enabled`，用本机 TCP 校验过滤 mDNS 缓存里的旧端口，自动更新
`adb_wireless.json` 并重连。

ADB 模式只连接**已有**的 adbd（无线调试或手动 `adb tcpip 5555`），不会用 su
去启动 adbd；设备有 Root 时直接用 `device_backend` 的 `root` 模式，Capability
更完整。

无障碍开启方式：系统设置 > 无障碍 > AndroidAgent 设备控制；App 的“设置 >
设备控制”也提供入口。服务需要 `canRetrieveWindowContent`、`canPerformGestures`
和 `canTakeScreenshot`，已在 `res/xml/device_accessibility_service.xml` 声明。

工具：`device_info`、`device_ui`、`device_screenshot`、`device_tap`、
`device_tap_text`、`device_long_press`、`device_swipe`、`device_scroll`、
`device_type`、`device_key`、`device_open`、`device_float`、`device_apps`、`device_shell`、
`device_wait`、`device_play_sound`、`device_virtual`、`device_backend`、`device_adb_status`、
`device_adb_config`、`device_adb_pair`。`device_backend` 在运行期选择
`adb` / `root` / `off`；`root` 需要 root 宿主/su，`adb` 需要已授权的 adb 连接。设备控制不再使用无障碍后端。切换到 `adb` 时只探测已有 adbd 的 `echo` 连通性，连不上就把运行时开关标记为关闭并返回真实错误，不静默回退到无障碍；不会用 su 启动 adbd，设备有 Root 时直接用 `root` 模式。设置页的开关只在激活成功后保持开启，App 下次启动会按保存的模式重新应用。无障碍 `device_ui` 使用真实物理分辨率，遍历所有可读窗口并按面积从大到小输出：每个窗口以 `# window i/n type=... package=... bounds=... focused=...` 开头，浮窗 Agent 和背后的应用会同时出现（`floating=true` 只标应用窗口，系统栏不参与浮窗判定），默认等待 400ms 并跳过零宽零高/重复节点。`device_ui` 支持 `package` 只输出目标包窗口。`device_tap_text` 也跨窗口查找，并跳过坐标在屏幕外的节点（桌面第二页、虚拟化列表），可用 `package` 指定只搜背后应用的窗口；贴边最近任务卡的“更多”会先横向居中卡片，然后在同一窗口重新定位节点（不把位移叠加到旧 bounds 上）。回执带 `matched_bounds`、`target_bounds`、`coord_source=node_bounds|gesture` 和 `occluded_by`；如果目标被更高层窗口（通常是 Agent 浮窗）盖住且 `ACTION_CLICK` 失败，会返回 `occluded` 错误而不是注入一个会打到浮窗上的坐标点击。`device_scroll` 使用目标窗口 bounds 而不是物理屏幕，浮窗模式下默认滚背后的应用，可用 `package` 指定窗口。`device_swipe` 支持 `points`（2..16 个 `[x,y]` 或 `{x,y}`）和 `hold_ms`：多段路径用 `StrokeDescription.continueStroke` 注入，时间轴连续，可做 L 形手势和“上滑后停留看最近任务”；多段/停留需要无障碍，纯 adb 的 `input swipe` 只能两点直线。`device_open` 在浮窗模式下额外加 `FLAG_ACTIVITY_NEW_DOCUMENT|FLAG_ACTIVITY_MULTIPLE_TASK` 和全屏 launch bounds，并用目标应用是否有可见窗口校验，避免把新应用塞进 Agent 的浮窗任务把会话顶掉；adb 后端的 `device_open` 会读 `dumpsys` 回报 `foreground` 和 `foreground_verified`。`device_float`（仅 ADB/root）读取 Agent 窗口真实 frame，按 frame 计算迷你浮窗的可见点击点并点击展开；迷你窗贴边隐藏时尝试点屏幕边缘，已展开时直接返回，全屏时提示走最近任务“更多 → 浮窗”。ADB/root 的 `device_swipe`、`device_scroll`、`device_long_press` 结束后也会自动做同样的检查，ColorOS/realme 迷你窗会立即展开并在回执标 `float_restored:true`；只有窗口在两个方向上都明显小于屏幕时才判定为迷你，分屏和普通小窗不会误触。frame 查询优先用 `dumpsys window windows | grep -A80` 截取窗口段，OEM grep 不支持时再回退完整 dumpsys。不使用 Android freeform，因为 ColorOS 会对 freeform 二次缩放，布局比例不正确。截屏固定抓整块默认显示屏（`full_screen=true`，附带 `screen_width/screen_height`），写入工作区 `.agent/device/`；`device_ui` 返回带 bounds 的紧凑文本，通常先 `device_ui` 再 `device_tap`/`device_tap_text`。无障碍服务和 UiAutomation 助手都启用 `FLAG_REQUEST_ENHANCED_WEB_ACCESSIBILITY`，WebView/浏览器页面内部的文本节点会出现在 `device_ui` 中；仍是自绘/canvas 且没有可读节点时，`device_screenshot` 支持 `attach=true`，把 PNG 作为内部多模态 user 消息注入下一轮模型请求（只对支持图片输入的模型使用），UI 历史会跳过这条内部消息。

`device_virtual` 只负责独立虚拟屏幕的生命周期：`open` 创建（默认 720×1600
@320dpi、PUBLIC），`state` 查询，`return` 把虚拟屏上的应用任务搬回物理屏并
释放，`close` 直接释放。屏幕上的操作不再有单独工具，而是给现有工具加
`display=<id>`：

- `device_ui {display}`：uiauto 助手按 display 读 UI 树（text/desc/id/bounds/
  clickable/editable），和物理屏格式一致。
- `device_screenshot {display, attach}`：`ImageReader` 抓虚拟屏帧，默认
  `attach=true` 交给视觉模型。
- `device_tap` / `device_long_press` / `device_swipe` / `device_scroll` /
  `device_key`：`input -d <display>`。
- `device_type {display, text}`：uiauto 的 `ACTION_SET_TEXT`，支持中文/
  Unicode；没有可读输入框时回退 `input -d text`（仅 ASCII）。
- `device_tap_text {display, text}`：uiauto 按 display 查找节点并点击。
- `device_open {display, package}`：把该应用已有任务整体搬到虚拟屏（保留
  状态，物理屏不再显示，绕过 singleTask/singleInstance 不能开第二实例的
  限制）；没有已有任务时才后台 `am start --display` 并校验。
- `device_wait {display, ms}`：在虚拟屏上等待。

ADB/root 是虚拟屏的最小依赖；无障碍不参与。普通 App 没有
`ACTIVITY_EMBEDDING`/`MANAGE_ACTIVITY_TASKS` 签名权限，直接
`startActivity` 带 `launchDisplayId` 或搬任务会被 `SafeActivityOptions`
拒绝，所以启动/搬任务必须走 adb shell 或 root。截图只需要普通 App 权限；
`ui`/`type`/`tap`/`launch` 需要 adb/root 的 uiauto/input。虚拟屏里的应用仍
共享设备的音频输出、通知和震动；`return` 会把应用交还物理屏，`close` 会
结束其中的应用。

`device_play_sound` 不经过无障碍/ADB/root：App 进程直接用 `AudioTrack` 生成 `source=tone` 提示音（100–12000 Hz、50–10000 ms），或用 `MediaPlayer` 播放 `source=file` 的本地音频文件；`action=stop` 停止由它启动的播放。播放使用媒体音量，设备控制总开关关闭时工具拒绝执行。

内置 ADB 客户端在同一个 App 进程内复用一条持久 TCP/TLS transport，每条命令使用递增 local-id，避免频繁重连导致系统反复弹出“已连接到无线调试”；遇到超时/截断/IO 错误才断开，下一条命令重连。无线调试和经典 ADB 是两个独立后端，无线连接失败只尝试刷新无线端点，绝不回退到 5555；经典 ADB 必须由用户显式选择。adb/root 模式在纯 adb 基础上内嵌 UiAutomation 助手（`scripts/build-uiauto.sh` 生成 JAR 并放入 APK assets；App 启动时同时复制到内部私有目录和 `/sdcard/Android/data/dev.androidagent/files`，debug 版 shell 用 `run-as` 读内部文件，release 版 `run-as` 不可用时从外部私有目录复制到 `/data/local/tmp/aa-uiauto.jar`；由设备上的 `app_process ... uiautomator runtest` 以 shell 身份运行，不依赖用户开启无障碍服务，也不依赖 ADBKeyboard）：`device_ui` 可读多窗口并按 package 过滤，`device_tap_text` 跨窗口精确定位，`device_type` 用 `ACTION_SET_TEXT` 支持中文，`device_key` 的 `select_all`+`delete` 回读选区，`device_swipe` 支持 `points`+`hold_ms`。助手不可用（无 `app_process`、旧系统、写入失败）时回退 `uiautomator dump`/`input`；回执标 `ui_backend=adb-uiautomator` 或 `uiautomator`。无线 TLS 端点连接失败时，先用系统 `NsdManager` 重新解析 `_adb-tls-connect._tcp` 的当前主机/端口（原生 mDNS 在部分 ROM 上会超时），写入 `adb_wireless.json` 后重试连接；仍失败则提示重新配对，不回退经典 adbd。`device_backend` 和 `device_info` 都会报告当前 `ui:` 路径。`device_shell` 只在 adb/su 后端可用；无障碍后端会返回明确错误。所有命令输出都会清除 NUL 字节，避免 `dumpsys` 结果截断 JSON 或 grep。`device_type` 在无障碍后端用 `ACTION_SET_TEXT`，支持中文，`replace=true` 替换整个输入框、`clear=true` 清空；adb/su 后端优先走 UiAutomation 助手的 `ACTION_SET_TEXT`，助手不可用时才用 `input keycombination 113 29`（Ctrl+A）+ `KEYCODE_DEL` 并读回校验。`device_key` 的 `count` 会真正重复执行（删除键一次删除 count 个字符，批量 `ACTION_SET_TEXT` 避免连续逐字写入污染 IME 组合态）。`select_all` 通过 `ACTION_SET_SELECTION` 实现并回读选区，返回 `selected_length` 和 `selection_verified`；之后按 `delete` 会删除整个选区（`deleted`/`selection_used`），不会只删末尾一两个字符。只有 UiAutomation 助手也不可用时，纯 adb 才回退 Ctrl+A，并标 `selection_verified=false`；`notifications` 和数字 83 都可打开通知栏。

### 设备体验补充（2026-11-18）

- **ADB 中文输入**：`device_type` 的 ADB 路径完全自洽，不调用无障碍。根因修复有三层：①助手部署失败时，`run-as` 和 `/sdcard/Android/data/<pkg>/files` 之外的第三条路是用构建期生成的内嵌 base64 分块写入 `/data/local/tmp/aa-uiauto.jar`（每块 6KB），先校验解码长度，源文件可读时再校验 SHA-256；②助手启动方式自动探测并缓存四种形式（`CLASSPATH` / `-Djava.class.path` × `-c` / `-e class`），把每种方式的 stderr 汇总进 `helper_error`；③`type` 带 `x,y` 时先找坐标点最深层可操作节点并 `ACTION_CLICK`/`ACTION_FOCUS`，失败才回退手势，修复自绘输入框上“手势只移动焦点、随后 no_focus”的问题。纯 ADB 只对 ASCII 保留 `input text`/ADBKeyboard 路径；非 ASCII 必须有助手或 IME 桥，不能让 ADB 依赖无障碍。AOSP Android 14/15 的 `base_system.mk` 仍把 `uiautomator` 列入系统镜像，`RunTestCommand` 仍实现 `runtest`；没有证据表明主流 OEM 删除该框架，vivo 的已知问题主要是 dump 内容/无障碍树，而不是命令缺失。`/system/bin/uiautomator runtest` 本身在 AOSP 14/15 的 wrapper 里把 CLASSPATH 固定成 `android.test.runner.jar:uiautomator.jar`，缺 `android.test.base.jar`，会 `ClassNotFound android.test.RepetitiveTest`；所以助手直接走 `app_process` + 完整 CLASSPATH，不调用这个 wrapper。
- **ADB 文本注入 IME 桥**：App 内置零界面的 `AgentImeService`（`InputMethodService`）。adb shell 用 `ime enable`/`ime set` 切到它，再显式广播 `am broadcast -n dev.androidagent/.AgentImeReceiver -a dev.androidagent.ADB_INPUT_TEXT`；IME 通过 `InputConnection.commitText` 写入任意 Unicode，replace/clear 先 `selectAll`，submit 发 Enter，完成后恢复原输入法。接收器用 `android.permission.DUMP` 保护，并检查本 IME 是否是当前默认输入法。`device_type input_backend=ime` 强制走这条；`auto` 在 UiAutomation 助手失败后自动改走它。真机已验证中文写入、清空和恢复输入法。
  - `ime` 不是 IME 本体，而是 `/system/bin/ime` shell 包装，实际执行 `cmd input_method ime ...`；IME 本体是 Android 的 `InputMethodService`/`InputMethodManagerService` 框架。AOSP Android 14/15/16 的 `base_system.mk` 都包含 `ime`，主流手机 ROM 也会保留；Appium 的 UnicodeIME 就在 vivo 机型上用 `ime enable`/`ime set` 工作。即使 ROM 精简掉 `/system/bin/ime`，工具会自动改走 `cmd input_method ime ...`（同一个 InputMethodManagerService 命令）。
  - 适用面：原生 Android 和国内手机 ROM 基本都有 IME 框架和 `ime`/`cmd input_method`；每台手机至少有一个系统 IME，我们的 App 再装一个自己的 IME，不依赖用户当前用的是 Sogou/Gboard/百度。需要 adb shell/root（或 `WRITE_SECURE_SETTINGS`）执行 `ime enable/set`；`am broadcast` 需要 shell 的 DUMP 权限（标准 adb shell 有）。
  - 边界：Android TV/Fire TV/Wear/无头 kiosk 可能没有 `ime` 命令或限制第三方 IME；多用户/工作资料需要对应 `--user`；密码框可能被厂商安全键盘接管；企业/MDM 策略可以禁用第三方 IME。这些场景退回 UiAutomation 助手/ADBKeyboard，或由用户手动处理。
- **列表位置感**：两个后端的 `device_ui` 都会输出 `AccessibilityNodeInfo.CollectionItemInfo` 的 `row=`（1 基）和 `col=`；可滚动容器带 `collection rows=/cols=`。列表项出现时追加 `# list hint`，滚动后比较 row 号可避免重复抄行；总数未知时仍建议维护 seen-text 集合。
- **长任务后台执行**：`device_shell` 新增 `background=true` 和 `log`。命令用 `setsid` 脱离 adb shell，回执返回 `pid` 和日志路径；之后用普通 `device_shell` 轮询 `tail -n 200 <log>`，不再需要切 ~100 秒的前台分片。`setsid` 不存在或启动失败会明确报错。
- **白屏诊断**：无障碍 `device_info` 新增 `window_class`/`activity`（来自最近一次 `TYPE_WINDOW_STATE_CHANGED`），adb 的 `device_info` 新增 `activity=`（`dumpsys activity activities` 的 resumed activity）。没有 shell 的无障碍模式也能区分“停在某个 Activity”与“页面还没加载”。
- **shell 输入提示**：`device_shell` 检测到 `input text` 且命令含非 ASCII 时，在回执里提示改用 `device_type`；检测到 `cmd clipboard` 时提示该命令在多数 ROM 上是空实现。

## tools.browser（系统 WebView DOM 控制）

`tools.browser` 控制 AndroidAgent 聊天页里的悬浮浏览器面板
`BrowserPanel`，底层是 Android 系统 WebView（`com.google.android.webview`
/ OEM WebView 实现）。它不依赖 Chrome、桌面 Playwright 或 CDP，也不要求
目标网页属于某个外部浏览器进程：

- `browser_open`：http(s)/`about:blank`，在聊天浮层里打开面板（约占下半屏，
  聊天仍可见），等待主文档加载或超时返回；`new_tab=true` 在新标签打开；
  省略 `url` 只重新显示收起的浏览器，保留当前标签和页面。
- `browser_tabs`：`list` / `new` / `select` / `close`，每个标签一个独立
  WebView；页面里的 `target=_blank` / `window.open` 也会自动新建标签。
- `browser_state`：URL、标题、loading、progress、后退/前进、当前标签
  索引/数量和标签列表、WebView 视图尺寸与 scale。
- `browser_snapshot`：返回可见交互元素的稳定 `[ref]`（role/name/输入值/
  placeholder/href/disabled/center 坐标）和页面可见正文；iframe 内跨域
  内容不展开。
- `browser_click`：按 snapshot 的 `[ref]` 计算元素中心，再用
  `WebView.dispatchTouchEvent` 注入原生 `ACTION_DOWN/ACTION_UP`。事件走
  Chromium 输入管线，页面看到 `isTrusted=true` 的
  mousedown/mouseup/click，不是 JS `element.click()`/`dispatchEvent`
  合成的假事件；PGZ110 实测日志为 `mousedown:true:BUTTON`、
  `mouseup:true:BUTTON`、`click:true:BUTTON`。
- `browser_type`：按 `[ref]` 先原生触摸聚焦。ASCII 文本用
  `KeyCharacterMap` 生成 `KeyEvent` 逐字符输入，页面看到
  `keydown:true` / `input:true`；非 ASCII 退回 `InputConnection.commitText`
  （WebView 可能把应用侧 commitText 标成 `input:false`，需要严格 trusted
  的站点请拆成 ASCII 或用 `device_type`）。
- `browser_key`：`enter` / `tab` / `escape` / `backspace` / `delete` /
  `space` / 方向键 / `home` / `end` / `pageup` / `pagedown`，用
  `WebView.dispatchKeyEvent`，keydown/keyup 是 trusted。
- `browser_mouse`：`move`（hover）、`click`、`wheel`（dy），按 CSS 坐标；
  hover/wheel 走 `dispatchGenericMotionEvent` 的鼠标管线，click 用已验证
  的原生触摸管线（部分 WebView 对 SOURCE_MOUSE 的 ACTION_DOWN 不配对 click）。
- `browser_eval`：在页面执行 JS 表达式并返回 JSON 结果；页面内容不可信，
  只能用于 snapshot/click/type 无法表达的逻辑。
- `browser_screenshot`：直接把当前 WebView 可见区域画成 PNG 保存到工作区，
  不经过 ADB/root；`attach=true` 可作为视觉上下文附到下一次模型请求。
- `browser_navigate`：`back` / `forward` / `reload` / `close`。

面板由 `NativeAgentActivity` 的浮层槽托管，位于状态栏下方；工具栏地址栏
可以直接改网址，`+` 新建标签，标签条可切换/关闭。`收起`（或关闭最后一个标签）只把面板从浮层
移除，标签和 WebView 保留，聊天浮层上会出现“继续浏览”入口；点它或再次
`browser_open`（可省略 url）恢复。普通
`href` 在当前标签导航，`target=_blank` / `window.open` 会走
`onCreateWindow` 新建标签。返回键优先网页后退，再收起浏览器。Android
系统 WebView 不自带 Chrome DevTools 前端，只有 CDP 调试 socket；需要
完整 F12 时用桌面 `chrome://inspect` 连接，或另行打包 DevTools 前端和
本地 WebSocket 桥。本项目不内置这个前端，因此面板不提供“调试”按钮。

实现边界：App 进程的 `BrowserPanel` 提供可见 WebView，宿主插件只通过
`frontend.android` 的 `browser.control` 接口发 JSON 请求；JNI 用
`event:"browser"` 回调 `BrowserControl.handle`，不把 WebView 类型带进
宿主。浏览器未打开时，除 `browser_open` 外的操作会提示先打开；宿主在
后台或聊天 Activity 已销毁时无法创建面板，需要先把 App 切到前台。点击/
点击/输入/按键/鼠标/求值在 confirm 模式需要确认，在 auto/full 模式直接
执行，不再逐次弹授权框，否则浏览器面板和授权对话框会互相遮挡；页面里的
购买、提交等副作用仍由用户当场观察和停止。

## device.access（设备权限/访问代理）


`device.access` 是设备权限的唯一事实源，不实现设备控制或事件采集：

- 汇总无障碍服务、通知使用权、root/su 可见性、ADB/原始输入后端、相机/活动识别/传感器数量和后台模式；
- 工具 `device_permissions` 返回 JSON 状态，模型可据此告诉用户缺什么权限；
- 工具 `device_permission_request` 打开对应 Android 设置页（无障碍、通知使用权、
  开发者选项/无线调试、应用详情、本 App 的设备控制开关页）；root 只能在
  KernelSU/Magisk 管理器授权；
- 接口 `device.access` 提供 `状态` 和 `请求`，其他插件不必各自探测
  access/adb/su；底层 ADB/root 执行和 `device.input` 仍由 `tools.device` 负责。

## device.sense（设备感知）

`device.sense` 让模型知道手机正在被谁、怎么使用。它不注入输入、不操作界面，
只被动采集并在模型请求时读取；同时通过 `perception.media` 接口把新声音段
交给 `agent.react` 自动附加到下一次模型请求：

- App 进程的 `DeviceSense` 持续记录：
  - 无障碍事件：点击/长按目标、输入框提交的文本（密码框跳过）、滚动、
    窗口/内容变化、通知、悬浮；
  - 通知监听服务：通知标题/正文（需要用户在“通知使用权”里授权
    `AndroidAgent 设备感知`）；
  - 屏幕亮灭、旋转和前台应用。
- `tools.device` 的 `device.input` 接口用当前 ADB/root 后端做被动输入：
  - 无线/经典 ADB 下，`tools.device` 在后台用**独立 ADB transport** 持续
    执行 `getevent -lt`，按 `ABS_MT_POSITION_X/Y`、`ABS_MT_TRACKING_ID`、
    `BTN_TOUCH` 和 `SYN_REPORT` 生成 `down/move/up` 坐标事件；`adb shell`
    在 `input` 组即可读 `/dev/input`，不需要 root。线程只做 socket I/O，
    不调用插件接口；端口变化/后端关闭时停止并重建。
  - 没有 getevent 线程时回退 `dumpsys input` 的 `RecentQueue`（仅部分
    Android 版本带坐标细节；Android 11 的 OnePlus 只有事件摘要）。
  - `device.sense` 在插件主线程调用 `device.input`，通过 `device.control`
    的 `sense_inject` 注入 App 事件环。`available` 只表示 ADB/root 后端
    可用，`streaming` 才表示 getevent 流在采集；只有 App 侧 root
    `getevent` 的 `raw_input=true` 才会跳过 ADB 拉取，避免无 root 设备
    因为后端可用而永远不采集。
  - `root_input` 关闭时跳过这条路径；`capture_keys` 控制物理键。`device.input`
    会忽略 `deviceId=-1` 的事件，这类事件来自 `adb shell input` / 设备工具
    注入，不是用户物理输入。
- 采用“物理输入源优先”的模型：`touch`/`key`/`mouse` 只来自
  `device.input` 的物理设备事件（`deviceId>0`，且 MotionEvent source 为
  TOUCHSCREEN/MOUSE/STYLUS，KeyEvent source 为 KEYBOARD/DPAD）；
  `adb shell input`/设备工具注入的 `deviceId=-1` 事件直接忽略。无障碍的
  点击/滚动/hover 只作为 `content` 上下文，不再冒充人类触摸；输入框文本
  只有在前 2.5 秒内有物理触摸/按键时才提升为 `type`，所以
  `ACTION_SET_TEXT` 不会被当成用户输入。窗口/通知/屏幕事件是设备上下文，
  不声称是某次人类输入。电源键可能被系统消费，音量键能否看到取决于输入系统。
- 事件带全局递增 `seq` 和时间戳，App 保留最近 `max_events` 条；插件按
  `after_seq` 增量拉取，所以模型不在线时也不会丢最近的上下文。
- 工具 `device_activity`：返回最近事件、当前前台应用/屏幕/传感器状态；
  `kinds` 过滤类型（新增 `motion`/`sensor`/`input`），`after_seq` 从
  `next_after` 继续读；`wait_ms` 在有 `after_seq` 时等待游标之后的新事件，
  无游标且已有内容时立即返回。默认不展开每秒产生的 `sound`/`motion`/
  `sensor`/`input` 事件（状态行已有摘要），否则它们会占满默认 100 条把
  触摸挤出窗口；需要时显式传 `kinds`。输出默认 100 条、最多 300 条、
  最多 96 KiB；需要更多历史时用 `after_seq` 分页。
- 工具 `device_sensors`：一次读取传感器/输入设备的当前快照
  （`motion`/`environment`/`steps`/`input`/`available` 可过滤），输出人类
  可读的数值和状态；系统提示里也会自动带同一份摘要。连续变化不需要工具
  轮询，会以事件形式出现。
- 动态提示段 `device.activity`：每次模型请求前刷新，把当前状态和
  **最近 10 分钟的人类活动事件**（触摸/按键/输入/滚动/窗口/通知/屏幕/
  视觉）拼进系统提示；连续传感器/声音只在状态行给摘要，避免刷屏挤掉
  触摸。`prompt_max_chars` 默认 12000、上限 24000，超出预算时才截断并
  提示用工具分页。事件默认在连续 2 次请求里出现（`prompt_repeat_steps`，
  0–10），之后从提示中遗忘；模型需要旧活动时自己调用 `device_activity`
  分页读取。回合内工具步骤之间的新活动仍会出现在下一次请求里。
- 实现约束：官方插件 SDK 是单线程的，插件不能在自建线程里并发调用
  `调用插件接口`。本插件因此在工具/提示回调（插件主线程）里同步向
  `frontend.android` 的 `device.control` 发 `sense_poll`，不启动后台轮询
  线程。App 侧的采集仍在 Java 线程持续进行。
- 没有 `frontend.android`（桌面宿主）或 App 未启动时，工具返回明确的
  不可用说明；有历史状态时继续展示最后一次快照并带 `last_error`。

- “屏幕内容变化（视觉检测）”开启后，`device.sense` 约每 1.5 秒通过
  ADB/root 在设备上执行 `screencap -p | md5sum`，只比较帧哈希，不传输图片；
  屏幕静止时没有事件，变化只在状态行累计 `screen changed N times; last …`。
  模型延迟是秒级，因此不逐帧注入视觉事件；需要细节时再调用
  `device_screenshot attach=true` 看当前画面。它不是视频流或边缘检测，
  只负责“发现变化”。
- ADB/root 后端下，`device_activity include_ui=true` 会附带当前 UI 树摘要
  （class/text/desc/resource-id/bounds/clickable/editable），不需要无障碍；
  模型可用触摸坐标对照 bounds 找到控件，也可用 `device_ui` 读完整树。
- “环境声音（听觉）/系统声音”开启后，`AudioSense`（麦克风）和
  `PlaybackAudioSense`（MediaProjection 系统播放）持续保留最近 120 秒
  声音段，计算 RMS/dBFS、过零率和声音起止。每个模型请求前
  `agent.react` 通过 `perception.media` 接口自动取“上一请求到当前请求”
  的新声音段，作为内部音频消息附加到请求；模型无需主动调用工具。
  `device_audio` 只用于回听更早的 `since_ms` 区间，`attach=true` 仍可
  手动附加。发送的是原始音频，模型可据此判断文字、语气和情绪，而不是
  本地转写成文字。音频附件只在产生它的那次模型请求中发送，历史内部
  消息不再重发音频；生成的 WAV 超过 10 分钟由 App 清理。仅 OpenAI
  兼容的 `input_audio` 端点支持音频；Anthropic 当前不接受音频。不保存/
  上传音频，不做语音识别。
- “摄像头（拍照/视觉输入）”开启并授予 `CAMERA` 后，工具 `device_camera`
  用 Camera2 按需打开一次相机、拍一张 JPEG（可指定 `lens=back|front` 和
  `max_dim`），拍完立即关闭，不做预览或持续采集。照片写入
  `<filesDir>/workspace/sense-camera/`，超过 10 分钟或超过 24 张自动清理。
  `attach=true`（默认）会把照片作为内部多模态 user 消息附加到下一次模型
  请求，让支持图片输入的模型看到画面；不需要无障碍、ADB 或 root。设备
  感知总开关或该类别关闭时工具直接返回 `camera_disabled`，未授权时返回
  `camera_permission_denied`。
- “运动与姿态传感器”开启后，`SensorSense` 以 `SENSOR_DELAY_NORMAL`
  采样加速度、陀螺仪、旋转矢量和步数（磁力计只用于可用性探测；步数需要
  `ACTIVITY_RECOGNITION`），在本机做低通滤波后输出语义状态：
  `still`/`moving`/`active`、`screen up`/`screen down`/`upright`/`tilted`、
  `portrait`/`landscape`、倾斜角、动态加速度 g、角速度 °/s、朝向角；
  同时产生 `motion` 事件（拿起点亮、晃动、翻面、显著运动、静止/恢复
  运动），阈值和节流都在 App 侧完成，不把原始高频采样塞给模型。
- “环境传感器”开启后采样光照、距离、气压、环境温度和相对湿度；心率
  只在设备存在心率传感器且授予 `BODY_SENSORS` 时读取。光照按
  dark/dim/indoor/bright/daylight 分级，距离产生 near/far 事件，气压/
  温湿度只在明显变化且超过 30 秒时写事件。
- 输入设备始终枚举：`SensorSense` 用 `InputManager` 列出触摸屏、触控笔、
  键盘、鼠标、触控板、手柄、摇杆、DPAD、轨迹球、旋钮和虚拟设备，连接/
  断开写成 `input` 事件。root `getevent -lt` 路径额外解析设备能力
  （`getevent -p`）：手柄按键/摇杆/扳机/十字键、触控笔笔尖/压感/倾斜/
  侧键、鼠标滚轮、耳机插入/拔出、翻盖、平板模式、镜头盖等 `EV_SW`
  开关都会成为模型可读的 `input` 事件；设备名（如 Xbox 手柄、耳机孔）
  会带在文本里。没有 root 时仍保留输入设备列表和无障碍层的触摸/按键。
- 解析配置只保留插件级 `enabled`/`prompt`/`root_input`/`max_events`/
  `prompt_max_chars`/`prompt_repeat_steps`。触摸、物理键盘、鼠标、输入文本、
  界面/控件、通知、屏幕状态、屏幕内容变化（视觉检测）、环境声音（听觉）、
  系统声音、摄像头、运动与姿态传感器、环境传感器这 13 类采集由 Android
  设置页“感知类别”独立开关控制，开关写入 App 偏好并同步给
  `DeviceSense`；插件不再用配置覆盖这些类别。通知监听/无障碍服务/root/
  录音/投屏/相机/活动识别/身体传感器任缺一时，对应来源标记为不可观测，
  其他来源仍工作。

## context.recall（历史回忆）

`agent.core` 内置 `memory_recall` 工具，让模型主动查询早先对话。搜索范围包括会话 `.archive.jsonl` 和当前会话 `.jsonl`，因此 provider 上下文视图里被省略的旧工具输出、旧工具调用参数仍可检索；返回内容按相关度排序，单条正文最多 4000 字节，默认 6 条、最多 20 条。provider 省略旧工具输出时会留下 `use memory_recall` 提示。

## runtime.background（后台运行）

独立插件，负责 Android 后台运行时控制面，不实现 Agent 业务：

- 工具：`background_status`、`background_start`、`background_stop`、
  `background_open_settings`。
- `background_open_settings` 打开系统里本应用的后台/耗电设置页，让用户开启
  厂商自己的“允许后台运行/允许应用后台行为”。这部分不是 Android 公共 API：
  App 前端会按候选页尝试直接打开；系统未导出的按应用页普通 App 无权启动，
  回退到标准应用详情页（用户再点“耗电管理/电池”）。插件不依赖某个厂商的
  页面。仅在普通模式下需要，root 宿主不经过厂商冻结。
- 通过 `frontend.android` 的 `background.control` 启停 App 的
  `AgentForegroundService`；服务在 App 主进程，显示常驻通知并持有
  partial WakeLock。宿主是 App fork 出的子进程，Activity 销毁时若服务仍在
  前台不会关停宿主。
- 普通模式必须有 `POST_NOTIFICATIONS`；未授权时开关不会置为开启，
  `background_start` 返回错误。开关真实反映“前台服务正在前台 + 宿主存活”，
  不再用“服务进程存在”冒充保活。
- 后台只有两种模式：`root`（Root 宿主，无需前台服务）和 `normal`（普通宿主 + 前台服务 + 电池优化白名单）。
- `adb` / `root` 属于设备控制后端，不是后台运行模式；无障碍只是 `device.sense` 的可选增强，不影响设备控制或后台开关。
- root 模式：宿主用 KSU 显式 su 授权启动为 UID 0，`setsid` 脱离 App；
  App 被 `force-stop` 后宿主继续运行，重新打开 App 时 attach 到同一宿主。
  插件在 root 宿主里启动权限修正线程，把 workspace 文件 chown 到 App UID。
- `frontend.android` 在 root 模式下提供 `host-ui.sock` 服务器、`host.lock`
  单实例锁和 `attach` 协议；非 root 模式保持 App 监听、frontend 连接。
- 不自动重启、不拉起被杀宿主、不做 START_STICKY/persistent 系统应用。
- root 模式下宿主和所有插件 runner 都是 UID 0，包含 MCP/shell；启用前需确认安全影响。

## 测试

测试只有两种形态：

- `add_agent_unit_test`：纯库/单模块测试，不链接宿主编排器，也不执行任何插件代码。覆盖 support、配置、Provider 解析、附件、diff、token 估算、metadata 等。
- `add_agent_process_test`：编译宿主进程管理源码，插件只通过 `.so` runner 加载；`test_process_plugin` 验证工具调用、热插拔和 runner 崩溃隔离，`test_device` 验证设备工具协议，`test_sense` 用假 `frontend.android` 验证感知事件、`after_seq`、动态提示段注册/注销和 `device.access` 的 `device_permissions` 状态工具。

新增插件时，先在 `plugins/CMakeLists.txt` 生成独立 `.so`，再加入进程插件测试或纯库测试；不要把能力插件源码静态链接进测试二进制，也不要恢复 `PLUGIN_HOST_INPROCESS_TEST` 的 Agent 测试路径。通用宿主自身的低层内核单元测试仍属于宿主项目，不在 Agent 测试里执行插件业务代码。

## 命名

- 项目自有函数、字段、参数、局部变量一律中文。
- 必须保留 ASCII 的只有：`main`、`SDL_main`、`ag_plugin_descriptor`、`ag_plugin_v2` 类型名、第三方 API。
- 工具名、Provider 名、事件名、JSON 字段是外部协议标识，保持 ASCII。
