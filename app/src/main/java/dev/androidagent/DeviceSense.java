package dev.androidagent;

import android.accessibilityservice.AccessibilityService;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Rect;
import android.net.Uri;
import android.os.PowerManager;
import android.provider.Settings;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * 设备感知采集器：把用户在这台手机上的活动收集成有序事件。
 *
 * 三个来源互相补充：
 *  - 无障碍事件：点击目标、输入框文本、滚动、窗口/内容变化、通知；
 *  - root getevent：物理触摸坐标、键盘按键、鼠标移动/点击；
 *  - 轮询状态：屏幕亮灭、旋转、前台应用。
 *
 * 宿主插件 device.sense 通过 DeviceControl 的 sense_* 请求读取。所有方法
 * 都只做采集，不注入输入、不操作界面。没有无障碍/root/通知权限时对应的
 * 来源保持静默，并在状态里如实报告。
 */
public final class DeviceSense {
    private static final int 默认最大事件 = 2000;
    private static final int 最大事件上限 = 4000;
    private static final long 内容事件间隔毫秒 = 1200;
    private static final long 滚动事件间隔毫秒 = 400;
    private static final long 悬浮事件间隔毫秒 = 350;
    private static final long 重复事件间隔毫秒 = 700;
    private static final long 鼠标移动间隔毫秒 = 100;
    private static final long 触摸移动间隔毫秒 = 80;
    private static final int 最大文本长度 = 180;
    private static final int 标签缓存上限 = 96;

    private static volatile DeviceSense 实例;

    private final Object 锁 = new Object();
    private final ArrayList<事件> 事件列表 = new ArrayList<>();
    private final Map<String, String> 标签缓存 = new LinkedHashMap<String, String>() {
        @Override
        protected boolean removeEldestEntry(Map.Entry<String, String> eldest) {
            return size() > 标签缓存上限;
        }
    };
    private final Map<String, Long> 最近同类事件 = new HashMap<>();
    private final Map<String, 原始设备> 原始设备表 = new HashMap<>();

    private Context 应用上下文;
    private long 下一序号 = 1;
    private long 最后序号 = 0;
    private int 最大事件 = 默认最大事件;

    private String 前台应用 = "";
    private String 前台标签 = "";
    private String 前台窗口 = "";
    private boolean 屏幕亮 = true;
    private int 旋转 = 0;
    private boolean 有状态 = false;

    private long 最后触摸毫秒 = 0;
    private long 最后按键毫秒 = 0;
    private long 最后鼠标毫秒 = 0;
    private volatile long 最后物理输入毫秒 = 0;
    private long 最近事件毫秒 = 0;

    private boolean 无障碍已连接 = false;
    private volatile boolean 通知已连接 = false;
    private volatile boolean 原始输入可用 = false;
    private volatile String 原始输入错误 = "";
    private volatile boolean 已启动 = false;

    private volatile boolean 采集启用 = false;
    private boolean 根输入 = true;
    private volatile boolean 采集触摸 = true;
    private volatile boolean 采集按键 = true;
    private volatile boolean 采集鼠标 = true;
    private volatile boolean 采集文本 = true;
    private volatile boolean 采集通知 = true;
    private volatile boolean 采集界面 = true;
    private volatile boolean 采集屏幕 = true;
    private volatile boolean 采集视觉 = false;
    private volatile boolean 采集听觉 = false;
    private volatile boolean 采集系统听觉 = false;
    private volatile double 声音级别;
    private volatile long 最后声音毫秒;
    private volatile long 声音事件数;
    private volatile long 音频边界毫秒;
    private volatile long 音频区间起毫秒;

    private volatile boolean 停止原始 = false;
    private final java.util.concurrent.atomic.AtomicLong 原始代数 =
            new java.util.concurrent.atomic.AtomicLong();
    private Process 原始进程 = null;
    private Thread 原始线程 = null;

    private DeviceSense() {
    }

    public static DeviceSense get() {
        DeviceSense 当前 = 实例;
        if (当前 == null) {
            synchronized (DeviceSense.class) {
                if (实例 == null) {
                    实例 = new DeviceSense();
                }
                当前 = 实例;
            }
        }
        return 当前;
    }

    /** 进程级初始化；重复调用无副作用。 */
    public static void ensureStarted(Context context) {
        if (context == null) {
            return;
        }
        DeviceSense 感知 = get();
        感知.启动(context.getApplicationContext());
    }

    private void 启动(Context context) {
        if (已启动 || context == null) {
            return;
        }
        synchronized (锁) {
            if (已启动) {
                return;
            }
            应用上下文 = context;
            采集触摸 = AgentRuntimeHost.senseCategory(context, "touch", true);
            采集按键 = AgentRuntimeHost.senseCategory(context, "key", true);
            采集鼠标 = AgentRuntimeHost.senseCategory(context, "mouse", true);
            采集文本 = AgentRuntimeHost.senseCategory(context, "text", true);
            采集界面 = AgentRuntimeHost.senseCategory(context, "interface", true);
            采集通知 = AgentRuntimeHost.senseCategory(context, "notification", true);
            采集屏幕 = AgentRuntimeHost.senseCategory(context, "screen", true);
            采集视觉 = AgentRuntimeHost.senseCategory(context, "visual", false);
            采集听觉 = AgentRuntimeHost.senseCategory(context, "audio", false);
            采集系统听觉 = AgentRuntimeHost.senseCategory(
                    context, "audio_system", false);
            已启动 = true;
            刷新屏幕状态锁定();
        }
        /* 原始输入按需启动：等 device.sense 插件第一次发 sense_control
         * 配置，避免插件被停用/模型未使用时仍在后台读 /dev/input。无障碍、
         * 通知和屏幕状态从 App 启动就开始记录。 */
    }

    public static void attachAccessibility(boolean connected) {
        DeviceSense 感知 = get();
        synchronized (感知.锁) {
            感知.无障碍已连接 = connected;
        }
        if (connected) {
            感知.后续初始化(DeviceAccessibilityService.getInstance());
        }
    }

    private void 后续初始化(Context context) {
        if (context != null && 应用上下文 == null) {
            启动(context.getApplicationContext());
        }
    }

    public static void setNotificationsConnected(boolean connected) {
        DeviceSense 感知 = get();
        感知.通知已连接 = connected;
    }

    /* ------------------------------------------------------------------ */
    /* 采集入口                                                            */
    /* ------------------------------------------------------------------ */

    public static void 收到无障碍事件(AccessibilityEvent event) {
        DeviceSense 感知 = get();
        感知.处理无障碍事件(event);
    }

    public static void 记录通知(String 包名, String 标题, String 正文,
                                 long 时间毫秒) {
        DeviceSense 感知 = get();
        if (!感知.采集通知) {
            return;
        }
        String 标签 = 感知.应用标签(包名);
        StringBuilder 文本 = new StringBuilder();
        if (标题 != null && !标题.isEmpty()) {
            文本.append(标题);
        }
        if (正文 != null && !正文.isEmpty()) {
            if (文本.length() > 0) {
                文本.append(": ");
            }
            文本.append(正文);
        }
        感知.记录("notification", 包名, 标签, 文本.toString(), 时间毫秒,
                true);
    }

    private boolean 类别允许(String 类型) {
        if ("touch".equals(类型)) return 采集触摸;
        if ("key".equals(类型)) return 采集按键;
        if ("mouse".equals(类型)) return 采集鼠标;
        if ("type".equals(类型)) return 采集文本;
        if ("notification".equals(类型)) return 采集通知;
        if ("window".equals(类型) || "content".equals(类型) ||
                "scroll".equals(类型)) return 采集界面;
        if ("screen".equals(类型)) return 采集屏幕;
        if ("visual".equals(类型)) return 采集视觉;
        if ("sound".equals(类型)) return 采集听觉;
        return true;
    }

    public static void 记录声音(String 来源, double 分贝, String 类型,
                                 long 时长毫秒, long 时间毫秒) {
        DeviceSense 感知 = get();
        if (感知 == null || !感知.采集启用) {
            return;
        }
        boolean 系统声音 = "system".equals(来源);
        if (系统声音 ? !感知.采集系统听觉 : !感知.采集听觉) {
            return;
        }
        感知.声音级别 = 分贝;
        感知.最后声音毫秒 = 时间毫秒;
        感知.声音事件数++;
        String 文本 = String.format(Locale.US,
                "source=%s level=%.0f dBFS type=%s duration=%dms; "
                        + "this interval is attached automatically to the "
                        + "next model request; use device_audio with "
                        + "since_ms to recall older audio",
                系统声音 ? "system" : "mic", 分贝,
                类型 == null ? "sound" : 类型, 时长毫秒);
        感知.记录("sound", "", "", 文本, 时间毫秒, false);
    }

    private static String 来源边界(AccessibilityEvent event) {        AccessibilityNodeInfo 源 = null;
        try {
            源 = event.getSource();
            if (源 == null) {
                return "";
            }
            Rect 矩形 = new Rect();
            源.getBoundsInScreen(矩形);
            if (矩形.isEmpty()) {
                return "";
            }
            return " bounds=[" + 矩形.left + "," + 矩形.top + "][" +
                    矩形.right + "," + 矩形.bottom + "]";
        } catch (Throwable ignored) {
            return "";
        } finally {
            if (源 != null) {
                源.recycle();
            }
        }
    }

    private void 处理无障碍事件(AccessibilityEvent event) {
        if (event == null) {
            return;
        }
        String 包名 = 文本(event.getPackageName());
        String 类名 = 文本(event.getClassName());
        String 内容 = 事件文本(event);
        int 类型 = event.getEventType();
        long 现在 = System.currentTimeMillis();
        switch (类型) {
            case AccessibilityEvent.TYPE_WINDOW_STATE_CHANGED:
            case AccessibilityEvent.TYPE_WINDOWS_CHANGED: {
                String 标签 = 应用标签(包名);
                /* 通知栏、输入法等覆盖窗口不改变“用户在哪个应用里”。 */
                if (!包名.isEmpty() && !是系统覆盖窗口(包名)) {
                    synchronized (锁) {
                        前台应用 = 包名;
                        前台标签 = 标签;
                        前台窗口 = 类名;
                    }
                }
                String 详情 = 类名;
                if (!内容.isEmpty()) {
                    详情 = 详情.isEmpty() ? 内容 : 详情 + " " + 内容;
                }
                记录("window", 包名, 标签, 详情, 现在, true);
                break;
            }
            case AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED: {
                /* SystemUI 的时钟/状态栏每秒都会发 content 事件，会淹没
                 * 真正的触摸和通知；只记录当前前台应用的内容变化。 */
                if (包名.isEmpty() || 包名.equals("com.android.systemui")) {
                    break;
                }
                String 当前前台;
                synchronized (锁) {
                    当前前台 = 前台应用;
                }
                if (!当前前台.isEmpty() && !包名.equals(当前前台)) {
                    break;
                }
                记录节流("content", 包名, 内容, 现在, 内容事件间隔毫秒,
                        内容.isEmpty() ? 类名 : 内容);
                break;
            }
            case AccessibilityEvent.TYPE_VIEW_CLICKED:
            case AccessibilityEvent.TYPE_VIEW_LONG_CLICKED: {
                String 详情 = 类名;
                if (!内容.isEmpty()) {
                    详情 = 详情.isEmpty() ? 内容 : 详情 + " \"" + 内容 + "\"";
                }
                详情 += 来源边界(event);
                /* 无障碍点击是 UI 效果，不是物理触摸来源；真实触摸由
                 * device.input 的物理设备事件给出。这里只记录上下文。 */
                记录("content", 包名, 应用标签(包名),
                        (类型 == AccessibilityEvent.TYPE_VIEW_LONG_CLICKED
                                ? "long-press " : "tap ") + 详情,
                        现在, true);
                break;
            }
            case AccessibilityEvent.TYPE_VIEW_TEXT_CHANGED: {
                boolean 密码 = event.isPassword();
                if (密码 || !采集文本 || 内容.isEmpty()) {
                    break;
                }
                String 详情 = 内容.length() > 最大文本长度
                        ? 内容.substring(0, 最大文本长度) : 内容;
                if (现在 - 最后物理输入毫秒 <= 2500) {
                    /* 只有物理触摸/按键之后出现的文本变化才当作人类输入；
                     * ACTION_SET_TEXT 之类的注入没有物理来源。 */
                    记录("type", 包名, 应用标签(包名), 详情, 现在, true);
                } else {
                    记录("content", 包名, 应用标签(包名),
                            "text changed: " + 详情, 现在, true);
                }
                break;
            }
            case AccessibilityEvent.TYPE_VIEW_SCROLLED:
                记录节流("content", 包名, 类名, 现在, 滚动事件间隔毫秒,
                        (内容.isEmpty() ? 类名 : 类名 + " " + 内容) +
                                来源边界(event));
                break;
            case AccessibilityEvent.TYPE_VIEW_HOVER_ENTER:
            case AccessibilityEvent.TYPE_VIEW_HOVER_EXIT:
                记录节流("content", 包名,
                         (类型 == AccessibilityEvent.TYPE_VIEW_HOVER_ENTER
                                 ? "hover " : "unhover ") + 类名,
                        现在, 悬浮事件间隔毫秒,
                        (类型 == AccessibilityEvent.TYPE_VIEW_HOVER_ENTER
                                 ? "hover " : "unhover ") + 类名);
                break;
            case AccessibilityEvent.TYPE_NOTIFICATION_STATE_CHANGED: {
                if (!采集通知 || 内容.isEmpty() || 包名.isEmpty() ||
                        包名.equals(应用上下文 == null
                                ? "" : 应用上下文.getPackageName())) {
                    break;
                }
                记录("notification", 包名, 应用标签(包名), 内容, 现在, true);
                break;
            }
            case AccessibilityEvent.TYPE_TOUCH_INTERACTION_START:
                if (!原始输入可用) {
                    记录("content", 包名, 应用标签(包名),
                            "touch interaction start", 现在, true);
                }
                break;
            case AccessibilityEvent.TYPE_TOUCH_INTERACTION_END:
                if (!原始输入可用) {
                    记录("content", 包名, 应用标签(包名),
                            "touch interaction end", 现在, true);
                }
                break;
            default:
                break;
        }
    }

    private static boolean 是系统覆盖窗口(String 包名) {
        if (包名 == null || 包名.isEmpty()) {
            return true;
        }
        return 包名.equals("com.android.systemui") ||
                包名.contains("inputmethod") ||
                包名.contains("keyboard");
    }

    private static String 事件文本(AccessibilityEvent event) {
        StringBuilder 结果 = new StringBuilder();
        List<CharSequence> 文本列表 = event.getText();
        if (文本列表 != null) {
            for (CharSequence 值 : 文本列表) {
                if (值 == null || 值.length() == 0) {
                    continue;
                }
                if (结果.length() > 0) {
                    结果.append(' ');
                }
                结果.append(值);
                if (结果.length() >= 最大文本长度) {
                    break;
                }
            }
        }
        CharSequence 描述 = event.getContentDescription();
        if (结果.length() == 0 && 描述 != null && 描述.length() > 0) {
            结果.append(描述);
        }
        String 输出 = 结果.toString().replace('\n', ' ').replace('\r', ' ');
        return 输出.length() > 最大文本长度
                ? 输出.substring(0, 最大文本长度) : 输出;
    }

    private void 记录节流(String 类型, String 包名, String 文本,
                           long 现在, long 间隔毫秒, String 详情) {
        String 键 = 类型 + "\u0001" + 包名 + "\u0001" + 文本;
        synchronized (锁) {
            Long 上次 = 最近同类事件.get(键);
            if (上次 != null && 现在 - 上次 < 间隔毫秒) {
                return;
            }
            最近同类事件.put(键, 现在);
            if (最近同类事件.size() > 512) {
                最近同类事件.clear();
            }
        }
        记录(类型, 包名, 应用标签(包名), 详情, 现在, false);
    }

    private void 记录(String 类型, String 包名, String 标签, String 详情,
                       long 时间毫秒, boolean 去重) {
        if (!采集启用 || 类型 == null || 类型.isEmpty() ||
                !类别允许(类型)) {
            return;
        }
        String 应用 = 包名 == null ? "" : 包名;
        String 应用标签 = 标签 == null ? "" : 标签;
        String 文本 = 详情 == null ? "" : 详情.replace('\n', ' ')
                .replace('\r', ' ');
        if (文本.length() > 最大文本长度) {
            文本 = 文本.substring(0, 最大文本长度);
        }
        synchronized (锁) {
            if (去重 && !文本.isEmpty()) {
                String 键 = 类型 + "\u0001" + 应用 + "\u0001" + 文本;
                Long 上次 = 最近同类事件.get(键);
                if (上次 != null && 时间毫秒 - 上次 < 重复事件间隔毫秒) {
                    return;
                }
                最近同类事件.put(键, 时间毫秒);
            }
            事件 项 = new 事件();
            项.序号 = 下一序号++;
            项.时间毫秒 = 时间毫秒 > 0 ? 时间毫秒
                                      : System.currentTimeMillis();
            项.类型 = 类型;
            项.应用 = 应用;
            项.标签 = 应用标签;
            项.文本 = 文本;
            事件列表.add(项);
            最后序号 = 项.序号;
            if ("touch".equals(类型) || "key".equals(类型) ||
                    "mouse".equals(类型) || "type".equals(类型)) {
                最近事件毫秒 = Math.max(最近事件毫秒, 项.时间毫秒);
            }
            if ("touch".equals(类型)) {
                最后触摸毫秒 = 项.时间毫秒;
            } else if ("key".equals(类型) || "type".equals(类型)) {
                最后按键毫秒 = 项.时间毫秒;
            } else if ("mouse".equals(类型)) {
                最后鼠标毫秒 = 项.时间毫秒;
            }
            while (事件列表.size() > 最大事件) {
                事件列表.remove(0);
            }
            if (最近同类事件.size() > 512) {
                最近同类事件.clear();
            }
            锁.notifyAll();
        }
    }

    /* ------------------------------------------------------------------ */
    /* 原始输入（root getevent）                                            */
    /* ------------------------------------------------------------------ */

    private void 启动原始输入() {
        synchronized (锁) {
            if (原始线程 != null && 原始线程.isAlive()) {
                return;
            }
            停止原始 = false;
            long 代数 = 原始代数.incrementAndGet();
            原始线程 = new Thread(() -> 原始输入循环(代数),
                    "device-sense-input");
            原始线程.setDaemon(true);
            原始线程.start();
        }
    }

    private void 停止原始输入() {
        停止原始 = true;
        原始代数.incrementAndGet();
        Process 进程;
        synchronized (锁) {
            进程 = 原始进程;
            原始进程 = null;
        }
        if (进程 != null) {
            try {
                进程.destroy();
            } catch (Throwable ignored) {
            }
        }
        原始输入可用 = false;
    }

    private static String 查找su() {
        String[] 候选 = {
                "/system/bin/su", "/system/xbin/su", "/sbin/su",
                "/data/adb/ksu/bin/su", "/data/adb/magisk/su"
        };
        for (String 路径 : 候选) {
            File 文件 = new File(路径);
            if (文件.exists() && 文件.canExecute()) {
                return 路径;
            }
        }
        /* KernelSU/Magisk 可能只在 exec 时把 su 挂进应用命名空间；
         * File.exists() 不可见时仍尝试标准路径，失败再由调用方报错。 */
        return "/system/bin/su";
    }

    private void 原始输入循环(long 代数) {
        int 连续失败 = 0;
        while (!停止原始 && 代数 == 原始代数.get()) {
            Process 进程 = null;
            try {
                ProcessBuilder 构造 = new ProcessBuilder(
                        查找su(), "-c", "/system/bin/getevent -lt");
                构造.redirectErrorStream(true);
                进程 = 构造.start();
                synchronized (锁) {
                    原始进程 = 进程;
                }
                /* 进程已经起来就优先使用它；即使暂时没有触摸事件，也不要
                 * 再让 device.input 轮询 RecentQueue，避免重复注入。 */
                原始输入可用 = true;
                原始输入错误 = "";
                BufferedReader 读取 = new BufferedReader(
                        new InputStreamReader(进程.getInputStream(),
                                StandardCharsets.UTF_8));
                String 行;
                while (!停止原始 && 代数 == 原始代数.get() &&
                        (行 = 读取.readLine()) != null) {
                    if (行.contains("EV_")) {
                        原始输入可用 = true;
                        原始输入错误 = "";
                        连续失败 = 0;
                        解析原始输入行(行);
                    } else if (!行.trim().isEmpty()) {
                        原始输入错误 = 行.trim();
                    }
                }
            } catch (Throwable 错误) {
                原始输入错误 = String.valueOf(错误.getMessage());
            } finally {
                synchronized (锁) {
                    if (原始进程 == 进程) {
                        原始进程 = null;
                    }
                }
                if (进程 != null) {
                    try {
                        进程.destroy();
                    } catch (Throwable ignored) {
                    }
                }
                原始输入可用 = false;
            }
            if (停止原始 || 代数 != 原始代数.get()) {
                break;
            }
            if (++连续失败 >= 3) {
                原始输入错误 = 原始输入错误.isEmpty()
                        ? "root getevent is unavailable" : 原始输入错误;
                break;
            }
            try {
                Thread.sleep(5000);
            } catch (InterruptedException 中断) {
                Thread.currentThread().interrupt();
                break;
            }
        }
    }

    private static final class 原始设备 {
        boolean 触摸屏 = false;
        boolean 鼠标 = false;
        int x = 0;
        int y = 0;
        boolean 按下 = false;
        boolean 待按下 = false;
        boolean 待抬起 = false;
        int 累计dx = 0;
        int 累计dy = 0;
        long 最后鼠标记录 = 0;
        long 最后触摸移动 = 0;
        boolean shift = false;
    }

    private void 解析原始输入行(String 行) {
        if (行 == null || 行.isEmpty()) {
            return;
        }
        String 去掉时间 = 行;
        int 右括号 = 去掉时间.indexOf(']');
        if (去掉时间.startsWith("[") && 右括号 > 0) {
            去掉时间 = 去掉时间.substring(右括号 + 1).trim();
        }
        String[] 部分 = 去掉时间.trim().split("\\s+");
        if (部分.length < 4) {
            return;
        }
        String 设备键 = 部分[0];
        if (!设备键.endsWith(":")) {
            return;
        }
        String 类型 = 部分[1];
        String 编码 = 部分[2];
        String 值 = 部分[3];
        if (!类型.startsWith("EV_")) {
            return;
        }
        原始设备 设备;
        synchronized (锁) {
            设备 = 原始设备表.get(设备键);
            if (设备 == null) {
                设备 = new 原始设备();
                原始设备表.put(设备键, 设备);
            }
        }
        if ("EV_ABS".equals(类型)) {
            解析绝对轴(设备, 编码, 值);
        } else if ("EV_REL".equals(类型)) {
            if ("REL_X".equals(编码)) {
                设备.累计dx += 有符号十六进制(值);
                设备.鼠标 = true;
            } else if ("REL_Y".equals(编码)) {
                设备.累计dy += 有符号十六进制(值);
                设备.鼠标 = true;
            }
        } else if ("EV_KEY".equals(类型)) {
            解析按键(设备, 编码, 值);
        } else if ("EV_SYN".equals(类型) &&
                   ("SYN_REPORT".equals(编码) || "SYN_DROPPED".equals(编码))) {
            提交原始事件(设备);
        }
    }

    private void 解析绝对轴(原始设备 设备, String 编码, String 值) {
        long 数值 = 无符号十六进制(值);
        if ("ABS_MT_POSITION_X".equals(编码) || "ABS_X".equals(编码)) {
            设备.x = (int) 数值;
            设备.触摸屏 |= "ABS_MT_POSITION_X".equals(编码);
        } else if ("ABS_MT_POSITION_Y".equals(编码) ||
                   "ABS_Y".equals(编码)) {
            设备.y = (int) 数值;
            设备.触摸屏 |= "ABS_MT_POSITION_Y".equals(编码);
        } else if ("ABS_MT_TRACKING_ID".equals(编码)) {
            设备.触摸屏 = true;
            if (数值 == 0xFFFFFFFFL) {
                设备.待抬起 = true;
            } else {
                设备.待按下 = true;
            }
        }
    }

    private void 解析按键(原始设备 设备, String 编码, String 值) {
        boolean 按下 = "DOWN".equals(值) || "1".equals(值);
        boolean 抬起 = "UP".equals(值) || "0".equals(值);
        if ("BTN_TOUCH".equals(编码)) {
            设备.触摸屏 = true;
            if (按下) {
                设备.待按下 = true;
            } else if (抬起) {
                设备.待抬起 = true;
            }
            return;
        }
        if (编码.startsWith("BTN_")) {
            设备.鼠标 = true;
            if (!按下) {
                return;
            }
            String 键 = 编码.substring(4).toLowerCase(Locale.ROOT);
            long 现在 = System.currentTimeMillis();
            记录("mouse", "", "", "click " + 键, 现在, false);
            return;
        }
        if (!编码.startsWith("KEY_")) {
            return;
        }
        if ("KEY_LEFTSHIFT".equals(编码) || "KEY_RIGHTSHIFT".equals(编码)) {
            设备.shift = 按下;
            return;
        }
        if (!采集按键 || !按下) {
            return;
        }
        String 文本 = 按键文本(编码, 设备.shift);
        if (文本 == null || 文本.isEmpty()) {
            return;
        }
        记录("key", "", "", 文本, System.currentTimeMillis(), false);
    }

    private void 提交原始事件(原始设备 设备) {
        long 现在 = System.currentTimeMillis();
        if (设备.待按下) {
            设备.待按下 = false;
            设备.按下 = true;
            设备.最后触摸移动 = 现在;
            记录("touch", "", "", "down x=" + 设备.x + " y=" + 设备.y,
                    现在, false);
        }
        if (设备.待抬起) {
            设备.待抬起 = false;
            设备.按下 = false;
            记录("touch", "", "", "up x=" + 设备.x + " y=" + 设备.y,
                    现在, false);
        } else if (设备.按下 &&
                   现在 - 设备.最后触摸移动 >= 触摸移动间隔毫秒) {
            设备.最后触摸移动 = 现在;
            记录("touch", "", "", "move x=" + 设备.x + " y=" + 设备.y,
                    现在, false);
        }
        if (设备.累计dx != 0 || 设备.累计dy != 0) {
            if (现在 - 设备.最后鼠标记录 >= 鼠标移动间隔毫秒) {
                设备.最后鼠标记录 = 现在;
                记录("mouse", "", "",
                        "move dx=" + 设备.累计dx + " dy=" + 设备.累计dy,
                        现在, false);
                设备.累计dx = 0;
                设备.累计dy = 0;
            }
        }
    }

    private static long 无符号十六进制(String 值) {
        try {
            return Long.parseLong(值, 16);
        } catch (NumberFormatException 错误) {
            return 0;
        }
    }

    private static int 有符号十六进制(String 值) {
        try {
            return (int) Long.parseLong(值, 16);
        } catch (NumberFormatException 错误) {
            return 0;
        }
    }

    private static String 按键文本(String 编码, boolean shift) {
        String 名 = 编码.startsWith("KEY_") ? 编码.substring(4) : 编码;
        if (名.length() == 1) {
            char 字符 = 名.charAt(0);
            if (字符 >= 'A' && 字符 <= 'Z') {
                return String.valueOf(shift ? 字符 : Character.toLowerCase(字符));
            }
            if (字符 >= '0' && 字符 <= '9') {
                if (!shift) {
                    return String.valueOf(字符);
                }
                String 符号 = ")!@#$%^&*(";
                int 索引 = 字符 - '0';
                return String.valueOf(符号.charAt(索引));
            }
            return String.valueOf(字符);
        }
        switch (名) {
            case "SPACE":
                return " ";
            case "ENTER":
                return "[ENTER]";
            case "TAB":
                return "[TAB]";
            case "BACKSPACE":
                return "[BACKSPACE]";
            case "DEL":
                return "[DELETE]";
            case "ESC":
                return "[ESC]";
            case "MINUS":
                return shift ? "_" : "-";
            case "EQUAL":
                return shift ? "+" : "=";
            case "LEFTBRACE":
                return shift ? "{" : "[";
            case "RIGHTBRACE":
                return shift ? "}" : "]";
            case "SEMICOLON":
                return shift ? ":" : ";";
            case "APOSTROPHE":
                return shift ? "\"" : "'";
            case "GRAVE":
                return shift ? "~" : "`";
            case "COMMA":
                return shift ? "<" : ",";
            case "DOT":
                return shift ? ">" : ".";
            case "SLASH":
                return shift ? "?" : "/";
            case "BACKSLASH":
                return shift ? "|" : "\\";
            default:
                return "[" + 名 + "]";
        }
    }

    /* ------------------------------------------------------------------ */
    /* 状态与请求                                                          */
    /* ------------------------------------------------------------------ */

    private static String 文本(CharSequence 值) {
        return 值 == null ? "" : 值.toString();
    }

    private String 应用标签(String 包名) {
        if (包名 == null || 包名.isEmpty() || 应用上下文 == null) {
            return "";
        }
        synchronized (标签缓存) {
            String 缓存 = 标签缓存.get(包名);
            if (缓存 != null) {
                return 缓存;
            }
        }
        String 标签 = 包名;
        try {
            PackageManager 管理器 = 应用上下文.getPackageManager();
            ApplicationInfo 信息 = 管理器.getApplicationInfo(包名, 0);
            CharSequence 名称 = 管理器.getApplicationLabel(信息);
            if (名称 != null && 名称.length() > 0) {
                标签 = 名称.toString();
            }
        } catch (Throwable ignored) {
        }
        synchronized (标签缓存) {
            标签缓存.put(包名, 标签);
        }
        return 标签;
    }

    private void 刷新屏幕状态锁定() {
        if (应用上下文 == null) {
            return;
        }
        boolean 新屏幕 = 屏幕亮;
        try {
            PowerManager 电源 = (PowerManager) 应用上下文
                    .getSystemService(Context.POWER_SERVICE);
            新屏幕 = 电源 != null && 电源.isInteractive();
        } catch (Throwable ignored) {
        }
        int 新旋转 = 旋转;
        try {
            android.view.WindowManager 窗口 =
                    (android.view.WindowManager) 应用上下文
                            .getSystemService(Context.WINDOW_SERVICE);
            if (窗口 != null && 窗口.getDefaultDisplay() != null) {
                新旋转 = 窗口.getDefaultDisplay().getRotation();
            }
        } catch (Throwable ignored) {
        }
        if (!有状态) {
            屏幕亮 = 新屏幕;
            旋转 = 新旋转;
            有状态 = true;
        } else if (新屏幕 != 屏幕亮 || 新旋转 != 旋转) {
            String 详情 = (新屏幕 ? "screen on" : "screen off") +
                    " rotation=" + 新旋转;
            屏幕亮 = 新屏幕;
            旋转 = 新旋转;
            记录("screen", "", "", 详情, System.currentTimeMillis(), false);
        }
    }

    private JSONObject 状态对象() {
        JSONObject 状态 = new JSONObject();
        try {
            状态.put("foreground", 前台应用);
            状态.put("foreground_label", 前台标签);
            状态.put("window", 前台窗口);
            状态.put("screen_on", 屏幕亮);
            状态.put("accessibility", 无障碍已连接 ||
                    DeviceAccessibilityService.isEnabled());
            状态.put("notifications", 通知已连接);
            状态.put("raw_input", 原始输入可用);
            状态.put("raw_input_error", 原始输入错误);
            状态.put("capture_touch", 采集触摸);
            状态.put("capture_keys", 采集按键);
            状态.put("capture_mouse", 采集鼠标);
            状态.put("capture_text", 采集文本);
            状态.put("capture_interface", 采集界面);
            状态.put("capture_notifications", 采集通知);
            状态.put("capture_screen", 采集屏幕);
            状态.put("capture_visual", 采集视觉);
            状态.put("capture_audio", 采集听觉);
            状态.put("capture_audio_system", 采集系统听觉);
            状态.put("sound_level", 声音级别);
            状态.put("last_sound_ms", 最后声音毫秒);
            状态.put("sound_events", 声音事件数);
            状态.put("last_touch_ms", 最后触摸毫秒);
            状态.put("last_key_ms", 最后按键毫秒);
            状态.put("last_mouse_ms", 最后鼠标毫秒);
            状态.put("last_activity_ms", 最近事件毫秒);
            状态.put("last_seq", 最后序号);
            状态.put("now_ms", System.currentTimeMillis());
        } catch (JSONException ignored) {
        }
        return 状态;
    }

    private static final class 事件 {
        long 序号;
        long 时间毫秒;
        String 类型;
        String 应用;
        String 标签;
        String 文本;

        JSONObject 到JSON() throws JSONException {
            JSONObject 对象 = new JSONObject();
            对象.put("seq", 序号);
            对象.put("t", 时间毫秒);
            对象.put("kind", 类型);
            对象.put("app", 应用 == null ? "" : 应用);
            对象.put("label", 标签 == null ? "" : 标签);
            对象.put("text", 文本 == null ? "" : 文本);
            return 对象;
        }
    }

    private static boolean 类型匹配(事件 项, JSONArray 类型数组) {
        if (类型数组 == null || 类型数组.length() == 0) {
            return true;
        }
        for (int 索引 = 0; 索引 < 类型数组.length(); 索引++) {
            if (项.类型 != null && 项.类型.equals(
                    类型数组.optString(索引, ""))) {
                return true;
            }
        }
        return false;
    }

    /* ------------------------------------------------------------------ */
    /* 宿主请求入口                                                        */
    /* ------------------------------------------------------------------ */

    public static String handle(String op, JSONObject 请求) {
        if ("permissions".equals(op)) {
            return 处理权限(请求);
        }
        DeviceSense 感知 = 实例;
        if (感知 == null || !感知.已启动) {
            try {
                JSONObject 结果 = new JSONObject();
                结果.put("ok", false);
                结果.put("backend", "sense");
                结果.put("code", "sense_not_started");
                结果.put("error",
                        "Device sensing is not started; open the Android app " +
                        "at least once so the sensor can attach.");
                return 结果.toString();
            } catch (JSONException ignored) {
                return "{\"ok\":false,\"code\":\"sense_not_started\"}";
            }
        }
        if ("sense_inject".equals(op)) {
            return 感知.处理注入(请求);
        }
        if ("audio_clip".equals(op)) {
            return 感知.处理音频片段(请求);
        }
        if ("audio_boundary".equals(op)) {
            long 现在 = System.currentTimeMillis();
            感知.音频区间起毫秒 = 感知.音频边界毫秒 > 0
                    ? 感知.音频边界毫秒 : 现在 - 10000;
            感知.音频边界毫秒 = 现在;
            return "{\"ok\":true}";
        }
        if ("sense_poll".equals(op)) {
            return 感知.处理轮询(请求);
        }
        if ("sense_state".equals(op)) {
            return 感知.处理状态();
        }
        if ("sense_control".equals(op)) {
            return 感知.处理控制(请求);
        }
        try {
            JSONObject 结果 = new JSONObject();
            结果.put("ok", false);
            结果.put("backend", "sense");
            结果.put("code", "unsupported");
            结果.put("error", "unknown sense op: " + op);
            return 结果.toString();
        } catch (JSONException ignored) {
            return "{\"ok\":false,\"code\":\"unsupported\"}";
        }
    }

    private String 处理注入(JSONObject 请求) {
        JSONArray 数组 = 请求.optJSONArray("events");
        int 数量 = 0;
        if (数组 != null) {
            for (int 索引 = 0; 索引 < 数组.length(); 索引++) {
                JSONObject 事件 = 数组.optJSONObject(索引);
                if (事件 == null) {
                    continue;
                }
                String 类型 = 事件.optString("kind", "");
                String 文本 = 事件.optString("text", "");
                long 时间 = 事件.optLong("time_ms",
                        System.currentTimeMillis());
                if (类型.isEmpty() || 文本.isEmpty()) {
                    continue;
                }
                if ("key".equals(类型) && !采集按键) {
                    continue;
                }
                String 应用 = "";
                String 标签 = "";
                if (!"key".equals(类型)) {
                    synchronized (锁) {
                        应用 = 前台应用;
                        标签 = 前台标签;
                    }
                }
                记录(类型, 应用, 标签, 文本, 时间, false);
                if ("touch".equals(类型) || "key".equals(类型) ||
                        "mouse".equals(类型)) {
                    最后物理输入毫秒 = Math.max(最后物理输入毫秒, 时间);
                }
                数量++;
            }
        }
        if (数量 > 0) {
            原始输入可用 = true;
            原始输入错误 = "";
        }
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", true);
            结果.put("backend", "sense");
            结果.put("count", 数量);
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }

    private static boolean 通知已授权(Context context) {
        if (context == null) {
            return false;
        }
        try {
            String 列表 = Settings.Secure.getString(
                    context.getContentResolver(),
                    "enabled_notification_listeners");
            return 列表 != null && 列表.contains(context.getPackageName());
        } catch (Throwable ignored) {
            return false;
        }
    }

    private static boolean 打开权限设置(Context context, String 能力) {
        if (context == null) {
            return false;
        }
        Intent 意图;
        switch (能力 == null ? "" : 能力) {
            case "accessibility":
                意图 = new Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS);
                break;
            case "notifications":
                意图 = new Intent(
                        Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS);
                break;
            case "adb":
                意图 = new Intent(
                        Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS);
                break;
            case "background":
                意图 = new Intent(
                        Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                        Uri.parse("package:" + context.getPackageName()));
                break;
            case "device_control":
                意图 = new Intent(context, NativeSettingsActivity.class);
                break;
            default:
                return false;
        }
        意图.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            context.startActivity(意图);
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    private static String 处理权限(JSONObject 请求) {
        DeviceSense 感知 = 实例;
        Context 上下文 = 感知 != null && 感知.应用上下文 != null
                ? 感知.应用上下文
                : DeviceAccessibilityService.getInstance();
        String 动作 = 请求.optString("action", "status");
        String 能力 = 请求.optString("capability", "");
        JSONObject 结果 = new JSONObject();
        try {
            if ("open_settings".equals(动作)) {
                boolean 成功 = 打开权限设置(上下文, 能力);
                结果.put("ok", 成功);
                结果.put("backend", "sense");
                结果.put("capability", 能力);
                if (!成功) {
                    结果.put("error",
                            "root".equals(能力)
                                    ? "root must be granted in KernelSU/Magisk; no Android settings page"
                                    : "cannot open settings for " + 能力);
                }
                return 结果.toString();
            }
            结果.put("ok", true);
            结果.put("backend", "sense");
            结果.put("accessibility", DeviceAccessibilityService.isEnabled());
            结果.put("notifications", 感知 != null && 感知.通知已连接);
            结果.put("notification_granted", 通知已授权(上下文));
            结果.put("raw_input", 感知 != null && 感知.原始输入可用);
            if (上下文 != null) {
                结果.put("device_control",
                        AgentRuntimeHost.deviceEnabled(上下文));
                结果.put("device_mode",
                        AgentRuntimeHost.deviceMode(上下文));
            }
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }

    private String 处理轮询(JSONObject 请求) {
        long 游标 = 请求.has("after") ? 请求.optLong("after", 0)
                                      : 请求.optLong("after_seq", 0);
        int 限制 = 请求.optInt("limit", 256);
        if (限制 < 1) {
            限制 = 1;
        }
        if (限制 > 1000) {
            限制 = 1000;
        }
        JSONArray 类型数组 = 请求.optJSONArray("kinds");
        synchronized (锁) {
            刷新屏幕状态锁定();
        }
        JSONArray 数组 = new JSONArray();
        long 最后;
        JSONObject 状态;
        synchronized (锁) {
            最后 = 最后序号;
            /* 需要从旧到新返回；先按序号定位，再顺序复制。 */
            int 起始 = 0;
            for (int 索引 = 0; 索引 < 事件列表.size(); 索引++) {
                if (事件列表.get(索引).序号 > 游标) {
                    起始 = 索引;
                    break;
                }
                if (索引 == 事件列表.size() - 1) {
                    起始 = 事件列表.size();
                }
            }
            int 已收集 = 0;
            for (int 索引 = 起始;
                 索引 < 事件列表.size() && 已收集 < 限制; 索引++) {
                事件 项 = 事件列表.get(索引);
                if (!类型匹配(项, 类型数组)) {
                    continue;
                }
                try {
                    数组.put(项.到JSON());
                } catch (JSONException ignored) {
                }
                已收集++;
            }
            状态 = 状态对象();
        }
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", true);
            结果.put("backend", "sense");
            结果.put("last_seq", 最后);
            结果.put("events", 数组);
            结果.put("state", 状态);
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }

    private String 处理状态() {
        synchronized (锁) {
            刷新屏幕状态锁定();
        }
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", true);
            结果.put("backend", "sense");
            synchronized (锁) {
                结果.put("last_seq", 最后序号);
                结果.put("state", 状态对象());
            }
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }

    private static void 清理旧音频(File 目录) {
        File[] 文件 = 目录.listFiles();
        if (文件 == null) {
            return;
        }
        long 截止 = System.currentTimeMillis() - 10 * 60 * 1000L;
        for (File 项 : 文件) {
            String 名称 = 项.getName();
            if (名称 != null &&
                    (名称.startsWith("mic-") || 名称.startsWith("system-")) &&
                    项.lastModified() < 截止) {
                项.delete();
            }
        }
    }

    private String 处理音频片段(JSONObject 请求) {
        JSONObject 结果 = new JSONObject();
        try {
            Context 上下文 = 应用上下文;
            if (上下文 == null) {
                结果.put("ok", false);
                结果.put("error", "app context unavailable");
                return 结果.toString();
            }
            String 来源 = 请求.optString("source", "mic");
            boolean 系统 = "system".equals(来源);
            if (!采集启用 || (系统 ? !采集系统听觉 : !采集听觉)) {
                结果.put("ok", false);
                结果.put("error", 系统 ? "system audio sensing is disabled"
                                       : "microphone sensing is disabled");
                return 结果.toString();
            }
            long since = 请求.optLong("since_ms", 0);
            if (since <= 0) {
                since = 音频区间起毫秒;
            }
            if (since <= 0) {
                since = System.currentTimeMillis() - 10000;
            }
            File 目录 = new File(new File(上下文.getFilesDir(), "workspace"),
                    "sense-audio");
            if (!目录.exists() && !目录.mkdirs()) {
                结果.put("ok", false);
                结果.put("error", "cannot create audio directory");
                return 结果.toString();
            }
            清理旧音频(目录);
            File 文件 = new File(目录,
                    (系统 ? "system-" : "mic-") +
                            System.currentTimeMillis() + ".wav");
            boolean 成功 = 系统
                    ? PlaybackAudioSense.导出区间(since, 文件)
                    : (AudioSense.运行中() || AudioSense.启动(上下文)) &&
                            AudioSense.导出区间(since, 文件);
            if (!成功) {
                结果.put("ok", false);
                结果.put("error", 系统
                        ? "system audio is not captured yet; grant screen capture"
                        : "no microphone audio captured in this interval");
                return 结果.toString();
            }
            结果.put("ok", true);
            结果.put("path", 文件.getAbsolutePath());
            结果.put("mime", "audio/wav");
            结果.put("source", 系统 ? "system" : "mic");
            结果.put("since_ms", since);
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }

    private String 处理控制(JSONObject 请求) {
        String 动作 = 请求.optString("action", "configure");
        boolean 成功 = true;
        String 错误 = "";
        synchronized (锁) {
            if (请求.has("max_events")) {
                int 上限 = 请求.optInt("max_events", 最大事件);
                if (上限 < 50) {
                    上限 = 50;
                }
                if (上限 > 最大事件上限) {
                    上限 = 最大事件上限;
                }
                最大事件 = 上限;
                while (事件列表.size() > 最大事件) {
                    事件列表.remove(0);
                }
            }
            if (请求.has("capture_touch")) {
                采集触摸 = 请求.optBoolean("capture_touch", 采集触摸);
            }
            if (请求.has("capture_keys")) {
                采集按键 = 请求.optBoolean("capture_keys", 采集按键);
            }
            if (请求.has("capture_mouse")) {
                采集鼠标 = 请求.optBoolean("capture_mouse", 采集鼠标);
            }
            if (请求.has("capture_text")) {
                采集文本 = 请求.optBoolean("capture_text", 采集文本);
            }
            if (请求.has("notifications")) {
                采集通知 = 请求.optBoolean("notifications", 采集通知);
            }
            if (请求.has("capture_interface")) {
                采集界面 = 请求.optBoolean("capture_interface", 采集界面);
            }
            if (请求.has("screen")) {
                采集屏幕 = 请求.optBoolean("screen", 采集屏幕);
            }
            if (请求.has("capture_visual")) {
                采集视觉 = 请求.optBoolean("capture_visual", 采集视觉);
            }
            if (请求.has("capture_audio")) {
                采集听觉 = 请求.optBoolean("capture_audio", 采集听觉);
            }
            if (请求.has("capture_audio_system")) {
                采集系统听觉 = 请求.optBoolean("capture_audio_system",
                                                采集系统听觉);
            }
            boolean 新根输入 = 请求.has("root_input")
                    ? 请求.optBoolean("root_input", 根输入) : 根输入;
            根输入 = 新根输入;
            if ("stop".equals(动作)) {
                采集启用 = false;
                事件列表.clear();
                最近同类事件.clear();
                最后序号 = 0;
                最近事件毫秒 = 0;
                最后触摸毫秒 = 0;
                最后按键毫秒 = 0;
                最后鼠标毫秒 = 0;
            } else if ("configure".equals(动作) || "start".equals(动作)) {
                采集启用 = true;
                /* root 可用时用 getevent 持续采集，避免 dumpsys input 的
                 * RecentQueue 只保留最近几十条；不可用时 device.input 仍会
                 * 通过 sense_inject 兜底。 */
                if (根输入) {
                    启动原始输入();
                } else {
                    停止原始输入();
                }
            }
            if ("clear".equals(动作)) {
                事件列表.clear();
            } else if ("stop".equals(动作)) {
                停止原始输入();
            }
        }
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", 成功);
            结果.put("backend", "sense");
            if (!错误.isEmpty()) {
                结果.put("error", 错误);
            }
            synchronized (锁) {
                结果.put("last_seq", 最后序号);
                结果.put("state", 状态对象());
            }
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }
}
