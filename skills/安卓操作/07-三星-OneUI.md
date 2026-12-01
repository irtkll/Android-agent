# 07 三星：One UI

适用：三星 Galaxy 手机/平板 One UI 6 及以后。2026-12 最新稳定为 One UI 9.0
（Android 17，S26 系列首发），One UI 9.5 为 Beta；One UI 8.5 基于 Android 16。
国际版与国行界面基本一致，国行额外有本地服务。

## 快速识别

- 品牌 `samsung`；`getprop ro.build.version.oneui`、
  `ro.build.version.oneui.minor`。
- 设置 → 关于手机 → 软件信息，会分别显示 One UI 版本和 Android 版本。

## 导航与手势

- 设置路径：`设置 → 显示 → 导航条`（Navigation bar）。
- **默认多为三键**；三键顺序是 **最近任务（左）/ 主页（中）/ 返回（右）**，
  与原生/多数国产机相反，不要固定点左侧返回。
- 切换手势：导航条 → `滑动手势`（Swipe gestures）：`从侧面和底部滑动` 或
  `从底部滑动`；可选手势提示条。
- 手势：左右边缘内滑 = 返回；底部上滑 = 主页；上滑停住 = 最近任务；
  按住导航条左右滑 = 快速切换。
- 设置搜索：`导航条`、`导航类型`、`滑动手势`、`Navigation bar`。

## 截屏 / 录屏

- 电源 + 音量下 = 截屏；手掌从右向左滑（需开启）。
- 手掌截屏：`设置 → 高级功能 → 动作与手势 → 手掌滑动截屏`。
- 长截屏：截屏后工具栏点 `滚动截屏`（Scroll capture），可继续拼接；部分应用不支持。
- 区域截屏：Edge panel 的 **Smart Select**（矩形/椭圆/固定到屏幕/GIF）。
- 录屏：快捷面板 `屏幕录制`（Screen recorder）；设置 → 高级功能 → 截屏与录屏
  可调声音/画质/自拍视频尺寸。
- 设置搜索：`截屏`、`滚动截屏`、`手掌`、`屏幕录制`、`Smart Select`。

## 分屏 / 小窗 / 侧屏

- 分屏：最近任务 → 点应用图标 → `分屏`（Split screen）；选择第二个应用。
- 应用配对：分屏后点分隔条菜单可保存“应用对”。
- 小窗/弹出视图：最近任务 → 应用图标 → `弹出视图`（Pop-up view）。
- Edge Panels：`设置 → 显示 → 侧屏幕面板`；从边缘把手滑出，可放应用/工具；
  从面板拖应用到屏幕中间 = 浮窗，拖到上下半屏 = 分屏。
- DeX：连接显示器/键盘后进入桌面模式（One UI 8 起基于 Android Desktop Mode）；
  支持窗口化、任务栏、多桌面。
- 设置搜索：`分屏`、`弹出视图`、`侧屏幕面板`、`DeX`。

## 单手模式

- `设置 → 高级功能 → 单手模式`；底部向下滑/双击主页键启用，窗口可左右移动/缩放，
  点外部退出。
- 进阶：Good Lock 的 `One Hand Operation+` 可自定义左右边缘滑动（返回/主页/
  最近任务/快捷工具）。
- 背部轻敲：Good Lock `RegiStar` 可双击背面执行返回/截屏/助手；系统内置版本
  未确认。
- 设置搜索：`单手模式`、`One-handed mode`、`动作与手势`。

## 通知栏 / 快捷面板

- One UI 8/9 默认左右拆分：**左上角下拉 = 通知，右上角下拉 = 完整快捷面板**。
- 快捷面板右上角铅笔进入编辑：移动按钮/小组件、调亮度/音量滑块、调整媒体卡片。
- 通知高亮/摘要通知在 S25/S26 等新机型支持，旧机型可能没有。
- 设置搜索：`通知`、`快捷面板`、`Quick panel`。

## 特色功能

- Good Lock：三星官方模块商店（One Hand Operation+、NavStar、RegiStar、Home Up、
  QuickStar、MultiStar、Nice Shot、Sound Assistant、Camera Assistant、
  Game Booster+、Theme Park、LockStar、Keys Cafe、Routines+、Edge Touch 等）。
  **Good Lock 仍有区域锁**，不是所有市场/机型可用；模块不预装，需用户安装。
- Secure Folder：安全文件夹（独立加密空间）；Knox、Auto Blocker、Maintenance Mode。
- Dual Messenger：应用双开（部分应用）。
- Modes and Routines：自动化（如果…则…）。
- Bixby/Google Assistant/Gemini；国行 Bixby 本地服务。
- 三星键盘、Samsung Pass、SmartThings、DeX。

## 权限 / 后台 / ADB 注意

- 后台：`设置 → 电池 → 后台使用限制`，可设置“休眠应用/深度休眠应用”；
  长期后台应用需加入“从不休眠”。
- 开发者选项：`USB 调试`；连接电脑后需在手机上允许 RSA 指纹。
- 无障碍：`设置 → 辅助功能`；One Hand Operation+ 属于 Good Lock 插件。
- Auto Blocker/Knox/Secure Folder 可能阻止侧载或隐藏应用；自动化前检查。
- Edge 面板把手会抢占边缘滑动；侧滑返回失败时先临时关闭/移动把手。
- 国行/国际版英文：Settings → Display → Navigation bar；Settings →
  Advanced features → Motions and gestures。

## Agent 操作建议

1. 先确认是三键还是手势；三星默认三键且返回在右，不要盲点左侧。
2. 分屏/弹出视图都从最近任务的应用图标进入，优先点图标而不是长按卡片。
3. Edge Panels/One Hand Operation+ 会抢边缘手势；侧滑失败时改用返回键。
4. Good Lock 模块不预装且有区域锁；不要假设 One Hand Operation+ 一定存在。
5. DeX/平板模式下坐标和窗口布局完全不同，必须重新 `device_ui`。

> 核对时间：2026-12。One UI 9.5 为 Beta，App Lock/Quick Panel 搜索等能力可能变动；
> 以设备实际版本和设置搜索为准。
