# AndroidAgent 市场调研与优势分析

> 调研日期：2026-11-12
> 方法：本仓库源码/构建产物实测 + 公开市场资料（竞品官网、GitHub、应用商店政策、媒体报道）。
> 数据口径：竞品体积/内存/价格多来自厂商或作者自述，已在文中标注；本项目数据在 Android Emulator API 35 x86_64 上实测，真机结果会有差异。

## 0. 一句话结论

AndroidAgent 的真实优势不是“又一个 AI 聊天/编码 App”，而是目前很少见的组合：

**手机原生运行完整 Agent 宿主（不依赖 PC、云手机、Node、PRoot、WebView），插件级进程隔离，既能编码又能操作手机，而且手机可以自己配对无线调试，形成单机闭环；APK 只有 18.8MB。**

它卡在「桌面 Agent 手机移植」和「手机操作 Agent」之间的空位：移植方案有生态但太重，手机操作 Agent 能点手机但大脑在 PC/云，本地大而全的产品（Operit）又重且不隔离。AndroidAgent 是少数把“轻量、隔离、设备控制”同时做到的产品。

但**技术优势还没有变成市场优势**：当前没有公开仓库、没有 LICENSE、没有 Release、没有用户数据；Google Play 对无障碍自主 Agent 明确禁止，ADB/无线调试虽无明文禁令且有 LADB/Shizuku 在架先例，但“自主操作其他 App”仍受 Device and Network Abuse、User Data 和第三方 ToS 约束，属于灰区。它更像一个“已经证明可行的产品原型”，而不是“已经进入市场的产品”。

---

## 1. 市场地图：五类玩家，各缺一角

### 1.1 桌面/终端编码 Agent：能力最强，但手机端只是遥控器

代表：Claude Code、OpenAI Codex、Gemini CLI、Cursor、OpenCode、Cline、DSH、ZCode。

- 形态以 CLI/IDE/桌面为主，运行时依赖 Node、Rust 或原生二进制；移动端普遍是“远程瘦客户端”或“云端会话”。
- Claude Code 有 iOS/Android App，但手机端是控制云端会话，不是在本机跑 Agent。
- Cursor 有 iOS 原生 App，没有 Android；Codex 以桌面/云为主。
- 定价锚点：Claude Pro $20 / Max $100-200/月，Cursor Plus $8 起、Ultra $200/月，Devin $20/$200/月；开源派走 BYOK（Cline、Aider、OpenCode）。
- MCP 与 Agent Skills 已标准化，插件市场成为竞争点；但 Claude Code 官方明说插件“以你的权限运行”，没有插件级隔离。

**对本项目的含义**：编码 Agent 本身已经商品化，硬碰硬没有机会；但“在手机上本地跑完整 Agent”仍是空白。

### 1.2 桌面 Agent 整体移植到手机：需求已被验证，体验仍然很痛

这是用户特别关心的一条线。2026 年已经出现一批项目，把 DSH、ZCode、Claude Code、OpenCode 等桌面环境整体搬上 Android：

| 项目 | 方案 | 体积/内存 | 现状与痛点 |
| --- | --- | --- | --- |
| DSH 官方 | macOS/Windows 桌面 + Web UI + CLI，Node ≥ 24.9 | 下载约 47MB，装完约 1.5GB（HN 用户反馈） | 官方没有 Android 版 |
| DSHBox | Kotlin + PRoot Debian 13 + Node 24 + DSH | APK 118.7MB（系统 WebView）/ 207.5MB（内置 GeckoView），首次还要装 Debian/Node 层 | 620★；clone3 返回 EINVAL 导致 glibc 线程崩溃、键盘视口不同步、后台被杀、1.5.2 启动失败等 issue |
| DSH Go | Flutter + PRoot Ubuntu | APK 201.1MB，需预留 1GB 空间 | 上线 18 天 19,963★，同时 730 个 issue；熄屏/进后台任务中断是高频问题 |
| DSH-Android | 把 Node 编译成 bionic 的 libnode.so | APK 约 110MB，冷启动约 5 秒 | 913★；兼容性和插件生态仍受限 |
| DSH Mobile | bionic Node + 自研 seccomp 容器 | 启动 2.3 秒，内存 180-186MB（作者自测） | 520★；小屏 UI 和后台保活仍有抱怨 |
| ZCode | Electron 桌面 + 浏览器 UI + CLI，v3.18.0 | 官方无手机版；社区完整移植 APK 294MB，首次解压 1-2 分钟 | 社区客户端多为 0-3★ 的瘦客户端；完整移植缺少 Python、Git HTTP remote 不可用 |
| Claude Code | 官方无 Android 版（upstream #50270） | Termux/proot 路线约 2GB | 新版原生二进制依赖 glibc，Android 没有；只能钉旧版或 proot，交互慢 |
| OpenCode | Bun/WebKit 交叉编译到 bionic | 单文件约 136MB | 需绕过 seccomp SIGSYS，TUI 有残影，上游一改就坏 |
| Gemini CLI | Node | Termux 可跑 | ripgrep 是 glibc 二进制会 ENOENT；账号验证报 “Unsupported platform: android”；触屏难以紧急中止 |
| Cursor | 官方远程 Cursor Mobile | 手机端不是本地运行 | 2026-06-29 推出，定位是“在手机上看/指挥桌面 Agent” |

**关键信号**：DSH Go 18 天 19,963★、730 个 issue，说明“手机跑完整 harness”是真实强需求；但移植路线的体积、启动、内存、IME、后台保活、glibc/syscall 兼容和上游频繁变更，是结构性问题，不是修几个 bug 能解决的。

### 1.3 手机操作 Agent：能点手机，但大脑在 PC/云

代表：DroidRun/MobileRun、Open-AutoGLM、Mobile-Agent、mobile-mcp、AutoGLM。

- DroidRun/MobileRun：Python + adb/Portal APK，Agent 跑在 PC/Mac/Linux 或云，手机只是被控端；云服务 $20/$99 每月，设备分钟 $0.03/分钟。
- Open-AutoGLM：26.6k★，但跑在 PC 端 Python + ADB（鸿蒙走 HDC），模型走智谱 API 或自托管 GPU；近 8 个月更新停滞。
- Mobile-Agent v3：阿里通义，AndroidWorld 73.3，跑在 PC/服务器 + ADB 或云手机；商业化入口是百炼 API 和无影云手机（约 ¥119/月）。
- mobile-mcp：10.5k★，把真机/模拟器点击、输入、安装、日志暴露给 Claude Code/Cursor 等；只提供工具，不含规划和反思。

**共同点**：设备在本地，但“大脑”和编排在外部；没有 PC/云手机就很难独立跑完任务。付费意愿集中在 B 端 QA、移动运营、跨境电商和设备农场，纯 C 端订阅接受度低。

### 1.4 本地优先个人 Agent：需求真实，安全是软肋

代表：OpenClaw（原 Clawdbot/Moltbot）。

- 单进程 Gateway（默认 127.0.0.1:18789）+ channel/provider/tool 插件 + skills；Node 24+；支持 Docker/Nix/Tailscale；iOS/Android 只是 node。
- 2026-11-12 GitHub 394.4k★，2026-03 超过 React；创始人 2026-02 加入 OpenAI，项目转入基金会，无付费层。
- 安全事件密集：CVE-2026-33579（权限提升，CVSS 9.9）；Snyk 审计 3,984 个技能，36.8% 至少一项问题、13.4% 严重、76 个确认恶意；官方承认 Gateway 不是敌对多租户边界。
- BYOK/无订阅/本地优先被验证是真实卖点：Ollama 186.7k★、Open WebUI 158.4k★、Jan 45.7k★。

### 1.5 Android 自动化工具链：大盘很大，AI 层仍早期

- scrcpy 154.6k★、Appium 22.2k★、Maestro 16.4k★、uiautomator2 8.5k★、Shizuku 33.4k★、Termux 64.6k★。
- 消费级：MacroDroid 官网称 30M+ 下载，Tasker 付费买断；说明“手机自动化”是真实付费市场，但 ARPU 低。
- 企业：自动化测试整体 2026 年约 404.4 亿美元，2031 年约 789.4 亿美元（Mordor，CAGR 14.32%）；移动应用测试 2025 年约 29.5 亿美元（Market Research Intellect，口径仅供参考）。
- 缺口：可靠性（长尾 App/长任务）、权限（无障碍/ADB/root 三选一，ADB 往往还要第二台电脑或 Shizuku/Termux）、成本（每步 LLM 调用）、隐私（屏幕内容上传云端）。

### 1.6 AI 手机：系统级 Agent 正在成为默认入口

AI 手机不是纯营销词，但统计口径很乱。IDC 口径：2024 年 GenAI 手机 2.342 亿部（19%，同比 +363.6%），2028 年 9.12 亿部（70%）；2025 年超过 3.7 亿部（30%），2029 年超过 70%。Counterpoint 口径更高：2025/2026/2027 分别 36%/45%/52%，2026 年约 4.9 亿部（按约 10.8 亿部总量推算）；但 2026 年全球手机市场因内存危机下滑 13.9%（IDC 下调至 10.9 亿部）。Counterpoint 进一步提出 “Agent Phone” 概念。数字不能直接比，但方向明确：**系统级 Agent 正在成为旗舰机的默认入口**。

厂商动作（2026）：

- **三星 Galaxy AI**：Gemini / Bixby / Perplexity 并行；S26 用 Gemini 在 Uber、DoorDash 等代下单/叫车；Bixby 可用自然语言改设置；Perplexity 嵌入三星笔记、日历。
- **Google Pixel**：Gemini Intelligence 在“安全虚拟窗口”跨 App 操作，任务自动化支持 40+ 应用；AppFunctions 让 App 把功能暴露给“获批的 agentic app”（目前主要是 Gemini）。
- **Apple**：Siri AI（iOS 27.3）跨 Calendar/Mail/Maps 执行复杂任务；App Intents 允许任何 App 把动作接入 Siri；Foundation Models 基于 Gemini，但在 Apple 服务器/PCC 运行。
- **华为**：小艺基于 HMAF，能执行连续/定时任务、在线下单，官方称有 80+ 应用智能体伙伴。
- **荣耀**：MagicOS 10 的 YOYO 覆盖 3000 场景、4000+ 智能体，MCP 接入 80% 高频系统场景；2026-11 推 PC 版 YOYO Claw。
- **OPPO**：小布 + AI Mind Pilot 聚合 Gemini/Perplexity/ChatGPT。
- **vivo**：蓝心小V Pro 可拆解任务、跨端操作，主打长期记忆与自主执行。
- **小米**：超级小爱在 HyperOS 4 强化记忆、专家模式，屏幕识别订单/日程在开发。
- **传音/魅族/Nubia/StepFun**：跟进者；Nubia、StepFun 强调端侧 Agent。

开放接口是“不对称开放”：

- **App → 系统 Agent**：在打开。AppFunctions（Android 16 + Jetpack）让 App 暴露工具给获批 Agent；Gemini Connected Apps 已支持 50+ 应用；Apple App Intents 任何 App 都可接入 Siri；MCP 也被用于 Google Home 等场景。
- **系统 Agent → 第三方 Agent 的“默认入口”**：基本关闭。第三方语音助手替换侧键仅限日本（iOS 26.2，监管特例）；Android 上系统 Agent 的默认入口由 Google/OEM 控制。
- **OEM 合作**：华为 HMAF 称可与不同厂商 Agent 互通；荣耀用 MCP 架构；vivo 开放蓝心模型 API；OPPO 聚合第三方模型；三星走多 Agent 并存。合作案例已出现：三星×Perplexity、OPPO×Gemini/Perplexity/ChatGPT、Google Connected Apps、Nubia×豆包/OpenClaw、荣耀 YOYO Claw、Google Home MCP×Claude/OpenClaw。

系统 Agent 的边界还很硬：

- Gemini 屏幕自动化免费 5 次/天；AI Plus $7.99/12 次、AI Pro $19.99/20 次、Ultra $249.99/120 次；支持 40+ 应用、首发美韩、需 Nano 3+ 硬件；下单前需手动点购买；虚拟窗口碰不到手机其余部分。
- 用户反馈：9to5Google 实测“不知道是给谁用的”，指令需很精确、有时反问用哪个 App、“未经确认就接管”；OpenClaw Android App 2.2 星，评论称 buggy、无法配对；隐私提示称开启 Keep Activity 后截图会被训练过的审核员查看，官方警告勿输入登录/支付信息。

**对 AndroidAgent 的含义**：系统 Agent 会吃掉“通用问答 + 简单代替操作”的旗舰默认入口，但覆盖窄、模型绑定、订阅贵、封闭、隐私争议。第三方 Agent 的生存空间在系统 Agent 不做的地方：BYOK/多模型（Google 自家 Android Bench 2026-10：Claude Sonnet 5.5 通过率 40%、GPT-6.1 Sol 29.3%、Gemini 4 Argon 21.3%）、跨品牌/ADB（Open-AutoGLM 26.6k★，VLM+ADB，自带 Key，长链路）、隐私/本地、插件/Skills、编码/运维、可审计。**最优策略不是“再做一个语音助手”，而是“专业/极客 Agent + 双向集成 + OEM/开源分发”。**

| 维度 | AI 手机系统 Agent（Gemini/Siri/YOYO/小艺等） | AndroidAgent |
| --- | --- | --- |
| 入口 | 系统默认、语音键、锁屏/侧键 | 独立 App，侧载/企业 |
| 模型 | 厂商绑定（Gemini/Siri/自研） | BYOK 多模型，每会话可选 |
| 设备控制 | 虚拟窗口/AppFunctions，覆盖 40+ 应用，能力受厂商限制 | 无障碍/ADB（无线自配对/经典）/root，跨 App |
| 编码/工作区 | 无或弱 | 完整 fs/shell/MCP/Skills/checkpoints |
| 扩展性 | 厂商审核的 AppFunctions/Connected Apps | 进程隔离插件，可热插拔 |
| 隐私 | 云端为主，截图可能被审核 | 本地优先，但模型仍在云 |
| 价格 | 订阅/次数限制（5 次/天起） | BYOK，无中间订阅 |
| 分发 | 预装/系统入口 | 侧载/Play 开发者工具/企业 MDM |
| 适合人群 | 普通用户、旗舰机 | 极客/开发者/企业/跨品牌 |

---

## 2. 竞争矩阵

| 维度 | AndroidAgent | DSH Go / DSHBox（移植） | Operit | Mika | DroidRun/MobileRun | Open-AutoGLM | OpenClaw | Claude Code/Codex（桌面） |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 运行位置 | **手机本地** | 手机本地（PRoot/Node） | 手机本地 | 手机本地 | PC/云 + 手机被控 | PC/云 + ADB | 主机 Gateway + 手机 node | 桌面/云；手机远程 |
| 运行时 | **C23 原生，无 Node/WebView/PRoot** | Flutter/PRoot/Node 或 Kotlin+PRoot+Node | Kotlin/Compose + JNI C++ | Kotlin | Python + adb/Portal | Python + ADB | Node 24 | 原生/Rust/Node |
| 安装体积 | **18.8MB APK（双 ABI；arm64 原生库 8.7MB）** | 201MB / 118-207MB，另需 Debian/Node 层 | 404MB | 未公布 | PC 端 | PC 端 | DSH 约 1.5GB 装完（参考） | 数十至数百 MB |
| 常驻内存 | **App PSS 57MB + host/runners PSS 52MB ≈ 109MB（模拟器）** | 180-500MB | 642MB PSS（用户实测） | 未公布 | 云/PC | 云/PC | Gateway 常驻 | 数百 MB |
| 设备控制 | **无障碍 + 内置 ADB（无线调试自配对/TLS 1.3、经典 TCP+RSA AUTH、外部 adb）+ root；18 个 device_* 工具** | 部分（DSHBox 39 项手机操控） | 无障碍/Shizuku/root/虚拟屏 | 无线调试 | Portal/无障碍/ADB | ADB | 手机 node 有限 | 无 |
| 编码/工作区 | **fs/shell/MCP/skills/checkpoints** | 完整 DSH 生态 | 文件树/高亮，非完整编码 Agent | 沙箱执行，编辑弱 | 无 | 无 | 有（主机） | 强 |
| 插件隔离 | **每个宿主插件独立 runner 进程；崩溃隔离** | 同进程/PRoot | 同进程（推测） | 未隔离 | 无插件层 | 无 | 同进程/技能供应链风险 | 插件同权限，shell 沙箱可选 |
| 多会话/检查点 | **有，按会话模型档案** | 依赖 DSH | 有分支/回档 | 弱 | 任务级 | 任务级 | 有 | 有 |
| MCP | **stdio/HTTP/SSE，按工作区+会话隔离** | 完整 | 完整 | 部分 | 有（云端） | 无/有限 | 完整 | 完整 |
| 后台常驻 | **前台服务 + root 宿主 attach** | 常见被杀（issue） | 前台服务，MCP bridge 随进程死 | 隐藏屏+前台 | 云 | 云 | Gateway 常驻 | 无手机后台 |
| 分发 | 未发布/无 LICENSE；Play 可走 ADB 开发者工具定位，完整自主模式侧载/企业 | GitHub 侧载 | 侧载/约 65 万下载 | 侧载 | 云服务 | 开源+云 | 开源 | 官方商店/订阅 |

---

## 3. 项目的七个真实优势

### 3.1 原生闭环：体积、启动、内存是降维对比

实测（Emulator API 35 x86_64，Release）：

- APK 18,775,707 字节（约 18.8MB，含 arm64-v8a + x86_64 双 ABI）；arm64 原生库合计 8.7MB，按 ABI 拆分后单设备下载约 10-12MB（估算）。
- 冷启动 `am start -W`：TotalTime 2352ms。
- 空闲时 App 进程 PSS 56.8MB；宿主 `libagent_host_exec.so` + 12 个插件 runner 的 PSS 合计约 52.4MB；整机 Agent 侧合计约 109MB。
- `plugin_host` 桌面版 847KB；Android 宿主 745KB；插件 .so 0.4-1.4MB。

对比移植路线：APK 110-482MB、内存 180-500MB、DSH 装完约 1.5GB；Operit 404MB / 642MB PSS。AndroidAgent 小一个数量级。

更重要的不是数字本身，而是**没有 Node/PRoot/WebView 这一层**：没有 glibc vs bionic、没有 seccomp SIGSYS、没有 WebView 视口/IME 不同步、没有 PRoot 文件系统开销，也没有“上游一升级就坏”的兼容性维护。对手机这种生命周期敏感的环境，这是结构性优势。

### 3.2 插件级进程隔离：本地手机 Agent 里几乎没有对手

Android 上实测：1 个宿主进程 + 12 个插件 runner 进程，每个宿主插件独立 `plugin_host --plugin-runner`。其中 `agent.core` 一个进程聚合了 config/domain/workspace/prompt/session/provider/react/command/checkpoints/recall/session.runtime 等 13 个 Agent 域模块，用于降低进程数；插件边界仍是 `.so`/runner 级，崩溃隔离成立。

- 每个 runner 一块独立 memfd 共享区（host→runner 命令环、runner→host 响应环、2MiB arena）；host 的域/注册表/插件表/堆不进入共享区，插件读不到 host 状态和其他插件。
- 插件崩溃 = “已停用 + 最后错误”，不影响 host、`agent.core` 或其他进程插件；重新 enable 会拉起（`tests/test_process_plugin.c` 覆盖）。
- 注册即 effect：插件卸载时上下文注册物自动回收；运行期卸载/重载会检查活动使用、配置引用和剩余依赖。
- 插件来源做 SHA-256 + `.verified/` 私有副本防 TOCTOU；不做代码签名。

对比：Claude Code 官方说插件“以你的权限运行”；OpenClaw 技能市场出现 36.8% 有问题的审计结果和 76 个恶意技能；Operit 的 ToolPkg 与主程序同进程（推测）。**在“能读屏、能点银行 App、能跑 shell”的场景里，插件隔离不是架构洁癖，而是安全边界。**

### 3.3 设备控制不是“一种 ADB”，而是四条路径 + 手机自配对

先纠正一个容易低估的点：`tools.device` 不是只有无障碍。`plugins/builtin/device.c` 里有 `自动 / ADB / SU / 无障碍 / 本地外壳` 五种后端枚举。编码侧仍然是完整的一套：`fs_read/write/edit/multi_edit/list/search`、`shell_run`、后台 jobs、MCP、Skills、JSONL 会话、检查点/回滚/分支；设备侧则是下面这些路径叠加 18 个 `device_*` 工具。

1. **无障碍后端**：通过 `frontend.android` 的 `device.control` 接口执行点击、输入、滚动、读 UI 树、截图、启动 App、等待；不需要 ADB/root，但依赖系统无障碍服务。
2. **内置 ADB 客户端（无线调试）**：`adb_client.c` 自带最小 ADB 协议（CNXN/AUTH/OPEN/WRTE/CLSE）；`adb_pairing.c` 实现 Android 11 的 `adb pair` 协议——TLS 1.3、SPAKE2（6 位配对码 + TLS keying material）、AES-128-GCM 加密 peer info、mDNS 自动发现 `_adb-tls-pairing._tcp.local` / `_adb-tls-connect._tcp.local`，配对后走 TLS 1.3 连接。手机上打开“无线调试 → 使用配对码配对设备”，在设置页输入 6 位码即可，**不需要电脑、不需要 Shizuku、不需要 Termux**。
3. **内置 ADB 客户端（传统/经典 ADB）**：`adb_auth=classic` 时走明文 TCP + ADB RSA AUTH（默认 `127.0.0.1:5555`；2048-bit RSA key 自动生成/加载，token 签名，必要时发公钥等待手机授权），适合已经用 `adb tcpip 5555` 或 root/USB 起好 adbd 的场景。
4. **root/su 后端**：通过 `su -c` 执行 shell，适合 KernelSU/Magisk 环境。
5. （桌面）**本地 shell 后端**：`backend=shell` 时直接在本机执行，用于桌面调试。

另外还有 `adb_mode=binary` 时调用外部 `adb` 可执行文件的路径；Android 上默认优先内置客户端，没有 adb 二进制也能工作。

关键设计：Android 的 `auto` 后端**只认无障碍**，服务没开就明确报错，不会静默切到 ADB/root；用户必须在设置页显式选择 ADB 或 root。这是为了避免“以为在测无障碍，其实走了 ADB”的误判（`device.c:660-674`）。

设置页有“无线调试配对…”对话框：输入 6 位码，地址可留空自动 mDNS 发现配对端口；配对成功后保存 host/port/GUID 到无线配置，后续 `device_adb_status` 可查，`device_adb_config` 支持 `discover` 刷新连接端口、`forget` 清除配对。配对成功但连接端口没发现时，下一次切 wireless 会再试一次 mDNS，不用重新输码。

同一套 Agent 循环里，模型可以先读工作区代码，再操作手机验证，再写回文件；也可以反过来用手机上的现象驱动代码修改。

**为什么这是优势**：DroidRun/MobileRun、Open-AutoGLM、Mobile-Agent 的 ADB 都依赖 PC 端 `adb`；Operit 的设备控制依赖 Shizuku/Termux/root；Mika 依赖无线调试但主要是执行沙箱。AndroidAgent 把“配对 + 连接 + shell + UI 自动化”全部做进 App，手机可以自己配对自己的无线调试，形成**无需 PC 的自闭环**。在“只有一台手机”的场景，这是决定性差异。

安全边界：无线路径是 TLS 1.3 + 配对码派生的 SPAKE2，连接阶段 `MBEDTLS_SSL_VERIFY_NONE` 是 ADB 配对协议的常态（信任来自配对码/客户端证书，不是 CA）；经典路径是明文 TCP + RSA AUTH，建议只在 loopback 或可信网络使用。产品文案应把这两条路径的差异讲清楚。

对比：DroidRun/AutoGLM 能操作手机但没有工作区编码能力，且 ADB 依赖 PC；Claude Code/DSH 能编码但不能点手机；Operit 两者都有，但 404MB/642MB PSS、同进程、ROM 适配问题多。**“Agent 能操作它自己运行的那台手机，而且不需要第二台设备”是一个尚未被轻量产品占据的定位。**

### 3.4 Agent 工程完整度接近桌面，而不是“手机聊天壳”

- JSONL append-only 会话；流式增量落盘 + fsync；进程被杀后可恢复未落盘内容。
- 上下文压缩：按当前会话模型档案的 `context_window`，97% 触发、压到约 5%；旧消息归档，`memory_recall` 同时搜索活动会话和 archive。
- 检查点/回滚/分支：工作区 + 会话一起快照；`/checkpoint`、`/changes`、`/rollback`、`/branch`、`/switch`、fork。
- 多会话并发：`session.runtime` 每会话独立 Agent/Worker/取消；同一会话拒绝重入；不同会话/工作区可并行；每个会话独立模型档案。
- MCP 按“工作区 + 会话”隔离；Skills 按工作区；后台任务有 `job_status/job_output/job_kill`。
- 可观测性：`.agent/observability/events.jsonl` 记录文件读写、工作区事件、子进程生命周期；用量面板有首 Token、传输、缓存命中、tok/s。
- 工具授权、`ask_user` 提问、权限对话框、工作模式（自主/仅工作区/完全访问/计划/确认）。

这些能力在桌面 Agent 里是标配，在“手机本地 Agent”里仍是稀缺项；多数手机竞品只做到“聊天 + 点按 + 简单任务”。

### 3.5 跨端同核：Android 不是孤岛

- 同一套 C23 内核/插件 ABI 同时跑 Linux 桌面（`plugin_host`，847KB）和 Android（`libagent_host_exec.so`，745KB）。
- 插件是独立 `.so`，通过 `ag_plugin_v2` 描述符加载；桌面和 Android 的差异主要在 UI 前端和进程启动方式。
- 测试是白盒 harness，在 Linux 上跑 53 项 CTest；Android 侧通过 JNI IPC 复用同一套能力插件。

这意味着：插件作者可以“一次编写，手机和桌面都能跑”；项目也可以用桌面端做开发/调试/CI，再把同一套能力带到手机。对比 DSH/ZCode 移植路线，后者是“把桌面运行时塞进手机”，AndroidAgent 是“同一套原生运行时在两端编译”。

### 3.6 本地优先 / BYOK / 无订阅：方向被市场验证

- OpenClaw 394.4k★、Ollama 186.7k★、Open WebUI 158.4k★、Jan 45.7k★，说明“自带 Key、无订阅、数据不经过中间商”是真实需求。
- AndroidAgent 支持 OpenAI 兼容（含 DeepSeek）和 Anthropic Messages；多模型档案；每会话独立模型/上下文窗口；Base URL 可换；API Key 只在应用私有配置。
- 没有厂商中转层：请求直接从手机到用户选择的 Provider；对隐私敏感的用户，这比“再经过一个 Agent 云”更可接受。

**但要诚实**：项目目前没有本地 LLM 插件，模型推理仍在云端，所以“完全离线/完全本地”不成立；它省掉的是 Agent 厂商这一层，不是模型厂商这一层。

### 3.7 安全默认：比“能跑就行”的竞品更接近可审计

- 路径经 `agent/path_safety.h` 的 `解析路径`，工作区 realpath 边界；原子写。
- TLS 校验系统 CA；明文 HTTP 只允许 localhost/127.0.0.1/::1/10.0.2.2。
- 工具授权、权限对话框、`ask_user`；工作区模式只暴露只读工具 + `fs_*`，Shell/MCP fail-closed。
- 插件 SHA-256 + `.verified/` 私有副本；运行期卸载/重载有使用记录和依赖检查。
- 进程隔离使“插件 bug”不容易直接伤到宿主；这比同进程插件模型高一个安全等级。

---

## 4. 与“桌面移植”路线的逐项对比

| 维度 | AndroidAgent（原生） | DSH/ZCode/Claude Code 移植 |
| --- | --- | --- |
| 安装体积 | 18.8MB APK | 110-482MB APK；DSH 装完约 1.5GB；Claude Code proot 约 2GB |
| 冷启动 | 2.35s（模拟器） | 2-13s；ZCode 完整移植首次解压 1-2 分钟 |
| 内存 | 约 109MB（App + host + runners，模拟器） | 180-500MB；Operit 642MB PSS |
| 后台保活 | 前台服务 + root 宿主 attach；`host.lock` 单实例；force-stop 后 attach | 常见被 phantom process killer/ROM 杀；DSH Go #1008、DSHBox #80 |
| 输入法/屏幕 | 原生 View/IME/安全区；点击定位光标、中间插入 | WebView/TUI 的 Enter 发送、视口不同步、无触屏中止 |
| 设备控制 | 无障碍 + 内置 ADB 三条路径（无线自配对/经典 TCP/外部 adb）+ root；手机可自己配对无线调试 | 多数只有 shell/Termux/PC adb，不能点手机 UI |
| 插件隔离 | 每宿主插件独立 runner 进程 | 同进程/PRoot；插件与主程序同权限 |
| 生态复用 | 不能直接复用 Claude Code/DSH 插件；靠 MCP/Skills 桥 | 直接复用完整生态 |
| 维护成本 | 自有 ABI，需自己维护插件生态 | 跟随上游 Node/DSH/Claude Code 变更，上游一改就坏 |
| 适合人群 | 想要“手机原生、轻量、可后台、能操作手机”的用户 | 想要“完整桌面生态、插件全”的极客 |

**结论**：移植路线赢在生态，原生路线赢在产品体验。AndroidAgent 不应该去比“谁兼容 DSH 插件多”，而应该比“在手机上是否真的能用、能常驻、能操作手机”。

---

## 5. 市场空位与定位

### 5.1 空位

现有产品两极：

- **大而全但重**：Operit（404MB/642MB PSS，同进程，ROM 适配痛）、DSHBox/DSH Go（110-201MB + PRoot/Node，后台/IME 问题）。
- **轻但窄**：Mika（无线调试，编码/检查点弱）、opendroid（仅无障碍，无编码）、mobile-mcp（只是工具，不是 Agent）。
- **强但在外部**：DroidRun/AutoGLM/Mobile-Agent（PC/云编排，手机只是外设）。
- **强但不在手机**：Claude Code/Codex/DSH/ZCode（桌面/云，手机是遥控器）。

空位是：**Android 原生、小体积、插件隔离、按需本地推理、统一设备控制、可回滚多会话、MCP 原生** 的 Agent 宿主。

### 5.2 定位建议

- 品类名：**Android-native Agent Runtime / 手机原生 Agent 宿主**，不是“手机 IDE”，也不是“AI 聊天助手”。
- 一句话：**“不是把桌面 IDE 塞进手机，而是把 Agent 宿主做成手机的一部分。”**
- 三个支点：
  1. **轻**：18.8MB、无 Node/PRoot/WebView、2.35s 冷启动。
  2. **隔离**：每个宿主插件独立进程，崩溃不拖垮宿主。
  3. **能操作手机，而且不需要第二台设备**：编码 + 18 个设备工具；无障碍、内置 ADB（无线自配对/经典 TCP/外部 adb）、root 四条路径，手机可以自己配对自己的无线调试。
- 目标人群排序：
  1. 极客/开发者（侧载、BYOK、自己写插件）。
  2. Android 自动化重度用户（Tasker/MacroDroid/Auto.js 迁移）。
  3. 企业设备自动化/QA/设备农场（MDM、私有分发）。
  4. OEM/ROM 合作（长期，把 Agent 宿主预装进系统）。
- **把 AI 手机当渠道和集成对象，而不是默认助手竞争者**：对外用 AppFunctions / App Intents / MCP 把手机能力暴露给 Gemini/Siri/YOYO，对内调用系统 Agent/Connected Apps；优先做跨品牌、BYOK、可编程、能操作手机的极客/企业 Agent，而不是再做一个语音助手。

### 5.3 市场大小的粗略框架

- **TAM**：AI 编码/Agent 工具，数百亿美元级；但已被 Claude Code、Cursor、Codex 等占据，正面竞争无胜算。
- **SAM**：Android 上的本地 Agent/自动化用户。可参考：Operit 约 65 万下载、9.5k★；DSH Go 18 天 19.9k★；MacroDroid 30M+ 下载；Tasker 付费买断。这是“千万级下载、十万级活跃、万级付费”量级的细分。
- **SOM**：开源侧载 + 企业 PoC。短期现实目标不是百万用户，而是“1 万个愿意折腾的极客 + 10 个企业试点”。

### 5.4 商业化路径

| 路径 | 可行性 | 说明 |
| --- | --- | --- |
| 开源核心 + 付费插件/支持 | 高 | 参考 OpenClaw 无付费层但生态大；可用“认证插件/企业支持”变现 |
| 企业 MDM/设备农场 | 高 | 参考 Mobilerun $20/$99、Mobile Next $29/$299、无影 ¥119/月；B 端为可靠性和审计付费 |
| 嵌入式 SDK | 中 | 把宿主 + 插件 ABI 卖给需要“App 内 Agent”的厂商 |
| 云中转/远程控制 | 中 | 手机关机/离线时的 relay；但要避免破坏“本地优先”叙事 |
| C 端订阅 | 低 | 同类产品免费/买断为主，$20+/月接受度低 |

---

## 6. 风险与短板（必须诚实）

### 6.1 Google Play 政策：无障碍是硬禁，ADB/无线调试是灰区

**无障碍：明确禁止自主 Agent。** Google Play《Use of the AccessibilityService API》规定：只有以辅助残障为唯一目的的应用才能声明 `isAccessibilityTool`；“任何使应用能够自主发起、规划、执行动作或决策的无障碍 API 用法都被严格禁止”，只允许“如果 X 就执行 Y”的确定性规则脚本；助手、自动化工具被点名不属于无障碍工具。2026-04 有开发者公开案例：Sova AI 因用无障碍做“universal automation”被 Play 拒绝，改为官网发 APK。这条路线没有解释空间，**以自主 Agent 为核心卖点的版本不能走公开 Play**。

**ADB / 无线调试：没有明文禁止，且有在架先例。** Google Play 的 Device and Network Abuse 条款没有出现 ADB、wireless debugging、developer options、root、automation 这些词；它禁的是“interfere with, disrupt, damage, or access in an unauthorized manner ... other apps”“circumvent security protections”“circumvent Android sandbox protections to derive user activity”。截至 2026-11-12，Play 上仍在架的同链路应用包括：

| 应用 | 能力 | Play 状态（2026-11-12） |
| --- | --- | --- |
| LADB | 本机 ADB shell，用户手动开无线调试并输配对码 | 在架，50K+，$2.99，2026-07-26 更新 |
| Shizuku | 把 ADB/root 权限借给其他 App | 在架，10M+，2026-09-04 更新 |
| aShell | 依赖 Shizuku 执行 ADB 命令 | 在架，10K+，$0.99，2026-11-01 更新 |
| Tasker + ADB Shell 插件 | ADB shell、模拟输入 | 在架，1M+ / 100K+ |
| MacroDroid | ADB shell 动作 | 在架，10M+ |
| App Ops | 需 root 或 adb 的系统设置管理 | 在架，1M+ |
| Root Explorer / Franco Kernel Manager | root 文件管理/内核管理 | 在架 |

所以，“用 ADB/无线调试”本身不是 Play 的禁项。**用户手动开启开发者选项、无线调试、输入 6 位配对码、显式授权**，这套流程与 LADB/Shizuku 一致，是现实可行的上架形态。

**但 ADB 不是免死金牌。** Play 禁的是行为，不是通道；用 ADB 做“AI 自主规划并操作其他 App”，仍可能被归入以下条款：

- **Device and Network Abuse**：未经授权干扰/访问其他 App、绕过安全保护、绕过 Android 沙箱获取用户活动。Agent 读屏、点按、代填、代下单，若被判定为“未经授权的干扰”或违反目标 App 的 ToS，仍可被拒/下架。
- **User Data**：屏幕内容、UI 树、输入内容属于用户数据；读屏/上传云模型需要 prominent disclosure、明确同意、隐私政策，不能默认全量上传。
- **Deceptive Behavior**：修改设备设置（开发者选项、无线调试）必须知情、同意、可逆；不能隐藏自动化行为。
- **Malware / Mobile Unwanted Software**：隐蔽的远程 shell、后台自主操作、无法关闭的控制通道是高危特征；必须有常驻通知、可见开关、审计日志。
- **Payments / Financial Services**：代下单、支付、银行类操作会触发额外政策；默认应禁用或强制人工确认。
- **第三方 App 的 ToS**：Device and Network Abuse 明确把“违反第三方服务条款”列为违规；自动化微信、银行、打车、抢购等场景风险最高。

**平台层面的限制也在收紧。** 无线调试必须由用户在开发者选项里手动开启，普通 App 不能自己打开（需要 `WRITE_SECURE_SETTINGS` 或 root/Shizuku）；传统 `adb tcpip 5555` 也需要 PC/USB 或 root 先起 adbd。2026-07 有公开讨论称，因 CVE-2026-0073（无线调试认证绕过），ADB 维护者考虑把 on-device adbd 只绑定 `wlan0`、限制 loopback；如果落地，LADB/Shizuku/本项目的“手机自配对”都会受影响（截至 2026-11-12 未落地，但需要持续关注）。

**结论**：无障碍自主 Agent = 公开 Play 的硬禁；ADB/无线调试 = 可以上架，但“自主操作其他 App”仍是灰区，取决于行为、披露、目标 App 和审核判断。最稳的分发组合是：

- 公开 Play：定位“用户主动授权的开发者工具/设备自动化工具”，默认 ADB，显式配对、披露、同意、审计、kill switch；不做隐蔽自主操作，不默认碰金融/支付/社交。
- 侧载 / F-Droid / Obtainium：保留完整自主 Agent 和 root/无障碍能力。
- 企业：Android Enterprise + managed Google Play 私有应用 + MDM；私有应用自动批准给 EMM，自托管私有应用只上传元数据、不传 APK，MDM 可直接下发 APK，政策风险最低，但仍受 DDA/合同法/客户合规约束。

> 注：Google 官方政策页在本环境直连超时，以上 Play 状态与条款要点来自 2026-11-12 的公开检索结果；上架前建议逐条复核官方原文。

另外，Google 的开发者验证从 2026-09-30 起在巴西、印尼、新加坡、泰国对未验证应用生效，2027 年全球推行；侧载本身也在收紧。

### 6.2 权限与 ROM 碎片化

- 无障碍服务被 ColorOS/MIUI/Flyme 等 ROM 限制或杀后台；Shizuku 重启后要重开；root 破坏 Play Integrity，银行/支付 App 可能拒绝。
- Android 12+ phantom process killer 会杀过多子进程；13 个进程在低 RAM 设备上可能被整体回收。
- Android 15/16/17 对前台服务类型、后台配额、内存上限、ContentCapture 的限制越来越严；常驻 Agent 需要持续适配。

### 6.3 没有本地 LLM，隐私/离线故事不完整

- 当前只有 OpenAI 兼容和 Anthropic Provider；模型推理在云端。
- 竞品 Operit 支持 MNN/GGUF 本地模型，DSH Mobile/PocketStrike 也有端侧推理；如果用户要“完全离线”，AndroidAgent 目前答不上来。
- 好消息是架构适合加：一个 `provider.local` 插件即可接 llama.cpp/MNN，不影响内核。

### 6.4 生态复用与插件市场缺失

- 不能直接复用 Claude Code/DSH 的插件；只能靠 MCP/Skills 桥接。
- 没有插件市场、没有 bundle 级安装/卸载、没有插件签名（只有 SHA-256）；第三方插件生态尚未形成。
- 对“想要完整 DSH 生态”的用户，移植路线仍有吸引力。

### 6.5 成熟度与市场存在感

- 当前版本 0.5.2（versionCode 64，minSdk 28，targetSdk 35）；工作区不是 git 仓库、无 LICENSE、无公开 Release、无 star/用户数据。
- 53 项 CTest 是工程可信度的证据，但不是市场可信度；没有真机续航/发热/长期稳定性公开数据。
- 单平台（Android + Linux 桌面），没有 iOS；对“全平台”用户是缺口。

### 6.6 安全边界仍不完整

- 进程隔离保护的是“插件 bug/恶意插件不伤宿主”，不保护“模型被屏幕内容提示注入后主动点银行 App/跑 shell”。
- Android 没有可用的 OS 沙箱；`workspace` 模式只能 fail-closed（隐藏 Shell/MCP），不能“允许 Shell 但限制写入”。
- 经典 ADB 路径是明文 TCP + RSA AUTH，建议只在 loopback 或可信网络使用；无线路径虽然是 TLS 1.3，但 `VERIFY_NONE` 意味着信任完全来自配对码和客户端证书，配对码泄露或社会工程诱导仍有风险，产品里需要明确提示。
- root 宿主模式放大爆炸半径；插件 SHA-256 不是签名，不能证明作者身份。
- 需要补：插件签名、每插件权限清单、敏感 App 二次确认、屏幕内容注入防护、审计日志。

### 6.7 系统级 Agent 的默认入口挤压

AI 手机的系统 Agent 正在成为默认入口：Gemini、Siri、YOYO、小艺、小布、超级小爱都预装或系统级。它们会吃掉“通用问答 + 简单代替操作”的大部分普通用户需求，而且 Google/OEM 控制默认入口，第三方 Agent 很难成为默认。AndroidAgent 的应对不是正面竞争，而是做系统 Agent 不做的事（跨品牌、BYOK、编码、ADB/root、插件、可审计），并通过 AppFunctions/App Intents/MCP 双向集成；否则会被“预装 + 免费额度 + 系统权限”挤压。

---

## 7. 建议：把技术优势变成市场优势

1. **先量化，再宣传**：在 2-3 台真机上公开冷启动、空闲 PSS、每小时耗电、首 Token、插件 RSS、APK 体积；现在的 2.35s/109MB 是模拟器数据，真机数据才有说服力。
2. **尽快公开可安装版本**：选 LICENSE（Apache-2.0/MIT 有利于生态）、GitHub Releases、Obtainium/F-Droid 描述、安装/权限说明；没有公开版本，市场调研只能停留在“潜力”。如果上 Play，按 LADB/Shizuku 的“用户主动授权开发者工具”定位；完整自主 Agent 走侧载/企业。
3. **做 MCP/Skills 兼容桥**：让 DSH/Claude Code 的 SKILL.md 和 MCP server 能直接导入；同时把手机能力暴露成 MCP server，让桌面 Agent 也能调用这台手机。
4. **补本地模型插件**：`provider.local` 接 llama.cpp/MNN，完成“离线/隐私”闭环；端侧 1B-4B 做意图/路由，云模型做难任务。
5. **安全产品化**：插件签名 + 权限清单 + 敏感操作二次确认 + 审计日志；把“进程隔离”做成可验证的卖点，而不是架构文档里的名词。
6. **企业先行**：用 MDM/设备农场/QA 场景做 3-5 个 PoC；B 端对“本地、可审计、可后台、能操作手机”的付费意愿远高于 C 端。
7. **双向集成 AI 手机**：对外用 AppFunctions/App Intents 把手机能力暴露给系统 Agent，用 MCP 把系统 Agent/Connected Apps 接进来；不要和默认助手正面竞争。
8. **定位文案**：
   - “19MB，不是 1.5GB。”
   - “原生，不是 PRoot；进程隔离，不是同一进程。”
   - “能写代码，也能操作手机本身。”
   - “你的手机，你的 Key，你的 Agent。”

---

## 8. 结论

**技术优势是真实的，而且很稀缺**：AndroidAgent 是目前少数同时做到“手机原生、小体积、进程隔离、完整 Agent 工程、设备控制（含无需 PC 的无线调试自配对）”的项目。它不需要和 Claude Code/Cursor 比模型和生态，也不需要和 DroidRun/AutoGLM 比云真机规模；它的优势是“在手机上本地、长期、安全地运行一个能操作手机的 Agent”。

**市场优势还没有形成**：没有公开版本、没有许可证、没有用户、没有真机基准；Google Play 把无障碍自主 Agent 挡在门外，ADB 路线可以上架但“自主操作其他 App”仍在灰区。它现在的状态是“技术验证完成度很高，商业验证为零”。

**最大的宏观变量是 AI 手机**：IDC/Counterpoint 预计 2027-2028 年 AI 手机占新机一半到七成，系统 Agent 成为默认入口。它会把“通用问答 + 简单代替操作”变成免费预装能力，但覆盖窄、模型绑定、订阅贵、隐私争议；第三方 Agent 的空间在跨品牌、BYOK、可编程、设备控制和可审计。把 AI 手机当渠道/集成对象，而不是正面竞争对手。

**窗口是存在的**：DSH Go 用 18 天 19,963★ 证明“手机跑完整 harness”有强需求，但 730 个 issue 证明移植路线很痛；Operit 用 65 万下载证明“本地 Android Agent”有用户，但 404MB/642MB PSS 和同进程架构留下了“轻量 + 隔离”的空位。谁先补齐“轻量 + 隔离 + 设备控制 + 可发布”，谁就能定义“Android 原生 Agent 宿主”这个品类。

---

## 9. 主要来源

### 本项目实测

- `app/build/outputs/apk/release/app-release.apk`：18,775,707 字节；`unzip -l` 显示 arm64-v8a/x86_64 各 14 个 .so，arm64 原生库合计 8.7MB。
- Android Emulator API 35 x86_64：`am start -W` COLD TotalTime 2352ms；`dumpsys meminfo` App PSS 56,837KB；`libagent_host_exec.so` + 12 个 `plugin_host --plugin-runner` PSS 合计约 52.4MB；RSS 合计 49.1MB。
- `build-verify`：`ctest -N` 注册 53 项测试。
- 代码量：项目 C/H 约 60,847 行 + 通用插件宿主 14,017 行；Java 13,262 行。
- 设备控制实现：`device.c` 4,201 行、`adb_client.c` 514 行、`adb_pairing.c` 932 行、`adb_tls.c` 420 行、`adb_key.c` 322 行；内置 ADB 协议、Android 11 无线调试配对（TLS 1.3 / SPAKE2 / AES-128-GCM / mDNS）、经典 TCP + RSA AUTH、su、无障碍。
- 版本：`dumpsys package dev.androidagent` versionName 0.5.2 / versionCode 64 / minSdk 28 / targetSdk 35。

### 桌面编码 Agent

- Claude Code: https://claude.com/product/claude-code ；https://claude.com/pricing ；https://code.claude.com/docs/en/plugins ；https://code.claude.com/docs/en/hooks ；https://code.claude.com/docs/en/sandboxing
- Codex: https://github.com/openai/codex
- Gemini CLI: https://github.com/google-gemini/gemini-cli
- Cursor: https://cursor.com ；https://cursor.com/pricing ；https://cursor.com/mobile
- OpenCode: https://opencode.ai ；https://github.com/sst/opencode
- Cline: https://cline.bot ；https://github.com/cline/cline
- Aider: https://aider.chat
- DSH: https://www.deepseek.com/harness/en/ ；https://news.ycombinator.com/item?id=49285244
- ZCode: https://github.com/zai-org/ZCode ；https://zcode.z.ai/en

### 桌面 Agent 手机移植

- DSHBox: https://github.com/WSK-build/DSHBox ；https://wsk-build.github.io/DSHBox/ ；issues #54/#78/#80/#83
- DSH Go: https://github.com/ccch1mneyyy/dsh-Go ；https://go.dshtui.com/download ；issue #1008
- DSH-Android: https://github.com/jackwener/DSH-Android
- DSH Mobile: https://github.com/Soodok/Deepseek-Harness-Local-Android
- zcode-android: https://github.com/hbgdjb/zcode-android ；https://github.com/SeaNaxxx/ZCode-Android
- claude-code-android: https://github.com/ferrumclaudepilgrim/claude-code-android ；upstream #50270
- opencode-termux: https://github.com/guysoft/opencode-termux ；issue #49
- Gemini CLI Android issues: #21836 / #26331 / #18087
- Cursor Mobile: https://techcrunch.com/2026/06/29/cursor-now-has-a-mobile-app-for-guiding-your-coding-agent-on-the-go/
- Termux phantom killer: https://github.com/termux/termux-app/issues/4388

### 手机 Agent / 设备控制

- Operit: https://github.com/AAswordman/Operit ；v1.12.2 release ；issues #1435/#1436 等
- Mika: https://github.com/wangzan101/Mika
- DSHBox / opendroid / OpenGUI: https://github.com/WSK-build/DSHBox ；https://github.com/JMAN730/opendroid ；https://github.com/Core-Mate/OpenGUI
- DroidRun/MobileRun: https://github.com/droidrun/mobilerun ；https://mobilerun.ai/pricing ；https://mobilerun.ai/benchmark
- Open-AutoGLM: https://github.com/zai-org/Open-AutoGLM
- Mobile-Agent: https://github.com/X-PLUG/MobileAgent ；arXiv 2508.15144
- mobile-mcp: https://github.com/mobile-next/mobile-mcp
- AutoGLM: https://autoglm.z.ai/blog
- 无影 Agentic Mobile: https://help.aliyun.com/zh/ecp/jvs-mobile-billing-instructions

### AI 手机 / 系统 Agent

- IDC GenAI 手机预测（2024-07-30）: https://www.idc.com/resource-center/press-releases/worldwide-generative-ai-smartphone-shipments-forecast-to-reach-70-of-the-market-by-2028-with-more-than-360-growth-in-2024-according-to-idc/
- IDC 2025 手机预测（2025-08-27）: https://www.idc.com/resource-center/press-releases/worldwide-smartphone-market-forecast-to-grow-1-in-2025-driven-by-accelerated-3-9-ios-growth-according-to-idc/
- Counterpoint 2027 预测（Gizmochina 转引，2026-06-25）: https://www.gizmochina.com/2026/06/25/counterpoint-over-50-of-smartphones-in-2027-will-include-advanced-ai/
- IDC 2026 市场下滑（2026-05-26）: https://www.idc.com/resource-center/blog/worldwide-smartphone-market-to-decline-13-9-in-2026-as-memory-crisis-and-us-iran-war-constrain-growth/
- IDC GenAI 手机定义: https://www.idc.com/resource-center/definitions/what-are-genai-smartphones-and-ai-pcs/
- Counterpoint “Agent Phone”（Gizmochina 转引，2026-07-09）: https://www.gizmochina.com/2026/07/09/ai-phone-evolving-into-agent-phone-counterpoint/
- Android AppFunctions + Gemini（9to5Google，2026-02-25）: https://9to5google.com/2026/02/25/android-appfunctions-gemini/
- Gemini 手机自动化（9to5Google，2026-02-25）: https://9to5google.com/2026/02/25/gemini-automation-android/
- Gemini 屏幕自动化限额（9to5Google，2026-03-13）: https://9to5google.com/2026/03/13/gemini-screen-automation-limits/
- Gemini 任务自动化扩展到三星（9to5Google，2026-07-22）: https://9to5google.com/2026/07/22/gemini-task-automation-samsung/
- Gemini Intelligence 实测（9to5Google，2026-07-23）: https://9to5google.com/2026/07/23/i-briefly-tried-gemini-intelligence-and-im-still-not-sure-who-its-for/
- Gemini 屏幕自动化隐私（9to5Google，2026-02-03）: https://9to5google.com/2026/02/03/gemini-screen-automation-insight/
- Apple Siri AI（MacRumors，2026-11-03）: https://www.macrumors.com/2026/11/03/ios-27-3-siri-ai/
- Apple 日本第三方语音助手（MacRumors，2025-11-17）: https://www.macrumors.com/2025/11/17/ios-26-2-iphone-users-japan-siri/
- Gemini 驱动 Apple Siri（9to5Google，2026-01-12）: https://9to5google.com/2026/01/12/gemini-will-officially-power-apples-ai-enhanced-siri-starting-later-this-year/
- 三星 × Perplexity（9to5Google，2026-02-22）: https://9to5google.com/2026/02/22/samsung-galaxy-s26-perplexity-integration/
- 三星 Bixby 重启（9to5Google，2026-02-19）: https://9to5google.com/2026/02/19/samsung-bixby-reboot/
- 三星 Galaxy AI 付费计划（9to5Google，2026-11-09）: https://9to5google.com/2026/11/09/samsung-galaxy-ai-paid-plan-leak/
- OPPO ColorOS 16 / AI Mind Pilot（Gizmochina，2026-07-01）: https://www.gizmochina.com/2026/07/01/oppo-reno-16-ai-features-coloros-16/
- 华为小艺: https://consumer.huawei.com/cn/mobileservices/celia/
- 荣耀 MagicOS 10（Gizmochina，2025-10-16）: https://www.gizmochina.com/2025/10/16/honor-magicos-10-based-android-16-launched/
- 荣耀 YOYO Claw: https://www.honor.com/cn/tech/yoyo-claw/
- vivo 蓝心小V FAQ: https://www.vivo.com.cn/service/questions/all?categoryId=170&questionId=2194
- 小米超级小爱: https://xiaoai.mi.com/
- Gemini Connected Apps（9to5Google，2026-10-28）: https://9to5google.com/2026/10/28/gemini-google-connected-apps-platform/
- Google Home MCP（9to5Google，2026-09-16）: https://9to5google.com/2026/09/16/google-home-mcp/
- OpenClaw Android App 评价（9to5Google，2026-06-29）: https://9to5google.com/2026/06/29/openclaw-app-android-ios/
- Android Bench 排名（9to5Google，2026-10-26）: https://9to5google.com/2026/10/26/android-bench-rankings-gemini-4-argon/
- Nubia AI Agent 手机（Gizmochina，2026-07-19）: https://www.gizmochina.com/2026/07/19/nubia-announces-ai-agent-smartphone-with-on-device-ai-processing/
- Nubia 原生 OpenClaw（Gizmochina，2026-03-15）: https://www.gizmochina.com/2026/03/15/nubia-z80-ultra-becomes-first-smartphone-with-native-openclaw-ai-integration/
- vivo 蓝心开放平台: https://developers.vivo.com/product/ai/bluelm

### 本地优先 / 安全 / 政策

- OpenClaw: https://openclaw.ai/blog/introducing-openclaw ；https://docs.openclaw.ai/ ；https://github.com/openclaw/openclaw
- OpenClaw CVE: https://nvd.nist.gov/vuln/detail/CVE-2026-33579
- Snyk 技能审计: https://snyk.io/blog/toxicskills-malicious-ai-agent-skills-clawhub/
- MCP/AAIF: https://blog.modelcontextprotocol.io/posts/2025-12-09-mcp-joins-agentic-ai-foundation
- Agent Skills: https://claude.com/blog/skills ；https://aaif.io/blog/agent-skills-sharing-team-expertise-across-ai-agents
- A2A: https://aaif.io/blog/a2a-joins-aaif
- Google Play AccessibilityService 政策: https://support.google.com/googleplay/android-developer/answer/10964491
- Google Play AI 内容政策: https://support.google.com/googleplay/android-developer/answer/13985936
- Google Play Device and Network Abuse: https://support.google.com/googleplay/android-developer/answer/9888379
- 开发者验证: https://developer.android.com/developer-verification
- Android 15 行为变更: https://developer.android.com/about/versions/15/behavior-changes-15
- Android 16 行为变更: https://developer.android.com/about/versions/16/behavior-changes-all
- Android 17 行为变更: https://developer.android.com/about/versions/17/behavior-changes-all
- Play Integrity: https://developer.android.com/google/play/integrity/verdicts
- KernelSU: https://kernelsu.org/guide/what-is-kernelsu.html
- Shizuku: https://shizuku.rikka.app/guide/setup.html
- Android Enterprise: https://developer.android.com/work/guide

### 自动化工具链

- Appium: https://github.com/appium/appium
- scrcpy: https://github.com/Genymobile/scrcpy
- Maestro: https://github.com/mobile-dev-inc/Maestro
- uiautomator2: https://github.com/openatx/uiautomator2
- AutoJs6: https://github.com/SuperMonster003/AutoJs6
- MacroDroid: https://www.macrodroid.com/
- Tasker: https://tasker.joaoapps.com/
- 自动化测试市场: https://www.mordorintelligence.com/industry-reports/automation-testing-market
- 移动应用测试市场: https://www.marketresearchintellect.com/product/global-mobile-application-testing-market-size-and-forecast/

---

> 注：竞品的 star 数、下载量、价格、内存数据均为 2026-11-12 公开页面/厂商口径，可能随版本变化；本项目内存/启动数据来自模拟器，真机需重新测量后再对外引用。
