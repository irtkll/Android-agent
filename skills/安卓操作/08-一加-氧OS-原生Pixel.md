# 08 一加（国际）/ Pixel / 其他国际品牌

适用：一加 OxygenOS、Google Pixel/原生 Android、Nothing OS、Motorola My UX、
Sony Xperia、ASUS ZenUI/ROG、HMD/Nokia 原生风格。2026-12 版本差异较大，
操作前先看 `device_info` 和设置 → 关于手机。

## 一、一加 OxygenOS（国际版）

- OxygenOS 16（Android 16）是当前国际版大版本；OnePlus 16 国行首发 ColorOS 17。
  2026 年有报道称一加将逐步转向 ColorOS、停止 OxygenOS 大版本，官方未正式
  公告，遇到新机以设备实际系统为准。
- OxygenOS 13+ 与 ColorOS 同源：Settings → System → System navigation
  （旧版 System settings）。
- 手势：左右边缘返回、底部上滑主页、上滑停住最近任务、底部横条横滑切换。
- 截屏：三指下滑/三指长按区域；电源+音量下；录屏在快捷设置。
- 分屏/小窗：最近任务菜单；Smart Sidebar 拖应用。
- 特色：Alert Slider（三段式静音/振动/响铃）、Zen Mode、Shelf（桌面下滑/
  负一屏）、App Cloner（应用双开）、Hidden Space（隐私空间）、Game Space。

## 二、Google Pixel / 原生 Android

- 版本：Android 17（API 37）于 2026-06-16 发布；Pixel 当前稳定版为 Android 17
  QPR2（2026-11），Pixel 11 系列出厂 Android 17。
- 导航：默认手势。路径通常是 `设置 → 系统 → 导航模式` 或
  `设置 → 系统 → 手势 → 系统导航方式`（Settings → System → Navigation mode /
  Gestures → System navigation）；选项 `手势导航` / `三键导航`。Android 15+
  AOSP/Pixel 已移除两键导航。
- 手势：左右边缘返回、底部上滑主页、上滑停住最近任务、底部横条横滑切换。
- 预测性返回：Android 15+ 已适配应用默认显示返回预览，Android 16 三键也支持；
  返回后重新 `device_ui`。
- 截屏：电源+音量下；截图工具栏“截取更多/ Capture more”可长截屏；无原生
  矩形区域截屏，截屏后裁剪。
- 录屏：QS 加入“屏幕录制”；可选麦克风/设备音频；Android 14+ 可录单个应用。
- 分屏：最近任务 → 点应用图标 → `分屏`（Split top/bottom）；Android 17 长按
  桌面图标可把应用变成浮动气泡。
- 单手模式：`设置 → 系统 → 手势 → 单手模式`，底部下滑启用（Pixel 有）；
  Quick Tap 背部轻敲：`设置 → 系统 → 手势 → Quick Tap`。
- Android 17：通知/QS 可选分层（左通知/右 QS）、App Lock、应用气泡、Handoff、
  本地网络权限；高级保护（Advanced Protection）可能隐藏应用、限制侧载/USB。
- 桌面模式：Android 16 平板桌面模式；Android 17 外接显示器桌面模式（Pixel
  手机默认是否开放未确认）。
- 特色：Now Playing、Call Screen、Pixel Tips、Recorder、Google 助手/Gemini；
  部分功能按国家/机型开放。
- 设置英文：Settings → System → Gestures；Settings → Display。

## 三、Nothing OS

- 版本：Nothing OS 5.0（Android 17，2026-10 起）；旧机型仍为 4.x（Android 16）。
- 导航：接近原生，通常手势；`设置 → 系统 → 导航模式` 切手势/三键。
- 截屏：电源+音量下；**Essential Key 短按截屏**（预览再短按保存）；长截屏依赖
  原生“Capture more”，未确认；无原生区域截屏。
- 录屏：QS 第二页“屏幕录制”，通知栏停止。
- 分屏：最近任务 → 应用图标 → 分屏；无自有浮窗/桌面模式，依赖 Android 17
  应用气泡/PiP。
- 特色：Glyph Interface（Glyph Matrix/Bar 机型不同）、Essential Space
  （双击 Essential Key，完整功能需 Nothing 账号）、Game Mode、Flip to Glyph。
- Agent 注意：Essential Key 在左侧，短按即截屏，容易误触；Glyph/Flip to Glyph
  会改变通知表现，不要用灯效判断通知。

## 四、Motorola My UX

- 版本：Android 17 于 2026-11 起推送；Signature 27 出厂 Android 17。
- 导航：接近原生；`设置 → 系统 → 手势 → 系统导航` 切手势/三键。
- Moto Actions（设置搜索 `Moto Actions`/`Gestures`）：
  - 切两下（chop）= 手电筒；转动手腕（twist）= 相机；
  - 三指下滑 = 截屏；**三指下滑 = Swipe to split 分屏**（机型支持）；
  - 拿起解锁、注视保持亮屏、翻面勿扰。
- 截屏：电源+音量下、三指下滑；长截屏可能；录屏在 QS/Game Time。
- 分屏/桌面：最近任务分屏；Ready For / Smart Connect 连接显示器/PC（机型/
  地区差异）；折叠屏有 Laptop Mode。
- 特色：Moto AI（Rambler、Sign to Text、Create My Widget，机型/地区限制）、
  Moto Secure、ThinkShield、Family Space。
- Agent 注意：Chop/Twist 容易被自动化动作误触发；三指手势会与地图/绘图冲突；
  Ready For 与 Smart Connect 名称/入口不统一。

## 五、Sony Xperia

- 版本：Xperia 1 VIII 出厂 Android 16，2026-09 升 Android 17；并非所有 Xperia
  都能升 17（Xperia 10 VI 已取消）。
- 导航：接近原生；`设置 → 系统 → 手势 → 系统导航`。
- 特色：**Side sense**（`设置 → 显示 → Side sense`）：双击左/右边缘打开侧边
  菜单，沿边缘滑动可返回/打开菜单/多窗口；与返回手势冲突，自动化前可临时关闭。
- 截屏：电源+音量下；长截屏未确认/可能无；区域截屏用截屏后裁剪；录屏在 QS/
  Game Enhancer。
- 分屏：最近任务分屏；Android 17 外接显示器桌面模式。
- 其他：21:9 屏幕、3.5mm 耳机孔、microSD、物理快门键、Game Enhancer、
  Photography Pro/Video Pro；不在美国销售。

## 六、ASUS ZenUI / ROG UI

- 现状：ASUS 2026-01 宣布停止生产新手机；最后 ZenFone 12 Ultra/ROG Phone 9
  为 Android 15，截至 2026-12 未确认 Android 17 推送。
- 导航：接近原生；设置 → 系统 → 手势 → 系统导航。
- 截屏：电源+音量下、三指下滑；长截屏可能；录屏在 QS/Game Genie。
- 特色：ZenMotion（双击亮屏/画字母启动）、Smart Key 侧键、ROG 的
  Armoury Crate、Game Genie、AirTriggers 肩键、X 模式。
- Agent 注意：Game Genie/AirTriggers 会拦截触摸；ASUS 已停止新机，不要假设
  新版本或长期更新。

## 七、HMD / Nokia

- 现状：Nokia 品牌 Android 智能机已停止，HMD 品牌继续；HMD 2025-09 退出美国。
- 版本：HMD Vibe2 Pro 5G 出厂 Android 16；旧机多为 Android 14/15；Android 17
  未确认。
- 导航：原生路径 `设置 → 系统 → 手势 → 导航模式`。
- 截屏/录屏/分屏：与 Pixel/AOSP 基本一致；无 OEM 三指/Chop/侧边栏。
- 特色：Skyline Custom Button、Detox Mode、Fusion Smart Outfits、Indus AI
  （Vibe2 Pro）。
- Agent 注意：最接近原生，可按 Pixel 路径；但版本可能较旧，不要假设 Android 17。

## 国际版通用差异

- 有 Google Play 服务/Play 商店；部分国产 ROM 国际版也保留 Google。
- 权限弹窗/设置英文路径更接近 AOSP；国产 ROM 国内版则常见“自启动/后台管理”。
- 国际版通常没有国内广告/安全中心，但可能有运营商预装应用。
- 区域功能不要假设：Pixel Call Screen/Now Playing、三星 Galaxy AI/Wallet、
  Nothing Essential Space、Moto AI、Sony 相机功能都按国家/机型开放。

## Agent 操作建议

1. Pixel/原生优先用设置搜索 `Navigation mode` / `System navigation`；路径可能
   在“系统”或“系统 → 手势”下。
2. 一加国际版若找不到“系统导航方式”，按 ColorOS 路径找“系统设置”。
3. Moto 的 Chop/Twist/三指手势、Sony Side sense、ASUS Game Genie/AirTriggers
   都可能与自动化滑动冲突；操作前确认并必要时关闭。
4. 三星默认三键且返回在右；Good Lock 模块不预装且有区域锁（见 07 分册）。
5. 大屏/桌面模式下坐标和窗口布局完全不同，必须重新 `device_ui`。

> 核对时间：2026-12。OxygenOS/Pixel/Nothing/Moto/Sony 新版本可能改名，
> 以设置搜索和实际 UI 为准。
