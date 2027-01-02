# AndroidAgent

用 **C23** 实现的 Android 编码/自动化 Agent，设计借鉴 DSH：**微内核 + 一切能力皆插件**。

- 通用插件宿主是独立闭源项目，本仓库只消费 `third_party/plugin_host/` 里的预编译 SDK、宿主二进制和头文件；本仓库只有 Agent 域、能力插件、UI、Android 前端和 App。
- 宿主只负责进程插件 ID、依赖/提供/平替、生命周期、配置、使用记录和最小调度；工具、Provider、Session、循环、Prompt 全部由插件提供。
- 能力插件都是独立 `.so`，由宿主派生的 `plugin_host --plugin-runner` 加载；App 进程本身不加载能力插件。外部构建只需要本仓库和 `third_party/plugin_host/` 预编译产物。

## 架构

```text
Android 原生 Java UI ──JNI/IPC──┐
Linux SDL3 UI ──────────────────┤
                                ▼
                         plugin_host（微内核）
                 插件注册表 / 依赖 / 钩子 / 配置 / 调度
                                │
   ┌──────────┬──────────┬──────┴──────┬──────────┐
 agent.core  tools.*   provider.*   session.*   frontend.android
```

Agent 域（工具、Provider、Session、循环、Prompt、命令）注册在 `agent.core` 聚合的 `agent.domain` 里；跨插件能力通过 `agent.core` 依赖边和接口表访问。入口/主循环在预编译宿主 `plugin_host` 里。

## 能力

| 类别 | 组成 |
| --- | --- |
| Agent | `agent.domain`、`agent.config`、`agent.react`、`prompt.default` |
| Provider | `provider.openai`（OpenAI 兼容/DeepSeek）、`provider.anthropic` |
| 工具 | `tools.fs`、`tools.shell`、`tools.time`、`tools.ask_user`、`tools.device`、`tools.browser`、`tools.pkg`、`jobs` |
| Session | `session.jsonl`、`session.runtime`（每会话独立 Agent/线程/取消） |
| 上下文 | 自动压缩、`context.recall` 回忆、用量统计 |
| 工作区 | `workspace`、`checkpoints`（快照/回滚/分支）、`observe`（文件事件） |
| 扩展 | `skills`、`mcp`（每工作区+会话）、`command.core` |
| 设备 | `device.sense`（触摸/键鼠/窗口/通知/声音）、`device.access`（权限聚合） |
| UI | Android `frontend.android`（17 个 UI 组件）；Linux SDL3 + `ui_plugin_v1` |

主要特性：

- OpenAI 兼容 / Anthropic Messages 流式 Provider，支持 tool calls、reasoning、多模态附件。
- 工具授权、`ask_user` 单选/多选提问、后台任务（`background=true` + `job_*`）、取消与重试。
- 多工作区、多会话并发；JSONL 会话持久化、自动压缩、`/fork`、检查点回滚、命名分支。
- 工作模式：自主 / 仅修改工作区 / 完全访问 / 计划 / 确认。
- 文件 diff：结构化增删统计、行内高亮、本轮修改汇总。
- Android 原生 UI：聊天、Markdown（表格/任务列表/代码块，表格可跨格选中复制）、运行轨迹、后台任务、感知、会话、设置。
- 插件运行期启用/停用/卸载/重载；进程插件 SHA-256 校验 + `.verified/` 私有副本防 TOCTOU。
- 工作区热切换、UI slot 热替换、字体热替换。
- 内置安卓操作资料库（`skills/安卓操作手册.md` + 各品牌分册），随 APK 复制到全局技能目录，模型用 `skill_list` / `skill_read` 按需读取。
- 普通 App 系统能力：`device_system` 直接调音量、新增闹钟/计时器、读写日历日程（日历首次授权一次），不需要 root/ADB，也不需要打开界面。

## 界面

Android 是 **App 前端进程 + 宿主子进程**：`NativeAgentActivity` 只保留槽位和 JNI 启动壳，`frontend.android` 提供 17 个 UI 组件目录，`AndroidUiHost` 只按目录实例化 Java 渲染器；Agent 能力全部在 `libagent_host_exec.so` 子进程里。Linux 桌面使用 SDL3；Android 构建不包含 SDL。

| 聊天 | 设置 | 模型菜单 |
| --- | --- | --- |
| ![chat](docs/screenshots/native-chat.png) | ![settings](docs/screenshots/native-settings.png) | ![model](docs/screenshots/native-model-menu.png) |

## 构建

```sh
source scripts/env.sh
./scripts/test.sh
./scripts/build-desktop.sh
./scripts/build-android.sh debug
./scripts/build-android.sh release
```

- Debug APK：`app/build/outputs/apk/debug/app-debug.apk`
- Release APK：`app/build/outputs/apk/release/app-release.apk`（项目内 debug keystore 签名，正式发布请替换）
- 预编译宿主默认在 `third_party/plugin_host/`；其他位置传 `-DPLUGIN_HOST_DIR=<路径>`。
- JDK/Gradle/NDK/CMake/SDK/模拟器都在 `.toolchains/`，`scripts/env.sh` 会设置好。

### 调试设备

默认调试真机是 `PGZ110`（Android 15），通过 Tailscale `100.88.189.89:5555` 连接。连接、root adbd、安装和排障见 [docs/testing-device.md](docs/testing-device.md)；所有 adb 命令显式带 `-s 100.88.189.89:5555`。

模拟器 `./scripts/run-emulator.sh`；mock Provider `./scripts/run-mock.sh`。

## 配置

Android 配置：`/data/data/dev.androidagent/files/config.json`；默认工作区：`/data/data/dev.androidagent/files/workspace`。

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

- `provider`：`openai`（OpenAI 兼容/DeepSeek）或 `anthropic`。
- `work_mode`：`auto` / `workspace` / `full` / `plan` / `confirm`。
- `reasoning_effort` 按模型能力取值，每个模型档案独立保存。
- `profiles` / `current_profile`：多模型档案；每个会话在 `.model.json` 保存自己的档案和思考强度。
- `context_window`：每个档案独立；`0` 表示不自动压缩；支持 `128k`、`1M` 写法。
- 插件启停写在宿主 `--config` 的 `plugins[]` / `disabled_plugins[]`；`ui.android.*` 不是插件。
- 明文 HTTP 只允许 localhost/127.0.0.1/::1/10.0.2.2，其余必须 HTTPS 并校验系统 CA。

配置读写统一走 `agent.config` 接口，开发约定见 [AGENTS.md](AGENTS.md)。

## 设备端工具链

不把工具链打进 APK，设备侧工具只装一份，位置是 App 级共享目录（Android：`<filesDir>/toolchain`，桌面：`$XDG_DATA_HOME/androidagent/toolchain`），由 `tools.pkg` 管理：

- `net_fetch`：HTTP(S) 下载、跟随重定向、SHA-256 校验、大小上限；也支持 `file://`/本地路径。
- `pkg`：yay/pacman 风格命令，例如 `pkg -Sy --repo <url>`、`pkg -Ss python`、`pkg -Si python`、`pkg -S busybox git python`、`pkg -Q`、`pkg -Ql busybox`、`pkg -R busybox`、`pkg -Syu`、`pkg -Sc`。它只解析我们的 `repo.json` 和自包含 `.tar.gz`，不直接读取 `.deb`。
- 包转换工具：`scripts/build-toolchain-bundles.py` 从 Termux 仓库解析依赖闭包，把每个 `.deb` 各自转换成我们的 `.tar.gz`，并在 `repo.json` 写入我们的 `deps` 边。例如 `python3 scripts/build-toolchain-bundles.py --package jq --package tree --output /tmp/aa-repo`，然后 `pkg -Sy --repo file:///tmp/aa-repo/repo.json`；`jq` 和 `oniguruma` 是独立包，可单独安装/升级/卸载。上传后把 `--base-url` 指到 CDN/Gitee 即可。
- 预转换常用工具：busybox、git、python、python-pip、bash、coreutils、curl、jq、less、nano、openssh、tree 及其依赖包；都来自 Termux aarch64 包，安装到共享 `<toolchain>/usr`。旧 bundle 与拆分包同名同版本，`-Syu` 不会自动迁移，需要 `pkg -S <name>` 强制重装一次。
- `gcc` 16.2.0：真正的 GCC C 编译器（Android bionic 动态宿主版，非 Clang wrapper），包含 `cc1`、binutils 和 bionic sysroot；`pkg -S gcc` 后可直接 `gcc hello.c -o hello`。当前只启用 C，暂不支持 C++，也不是静态版。
- `gcc-mingw64` / `gcc-mingw32`：同样在 Android 上运行的 GCC 16.2.0，target 分别是 `x86_64-w64-mingw32` / `i686-w64-mingw32`，安装后命令为 `x86_64-w64-mingw32-gcc` / `i686-w64-mingw32-gcc`，可以直接生成 Windows `.exe`，可与 Android 的 `gcc` 共存。
- `gcc-linux64` / `gcc-linux32` / `gcc-linux-arm64` / `gcc-linux-armhf`：Linux 交叉 GCC 16.2.0，target 为 `x86_64-linux-gnu` / `i686-linux-gnu` / `aarch64-linux-gnu` / `arm-linux-gnueabihf`。每个包自带目标 binutils、glibc sysroot 和同版本 libgcc/CRT，安装后使用 `x86_64-linux-gnu-gcc`、`i686-linux-gnu-gcc`、`aarch64-linux-gnu-gcc`、`arm-linux-gnueabihf-gcc` 生成对应架构的 Linux ELF，可与 Android `gcc`、MinGW 包同时安装。
- `proot` 5.1.107：从 Termux 转换的 proot（依赖 `libtalloc`、`libandroid-shmem`），不需要 root；包内已设置 `PROOT_LOADER` 和私有 `PROOT_TMP_DIR`，可直接运行 aarch64 Linux rootfs。PROOT 不做 CPU 模拟，x86_64 Linux 程序仍需 qemu 或桌面环境。
- 默认索引（已写入插件 `repo_url`，`pkg -Sy` 即可）：`https://gitee.com/eeeeei/androidagent-toolchain/raw/master/repo.json`；Gitee Release `toolchain-v2` 提供 59 个包的直链（`toolchain-v1` 保留旧的 11 个 bundle）。早期 bundle 的蓝奏云镜像仍在 `https://wwbqu.lanzoum.com/b004jxqwub`（密码 `arck`），拆分包目前直接走 Gitee。
- Android 上用 `LD_PRELOAD` 执行垫片（`platform/android/exec_shim.c`）接管工具链和 workspace 内的 `exec*`/`posix_spawn*`：ELF 交给 `/system/bin/linker64`，脚本按 shebang 解释，git helper、pip 子进程、编译产物和 venv 都能启动。不需要 root、ADB 或修改 targetSdk。
- 安装前强制校验 `sha256`；解包前拒绝绝对路径、绝对链接和逃出包根的 `..`；转换工具在打包时已把 Termux 绝对符号链接改写成相对链接。`arch` 支持 `arm64-v8a`/`x86_64`/`armeabi-v7a`/`x86`/`any`。
- 仓库索引 `repo.json` 和用法见 [docs/plugins.md](docs/plugins.md#toolspkg设备端工具链)。
- `make` 暂未打包；GCC 16.2.0 已提供。

## 文档

- [核心设计](docs/design.md)
- [GCC 16.2.0 Android 宿主构建记录](docs/gcc-android.md)
- [DSH 对照与迁移](docs/dsh-alignment.md)
- [运行架构](docs/architecture.md)
- [插件开发](docs/plugins.md)
- [UI 插件与 slot](docs/ui-plugins.md)
- [工具调用展示](docs/tool-presentation.md)
- [性能](docs/performance.md)
- [变更清单](CHANGELOG.md)

## 当前状态

- `ctest` 覆盖：宿主边界、插件 ABI、动态插件加载/校验、检查点/分支、可观测性、diff、Anthropic SSE mock、插件热卸载/重载、并发会话、MCP 隔离等。
- Android debug/release 已在 PGZ110 和 API 35 x86_64 模拟器验证：启动恢复历史、流式输出、工具调用、授权、附件、检查点/分支、多会话。
- 真实 Provider 已验证 OpenAI 兼容流式、Anthropic Messages、多模态、思考强度和 tok/s。

## 第三方

见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。项目以 GPL-3.0 发布。
