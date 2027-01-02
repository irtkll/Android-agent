# 变更清单（2026-11-06）

## 多代理团队协作、自主模式按删除确认与预编译宿主解耦（0.7.28，2027-01-02）

- 版本 0.7.28（versionCode 95）。
- 新增 `agent.team` 插件：隐藏成员会话、ECDSA P-256 身份与签名、25 个 `team_*` 工具经 `runtime-tools` 多提供者注入、按工作区+会话的动态身份提示段、`session/turn-complete` 事件驱动成员唤醒；支持消息/任务/角色/组织树/选举/资源声明原语。
- 基础设施：`runtime-tools` 多提供者按会话动态注入、带会话上下文的动态提示段（`prompt.add_dynamic_context`）、`session.runtime` 内部隐藏会话与回合结束外部事件；JNI 回调拆成交互/设备/浏览器三个通道，避免授权弹窗堵住设备工具。
- 自主模式收窄为“只有实际删除文件才确认”：新增 `工具调用会删除文件`，`shell_run`/`device_shell` 按命令参数识别删除操作，`pkg` 按 remove/clean 参数识别，其他工具按名称判断；`full` 跳过授权，`browser_*`/`job_kill`/`net_fetch` 等不再标记破坏性。
- 解耦闭源通用插件宿主：仓库内 `third_party/plugin_host/` 提供预编译 SDK 头文件与静态库、`plugin_host`、`plugin_host_testkit`、`plugin_host_support_client` 和 Android `libagent_host_exec.so`（x86_64/arm64-v8a）；CMake 改用 IMPORTED 目标，不再 `add_subdirectory` 宿主源码；测试改走 `tests/test_host_api.h` 与 testkit；检查脚本本地化（自带 ABI/唯一宿主/内核边界检查）。
- 新增 `packages/agent-container` 研究包：用户态 binder 驱动 `binderd`、线路协议与容器路线文档；Android 调试包新增仅 debug 的 `DebugToolReceiver` 广播入口。
- 测试 35/35 通过，插件 ABI 检查通过。
- APK 使用项目内 debug keystore 签名，正式分发请替换签名。

## 慢调用不占分发线程，后台工具续跑与宿主加固（0.7.27，2026-12-27）

- 版本 0.7.27（versionCode 94）。
- 进程插件 SDK 的 `agent.tool/execute` 改为延迟回复 + 工作线程执行（并发上限 16），分发线程立即返回；工作线程发往宿主的事件先入有界出站队列，由 SDK 主线程发送。响应超 IPC 上限或依赖边停用时立即回错误，不再等满 120 秒。
- 新增 `设置插件调用超时`：控制面状态查询用短超时（3 秒 / 2 秒 / App 侧 20 秒），不被长工具拖住；`ask_user` 与 `agent.tool/execute` 放宽到 30 分钟，提问工具标记 `始终同步`，不进入 2 秒后台窗口。
- `agent.react` 用 `结果代` 替代 `运行代数` 判定后台结果；续跑改由 `session-runtime` 起正式回合，并补回合收尾的挂起位与消息配对；后台工具面板改读 `tool_tasks` / `ReAct列出工具输出`，移除 `jobs` 插件与 `shell_run background=true`。
- `session.history_chunk` 按 512 KiB 分块返回长历史；`agent.domain add_tool` 补传 `destructive` / `always_sync` / `enabled`；`session_runtime` 排队消息遇 `AG_ERR_LIMIT` 重试、代理销毁放到解锁后避免死锁。
- 检查点恢复改为先复制后清理，自动检查点只保留最近 20 个；Anthropic 不再发送 `temperature` 且 `完成用量` 幂等；`fs_edit` 超长路径报明确错误；设备助手探测加 45 秒总预算。
- Android：`frontend_android` 加 5 秒发送超时、`SO_PEERCRED` UID 校验和 `0600` 权限；JNI `查询宿主版本` 按请求 id 跳过事件帧、超时不再误杀宿主，启动前回收遗留宿主并校验 `/proc/<pid>/cmdline`；提问等待放宽到 30 分钟；`AgentRuntimeHost.stopPump` 防止关闭后自动重启；发送前置检查统一到所有发送分支；主线程直接执行授权收尾避免 ANR。
- 测试 34/34 通过，新增双慢工具、同步慢工具、迟到结果、无上下文不续跑、大响应与历史分块等用例。

## 无线端口漂移自动重连与闹钟权限（0.7.25，2026-12-04）

- 版本 0.7.25（versionCode 92）。
- `执行设备命令` 在无线 ADB 连接失败时自动调用 `刷新无线端点`（mDNS + 已配对密钥探测）并重试一次，不再需要模型手动调用 `device_backend adb`；认证/握手失败不走重试，直接进入重新配对。
- 端点刷新/重试写入运行日志：`device: adb command failed (...); endpoint refreshed, retrying`；Nsd 结果也追加到运行日志，便于定位端口漂移。
- AndroidManifest 增加 `com.android.alarm.permission.SET_ALARM`，`device_system alarm_set/timer_set` 不再因缺权限失败。
- 摄像头/麦克风感知开关未打开属于设置状态，不是权限缺失；raw_input 无 root、浮窗仅 ColorOS 属于能力边界。

## 移除感知轮询，恢复事件驱动（0.7.24，2026-12-04）

- 版本 0.7.24（versionCode 91）。
- 移除 0.7.15 加的自动输入框轮询：它在每次 `device.sense` 刷新时跑一次 uiautomator 助手，助手在部分状态会等到 60 秒，卡住 `device_activity`，宿主随后等满 120 秒，所有工具一起超时。
- 设备感知继续使用系统事件回调：文本/界面来自 App 的 `AccessibilityService` 事件，通知来自 `NotificationListenerService`；无障碍由 0.7.17 的 `device_self_grant` 通过 ADB 自动注册，不需要手动点。
- 删除 `device.input focused_text` 轮询接口；项目规则明确禁止定时 dump/轮询作为感知来源（见 AGENTS.md、docs/design.md）。
- 0.7.23 的 getevent 失败退避、0.7.22 的端口逐个验证、0.7.21 的插件看门狗继续保留。

## getevent 失败退避，修复工具全部超时（0.7.23，2026-12-04）

- 版本 0.7.23（versionCode 90）。
- tombstone/进程状态显示 `tools.device` 的 getevent 线程在无线连接失败时以 `R` 状态每秒消耗约 1 秒 CPU：`adb执行` 立即失败后 while 循环没有退避，持续重连把 adbd 打满，导致主线程的工具调用也排队超时。
- getevent 循环现在在 `adb执行` 失败后 sleep 1 秒；成功但 150ms 内提前返回也 sleep 500ms。正常 `timeout 1 getevent` 本身约 1 秒，不受影响。
- 这修复“插件还在但所有工具超时、CPU 被 getevent 线程占满”的状态；不需要手动重启插件。

## 无线端口发现逐个验证（0.7.22，2026-12-04）

- 版本 0.7.22（versionCode 89）。
- `NsdManager` 不再拿到第一个 `_adb-tls-connect` 结果就停：同一台设备可能同时广播旧/新端口，现在会把所有解析到的端口逐个交给 App，用 `set_port` + `device_backend` 验证；某个端口能连上就停止，避免 41887 这类过期 mDNS 记录覆盖当前 37039。
- 配合 5 秒 `tools.device` 看门狗：插件被停用会自动重新启用，ADB 状态读取不再永久 -17。
- 已配对时连接失败只重连/重新发现，不弹配对（0.7.18 起）。

## tools.device 停用自动恢复看门狗（0.7.21，2026-12-04）

- 版本 0.7.21（versionCode 88）。
- 之前 0.7.18 的 self-grant 内存崩溃把 `tools.device` 写进 `host.json` 的 `disabled_plugins`；0.7.19 修了崩溃，但这份停用状态会跨启动保留，表现为“插件先运行、随后消失、ADB 状态全部 -17”。
- 现在 App 的 pump 每 5 秒检查一次 `tools.device` 是否被停用；即使设备控制开关是关的，也会通过插件管理重新启用，恢复 ADB 状态读取能力。启动和打开设备控制开关时也会立即纠正。
- 这样可以自动清掉旧崩溃留下的停用状态，不需要手动去插件管理里重新打开。

## 自动恢复被停用的 tools.device（0.7.20，2026-12-04）

- 版本 0.7.20（versionCode 87）。
- 设备控制开关打开时，如果 `tools.device` 被宿主写进 `disabled_plugins`，App 会在启动/激活前调用插件管理重新启用它；不再出现“插件一开始运行、随后消失，ADB 状态全部 -17”。
- 设置页打开设备控制前也会先纠正插件状态，避免上次 runner 异常留下的 `disabled_plugins` 把后续所有 ADB 工具卡死。
- 配合 0.7.19 的 self-grant 内存修复，ADB 状态、设备控制、感知权限授权不再互相拖死。

## 修复 ADB 自动授权导致 tools.device 崩溃停用（0.7.19，2026-12-04）

- 版本 0.7.19（versionCode 86）。
- 修复 `device_self_grant` 把字符串字面量传给 `工具文本` 的问题：`工具文本` 接管指针，插件退出/下一次调用时对字面量 `free`，Scudo 报 `corrupted chunk header` 并 SIGABRT，整个 `tools.device` runner 被杀，宿主随即停用该插件。
- 这解释了“ADB 状态读取失败、工具调用失败、设备感知不可用、点开关又跳到无障碍”：self-grant 一崩，tools.device 就被停用，后续所有 ADB 状态/后端调用都是 `-17`，UI 只能回退到系统无障碍设置。
- 现在 self-grant 用 `strdup` 分配输出文本；插件不再崩溃。构建路径/SHA 变化时仍会清掉旧的 `disabled_plugins`，安装新版本后 tools.device 会重新加载。

## 已配对只重连，不再重复配对（0.7.18，2026-12-04）

- 版本 0.7.18（versionCode 85）。
- 已配对（`paired=true` 且系统配对列表仍保留本 App key）时，`device_backend` 连接失败只重新发现连接端口，不再自动弹出配对对话框；只有未配对或认证/握手被撤销时才进入配对流程。
- `device_adb_config discover` 和 `刷新无线端点` 现在会用已配对密钥真正打开一次 ADB shell 验证端口；mDNS/Nsd 返回的旧端口不再被写回，避免反复连接 40845 这类过期端口。
- 原生 mDNS 拿不到有效端口时，设置页会调用系统 `NsdManager` 重新发现 `_adb-tls-connect._tcp`，回调里 `set_port` + `device_backend` 并恢复设备控制开关。

## ADB 自动授权感知权限（0.7.17，2026-12-04）

- 版本 0.7.17（versionCode 84）。
- 新增 `device_self_grant`：用当前 ADB/root 后端的 shell 身份，把本 App 的 `DeviceAccessibilityService` / `AgentNotificationListenerService` **合并**进系统 `enabled_accessibility_services` / `enabled_notification_listeners`，不覆盖其他服务。
- 设置页在 ADB 后端可用时，点“输入法输入文本/界面窗口和控件/通知”会优先通过 ADB 自动授权，授权后自动打开类别；ADB 不可用或授权失败才回退到系统设置页。
- 通知监听仍需要系统通知使用权，但不再要求用户手动进设置点开关；无障碍同理。用户显式关闭类别时不会撤销系统授权。

## 虚拟屏图像回调崩溃修复（0.7.16，2026-12-04）

- 版本 0.7.16（versionCode 83）。
- 修复虚拟屏测试期间 App 进程 SIGSEGV：tombstone 指向 `VirtualScreen.处理图像`（ImageReader 回调）。关闭虚拟屏时 `ImageReader.close()` 已让 Image 的 ByteBuffer 失效，回调仍在 `copyPixelsFromBuffer`，导致 native 越界崩溃；同时原代码对 `rowStride`/`pixelStride` 只做宽松的补充像素计算，异常 stride 也会越界。
- 现在帧复制与 `释放锁定` 共用同一把锁，`关闭中` 标志/读取器身份校验后才复制；复制前校验 `pixelStride == 4`、`rowStride` 合法且 buffer 容量足够，非法帧直接丢弃并记录 `last_error`。
- 这是“测试期间软件停止运行、通知卡片还在”的实际原因：崩溃的是 App 进程的 `virtual-screen` 线程，前台服务/通知可能在进程重启后继续存在。

## 输入框文本临时轮询（0.7.15，已于 0.7.24 移除）

- 版本 0.7.15（versionCode 82）。
- 该版本曾新增 `device.input focused_text` 并让 `device.sense` 在请求时轮询 uiautomator；这与项目“感知必须事件驱动、禁止轮询”的规则冲突，已在 0.7.24 移除。文本/界面事件继续走无障碍事件回调。

## 虚拟屏与感知测试修复（0.7.14，2026-12-04）

- 版本 0.7.14（versionCode 81）。
- 修复 `device_tap_text display=<虚拟屏>` 仍读取物理屏窗口的问题：uiauto 助手按 `display` 选择 `getWindowsOnAllDisplays()` 的窗口列表和屏幕矩形；`device_ui`/`device_tap` 的行为不变。
- 禁止 `device_open`/`device_virtual launch` 把 AndroidAgent 自己启动到虚拟屏：关闭虚拟屏会连带销毁当前会话 Activity，表现为“软件停止运行但通知还在”。目标包是宿主 App 时直接返回 `invalid_target`。
- `device_open display=` 的任务确认等待从 0.7s/1.0s 放宽到 1.2s/1.5s，减少“应用已起来但回执说无任务”的误报。
- 宿主子进程被 LMK/异常杀掉时，App 的 pump 会自动重建宿主（最多 5 次），不再出现界面还在但 Agent/工具完全停止响应、通知卡片仍挂着的情况。
- 设置页说明补充：无障碍/通知使用权只用于**被动感知**，`device_*` 控制仍走 ADB，不需要无障碍。

## 对齐 Shizuku：连接端口只用 Nsd/mDNS（0.7.13，2026-12-04）

- 版本 0.7.13（versionCode 80）。
- 移除无线调试**连接端口**的本机扫描：连接端口只来自系统属性 `service.adb.tls.port`、`NsdManager`/`_adb-tls-connect._tcp`（App 启动/无线调试变化时）或用户显式 `set_port`。不再扫描 32768–60999。
- 配对端口同样只走 `NsdManager`/`_adb-tls-pairing._tcp` 或手动 `IP:端口`（0.7.12 已移除配对扫描）。
- 保留 `device_adb_config set_port` 和保存的端点作为确定性手动兜底；nsd/mDNS 成功时自动更新。

## 无线配对简化（0.7.12，2026-12-04）

- 版本 0.7.12（versionCode 79）。
- 移除配对端口的本机扫描兜底：配对只使用系统 `NsdManager` 发现 `_adb-tls-pairing._tcp` 得到的端口，或用户在配对卡片里手动填写的 `IP:端口`。不再扫描 32768–60999 并逐个尝试配对协议，避免多等几秒和误试。
- 连接端口（`_adb-tls-connect._tcp` / 无线调试主页那个端口）的自愈扫描保留，用于 adbd 重启后找不到当前连接端口；它只探测 TCP + 已配对密钥，不涉及配对码。

## 无线配对通知与 getevent 线程崩溃修复（0.7.11，2026-12-04）

- 版本 0.7.11（versionCode 78）。
- 修复 `tools.device` runner 在 getevent 采集线程退出时 SIGSEGV：`adb_tls关闭` 会 `dlclose(libssl)`，Bionic 随后执行 OpenSSL 的线程局部析构函数时跳进已卸载代码。现在 libssl 以 `RTLD_NODELETE` 常驻，线程正常退出不再打崩插件。
- 配套修复：插件崩溃后宿主会把 `tools.device` 写进 `disabled_plugins`；debug/release 共用 versionCode 时旧禁用状态会被带进新构建，导致后续 `device_adb_pair`/`device_backend` 全部 `-17`。现在插件路径或 SHA-256 变化时清空旧禁用列表。
- 无线配对按 Shizuku 的方式使用系统 `NsdManager` 发现 `_adb-tls-pairing._tcp`，缓存配对端口并传给通知里的配对码入口；在通知里只输 6 位码即可配对，不再依赖原生 mDNS。配对对话框仍保留手动 `IP:端口` 输入和本机端口扫描兜底。
- 配对失败回执带真实状态码，不再只显示“配对失败”。

## 设备工具阻塞与总开关响应修复（0.7.10，2026-12-04）

- 版本 0.7.10（versionCode 77）。
- ADB TCP 连接改为非阻塞 connect + 5 秒上限，避免掉线/换 IP 时内核 connect 挂几十秒到两分钟，把 `tools.device` runner 占满。
- 无线激活/验证不在开关路径做长时间 mDNS 或端口扫描，失败快速返回；只在显式 `device_backend` 失败后做一次有上限的端点刷新（系统属性 → 4 秒 mDNS → 2 秒回环扫描），避免 `tools.device` runner 被长操作占满。
- 设备控制开关只在后端验证成功后保持开启；连接期间开关保持关闭并立即显示“正在连接”，不再出现灰色开启状态等待。
- 端口缺失/失效时直接失败并自动打开系统无线调试页和配对卡片，不再只显示一行错误。
- App 启动后的设备后端激活只执行一次 `device_backend`；失败就自动关闭设备控制开关并提示。NsdManager 仍在启动时后台发现端口。
- NsdManager 发现的端点统一使用 `127.0.0.1`；读取旧配对时若主机是本机网卡地址或私有 IPv4 也迁回 loopback，避免 Wi-Fi IP 变化后保存的 LAN 端点长时间不可达。
- ADB 被动触摸改用持续 `getevent -lt` 流（`adb shell` 在 input 组即可读 `/dev/input`，不需要 root），按 ABS_MT 坐标/按压状态生成 down/move/up；Android 11 的 `dumpsys input` RecentQueue 只有事件摘要、没有坐标，不能作为唯一来源。getevent 使用独立 ADB transport，不占工具命令的持久连接。
- `device.input status` 新增 `streaming`；`available` 只表示后端可用，不再被误读成 App 侧原始输入流。
- 设置页感知类别依赖不满足时不再显示成点不动的灰色开关：点击“输入法输入文本/界面窗口和控件”会打开无障碍设置，点击“通知”会打开通知使用权设置，授权返回后自动打开该类别；视觉检测依赖 ADB 截图而不是无障碍。
- `device_activity` 默认不再展开每秒产生的 `sound`/`motion`/`sensor`/`input` 事件，动态提示段也只保留人类活动类型；需要连续传感器数据时显式传 `kinds`。避免声音/传感器刷屏把触摸挤出提示或默认 100 条窗口。
- 设备感知提示段保留最近 10 分钟的活动；更早事件保留在事件环里，模型需要时用 `device_activity` 主动查询，不把历史无限重复塞进每次上下文。
- 修复 `device.sense` 把 ADB 后端“可用”误当成 App 侧 root getevent 流已开启，导致 ADB 后端一就绪就跳过 `dumpsys input` 拉取、无 root 设备永远收不到触摸的问题；现在只按 `device.access` 的真实 `raw_input` 跳过。
- ADB 输入拉取失败后的退避从 30 秒缩短到 2–5 秒，后端刚连上时下一轮就能重新采集。
- 无线端点新增本机回环端口扫描兜底：mDNS/系统属性都拿不到当前端口时，扫描临时端口并用已配对密钥做一次 ADB shell 探测；只在本机、显式发现/激活路径执行，10 秒退避。
- 无线配对主机是本机网卡、私有 IPv4 或 Tailscale `100.64.0.0/10` 时统一改写成 `127.0.0.1`；发现新端口时关闭旧 TLS transport，避免继续复用死连接。
- ADB STLS/握手等待从 15/60 秒收紧到 5/15 秒，避免未授权或半死连接把 `tools.device` runner 占住两分钟。
- `sense_inject` 增加 5 秒超时，App 卡顿时不会把 `device.sense` 和宿主控制面一起拖住。
- `device.input` 的 `status/recent/ui/hash` 读接口不再触发 ADB 连接：后端未就绪时立即返回，连接只由 `device_backend` 建立。避免 `device.sense`/`device.access` 轮询把 `tools.device` runner 占满。
- 日志改为每次 App 运行一份：`files/logs/AndroidAgent-<设备>-<启动时间>.log`，App 启动头、设备控制诊断和宿主输出都追加到同一个文件；宿主重启也追加，不新建日志。
- 设置页“导出运行日志”列出所有运行日志，支持多选；导出的文件名本身包含设备名和启动时间。
- 设备感知子开关按真实依赖判断：触摸/按键/鼠标依赖 ADB 后端，文本/界面依赖无障碍，通知依赖通知使用权，视觉依赖 ADB 截图。依赖不满足时开关仍可点击，会打开对应系统设置；授权返回后自动打开该类别。
- 修复 ADB `device.input` 注入后把 `raw_input` 置 true、导致插件误以为 root getevent 已存在而停止拉取的问题；ADB 注入不再改变 root getevent 状态，触摸/按键可持续采集。
- `device_key volume_up/volume_down` 改为调用已经验证可用的 App 侧 `device_system volume_adjust`，不再依赖部分 ROM 不生效的 keyevent。
- `device_open` 增加 `fresh` 参数，虚拟屏启动独立任务时使用；提示词补充音量、虚拟屏任务复用和 return/close 的用法。

## 设备感知总开关与无线端点恢复（0.7.9，2026-12-04）

- 版本 0.7.9（versionCode 76）。
- 设备感知总开关改为只启停采集，不再调用插件管理启停 `device.sense` 插件；插件保持加载，避免每次开关都重启 runner 和短暂丢失感知工具。总开关也不再因为 ADB 精确输入不可用而显示关闭或拒绝开启。
- 感知类别子开关按各自依赖判断：触摸/按键/鼠标需要精确输入或 root getevent，文本/界面/视觉需要无障碍，通知需要通知使用权；运动/环境传感器、摄像头和声音不依赖这些条件。已打开的类别即使依赖暂时失效也允许关闭。
- 配对通知先检查 `POST_NOTIFICATIONS`/通知渠道；通知不可用时不强制跳系统设置，保留 App 内配对卡片并请求权限，避免“既没有通知也没有配对卡片”。
- 设置页先完成首帧，再延迟发起 ADB/权限查询，减少打开设置时的卡顿。
- 宿主日志每次启动轮转 `host.log` 到 `host.log.prev`，新文件带启动时间和 build id 头；一次启动只出现一组插件加载记录。
- 设备工具查询在宿主/插件 runner 启动期遇到 `-17`/`-1` 或空响应时自动重试一次，避免设置页把启动中的宿主误判为插件不可用。
- 无线 ADB 连接失败时不再回退到经典 5555：无线调试和经典 ADB 是两个独立后端，失败只报告无线端点问题。
- 原生 mDNS 超时时改用系统 `NsdManager` 解析当前无线调试端点（含主机地址），写入 `adb_wireless.json` 后重试连接；端口扫描范围扩到 Android 临时端口 `32768..60999`。
- 修复 `device_adb_config action=set_port` 在未配对时把 `paired` 写回 true 的问题：未配对时直接返回需要配对，系统发现结果不能复活已删除的配对。
- 诊断日志新增 `adb_status`、`discover`、`backend`、`nsd endpoint` 行，便于定位无线连接失败阶段。

## 配对失败导航与诊断日志（0.7.8，2026-12-03）

- 版本 0.7.8（versionCode 75）。
- 修复删除无线配对后设备控制开关“灰色开启等待、最后只提示无法启动、不跳转配对”的问题：`device_adb_status` 现在从 `adb_wireless.json` 刷新状态，不再返回启动时的过期 `paired=true`；确认未配对时激活流程直接进入配对对话框并打开系统无线调试设置，不再先等 mDNS 或回退 5555。
- 未配对时 `device_adb_config discover`、`刷新无线端点`、`扫描本机ADB端口`、`同步无线端口` 不再尝试旧端点或把 `paired` 写回 true。
- 设置页新增“导出诊断日志”：包含版本/设备/后端状态、`adb_wireless.json`、设备控制激活日志、`host.log` 尾部、脱敏偏好；通过系统分享导出，不含模型 API Key 和 ADB 私钥。
- 设置页工具失败提示带工具名和 status，便于定位空错误。

## 无线配对删除后的恢复（0.7.7，2026-12-03）

- 版本 0.7.7（versionCode 74）。
- 修复 `device_adb_config action=forget` 把认证方式改成 classic、随后继续尝试 5555 导致 `adb read timeout` 的问题：现在保留 wireless 认证，关闭旧连接，并立即返回“wireless adb is not paired yet; re-pair”的可操作错误。
- `准备后端` 在无线已准备状态下核对 `adb_wireless.json`；文件被删除/清空或 `paired=false` 时清除缓存的 TLS 连接和 `已准备`，直接提示重新配对，不再使用旧端点。
- `同步无线端口` / `刷新无线端点` / `扫描本机ADB端口` 不再仅凭系统 TLS 端口把 `paired` 重新写回 true；只有已配对配置才更新端口，避免删除配对后被自动“复活”。
- 无线连接出现认证/握手/连接关闭类失败时标记配对失效、关闭旧连接并返回明确错误；设置页工具失败会带上工具名和 status，不再只显示“工具调用失败”。

## 设备感知、虚拟屏幕与 ADB-only 设备控制（0.7.6，2026-12-03）

- 版本 0.7.6（versionCode 73）。
- 设备感知扩展：新增运动/环境传感器类别、`SensorSense` 语义状态（运动/姿态/光照/距离/气压/温湿度/步数/心率）、`device_sensors` 工具；输入设备枚举与 root getevent 手柄/触控笔/开关事件；摄像头感知类别和 `device_camera`。
- 设备控制新增声音输出 `device_play_sound`（提示音/本地文件，支持 stop）。
- 新增独立 PUBLIC 虚拟屏 `device_virtual`（open/state/return/close），配合现有 `device_*` 工具的 `display` 参数操作；uiauto 助手支持 `getWindowsOnAllDisplays`/display，虚拟屏 UI 树与中文输入走 ADB，不再依赖 App 无障碍。
- 设备控制后端收敛为 ADB/root：移除 accessibility 控制后端和对应测试，`auto` 在 Android 上也走 ADB；App 无障碍服务只保留给 `device.sense`/`device.access`。
- `device_open display=<id>` 默认把已有应用任务整体搬到虚拟屏（保留状态，绕过单实例限制）；任务完成后 `device_virtual action=return` 把应用任务搬回物理屏并释放虚拟屏。
- 提示词优先使用虚拟屏：`device_* {display}` 操作，物理屏工具只用于必须使用设备本身的场景。

## 屏幕无关的工具设计（2026-12-03）

- 现有设备工具统一增加 `display` 参数：`device_ui`/`device_screenshot`/`device_tap`/`device_long_press`/`device_swipe`/`device_scroll`/`device_type`/`device_key`/`device_open`/`device_tap_text`/`device_wait` 共用同一套参数，`0`/省略为物理屏，`device_virtual open` 返回的 id 为虚拟屏；不再为虚拟屏单独维护一套操作工具。
- `device_virtual` 收敛为生命周期：`open`/`state`/`return`/`close`；`return` 把虚拟屏上的应用任务搬回物理屏并释放。
- 设备控制后端收敛为 ADB/root：删除 `accessibility` 控制后端和对应测试；`auto` 在 Android 上也走 ADB。App 的无障碍服务只保留给 `device.sense`/`device.access`，不再参与设备操作。
- `prompt.default` 提示模型优先在虚拟屏上用 `device_* {display}` 操作应用，完成后 `device_virtual action=return` 交还物理屏。

## 独立虚拟屏幕（2026-12-03）

- 新增 `VirtualScreen`：App 进程创建并持有私有 `VirtualDisplay`（默认 720×1600 @320dpi，`ImageReader` 直接取帧），用户继续使用物理屏幕；`device.control` 新增 `virtual_screen` 的 create/launch/screenshot/close/state op。
- `tools.device` 新增 `device_virtual` 工具：`open/close/state` 管理屏幕，`launch` 用 `am start --display <id>` 启动应用（adb shell/root 持有 `INTERNAL_SYSTEM_WINDOW`；无障碍后端不可启动），`screenshot` 默认 `attach=true` 把画面交给视觉模型，`tap/swipe/long_press/key/type` 用 `input -d <id>` 注入；坐标基于虚拟屏幕截图。
- 虚拟屏幕应用不在物理屏幕的无障碍树里，按“截图 → 视觉定位 → 坐标输入”工作；`type` 只支持可打印 ASCII。
- 虚拟屏保持 PUBLIC，但 UI/输入改为 **ADB-only**：扩展 uiauto 助手支持 `getWindowsOnAllDisplays()` 和 `display` 参数，`device_virtual action=ui` 直接读虚拟屏 UI 树，`type` 用 uiauto 的 `ACTION_SET_TEXT` 支持中文，`tap/swipe/long_press/key` 走 `input -d`。不再需要 App 的无障碍服务。
- 新增 `device_virtual action=return`：任务完成后把虚拟屏上的任务用 `am display move-stack` 全部搬回默认显示器，再释放虚拟屏；`close` 仍只释放（其中的应用结束）。
- `prompt.default` 增加规则：控制应用时优先使用 `device_virtual`，物理屏 `device_*` 只在必须使用设备本身或用户明确要求时使用；虚拟屏任务完成后调用 `action=return` 把应用交还物理屏。
- `launch` 默认优先把应用已有任务用 `am display move-stack` 整体搬到虚拟屏（保留状态，物理屏不再显示），从而绕过 singleTask/singleInstance 不能开第二实例的限制；实测 Bilibili 漫画任务搬家后正常渲染和操作。没有已有任务时才后台 `am start --display` 并用 `am stack list` 校验；`fresh=true` 强制新实例。启动/搬任务仍需要 adb shell 或 root。
- 真机验证：设置应用在虚拟屏启动、滑动/点击导航、ASCII 文字输入、720×1600 JPEG 抓帧均正常，物理屏幕不受影响。

## 全量传感器与输入设备感知（2026-12-03）

- 新增 `SensorSense`：以 `SENSOR_DELAY_NORMAL` 采样加速度、陀螺仪、旋转矢量、步数、显著运动/静止检测，以及光照、距离、气压、温湿度和心率（有传感器且授权时）；本机低通滤波后输出 `still/moving/active`、`screen up/down`、`upright/tilted`、`portrait/landscape`、倾斜角、加速度、角速度、朝向角等语义状态，并产生 `motion`/`sensor` 事件（拿起、晃动、翻面、显著运动、near/far、光照分级、步数里程碑等），避免把高频原始采样塞给模型。
- 设置页新增“运动与姿态传感器”“环境传感器”两个感知类别（默认关闭）；分别按需申请 `ACTIVITY_RECOGNITION`（步数）和 `BODY_SENSORS`（心率）。
- `InputManager` 枚举所有输入设备（触摸屏、触控笔、键盘、鼠标、触控板、手柄、摇杆、DPAD、轨迹球、旋钮等），连接/断开写入 `input` 事件。
- root `getevent` 路径扩展为按设备能力解析（`getevent -p`）：手柄按键/摇杆/扳机/十字键、触控笔压感/倾斜/侧键、鼠标滚轮、耳机/翻盖/平板模式/镜头盖等 `EV_SW` 开关都会成为模型可读事件，并带设备名。
- `device.sense` 新增工具 `device_sensors`，并在系统提示和 `device_activity` 状态行中加入运动/姿态、环境、步数、输入设备摘要；`device_activity` 事件类型新增 `motion`/`sensor`/`input`。

## 设备声音输出与摄像头感知（2026-12-03）

- `tools.device` 新增 `device_play_sound`：App 进程用 `AudioTrack` 生成提示音（`source=tone`，100–12000 Hz、50–10000 ms）或用 `MediaPlayer` 播放本地音频文件（`source=file`+`path`），`action=stop` 停止播放；走媒体音量，不经无障碍/ADB/root，仍受设备控制总开关约束。
- `device.sense` 新增“摄像头”感知类别和 `device_camera` 工具：Camera2 按需打开一次相机拍 JPEG（`lens=back|front`、`max_dim`），拍完立即关闭；`attach=true`（默认）把照片作为内部多模态消息附加到下一次模型请求。需要 `CAMERA` 权限，类别默认关闭；未开启/未授权分别返回 `camera_disabled` / `camera_permission_denied`。
- `DeviceSense` 权限回执新增 `camera_available`/`camera_granted`/`camera_capture`，随 `device_permissions` 一起暴露。

## 聊天性能与“本轮修改”UI（0.7.5，2026-12-03）

- 版本 0.7.5（versionCode 72）。
- 折叠进“工作过程”的消息不再进入 RecyclerView（按可见消息建索引），避免大量 0 高度行参与测量/绑定；长时间运行后上下滑动明显更稳。
- 聊天列表关闭 item 动画，开启 `setHasFixedSize`、增大 view cache，并预取 4 条。
- “本轮修改”卡片改为文件列表：卡片里只保留路径、+/- 和入口，点击文件打开独立差异面板；面板用 RecyclerView 按行虚拟化（行号 + `+/-` + 行级底色），1684 行的大 diff 也只创建屏幕内的十几行 View。
- `Message.fileSummary` 不再预先解析每个文件的 diff；`Message.diff` 不再构造带行号的格式化文本和行内高亮，只在事件到达时做一次行扫描统计，完整渲染延后到打开差异面板。
- 工作过程时间线最多渲染最近 120 步；每条思考/工具/回复的详情改为展开时才渲染，避免一次 bind 构造大量 span。
- 折叠状态的 DIFF 只着色前 12 行。
- 全局换成「墨曜 · Jade」深色设计系统：近黑分层表面（#07090C → #1F262F）+ 青玉主色 #7BEAC5，用层次而不是到处描边区分卡片；启动图标、品牌球、用量环、diff、工具输出同步同一套配色。
- 顶部改为品牌球 + 当前会话名 + 项目副标题（青玉圆点 + 下拉箭头）；右上角固定会话抽屉、新建、更多三个入口，轨迹/任务/感知/设置收进更多菜单。
- 空会话加入品牌球光晕、任务说明和四个可一键填入的起步建议；有消息后自动隐藏，不再用占位气泡。
- 消息流重做：用户气泡改为青玉描边深绿气泡，助手消息改为品牌球 + AGENT 标签 + 全宽 Markdown；工作过程/工具/推理/差异统一为 16dp 圆角低对比卡片，工具详情用等宽代码块，折叠箭头统一为 ›/⌄。
- 输入区拆成两层：悬浮圆角输入卡只放附件、输入和发送/停止按钮；模型/思考/模式药丸与用量环移到卡片下方的工具条，输入区不再三层堆叠。
- 会话列表从满屏 BottomSheet 改为左侧滑出抽屉：固定标题和底部“新建会话”，整行点击切换，当前会话有青玉标记；空闲时点击会话直接切换，不再每次都弹确认。
- 其他底部面板统一 28dp 顶部圆角、拖拽条、19sp 标题和圆形关闭按钮；任务/轨迹/感知共用同一头部样式。
- 设置页同步：section 收敛为 20dp 圆角无描边卡片，字段改为内嵌深色输入井，按钮统一药丸形，接口格式选中态改为青玉色；工作区路径在未配置时回退到默认 workspace。
- 开启 `enableOnBackInvokedCallback`，移除 `NativeSettingsActivity` 的旧 `onBackPressed` 覆盖。
- 设置页改为半透明窗口 + 自定义返回滑动：边缘手势时整页跟手右移、露出聊天页，取消回弹，松手滑出后关闭；返回箭头也走同一动画。
- 给运行轨迹、感知、后台任务、插件管理、会话列表等 BottomSheetDialog 注册 `OnBackAnimationCallback`：API 34+ 返回手势时面板跟手下滑，取消回弹，松手关闭；API 33 用普通 callback 兜底。
- 模拟器 40 轮长会话实测：连续 fling 后 modern janky frames 0.93%，90 分位 18ms。
- 修复设备控制开关开启后长时间无响应：系统无线调试开关关闭时，旧链路会先等 6 秒 mDNS 发现超时，再把“发现不到端口”误判为需要配对，最后才打开系统设置。现在会先读本地 `adb_wifi_enabled`，关闭时立即打开无线调试设置，不再跑 ADB 状态/发现；返回时若已打开则自动继续启用。
- 已配对但 mDNS 发现失败不再进入配对页；`device_adb_config discover` 和无线端点刷新在 `service.adb.tls.port` 已知时直接使用该端口，跳过 4–6 秒 mDNS 等待。

## PROOT 容器（2026-12-03）

- 从 Termux 转换并上传 `proot` 5.1.107.104 及其依赖 `libtalloc` 2.5.0、`libandroid-shmem` 0.7；`repo.json` 现在 59 个包。
- `proot` 注册了 `PROOT_LOADER=@{PREFIX}/libexec/proot/loader` 和 `PROOT_TMP_DIR=@{PREFIX}/../tmp`，不依赖 Termux 目录。
- 真机 App UID 验证：`proot --version` 和 `proot -r / /system/bin/sh` 正常；可运行 aarch64 Linux rootfs，x86_64 仍需 qemu/桌面环境。
- 技能文档新增 PROOT 容器用法。

## APK 精简与初始化修复（0.7.4，2026-12-03）

- 版本 0.7.4（versionCode 71）；恢复 `yyjson`/`mbedTLS` 共享库，APK 3.76 MiB。
- 根因不是共享库本身：0.7.2 第一版缺少 `$ORIGIN` RUNPATH，插件 runner 首次加载失败后宿主把插件写入 `disabled_plugins` 并持久化；后续即使依赖已修好，旧禁用列表仍导致 Agent 初始化失败。
- 0.7.4 保留共享库并给插件、宿主、`agentnative` 和 mbedTLS 库加 `$ORIGIN`；配合 0.7.3 的 `build_id` 重置逻辑，清空旧配置后 15 个插件全部加载，UI/聊天正常。
- 真机验证：干净启动和“旧构建遗留禁用列表”升级两种场景均正常。

## APK 精简（0.7.3，2026-12-03）

- 版本 0.7.3（versionCode 70）；release APK 从 6.26 MiB 降到 5.38 MiB（-14%）。
- `classes.dex` 使用 legacy packaging 压缩；APK 不再打包 `sdk_example_*.so` 测试插件。
- Release 改用 `-Oz` + `-Wl,--icf=safe`；`mbedtls`/`yyjson` 仍保留 `-O3`，并移除会污染全局 CFLAGS 的 `-O3`。
- 撤回 0.7.2 的 `yyjson`/`mbedTLS` 共享库方案：插件 runner 进程无法稳定解析同目录依赖，导致 `nativeInit failed`。两者恢复静态链接。
- 修复升级后插件仍被禁用：App 生成 `host.json` 时记录 `build_id`，构建号变化后不再继承旧 `disabled_plugins`；从 0.7.2 升级会自动恢复被误停用的插件。
- 真机验证：启动后 `AgentRuntimeHost` 无初始化错误，宿主正常加载 `agent.core` 和全部插件；模拟旧构建遗留禁用列表后升级，`disabled_plugins` 自动清空。

## GCC 16.2.0 Android 宿主工具链（0.7.1，2026-12-03）

- 版本 0.7.1（versionCode 68）。
- 新增 `gcc` 包：真正的 GCC 16.2.0 驱动 + `cc1`，运行在 Android aarch64/bionic 上，不是 Clang wrapper。
- 构建方式：NDK r30 Clang 21 作为宿主编译器；`--host/--target=aarch64-linux-android28`；GMP/MPFR/MPC 用 NDK Clang 为 Android 重建；GNU binutils 2.45 同时构建 x86 target 版和 Android 宿主版；生成文件 `gcc/Makefile` 的 `PICFLAG/LD_PICFLAG` 改为 `-fPIE/-pie` 以通过 LLD。
- 目标侧使用 NDK bionic sysroot（去掉头文件 Clang 专用宏）、compiler-rt builtins 作为 `libgcc.a`、Android `crtbegin_dynamic/crtend_android` 和 PIE 链接；GCC 驱动默认加 `-fno-use-linker-plugin -fPIE -pie -Wl,-dynamic-linker,/system/bin/linker64`。
- 真机验证：`gcc --version` 输出 `GCC 16.2.0`；`gcc hello.c -o hello` 成功，`./hello` 打印 `hello gcc on android`。
- 已上传 `gcc-16.2.0.tar.gz` 到 Gitee `toolchain-v2`，`repo.json` 现在 56 个包；`pkg -S gcc` 可安装。当前是 Android 动态 bionic 宿主版，只启用 C 前端，暂不支持 C++，不是静态版。
- 新增 Android 宿主交叉 GCC：`gcc-mingw64`（target `x86_64-w64-mingw32`）和 `gcc-mingw32`（target `i686-w64-mingw32`）。安装后分别提供 `x86_64-w64-mingw32-gcc` / `i686-w64-mingw32-gcc`，可同时安装并与 Android `gcc` 共存；真机已验证 `win.c -> MS PE32+ executable`。
- 新增 Linux 交叉 GCC 16.2.0：`gcc-linux64`（`x86_64-linux-gnu`）、`gcc-linux32`（`i686-linux-gnu`）、`gcc-linux-arm64`（`aarch64-linux-gnu`）、`gcc-linux-armhf`（`arm-linux-gnueabihf`）。每包自带目标 binutils、私有 glibc sysroot（x86 用宿主 glibc 2.42，arm 用 Debian 2.43）和配套 libgcc/CRT，入口为 `<target>-gcc`；四个包和 Android `gcc`、MinGW 包可同时安装。真机 App UID + 执行垫片已验证四种 target 均能编译；x86_64/i686 产物已在 Linux 主机实际运行。
- Linux 交叉包使用 `--hard-dereference` 打包（避免 Android toybox/busybox tar 的硬链接兼容问题），并去掉 x86_64 sysroot CRT 的 `.sframe` 段以避免 binutils 2.45 告警；每目标的 `as`/`ld`/`xgcc` 都放在目标私有目录，不占用共享 `bin` 名。

## 普通 App 系统能力（0.7.0，2026-12-02）

- 版本 0.7.0（versionCode 67）。
- 新增 `device_system` 工具，走 App 进程普通权限，不需要 root/ADB/无障碍后端：
  - `volume_get/set/adjust`：AudioManager 直接改媒体/闹钟/通知/铃声/系统音量，不弹音量面板。
  - `alarm_set`：`AlarmClock.ACTION_SET_ALARM` + `SKIP_UI`；支持小时/分钟/重复日/标签/振动。
  - `timer_set`：`ACTION_SET_TIMER` + `SKIP_UI`。
  - `calendar_list/events/add/update/delete`：CalendarContract 直接读写日程；首次需要 `READ_CALENDAR`/`WRITE_CALENDAR` 运行时授权（`calendar_request`）。
  - `dial/sms_compose/settings_open`：公开 Intent，按语义打开系统界面。
- Java 前端新增 `SystemActions`，`DeviceControl.handle` 先处理 `system` 请求，再回落到无障碍服务；不依赖设备控制开关，也不要求无障碍服务开启。
- 新增 `READ_CALENDAR`、`WRITE_CALENDAR`、`MODIFY_AUDIO_SETTINGS` 清单权限；日历只在首次使用时请求授权。
- 真机验证：音量读取、日历列日历、在本地日历新增/修改/删除测试日程均成功；通过 `device_tool_probe` 验证 `device_system` 工具链。
- 修复 App 进程被杀后 `frontend.android` 被宿主误标为停用：构造启动配置时继续过滤该 ID，并在 `AgentRuntimeHost.ensureStarted()` 复用已存活宿主时检查一次，发现停用就重新启用。依赖它的 `tools.device`/`device.sense`/`runtime.background` 是可选依赖，不会被级联停用，只是前端相关能力降级。
- 标准 `AlarmClock` API 只保证新增闹钟；修改/删除时钟 App 里已有闹钟仍需 OEM 接口、无障碍或 root。

## 独立依赖包与转换工具（0.6.0，2026-12-02）

- 版本 0.6.0（versionCode 66）。

- `pkg` 只解析我们的 `repo.json` 和 `.tar.gz`，不读取 `.deb`；安装前校验 SHA-256，解包前拒绝绝对路径、绝对链接和逃出包根的 `..`。
- 包格式新增可选 `dir` 字段：带 `dir` 的包安装到共享前缀（转换包统一用 `<toolchain>/usr`），安装时合并而不是整目录替换；`installed.json` 记录每个包的文件列表，卸载只删除本包拥有、且没有被其他包共用的文件。没有 `dir` 的旧式包仍安装到独立的 `pkg/<name>-<version>`。
- `scripts/build-toolchain-bundles.py` 成为通用转换工具：`--package` 可重复指定任意 Termux 包，递归解析 `Depends`/`Pre-Depends`/`Provides` 和 `a | b` 备选依赖；闭包里的**每个包**各自生成 `<name>-<version>.tar.gz`，`repo.json` 写入我们的 `deps` 边。`jq` 与 `oniguruma`、`openssh` 与 `openssl`/`libedit` 等都是独立包，可单独安装/升级/卸载。`--output` 指定仓库目录，`--base-url` 指定下载前缀，`--mirror` 换 Termux 镜像，`--no-trim` 保留文档/语言文件。
- 本地转换后可直接 `pkg -Sy --repo file:///tmp/aa-repo/repo.json`；`--package` 模式未给 `--base-url` 时自动写 `file://` 地址。转换脚本随 APK 技能目录分发为 `skills/工具链/convert_termux.py`，真机上用工具链里的 Python 跑通了 `jq` + `oniguruma` 拆分转换。
- Gitee 已上传 49 个拆分包到新 Release `toolchain-v2`（35.5 MB），`repo.json` 已切换到 `toolchain-v2`；`toolchain-v1` 保留旧 bundle。`python` 和 `python-pip` 也拆成两个包，避免依赖环。
- 卸载会检查反向依赖并拒绝删除仍被其他包需要的依赖；包装脚本和共享文件被多个包提供时不会误删。
- 验证：`agent_test_pkg` 增加共享前缀依赖安装、`deps` 顺序、文件列表查询、单包卸载保护、共享文件/包装脚本共存的测试；全量 33/33 通过。

## 安卓操作资料库（2026-12-02）

- 新增模型可读的安卓操作知识库：`skills/安卓操作手册.md` 作为入口（识别 ROM/导航方式、通用动作表、设置搜索关键词、安全边界），`skills/安卓操作/` 下 12 个分册覆盖通用手势、Android 10→17 版本差异、小米 HyperOS 4/MIUI、OPPO ColorOS 17/realme UI 7、vivo OriginOS 7/iQOO、荣耀 MagicOS 11、三星 One UI 9、一加 OxygenOS 16/Pixel Android 17/Nothing OS 5/Moto/Sony/ASUS/HMD、华为 EMUI 16/HarmonyOS 7（含纯血 NEXT 差异）、魅族 Flyme 12/中兴/联想/传音等、平板/折叠屏/多任务、设置检索与自动化排障。
- `skills` 插件支持配置全局技能目录（`global`）：`skill_list` 合并工作区与全局目录，`skill_read` 优先工作区同名文件；Android 清单配置 `<filesDir>/skills`。
- APK 构建用 Gradle `syncSkills` 任务把仓库 `skills/` 打进 assets；`AgentBridge` 启动时递归复制到 `<filesDir>/skills`，跨工作区可用，且不覆盖工作区用户技能。
- 真机验证：`skill_list` 列出全局技能，`skill_read` 可读取 `安卓操作/03-小米-HyperOS-MIUI.md` 等子路径。

## 设备端工具链可用性（2026-12-02）

- 新增 Android 执行垫片 `platform/android/exec_shim.c`（`libagent_execshim.so`）：App 启动时复制到稳定的 `<filesDir>/execshim/`，`tools.shell`/`jobs`/`tools.pkg` runner 通过 `LD_PRELOAD` 加载。垫片拦截 `execve/execv/execvp/execvpe/execl*/posix_spawn*`，把工具链根目录和当前 workspace 内的 ELF 交给 `/system/bin/linker64`、`#!` 脚本交给系统 sh；Termux 绝对前缀 shebang 映射到当前包根，`/usr/bin/env` 按 PATH 解析。子进程继承垫片，因此 `make`、编译器 driver、git helper、pip 子进程、venv 和编译产物都能启动。
- 包装脚本改为先起一个带垫片的子 sh 再 exec 目标，修复 `pip` 等脚本被当成 ELF 交给 linker64 的 `bad ELF magic`；ELF 走 linker64 前先把相对路径（`./a.out`）归一化为绝对路径，避免 linker 直接报 `expected absolute path`。
- App 级工具链新增预编译自包含包：busybox 1.38.0、git 2.56.1、CPython 3.14.10（stdlib + pip）；由 Termux aarch64 `.deb` 连依赖闭包合并、重写绝对符号链接、去掉 man/doc，生成 `repo.json` 和 `.tar.gz`。真机验证：`python3` 的 ssl/sqlite3/ctypes/curses、`pip install six`、`git init/commit/log`、`git ls-remote https://...` 全部可用；workspace 内的 ELF 也可直接执行。
- 解包安全检查支持包内 `..` 符号链接：按词法解析链接目标，只有逃出包根才拒绝；绝对路径和绝对链接目标仍拒绝。
- `repo.json` 的 `env` 支持 `@{PREFIX}` 安装期替换（`PYTHONHOME`、`GIT_EXEC_PATH`、`GIT_TEMPLATE_DIR`、`LD_LIBRARY_PATH` 等）；包装脚本统一导出 `PREFIX/PATH/HOME/TMPDIR` 和垫片变量。
- `tools.shell`/`jobs`/`tools.pkg` 的插件配置新增 `root`/`shim`，runner 以空环境启动时由插件自行建立工具链环境；`shell_run` 的子 sh 还会注入当前 `AG_EXEC_WORKSPACE`。
- 蓝奏云镜像已上线：busybox/git/python 和索引上传到文件夹 `https://wwbqu.lanzoum.com/b004jxqwub`（密码 `arck`），索引为 `repo.json.txt`（蓝奏云不允许 `.json`）。`pkg` 新增分享页解析：`acw_sc__v2` 反爬 Cookie、`isngis`/文件 ID、`apifile2.woozooo.com/ajaxfile.php` 换直链、fragment `#pwd=` 密码、HTTP gzip 解压；分享 URL 可直接作为 `repo_url` 或包 `url`。高频下载时蓝奏云可能返回“网络异常”验证页，此时明确报错，稍后重试或使用 `fallback`。
- 公共索引：`https://wwbqu.lanzoum.com/i7osD4i2af6b#pwd=7gv0`；Android/桌面插件清单默认已配置。x86_64 包和编译器（TCC/GCC）留待后续。
- Gitee 备用源上线：公开仓库 `https://gitee.com/eeeeei/androidagent-toolchain`（Release `toolchain-v1` 含三个包），默认索引改为 Gitee raw `repo.json`，包 `url` 仍首选蓝奏云、`fallback` 指向 Gitee Release。Gitee 对低安全评级账号禁止发布公开内容，已由用户开启 TOTP 2FA 后完成转公开。

## 设备端工具链（2026-12-01）

- 新增 `tools.pkg` 插件，提供 `net_fetch` 和 yay/pacman 风格的 `pkg`：`-Sy`、`-Ss`、`-Si`、`-S`、`-Sw`、`-Syu`、`-Q`、`-Qi`、`-Ql`、`-R`、`-Sc`，支持 `--repo`、`--needed`、`--print`、`--downloadonly`。
- 工具只装一份：Android 用 App 级共享目录 `<filesDir>/toolchain`（插件配置 `root` 注入），桌面用 `$XDG_DATA_HOME/androidagent/toolchain`，不再每个工作区重复安装；安装前强制校验 SHA-256，`tar.gz` 解包前用 `tar -tzf` 拒绝绝对路径和 `..`，按 `arch` 过滤 ABI。
- Android 上的 `bin/<命令>` 是包装脚本，内部 `/system/bin/linker64 <真实路径> "$@"`：不 exec App 数据文件、不改 targetSdk、不需要 root/ADB；桌面/Linux 直接 exec。
- 新增 `agent_test_pkg`：覆盖仓库同步、搜索、信息、打印、安装（SHA-256 + 解包 + 包装脚本）、查询、卸载、清理和 `net_fetch` 本地路径。
- `net_fetch` 支持 HTTP(S)、重定向、大小上限、SHA-256，并额外支持 `file://`/本地路径。
- 优先复用 Termux/its-pointless 等已有预编译原生二进制；`repo.json` 的 `url` 默认放蓝奏云加速地址，`fallback`/`mirror` 放上游；`pkg` 下载失败会自动回退，两者校验同一个 SHA-256。
- 蓝奏云分享页解析当时尚未完成；busybox/CPython/git 预编译包随后在 2026-12-02 完成，GCC 仍推迟。
- 宿主 x86_64 的 `sha256_x86_64.S` 给中文符号加引号（clang 的集成汇编器不接受未加引号的 UTF-8 标识符），Android x86_64 继续由 NDK clang 直接汇编，不再依赖宿主 gcc（修复在 `Universal-Plugin-Host` 仓库）。

## 聊天 Markdown 渲染（2026-12-01）

- 助手消息补齐 Markwon 扩展：GFM 表格、`~~删除线~~`、任务列表复选框和纯文本链接自动识别；此前只接 `markwon:core`，表格会以竖线原文出现。
- 新增 `MarkdownRenderer` 统一主题：标题按字号/字重分级并去掉默认下划线，表格使用表头着色、奇偶行底色和细网格线，代码块/行内代码用独立底色，引用块用主色竖条，链接不再带下划线。
- 正文 `setTextIsSelectable(true)` 会占住 movement method，导致链接只变色不可点；渲染完显式设置 `LinkMovementMethod`，长按选择仍可用。
- 表格改为单 `TextView` 网格布局（`MarkdownTable` 切分 + `MarkdownBodyView`）：Markwon 的 `TableRowSpan` 是 `ReplacementSpan`，单元格文字不在 `Spannable` 里，长按选不中；改成整条消息一个 `TextView`，表格用制表符 + `TabStopSpan` 排成列，行底色/网格线由 `LineBackgroundSpan` 逐行绘制。单元格文字是真实字符，长按可以跨单元格拖动选择，“全选”也会选中表格；复制出来是制表符分隔的文本，可直接粘进表格软件。列宽按内容比例分配，放不下时压缩换行。嵌套在引用/列表里的表格仍由 Markwon 兜底渲染。

## 设备体验优化（2026-11-18）

- 触摸/键鼠感知不再只给模型 8 条摘要：动态提示段现在把保留窗口内的全部活动事件拼进系统提示（默认 12000 字符、上限 24000），事件仍按 `prompt_repeat_steps` 在连续请求后遗忘；`device_activity` 默认返回 100 条、最多 300 条/96 KiB，可用 `after_seq` 分页。设备有 root 时 App 侧 `DeviceSense` 重新启动 `su -c getevent -lt` 持续采集物理输入（触摸移动约 80ms、鼠标约 100ms 合并），`device.input` 的 `dumpsys input` 只作为无 root 兜底，避免 `RecentQueue` 只保留几十条；App 事件环默认保留 2000 条。
- 修复文件系统变化对用户不可见：`添加上下文钩子` 之前用普通调用 ID 发 `hook.add`，宿主回传的事件环 fd 永远没被 SDK 登记，导致 `frontend.android` 订阅成功但收不到任何 `filesystem/changed`。改为走 `插件SDK_订阅钩子` 内部调用后，Shell `cat > file`、外部进程写入和 fs 工具写入都会实时生成聊天里的 diff 卡片和“本轮修改”摘要。
- 修复默认项目下 `file_diff` 仍被界面丢弃：C 侧工作区经过 `realpath`，应用命名空间里 `/data/user/0` 会解析成 `/data/data`，而 App 偏好保存的是 `/data/user/0/...`；`NativeAgentActivity` 用字符串 `equals` 过滤工作区，默认项目的所有文件变化事件被静默丢掉。现改为按规范路径比较（`getCanonicalPath`），别名路径视为同一目录；`同步宿主工作区` 也改用同一判断，避免每次启动重复调用 `set_workspace`。
- 文件修改在重开会话后保留：会话 JSONL 只存模型消息，diff 卡片和“本轮修改”摘要原本只活在界面内存里，重新点进会话就消失。现在 App 在收到 `file_diff` 时按“会话 + 用户消息序号”写入私有旁路记录（`filesDir/session_changes/<会话>.json`），恢复历史时在折叠“工作过程”之前把 diff 插回对应回合并重建摘要；重新生成会删除该回合记录，删除会话会清理旁路文件。同一次界面刷新仍走原路径，避免重复卡片。
- 旁路缺失时用检查点净差异兜底：升级前已经发生的回合没有事件记录，重开会话仍然看不到修改。历史恢复发现该会话没有旁路文件时，执行 `changes diff` 对照本轮起点检查点取净差异，把每个文件作为 diff 插回最后一个回合并生成“本轮修改”，同时写回旁路，后续重开不再依赖“最新检查点”。
- `observe` 和“本轮修改”不再记录 Shell 临时文件：`mksh` 的 heredoc/here-string 会在 `TMPDIR` 建 `shXXXX.tmp`，命令结束后即消失，之前会出现在 diff 卡片和摘要里。临时文件判断从 `.tmp.` 扩展到文件名以 `.tmp` 结尾。

- 设置页“设备感知”拆出 7 个独立感知类别开关：屏幕触摸/手势、物理键盘、鼠标、输入法文本、界面/窗口/控件、通知、屏幕状态；每个开关写入 App 偏好并实时同步给 `DeviceSense`，关闭后对应事件不再采集/记录。总开关只负责启用插件和停止/开始采集，不再依赖后台服务。
- 修复设置页“接口格式”切换不生效：`运行时重建空闲` 现在真正销毁空闲 Agent 再重建，`agent.domain` 的 provider 变更检查不会因为旧 Agent 实例继续拒绝；OpenAI/Anthropic 按钮补 `checkable` 和自动保存监听。感知类别子开关现在只在设备感知总开关真正打开时可用。
- 新增第 8 个“屏幕内容变化（视觉检测）”开关：开启后约每 1.5 秒通过 ADB/root 在设备上执行 `screencap -p | md5sum`，只比较帧哈希，静止时无事件，变化只在状态行累计次数/最后时间，不逐帧注入事件；模型需要细节时用 `device_screenshot attach=true` 看当前画面。考虑模型秒级延迟，不做实时视频流/边缘检测。
- 新增第 9/10 个“环境声音（听觉）/系统声音”开关：`AudioSense` 用 `AudioRecord` 计算 RMS/dBFS、过零率和声音起止，`PlaybackAudioSense` 通过 MediaProjection 采集系统播放，两者都按声音段保留最近 120 秒。每个模型请求前 `agent.react` 通过新的 `perception.media` 接口自动取“上一请求到当前请求”的新声音段并作为内部音频消息附加，模型无需调用工具；`device_audio` 保留给模型回听更早的 `since_ms` 区间。发送原始音频而不是只发文字，模型可同时判断内容、语气和情绪；OpenAI 兼容 provider 新增 `input_audio`，Anthropic 当前不支持音频。不保存/上传音频，也不做本地语音识别。
- `device_activity` 新增 `include_ui=true`：通过 ADB/root 的 `uiautomator` + `dumpsys window/activity` 附带当前 UI 节点（class/text/desc/resource-id/bounds/clickable/editable），不需要无障碍；触摸坐标可按 bounds 对应到控件，页面内容也可直接读取。App 内部业务结果仍只能通过 UI/视觉变化观察。

- **ADB 中文输入**：`device_type` 的 ADB 路径保持自洽，不调用无障碍。根因修复有三处：一是助手部署——release 包不能 `run-as`、shell 又读不到 `/sdcard/Android/data/<pkg>/files` 时，用构建期生成的内嵌 base64 分块写入 `/data/local/tmp/aa-uiauto.jar`（每块 6KB），校验解码长度，源文件可读时再校验 SHA-256；已在 release APK + `run-as` 失败 + 外部 JAR 删除的真机上验证部署后哈希一致、`device_ui` 正常。二是 `type` 的 `x,y` 聚焦路径——先按坐标找最深层可操作节点并 `ACTION_CLICK`/`ACTION_FOCUS`，失败才回退手势；修复自绘输入框上纯手势点按只移动焦点、随后报 `no_focus` 的问题。真机已验证 `{"text":"中文输入测试","replace":true,"x":492,"y":2051}` 返回 `verified:true`。三是助手启动方式自动探测并缓存四种形式（CLASSPATH/-Djava.class.path × -c/-e class），执行失败时把每种方式的 `app_process` stderr 汇总进 `helper_error`。纯 ADB 只对 ASCII 保留 `input text`/ADBKeyboard 路径；非 ASCII 走助手或 IME 桥，不依赖无障碍。查了 AOSP 14/15 的 `base_system.mk` 和 `RunTestCommand`：`uiautomator` 仍在系统镜像里、`runtest` 仍实现；GitHub/StackOverflow 也没有主流 OEM 删除该框架的报告（vivo 的已知问题集中在 dump 内容/无障碍树），所以不再假设“ROM 删了框架”。另外 PGZ110（Android 15）上 `/system/bin/uiautomator runtest` 会 `ClassNotFound android.test.RepetitiveTest`，因为 AOSP wrapper 的 CLASSPATH 缺 `android.test.base.jar`；助手因此直接走 `app_process` + 完整 CLASSPATH，不走这个 wrapper。
- **自写 ADB 文本注入 IME 桥**：新增零界面 `AgentImeService` + `AgentImeReceiver`。adb shell 用 `ime enable`/`ime set` 切到它，再显式广播 `am broadcast -n dev.androidagent/.AgentImeReceiver -a dev.androidagent.ADB_INPUT_TEXT`；IME 通过 `InputConnection.commitText` 写入任意 Unicode，replace/clear 先 `selectAll`，submit 发 Enter，完成后恢复原输入法。接收器用 `android.permission.DUMP` 保护，并检查本 IME 是当前默认输入法。`device_type` 新增 `input_backend=auto|uiautomation|ime`：auto 先 UiAutomation 助手、失败后自动走 IME 桥；ime 强制走 IME 桥。真机已验证中文写入 `IME桥测试`、清空和恢复 Sogou 输入法。`ime` 是 `/system/bin/ime` 对 `cmd input_method ime` 的包装；AOSP 14/15/16 的 `base_system.mk` 都包含它，主流手机 ROM 保留；若 ROM 精简掉 `ime`，C 工具自动改走 `cmd input_method ime`。插件名/描述、全部工具描述和配置 Schema 说明已改为中文。
- **列表位置感**：无障碍和 ADB UiAutomation 两个后端的 `device_ui` 都输出 `CollectionItemInfo` 的 `row=`/`col=`，容器输出 `collection rows=/cols=`；检测到列表项时追加 `# list hint`，便于滚动时按行号去重，而不是盲目重叠匹配。
- **长任务后台执行**：`device_shell` 新增 `background=true`/`log`，用 `setsid` 脱离 adb shell，返回 `pid` 和日志路径；之后用普通 `device_shell tail -n 200 <log>` 轮询。`setsid` 缺失或启动失败明确报错，不再出现 `nohup &` 被立即回收、日志文件都不生成的空跑。
- **白屏诊断**：无障碍 `device_info` 增加 `window_class`/`activity`（最近一次 `TYPE_WINDOW_STATE_CHANGED`），ADB `device_info` 增加 `activity=`（`dumpsys activity activities` 的 resumed activity）；没有 shell 时也能判断页面是停在某个 Activity 还是仍未加载。
- **输入提示**：`device_shell` 检测到含非 ASCII 的 `input text` 时在回执提示改用 `device_type`；检测到 `cmd clipboard` 时提示该命令在多数 ROM 上是空实现。
- 新增工作区技能 [skills/长列表采集.md](skills/长列表采集.md)：用 `row` 号做滚动锚点、后台 `setsid` 跑长脚本、中文输入走 `device_type`、读屏截断/WebView 空壳/白屏的排查顺序，以及“总数来源分开写”的自检清单。
- 重新生成 `app/src/main/assets/aa-uiauto.jar`（19200 bytes）并在构建期生成内嵌 base64 头文件；`agent_test_device` 覆盖“fake adb 助手失败 → ADB 返回 helper_error（不调用无障碍）”、内嵌 base64 部署、后台 shell 回执，以及 `AGENT_TEST_DEVICE_IME=1` 下的真机 IME 中文写入/清空/输入法恢复。

## 设备权限/访问迁移（2026-11-17）

- 新增 `device.access` 插件：唯一汇总无障碍、通知使用权、root/su、ADB/原始输入后端和后台模式状态；提供 `device_permissions`（只读）和 `device_permission_request`（打开对应系统设置页）工具，以及 `device.access` 跨进程接口。`tools.device`/`device.sense` 不再各自维护一套权限状态。
- `tools.device` 新增 `device.input` 接口：用当前 ADB/root 后端执行 `dumpsys input`，解析 `RecentQueue` 的 `MotionEvent`/`KeyEvent`（精确坐标、滑动轨迹、物理键、鼠标），shell 即可，不需要 App 进程执行 `su`。
- `device.sense` 改为从 `device.input` 取原始输入，并通过 `device.control` 的 `sense_inject` 注入 App 事件环；App 的 Java `DeviceSense` 不再启动本地 `su/getevent`。`device_activity` 现在能在普通无线 ADB 模式下返回 `down/up/move x=… y=…`、`KEYCODE_*` 等精确事件。
- 宿主 ABI 47 的生命周期 topic 不再自动投递到目标插件自己的 ENABLED；`agent.core` 改为显式 `插件SDK_订阅生命周期`，外部插件的工具/动态提示段在停用/重载时能正确回收。
- `ag_plugin_v2` 新增 `订阅跟踪`，`process_client` 把它传给官方 `插件SDK选项.订阅观察者`；observe 和 trace 测试插件不再在应用回调里同步 `observer.add`，改由 SDK 在应用成功后自动订阅，避免 trace 环在插件主循环启动前灌满。`agent_test_trace_producer`/`agent_test_trace_host` 恢复通过。
- 新增 `core/include/agent/device_access.h`、`device_input.h`，`remote_codec`/`process_client` 增加 `device.input`、`device.access` 的跨进程编解码和接口注册；`agent_test_sense` 扩展验证 `device_permissions` 与假 frontend。
- 设置页新增 `ui.android.settings.device` 组件和“设备感知”功能开关：只显示设备控制/精确输入/Root/后台运行状态和感知入口；`device.access` 权限插件保持无 UI，只提供统一状态/请求接口，`device.sense` 改为通过它查询权限状态。设备控制/后台细节收进高级设置。
- 新增 `ui.android.sense` 组件和“感知”面板：顶部菜单“感知”实时显示 `device.sense` 最近采集到的事件、前台窗口、屏幕/无障碍/通知/原始输入状态和 `next_after` 游标，每 2.5 秒自动刷新；设置页权限分区也提供“查看感知”入口。
- 设置页新增“启用设备感知（ADB 物理输入）”总开关：只要求设备控制精确输入 + 后台运行，**不再要求无障碍**；无障碍服务/通知使用权是可选语义增强。开关未就绪时会引导启用设备控制、请求通知权限或启动后台，返回后自动重查；全部就绪才启用 `device.sense` 插件，关闭开关即停用插件。
- 设备感知改为“物理输入源优先”：`device.input` 只接受 `deviceId>0` 且 source 为 TOUCHSCREEN/MOUSE/STYLUS 的 MotionEvent、KEYBOARD/DPAD 的 KeyEvent，`adb shell input`/设备工具注入的 `deviceId=-1` 直接忽略。无障碍点击/滚动/hover 降为 `content` 上下文，不再冒充人类触摸；输入框文本只有在前 2.5 秒内有物理触摸/按键时才记为 `type`，`ACTION_SET_TEXT` 不会被当成用户输入。模型自己的注入没有物理设备来源，按输入源白名单自然排除，不再靠时间窗减法。
- 插件管理适配最新宿主：管理扩展点与 CLI 共用方法表，宿主在独立管理协程里执行 enable/disable/reload/load；Android 面板通过 `frontend.android` → `调用插件管理` 执行，不再需要 CLI 子进程，也不 include 宿主内部头。开关放后台线程执行，不再阻塞主线程（此前切换一次会掉约 217 帧）；宿主失败原因（如依赖仍被需要）会显示在错误对话框。
- 插件 ELF 元数据补齐名称、版本和描述，`CMakeLists.txt` 的 `add_agent_plugin` 支持 `NAME`/`VERSION`/`DESCRIPTION`；宿主 `list` 增加 `dependencies`。设置页插件面板显示依赖/提供/平替，切换成功后重新拉取宿主列表刷新统计；不在 Java 里硬编码核心插件，能否停用由宿主的依赖/租约检查决定。
- 真机验证：PGZ110 普通模式 + 无线 ADB，`device_permissions` 返回 `input.available=true, backend=adb`；`device_activity` 返回 `raw_input=on` 和实际触摸 `down/up/move x=… y=…` 轨迹。

## 设备感知 plugin（2026-11-17）

- 新增 `device.sense` 宿主插件和 `device_activity` 工具：模型可以读取手机上最近的触摸、滚动、点击目标、输入框提交文本、窗口/内容变化、通知、屏幕亮灭/旋转和前台应用；`after_seq` 增量读取，`wait_ms` 等待下一次用户操作。
- 新增动态提示段扩展点 `添加上下文动态提示段`：`agent.core` 在每次组装系统提示时回调提供函数；跨进程插件通过 `agent.prompt` 反向调用主线程取文本。`device.sense` 用它把最近 10 分钟的用户活动自动注入系统提示，不需要模型主动调用工具。
- `agent.react` 在同一回合的每个后续模型请求前重新组装系统提示，不只是回合开始一次；这样工具步骤之间发生的设备活动会出现在下一次请求的 system 消息里。Provider 每次仍收到完整消息列表，system 消息只是其中被原地更新的一项；首个请求复用回合开始时的刷新，不重复取数。
- 动态提示段不再无限重复同一批活动：每个事件默认只在连续 `prompt_repeat_steps=2` 次请求里出现，之后从提示中遗忘；状态行（前台应用/屏幕/最近活动时间）保留。模型需要旧活动时用 `device_activity` 的 `after_seq` 分页回忆。工具输出收紧为默认 30 条、最多 100 条、24 KiB，避免单次工具结果撑大上下文。
- App 侧新增 `DeviceSense` 采集器：无障碍事件提供语义触摸/文本/hover/窗口/通知；root `getevent` 提供精确触摸/物理键/鼠标（需要 App 进程能执行 `su`）；`AgentNotificationListenerService` 监听通知；轮询状态提供屏幕和旋转。无障碍服务 XML 补齐 text/notification/hover/touch/windows 事件类型。
- 官方插件 SDK 是单线程模型，插件不能在自建线程里并发调用 `调用插件接口`。感知插件改为在工具/提示回调（SDK 主线程）按需同步拉取 App 事件，不启动后台轮询线程；新增 5 秒失败退避和 App 重启序号回退处理，避免 App 失联时卡住提示组装。
- 修复 SystemUI 时钟 content 事件淹没事件环、IME/通知栏覆盖窗口误改前台应用、真实 App 重启后事件序号回退被旧游标丢弃等问题。
- 测试：新增 `agent_test_sense`（假 `frontend.android` + 真 `device.sense`），覆盖工具事件、`after_seq`、动态提示段注册/停用/重启用；桌面 26/26 通过。PGZ110 真机验证按住/滚动/微信输入文字（`type` 事件含中文）、窗口切换、前台应用和通知监听状态可见；普通模式无 `su` 时 `raw_input=false`，语义事件仍正常。

## 迁移到通用宿主官方插件 SDK（2026-11-17）

- 插件端不再复制宿主的共享区/队列/协议/握手实现；`sdk/plugin_client` 改为官方 `plugin_host_sdk` 的 Agent 语义适配层。插件 `.so` 通过 `插件客户端_运行` + `ag_plugin_metadata` 由官方 SDK 驱动，`ag_plugin_v2`/`ag_context` 只保留在 Agent 进程内部。
- `process_client` 和 `agent.core` 改为 `插件SDK_运行` 回调模型：应用、宿主方法、钩子、生命周期、trace、空闲和停止都由 SDK 分发；依赖边由 SDK 映射，Agent 侧只做同步调用和嵌套泵送。
- 跨插件接口调用不再经过宿主中转：能力插件通过 `agent.core` 依赖边注册/调用，`调用插件接口`、`发出事件`、`添加上下文钩子/观察器` 由适配层翻译；trace sink 由适配层安装并按宿主转发开关过滤。
- 宿主 ABI 升级：`plugin_host_sdk` 要求 `AG_PLUGIN_ABI_VERSION`（当前 45），构建新增 `ASM` 语言；桌面和 Android 的 `project(...)` 都同步声明。
- 测试插件、`test_common.h`、示例插件全部改用 Agent 侧描述符头；桌面 `ctest` 25/25 通过，Android debug APK 构建和插件 ABI 检查通过。

## 配置结构清理（未发布）

- 彻底删除 `max_steps`：`ag_config` 不再有 `最大步数` 字段，配置解析、序列化和 `agent.react` 循环判断全部移除；`maximum agent steps exceeded` 不再出现。`AG_PLUGIN_ABI_VERSION` 41 → 42。
- Android 前端加载配置后按当前结构规范化并原子重写 `config.json`，旧文件里的已删除字段在启动时被清除，不保留兼容分支。
- 旧会话里的续写哨兵用户消息在加载时被丢弃并立即重写会话文件；旧版无 `turn_state` 的会话继续按现有迁移逻辑补一次并落盘。
- Android 偏好设置删除旧值兼容：`device_mode` 不再接受已废弃的 `adb` 值，`device_enabled`/后台开关不再按“老安装”启发式默认开启，后台模式默认 `normal`。

## ADB UI 能力对齐与步骤耗时（未发布）

- 无线调试关闭时，若 App 已获得 `WRITE_SECURE_SETTINGS`，会像 Shizuku 一样直接写入 `adb_wifi_enabled=1`、`ADB_ENABLED=1`、`adb_allowed_connection_time=0`，再等 NsdManager 发现端口并自动连接；ADB 首次连上后会尝试 `pm grant` 该权限。全新安装仍需通过 adb/Shizuku 做一次初始授权（Shizuku 本身也依赖这一步）。
- ADB 无线端口发现改为 Shizuku 同款 Android `NsdManager`：监听 `_adb-tls-connect._tcp`，解析后调用 `device_adb_config set_port` 写入并重连；自写 mDNS 失败时再回退本机端口扫描。6T 实测旧端口 40169 启动后自动发现 39237 并恢复 `adb-wireless`，无需手工改配置。
- ADB 无线连接失败时扫描本机 30000–50000 端口，用已配对密钥逐个做 ADB shell 探测；发现新端口后自动更新 `adb_wireless.json` 并重连。6T 上已验证 40169（旧）→ 39237（新）自动恢复，不再需要手工改端口。
- ADB 助手 `device_ui` 回执增加 `windows_total`；ADB/root 浮窗下 `device_open` 与无障碍一致，直接拒绝并提示用 `device_tap_text + package=<launcher>`，不再放行覆盖 Agent。
- `device_float` 增加 ColorOS/realme UI 门禁（`ro.build.version.oplusrom`），非 ColorOS 返回不支持，避免误点其他 ROM 的小窗。
- ADB/root 的 `device_swipe` / `device_scroll` / `device_long_press` 结束后自动检查 Agent frame：ColorOS/realme 迷你窗会立即点击展开，回执带 `float_restored:true`；分屏和普通小窗不会被误判。frame 查询先走 `dumpsys window windows | grep -A80` 的小输出，失败才回退完整 dumpsys，避免每次手势搬运 4 MB 文本。`agent_test_device` 用 fake adb 覆盖迷你 frame → `input tap 150 940` → `float_restored` 的完整链路。
- release 版开启 R8 minify + resource shrink（`proguard-rules.pro` 保留 `dev.androidagent.**` 和 native 方法名），APK 从约 19 MB 降到约 6.0 MB；发布版不可 `run-as`，App 同时把助手 JAR 复制到外部私有目录，shell 从 `/sdcard/Android/data/dev.androidagent/files` 复制到 `/data/local/tmp`，release 真机验证 `device_ui` 仍返回 `ui=adb-uiautomator`。
- 修复 UI 线程 ANR：`send()` / `继续生成()` 不再同步调用 `nativeSessionRunning`；`session_running`、`busy`、`cancel` 的 JNI 请求从 120 秒超时收紧到 2 秒，宿主忙时不会再卡住输入分发。
- 回合完成通知增加“开启横幅”操作，直达本 App 的 `agent_turn_done_v2` 渠道设置；系统横幅开关仍由用户在 OEM 设置中决定。
- 真实半流断线故障注入（模拟器 + `tests/mock_stream_fault.py`，OpenAI 兼容 SSE）：第一次请求发出“前半段，”后断开 TCP，App 显示半截回复和“继续生成”；点继续后第二次请求补齐“后半段。”，内容合并进同一个气泡，断流错误卡片自动移除。重试路径也验证：第一次连接在响应头前断开，客户端按 `AG_ERR_IO` 自动重试，第二次成功显示“重试成功。”。
- 修复续写 UI：`turn_start` 不再无条件把 `currentAssistant` 清成 -1，续写回合保留原气泡索引；续写成功时移除本回合的断流错误卡片。
- 思考中断流验证（`reason` 模式）：第一次请求只发 `reasoning_content` 后断 TCP。因为已经有推理输出，客户端不会自动重试，而是保存部分推理并显示“继续生成”；续写时新建一个空 assistant 作为目标，把后续正文放进这条新回复，不会错误地追加到上一条已完成回复。新任务页的提示占位气泡在发送第一条消息时移除，避免被当成续写目标。验证结果：续写后显示独立的新回复“答案。”，旧错误卡片消失。
- 杀进程重启恢复验证：断流后 `turn_state`（`can_continue` + 错误文本）和部分内容写入会话 JSONL，强杀 App 重启后仍显示“前半段，”/错误卡片/“继续生成”，点继续的结果与未重启完全一致（同一条气泡合并为“前半段， 后半段。”）。流式过程中直接强杀时，`<session>.partial` 草稿会在下次加载时恢复成可继续的 assistant（错误提示“上次响应被中断，已恢复模型已生成的部分内容”），实测重启后继续得到“崩溃前已生成， 正常回复。”。
- `support/src/http.c` 把“响应头前连接关闭”和“响应体截断”从不可重试的 `AGENT_ERR_HTTP` 改为 `AG_ERR_IO`；`provider.openai` 把没有 `[DONE]`/`finish_reason` 就结束的 SSE 也归为 `AG_ERR_IO`。非 2xx 状态仍保持 `AGENT_ERR_HTTP`，不会盲目重试 4xx。
- 断点自动续写：已有部分 text/reasoning 时遇到 `AG_ERR_IO`，Android 不再等待用户点“继续生成”，而是自动退避 1–5 秒后触发续写，最多 10 次；中间的错误卡片会移除，只有次数用完才显示错误和手动按钮。正文断点实测自动合并为“前半段， 后半段。”，思考断点实测自动补齐“答案。”，均无需用户操作。
- `ag_message` 增加 `可重试` 并写入 `turn_state.retryable`；重启后若最后一个回合仍是可重试断点，`loadHistory` 会自动安排续写，而不是只显示手动按钮。实测流式中途强杀、重启后自动请求并合并为“崩溃前已生成， 正常回复。”。`AG_PLUGIN_ABI_VERSION` 36 → 37。
- WebView 可读性：无障碍服务和 ADB UiAutomation 助手都启用 `FLAG_REQUEST_ENHANCED_WEB_ACCESSIBILITY`、`FLAG_INCLUDE_NOT_IMPORTANT_VIEWS` 和 `FLAG_REPORT_VIEW_IDS`。6T 上 Edge 的 WebView 内部文本节点已经能被 `device_ui` 读出（之前只有 compositor view）。
- 自绘应用视觉兜底：`device_screenshot` 新增 `attach` 参数；`attach=true` 时 `agent.react` 把 PNG 作为内部 user 消息的多模态附件注入下一轮模型请求，UI 历史跳过这条内部消息。mock 验证第二轮请求包含 `image_url`（单张截图约 219 KB）。仍需模型本身支持图片输入；纯 canvas/游戏没有语义节点时这是可行路径。两个后端的 `device_ui` 在没有任何可读 text/desc 时会输出 `# hint`，提示改用 `device_screenshot attach=true`。
- 6T（OnePlus 6T，Android 11，无线端口 39771 → 41323 → 自动发现 41937）安装最终 release 后验证：NsdManager 自动更新端口并回到 `adb-wireless`；`device_ui` 返回 `ui=adb-uiautomator`、`windows=2`、`screen=1080x2215`，release 版助手从外部私有目录部署成功；Edge 的 WebView 页面文本节点可读。
- 内置 ADB 客户端改为持久 transport：同一 App 进程内的多条 shell/screencap/助手命令复用一条 TCP/TLS 连接，不再每条命令重连，避免系统反复弹出“已连接到无线调试”。每条服务使用递增 local-id，并过滤上一条流残留的 CLSE；超时/截断/IO 错误时主动断开，下条命令重连。经典 adbd 回退端口固定为 5555，不再误用无线动态端口。PGZ 上真实 ADB 测试连续 3 条 shell + `device_ui` 共用同一 transport 全部通过。
- 修复断点自动续写导致的 ANR：`继续生成` 在主线程同步调用 `nativeSend`，宿主正在跑 ADB/工具时会阻塞输入分发超过 5 秒。现在 `nativeSend` 放到 `agent-continue` 后台线程，UI 只处理结果；失败回调检查 `stopping`/`isFinishing`。
- 收紧 UI 线程 JNI 控制请求：config/plugins/history/ui_components/current_session/workspace_info/session_model 3 秒，workspace/session/plugin/config 应用类 3–4 秒，避免设置页和会话切换把输入分发卡过 5 秒；`nativeSend` 仍走后台线程。`nativeConfig` 超时不再把 `config` 覆盖成空对象，保留上一份模型档案。
- 重启后不再自动发起断点续写：`loadHistory` 只恢复部分内容、错误卡片和“继续生成”按钮，避免坏端点/服务不可用时每次启动都自动重试形成卡死。自动续写只在本次运行中、同一会话的 `AG_ERR_IO` 断点生效。
- `frontend.android` 把 `device_tool` 从唯一控制工作线程拆到独立线程（用锁串行设备工具），ADB 探测/助手部署不再堵住 config/history/list/plugins 查询；否则设置页和会话列表会排队触发输入分发 ANR。设置、会话列表、历史在 PGZ 上重新验证可正常打开。
- 后台授权通知：工具授权回调发现 App 不在前台或屏幕关闭时，在 `agent_permission_v1` 高优先级渠道发横幅“AndroidAgent 需要授权”，点按回到 Agent 处理；前台不打扰，授权完成后自动清除通知。
- 修复“点允许仍报用户拒绝”：`frontend.android` 的 `完成等待` 只处理 bool/string，Java 返回的 `{"allow":true,...}` 对象被丢弃，`请求权限` 永远拿到空结果。现在对象/数组结果会序列化成 JSON 文本；授权请求用 `授权锁` 串行显示，避免并发覆盖 latch。实测点“允许”后 `job_kill` 正常执行并返回 Done。
- 提升 ADB 后端自身语义能力（不混用无障碍）：UiAutomation 助手补全 `TYPES_ALL_MASK`、`FLAG_REQUEST_TOUCH_EXPLORATION_MODE`、`FLAG_REQUEST_ACCESSIBILITY_BUTTON` 等标志；PGZ 上京东商品列表的 RecyclerView 子节点、标题/价格/店铺文本现在可直接读到，不再只有空壳。`tap_text` 命中 WebView 内节点时不再调用容易假成功的 `ACTION_CLICK`，改为按 DOM 节点中心注入真实触摸，回执标 `webview_gesture:true`。
- `device_backend` 回执增加能力说明（accessibility：树/WebView/JS/无 shell；adb：shell/dumpsys/pm/keyevent/UiAutomation），系统提示要求显式切换、不要假设另一模式的能力。WebView DOM 是否暴露仍取决于目标 App 的 WebView 无障碍实现：Edge 可读，Via 这类会保持空壳；这是 ADB 权限之外的应用侧限制。
- ADB 助手改为“APK assets + App 私有目录 + shell `run-as` 一条命令复制到 `/data/local/tmp`”，不再用几十条 shell 命令分块写 JAR。修复 Android 11/OnePlus 6T 首次调用 `device_ui` 时助手部署失败，导致输入回落到不存在的 ADBKeyboard、只能读顶层窗口、`points`/`hold_ms` 退化成单段 swipe 的问题；现在这些能力统一走内置 UiAutomation 助手，中文 `ACTION_SET_TEXT`、多窗口 dump、`package` 过滤和多段手势可用。移除内嵌 base64 头文件，减少插件体积和首次部署耗时。
- “继续生成”改为断点续写：不再把“继续上一条回复…”作为用户消息发给模型；Android 用内部保留字触发 `agent.react` 直接以最后一条可继续的 assistant 为上下文续写，把新内容合并回同一条 assistant 消息，UI 也在原气泡里继续流式追加。没有可继续消息时明确报错，不会伪造用户消息。
- HTTP 流式响应 idle 超时从 300 秒降到 12 秒；`agent.react` 对可重试的 `AG_ERR_IO` 最多尝试 10 次（退避 1–5 秒），且只在尚未输出任何 text/reasoning 时重试，避免重复内容；重试时发出 `AG_EV_RETRY`，Android 状态栏显示“连接失败，N 秒后重试（x/10）”。TLS 读取超时明确报 `response idle timeout after 12 seconds`，不再让坏连接把回合卡几分钟后只给一个 `NET - Reading information from the socket failed (-0x004c)`。
- 真机验证：OnePlus 6T（Android 11，无线 127.0.0.1:39237）`device_ui` 返回 `ui=adb-uiautomator` 且多窗口可读；`device_type` 中文返回 `unicode=true, verified=true`；`device_swipe` points+hold 返回 `segments=2`。PGZ110 同样验证通过。
- 默认只打 `arm64-v8a` APK（手机用），模拟器显式 `-Pabis=x86_64`；debug APK 约 18 MB，release 开启 R8/资源压缩后约 6.0 MB。剩余体积主要是 arm64 native 插件库和压缩后的 dex。
- ADB/root 模式新增内嵌 UiAutomation 助手 JAR（`scripts/build-uiauto.sh`）：通过 `app_process ... uiautomator runtest` 以 shell 身份运行，不依赖用户开启无障碍服务；提供多窗口 dump（type/layer/focused/floating）、package 过滤、跨窗口 `tap_text`、`ACTION_SET_TEXT` 中文输入、`select_all`+`delete` 选区回读、`points`+`hold_ms` 手势。助手不可用时回退 `uiautomator dump`/`input`。
- `device_tap_text` 在两个后端都优先命中可点击节点；目标没有可点击祖先时不再对非可点击节点调用 `ACTION_CLICK` 并报成功，改为坐标手势并在回执标 `target_clickable:false`。
- ADB 无线端点连接失败时自动尝试经典 `主机:5555`（同一 RSA key），避免无线调试关闭后保存的 TLS 端点永久失效。
- `agent.react` 每个步骤结束发送 `AG_EV_STEP_END`（耗时毫秒），且在工具执行前发送：模型卡片只算模型响应，工具调用是独立卡片。Android 轨迹卡片标题显示“总耗时”，卡片内显示准备/传输/首 Token/生成/其他，各项之和等于卡片总耗时；工具卡片显示自己的 `tool_ms`。工作过程每一行显示对应卡片的总耗时，摘要总耗时等于可见行之和；历史会话从 `prepare_ms`/`total_ms`/`tool_ms` 恢复。
- 新增 `device_float`（ADB/root）：读取 ColorOS 迷你浮窗的真实 frame，按 frame 计算可见点击点并点击展开；迷你窗隐藏在屏幕边缘时尝试边缘点击；已展开时直接返回，全屏时提示走最近任务“更多 → 浮窗”。不使用 Android freeform，避免 ColorOS 二次缩放导致布局比例错误。
- 显式选择 ADB/Root 后端后，即使连接失败也保持该后端并返回真实错误，不再静默回滚到无障碍；设置页明确提示“不会回退到无障碍”。
- 无障碍浮窗下 `device_open` 改为按 Home 后从桌面窗口点击目标应用图标；找不到图标返回 `open_requires_launcher`，不再用 `startActivity` 占用/顶掉 Agent 浮窗。

## 纯 ADB 模式、响应中发消息与回合完成通知（未发布）

- `adb` / `root` 后端不再复用无障碍：基础 UI 读走 `uiautomator dump`，点击走 `input tap`，输入走 `input`/ADBKeyboard；多窗口/中文/选区/多段手势由 UiAutomation 助手补齐（见上）。移除 `hybrid_ui` 配置项。
- `session.runtime` 的同一会话运行中再次 `启动回合` 改为步骤级 steer：消息进入 ReAct 注入队列，当前 HTTP 请求/工具不打断，等当前步骤结束后的下一次模型请求前插入同一轮；非 ReAct 循环退回排队（上限 32）。`取消` 会停止当前回合并丢弃待插入消息。新增 `test_session_runtime` 覆盖步骤插入行为。
- Android 输入框在模型响应期间保持可用：有文字/附件时发送按钮显示“发送”，消息在当前步骤完成后插入；输入为空时显示“停止”。停止时未插入的消息标记为“已停止，未发送”。
- 每轮结束时若 App 不在前台或事件不属于当前会话，`AgentRuntimeHost` 通过新的 `AgentNotifications` 渠道发“Agent 已完成/出错”通知；用户主动停止不通知。完成通知使用高重要性渠道 `agent_turn_done_v2`（横幅、声音、振动、锁屏可见）；旧渠道 importance 不能原地升级，因此换新渠道保证老用户也能看到横幅。

## 设备控制回执可信度与多段手势（未发布）

- `device_key select_all` 现在回读选区并返回 `selection_verified`；`delete` 先删除整个选区（`deleted` / `selection_used`），修复 `selected_length:7` 却只删 1-2 个字符的假成功。
- `device_tap_text` 居中贴边任务卡后在同一窗口重新定位节点，不再把位移叠加到旧 bounds；回执新增 `matched_bounds`、`target_bounds`、`coord_source`、`occluded_by`，目标被浮窗遮挡且 `ACTION_CLICK` 失败时返回 `occluded` 而不是盲点坐标。
- `device_swipe` 新增 `points`（2..16 个点）和 `hold_ms`，用 `continueStroke` 注入 L 形路径和终点停留（上滑停顿看最近任务、边缘内滑停留切换应用）；纯 adb 明确拒绝多段/停留。
- `device_open` 在浮窗模式下使用独立任务 + 全屏 launch bounds，避免目标应用复用 Agent 浮窗任务把会话顶掉；adb 后端回报 `foreground` / `foreground_verified`。
- adb/root 模式回执明确标 `ui_backend=uiautomator` 和纯 adb 说明；`device_type` 的 `replace` / `clear` 在纯 adb 下用 Ctrl+A+DEL 并读回校验。
- 测试：`agent_test_device` 覆盖多段滑动、纯 adb 拒绝和 Ctrl+A 路径；真机验证 `select_all`+`delete`、多段手势和浮窗 `open`。

## 项目工作区切换与会话列表修复（未发布）

- 修复“切换项目失败”后宿主实际已切到新目录、界面仍显示旧项目，导致会话列表突然只剩当前会话：空闲切换时不再重载 `session.jsonl` / `tools.fs` / `tools.shell` / `checkpoints`。这些插件都按调用时的运行时工作区解析路径，而刚销毁 Agent 的使用记录释放有短暂延迟，重载会被 busy 拒绝并把已经完成的切换回滚。
- 后台仍有会话运行时，切换项目只更新前台工作区，不再要求新工作区立刻有活动会话；否则旧逻辑会在 `set_workspace` 内把工作区改走却返回失败。
- App 启动/恢复时用新增的 `workspace_info` 查询宿主当前工作区，并把宿主校准到界面保存的项目；打开会话、新建会话后首次发送前也会校准，避免宿主机重启后默认工作区与界面项目错位。
- `set_workspace` 改用创建 `.agent` + 临时文件探测可写，不再依赖外部存储上不可靠的 `access(W_OK)`；失败会写 host.log 并回滚。
- 修复点“后台任务”后会话列表立即变空、再点新建会话历史全消失：远端 jobs 代理的 `ag_jobs_ops` 回调把状态参数传成 `NULL`，代理却把 `NULL` 当作 `远端接口状态*` 解引用，导致 `frontend.android` 插件进程 SIGSEGV、后续所有 IPC 请求失联。代理改为用同线程的远端调用者上下文，覆盖 start/status/output/kill/list 全部方法。
- 修复当前项目不是默认项目时，会话列表里“默认项目”分组完全消失（要切到默认项目才看得到 24 个会话）：agent.core 里的 `session.list_dir` 对默认路径会静默返回 0 条，前端现在先把路径 realpath，再在结果为空时直接扫描该工作区的 `.agent/sessions/*.jsonl` 兜底，标题/时间仍从会话文件解析。
- 修复 HTTP 连接超时被单个坏地址吃满预算：DNS 返回多个 A/AAAA 时，旧代码用整个请求共享的 30 秒预算；第一个地址超时后，后面的可用地址不再尝试，表现为“正在思考”约半分钟到一分钟并报 `connect failed: Connection timed out`。现在每个地址 8 秒、总计 30 秒，失败地址会写 host.log（`http connect host:port (ip) failed: ...`），仍优先 IPv4。
- 真机诊断：卡住的回合在 agent.core/frontend 均无运行线程，session 最后一条是工具结果，UI 随后收到 HTTP 连接错误；确认不是本地死锁，而是到 `api.openmodel.ai` 的 TCP 连接超时。DNS/ICMP/TCP 443 在真机上可通，属于 VPN 路由/多地址选择导致的瞬时连接失败。
- 修复新建会话会丢掉未归档对话：`.current` 已经指向新建的空会话、而 `.agent/session.jsonl` 里还有上一段对话时，时间戳保护会跳过同步，随后新建会话直接清空活动文件。`管理器创建` 现在在清空活动文件前调用 `管理器保留未归档活动`，把这段内容落成一个独立的恢复会话文件；新增 `agent_test_session_manager` 覆盖该场景。
- 已从检查点 `auto-20261112011422-1` 恢复用户 11/11-11/12 的完整对话（35 轮用户消息、395 条 assistant 回复）到默认工作区的新会话 `session-20261112011422-000.jsonl`，原 `sessions` 目录已备份到 `sessions.recovery-backup-20261112`，未删除或覆盖任何现有会话。
- 新增 `agent_test_remote_jobs`，直接走 `远端接口_调用` 验证 jobs 的 start/list 不再依赖 NULL 状态；完整测试 57/57 通过。
- 启动普通模式宿主前清理残留的 `host.sock`，避免 force-stop/重装后新宿主 bind 失败、App 报“初始化失败”。
- 真机验证：默认项目 24 个会话在轨迹/后台任务面板开关后仍完整显示，打开会话有内容；默认项目 ↔ 临时挂载来回切换成功且保持选中项目；App 重启后仍停留在临时挂载并自动校准宿主工作区。

## Android 11 无线调试配对（未发布）

- `tools.device` 的 ADB 后端拆成两种授权：`classic`（明文 TCP + RSA AUTH，默认 5555）和 `wireless`（Android 11 无线调试）。
- 新增 `device_adb_pair`：提交 6 位配对码，完成 TLS 1.3（自签名 RSA 客户端证书、导出 keying material）、SPAKE2（系统 libcrypto）、HKDF-SHA256 + AES-128-GCM PeerInfo 交换；配对后同一把 ADB 密钥连接无线调试端口。
- 新增 mDNS 发现（`_adb-tls-pairing._tcp` / `_adb-tls-connect._tcp`，支持单播 QU 查询和 5353 组播回退），也支持手动 `IP:端口`。
- 无线连接端口按 AOSP `A_STLS` 流程升级：先发明文 `CNXN`，adbd 回 `STLS`，客户端回 `STLS` 后再 TLS；TLS 完成后由 adbd 主动发 `CNXN`。不再把连接端口当裸 TLS。
- TLS 改为运行时加载系统 `libssl`（BoringSSL，和 adbd/adb 客户端一致），证书/私钥仍由 mbedTLS 生成；修复部分 OEM adbd 拒绝 mbedTLS ClientHello 的问题。客户端证书使用 `SSL_CTX_set_cert_cb` 强制发送，兼容 adbd 的 CA 列表。
- 无线配对状态写入 `adb_wireless.json`；新增 `device_adb_status` / `device_adb_config`。已配对后设置页隐藏配对按钮。
- 设置页设备控制新增“经典 ADB / 无线调试配对”切换和配对对话框；配对成功后自动切到无线 ADB，并隐藏配对按钮。
- 新增独立的“无线调试配对”通知卡：前台服务运行时，用户可在系统“使用配对码配对设备”弹窗打开时下拉通知栏，直接输入 6 位配对码；App 在后台完成配对，不需要切走系统弹窗。
- 无线调试关闭再打开后 TLS 端口会变化：App 监听 `adb_wifi_enabled`，变化时用本机 TCP 校验过的 mDNS 重新发现端口并自动重连；配对通知提交后也会再刷新一次。设备模式切换失败不再弹配对通知卡。
- 已配对设备不再显示配对码输入/配对通知卡；ADB 模式切换失败时只刷新端口并重试连接，不会要求再次输入配对码。系统无线调试关闭时保留配对信息但把运行时后端标记为未连接。
- “打开无线调试设置”优先用官方 `WirelessDebuggingActivity`；ROM 没导出该页面时，如果 App 已连接 adbd，则通过 ADB shell 以 shell 身份 `am start` 打开 `SubSettings + WirelessDebuggingFragment`，最后才回退开发者选项。
- 增补 `adb_key.c` / `adb_tls.c` / `adb_pairing.c` 到 `tools.device`，新增 `agent_test_adb_wireless` 状态/密钥测试；`tests/android/adb_test_server.c` 提供离线配对和 TLS-ADB 测试服务端。
- 系统侧排障：`AdbDebuggingManager` 在 Tailscale 等 VPN 开启时会把 active network 判成 VPN；另外 LSPosed 模块（实测 Portal `moe.fuqiuluo.portal` 的 `WlanHook`）如果 hook 系统进程的 `getConnectionInfo` 并返回伪造 Wi-Fi（无 networkId），系统会立刻把 `adb_wifi_enabled` 写回 0。去掉该模块的 `system` 作用域/关闭模拟 Wi-Fi 并重启后，系统开关恢复正常；已用真实 `adb pair` + `adb connect` 和 App 通知卡配对验证。

## 后台保活与检查点/分支修正（未发布）

- 后台运行开关不再“假开启”：普通模式把通知权限作为前置条件，未授权时开关保持关闭并显示原因；`background_start` 返回错误而不是 `ok:true`。`AgentForegroundService.start` 校验权限并捕获启动异常。
- 前台服务从独立 `:background` 进程移回 App 主进程：Activity 销毁时若后台已开启且服务在前台，不再 `nativeShutdown()`；宿主是 App fork 出的子进程，随受前台服务保护的 App 进程存活。开关读取 `background.control` 返回的 `active/reason`，不再本地猜测。
- `backgroundEnabled` 默认改为 false，需要用户显式开启；`background_start` 会写入 enabled=true，`background_stop` 写入 false，避免停止后下次启动又拉起。
- 普通模式下通知权限被收回后重新开启，后台开关不再“永久打不开”：开启时先确保 Agent 宿主已初始化，再启动前台服务并重试启用 `runtime.background`；开关以“宿主 + 前台服务”的实际状态为准，插件状态瞬时读取失败只提示，不再把已经运行的服务显示成未开启。
- 后台运行开启时不再自动跳转电池优化设置（那会让开关刷新被系统页面打断，看起来像启动失败）；改为摘要下方的“申请电池优化豁免”按钮。
- 检查点元数据新增 `session_id` 和 `turns`（创建的轮次数）；前端为旧检查点从保存的 `session.jsonl` 统计用户消息数，按“此请求之前已有几轮”精确匹配检查点，不再只按全局列表位置映射。匹配不到或有歧义时弹出检查点选择器。
- `fork-checkpoint` 改为在同一工作区新建会话：复制检查点的会话文件到 `.agent/sessions/`，写入标题并设为当前会话，前端重建代理后直接进入新会话；不复制/不改动工作区，原会话保留。旧的命名工作区分支仍由 `branch`/`switch` 管理。
- 自动检查点增加快照限制（单文件 8 MiB、总计 64 MiB、最多 10000 文件，跳过 `.git`/`node_modules` 等），超限时自动快照失败但不阻断回合；耗时超过 1 秒写警告日志，避免大工作区把“正在思考”拖成几分钟。
- `HTTP` 的 `getaddrinfo` 改为可超时/可取消的后台解析（8 秒上限）：DNS 卡死时不再出现两分钟无 API 请求，也不再让停止操作卡在“正在停止”。
- 用量新增 `prepare_ms`（回合开始到发出请求的本地准备时间）；轨迹/用量面板显示“准备 / 传输 / 首 Token / 总时长”，可区分本地快照、DNS/上传和模型耗时。
- 所有 `执行设备命令` 路径统一清洗 stdout/stderr 的 NUL 字节，不只 `device_shell`，避免 `dumpsys`/uiautomator 输出把 JSON 截断成 `\u0000`。
- 连续删除改为一次批量 `ACTION_SET_TEXT`（删除 count 个字符）并读回校验，避免逐字写入与 IME 组合态竞争产生 `%` 等脏字符。
- `device_open` 遇到 intentresolver/chooser 时按应用标签自动选主应用，回执带 `chooser=true`；Android `auto` 后端在无障碍不可用时明确报错，不再静默降级 adb。
- ADB 后端只连接已有 adbd（无线调试或手动 `adb tcpip 5555`），切换时做真实连通性探测，失败回滚并提示；有 Root 时使用 `root` 模式，不再用 su 启动 adbd 或写 adb_keys。
- `device_ui` 支持 `package` 过滤，只输出目标应用窗口；`floating=true` 只标 `type=application` 窗口，状态栏不再误标浮窗；窗口列表为空时用活动根兜底。
- `device_tap_text` 对贴边最近任务卡的“更多”菜单先横向把卡片居中，再按位移后的坐标点击，解决 x=0 贴边卡片点不动。
- `device_ui` 增加 Launcher 窄 workspace 诊断警告（例如 43px），说明这是 Launcher 无障碍上报缺陷，避免模型把越界坐标当成 Agent 问题。
- 模拟器验证：无通知权限时开关显示“未开启 + 原因”；授权后服务 `isForeground=true`，退出 Activity 后宿主 PID 不变；请求 10 映射到 `turns=9` 的检查点；fork 后会话列表出现新会话且工作区文件不变；100 MiB 文件被检查点跳过。

## 无障碍浮窗与输入修正（未发布）

- 无障碍 `device_ui` 改为遍历全部可读窗口（按面积从大到小），每个窗口输出 `# window i/n type=... package=... bounds=... focused=...` 头；浮窗 Agent 与背后应用同时可见，不再只 dump Agent 自己的窗口。
- `device_tap_text` 跨窗口查找，跳过中心点在屏幕外的节点（桌面第二页/虚拟化列表），回执包含 `package`、`window_bounds`、`offscreen_skipped`；新增 `package` 参数限定背后应用窗口。
- `device_key` 的 `count` 真正循环执行：删除键每次删一个字符并 `refresh()`，空格/Tab/回车/复制剪切粘贴同样重复；状态栏/导航等全局键已支持。
- `device_key select_all` 打通到无障碍 `ACTION_SET_SELECTION`；C 插件不再把它当未知 keycode 拒绝。adb/root 后端明确返回不支持。
- `device_type` 新增 `clear=true` 与 `replace=true`（空文本 + replace 等价清空），返回 `mode`/`before_length`/`after_length`/`verified`；adb/root 后端不再静默忽略 replace。
- `device_scroll` 使用目标窗口 bounds 计算滑动起点/终点，浮窗模式默认滚背后应用，新增 `package` 参数；不再用物理屏幕坐标滑到窗口外。
- 首 token 计时拆分：HTTP 请求体写完时记录 `发送完成`，`first_token_ms` 从该点起算（与服务端日志口径一致），新增 `transmit_ms` 表示 DNS/TLS/上传耗时；`total_ms` 仍从请求开始计，轨迹页显示“首 Token · 传输 · 总时长”。

## 后台运行插件 / root 宿主（未发布）

- 新增独立插件 `runtime.background`：`background_status` / `background_start` / `background_stop`，插件管理器可单独启停；插件通过 `frontend.android` 的 `background.control` 控制 App 前台服务，不修改通用宿主。
- 新增 `AgentForegroundService`：独立 `:background` 进程、`specialUse` 前台服务、常驻通知、partial WakeLock；`stopWithTask=false`，`START_NOT_STICKY`，不自动重启。
- 新增 `AgentRuntimeHost`：进程级 `AgentBridge.Listener`，Activity 只作为可替换 UI；`onDestroy` 不再无条件杀宿主，重新打开 App 时可 attach 到已有宿主。
- root 模式：宿主用 KSU 授权的 `su` 启动为 UID 0，`setsid` 脱离 App；App 被 `force-stop` 后宿主继续运行；重新打开 App 先读 `host.pid`/连 `host-ui.sock`，attach 到同一宿主，不重复启动。
- `frontend.android` 增加 root 宿主服务器模式（`host-ui.sock`）、`host.lock` 单实例锁、`attach` 协议和断连后继续接受 App 连接；非 root 模式保持原来的 App 监听/frontend 连接。
- `runtime.background` 在 root 宿主里启动权限修正线程：把 workspace/session/device 文件 chown 到 App UID 并补读权限，避免 UI 预览 root 创建的文件失败；跳过 `checkpoints` 避免大目录扫描。
- App 设置页新增“后台运行”，后台只有两种模式：`Root 宿主` 和 `普通模式`。无障碍/ADB 只属于设备控制后端，不再放进后台模式。
- Root 宿主模式：不需要前台服务；KSU root 授权 + UID 0 宿主存活即后台运行；开关显示“宿主常驻”并禁用。
- 修复 root 宿主被误报“未启动”：Android 对普通 App 隐藏 `/proc/<root-pid>`，`hostAlive` 改用 JNI `kill(pid,0)` 判断（EPERM 视为进程存在），不再依赖 `/proc` 可见性。重启后 root 模式实测显示宿主 PID 与 `✅ 后台运行：已开启`。
- 普通模式：普通 UID 宿主 + 前台服务 + 电池优化白名单；开关真实启动/停止 `AgentForegroundService`，开启时如未豁免电池优化会请求系统白名单。无障碍/ADB 不参与后台开关。
- 后台状态：`✅ 后台运行：已开启` 只在前台服务真实运行且宿主存活（普通模式）或 root 宿主存活且 root 可用（Root 模式）时显示；权限/设备控制状态单独显示。
- App 回到前台时在 root 模式重新检查 `su`，权限被 KSU 收回时弹窗提示，可重新检测或切换到普通模式（切换会重启宿主）。
- 设备控制插件新增 `device_backend` 工具，支持 `accessibility` / `adb` / `root` 三种后端；设置页“设备控制”新增模式选择，选择后立即调用工具切换并持久化到 `device_mode`，App 启动后自动应用。`root` 后端需要 root 宿主/su 可用；无障碍后端要求无障碍服务真正开启（probe 同时检查 `ok` 与 `enabled`）。
- 修复 `device_backend` 切换后插件 runner 崩溃：成功文本原先指向栈上的 `char[128]`，工具输出由宿主 `free` 时触发 Android bionic `Pointer tag ... truncated` abort，表现为设置页一直提示“ADB 不可用”；改为堆分配。
- `device_backend` 切换 ADB 时增加真实连通性探测，探测失败会回滚且不保存模式；设置页只在 `status:0` 时写入 `device_mode`，App 启动后按保存的模式重试应用，避免静默退回 `auto`。
- 设置页设备控制摘要按当前模式显示说明，ADB 模式不再误报“无障碍服务未开启”。
- 设备控制设置页移除常驻“打开无障碍设置”按钮；选择无障碍但服务未开启时直接跳到系统无障碍页，选择 ADB 但连接不可用时会保存待应用模式并跳到无线调试/开发者选项，返回后自动重试。ADB 模式额外显示“打开无线调试设置”按钮。
- ADB 后端继续使用 `127.0.0.1:5555` 的经典 adbd；Android 11+ 无线调试页的配对码属于 `adb pair` 的独立 TLS 配对端口，内置客户端暂不实现该配对协议，设置页会明确提示。
- 修复 Anthropic/DeepSeek thinking 模式多轮请求 HTTP 400：assistant 历史现在会回传 `thinking` content block；流式解析保存 `signature`/`signature_delta`，会话 JSONL 持久化 `reasoning_signature`，下一轮原样带回。旧历史没有签名时对 DeepSeek 回传无签名 thinking block，对原生 Anthropic 则跳过缺少签名的块。
- 修复无障碍浮窗/侧边栏场景下屏幕尺寸被压成小窗口宽度（例如 43px）：`screenBounds` 使用 `Display.getRealMetrics` 取真实物理分辨率；`activeRoot` 优先 focused 应用窗口，focused 最近任务等系统窗口也接受，跳过小 PiP/输入法/无障碍浮层；`device_ui` 输出窗口 bounds/floating 标记，默认跳过零宽零高节点，`tap`/`tap_text` 拒绝屏幕外坐标。
- 无障碍 `device_open` 启动后校验前台包名，不符时带 `CLEAR_TOP` 重试一次，仍不符返回 `open_not_foreground` 和实际包名，不再假装成功。`device_shell` 输出统一清除 NUL 字节；`device_ui` 默认等待 400ms，减少 Home/最近任务动画中间态。
- 无障碍 `device_ui` 的屏幕尺寸改为取 Display/窗口/资源三者最大面积，弹窗聚焦时也不会把 981×2032 当物理屏；零宽零高节点默认跳过；`device_tap_text` 返回的 class/text/desc/resource_id 清洗 NUL；坐标点击前等 100ms，减少弹窗入场动画吞第一次点击。
- ADB/root 的 `device_open` 先用 `cmd package resolve-activity` 解析真实 launcher activity，再 `am start -n`，避免 monkey 只把旧任务标到前台；ADB shell 在解析退出码前先清 NUL，避免 `__AGENT_ADB_EXIT__` 被截断。
- 上下文视图优化（不是截断展示）：provider 只保留最近 3 条完整工具输出，更早的工具结果直接替换为带 `memory_recall` 提示的省略标记，旧 assistant 的工具调用参数也置为 `{}`；当前用户消息之前的旧 assistant thinking/signature 不再进入请求，当前回合工具循环内的 thinking 仍原样回传。真机会话输入从 167k tokens 降到 63k。`memory_recall` 现在同时搜索活动会话和 archive，模型能主动取回被省略的工具输出/参数。
- 恢复历史时先按原位置插入每个回合的 `turn_state.error`，再折叠“工作过程”，避免插入错误导致 PROCESS 的 过程索引 错位、点不开或滚动后消失；新消息发送时先隐藏“继续生成”按钮。
- 无障碍 `device_ui` 继续移除重复节点和不可见节点，减少 WebView/列表产生的无效行；`device_tap_text` 回执字段清洗 NUL。
- Agent 循环移除工具步数上限：只由模型返回无工具调用、用户取消或错误终止；`max_steps` 配置字段已彻底删除，旧配置文件在加载后按当前结构重写。
- 流式响应实时保存：每收到一个 text/reasoning 增量就追加一行到 `<session>.partial` 并 `fflush`，不做 250ms 攒批/轮询；assistant 工具调用、每个 tool 结果、最终 assistant 和回合状态都先同步 JSONL（含 `fsync`）再继续执行或结束。进程被杀后重新打开会话会恢复未落盘的 assistant 内容并标记可继续。
- 修复会话列表只显示当前会话/少数项目：会话管理器 `列出` 返回空时，frontend 直接扫描工作区 `.agent/sessions/*.jsonl` 兜底，并读取 `.meta.json` 标题或首条用户消息生成标题；标题截断按 UTF-8 字符边界处理，避免非法 UTF-8 让 JSON 序列化返回空列表。真机 24 个历史会话全部恢复显示。
- 当前项目目录的 `.agent` 不可写时自动回退默认项目并提示，避免在外部存储项目里新建/打开会话全部失败；选择项目时也先探测 `.agent` 是否可写。
- 模型 60 秒无输出超时改为 180 秒；用户停止后最终把状态行清空，不再留下“已停止”文字和一直旋转的进度圈。
- `memory_recall` 现在同时搜索活动会话 `.jsonl` 和归档 `.archive.jsonl`；provider 上下文里省略的旧工具输出/参数、以及自动归档的完整消息都可以由模型主动检索，会话文件本身不删除。
- 修复取消后回合仍 busy、继续生成报“上一轮仍在停止”：取消直接 `shutdown` 当前 HTTP socket 打断 TLS/SSE；HTTP/TLS 非阻塞 BIO 用 250ms 网络轮询检查取消（仅用于取消，不参与保存）；读空闲 5 分钟超时；TLS 握手/发送失败最多重试 2 次。App 停止后等宿主 busy 归零才显示“继续生成”。
- 验证：旧会话（包含 reasoning 历史）发送新消息成功；新会话一次工具调用后继续生成成功；长任务取消后 4 秒内可再次发送；无障碍 `device_info`/`device_screenshot` 在浮窗场景仍返回 1080x2412。
- 后台设置精简为“后台运行”开关 + “后台模式”切换两个控件，移除“允许后台运行（通知/电池）”和“检测当前后台模式”按钮；普通模式开启时按需自动请求通知/电池优化。
- 已移除测试期通过 `adb shell` + 内置 ADB 获取 root 的启动路径和 `/data/misc/adb/adb_keys` 授权；root 模式现在依赖 KSU 对 `dev.androidagent` 的显式 su 授权。
- 验证：KSU 授权后 App 进程内 `su -c id` 成功；root 宿主 UID 0；`am force-stop dev.androidagent` 后宿主 PID 不变；重新打开 App attach 到同一 PID；`:background` 前台服务通知恢复；`background_*` 工具出现在工具列表；workspace 文件权限被修正为 App 可读。

## 适配通用宿主 ABI 34 / Android 功能恢复（未发布）

- 宿主重构后 ABI 31 → 34，公共头命名空间改为 `插件宿主/`，插件由 `plugin_host --plugin-runner` 独立 runner `dlopen`；项目 106 个文件的 include 和内部头路径（`传输/进程插件.h`）同步迁移。
- 插件客户端入口改为 `插件客户端_运行(const ag_process_plugin_host *)`；`传输_创建` 增加完成唤醒 fd，使用 `进程完成_通知_区`；`agent.core` 和 `sdk/plugin_client` 同步。
- 新增 `plugin_host_support_client`：插件/JNI 侧的 support 用 `PLUGIN_HOST_TEST_CLIENT_LIBC` 重新编译，移除 `kernel_memory_libc.c` shim，避免内核池分配 + libc 释放导致的 `free` abort。
- 新 runner 会 `clearenv()`，Android 前端不再依赖 `AGENT_UI_SOCKET`，`tools.device` 不再依赖 `AGENT_APP_DATA_DIR`：`agent_jni.c` 构造宿主配置时把 `agent-ui.sock` 和 `adbkey.der` 注入 `frontend.android` / `tools.device` 的 config。
- JNI 启动宿主时设置 `PLUGIN_HOST_RUNNER=<libagent_host_exec.so>`；Android 宿主可执行文件不叫 `plugin_host`，否则 runner 找不到自己。
- 修复 `process_client.c` 中未初始化的 `远端钩子载荷`：未知钩子事件会把栈垃圾当指针 `free`，导致 observe runner SIGABRT、宿主退出。
- Android `minSdk` 26 → 28：新宿主使用 `posix_spawn`，bionic 从 API 28 提供；`device_screenshot` 仍需 API 30。
- 调试探针 `device_probe` / `device_tool_probe` / `command_probe` 在已有主 Activity 上不再 `finish()`，避免 `onDestroy` 触发 `nativeShutdown` 把宿主杀掉；新增 `nativeInitialized()` 和 `nativeCommand` 探针。
- `NativeAgentActivity.onResume` 不再同步查询当前会话：host 忙时 `nativeCurrentSession` 会卡住主线程，导致无障碍截屏/手势的主线程回调超时（`device_screenshot` 曾返回“截屏超时”）。
- 修复插件管理：`管理请求字符串`/`管理请求布尔` 的 `ag_buf` 未 `初始化缓冲`，打开“管理插件”时 `缓冲追加` 读垃圾指针，frontend runner SIGABRT，之后 config/history/plugins 全部无响应。
- 修复会话历史：`showConversationList` 打开面板前同步 `刷新当前会话信息`，host 忙时主线程卡住，历史面板不弹；移除该同步调用。
- 修复会话内容为空：frontend 的 `生成历史JSON` 调用 `运行时代理`/`取代理消息`，但跨进程 agent 代理的 `操作` 为空，消息列表永远是 NULL。改为直接读会话文件，并把 `tool_calls[].arguments` 补成 UI 需要的 `args` 别名。
- 修复无法新建会话：`远端域取会话管理器` 把调用方栈上的 `远端接口状态` 存进会长期使用的静态 `远端管理器`，之后 `new_chat` 调 `创建` 时 `调用远端` 解引用悬空指针，frontend runner SIGABRT。改为复制到线程局部 `远端管理器状态`。
- 修复历史不保存/重启后丢失：新会话的消息写在 `.agent/sessions/<id>.jsonl`，历史却只读 `.agent/session.jsonl`（新会话下为空）。`生成历史JSON` 现在优先读当前会话文件，空/不存在时才回退活动副本；实测新会话发送后落盘 12 行，重启后仍能读到 11 条消息（system 除外）。
- 修复“无法继续生成/无法启动 Agent 回合”：同一处 `远端管理器` 悬空状态会让 frontend 在 `new_chat` 后崩溃，之后所有 `send`/`continue` 都返回 false。修复后重复发送和继续生成都能启动回合。
- 修复会话列表“整段对话消失”：列表不再按内容指纹去重。之前空会话或内容相同的会话（包括刚创建、还没收到回复的会话）会被直接隐藏；现在 `.agent/sessions` 下每个合法会话都显示。
- 修复空会话被旧对话污染：`管理器确保当前` 不再把活动副本 `.agent/session.jsonl` 的内容复制进一个空的当前会话；`当前读取路径`/`同步活动到目标` 只在活动文件确实比空会话文件更新时才把它当作旧版写入。新增回归测试覆盖“当前指针指向空会话 + 活动文件是旧会话内容”。
- 启动恢复最后一段真实对话：如果 `.current` 指向空会话，frontend 会打开最近一个非空会话，而不是停在一个空的新会话上；实测重启后 `.current` 从空会话恢复为最近有内容的会话。
- 修复用户消息未落盘：`agent.react` 在发起模型请求前就 `同步会话`。之前只在回合结束（`turn-end`）写盘，模型请求挂起或 App 被杀时，界面上已显示的用户消息会完全丢失。实测发送后 2 秒内会话文件已有 system + user 两行，强制停止再重启仍能显示“可以试着控制我的手机吗？”。
- 验证：`new_chat` 成功生成新会话；发送测试回合后消息落盘；重启 App 后 `history` 返回 11 条消息，聊天界面正常显示 `save_test2`；连续两次发送/继续均能启动回合；新会话发送后立即落盘，强杀重启后消息仍在且标题出现在会话列表；空会话重启后保持 0 字节且 `.current` 恢复到最近非空会话；插件管理面板正常列出插件；会话历史面板正常列出 5 个会话和跨项目会话；设置页配置字段正常加载；`tools` 命令列出全部 `device_*` 工具；`device_tool_probe device_info`/`device_ui`/`device_screenshot` 均成功；宿主 + 11 个 runner 保持存活。

## tools.device 手机控制插件（未发布）

- 新增 `tools.device`：`device_info` / `device_ui` / `device_screenshot` / `device_tap` / `device_tap_text` / `device_long_press` / `device_swipe` / `device_scroll` / `device_type` / `device_key` / `device_open` / `device_apps` / `device_shell` / `device_wait`。
- 三种后端：Android 无障碍（免 root，`DeviceAccessibilityService` + `device.control` 接口）、ADB（桌面 adb 可执行文件或内置 TCP 客户端 CNXN/AUTH/OPEN/WRTE/CLSE）、root `su`；`auto` 在 Android 优先无障碍、桌面优先 adb。
- 无障碍服务支持 `canRetrieveWindowContent`、`canPerformGestures`、`canTakeScreenshot`；`device_type` 用 `ACTION_SET_TEXT`，支持中文；截屏写入工作区 `.agent/device/`。
- 内置 ADB 客户端用 mbedTLS 生成 2048-bit RSA 密钥，首次连接触发手机“允许 USB 调试”确认；兼容 PEM PKCS#1/PKCS#8 与 DER 密钥。
- 设置页新增“设备控制”入口；调试版支持 `device_probe` intent 直接验证无障碍服务。
- 新增 `agent_test_device` 集成测试（假 adb、假 `device.control`、真机 adb/TCP 只读）；`docs/plugins.md`、`docs/testing-device.md` 同步。

## trace 转发开关移到宿主（未发布）

- 进程控制块增加宿主写的 `跟踪转发` 原子标志；插件进程的 trace sink 只读该标志，0 时不编码、不走 IPC。
- 删除客户端策略接口 `传输_设置跟踪转发`；`process_client` 和 `agent_core` 不再按观察者注册打开转发。
- 宿主按进程观察者数量控制共享标志：第一个观察者出现时置 1，最后一个观察者消失时置 0；新建进程插件继承当前状态。
- 宿主自身 trace 通过 `效果_设置跟踪外发` 回调编码后广播给进程观察者；trace 编解码移到通用 `process_protocol`。
- 新增进程级测试：生产者插件 → 观察者插件、宿主文件 trace → 观察者、无观察者不广播。
- `AG_PLUGIN_ABI_VERSION` 30 → 31（进程控制块布局变化）。
- 验证：桌面 `ctest` 43/43、宿主独立测试 6/6、Android debug 构建和插件 ABI 检查通过。

## 插件适配通用宿主 ABI 30（未发布）

- 宿主删除进程内 `AG_PLUGIN_DESCRIPTOR` 宏；CMake 生成的 descriptor 包装文件改为直接定义 `ag_plugin_descriptor()`，`tests/crash_plugin.c` 同步，插件仍通过该函数向宿主提交进程描述符。
- 宿主删除 opaque `ag_host_config_ops`；类型移入 `agent/config_service.h`，仍由 `core/src/config_service.c` 实现，能力插件通过 `agent.config` 接口访问，不直接使用该类型。
- 宿主只保留通用 `ag_status`；TLS、HTTP、Provider 和工具失败改为 `support/include/agent/error.h` 的 `AGENT_ERR_*`，数值避开宿主保留区间，调用语义不变。
- `filesystem/changed` / `filesystem/restored` 与 `ag_fs_change_event` / `ag_restore_event` 移到 `support/include/agent/events.h`；`agent.core`、observe、checkpoints、frontend 和 remote codec 统一引用事件常量。
- `传输_发送描述符` 补写 `进程描述符.ABI版本`。此前该字段为 0，宿主按 ABI 30 拒绝所有进程插件启动；`process_client.c` / `agent_core.c` 补上 `插件宿主/export.h`。
- `tests/test_kernel_manager` 按当前 `ag_context` 值句柄修正比较写法。
- 验证：桌面 `ctest` 40/40、含 UI 构建的 `scripts/test.sh` 通过；Android debug 构建和插件 ABI 检查通过。

## 通用插件宿主独立（未发布）

- 新建同级项目 `../通用插件宿主`：原 `内核/` 内容平移到 `src/`，宿主必需的通用 support 移到 `src/support/`；宿主项目不包含 Agent SDK、能力插件、Android 前端和第三方库。
- 宿主自带标准 SHA-256（`src/support/src/sha256.c`），移除宿主对 mbedTLS 的依赖；AndroidAgent 的 HTTP/TLS 仍使用本地 `third_party/mbedtls`。
- AndroidAgent 通过 `AGENT_HOST_ROOT`（默认 `../通用插件宿主`）把宿主项目加入构建；`agent_host_exec` 使用 `PLUGIN_HOST_*` 源码，产物 `libagent_host_exec.so` 名称不变。
- 宿主测试（config/plugin store/process IPC/CLI/SHA-256）迁到 `../通用插件宿主/测试/`；AndroidAgent 保留 Agent 集成测试。
- 宿主公共头文件命名空间从 `agent/...` 改为 `插件宿主/...`；`AGENT_KERNEL_INPROCESS_TEST` 改为 `PLUGIN_HOST_INPROCESS_TEST`，宿主测试宏同步。`ag_*` / `AG_*` 插件 ABI 前缀保持不变。
- 边界、唯一宿主和 ABI 检查拆分：宿主项目负责自身检查，AndroidAgent 保留集成包装脚本。

## 进程插件清理与配置统一（未发布）

- 删除 in-process 动态插件路径：`注册动态插件`/`加载动态插件`/`动态加载.c`/`dynamic.h` 和对应测试；产品宿主只通过 `注册进程插件` 启动 fork 子进程。
- 新增 ELF 固定元数据 `ag_plugin_metadata`（`agent/plugin_metadata.h`）和 `插件来源/插件元数据.c`；`plugin_dirs` 扫描直接读插件 ID，不再把空 ID 写回配置。所有产品插件在 descriptor 文件里生成元数据，注册后与 `ag_plugin_descriptor()` 的标识校验。
- 配置统一：`disabled_plugins[]` 是唯一禁用表示；删除 `plugins[].disabled` 兼容；`plugins[]` 的 `id` 必填非空；`plugin_dirs` 展开条目只存在于运行时、不写回；删除 `require_signature`。
- 进程路由：删除代理自己的 `提供列表`，改用 `依赖_查找提供者`（exact→提供→平替）；宿主分配全局路由 ID，修跨源调用 ID 冲突；源/目标崩溃、超时和代理停止都释放路由和源引用；代理序号回收。
- 依赖门/租约：接口调用走 `插件使用_进入(使用定向)`，按调用方声明的插件 ID 依赖允许正向调用，并由宿主推导反向依赖；删除 `使用回调` 和 `agent.tool`/`session-runtime.callback` 特例；事件广播为接收方建带使用租约的临时路由；管理调用保留自身租约。
- 生命周期：`AG_EVENT_PLUGIN_LIFECYCLE` 统一广播 registered/enabled/disabled/unloaded；`hook.add` 按事件名订阅过滤；卸载只由使用租约和必需依赖决定，删除 `添加上下文检查` 全局否决。
- 旧宿主扩展点 `调用插件接口`/`添加上下文*`/`发出事件`/`调用插件管理` 用 `PLUGIN_HOST_INPROCESS_TEST` 隔离，只给白盒测试编译；产品宿主不再导出插件/控制面符号。
- 删除签名校验链路：verifier API、`注册插件签名校验`、Android `.sig`/`verify_plugin`/`verifyPluginSignature` 及其 JNI/Java 回调；`.verified` 只做 SHA-256/TOCTOU 缓存。
- `list` 删除 `loaded`/`state`；Android 插件面板只按 `enabled` 显示；`source` 记录真实进程插件路径。
- 进程隔离加固：插件子进程 fork 后关闭除自身 IPC/完成/就绪 fd 外的所有 fd；Android App 与 `frontend.android` 改用私有目录命名 Unix socket，宿主不再保留/传递 App fd；宿主和插件子进程设置 `PR_SET_PDEATHSIG`，管理器关闭时回收剩余子进程；相对插件路径优先可执行目录；`.verified` 拒绝符号链接自证。
- 新增 `agent_test_plugin_metadata`、`agent_test_host_config`；更新 `agent_test_plugin_store`；桌面/进程宿主测试通过。

## 内核内部代码整理（未发布）

- 插件状态保持 `已启用` / `已停用` 二元状态；删除 `操作中` 重入保护，改用使用记录租约：`应用` 执行期持应用租约，每个清理回调执行期持清理租约，`停用` 的依赖/卸载检查期持验证租约。任何活动租约都让停用/卸载/重载返回 `BUSY`；已停用插件持清理租约时启用也返回 `BUSY`。
- 删除内核级配置检查扩展点：删 `ag_host_config_check_fn` 和 `效果_配置检查`，`添加上下文检查` 只接收卸载检查；配置检查统一由 `agent.config` 提供。`AG_PLUGIN_ABI_VERSION` 从 27 升到 28，旧动态插件按版本拒绝。
- 删除进程插件 `生命周期等待中` / `待处理管理` 全局队列；握手和应用期间目标子进程自己的管理请求直接返回 `BUSY`，其他代理按命令边界执行；代理上下文销毁时清空 `代理->上下文` / `应用中`。
- 宿主 API 收敛到进程级唯一运行时：`注册插件/启用/停用/卸载/重载/加载/内省/提供者解析/调度泵` 不再接收 `ag_plugin_runtime *`，内部统一使用进程内核对象；`创建插件运行时` 返回状态码，`销毁插件运行时(void)`。
- 运行时类型不再出现在公共头文件：删除 `取上下文内核()`，Provider/Session/Agent 工厂和 `ag_agent` 去掉 runtime 参数/字段；`agent.domain` 的能力表/实例计数改为进程级单例；`AG_PLUGIN_ABI_VERSION` 升到 29。
- 新增 `内核_同步` 统一公共入口的调度判定；管理器各模块删除重复的 `是调度线程()` / `提交内核命令` 分支。
- 插件表内省改为单次快照查询，删除 8 路字符串查询枚举；布尔查询合并；冲突枚举只保留一条遍历路径。
- 使用记录句柄改为值对象，去掉每次进入/退出的两次堆分配和回滚分支；记录链表仍只在调度线程修改。
- 钩子/检查/观察器条目改为独立分配、按指针清理；删除重复事件名拷贝和回调地址比较，观察器快照不再依赖数组存储地址。
- 宿主配置新增 `复制宿主配置`；插件管理模型复用 `释放宿主配置`，消除 libc/内核池混用。复制失败时宿主创建失败，不再出现 OOM 后写回缺少插件条目的配置。
- 新增 `缓冲追加JSON字符串`，主程序、插件管理方法、CLI 通道共用同一份转义实现。
- 进程插件抽出 `终止子进程` 和管理调用回复助手，收拢重复的 kill/waitpid 与结果发送。
- `test_kernel_robustness` 新增生命周期租约回归：应用内自停、卸载检查内自停、清理内自启/自停/自卸/自重载、运行期销毁清理内自启均返回 `BUSY`。
- 完整 `ctest` 37/37 通过；ASan 内核测试 6/6 通过；`检查内核边界.sh`、`检查插件ABI.sh` 通过。

## 宿主单任务无锁与 UI 分类删除（未发布）

- 删除 `ag_plugin_file.界面插件` 和 manifest `kind` 解析；删除无调用者的 `加载界面插件目录`；插件来源只做路径边界、SHA-256、`.verified` 副本和签名校验。manifest 只描述文件位置和完整性。
- `内核/进程/进程插件.c` 删除管理器线程和全部 `pthread_mutex_t` / `pthread_cond_t`；完成通知改为「全局完成位图 + 可 poll 唤醒 pipe」，`运行宿主` 统一 poll 内核 eventfd、进程完成 pipe、CLI fd，并批量扫描完成位。
- CLI 通道改为非阻塞 Unix socket 状态机；请求在主循环（调度线程）直接执行 `执行插件管理方法`，不再有 accept 线程，修复停止 join 死锁和后台线程使用内核池的问题。
- 进程插件发起的 `plugin.management` 改由 `执行代理管理方法` 在调度线程加自身租约执行；注册/应用等待期间请求排队，生命周期结束后统一处理，避免重入插件表。
- `scripts/检查内核边界.sh` 扫描整个 `内核/`，禁止 `pthread_create`/`pthread_join`/`pthread_mutex`/`pthread_cond` 和 `界面插件`；futex 只用于睡眠唤醒。
- 新增 `agent_test_cli_channel`；完整 `ctest` 37/37 通过。
- MPK/POE/MTE 本次不引入：ARM POE 要求 Armv8.9/9.4 + Linux 6.12+，Android 没有 pkey ABI 且 seccomp 拦截；MTE 不是按页保护域。隔离继续由进程边界保证。

## 插件管理扩展点与 CLI（未发布）

- 删除 `取宿主管理操作()` 全局 ops 表和 `内核/宿主管理.c`；插件管理改为内核扩展点 `调用插件管理(调用者, 方法, 参数, 输出, 错误)`。
- 管理调用按 `插件使用_进入(使用自身)` 给调用者加自身租约；非调度线程提交内核命令并等待；调度线程（插件应用/清理/钩子）调用直接返回 `AG_ERR_BUSY`，禁止重入生命周期。插件在管理调用期间停用/卸载自己会因租约返回 `AG_ERR_BUSY`；CLI 不是插件、不持有租约，可管理所有宿主插件。
- 新增 `plugin_host ctl` 客户端和 Unix socket CLI 通道：`list/status/enable/disable/reload/unload/load/load-manifest/load-dir`，`--control` 开启通道。
- 宿主 `--config` 文件成为插件状态唯一来源：`plugins[]` 是应加载集合，`disabled_plugins[]` 是已注册未启用集合；管理命令先改运行时再原子写回配置，`unload` 从 `plugins[]` 移除，`load` 追加。`--config-json` 没有配置文件时只改运行时。
- Android JNI 只在 `host.json` 不存在时生成种子配置，使用相对插件文件名和 `control_socket`；宿主按自身可执行目录解析相对路径，不再从 App `config.json` 注入禁用列表，也不再覆盖已存在的宿主配置。
- `frontend.android` 改用 `调用插件管理`，插件面板只列 22 个宿主插件；15 个 `ui.android.*` 明确为 `frontend.android` 内部 UI 组件，不单独启停、不进入插件状态，JNI 通过 `ui_components` 注册全部组件。
- 签名校验改为窄接口 `注册插件签名校验(调用者, 函数)`，签名回调仍由 `frontend.android` 通过 IPC 调 App 的 APK 证书校验。
- 内核边界恢复：控制面使用内核 JSON 解析 + 最小 JSON 写出，不在 `内核/` 依赖 yyjson。
- 桌面 `ctest` 32/32 通过；`检查内核边界.sh`、`检查插件ABI.sh` 通过；Android debug 构建、真机宿主启动/CLI 管理/重启持久化验证通过。

## Android 宿主子进程与 IPC（未发布）

- App 进程不再创建插件运行时、不链接内核/`agent_sdk`/能力插件；`libagentnative.so` 只保留 JNI、IPC 客户端和 Java UI。
- 新增可执行宿主 `libagent_host_exec.so`：由 App `fork/exec`，加载 21 个独立能力插件和 `frontend.android` 协议插件。Android 原生库改为 legacy packaging，确保 APK 解压出的宿主和插件具有可执行权限。
- 新增 `agent/host_control.h` 与 `取宿主管理操作()`：`frontend.android` 通过版本化只读 ops 使用插件表内省、动态来源、启停、冲突和签名校验，不依赖内核内部符号。
- 新增 `platform/android/frontend_android.c`：长度前缀 JSON 帧协议、会话/配置/插件面板/命令/作业/工作区/UI 目录、事件回传、授权/提问/签名同步回调。读线程与请求工作线程分离，授权等待期间仍可处理取消和回包。
- `platform/android/agent_jni.c` 改为纯 IPC 客户端：`socketpair` + `fork/exec`、请求/响应匹配、事件队列、Java 回调线程；Java native 方法签名保持不变。
- 删除 `platform/android/android_ui_plugins.c` 的内核注册路径；15 个 `ui.android.*` 改为 `frontend.android` 维护的前端目录，`AndroidUiHost` 只按宿主返回结果实例化渲染器。
- Android 构建的 ABI 检查目标从 `libagentnative.so` 切换为 `libagent_host_exec.so`；宿主隐藏内部符号，只导出公共插件 API 与 `取宿主管理操作`。
- 真机验证：宿主子进程启动并加载 22 个 Agent 侧插件，App 初始化、历史恢复、UI 目录注册、插件面板、发消息进入 Agent 回合均正常；桌面 `ctest` 31/31 通过。

## 无内置插件与 SDK 拆分（未发布）

- 删除 `agent_builtin` / `catalog` / `descriptors` / bundle 加载路径；21 个能力各自构建为独立 `.so`，每个导出一个 `ag_plugin_descriptor`，由 `plugins/agent.plugins.json` manifest 加载。宿主不保存能力清单，也不规定一个插件实现多少能力。
- `core` 拆分为 `agent_sdk`（数据契约/消息/配置类型/Agent 句柄/接口助手）、`agent_domain_impl`（只链接进 `agent.domain` 插件）、`agent_config_service`（只链接进 `agent.config` 插件）；新增 `agent_plugin_sdk` 承载线程运行时/token 估算/diff/Base64 等插件公共辅助。能力插件不再链接域/配置实现。
- 插件 ID 去掉 `builtin.`：`agent.config`、`agent.domain`、`workspace`、`tools.*`、`provider.*`、`session.*`、`agent.react`、`command.core`、`checkpoints`、`observe`、`skills`、`mcp`、`jobs`、`context.recall`、`prompt.default`；UI 改为 `ui.*` / `ui.android.*`。
- 配置检查改为 `agent.config` 接口的检查项（旧/新配置），域插件不再依赖进程配置服务；配置服务与域实现各自只存在于对应插件模块。
- `plugin_host` 从 manifest 加载 21 个独立模块并全部启用；桌面 `ctest` 31/31 通过。
- Android 曾使用 `agent_plugins_static` 静态过渡组合根；现已由下面的“Android 宿主子进程与 IPC”替代。

## 单一宿主与插件包（未发布）

- `内核/` 收敛为**一个编译目标** `plugin_host`：管理器/调度/内存/插件来源全部直接编入可执行程序，删除 `plugin_host_core` / `agent_plugin_sources` 库；测试和 Android 宿主需要宿主实现时直接编译同一份源码，不再链接宿主库。
- Agent 域接口化：`agent.domain` 注册 `agent.domain` 接口，能力插件在应用时 `获取代理域(上下文)` 得到 `ag_agent_domain` 句柄，通过 `添加上下文工具(域, ...)` / `创建代理(域, ...)` 等入口调用；能力插件不再直接链接 `agent_domain.c`。
- （已删除）曾引入 bundle 多描述符机制；当前只保留单描述符插件模块。
- 新增 `libagent_builtin_plugins.so` 内置插件包，包含配置、Agent 域和全部内置能力插件；桌面 `plugin_host` 通过运行时加载它，不再把 `agent_builtin` 静态链接进宿主。Android 仍使用静态内置组合根：Android linker 不允许插件包从 `libagentnative.so` 的 local group 解析宿主符号，插件包化需要单独的 Android 宿主 ABI。
- Android 启动继续使用 `注册内置模块` / `加载内置默认插件`；配置读写仍走 `agent.config` 接口；插件面板改为枚举运行时已注册插件，不再依赖静态 catalog 的第一层枚举。
- `取上下文内核` / `添加上下文检查` 成为内置插件包需要的公共 `AG_PLUGIN_API` 扩展点；`scripts/检查插件ABI.sh` 同步放行这两项并继续拒绝其他内部符号。
- `调用会话运行时` 改为头文件内联的 `session-runtime` 接口调用，宿主不再链接 `session_runtime.c`；`内置默认配置` 迁移为 core 的 `配置产品默认值`。
- `AG_PLUGIN_ABI_VERSION` 递增到 27。桌面 `ctest` 31/31 通过，`plugin_host` 可直接加载内置插件包；Android debug 构建、APK 原生库 ABI 检查通过并在真机启动正常。

## Agent 配置插件与接口化（未发布）

- 新增 `agent.config`：把 `core/src/config.c` 的进程配置服务注册为 `agent.config` 插件接口；`catalog.c` 把它放在内置插件启用顺序第一位。
- 删除 `取代理配置(void)` / `设置代理配置(const ag_config *, ...)` 直接访问器；改为 `取代理配置(调用者)` / `设置代理配置(调用者, ...)`，调用者必须声明 `agent.config` 依赖。`agent.domain`、`workspace` 依赖链已带上该插件。
- `command.core`、`session.jsonl`、`session.runtime`、`mcp` 的配置读取全部改走各自插件上下文；`agent_domain.c` 作为域实现读取进程配置服务，避免在配置设置回调里重入配置接口。
- 修复 Android 启动时从未写入配置的回归：宿主在加载内置插件包并启用宿主插件后，通过 `设置代理配置(状态.宿主上下文, &状态.配置, ...)` 写入配置；SDL/CLI 同样在创建运行时后写入启动配置。
- 配置检查收敛为“存在活动 Agent 时拒绝更换 Provider/Session/Agent 循环”；配置更新调用链持有的使用记录仍然有效（阻止更新期间卸载配置插件/调用方），但更新操作自身不再被当成需要稳定旧选择的外部消费者。
- 运行时销毁时 `agent.config` 清理进程配置；`清除进程配置` 延迟回收旧配置，保证并发读者指针有效。
- `AG_PLUGIN_ABI_VERSION` 递增到 26；`agent_test_config` 增加配置插件接口、无依赖拒绝、指针稳定、依赖阻止卸载和销毁清理覆盖。完整 `ctest` 31/31 通过。

## 单调度线程命令队列与内核内存（未发布）

- 内核改为进程内单实例：第二个 `创建插件运行时` 返回 `AG_ERR_BUSY`；trace sink 去掉引用计数。
- 新增 `内核/调度/提交队列.c`（无锁 MPMC 环）和 `内核/调度/命令队列.c`（eventfd 唤醒、futex 完成）；**内核不创建线程**，创建运行时的线程就是调度线程。所有会改内核状态/内存的公共入口提交栈上命令，调度线程通过 `泵内核调度` 执行，重入直接内联。
- `agent_kernel` 主线程跑 `运行宿主`（循环 `泵`）；Android/SDL 主循环每帧 `泵内核调度`；CLI 主线程把 Agent 放工作线程、自己 `泵`。
- 内核内删除所有 `pthread_mutex_t` / `pthread_cond_t`；`scripts/检查内核边界.sh` 会拒绝它们。
- `调用插件接口` 和 trace 观察器在调用方线程执行实际回调，保留 `_Thread_local` 会话/工作区上下文；调度线程只解析接口/进入退出使用记录。
- 内省返回的字符串在插件注销时进入退役列表，延迟到运行时销毁释放，不再悬空。
- 引入 `内核/内存/内存管理.c/h`（原始单任务尺寸类池，窗口改为 1GiB）和 `内核/内存/内核内存.c` 唯一入口；管理器/运行时/宿主配置只走池，池达不到的请求返回 NULL，不再回退 libc；调度器/插件来源保留 libc。
- 窗口基址按平台：Android arm64 39 位用户地址空间从 8GiB 起（实测映射 `0x200000000`），桌面 x86_64 从 32TiB 起（ASan 也可用，实测 `0x200000000000`）。
- 删除内核对 yyjson 的依赖；新增 `内核/插件来源/JSON值.c` 自实现 JSON DOM 解析/序列化，节点和字符串全部池分配；删除 `内核内存_还外部`，内核不再释放任何池外指针。
- 调度循环改为阻塞等待：`泵内核调度(内核, -1)` 用 `poll` 睡在 eventfd 上，没有命令就不循环；`运行宿主` 无截止时传 `-1`，有 `--run-seconds` 时传剩余毫秒。
- 宿主不再安装 `SIGINT`/`SIGTERM` 处理函数：默认动作直接终止进程，内存由操作系统回收；只有 `--run-seconds` 截止时间用于正常退出。
- 修复 `app/CMakeLists.txt` 的 `kernel` → `内核` 路径；mbedtls 配置检查在 framework 缺失时跳过。

> Android 0.5.2 收敛为两态插件模型：只保留已启用/已停用，启用中/停用中只是内部操作；依赖必须已启用，不会自动打开停用插件；0.5.0 把 Android 原生 UI 拆成 15 个由 C 内核管理的细粒度 UI 插件；0.4.4 把动态插件校验接回 `注册动态插件` 并在插件面板展示 `提供` / `平替` / 冲突；0.4.3 删除 kernel_compat 能力兼容层；0.4.2 删除旧插件模块/加载/内省兼容包装；0.4.1 移除内置插件特殊加载/关键插件保护，加载器切到新内核 API；0.4.0 完成插件内核迁移；0.3.49 修复核心插件被禁用导致初始化失败；0.3.48 把全部内置插件（Agent + UI）纳入管理面板；0.3.47 新增插件管理界面；0.3.46 改为每个会话独立的模型配置；0.3.45 修复模型档案切换后上下文窗口不一致，撤回按模型名推断；0.3.43 新增 token 感知上下文压缩和模型主动回忆；0.3.42 新增受管后台 Shell 任务；0.3.41 新增模型主动提问 `ask_user` 和工具授权反馈输入；0.3.40 新增运行轨迹查看和首 Token 平均时间；0.3.39 按 DSH 的 workspace-write 思路新增“仅修改工作区”模式，移除设置里的 Shell 开关，并把思考强度从设置页移到输入栏的模型/思考控制；0.3.38 完成文件系统与 MCP 会话隔离；0.3.37 实现多实例会话并行；0.3.36 实现工作区热切换、UI 字体刷新和动态插件签名；0.3.35 把内核改为通用插件宿主 + Agent/UI 域；0.3.34 增加内核运行期插件卸载/重载并收紧插件边界；0.3.33 把工作区从配置和内核对象中彻底移除，改由 `workspace` 插件注册通用 `workspace` 服务；0.3.31 把会话列表按工作目录分组；0.3.30 按模块化/插件化重做多会话；0.3.28 把新建会话改成“新任务草稿”；0.3.0 起默认 UI 为 **Java + AndroidX/Material Components 原生前端**，通过 JNI 调用 C core。

## 内核模块化与中文命名（未发布）

- `内核/管理器/kernel.c` 拆成 8 个模块：插件表、依赖、上下文、生命周期、使用记录、效果、接口调用、运行时；模块间契约集中在 `内核/管理器/内部.h`。
- `内核/manager` → `内核/管理器`，`内核/sources` → `内核/插件来源`，`内核/include` → `内核/包含`；内核实现文件和内部结构体改用中文名。
- 目录发现统一到 `内核/插件来源/目录扫描.c`，`配置.c` 只消费路径，不再自己 `scandir`。
- 移除全局单例和 `单例锁`：`创建插件运行时` 由组合根持有；当前约束是进程内唯一活动实例，重复创建返回 `AG_ERR_BUSY`。
- 澄清层级：内核本身是通用插件宿主；`ag_plugin_runtime` / `创建插件运行时` 是插件管理器模块的运行时结构体，历史名带 kernel，但不是内核。
- 新增 `解析宿主配置文本` 和 `--config-json`：宿主配置既可从文件读取，也可直接传 JSON 字符串。
- 宿主不再注册 `builtin.host.kernel`，不再发出 `host/tick` / `host/stop`；零插件可启动，周期任务由插件自己的线程负责。
- `agent_host` 不再 PUBLIC 导出 `core/include`；插件管理器只依赖 `内核/包含` 和 `support/`。
- `scripts/check-kernel-boundary.sh` → `scripts/检查内核边界.sh`，检查所有管理器模块。
- 内核测试：manager/robustness/boundary/host/kernel 全通过。

## Android 原生 UI（未发布）

- Android 构建只保留 Java/AndroidX 原生前端：`NativeAgentActivity` 是唯一 launcher，安装脚本也直接启动它。
- 删除 Android 的 SDL 回退入口：移除 `AndroidManifest` 的 `org.libsdl.app.SDLActivity`、`platform/android/main.c`、`org/libsdl` Java 壳，以及 `app/CMakeLists.txt` 的 SDL/FreeType/`libmain.so` 构建；APK 只包含 `libagentnative.so`。
- Android 插件管理面板不再列出 SDL UI 插件，只展示 `ui.android.*`；`disabled_ui_plugins` 在 Android 上只过滤原生界面插件。
- SDL UI 仍用于 Linux 桌面构建，不影响 `core`、插件 ABI 或 NDK 原生库。

## 扩展点使用门与 ABI 20（未发布）

- `AG_PLUGIN_ABI_VERSION` 递增到 20，动态插件必须重新编译。
- 内核为进程级单例：首次 `创建内核` 初始化，重复调用返回 `NULL` + `AG_ERR_BUSY`；`取全局内核` 访问既有实例，`销毁内核` 后置空。内核持有递归宿主锁、使用锁、钩子/检查/观察器列表。
- `ag_kernel` 增加使用记录：`(目标插件ID, 调用者插件ID) → 计数`。定向接口调用、钩子和观察器回调期间由内核记使用；`停用插件` 和 `更新内核配置` 检查使用记录，忙碌时返回 `AG_ERR_BUSY`。
- 删除裸指针 `取插件接口`；所有调用方迁移到 `调用插件接口(内核, 调用者, 需求ID, 接口标识, 回调, 用户, 错误)`。调用者必须是插件上下文，且 `依赖`/`可选依赖` 包含需求插件 ID；插件自调用允许。回调返回后接口指针失效。
- 删除 `ag_lease` / `宿主获取租约` / `宿主释放租约` / `宿主租约数量` / `宿主有活动租约`；Agent 域不再手写租约。新增 `宿主有活动使用` 供配置检查使用；Agent 实例数量由 Agent 域单独计数，配置更新仍要求先销毁 Agent。
- 新增 `agent.domain` 插件，持有 Agent 工具/Provider/Session/Prompt/Loop/Command 的域注册表和生命周期检查；所有能力插件依赖该插件。内置 Agent 插件数为 20。
- 删除 root 上下文：Android 组合根为 `host.android`，SDL 组合根为 `host.desktop`；host 插件通过 `添加上下文钩子` 注册文件恢复/变化钩子，不再有 `取根上下文` 或 root 特判。
- `发出事件` 只接受插件上下文；组合根事件统一用 host 插件上下文发出。`调用工具` 始终用工具所属插件上下文触发 `tools/*` 事件。
- 观察器收归内核：`support/src/trace.c` 只暴露 `设置跟踪接收器` / `记录跟踪` 单一 sink；内核持有观察器列表、在回调期间记 owner 使用并分发。删除 `注册跟踪观察器` / `注销跟踪观察器` / `观察器绑定` / `观察器转发`。
- `workspace`、`jobs`、`session-runtime`、`runtime-tools`、`context-archive`、`user-input` 全部改为 `调用插件接口`；jobs/session-runtime/runtime-tools 的接口绑定只在回调期间有效。
- 测试：`agent_test_kernel_manager` 覆盖依赖门、自调用、`提供`/`平替` 解析和使用记录阻塞停用；`agent_test_observe` 覆盖内核观察器分发；`agent_test_plugin_hotplug` 覆盖有 Agent 能力注册时禁止停用 `agent.domain`；`ctest` 29/29 通过，Android debug 构建通过。

## 内核重入与并发加固（未发布）

- 插件条目独立分配，插件表只保存稳定指针；`应用`/清理回调里注册插件不再因插件数组 realloc 触发 use-after-free。
- 新增递归宿主锁，保护插件表、钩子、检查、观察器；插件注册/注销/内省不再有数据竞争。
- 事件、观察器、卸载检查改为锁内快照 + 使用记录固定所有者，回调在锁外执行；观察器回调里再注册观察器不再读锁升级死锁。
- 修复 `销毁内核` 先释放条目导致清理回调按 ID 查找悬空指针的问题：先销毁所有上下文，再统一释放条目。
- 新增 `agent_test_kernel_robustness`，覆盖应用期重入注册、观察器重入、并发注册/内省；本地 ASan/TSan 验证通过。

## 内核生命周期与配置所有权（未发布）

- `上下文_销毁` 增加 teardown 栅栏：清理阶段 `添加上下文清理` / `钩子` / `观察器` / `检查` / `接口` 返回 `AG_ERR_BUSY`，避免清理链条目丢失和悬空观察器。
- `注册插件` 深拷贝描述符的名称、版本、描述、`配置模式JSON` 和依赖/可选依赖/提供/平替数组；注册返回后调用方可以释放原描述符，动态插件仍由内核在卸载时 `dlclose`。
- `更新内核配置` 在没有 `更新` 回调时使用写时复制，旧配置延迟到销毁内核时释放；Agent 的 `代理配置更新` 原地更新时旧字段延迟到配置对象释放，避免并发读者拿到悬空字符串。
- `取内核配置` 使用原子指针发布；已取得的配置指针在销毁内核前保持有效，原地更新可能改变字段值。
- `agent_test_kernel_robustness` 增加 teardown 栅栏、描述符生命周期、配置旧指针回归；`agent_test_config` 增加 Agent 原地更新旧字段保留测试；本地 ASan 验证通过。

## 通用插件宿主 kernel/（未发布）

- 新增可执行宿主 `agent_kernel`：拥有 `main`、主循环、宿主配置和统一的动态插件加载管线；插件管理器核心 `agent_host` 作为内部库链接。
- 插件管理器核心迁入 `kernel/manager/kernel.c`：插件数组、插件 ID、依赖/提供/平替、生命周期、上下文/接口表、使用记录、钩子/观察器/检查都在这里；不再依赖 dlopen、清单 JSON、SHA-256 或签名。
- `loader.c` / `plugin_store.c` 下沉为 `kernel/sources/manifest.c`、`dynamic.c`、`store.c`，作为可选插件来源；只有需要清单/动态/目录校验的宿主和测试才链接 `agent_plugin_sources`。
- 新增宿主插件 `builtin.host.kernel`，主循环每 200ms 通过它发出 `host/tick`，退出前发出 `host/stop`；插件可注册钩子参与宿主循环。
- 新增 `kernel/kernel.json.example`、`kernel/README.md` 和示例动态插件 `kernel/hello.c`；宿主使用 `--config` / `--plugin` / `--disable` / `--list` / `--run-seconds` 启动。
- CTest 新增 `agent_test_kernel_host`，验证宿主可独立启动、加载动态插件并运行主循环；全量 30/30 通过。

## 通用内核重构（未发布）

- 内核公共 ABI 不再依赖 `ag_config`：`host.h` 只包含 `agent/error.h` 和 `agent/trace.h`；配置改为 opaque `void *` + `ag_host_config_ops`（复制/释放/可选原地更新）。Agent 配置类型和 `代理配置操作` 留在 `core/src/config.c`，通过 `取代理配置` 访问。
- 拆分构建目标：`agent_host`（kernel/service_registry/loader/plugin_store）不依赖 Agent 域；`agent_agent_domain`（message/config/agent_domain/agent_handle/session）链接宿主；`agentcore` 作为兼容聚合。`loader.c`/`plugin_store.c` 只 include `agent/host.h`。
- 使用记录按插件 ID 归属，替代旧的全局租约豁免；停用和配置更新检查活动使用，Agent 实例由 Agent 域单独计数。
- `agent_test_kernel_manager` 改为只链接 `agent_host` 的宿主-only 测试；新增 `scripts/check-kernel-boundary.sh` 并接入 CTest，禁止宿主头/宿主源出现 `ag_config`、`agent/config.h`、`agent/kernel.h`。
- 删除 `core/src/kernel_legacy.c`、`ui/ui_plugin.c` 的 `#if 0` 迁移参考块、`config.c` 未使用的 `取JSON布尔`，以及从未被调用的 `移除=false` 卸载检查分支。
- 修复 `plugins/builtin/fs.c` 的 4 处 `yyjson_doc_free` 后继续使用路径的 use-after-free（`fs_read`、`fs_edit`、`fs_multi_edit`、`fs_list`），以及 `plugins/builtin/observe.c` 提前释放 `yyjson_mut_obj_add_strn` 临时字符串导致的 use-after-free；ASan 28/28 通过。
- `AG_PLUGIN_ABI_VERSION` 递增到 16，动态插件必须重新编译。

## 两态插件模型（0.5.2）

- 插件状态只保留两个原子值：`true` = 已启用，`false` = 已停用；`启用中` / `停用中` 是内部操作过程，不属于插件状态。
- 启用过程中插件仍是已停用，只有 `应用` 成功后才切换为已启用；停用过程中插件仍保持已启用，只有上下文清理成功后才切换为已停用。
- `取插件状态` 只返回 `AG_PLUGIN_STATE_ENABLED` / `AG_PLUGIN_STATE_DISABLED`；`插件已启用` 与它一致。
- 依赖必须已经启用，不再递归自动启用停用插件；启用依赖方会返回 `AG_ERR_UNSUPPORTED`，不会偷偷打开停用插件。
- 显式 `启用插件` 成功后才改变状态，失败保持原状态；`重载插件` 先停用再启用，失败恢复旧配置。
- 启动阶段的配置禁用从 `卸载插件` 改为 `停用插件`：禁用的内置插件仍保留注册信息但保持停用；Android UI 插件同样改为停用，之后可直接重新启用而无需重新注册。
- 插件管理界面统一使用“已停用”措辞，开关只对应启用/停用，不对应卸载。
- `agent_test_kernel_manager` 增加断言：停用 provider 后启用 consumer 失败，且 provider 保持停用；显式启用 provider 后才恢复。
- 完整 `ctest` 27/27 通过。
- 版本 0.5.2（versionCode 64）。

## Android 原生 UI 插件化（0.5.0）

- 新增 15 个 `ui.android.*` C 内核插件：`theme`、`shell`、`chat`、`composer`、`usage`、`sessions`、`trace`、`jobs`、`attachment_preview`、`permission`、`ask_user`、`settings`、`settings.provider`、`settings.plugins`、`settings.workspace`。
- 每个 UI 插件都是真正的 `ag_plugin_v2`：ID、依赖、`提供`、`平替`、启用状态和冲突全部由现有 C 内核管理；`platform/android/android_ui_plugins.c` 只负责注册描述符，并通过 JNI 把类名交给 Java 渲染层。
- Java 侧新增 `AndroidUiPlugin` / `AndroidUiHost`：`AndroidUiHost` 只按 C 内核传下来的类名实例化渲染器，不做依赖解析、冲突判断或启用状态维护，避免出现第二个 Java 内核。
- `NativeAgentActivity` 变成薄宿主：只创建 `top` / `content` / `bottom` / `overlay` 四个槽、初始化 JNI，然后挂载 C 内核启用的 UI 插件；聊天、输入栏、用量环、工具栏分别由 `chat` / `composer` / `usage` / `shell` 插件创建视图。
- 会话、轨迹、后台任务、附件预览、设置和权限/提问插件接管对应入口；设置页的 Provider、插件管理、工作环境三个分组分别由 `settings.provider` / `settings.plugins` / `settings.workspace` 控制显示。
- 插件管理面板显示 Android 界面插件分类和“Android 界面可用（重启生效）”状态，统计拆分为 Android 15 个 + SDL 11 个；禁用聊天、后台任务、Provider 设置插件后重启，对应界面/分组确实消失，重新启用后恢复。
- 完整构建通过；模拟器验证 15 个 Android UI 插件全部 attach，聊天、输入栏、用量环、轨迹、后台任务、设置分组和插件管理正常。
- 版本 0.5.0（versionCode 62）。

## 动态插件校验与冲突展示（0.4.4）

- `注册动态插件` 重新接入完整性校验：计算 SHA-256、写入同目录 `.verified/<摘要>.so`、执行可选签名校验后才 `dlopen`，关闭校验与加载之间的 TOCTOU 窗口。
- `验证插件文件` 识别 `.verified` 中的内容寻址副本（目录名 `.verified` 且文件名等于内容 SHA-256）并直接复用，避免重复签名和嵌套 `.verified`；Android 加载器不会因为二次校验找不到 `.sig` 而失败。
- `agent_test_plugin_store` 增加已验证副本复用、普通路径完整校验和签名调用次数断言；新增 `agent_test_dynamic_plugin` 从临时目录真实 `dlopen` 示例插件，验证注册、启用、工具可见和卸载。
- `nativePlugins` 返回每个插件的 `provides` / `replaces`，并返回内核 `内核插件冲突数量` / `取内核插件冲突` 枚举的 `conflicts`；Android 插件管理面板显示“提供/平替”行，顶部红色警告列出冲突对，搜索也匹配这两个字段。
- 内核旧实现 `core/src/kernel_legacy.c` 按用户要求保留为备份，不参与编译，不删除。
- 完整 `ctest` 27/27 通过；Android debug/release 构建通过；真机 `PGZ110` 安装启动正常，插件面板显示 19 个 Agent + 11 个界面插件（当前无内置冲突）。
- Android 插件管理 BottomSheet 禁用面板拖拽并固定 90% 高度，所有上下滑手势交给内部 `ScrollView`；真机验证向上滚动到列表中部后再下滑，页面不再关闭，列表能正常回到顶部。
- 版本 0.4.4（versionCode 61）。

## 删除能力兼容层（0.4.3）

- 删除 `core/src/kernel_compat.c` 和 `core/include/agent/compat.h`；内核/兼容层不再有通用能力注册表。
- Agent 域改为 `agent_domain.c` 内部注册表：工具、Provider、Session、Session Manager、Prompt、Agent 循环、命令都按域+名称存在 Agent 域，不再经过内核。
- 新增 `core/src/service_registry.c` 和 `agent/service.h`：`添加上下文服务` / `取内核服务` 只管理跨插件运行期服务，服务名不进入内核插件依赖解析。
- UI host 改为直接维护 slot 列表：设置分组、聊天渲染器、输入动作、授权提示、授权面板、字体、输入面板不再注册到内核能力表；插件上下文清理时按 owner 移除对应 slot，字体 provider 会调用销毁回调。
- 删除 UI 里基于内核能力表的重建扫描逻辑（保留为未编译的迁移参考）。
- 完整 `ctest` 26/26 通过；Android debug/release 构建通过，模拟器/真机启动正常，插件面板仍为 19 个 Agent + 11 个界面插件。
- 版本 0.4.3（versionCode 60）。
- 还剩：Agent/UI 域的“域+名称”注册表最终要变成插件接口/插件 ID 绑定；动态插件签名接到新注册入口；删除 `kernel_legacy.c` 和旧文档/头文件。

## 删除旧插件加载兼容层（0.4.2）

- 删除 `kernel_compat.c` 的 `注册插件模块`、`加载插件条目`、`插件已加载` 以及全部 `宿主插件*` 内省包装。
- 测试全部迁移：直接 `注册插件`、`启用插件`、`插件已启用`、`内核插件*`；不再依赖旧模块表/加载入口。
- `kernel_compat.c` 现在只保留 Agent/UI 域的旧能力注册/查找 API（`添加上下文能力/服务`、`取内核服务`、`宿主能力*`），等待下一阶段迁移到插件接口。
- 完整 `ctest` 26/26 通过；Android debug/release 构建通过。
- 版本 0.4.2（versionCode 59）。
- 迁移剩余：Agent 域与 UI host 的能力注册表、动态插件签名接入、删除 `kernel_compat.c` / `kernel_legacy.c`。

## 内置插件特殊路径移除（0.4.1）

- `catalog.c` 不再通过旧 `注册插件模块/加载插件条目` 加载内置插件：启动时用 `注册插件` 登记全部描述符，按 `启用插件` 启用；禁用的内置插件会从内核注册表移除，依赖不能再自动绕过配置。
- 删除 `内置插件必须启用` / `清除关键插件禁用` 以及 Android JNI 的启动自动修复。`workspace`、`session.runtime` 不再有硬编码保护；禁用后如果依赖无法满足，按普通插件依赖错误处理。
- `loader.c` 清单条目直接调用 `启用插件`；`nativePlugins`、动态插件计数/卸载、工作区插件重载改用新内核 `内核插件*` / `插件已启用` 接口。
- 插件面板不再显示“必需插件，不能禁用”；所有插件开关统一可操作。
- `agent_test_plugin_disable` 改为验证禁用 workspace 后依赖加载失败；完整 `ctest` 26/26 通过。
- Android debug/release 构建通过，模拟器/真机启动正常。
- 版本 0.4.1（versionCode 58）。
- 迁移剩余：`kernel_compat.c` 仍提供 Agent/UI 域的旧能力注册表；下一步迁移 Agent 工具/Provider/Session/Loop/Command/Prompt 与 UI slot，最终删除兼容层。

## 插件内核迁移（0.4.0）

- 重写 `core/src/kernel.c`：内核只保留插件 ID 注册表、插件实例、依赖/提供/平替、启用/停用/卸载/重载、上下文、钩子、观察器、检查和租约。
- 删除内核里的能力表、模块表、内置插件专用加载路径；“内置”和动态插件都通过 `注册插件` 进入同一张表，来源只是属性。
- 依赖、提供、平替全部改为插件 ID：`依赖` 缺失时递归启用已注册提供者；`提供` 满足依赖；`平替` 冲突返回 `AG_ERR_CONFLICT`，并可通过 `内核插件冲突数量` / `取内核插件冲突` 枚举。
- 插件内部接口改为 opaque bundle：插件在应用回调中调用 `设置上下文插件接口`，内核只保存一个指针；不再登记域+能力名。
- 内置插件依赖切换为 `workspace`；`agent.react` / `checkpoints` 只保留必要的工作区依赖。
- 新增 `core/src/kernel_compat.c` 过渡层：旧插件的 `添加上下文能力/服务`、`取内核服务`、`宿主查找能力`、`宿主插件...`、`注册插件模块/加载插件条目` 暂时由内核外的兼容注册表实现，保证现有 Agent/UI 域和插件先正常运行；后续再迁移到插件 ID + 接口。
- 旧 `kernel.c` 保留为 `core/src/kernel_legacy.c`，不参与编译。
- 新增 `agent_test_kernel_manager` 覆盖注册、递归依赖、提供者、平替冲突、停用依赖保护和配置传递；完整 `ctest` 26/26 通过。
- Android debug/release 构建通过，模拟器与真机均可启动；插件管理面板恢复 19 个 Agent + 11 个界面插件。
- 版本 0.4.0（versionCode 57）。
- 迁移剩余：Agent/UI 域仍通过 `kernel_compat.c` 使用能力键；插件面板的“必需插件”保护和内置插件特殊标记还没删除；动态插件签名路径需要在新动态注册入口重新接上。

## 关键插件保护与启动自修复（0.3.49）

- 修复插件管理面板允许禁用 `workspace` / `session.runtime` 导致下次启动“初始化失败”的问题。这两个插件是组合根和并发运行时的引导能力，依赖它们的 fs/session/checkpoint 等插件会在缺失时整体加载失败。
- 新增 `内置插件必须启用` / `清除关键插件禁用`：启动加载配置时自动从 `disabled_plugins` 移除关键插件并原子写回；旧配置即使已经损坏也能自动恢复。
- 插件加载器对关键插件忽略禁用配置，作为第二层保护；`nativeSetPluginEnabled` 拒绝禁用关键插件，管理面板显示“必需插件，不能禁用”并锁住开关。
- `agent_test_plugin_disable` 改为验证关键插件保护：禁用 workspace 后清理能恢复，加载内置插件成功且 `fs_read` 可用。
- 版本 0.3.49（versionCode 56）。

## 全部插件管理（0.3.48）

- 插件管理面板现在同时列出 **19 个内置 Agent 插件 + 11 个内置 UI 插件**（10 个 UI slot 插件 + FreeType 字体后端），共 30 个；已加载动态 Agent 插件继续追加显示。
- 新增 `plugins/ui/plugin_catalog.c` 只读元数据表，提供 UI 插件的标识、名称、版本和描述；Android JNI 不加载 FreeType/SDL，只读取元数据，因此管理面板能枚举 UI 插件而不引入 UI 运行时依赖。
- UI 插件的开关写入 `disabled_ui_plugins`，状态显示“桌面/回退可用（重启生效）”或“已禁用（桌面/回退）”；它们只影响 SDL 桌面/回退 UI，Android 原生 UI 不受影响。未识别的 UI 禁用标识也会列为可管理的未知项。
- 面板统计数据实时显示“Agent 19 个（内置 19 · 动态 0） · 界面 11 个”；搜索同时覆盖 Agent 和 UI 插件。
- `ui.freetype_font` 描述符改为可外部引用；`agent_test_ui_plugin` 校验 UI 元数据表与 10 个 slot 描述符完全一致，并检查字体后端元数据；`ctest` 25/25 通过。
- 模拟器验证：面板显示 30 个插件；关闭 `ui.freetype_font` 后配置写入 `disabled_ui_plugins`，状态变为“已禁用（桌面/回退）”；重新打开后数组恢复为空。
- 版本 0.3.48（versionCode 55）。

## 插件管理界面（0.3.47）

- 设置页“插件”分组不再用逗号分隔的文本框，改为“管理插件”面板：列出全部内置 Agent 插件和已加载的动态插件，显示名称、标识、版本、描述、内置/动态分类、加载状态与启用状态；支持按名称、标识或描述搜索。
- 每个插件一个开关：切换调用 JNI `nativeSetPluginEnabled`，立即更新 `disabled_plugins` 并原子写回 `config.json`；已加载的插件不会在运行中强制卸载，面板明确显示“重启后卸载/加载”。设置页摘要同步已禁用数量。
- 新增 JNI `nativePlugins`：合并内置模块目录、宿主已加载插件和配置里未知的禁用标识；`nativeSetPluginEnabled` 更新内核配置并持久化。未知禁用标识可重新启用后清理。
- 内核新增宿主插件名称/版本/描述/直接加载访问器；`catalog.c` 暴露内置模块数量、名称和描述符，供管理界面枚举已禁用而未加载的内置插件。
- 当时只修改 Agent 插件；0.3.48 起界面插件也纳入管理面板。
- `agent_test_kernel` 增加宿主插件元信息断言，`agent_test_config` 增加内置模块目录断言；`ctest` 25/25 通过。
- 模拟器验证：插件面板显示 19 个内置插件及版本/描述；搜索 `time` 后关闭 `tools.time`，配置写入 `disabled_plugins: ["tools.time"]`，状态变为“已禁用，重启后卸载”；再次打开后恢复为空。
- 版本 0.3.47（versionCode 54）。

## 会话级模型配置（0.3.46）

- 模型配置改为每个会话独立：会话目录新增 `<session>.model.json`，保存该会话选择的模型档案和可选思考强度覆盖。`profiles` 仍是全局档案定义，`current_profile` 只作为新会话的默认值。
- `session.runtime` 为每个槽构建独立的 `ag_config` 副本：从当前全局配置复制工作模式/工具设置，再应用该会话的模型档案和思考覆盖；每个槽的 Provider、Agent、Session 都持有自己的配置，不同会话可以并发使用不同模型、Key、上下文窗口和最大输出。
- 新增核心 API `创建代理带配置` / `创建提供者带配置` / `创建会话带配置`，把配置从内核全局下沉到 Agent 实例；`agent.react` 不再在回合中读 `取内核配置`，`session_file.c` 的自动压缩读取所属会话的配置窗口。
- `session-runtime` 新增 `读取模型配置` / `设置模型配置` / `删除模型配置`：切换模型或思考强度只改当前会话 sidecar，并在空闲时销毁该槽 Agent，下一回合用新配置重建；删除会话时清理 sidecar。新会话继承当前会话的模型，草稿会话先记住选择，首次发送创建会话后写入。
- Android 模型按钮和思考强度按钮改为会话级操作；模型标签、上下文用量环和缓存面板显示当前会话的档案窗口，不再被全局默认档案覆盖。设置页仍编辑全局档案模板。
- `agent_test_session_runtime` 增加两个模型档案、sidecar 持久化、读取/设置和敏感字段不落盘断言；`ctest` 25/25 通过。
- 模拟器验证：同一会话从“默认”（窗口 0）切到“B”（窗口 1000）后，用量面板显示 `1444 / 1000 tokens`；sidecar 写入 `profile=B` 和 `reasoning_effort=low`，不含 API Key。真机会话仍显示档案配置的 `1000000` 窗口。
- 版本 0.3.46（versionCode 53）。

## 模型档案与上下文窗口同步（0.3.45）

- 撤回 0.3.44 按模型名推断上下文窗口的错误做法。`context_window` 只来自用户配置：缓存命中面板的上限和自动压缩必须使用当前模型档案的同一个值，不再根据模型名猜 128K/200K/1M。
- 修复模型档案切换时只改 `current_profile`、没有同步顶层 `provider/base_url/model/api_key/context_window/max_tokens/reasoning_effort` 的问题。此前面板可能继续显示上一个档案的窗口，而内核已按新档案的 `0` 认为未配置，导致“面板有上限但不压缩”。
- 主界面不再从 `config.json` 文件快照取窗口：新增 `序列化配置`，`nativeConfig` 直接返回内核当前有效配置，也就是 `取内核配置` 的同一份对象；缓存面板、模型标签和 `session_file.c` 的自动压缩读取同一个 `context_window`。切换档案时同时同步顶层字段，设置页保存仍同时写当前档案和顶层字段。
- 窗口为 `0` 时明确表示用户未设置，不做自动压缩；不再填充任何推断值。
- `agent_test_config` 恢复为验证用户配置往返；`ctest` 25/25 通过。
- 版本 0.3.45（versionCode 52）。

## 上下文压缩与模型回忆（0.3.43）

- 上下文压缩改为纯 token 预算：配置了 `context_window` 时，使用最后一次 Provider 输入 token（缺失时估算消息 token），超过窗口 97% 触发压缩，保留约 5% 预算。窗口为 `0` 时不做自动压缩，彻底移除了按消息条数自动删除的逻辑；手动 `/compact` 在窗口为 `0` 时按当前估算 token 的 5% 压缩。
- 被压缩的消息不再直接丢弃，而是追加到 `<session>.archive.jsonl`；活动会话插入一条 `[Context archive]` 系统提示说明归档数量。分叉会复制归档，会话重置会清理归档。
- 新增 `context.recall` 插件：注册模型可主动调用的 `memory_recall` 工具。模型在需要早前细节时自己决定调用，不依赖用户说“之前/上次”，也不依赖自动注入；工具结果把归档原文带回当前上下文。
- `memory_recall` 使用当前会话归档检索，支持 ASCII 词和中文二元组评分，返回命中的归档消息及工具调用记录；没有命中时返回明确的空结果。
- 默认 Prompt 和归档系统提示说明：需要早前细节时由模型主动调用 `memory_recall`。
- 新增 `agent_test_context_archive`，覆盖归档写入、归档服务检索和 `memory_recall` 工具返回；`ctest` 25/25 通过。
- 版本 0.3.43（versionCode 50）。

## 受管后台 Shell 任务（0.3.42）

- 新增 `jobs` 插件：注册通用 `jobs` 服务和 `job_status` / `job_output` / `job_kill` 工具，任务文件放在 `<workspace>/.agent/jobs/`，不把任务状态塞进内核。
- `shell_run` 新增 `background` 参数：`background=true` 时通过 `jobs` 服务启动任务并立即返回 `job_id`、日志路径；命令在 workspace 下由 `/bin/sh` 执行，双 fork + `setsid` 脱离 Agent 进程，脚本结束后写入 `exit` 文件。
- `job_status` 返回 running/completed/cancelled、退出码、PID/PGID、开始/结束时间和日志路径；`job_output` 按 offset 增量读取日志；`job_kill` 终止整个进程组。
- 工作模式边界与现有终端工具一致：`workspace` / `plan` 模式下 `shell_run` 和 `job_*` 都不暴露；`job_kill` 在自主模式需要确认。
- Android 新增“后台任务”面板（工具栏菜单）：显示任务命令、运行/完成/失败/取消、耗时、退出码、job id；可展开查看增量日志并终止运行中的任务，面板打开期间每 2 秒刷新。JNI 新增 `nativeJobs` / `nativeJobOutput` / `nativeJobKill`。
- 新增 `agent_test_jobs` 覆盖任务启动、状态轮询、日志读取、终止、`shell_run background` 集成和工作模式隐藏；`ctest` 24/24 通过。
- 验证：Android debug/release 构建通过。
- 版本 0.3.42（versionCode 49）。

## 模型提问与授权反馈（0.3.41）

- 新增 `tools.ask_user` 工具：模型在缺少信息或需要用户决策时可以主动提问；工具描述和默认 Prompt 都明确要求不确定时优先 `ask_user`。
- 新增通用 `user-input` 服务接口（`ag_user_input_ops`）：工具通过内核服务请求前端显示问题并阻塞等待回答。Android JNI 注册服务并调用 `onAskUser(session, question, placeholder, options, multiple)`。
- `ask_user` 支持 `options` 和 `multiple`：单选渲染为 RadioButton，多选渲染为 CheckBox；无论有没有选项，下面始终保留一个自由输入框，用于自定义答案或补充说明。回答会合并成文本（多选用 `、` 连接，补充说明另起一行）作为工具结果返回给模型。支持取消、占位提示和空输入校验。
- 工具授权对话框新增输入框和“发送给模型”按钮：用户可以拒绝本次工具并把说明/问题交给模型；模型收到的工具结果会包含 `Permission denied by the user.` 和 `User message: ...`，从而继续对话或调整方案。
- `ag_permission_cb` 增加用户消息输出参数；`confirm` 模式尊重工具规格的 `需要授权`，`ask_user` 这类只读工具不会再被二次授权拦截。`AG_PLUGIN_ABI_VERSION` 递增到 14，动态插件需要重新编译。
- 验证：模拟器确认 `ask_user` 弹窗回答 `src/main.c` 后，mock Provider 第二轮请求收到该回答；`shell_run` 授权框输入 `Use find -delete instead` 并点“发送给模型”后，第二轮请求收到 `Permission denied by the user.\n\nUser message: Use find -delete instead`。`ctest` 23/23 通过，Android debug/release 构建通过。
- 版本 0.3.41（versionCode 48）。

## 运行轨迹与首 Token 平均（0.3.40）

- “上下文用量”看板新增“首 Token 平均”：统计当前会话所有已完成的模型响应，显示平均值、样本数和最近一次首 Token 延迟。
- 新增“运行轨迹”面板：入口在工具栏菜单和用量看板。轨迹按回合展示用户消息、模型响应和工具调用；模型卡显示首 Token、总时长、吞吐量、输入/输出 token 和缓存命中，工具卡显示名称、参数、耗时、成功/失败，展开后显示完整结果。
- 实时事件补齐 `step`、`call_id`、`duration_ms`、`first_token_ms`；`ag_event` 增加工具调用标识和工具耗时，`agent.react` 记录每次工具执行耗时和错误状态。
- `ag_message` 增加 `工具耗时毫秒` / `工具错误`，`session.jsonl` 持久化 `tool_ms` / `tool_error`，JNI 历史接口带回 `tool_call_id`、`tool_ms`、`tool_error` 和工具调用 `id`；`AG_PLUGIN_ABI_VERSION` 递增到 13，动态插件需要重新编译。
- 历史轨迹从会话 JSONL 重建；旧会话没有计时字段时显示“未知”。重新生成会截断对应回合的轨迹，运行中的会话轨迹随事件刷新。
- 轨迹卡片移除描边并收紧圆角/间距，关闭 MaterialCardView 的兼容阴影内边距和内容 padding，卡片间距压到 3dp；工具输出中的 `status`、`exit_code`、`stdout`、`stderr` 元信息着色加粗，stderr 内容与真正输出区分显示；聊天里的工具输出卡片复用同一套高亮。
- 聊天“工作过程”改为 ZCode 风格的单分组时间线：思考、工具调用、中间回复各占一行，工具参数和结果折叠在同一行内展开；过程子消息不再各自渲染成卡片，只保留一个“工作过程 · N 步”摘要卡，避免多卡片堆叠和空白。
- 每条模型响应和工具轨迹增加“原始 / 预览”切换；原始模式显示该条轨迹的完整原始数据 JSON：模型含正文、推理、`tool_calls`（`id`/`name`/`arguments`）和完整 `usage`（含分类 token、精确/估算标记），工具含名称、调用 ID、耗时、错误状态、解析后的参数和未格式化结果。没有文本、只有工具调用的模型响应会在预览里显示“工具调用：xxx”，原始 JSON 里通过 `tool_calls` 字段判断。
- 轨迹面板禁用下拉关闭手势并设置不可隐藏，列表上下滑动都只滚动内容；关闭改用右上角“关闭”按钮或系统返回键。
- 文件工具（`fs_write` / `fs_edit` / `fs_multi_edit`）结果里附带的 unified diff 现在和“本轮修改”使用同一套解析：显示行号、整行红绿背景和行内变化高亮，不再直接显示原始 `---/+++/@@` 文本；聊天工具输出和轨迹工具卡都生效。非 diff 工具输出继续走 `status/stdout/stderr` 元信息高亮。
- 工作过程折叠覆盖到历史加载：实时回合结束后折叠，重启应用或切换会话从 JSONL 恢复历史时也会把思考、工具调用、工具输出和文件差异折进“工作过程 · N 步”，点击可展开。
- 上下文用量面板改为实时刷新：打开期间收到 `usage` 事件会立即更新输入/输出 token、首 Token 平均、生成速度、缓存命中率和七类 token 图表，不再是一次性快照。
- 修复附件没有真正发给模型的问题：Android 附件改用绝对路径，切换或使用外部项目时 Provider 不再因为按当前工作区解析相对路径而读不到文件。文本/代码/JSON 附件作为文本块发送（带文件名和 MIME，超过 64 KiB 截断），图片继续走 OpenAI `image_url` / Anthropic image block。新增 `agent_test_attachment` 覆盖相对/绝对路径、文本读取、Base64 和二进制拒绝。
- 运行轨迹的用户回合现在显示附件名称；实时发送和从 JSONL 恢复历史都会带上附件列表。用户回合的“原始”数据包含 `attachments` 数组（path/mime/name）。
- 聊天用户消息和轨迹用户回合的附件改为可点击预览行：图片显示缩略图，文本/代码/JSON 显示文件图标、MIME 和大小；点击图片打开图片预览，点击文本附件打开等宽文本预览（复用 shell/diff 渲染），不再只能看到文件名。
- 验证：模拟器在外部项目工作区选择文本附件后，mock Provider 请求体确认包含 `[Attachment: ...]` 和完整文件内容；图片附件请求包含 `data:image/png;base64...`。`ctest` 23/23 通过。
- 验证：`ctest` 22/22 通过；模拟器通过本地 SSE mock 验证实时模型/工具轨迹，并在重启后确认 `usage` 与 `tool_ms` 持久化；模拟器验证单条原始内容切换、工具输出高亮、文件工具 diff 渲染和列表双向滚动；Android debug/release 构建通过。
- 版本 0.3.40（versionCode 47）。

## 仅修改工作区模式与设置整理（0.3.39）

- 研究 DSH 0.2.0-rc.2 的 workspace-write：DSH 将 sandbox mode（`read-only` / `workspace-write` / `danger-full-access`）与 approval policy 组合成 permission preset。文件工具由 `dsh-fs-sandbox` 在目标路径规范化后检查是否位于工作区/临时根；Shell 由 `dsh-bash-sandbox` 通过 bubblewrap、Landlock、Seatbelt 或 Windows ACL 约束子进程；没有可用 runner 时 fail-closed，绝不无隔离运行。
- 新增工作模式 `workspace`（“仅修改工作区”）：允许只读工具和 `fs_*` 工作区文件工具，隐藏/拒绝 `shell_run` 与 MCP 等可能写入工作区外的工具。Android 没有可用的 OS 沙箱，因此这里采用工具可见性层面的 fail-closed，而不是无隔离放行 Shell。
- 移除独立的 `allow_shell` 配置字段、设置页 Shell 开关、C UI `shell_settings` 插件和 CLI `--no-shell`；终端可用性现在由工作模式决定，CLI 改为 `--workspace-only`。配置结构体变化，`AG_PLUGIN_ABI_VERSION` 递增到 12，动态插件需要重新编译。
- 按 DSH 的“推理强度是模型能力、不是 Provider 设置”原则，移除设置页的“思考强度（当前模型档案）”控件；思考强度继续在输入栏的模型/思考控制中选择，并按模型档案保存。
- 修复 Anthropic Messages Provider 的 DeepSeek 请求编码：不再把 `reasoning_effort` 当 Anthropic 字段发送；改为 `thinking:{type:"disabled"}` 表示 off，`thinking:{type:"enabled"}` + `output_config:{effort}` 表示 low/high/max。服务器如果仍然返回 thinking，UI 照常显示，因为那是服务器的真实响应；设置关闭时应在请求侧真正关闭，而不是隐藏响应。
- 更新 Java/C 工作模式列表、系统提示和工具过滤；`agent_test_agent` 覆盖 workspace 模式隐藏 Shell，`agent_test_mcp_isolation` 覆盖 workspace 模式隐藏 MCP。
- 修复 SSE 分块误判：OpenAI/Anthropic Provider 只对第一块响应体判断是否是非 SSE JSON；后续网络块从 `data: ` 后面的 `{` 开始时不再报 `non-SSE response`。`agent_test_anthropic_mock` 故意在 `data: ` 后切块覆盖该场景。
- `ctest` 22/22 通过；Android debug 构建和真机设置页/工作模式入口验证通过。
- 版本 0.3.39（versionCode 46）。

## 文件系统与 MCP 会话隔离（0.3.38）

- `observe` 从单实例改为按工作区维护观察状态和 watcher；`.agent/observability` 日志、文件缓存、inotify/fanotify 描述符互不共享。
- Linux 首选 fanotify：`fanotify_init/fanotify_mark` 通过 syscall 调用，事件带 PID；新增进程归属服务和 `getpgid` 快速匹配，Shell 与 MCP stdio 子进程登记根 PID 后，普通 make/cc 子进程直接按进程组归到具体工作区+会话；只有跨进程组时才读 `/proc` 父进程链兜底。
- `tools.shell` 在 fork 后登记子进程、退出后注销；`mcp` 启动 stdio 服务器后登记服务器进程。
- fs 工具的 `AG_TRACE_FILE_READ/WRITE` 日志带 `workspace/session`；fs 写操作直接通过 trace 回调生成带会话的 `filesystem/changed`，避免依赖监听器猜归属。
- Android 明确禁用 fanotify：真机内核 `CONFIG_FANOTIFY is not set`（syscall 返回 ENOSYS），应用进程的 seccomp 还会用 `SIGSYS` 杀死 `fanotify_init`，不能安全探测；Android 自动回退 inotify，事件带 workspace、session 为空，由 UI 按工作区展示。
- `filesystem/changed` 唯一事件携带 `workspace/session/source`；JNI 和 SDL 都消费新的 `ag_fs_change_event`，Java 按当前工作区和会话过滤 `file_diff`；不再保留无归属的旧载荷/旧事件分支。
- `mcp` 改为按“工作区+会话”懒加载：每个会话独立读取 `<workspace>/.agent/mcp.json`、启动自己的服务器进程和工具表。新增可选的 `runtime-tools` 服务，Agent 循环在刷新工具列表时合并当前运行时的工具，执行时优先询问服务；不再把 MCP 工具注册进全局能力表，也不再跨会话暴露。
- MCP 工具执行前校验当前 `运行时工作区/会话` 与登记键一致；工具同名可以出现在不同会话，因为工具表按会话选择。
- 新增 `agent_test_mcp_isolation`（两个会话拿到不同 MCP server PID）和 `agent_test_runtime_tools_agent`（Agent 只看到当前会话的运行时工具并成功调用）；`agent_test_session_runtime` 增加父/孙进程归属测试。
- Android 会话面板改为“工作区 → 会话/分支”两级结构：工作区标题、分组标题和缩进的会话行；当前会话只加圆点标记，不再移动到列表顶部，打开其他会话后列表顺序保持稳定。
- `ctest` 22/22 通过；Android debug 构建和真机启动验证通过。
- 版本 0.3.38（versionCode 45）。

## 多实例会话并行（0.3.37）

- 新增 `session.runtime` 插件和 `session-runtime` 服务：每会话槽持有独立 Agent、Provider、Session 和 Worker，按“工作区 + 会话标识”隔离；同一会话同时只允许一轮，不同会话（同工作区或不同工作区）可以并行运行。
- 新增插件层线程运行时上下文 `ag_runtime_context`（会话标识、工作区、会话路径，`_Thread_local`）；fs/shell/skills/agent/provider/session/command/checkpoint 从上下文取路径，无上下文时回退内核 workspace。
- `session.jsonl` 的会话工厂按运行时路径直接写 `<workspace>/.agent/sessions/<id>`；管理器目录跟随内核工作区动态解析，`当前会话路径` 优先使用运行时路径；活动文件与目标文件按修改时间同步，避免旧活动文件覆盖后台会话。
- 运行时插件提供 `设置回调/确保会话/启动回合/取消/运行中/代理/丢弃会话/重建空闲`；事件、授权请求和完成通知都带会话标识。`重建空闲` 在有任务运行时返回 `AG_ERR_BUSY`，不打断后台会话。
- Android JNI 改为按会话启动/取消/查询运行状态；新增 `nativeSessionRunning`。JNI/UI 事件带 `session` 字段，前台按当前会话过滤，后台 `done` 不切换前台状态；打开运行中的会话时先显示运行状态，完成后自动刷新历史。
- 新建会话/打开会话/切换项目不再强制停止当前回合：旧会话转入后台继续运行，前台可查看或新建另一个会话。
- 工作区切换存在后台任务时只更新 workspace 服务，不卸载仍持有租约的 Agent/插件；等空闲后再执行 observe/mcp 等缓存工作区插件的重载。
- 新增 `agent_test_runtime`（并发 fs/session 隔离）和 `agent_test_session_runtime`（同/不同工作区三个会话并发、同一会话拒绝重入、会话文件隔离、空闲重建/丢弃）。
- `ctest` 20/20 通过；Android debug 构建和真机启动验证通过。
- 版本 0.3.37（versionCode 44）。

## 工作区热切换、字体刷新与动态插件签名（0.3.36）

- `workspace` 服务新增 `设置路径`；`更新工作区(内核, 路径, 错误)` 可在运行期切换项目。Android JNI 切换工作区时只销毁/重建 Agent，并重载缓存工作区的 session.jsonl/fs/shell/mcp/observe/checkpoints，同时卸载旧工作区的 `.verified` 动态插件、加载新工作区 `.agent/plugins`，不再销毁内核。
- `ui_plugin_host` 新增字体刷新回调；字体提供者卸载/重载/替换时检测 provider/state 变化，SDL 后端销毁旧字体并重新初始化字体。
- 插件目录扫描在校验 SHA-256 后把已校验字节写入 `<插件目录>/.verified/` 私有副本，实际 `dlopen` 副本，关闭校验与加载之间的 TOCTOU 窗口。
- Android 动态插件要求 `<plugin>.so.sig`，用 APK 签名证书校验；未配置验证器时拒绝动态插件。真机验证：无 `.sig` 时 `.verified` 为空，有效 `.sig` 时生成已验证副本。Android 10+ linker namespace 仍可能阻止从 app 私有目录 `dlopen`，实际动态安装需要平台允许的 native library 路径或安装流程。
- 新增 `agent_test_plugin_store`：覆盖已验证副本、原始文件替换后副本不变、校验和拒绝和签名回调。
- `ctest` 18/18 通过；Android debug/release 构建通过，Android 0.3.36 debug 真机启动验证通过（通用宿主、字体/UI 初始化和签名验证器注册正常）。
- 版本 0.3.36（versionCode 43）。

## 通用插件宿主与 Agent/UI 域（0.3.35）

- `core/src/kernel.c` 改为通用插件宿主：只保存 `{域, 名称, 接口, 状态, 销毁, 所有者}`、租约、检查、钩子和插件生命周期；不 include 工具/Provider/Session/UI 类型。
- 新增 `core/include/agent/host.h`：`添加上下文能力`、`宿主查找能力/取能力/能力数量`、租约、卸载/配置检查；`ag_plugin_v2` 增加 `用户` 字段供 domain 适配器使用。
- 新增 `core/src/agent_domain.c`：工具、Provider、Session、会话管理器、提示段、Agent 循环、命令以及 `调用工具`/`设置工具输出` 等 typed API 从宿主编译单元移出。
- UI slot 插件通过适配器转换成 `ag_plugin_v2`，由同一个通用宿主加载；`ui_plugin_host` 只保留 UI 域 facade 和 slot 缓存，新增 `卸载界面插件` / `重载界面插件`。
- Android JNI 的配置应用、新建/打开/删除会话、回滚/切换分支改为只销毁/重建 Agent，不再销毁内核；工作区切换仍重建运行时（workspace 服务在插件应用期绑定）。
- 插件依赖改为 `域` 或 `域:名称`：`agent.tool`、`agent.provider`、`agent.prompt`、`agent.session`、`agent.session-manager`、`agent.loop`、`agent.command`、`service:workspace`。
- `AG_PLUGIN_ABI_VERSION` 递增到 11；动态插件需要重新编译。`agent_test_ui_plugin` 增加 UI 插件卸载/重载覆盖。
- 版本 0.3.35（versionCode 42）。

## 内核热插拔与更严格的插件边界（0.3.34）

- 内核新增 `卸载插件` / `重载插件` / `插件已加载`；插件实例记录加载名与配置 JSON。卸载/重载会检查活动 Agent、当前配置引用和剩余插件依赖；重载失败自动恢复旧实例。
- 活动 Agent 由 `创建代理`/`销毁代理` 计数保护；有 Agent 存活时拒绝卸载/重载，调用方需先销毁 Agent，替换后重建。
- `更新内核配置` 在活动 Agent 存在时拒绝修改 `提供者名称` / `会话名称` / `代理循环名称`；SDL UI 会先销毁旧 Agent 再更新和重建，Key/模型/工作模式等普通字段仍可原地热更新。
- `tools/post-execute` 改写输出新增 `设置工具输出`；helper 负责释放旧文本并复制新文本，解决输出所有权未定义的问题。
- 插件标识全局唯一：重复加载返回 `AG_ERR_INVALID`。
- 依赖声明支持 `service:<名称>`；fs/shell/skills/mcp/session.jsonl/provider/observe/checkpoints/react 声明 `service:workspace`，workspace 缺失时拒绝加载。
- `core/` 的 `配置默认值` 不再写死 `openai` / `deepseek-chat` / `api.deepseek.com` / `react` / `jsonl`；产品默认值移到 `builtin/catalog.c` 的 `内置默认配置`，组合根加载配置后调用。
- `创建提供者` / `创建会话` / `创建代理` 在名称缺失时返回 `AG_ERR_INVALID`，不再隐式选择具体插件。
- `AG_PLUGIN_ABI_VERSION` 递增到 10；`ag_agent` 增加内核登记字段；`ag_status` 增加 `AG_ERR_BUSY`。
- 新增 `agent_test_plugin_hotplug`，覆盖标识唯一性、运行期卸载/重载回滚、活动 Agent 保护、配置引用、依赖拒绝、`service:workspace` 和热更新字段保护；`agent_test_kernel` 增加 `设置工具输出` 的 post-execute 改写测试。
- 版本 0.3.34（versionCode 41）。

## 工作区成为普通插件服务（0.3.33）

- `ag_config` 和 `ag_kernel` 都不再包含工作区字段；内核不提供 `取工作区` 之类的业务函数，只提供通用服务注册表：`添加上下文服务` / `取内核服务`。
- 新插件 `workspace` 读取启动配置里的 `path`，注册名为 `workspace` 的服务；它是第一个加载的内置插件，没有工作区时回退为 `.`。
- `ag_session_factory_fn` 和 `ag_provider_factory_fn` 改为接收 `ag_kernel *`，插件自己通过 `内置工作区(内核)` 查找服务；`ag_tool_exec` 不再携带工作区。
- Session、Provider 附件、fs/shell/skills、Agent Prompt、MCP、Checkpoint、Observe 全部改为从 `workspace` 服务取路径，不再读配置或内核字段。
- 路径包含检查移到基础库 `support/include/agent/path_safety.h`；内核不提供任何工作区/路径沙箱函数，插件和测试共用该基础库。
- 通用错误/缓冲/文件/路径/时间/trace/HTTP/SSE 从 `core/` 拆到独立 `support/` 静态库 `agent_support`，core 与插件都链接它，不再把插件基础工具算进微内核。
- `加载内置默认插件(内核, 配置, 工作区, 错误)` 只负责把工作区序列化给 `workspace`；其他插件不接收工作区参数。
- UI 宿主增加 `取工作区` 回调，环境设置显示运行时工作区。
- `AG_PLUGIN_ABI_VERSION` 递增到 9，`AG_PROVIDER_ABI_VERSION` 递增到 4；配置 JSON 里的旧 `workspace` 字段被忽略。
- `ctest` 16/16 通过；desktop 和 Android debug/release 构建通过，模拟器验证两个工作目录的会话恢复与分组。
- 版本 0.3.33（versionCode 40）。

## 会话按工作目录分组（0.3.31）

- `ag_session_manager_ops` 新增 `列出目录`：只读列出指定目录的会话，不创建目录、不切换当前会话；`AG_PLUGIN_ABI_VERSION` 递增到 7。
- `session.jsonl` 用临时只读视图复用同一套标题、指纹和当前会话解析，文件布局仍然只存在于插件内。
- Android 会话列表按项目分组：当前项目排在最前，其余项目用项目名和路径作标题；跨项目打开会先切换工作区并重建运行时，再打开目标会话。
- JNI 新增只读 `nativeWorkspaceSessions(path)`，Java 只解析会话摘要，不接触 `.agent/sessions` 文件。
- 工作区切换或 `打开` 当前会话时，如果活动 `session.jsonl` 缺失但归档文件存在，管理器会先恢复活动文件，避免显示空会话。
- `agent_test_session_manager` 增加跨工作区列目录断言。
- 版本 0.3.31（versionCode 38）。

## 插件化多会话（0.3.30）

- 内核新增 `ag_session_manager_ops` / `添加上下文会话管理器` / `查找会话管理器` 版本化能力，`AG_PLUGIN_ABI_VERSION` 递增到 6；内核不包含任何会话文件格式或业务分支。
- `session.jsonl` 同时注册会话工厂和 `jsonl` 会话管理器，实现列出、新建、打开、删除、重命名、当前会话、当前会话路径和截断最后一轮；会话文件、`.current`、标题元数据和旧文件迁移全部留在插件内。
- Android JNI 只调用管理器能力，不再读写 `.agent/sessions/`、`.current` 或 `*.meta.json`；Java UI 继续通过 `AgentBridge` 调用同一套 JSON 协议。
- 检查点插件通过管理器的 `当前会话路径` 获取活动会话文件，不再跨插件硬编码 `.agent/session.jsonl`。
- 工作区在创建内核时绑定：`更新内核配置` 拒绝修改工作区，会话管理器也缓存创建时的工作区；切换项目必须销毁并重建内核/运行时，不能热改工作目录。
- 新建/打开/删除/截断后由调用方重建 Agent；管理器不持有 Agent 或内核指针以外的运行时状态。
- 新增 `agent_test_session_manager`，覆盖列表、新建、打开、重命名、截断和删除。
- UI 去重：删除顶部会话条；会话列表、新建会话和设置只保留工具栏一套入口，不再重复。项目名称不再把路径写进工具栏副标题。
- 聊天滚动改为按最后一条消息的 `decorated bottom` 对齐视口底部；输入法/系统栏或列表高度变化后重新对齐，并在结束流式后延迟再对齐一次。消息正文保留 8dp 下部绘制空间，列表底部保留 32dp，最后一行的字形和文本选择雨滴手柄都不会被裁掉。
- 修复应用切到后台再回来后长按无法重新选择文本：`onResume` 清理残留的选择焦点并重建 TextView 的可选择状态；会话文件和运行时数据不受影响。
- 版本 0.3.30（versionCode 37）。

## 新任务草稿与停止继续（0.3.28）

- 新建任务进入独立草稿态：清空聊天、保留项目选择，不调用 `nativeNewChat`，因此不会产生空会话文件。发送第一条消息时才创建正式 Session；发送前可以切换项目或打开文件夹。
- 新建任务默认使用当前项目，输入栏“项目”芯片用于切换最近项目/打开文件夹；不再每次新建都弹目录。
- 手动停止后显示“继续生成”；C 的回合状态把主动取消也标记为可继续。
- DeepSeek/Claude/GPT 已知模型去掉“自动”档，默认值显式化（DeepSeek high、Claude off、GPT medium）；仅未知通用模型保留“自动（不发送）”。
- 设置可在生成中打开，配置写入后延迟到下一回合前重载。
- 仍然保持单运行时：真正多会话并发尚未实现，生成中新建/切项目仍会受 native 忙限制。
- 版本 0.3.28（versionCode 35）。

## 思考默认值、手动停止与项目入口（0.3.27）

- DeepSeek、Claude、GPT 推理模型不再显示“自动”档：已知模型的默认值显式化为 DeepSeek `high`、Claude `off`、GPT `medium`；只有无法判断能力的通用 OpenAI 兼容模型保留“自动（不发送参数）”。
- 旧值 `auto` 会按模型规范化为默认值；DeepSeek 的 `medium` 仍规范化为 `high`。
- 手动停止后也显示“继续生成”，C 侧中断状态标记为可继续；主动停止不再隐藏继续入口。
- 新建会话不再每次弹项目目录：直接在当前项目创建。项目切换改成输入栏“项目”芯片/最近项目菜单；打开文件夹是项目级操作，切换项目加载该项目自己的会话。
- 仍然保持单运行时限制：生成中切换项目/新建会话不会并发执行，当前实现会在 native 忙时明确提示；真正的多会话并发需要后续 per-session runtime 重构。
- 版本 0.3.27（versionCode 34）。

## 按模型的思考参数（0.3.26）

- 思考强度的选项不再固定为低/中/高。DeepSeek 模型显示 `自动 / 关闭 / 低 / 高 / 最大`，对应 `reasoning_effort` 的 `auto/none/low/high/max`；OpenAI 推理模型显示 `自动 / 最小 / 低 / 中 / 高`；Anthropic Claude 显示 `自动 / 关闭 / 低 / 中 / 高`，映射 thinking budget。
- Anthropic Provider 检测 DeepSeek 模型时发送 `reasoning_effort`，不再错误地套 `thinking.budget_tokens`；旧配置里的 `medium` 在 DeepSeek 档案中规范化为 `high`，`minimal` 规范化为 `low`。
- 设置页和聊天页思考芯片共用同一套按模型生成的档位；切换模型档案会加载各自的选项和值。
- 不保留旧思考枚举兼容：加载时按模型规范化，无法识别的值回退 `auto`。
- 版本 0.3.26（versionCode 33）。

## 停止、项目与会话标题（0.3.25）

- 停止改为立即生效：点击后马上恢复“发送”状态并忽略旧回合的后续事件；后台线程在 native 侧退出后，待执行的设置/新建操作再继续。若用户马上再次发送，会提示后台仍在停止而不是吞掉输入。
- 生成中点设置或新建会话不再“没反应然后突然停止”：先弹出明确确认，确认后才立即停止并继续执行操作。
- 设置页新增“思考强度”分段选项，读写当前模型档案的 `reasoning_effort`；与聊天页芯片使用同一份档案数据。
- 会话列表标题优先显示该会话第一条用户消息，不再只是“对话 · 时间”；顶部工具栏显示当前项目名。
- 新建会话先选择项目目录：支持项目列表和“选择其他目录…”。目录通过 SAF 选择，Android 11+ 需要“所有文件访问权限”；C core 通过 `nativeSetWorkspace` 切换工作区，checkpoint、session、文件监听都随项目隔离。
- 新增 `docs/testing-device.md` 中的真机调试说明保持有效。
- 版本 0.3.25（versionCode 32）。

## 重启恢复中断状态（0.3.24）

- `ag_message` 增加回合状态：是否可继续、最后错误文本。Agent 循环在每次结束（成功、失败、取消）时写到会话最后一条消息，Session JSONL 负责序列化和恢复。
- Android 历史接口把状态带回 UI。重启、打开旧会话、回滚或切分支后，如果最后一轮是异常中断，会重新显示错误卡片和“继续生成”按钮；成功轮次或用户主动停止不会错误显示继续。
- 继续生成仍复用原会话轮次；重新生成截断时旧状态随旧轮次一起删除。
- 插件 ABI 因 `ag_message` 布局变化递增到 5。
- 版本 0.3.24（versionCode 31）。

## 摘要高亮与按模型思考强度（0.3.23）

- “本轮修改”展开后的净 diff 不再直接塞进普通 TextView；现在复用 DIFF 卡片的行级着色和内联高亮，并把嵌套 diff 的高亮区间偏移映射到摘要正文。
- `ag_model_profile` 增加 `思考强度`，每个模型档案独立保存 `reasoning_effort`。切换模型会应用该档案自己的强度，新建档案继承当前值，保存/重载/删除档案都不会串值。
- Provider 的实际映射保持不变：Anthropic 用 thinking budget，OpenAI 用 `reasoning_effort`；`auto` 不发送强度参数。
- `ag_model_profile` 布局变化使插件 ABI 递增到 4。
- 版本 0.3.23（versionCode 30）。

## 上下文用量修正（0.3.22）

- Anthropic 的 `input_tokens` 只包含未命中缓存的部分；Provider 结束时把 `cache_read_input_tokens + cache_creation_input_tokens` 加回 `输入令牌`，上下文圆环和用量面板现在按总提示 token 计算。
- 缓存命中率仍按 `cache_read / 总输入` 计算，所以不会因为这次归一化而改变；OpenAI 的 `prompt_tokens` 本来就包含缓存，不做重复相加。
- 会话 JSONL 和每轮用量恢复沿用归一化后的总输入；新增缓存读写的 Anthropic mock 断言（总输入 6、命中率 50%）防止回归。
- 版本 0.3.22（versionCode 29）。

## 每轮用量随会话保存（0.3.21）

- `ag_message` 增加 `用量/有用量` 字段，Agent 循环把每个 Provider 步骤的输入、输出、缓存读写、缓存命中率、生成耗时和七类 token 写回助手消息；`session.jsonl` 负责序列化和恢复，不把用量逻辑塞进 core。
- 历史接口把同一份用量带回 Android；界面不再依赖易变的 UI 消息指纹和 SharedPreferences。回滚、分支切换、打开旧会话、应用重启后会读取该会话最后一轮的真实用量，重新生成会移除被截断轮次并回退到上一轮用量。
- `token/s` 从保存的 `output / generation_ms` 恢复；重新生成和继续生成开始新请求时先清空瞬时速度与缓存命中，不再把旧轮次的缓存值当作当前值。
- 缓存命中增加有效性判断：Provider 没返回缓存数据时显示“未知”，不再显示误导性的 0.0%；同时展示缓存读取/写入 token。
- 插件 ABI 递增到 3（`ag_message` 布局变化）。
- 新增 [docs/testing-device.md](docs/testing-device.md)：默认使用用户的 `PGZ110` 真机，通过 Tailscale IPv4 `100.88.189.89:5555` 调试；记录 root 开启 adbd、安装、日志、截图、排障和安全边界。
- 版本 0.3.21（versionCode 28）。

## 还原文件与净 diff（0.3.20）

- `file_diff` 不再进入 `待恢复差异` 队列；所有文件差异事件都立即插入聊天。回滚/切换重建会话历史时，只保留已经渲染到屏幕上的 diff 卡片，不再延迟到命令结束后才补显示。
- 回合末“本轮修改”会合并本轮实际触碰过的文件：修改后又还原的文件仍然列出，显示 `+0 -0`，并附带本轮内的修改历史；净修改文件使用 `changes diff` 生成的**相对回合起点**的净 diff，不再只拿最后一次事件增量充当净结果。
- 净行数统计直接比较行首尾，不再“先生成 diff 文本再数行”；这是内部统计优化，聊天里展示的净 diff 仍由 `changes diff` 生成，不受 64 KiB/5 万行统计上限影响。
- 重新生成截断会话时跳过内部“继续生成”提示，避免只截掉继续提示、把上一段旧回答留在 JSONL 里。旧轮次的用户文本、回答、工具过程、差异和文件摘要会从当前会话与 UI 一起移除；工作区文件不会自动回滚。
- 重新生成对话框增加提示：旧回答会删除，工作区不会自动还原；需要撤销文件修改时先恢复回合起点的检查点。
- “继续生成”仍属于原回合：不再清空本轮已累计的文件统计，只取消尚未生成的旧摘要，回合末摘要仍以回合起点检查点为基准。
- 修复归档会话重名时文件名误用 `snprintf` 时间格式的问题。
- 版本 0.3.20（versionCode 27）。

## 折叠留白与摘要内容（0.3.18）

- 工作过程折叠时，子项同时设为 GONE 且高度/上下边距为 0，最终回答会实际向上补位，不再留下大片空白。
- “本轮修改 N 个文件”展开后，每个文件显示净 +N/-N，并附带该轮最新差异内容（含行号和上下文），不再只有一行路径。
- `changes` 输出包含每个文件的净增删统计；解析到 0-0 时用本轮事件统计补齐，避免真实修改显示为 +0 -0。
- checkpoint 回滚/切换产生的 diff 在重新加载会话后重新追加到聊天，不再被 `loadHistory` 清掉；恢复通知和逐文件 diff 都能看到。
- 版本 0.3.18（versionCode 25）。

## 重新生成附件与继续（0.3.17）

- 重新生成对话框会带出上一轮附件，可删除、可重新添加；确认后用编辑后的文本和附件重新发送。
- 用户消息在 UI/会话中保留附件 path/mime，历史恢复后仍可再次重新生成。
- 异常中断（非用户主动停止）时，在输入栏上方显示“继续生成”；点击后不新增用户气泡，用内部继续提示续在同一轮下，历史恢复时隐藏这条内部用户消息。
- 用户主动停止不显示继续按钮。
- 版本 0.3.17（versionCode 24）。

## 重新生成（0.3.16）

- 最后一条用户消息旁增加刷新按钮；点击打开可编辑对话框，预填原消息，允许修改后重新发送。
- 确认时通过 `nativeDropLastTurn` 从 JSONL 会话中截断最后一轮用户消息及后续输出，重建 Agent，再用编辑后的文本启动新回合。
- UI 同步移除最后一轮的回答、工作过程、文件摘要，重新发送并显示新的流式状态。
- 附件消息暂不支持重新生成（没有可编辑的原始文本）。
- 版本 0.3.16（versionCode 23）。

## 独立中间状态差异（0.3.15）

- 回合之间的文件修改继续立即生成独立 diff 卡片，不再缓存到下一轮，也不再隐藏。
- checkpoint 恢复产生的逐文件 diff 同样立即显示；恢复完成通知保留。
- “本轮修改 N 个文件”仍然只统计当前回合，通过与回合起点检查点比较得到净修改列表。
- 版本 0.3.15（versionCode 22）。

## 按轮次归档差异（0.3.14）

- 每轮结束的“本轮修改 N 个文件”不再汇总增量事件，而是执行 `changes` 对比该轮开始时的自动检查点，得到**净修改文件列表和净 +N/-N**。
- `changes` 命令输出增加每个文件的净增删行数；摘要解析这份净结果，失败时回退到事件增量统计。
- 工作过程里的 diff 卡片仍展示每次修改的增量内容；回合末列表展示相对回合起点的净结果，两者基准明确分开。
- 回合外（空闲或恢复命令期间）的 diff 不再立刻作为独立卡片出现，而是缓存到下一轮的用户消息之后，随下一轮工作过程折叠。
- 归档/打开新会话会清空尚未归属的回合外差异。
- 版本 0.3.14（versionCode 21）。

## 全量差异输出（0.3.13）

- observe 插件删除恢复区间抑制，checkpoint 恢复产生的每个文件也会生成正常的 `filesystem/changed` 事件。
- 恢复完成通知保留；逐文件 diff 卡片同时输出，不再只给文件数量。
- 文件系统监控始终开启，工具写入、外部修改、恢复写入统一进入实时 diff 和每轮“修改文件”折叠列表（恢复发生在回合外时以独立卡片显示）。
- 版本 0.3.13（versionCode 20）。

## 每轮文件摘要（0.3.12）

- 每轮对话结束后追加“本轮修改 N 个文件”卡片，默认折叠；展开后列出 path、+N、-N。工具自身写入和外部文件系统写入都会进入该摘要。
- 取消 observer 对工具写入的 2 秒抑制，工具文件修改也会产生实时 diff 卡片。
- checkpoint 恢复仍通过 `workspace/restore-start/end` 精确标记内部恢复；恢复完成后发出 `workspace/restored` 事件，UI 显示“工作区恢复 N 个文件”通知。没有固定抑制窗口，恢复结束后监控立即继续。
- diff 行号来自 unified diff 的旧/新文件行号，保留前后 3 行上下文。
- 版本 0.3.12（versionCode 19）。

## 精确恢复监控（0.3.11）

- 删除 Java 侧 5 秒“忽略文件差异”窗口；文件系统监控始终开启。
- checkpoint 回滚/切换在恢复前后发出 `workspace/restore-start/end` 钩子，observe 插件只在恢复区间内跳过差异通知，同时继续更新文件缓存和 inotify 监视。
- 恢复结束后，后续外部修改仍会立即显示 diff，不会因为固定时间窗口漏掉。
- 一轮对话结束后的“工作过程 · N 步”折叠、diff 双行号和上下文保持。
- 版本 0.3.11（versionCode 18）。

## 流程折叠与 Diff 行号（0.3.10）

- 一轮对话结束后，把该轮的思考、中间助手文本、工具调用、工具输出、文件差异自动收进一个“工作过程 · N 步”卡片；最终回答保持展开。
- “工作过程”展开后，内部每个思考/工具/差异卡片仍然可以单独展开或收起，形成两级折叠。
- diff 增加旧/新行号两列，并保留前后 3 行上下文；新增/删除行仍整行着色，行内改动片段做二次高亮。
- 自动跟随滚动、会话去重、用量持久化和回滚期间差异抑制保持在 0.3.8 的实现上，不再用按时间的简单过滤覆盖正常监控。
- 版本 0.3.10（versionCode 17）。

## 复制与未知窗口（0.3.9）

- 助手回复右侧增加复制按钮，点击写入系统剪贴板；工具/差异卡片长按复制。
- 上下文窗口为 `0`（未知）时，用量环显示 `?`，详情显示“窗口未知”，不再显示误导性的 `0.0%`。
- 版本 0.3.9（versionCode 16）。

## 体验收尾（0.3.8）

- 思考过程：流式时可见，回合结束后自动收起为 `思考 ▸`，点击可重新展开；工具/差异/工具输出同样可折叠。
- 用量持久化：输入、输出、缓存命中率、tok/s 和七类占比写入 SharedPreferences，按当前会话内容指纹恢复；杀进程重进后数字不会全部归零。新对话会清除旧用量。
- 用量详情改为彩色分类图：七类堆叠色条 + 颜色图例 + token 数/占比，不再是纯文本。
- 回滚/切换分支时暂时抑制工作区恢复产生的文件差异事件，避免一次回滚刷出大量 diff 卡片。
- 自动会话归档增加内容哈希标记，并过滤重复会话；顶部会话条不会再出现同一会话的重复按钮。
- 上下文按钮从 chip 行移到输入框左侧的回形针按钮，模型/思考/模式 chip 不再被挤到第二行。
- 会话恢复后的用量会按恢复后的消息重新估算分类，并优先读取匹配指纹的持久化数据。
- 版本 0.3.8（versionCode 15）。

## 功能迁移（0.3.7）

- 上下文附件：`＋ 上下文` 调用 Android 文件选择器，支持多选文本/图片；附件复制到 `.agent/attachments/`，图片生成缩略图，最多 4 个，单个 8 MiB；附件随消息通过新的 `nativeSendWithAttachments` 传给 C core。
- 历史会话中的附件通过 JSONL `attachments` 字段回传，并显示在会话记录中。
- 设置页补齐旧 UI 字段：工作区路径、允许 Shell 工具开关、禁用 Agent/UI 插件列表；自动保存继续生效。
- 上下文用量详情恢复分类统计：系统、用户、助手、工具调用、工具结果、推理、工具 Schema。
- 聊天区恢复“回到底部”悬浮按钮；用户上滑后出现，点击恢复跟随。
- 工具卡片使用中文名称（读取文件/写入文件/编辑文件/列目录/搜索文件/Shell 命令/当前时间），参数仍保留原始 JSON 以便展开查看。
- 差异卡片增加行内二次高亮：同一行只高亮实际改动的片段，而不是整行同一颜色。
- 版本 0.3.7（versionCode 14）。

## 差异、折叠与滚动（0.3.6）

- JNI 注册 `filesystem/changed` 钩子，把 `path/diff/created/deleted` 转成 `file_diff` 事件；原生聊天重新显示工作区文件差异。
- 差异卡片使用等宽字体，新增行为绿色、删除行为红色带背景；`--- a/`/`+++ b/`/`@@` 头部保留但不高亮。
- 文件差异、工具命令、工具输出卡片默认折叠，标题显示 `▸/▾`；点击展开/收起，长按复制。
- 工具卡片正文不再占用整段屏幕；长输出折叠后只显示预览。
- 恢复 tok/s：流式期间状态行显示 `正在输出… · 25.5 tok/s`，用量详情也显示生成速度。
- 聊天自动跟随底部改为状态控制：用户一旦向上滑动就停止自动滚动，回到底部后恢复；流式输出期间不会被强行拽回底部造成乱跳。
- 助手流式阶段使用纯文本增量，结束后再做 Markdown 渲染；事件批量间隔 100ms，减少长输出期间的主线程卡顿。
- 版本 0.3.6（versionCode 13）。

## TLS 与会话自动保存（0.3.5）

- TLS 握手改用 `mbedtls_net_recv_timeout`，不再让阻塞 socket 的接收超时直接变成 `MBEDTLS_ERR_NET_RECV_FAILED (-0x004c)`；握手超时按 `MBEDTLS_ERR_SSL_TIMEOUT/WANT_READ` 处理，并受 30 秒总时限约束。
- DNS 地址按 **IPv4 优先、IPv6 回退** 两轮尝试，避免手机网络 IPv6 不可用造成的 TLS 握手失败；连接阶段仍每 250ms 检查取消。
- 手机侧不再需要“保存当前对话”：新建对话时自动归档当前 `session.jsonl` 到 `.agent/sessions/`；会话列表直接显示自动保存的会话，点击“打开”即恢复。
- 打开历史会话前自动归档当前会话，随后替换 `session.jsonl` 并重建 Agent 运行时；已实测打开归档会话后消息正常恢复。
- 顶部会话条不再有 `＋ 保存对话`；分支快照仍由检查点/分支命令管理。
- 版本 0.3.5（versionCode 12）。

## 配置与交互修正（0.3.4）

- 设置页不再用空 API Key 覆盖已有 Key：切换档案或自动保存时，如果 Key 字段没有被用户编辑且旧 Key 非空，就保留旧 Key；主界面发送前检查 Key，空 Key 直接显示“API Key 为空”错误，不再进入“正在思考”。
- 运行中不再禁用输入框、模型/思考/模式 chip 和工具栏：
  - 会话列表随时可以打开查看。
  - 新建对话/设置会先停止当前请求，再在结束后执行。
  - 切换分支在运行中会先停止再确认。
  - 模型/思考/模式在运行中点击会提示停止后可切换。
- 请求级检查点操作改为锚定在消息图标上的 `PopupMenu`，不再出现贴着底部导航栏的“恢复检查点”BottomSheet 按钮。
- 工具栏入口改名为“会话列表”；顶部会话条保留“当前对话/分支/保存对话”。
- 无输出请求增加 60 秒自动中断：没有任何文本/推理/工具内容时自动停止并显示错误，避免永久“正在思考”。
- 版本 0.3.4（versionCode 11）。

## 停止与连接中断（0.3.3）

- 新增 core `中断HTTP请求()`：注册当前活动 socket，停止时从 UI 线程 `shutdown(SHUT_RDWR)`，用于唤醒阻塞中的 TCP connect、TLS 握手、读写和 SSE 读取。
- `nativeCancel` / `nativeShutdown` 在设置取消标志后立即中断活动 socket；TLS 握手循环、HTTP 写循环也加入取消检查。
- TLS 连接现在也设置收发超时；连接阶段仍使用 `poll` 每 250ms 检查一次取消。
- 停止按钮增加 2.5 秒兜底：如果底层连接仍未结束，强制恢复输入框、模型/思考/模式、工具栏和“发送”按钮，并显示“请求已取消；后台连接没有及时结束，界面已恢复”，避免所有控件被永久禁用。
- 版本 0.3.3（versionCode 10）。

## 检查点与对话（0.3.2）

- 按 VS Code Chat 的交互重做检查点和对话：
  - 每个用户请求左侧有一个原生检查点按钮；点击打开“请求操作”，提供 `恢复检查点` 和 `Fork Conversation`。
  - `恢复检查点` 回滚到该请求开始前的工作区，并移除该请求及之后的会话内容。
  - `Fork Conversation` 从该请求的检查点复制工作区和会话，创建新的对话分支，不覆盖当前对话。
  - 顶栏下方增加会话条：`当前对话`、已保存分支、`＋ 保存对话`；点击分支即可切换。工具/请求本身不再以检查点列表作为主界面。
- JNI 新增 `nativeCommand(name, args)` 和 `fork-checkpoint` 命令；输入框中的 `/命令` 也走同一通道，命令输出显示为聊天中的“命令输出”卡片。
- 回滚和切换分支后由 JNI 重建 Agent 运行时，读取恢复后的 JSONL 会话；界面重新加载消息，不再停留在旧状态。
- 聊天区底部保留原生加载指示器：`正在思考…` / `正在输出…` / `正在运行工具…`，完成后自动消失；不再是左上角顶栏文字。
- 等待模型超过 15 秒时状态变为“正在等待模型响应…”，空响应会显示错误提示，避免界面看起来无反馈。
- 版本 0.3.2（versionCode 9）。

## 原生前端修正（0.3.1）

- 流式事件在 JNI 回调侧进入队列，按约 31fps 合并刷新，避免每个 token 都触发 Markwon 重排和列表滚动；停止按钮不再被流式事件淹没。
- HTTP 连接、TLS 握手和 SSE 读取加入取消检查：连接使用非阻塞 `connect + poll`，TLS 读取 250ms 轮询，SSE 读到取消后立即返回 `AG_ERR_CANCELLED`。
- Anthropic `message_stop` / OpenAI `[DONE]` 到达后主动结束 HTTP 读取，即使服务端保持连接不关闭也不会一直停在“正在输出”。
- 停止时同步取消并关闭授权对话框；移除停止后覆盖输入栏的 `已停止` Toast。
- 去掉左上角的“正在生成…”顶栏副标题；运行状态只由底部“停止”按钮表达。
- 设置页改为自动保存：字段 change 后 600ms 防抖应用，切换档案/新建/删除前先 flush，离开设置页或按返回时立即保存；移除“保存并应用”按钮。
- 手机宽度使用紧凑 chip 文案；ChipGroup 在窄屏自动换行，宽屏恢复“模型/思考/模式”前缀。
- 聊天和设置内容按屏幕宽度设置边距与最大内容宽度；用量环按宽度缩到 38/40/44dp，并与模式 chip 保持间距，不再挤占/遮挡按钮。
- 版本 0.3.1（versionCode 8）。

## Android 原生前端（0.3.0）

- 新增 `app/src/main/java/dev/androidagent/`：
  - `NativeAgentActivity`：MaterialToolbar、RecyclerView 聊天、原生圆角 EditText/发送按钮、模型/思考/模式原生对话框、48dp 原生 Canvas 用量环、权限对话框、Markdown 渲染（Markwon）。
  - `NativeSettingsActivity`：Material 表单、原生滚动、档案切换/新建/删除、接口格式 segmented button、API Key 密码框、上下文窗口 `1M`/整数、保存并热重载 Agent。
  - `MessageAdapter`：用户气泡、助手 Markdown、工具/推理/错误 MaterialCardView，原生 ripple，点击复制。
  - `UsageRingView`：ValueAnimator 动画、原生 Canvas 环、`<0.1%` 显示、点击详情。
  - `AgentBridge`：Java → JNI 接口。
- 新增 `platform/android/agent_jni.c`：`libagentnative.so` JNI 桥，初始化 C kernel/Agent 插件、发送/取消/重置、历史 JSON、配置读取与应用、权限阻塞回调、usage/工具/文本事件。
- Manifest 默认 launcher 改为 `NativeAgentActivity`；`SDLActivity` 保留为 SDK 回退入口。
- Gradle 加入 `androidx.appcompat`、`androidx.recyclerview`、Material Components、Markwon。
- Android 原生前端只替换 UI 层；`core/`、Provider、Tool、Session、Agent 循环仍是 C 插件。

当前原生前端优先覆盖聊天、设置、授权、模型/思考/模式、上下文用量；附件选择、检查点/分支命令、消息操作菜单尚未迁移。

## UI 重构（0.2.0）

- `UI_PLUGIN_ABI_VERSION` 升至 12：
  - 新增 `UI_FONT_MONO`，字体提供者初始化增加等宽字号。
  - `ui_draw_ops` 新增 `绘制图标`、`绘制阴影`、`开始按压`、`结束按压`。
  - 按压层由宿主统一绘制：设置行、菜单行、聊天卡片、Filter Chip、输入栏按钮共用同一 state layer / 淡出逻辑。
  - `ui_chat_message_view` 新增消息复制按钮区域。
  - `ui_theme_color` 新增 surface/primary container/outline/scrim 语义角色。
- `plugins/ui/font_provider.c`：Roboto 主字体 + Noto Sans CJK 逐字回退；工具输出使用等宽字体；桌面使用 Roboto/Liberation/DejaVu + Noto/WQY。
- `ui/backend_sdl/ui_draw.c`：Material 3 深色调色板、64dp 顶栏、圆形图标按钮、20/28dp 圆角、M3 输入框/开关/Filter Chip/TONAL 按钮、设置分组卡片、授权遮罩与阴影、Snackbar、空状态建议、回到底部 FAB。
- `plugins/ui/chat_renderer.c`：用户 primaryContainer 气泡、助手头像、推理/工具/错误圆角卡片、等宽工具输出、消息复制按钮。
- `plugins/ui/composer_panel.c`：28dp 输入表面、圆形发送/停止按钮、Assist Chip、M3 菜单（阴影/28dp 圆角/选中 surfaceContainerHigh + primary check）、用量环与上下文明细。
- `plugins/ui/permission_panel.c`：M3 授权卡、工具图标、代码块、52dp 圆形按钮。
- 新增 `绘制圆角边框` 纯描边路径：填充色 alpha=0 时只画 2dp/指定线宽的环，修复将 focus ring 画成整块填充的问题。
- 消息复制写入系统剪贴板并显示 Snackbar；工具/助手/错误消息均提供右上角复制按钮。
- 动效层（本版重点）：
  - 帧循环取消固定 8ms 延迟，按 vsync/120Hz 节拍推进；实测帧间隔约 9.5ms。
  - 聊天/设置滚动加入惯性 fling：按 AOSP `Scroller.java` 的 `DECELERATION_RATE`、`INFLEXION`、100 段 spline 表和 `ViewConfiguration` 的 0.015 滚阻移植（Apache-2.0）；`ppi = 160 × UI 缩放`，越界 0.35 阻尼后回弹。
  - 设置页拖拽超过 12dp 才进入滚动，避免误触输入框；松手后继续惯性滚动。
  - 所有触摸按下显示径向涟漪，滚动/拖动开始即取消；Android 端调用 `performHapticFeedback(VIRTUAL_KEY)` 轻触反馈。
  - 菜单展开改为 220ms ease-out；设置页进入/退出为 260/220ms 的 24dp 水平滑动转场，不再有上下回弹。
  - 设置列表行、Filter Chip、动作按钮按下显示白色 state layer，松手后 220ms 淡出；M3 Switch 轨道/滑块按 0.001 精度插值；滚动条 1.2s 淡出；工具输出滚动也支持惯性。
  - 设置文本字段只有点中输入框内部才聚焦；点标签/卡片边缘不会弹键盘。
  - 手指按下期间禁止惯性和边缘弹簧，越界只做阻尼；松手后才回弹。设置进入/退出改为 24dp 水平滑动，不再上下回弹。
  - 聊天增加 8dp 拖动阈值；聊天/设置/工具输出共用 AOSP 式 cubic springback（GRAVITY=2000，时长按 overscroll 距离计算）。
  - 环形用量增加本地估算兜底：Provider 未回传 usage 或会话尚未产生回合时，用 agent 消息估算；极小占比显示 `<0.1%`，不再显示 `0.0%`。
  - “新对话”现在同时调用 `重置会话` 截断 JSONL，UI 与磁盘会话保持一致，不会出现 UI 空白但 session 仍有旧消息。
- 修复纯描边圆角矩形被误填充的问题；修复 Snackbar 被输入栏裁剪的问题。

> 项目绝对路径：`/home/asd/桌面/C/安卓Agent`
>
> 如果打开的是其他目录、旧副本或没有重新加载编辑器，就看不到以下修改。

## 新增文件

### 核心

- `core/include/agent/trace.h`
- `core/src/trace.c`
  - 跟踪观察器注册/注销/分发
  - 文件读写、进程、线程事件；线程 ID 与时间戳
- `core/include/agent/loader.h`
- `core/src/loader.c`
  - 插件清单 `profiles/profile/include/entries/patch`
- `core/include/agent/plugin_store.h`
- `core/src/plugin_store.c`
  - `<workspace>/.agent/plugins/manifest.json`
  - 路径边界校验、SHA-256 校验
  - Agent/UI 动态插件目录加载

### Agent 插件

- `core/include/agent/config.h`、`core/src/config.c`
  - 新增 `work_mode`、`reasoning_effort`
  - 多模型档案 `profiles` / `current_profile`，每个档案保存 Provider、地址、模型、Key、上下文窗口、最大输出
  - `disabled_plugins` / `disabled_ui_plugins` 及禁用列表编辑 API
  - 修复 provider/agent_loop/session 配置加载
- `core/include/agent/usage.h`
  - `ag_usage` Provider → Agent → UI 纯数据契约（输入/输出/缓存 token、首 token、生成耗时、七类分类）
- `plugins/builtin/context_usage.c` / `.h`
  - UTF-8 感知 token 估算、消息/工具定义分类、按精确输入 token 归一化
  - 刻意不放在 `core/`：属于插件侧估算逻辑
- `plugins/builtin/agent_react.c`
  - 工作模式：`auto` 自主（默认全部放行，只有文件删除类操作确认）、`full` 完全访问、`plan` 只读、`confirm` 每次工具调用确认
  - 被禁用/未授权工具即使模型强行调用也返回错误
  - `@relative/path` 上下文注入（最多 4 个文件，单文件 64 KiB，总计 128 KiB）
  - 每个 Provider 回合发出 `AG_EV_USAGE`，包含上下文七类估算
- `plugins/builtin/provider_openai.c` / `provider_anthropic.c`
  - OpenAI `reasoning_effort`、`stream_options.include_usage`
  - Anthropic `thinking.budget_tokens`（1024/4096/8192）
  - Anthropic 同时发送 `x-api-key` 与 `Authorization: Bearer`，兼容只认 Bearer 的 Anthropic Messages 网关
  - 解析 usage，记录首 token 和生成耗时，通过 `ag_stream_sink.用量回调` 回传
  - 200 响应的非 SSE JSON（含前导空白）作为错误正文显示，不再笼统报 `invalid event stream`
  - 图片附件映射为 Anthropic `image/base64` block 或 OpenAI `image_url` content block
- `plugins/builtin/attachment_data.c` / `.h`
  - 读取工作区附件、无换行 Base64 编码，供 Anthropic/OpenAI 多模态请求使用
- `plugins/ui/composer_context.c`
  - 输入栏“添加上下文”动作，调用宿主系统文件选择器
- `plugins/ui/composer_panel.c`
  - 输入框下方模型/思考/模式按钮改为弹出选项列表，点击选择一个值，不再点一下直接循环
  - 弹层选项在手指抬起且未拖动时才生效；拖动超过 12px 视为滚动/取消，不会误选
  - 弹层打开时带 220ms ease-out 向上展开动画
  - 模型按钮只负责选择已保存档案；新建/删除移到设置页
  - 右下角小环显示上下文窗口占用，旁边显示百分比；点击展开七类占比、输入/输出、缓存命中率（读/写 token）和 tok/s
  - 附件预览条：图片显示缩略图，文本/代码文件显示类型卡片和文件名；可单独移除
  - 附件通过 `运行代理带附件` 发送，输入框不再出现 `@路径`
- `plugins/ui/provider_settings.c`
  - 设置页编辑当前档案名称、接口格式、API 地址、模型、API Key、上下文窗口；上下文窗口支持 `128k` / `1M` 写法
  - 设置页文本输入框点击可定位光标，支持在中间插入
  - “当前模型档案”选项列表，可直接切换档案
  - “新建模型档案”“删除当前模型档案”动作按钮
- `plugins/ui/plugin_settings.c`
  - 设置页“插件”分组，编辑 Agent/UI 内置插件禁用列表，`ui:` 前缀表示 UI 插件，重启生效
- `plugins/builtin/session_file.c`
  - 默认 JSONL 会话、投影、自动压缩、`/compact`、`/fork`
  - 使用 `getline` 完整流式加载全部 JSONL，不截断、不分页
- `plugins/builtin/command_core.c`
  - `/help`、`/tools`、`/config`、`/compact`、`/fork`
- `plugins/builtin/checkpoint.c`
  - 自动/手动检查点、工作区快照、会话快照、工具操作日志
  - `/checkpoint`、`/checkpoints`、`/rollback`、`/changes`
  - `/branch`、`/branches`、`/switch`
  - 回滚同时恢复工作区文件和 `session.jsonl`
- `plugins/builtin/observe.c`
  - 订阅核心 trace，写入 `.agent/observability/events.jsonl`
  - Linux inotify 递归监视工作区
  - 记录文件读写、子进程 stdout/stderr、进程退出和线程生命周期
- `plugins/builtin/diff.c` / `diff.h`
  - 有界 unified diff 生成，供 `fs_write` 和 UI 使用
- `plugins/builtin/skills.c`
  - `skill_list`、`skill_read`
- `plugins/builtin/mcp.c`
  - stdio + Streamable HTTP/SSE MCP 客户端
  - 分页、timeout、env、cwd、session id
- `tests/mock_mcp_server.py`
- `tests/mock_mcp_http.py`
- `tests/test_checkpoints.c`
- `tests/test_observe.c`
- `tests/test_diff.c`
- `tests/test_ui_diff.c`
- `tests/run_checkpoints_test.sh`
- `tests/test_anthropic_mock.c`
- `tests/run_anthropic_mock.sh`

### UI

- `ui/ui_backend.h`
- `ui/ui_backend.c`
- `ui/backend_sdl/ui_backend_sdl.c`
  - `ui.sdl_backend`：窗口、事件循环、IME、滚动、输入编辑
- `ui/backend_sdl/ui_app.c`
- `ui/backend_sdl/ui_draw.c`
- `ui/backend_sdl/ui_font.c` / `ui_font.h`
- `ui/backend_sdl/ui_text.c` / `ui_text.h`
- `ui/backend_sdl/ui_input.c`
- `ui/backend_sdl/ui_diff.c` / `ui_diff.h`
- `ui/backend_sdl/ui_scroll_state.c`
  - 历史滚动位置读取/保存
- `ui/backend_sdl/ui_queue.c` / `ui_queue.h`
- `ui/backend_sdl/ui_internal.h`
- `ui/backend_sdl/ui_android_insets.c`
  - SDL/FreeType/JNI 后端实现全部集中在 `backend_sdl/`
- `ui/ui_plugin.h`
- `ui/ui_plugin.c`
  - UI slot 宿主、设置 slot、聊天渲染、输入栏面板/动作、授权提示/面板、字体提供者、动态 UI 插件
- `plugins/ui/provider_settings.c`
- `plugins/ui/workspace_settings.c`
- `plugins/ui/shell_settings.c`
- `plugins/ui/chat_renderer.c`
- `plugins/ui/composer_panel.c`
- `plugins/ui/composer_prompt.c`
- `plugins/ui/permission_notes.c`
- `plugins/ui/permission_panel.c`
- `plugins/ui/font_provider.c`
- `plugins/ui/catalog.c`

### 文档

- `docs/tool-presentation.md`
  - 参考 DSH/VS Code/ZCode 的共同做法，记录命令折叠、输出终端式滚动和截断规则

## 主要修改文件

- `core/include/agent/kernel.h`
- `core/src/kernel.c`
  - 命令注册、配置热更新、`commands` 能力检查
- `core/include/agent/agent.h`
- `core/src/agent_handle.c`
  - Agent hooks、压缩、分叉
- `core/include/agent/session.h`
- `core/src/session.c`
  - 同步、压缩、分叉
- `core/include/agent/http.h`
- `core/src/http.c`
  - 响应头回调（MCP Session ID）
- `core/src/config.c`
  - 默认会话改为 `jsonl`
- `plugins/builtin/provider_anthropic.c`
  - Anthropic Messages 流式 Provider，注册 `anthropic` / `claude`
- `plugins/builtin/agent_react.c`
  - `agent/turn-start`、`agent/pre-step`、`agent/request`、`agent/request-error`、`agent/turn-end`
  - 每回合刷新工具列表/系统提示
  - 会话同步
- `plugins/builtin/catalog.c`
  - 注册 JSONL Session、Command、Checkpoint、Skill、MCP
- `plugins/ui/provider_settings.c`
  - 模型中心的“接口格式”选择：OpenAI 兼容 / Anthropic
  - 切换格式自动填充对应默认地址和模型，并重建 Agent
- `ui/backend_sdl/ui_app.c`
  - UI 后端插件化、启动时从 JSONL 恢复聊天历史
  - 工具展示拆成“命令卡片 → 输出卡片”：命令动态构造，长命令默认折叠、点击展开完整命令
  - 输出卡片像终端一样限高滚动：支持触摸/鼠标拖动和滚轮，右侧滚动条；超过 256 KiB 明确标注截断
  - 失败输出使用错误色；历史恢复按 `tool_call_id` 配对命令与输出
- `ui/backend_sdl/ui_internal.h`、`ui/ui_plugin.h`、`ui/backend_sdl/ui_draw.c`
  - 新增 `聊天_工具输出` / `UI_CHAT_TOOL_OUTPUT` 角色与渲染
  - `ui_chat_message_view.滚动`、`ui_draw_ops.设置裁剪/清除裁剪`
  - `UI_PLUGIN_ABI_VERSION` 从 1 升到 4（滚动偏移/裁剪/差异标记/行内高亮）；旧动态 UI 插件需重编译
- `plugins/ui/chat_renderer.c`
  - 工具输出卡片的柔和背景、错误色和文字样式
- `ui/backend_sdl/ui_draw.c`
  - 设置 slot 渲染、聊天/输入栏/授权委托、字体提供者
- `core/src/util.c`
  - `文件读取` / `原子写文件` 发出 trace 事件
- `plugins/builtin/shell.c`
  - stdout/stderr 分离管道，分别计入 32 KiB 上限
  - 返回 `status`、`exit_code`、`stdout`、`stderr`
  - 发出进程开始、stdout/stderr、退出 trace
- `plugins/builtin/fs.c`
  - 新增 `fs_edit`：按 `old_text`/`new_text` 精确替换，默认要求唯一匹配，支持 `replace_all`
  - 新增 `fs_multi_edit`：一次调用原子应用 1-32 个替换；任一失败不写入
  - `fs_read` 增加 `start_line`/`max_lines`，默认 400 行，最大 2000 行
  - `fs_write` 保留给新文件或整文件重写
  - 写入/编辑返回 unified diff
- `observe`
  - 工作区文本内容缓存
  - inotify `close_write/moved_to/delete` 后自动生成 diff
  - 通过 `filesystem/changed` 钩子把外部/Shell 文件修改送进 UI，不依赖编辑工具
- `ui/backend_sdl/ui_diff.c`
  - 把 unified diff 转成“路径 +N −M”的展示行
  - 隐藏 `--- a/` / `+++ b/` / `@@` 原始头部
  - 新增行绿色整行背景+左侧色条，删除行红色整行背景+左侧色条
  - 相似行做字符级对齐，只给变化片段加深背景
- `plugins/builtin/mcp.c`
  - stdio MCP 子进程发出开始/退出 trace
- `plugins/builtin/prompt_default.c`
  - 增加批量检查、窄查询、截断后收窄范围的使用规则
- `ui/CMakeLists.txt`
  - 拆成 `agent_ui_host` / `agent_ui_plugins` / `agent_ui_sdl_backend` / `agentui` 四个目标
  - 后端内部继续拆出 `ui_input.c`、`ui_scroll_state.c`
  - `agentui` 只保留 `ui_backend.c` 后端加载器
- `ui/backend_sdl/ui_app.c`
  - 历史滚动位置持久化到 `<workspace>/.agent/ui_state.json`
  - 记录 `scroll`（float 像素）、`at_bottom`、`content_height`
  - 启动布局完成后按像素恢复；到底部状态优先回到底部
  - 拖动结束立即保存，App 退出再保存一次
- `plugins/CMakeLists.txt`
- `tests/CMakeLists.txt`
- `tests/test_agent.c`
- `tests/test_ui_plugin.c`
- `README.md`
- `docs/design.md`
- `docs/architecture.md`
- `docs/plugins.md`
- `docs/ui-plugins.md`
- `docs/dsh-alignment.md`
- `AGENTS.md`

## 命令

| 命令 | 来源 | 作用 |
| --- | --- | --- |
| `/help` | `command.core` | 列出全部命令 |
| `/tools` | `command.core` | 列出当前可用工具 |
| `/config` | `command.core` | 显示当前配置 |
| `/compact` | `command.core` | 压缩当前会话日志 |
| `/fork <name>` | `command.core` | 分叉当前会话 |
| `/checkpoint [name]` | `checkpoints` | 创建检查点 |
| `/checkpoints` | `checkpoints` | 列出检查点 |
| `/rollback [id]` | `checkpoints` | 回滚工作区和会话 |
| `/changes` | `checkpoints` | 比较最新检查点与工作区 |
| `/branch <name>` | `checkpoints` | 保存命名分支 |
| `/branches` | `checkpoints` | 列出分支 |
| `/switch <name>` | `checkpoints` | 切换分支并恢复工作区/会话 |

## 可见验证

- 工具卡片显示真实调用，命令卡片和输出卡片分开：
  - `文件写入 hello.txt`（模型侧函数名仍是 `fs_write`）
  - 下一张卡片显示输出 `wrote 24 bytes to hello.txt`
- 长命令默认折叠：约 500 字节 shell 命令显示预览和 `（点击展开完整命令，共 465 字节）`；点击展开完整命令，再点收起。
- 输出终端式滚动：12 行输出限制在约 8 行高度，卡片内拖动后显示后续行，右侧滚动条同步移动；输出不折叠。
- 文件修改显示结构化 diff：Android 实测标题为 `hello.txt +1 -2`，删除行红色整行背景+左侧色条，新增行绿色整行背景+左侧色条；不显示 `--- a/`/`+++ b/`/`@@` 原始头部。截图 `docs/screenshots/diff.png`。
- 系统级文件 diff：不经过 Agent 编辑工具，直接 `cat > hello.txt`，inotify 自动检测并显示 `hello.txt +2 -1`。截图 `docs/screenshots/external-diff.png`。
- 嵌套目录 diff：外部创建/修改 `nested/a.txt`，自动显示创建 `+1 -0` 和修改 `+2 -1`；截图 `docs/screenshots/nested-diff.png`。
- 递归 inotify：每个子目录单独 watch；新目录先加 watch 再扫描；每 5 秒全量对账兜底。
- `fs_edit`：`test_agent` 验证精确替换、唯一匹配和 diff 输出。
- `fs_multi_edit`：`test_agent` 验证两次替换原子应用、最终内容和 diff。
- 可观测性：Android 启动后 `.agent/observability/events.jsonl` 记录 `file.read`、`file.write` 和 inotify `create/modify/close_write/moved` 事件。
- Shell 测试：`agent_test_observe` 验证 stdout/stderr 分别被捕获、进程开始/退出事件和文件读写 trace；`agent_test_diff`/`agent_test_ui_diff` 验证 diff 生成、展示文本和行内高亮范围；`agent_test_usage` 验证 token 估算和分类归一化；`agent_test_plugin_disable` 验证内置工具插件可禁用；`ctest` 15/15 通过。
- Shell 命令卡片实测显示 `$ printf shell-out; printf shell-err >&2`，输出卡分别显示 `status/exit_code/stdout/stderr`；截图 `docs/screenshots/shell-card.png`。
- 模型体验：`shell_run` 结果改为 `status/exit_code/stdout/stderr`，stdout 与 stderr 各自 32 KiB 上限。
- 输入框下方新增模型档案、思考强度、工作模式三个控制项；设置页编辑当前档案的地址/模型/密钥/上下文窗口。
- 工作模式：自主默认放行所有工具，只对删除文件操作确认；完全访问跳过所有授权；计划模式只读；确认模式每次工具调用都询问。
- 被禁用工具即使模型强行调用也会返回错误。
- `@relative/path` 上下文：系统消息注入模型输入，聊天界面保持原始用户文本。
- 历史消息完整加载：不再有 32 MiB 尾部截断或分页。
- 滚动位置像素级恢复：把页面滚到 `scroll=1605.25244140625` 后结束进程，重启后恢复同一位置；重启前后截图字节完全一致（`cmp` 通过）。
- UI 后端拆分：`ui/backend_sdl/` 独立目标，`agentui` 只保留 `ui_backend.c`；启动链为 `main → 启动界面 → ui_backend_v1 → 运行`。
- 聊天历史在 App 重启后自动恢复，不再只显示欢迎语。
- 设置页“模型”分组包含“接口格式”选择（OpenAI 兼容 / Anthropic），修改立即生效。
- 多模型档案：模型按钮打开档案列表，新建/删除/切换；实测两份档案、`current_profile` 重启后保持。
- 上下文用量：常驻为输入栏右下角小环，旁边显示 `1.6%`，不再常驻展开表；点击后显示七类占比、输入/输出 token、缓存命中率（读/写）和 tok/s。`ui_state.json` 持久化最后一次用量，App 重启后小环和百分比仍然存在。
- tok/s 来源：Provider usage 的 `output_tokens` ÷ 首 token 到结束的生成毫秒；流式期间先用文本增量估算实时速度。
- 添加上下文：输入栏“添加上下文”打开 Android 系统文件选择器；选择 PNG 后附件区显示橙色缩略图和 `PNG 上下文` 类型，输入框保持干净；模型正确回答“橙色背景、深蓝边框、白色 BRIGHT PREVIEW 文字”。
- 多模态附件：attachment path/mime 写入 JSONL `attachments`；Anthropic/OpenAI Provider 分别构造 image block；附件上限 4 个，单文件 8 MiB。
- 插件卸载：设置页写入 `tools.time` 后重启，`/tools` 不再列出 `time_now`；清空列表重启后恢复。UI 插件使用 `ui:` 前缀进入 `disabled_ui_plugins`。
- 设置页支持真正的拖拽滚动：从任意行起手滑动超过阈值就滚动，不会误触输入框弹出键盘；窗口内容裁剪到标题下方。
- 输入框支持点击文本位置定位光标，可在中间插入；新增“复制”输入动作和 `Ctrl+C` 复制当前输入。
- 弹层选项在手指抬起且未拖动时才生效；拖动超过 12px 视为取消，不会误选。弹层带 220ms ease-out 展开动画。
- Provider 错误优先于 HTTP 错误返回；2xx 非 SSE JSON 响应显示原始错误正文，不再只报 `invalid event stream`。
- Android 渲染后端：`SDL_GetRendererName` 为 `opengles2`，由 GPU（OpenGL ES 2）渲染，不是 CPU 软件合成。
- 截图：
  - `docs/screenshots/chat.png`
  - `docs/screenshots/tool-command-folded.png`
  - `docs/screenshots/tool-command-expanded.png`
  - `docs/screenshots/tool-output-scrolled.png`
  - `build/startup-history.png`
  - `build/checkpoints-result2.png`
  - `build/changes-diff.png`
  - `build/rollback-result.png`
  - `build/branch-feature2.png`
  - `build/switch-feature2.png`
  - `build/release-startup.png`
  - `build/real-model-test.png`
  - `docs/screenshots/model-profiles.png`
  - `docs/screenshots/context-usage.png`
  - `docs/screenshots/usage-ring.png`
  - `docs/screenshots/attachment-preview.png`
  - `docs/screenshots/image-context.png`
  - `docs/screenshots/plugin-settings.png`

## 构建与验证

```sh
cd /home/asd/桌面/C/安卓Agent
source scripts/env.sh
./scripts/test.sh
./scripts/build-android.sh debug
./scripts/build-android.sh release
```

- `ctest`：15/15 通过
- ARM64 `ag_scan_until_byte_asm`：修复尾段命中时使用未初始化 `x4` 计算下标的问题；该缺陷会让 arm64 设备把正常 SSE 判成 `invalid event stream`，x86_64 模拟器不受影响
- 设置页上下文窗口：`1000000` 与 `1M` 均保存为 1000000；修复解析器释放后读取导致的误判
- 聊天输入框：点击中间位置可插入，`hello` → `hXello`；复制动作写入系统剪贴板
- 真实模型：上下文窗口 1000000，`deepseek-v4.1-flash` 返回 `OK`，不再出现 `Invalid event stream`
- Anthropic SSE mock：通过
- 检查点：快照、路径穿越拒绝、工具日志、回滚、分支通过
- Android API 35 x86_64 debug：
  - 启动恢复历史 → `/checkpoints` → `/checkpoint testcp`
  - 外部修改文件 → `/changes` 显示 `M hello.txt`
  - `/rollback testcp` 恢复文件且会话行数 7 → 5
  - `/branch feature2` → 分支内新增回合 → `/switch feature2` 恢复文件且会话行数 7 → 5
  - `/changes` 在回滚后重新比较一致
- Android release：安装覆盖 debug 数据后启动，JSONL 历史正常恢复；工具卡片显示 `文件写入 hello.txt`、`$ printf shell-out; printf shell-err >&2` 等中文界面名称。
- 真实模型：`https://api.openmodel.ai`、Anthropic Messages 格式、`deepseek-v4.1-flash`，完成流式回复 → `fs_write` → `fs_read` → `shell_run cat realtest.txt` → 最终总结；截图 `docs/screenshots/real-model.png`。
- APK：
  - 版本 0.3.28（versionCode 35），可直接覆盖安装旧版
  - `app/build/outputs/apk/debug/app-debug.apk`
  - `app/build/outputs/apk/release/app-release.apk`
  - release SHA-256：`6d00dfd77f42fe77e781bedca9d0e2588d27844557df0ae1004532a70313c315`
