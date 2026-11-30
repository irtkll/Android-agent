# 默认调试真机

> 用户已授权把实体手机作为本项目默认调试设备。除非明确要求，不要用模拟器替代，也不要用模拟器配置去判断手机上的问题。
>
> 最后验证：2026-11-06，AndroidAgent `0.5.2`（versionCode 64）安装并启动成功；插件只保留已启用/已停用两个原子状态，Android 原生 UI 组件正常 attach；真机与模拟器均已验证。

## 设备与连接

| 项目 | 值 |
| --- | --- |
| 设备 | `PGZ110`（`product=PGZ110`, `device=OP5911`） |
| 系统 | Android 15 |
| Tailscale 主机名 | `oneplus-pgz110` |
| Tailscale IPv4 | `100.88.189.89` |
| ADB 端口 | `5555` |
| 当前 ADB 序列 | `100.88.189.89:5555` |

连接命令：

```sh
source scripts/env.sh
adb connect 100.88.189.89:5555
adb devices -l
```

确认看到：

```text
100.88.189.89:5555     device    product:PGZ110 model:PGZ110 device:OP5911
```

Tailscale 地址可能变化。先查：

```sh
tailscale status | grep oneplus-pgz110
```

再按最新地址执行 `adb connect`。

## 必须指定设备

本机同时会有模拟器 `emulator-5554`。安装、卸载、启动、截图、日志和 shell 一律显式带 `-s`，避免误操作模拟器：

```sh
adb -s 100.88.189.89:5555 shell getprop ro.product.model
adb -s 100.88.189.89:5555 install -r app/build/outputs/apk/release/app-release.apk
adb -s 100.88.189.89:5555 shell am start -n dev.androidagent/.NativeAgentActivity
adb -s 100.88.189.89:5555 logcat
adb -s 100.88.189.89:5555 exec-out screencap -p > /tmp/androidagent-screen.png
```

## 为什么走 Tailscale

- Android 的“无线调试”界面要求连接 Wi-Fi，不能直接在纯流量网络下打开。
- 手机有 root，已绕过该限制，让 `adbd` 直接监听 TCP：

```sh
su -c 'setprop service.adb.tcp.port 5555'
su -c 'stop adbd'
su -c 'start adbd'
su -c 'ss -lntp | grep 5555'
```

应看到：

```text
LISTEN 0 4 *:5555 *:* users:(("adbd",pid=...,fd=...))
```

- 直接使用蜂窝 IPv6 入站连接被运营商拦截：对 `[2409:812c:4832:9671::1]:5555` 的 ping 和 adb 连接均超时。不要把公网 IPv6 直连作为默认方案。
- Tailscale 从手机主动出站，绕过运营商入站防火墙；底层走 Wi-Fi 或流量都可以。
- 手机重启后 `service.adb.tcp.port` 会丢失，需要重新执行上面的 root 命令，或临时用 USB 执行 `adb tcpip 5555`。
- 关闭无线 ADB：

```sh
su -c 'setprop service.adb.tcp.port ""'
su -c 'stop adbd'
su -c 'start adbd'
```

不要设置 `persist.adb.tcp.port` 让 5555 开机常驻。

## 构建、安装与启动

```sh
source scripts/env.sh
./scripts/test.sh
./scripts/build-android.sh release
adb -s 100.88.189.89:5555 install -r app/build/outputs/apk/release/app-release.apk
adb -s 100.88.189.89:5555 shell am start -n dev.androidagent/.NativeAgentActivity
```

安装 `-r` 会保留应用数据，包括模型配置。验证版本：

```sh
adb -s 100.88.189.89:5555 shell 'dumpsys package dev.androidagent | grep -E "versionName|versionCode" | head -3'
```

## 设备控制（tools.device）

`tools.device` 在 Android 上支持三种后端：无障碍、无线 ADB、root。

无障碍（普通手机，免 root）：

```sh
# 开启服务；也可在 设置 > 无障碍 > AndroidAgent 设备控制 手动开启
adb -s 100.88.189.89:5555 shell settings put secure enabled_accessibility_services \
    dev.androidagent/dev.androidagent.DeviceAccessibilityService
adb -s 100.88.189.89:5555 shell settings put secure accessibility_enabled 1
adb -s 100.88.189.89:5555 shell 'dumpsys accessibility | sed -n "/Bound services/,+2p"'
```

调试版 App 可以用 `device_probe` 直接验证服务（结果在 logcat）：

```sh
adb -s 100.88.189.89:5555 logcat -c
adb -s 100.88.189.89:5555 shell 'am start -n dev.androidagent/.NativeAgentActivity \
    --es device_probe "{\"op\":\"info\"}"'
adb -s 100.88.189.89:5555 logcat -d -s AndroidAgentDeviceProbe:I
```

完整工具链和命令诊断（App 已在前台时不会结束 Activity，也不会关掉宿主）：

```sh
adb -s 100.88.189.89:5555 shell 'am start -n dev.androidagent/.NativeAgentActivity \
    --es command_probe tools'
adb -s 100.88.189.89:5555 shell 'am start -n dev.androidagent/.NativeAgentActivity \
    --es device_tool_probe device_info'
adb -s 100.88.189.89:5555 shell 'am start -n dev.androidagent/.NativeAgentActivity \
    --es device_tool_probe device_backend --es device_tool_args "{\"mode\":\"adb\"}"'
adb -s 100.88.189.89:5555 logcat -d -s AndroidAgentDeviceProbe:I
```

`device_backend` 返回 `backend: adb-tcp` 表示切换并探测成功；`status` 非 0 时
宿主日志会记录失败原因，后端保持切换前的状态。设置页只在 `status:0` 时保存
`device_mode`，App 重启后自动重新应用。

Android 最低版本是 API 28（新宿主 runner 使用 `posix_spawn`）；无障碍截屏
`device_screenshot` 需要 Android 11 / API 30，低版本会返回明确错误。

无线 ADB：桌面端插件默认走 `adb` 可执行文件；Android 上没有 adb 二进制时，
内置客户端支持两种授权：

- 经典 `adb_auth=classic`：连 `127.0.0.1:5555`（或 `adb_host`/`adb_port`），
  首次连接在手机上弹“允许 USB 调试”。
- 无线 `adb_auth=wireless`：Android 11+ 系统“无线调试 > 使用配对码配对设备”，
  在 App 设置里输入 6 位配对码。客户端自动 mDNS 发现配对/连接端口，完成
  TLS 1.3 + SPAKE2 + AES-128-GCM 配对；连接端口先说明文 `CNXN`，adbd 回
  `STLS` 后升级 TLS（`A_STLS`），TLS 由系统 BoringSSL 完成。

系统开关排障：如果系统“无线调试”开关打不开，先在 root shell 里确认：

```sh
adb -s 100.88.189.89:5555 shell 'su -c "logcat -d | grep AdbDebuggingManager | tail"'
```

两类日志和原因：

- `Not connected to any wireless network. Not enabling adbwifi.` 且
  `getActiveNetworkInfo()` 返回 VPN：Tailscale 等 VPN 让系统误判没有 Wi-Fi。
  临时断开 VPN、开启无线调试、再恢复 VPN。
- 同一句日志但 Wi-Fi 已连接、无 VPN：检查是否有 LSPosed 模块 hook 了系统
  进程的 `WifiServiceImpl.getConnectionInfo`。实测 Portal
  `moe.fuqiuluo.portal` 的 `WlanHook` 在“模拟 Wi-Fi”开启时会给系统包返回
  MAC/BSSID=`02:00:00:00:00:00`、没有 networkId 的假 `WifiInfo`，系统因此
  把 `adb_wifi_enabled` 写回 0。处理：在 LSPosed 里去掉该模块的 `system`
  作用域（或关闭模拟 Wi-Fi），重启即可；其它作用域保留。普通手机没有这类
  hook 时系统开关正常。

配对通知卡：设置页“打开无线调试设置”或“配对无线调试”会发布一张
`无线调试配对`通知。系统“使用配对码配对设备”弹窗打开时，下拉通知栏展开
该卡，点“输入配对码”直接输入 6 位码；请求由前台服务/宿主在后台完成，
不需要切换 App，系统配对弹窗也不会被关掉。无线调试关闭再打开后端口会变，
App 监听 `adb_wifi_enabled` 并自动重新发现、更新并重连；mDNS 候选端口会
先用本机 TCP 连接校验，避免选中缓存里的旧端口。

配对协议的离线验证（不需要系统无线调试开关）：编译
`tests/android/adb_test_server.c` 并推到设备，先用 `pair` 模式跑
`device_adb_pair`，再用 `adb` 模式跑 `device_backend`/`device_shell`。
`adb` 模式会模拟明文 `CNXN → STLS → TLS → CNXN` 的完整升级流程。
该测试服务端只实现最小 TLS/SPAKE2/ADB 协议，用于确认客户端链路。

root：配置 `{"backend":"su"}`，通过 `su -c` 执行 `input`/`screencap`/`uiautomator`。

插件侧集成测试：

```sh
./build/bin/agent_test_device                              # 假 adb
AGENT_TEST_DEVICE_BACKEND=accessibility ./build/bin/agent_test_device  # 假 device.control
AGENT_TEST_DEVICE_REAL=adb AGENT_TEST_DEVICE_SERIAL=100.88.189.89:5555 ./build/bin/agent_test_device
AGENT_TEST_DEVICE_REAL=tcp AGENT_TEST_DEVICE_KEY=$HOME/.android/adbkey \
    AGENT_TEST_DEVICE_SERIAL=100.88.189.89:5555 ./build/bin/agent_test_device
```

## 设备感知（device.sense）

`device.sense` 不需要额外开关：App 启动时 `DeviceSense` 开始采集，宿主插件在
第一次工具/提示请求时通过 `sense_control` 同步配置。三个来源分别授权：

- 无障碍事件：与 `tools.device` 共用 `DeviceAccessibilityService`，已开启即可。
- 精确输入：由 `tools.device` 的 `device.input` 执行 `dumpsys input`（ADB
  shell 即可，不需要 root），`device.sense` 注入事件环。要求设备控制开关
  打开且当前后端是 `adb`（`adb-wireless`/classic 均可）；root 宿主也可。
  `device_permissions` 工具的 `input.available` 会报告当前是否能取到。
- 通知：在 系统设置 > 通知使用权 中打开 `AndroidAgent 设备感知`，或用 shell：

```sh
adb -s 100.88.189.89:5555 shell settings put secure \
    enabled_notification_listeners \
    dev.androidagent/dev.androidagent.AgentNotificationListenerService
```

制造测试事件：

```sh
adb -s 100.88.189.89:5555 shell input tap 540 1200
adb -s 100.88.189.89:5555 shell input keyevent KEYCODE_A
adb -s 100.88.189.89:5555 shell cmd notification post -S bigtext \
    -t 测试通知 sense-test '感知测试消息'
```

不经过模型直接调用工具（App 在前台或用 root 后台宿主）：

```sh
adb -s 100.88.189.89:5555 shell 'am start -n dev.androidagent/.NativeAgentActivity \
    --es device_tool_probe device_activity \
    --es device_tool_args "{\"limit\":20}"'
adb -s 100.88.189.89:5555 logcat -d -s AndroidAgentDeviceProbe:I
```

设置页不再提供“权限管理”界面；权限插件 `device.access` 是无 UI 的统一状态/请求入口，能力插件通过它查询授权状态。设置页只有“设备感知”功能开关、感知状态和高级设备设置。

权限状态可以单独查：

```sh
adb -s 100.88.189.89:5555 shell 'am start -n dev.androidagent/.NativeAgentActivity \
    --es device_tool_probe device_permissions'
adb -s 100.88.189.89:5555 logcat -d -s AndroidAgentDeviceProbe:I
```

`input.available=true` 表示当前 ADB/root 后端能提供精确输入；如果为 false，
先确认设置页设备控制开关已打开、`device_mode` 是 `adb-wireless` 或
`adb-classic`，或调用 `device_backend {"mode":"adb"}` 做一次连通性探测。

返回应包含 `state: foreground=...`、`[seq] touch/key/notification ...` 和
`next_after=N`。再次调用带 `{"after_seq":N,"wait_ms":30000}`，然后在手机上
滑动/打字，工具会在新事件到达后返回。系统提示里的
`Live device context for the phone...` 段落由动态提示段自动注入，不需要
模型调用工具。

注意：物理键盘输入到输入框的内容由无障碍 `TYPE_VIEW_TEXT_CHANGED` 捕获
（含中文 IME 提交后的文本），鼠标在控件上的移动由 hover 事件捕获，点击/
长按有语义目标；这些在普通模式下也可用。`dumpsys input`（ADB/root 后端）
额外提供精确触摸坐标、滑动轨迹、鼠标位移和输入框之外的物理按键，不需要
App 进程执行 `su`。ADB `KeyEvent` 是系统级输入，可能包含密码框的物理按键；
`capture_keys=false` 可关闭物理键，`capture_text=false` 可关闭无障碍输入框
文本，`notifications=false` 可关闭通知监听。无障碍 `type` 事件始终跳过
密码输入框。

## 后台运行 / root 宿主

设置页“后台运行”只有两种模式：Root 宿主（KSU 显式 su，不需要前台服务）和普通模式（普通宿主 + 前台服务 + 电池优化白名单）。无障碍/ADB 是设备控制后端，不参与后台模式。
验证：

```sh
adb -s 100.88.189.89:5555 shell 'run-as dev.androidagent sh -c "su -c id"'
adb -s 100.88.189.89:5555 shell \
  'ps -A -o PID,PPID,UID,NAME | grep -E "agent_host|androidagent"'
adb -s 100.88.189.89:5555 shell 'run-as dev.androidagent cat files/host.pid'
adb -s 100.88.189.89:5555 shell 'am force-stop dev.androidagent'
adb -s 100.88.189.89:5555 shell 'ps -A -o PID,PPID,UID,NAME | grep agent_host'
adb -s 100.88.189.89:5555 shell 'am start -n dev.androidagent/.NativeAgentActivity'
adb -s 100.88.189.89:5555 shell \
  'dumpsys activity services dev.androidagent | grep -A3 AgentForegroundService'
```

宿主 PID 在 `force-stop` App 后应不变；重新打开 App 应 attach 到同一宿主并恢复
前台服务。前台服务在 App 主进程，宿主是其 fork 出的子进程；普通模式必须有
通知权限，否则设置页显示未开启。root 宿主不做自动重启/看门狗。

## 排障

- `adb devices` 没有手机：确认手机 Tailscale 在线、`adb connect` 地址正确；必要时重新执行 `adb connect`。
- `Connection refused`：`adbd` 没监听 5555，重新执行 root 启停命令。
- `unauthorized`：看手机是否弹出“允许 USB 调试”，点允许；必要时 `adb kill-server` 后重连。
- 连接成功但操作打到了 `emulator-5554`：命令漏了 `-s`，立即停止并改用完整序列。
- 切 Wi-Fi/流量时 Tailscale 会短暂重连，ADB 可能断开；重连后重新 `adb connect` 即可。

## 安全边界

- 只在 Tailscale 内网使用 ADB，不把 5555 暴露到公网，不使用公网端口映射。
- 默认只做构建、安装、启动、日志、截图、UI 检查等调试操作。卸载应用、清除数据、恢复出厂、删除用户文件等破坏性操作必须先确认。
- 真实 API Key 只存在于应用私有配置 `/data/data/dev.androidagent/files/config.json`。禁止把它 pull 到仓库、写入 README/CHANGELOG/源码/文档，禁止出现在 logcat、截图、提交或总结中。
- 不要为了排查而读取或打印应用私有配置内容；需要验证时只检查字段是否存在或长度，不输出密钥。
