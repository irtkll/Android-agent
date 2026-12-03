package dev.androidagent;

import android.accessibilityservice.AccessibilityService;
import android.accessibilityservice.GestureDescription;
import android.app.ActivityOptions;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Path;
import android.graphics.Rect;
import android.hardware.HardwareBuffer;
import android.hardware.display.DisplayManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityWindowInfo;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.Executor;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

/**
 * 免 root 的设备控制服务：通过 Android 无障碍 API 读取 UI 层级、注入手势、
 * 设置输入框文本和截屏。宿主插件通过 DeviceControl.handle() 发 JSON 请求。
 */
public final class DeviceAccessibilityService extends AccessibilityService {
    private static final int 最大节点 = 2000;
    private static final int 最大文本字节 = 256 * 1024;

    private static volatile DeviceAccessibilityService 实例;
    /* 最近一次窗口状态事件的类名。没有 shell 权限时，这是判断
     * “白屏是加载中还是已经停在某个 Activity”的唯一线索。 */
    private volatile String 最近窗口类 = "";
    private volatile String 最近窗口包 = "";

    public static DeviceAccessibilityService getInstance() {
        return 实例;
    }

    public static boolean isEnabled() {
        return 实例 != null;
    }

    @Override
    protected void onServiceConnected() {
        super.onServiceConnected();
        实例 = this;
        DeviceSense.ensureStarted(this);
        DeviceSense.attachAccessibility(true);
    }

    @Override
    public boolean onUnbind(Intent intent) {
        实例 = null;
        DeviceSense.attachAccessibility(false);
        return super.onUnbind(intent);
    }

    @Override
    public void onDestroy() {
        实例 = null;
        DeviceSense.attachAccessibility(false);
        super.onDestroy();
    }

    @Override
    public void onAccessibilityEvent(android.view.accessibility.AccessibilityEvent event) {
        if (event != null &&
                event.getEventType() ==
                        android.view.accessibility.AccessibilityEvent
                                .TYPE_WINDOW_STATE_CHANGED) {
            CharSequence 包名 = event.getPackageName();
            CharSequence 类名 = event.getClassName();
            if (包名 != null && 类名 != null) {
                String 包 = 包名.toString();
                String 类 = 类名.toString();
                if (!"dev.androidagent".equals(包) && !类.isEmpty()) {
                    最近窗口包 = 包;
                    最近窗口类 = 类;
                }
            }
        }
        DeviceSense.收到无障碍事件(event);
    }

    @Override
    public void onInterrupt() {
    }

    /* ---------------------------- 请求入口 ---------------------------- */

    public static String handleRequest(String json, DeviceAccessibilityService service) {
        JSONObject request;
        try {
            request = new JSONObject(json == null ? "{}" : json);
        } catch (JSONException error) {
            return error("invalid_request", "device request is not valid JSON");
        }
        String op = request.optString("op", "");
        if ("probe".equals(op)) {
            JSONObject result = ok();
            try {
                result.put("enabled", service != null);
                result.put("sdk", Build.VERSION.SDK_INT);
                result.put("model", Build.MODEL);
            } catch (JSONException ignored) {
            }
            return result.toString();
        }
        if (op.startsWith("sense_") || "permissions".equals(op) ||
                "audio_clip".equals(op) || "audio_boundary".equals(op)) {
            if (service != null) {
                DeviceSense.ensureStarted(service);
            }
            return DeviceSense.handle(op, request);
        }
        if (service == null) {
            JSONObject result;
            try {
                result = new JSONObject(error("accessibility_disabled",
                        "AndroidAgent 无障碍服务未开启。请到 系统设置 > 无障碍 > " +
                        "AndroidAgent 设备控制 中开启，然后重试。"));
                result.put("enabled", false);
            } catch (JSONException ignored) {
                result = new JSONObject();
            }
            return result.toString();
        }
        try {
            return service.execute(op, request);
        } catch (Exception error) {
            return error("device_error", String.valueOf(error.getMessage()));
        }
    }

    private String execute(String op, JSONObject request) throws Exception {
        switch (op) {
            case "info":
                return info();
            case "ui":
                return ui(request);
            case "tap":
                return 手势后恢复(tap(request));
            case "long_press":
                return 手势后恢复(longPress(request));
            case "swipe":
                return 手势后恢复(swipe(request));
            case "scroll":
                return 手势后恢复(scroll(request));
            case "tap_text":
                return tapText(request);
            case "type":
                return typeText(request);
            case "key":
                return key(request);
            case "open":
                return open(request);
            case "float":
                return floatWindow(request);
            case "apps":
                return apps(request);
            case "screenshot":
                return screenshot();
            case "virtual_ui":
                return ui(request);
            case "virtual_tap":
                return virtualTap(request);
            case "virtual_type":
                return virtualType(request);
            case "shell":
                return error("unsupported",
                        "无障碍后端不能执行 shell；请使用 adb 或 root 后端。");
            default:
                return error("unsupported", "unknown device op: " + op);
        }
    }

    /* ---------------------------- JSON 辅助 ---------------------------- */

    private static JSONObject ok() {
        JSONObject result = new JSONObject();
        try {
            result.put("ok", true);
            result.put("backend", "accessibility");
        } catch (JSONException ignored) {
        }
        return result;
    }

    private static String okText() {
        return ok().toString();
    }

    private static String error(String code, String message) {
        JSONObject result = new JSONObject();
        try {
            result.put("ok", false);
            result.put("backend", "accessibility");
            result.put("code", code);
            result.put("error", message == null ? "device error" : message);
        } catch (JSONException ignored) {
        }
        return result.toString();
    }

    private JSONObject okObject() {
        return ok();
    }

    private static int intField(JSONObject request, String key, int fallback) {
        return request.has(key) ? request.optInt(key, fallback) : fallback;
    }

    private static boolean boolField(JSONObject request, String key,
                                     boolean fallback) {
        return request.has(key) ? request.optBoolean(key, fallback) : fallback;
    }

    private static String strField(JSONObject request, String key) {
        String value = request.optString(key, "");
        return value.isEmpty() ? null : value;
    }

    private static double doubleField(JSONObject request, String key,
                                      double fallback) {
        return request.has(key) ? request.optDouble(key, fallback) : fallback;
    }

    /* ---------------------------- 屏幕信息 ---------------------------- */

    private Rect screenBounds() {
        Rect bounds = new Rect();
        /* getMaximumWindowMetrics() 只给最大应用窗口，可能扣掉状态栏/导航栏
         * （例如 1080x2128）。设备控制需要真实物理屏幕尺寸。 */
        DisplayManager 显示管理 =
                (DisplayManager) getSystemService(DISPLAY_SERVICE);
        Display 显示 = 显示管理 == null ? null
                : 显示管理.getDisplay(Display.DEFAULT_DISPLAY);
        if (显示 != null) {
            DisplayMetrics 指标 = new DisplayMetrics();
            显示.getRealMetrics(指标);
            bounds.set(0, 0, 指标.widthPixels, 指标.heightPixels);
        }
        WindowManager manager = (WindowManager) getSystemService(WINDOW_SERVICE);
        if (bounds.isEmpty() && manager != null) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                bounds.set(manager.getMaximumWindowMetrics().getBounds());
            } else {
                DisplayMetrics metrics = new DisplayMetrics();
                Display display = manager.getDefaultDisplay();
                if (display != null) {
                    display.getRealMetrics(metrics);
                    bounds.set(0, 0, metrics.widthPixels, metrics.heightPixels);
                }
            }
        }
        if (bounds.isEmpty()) {
            DisplayMetrics metrics = getResources().getDisplayMetrics();
            bounds.set(0, 0, metrics.widthPixels, metrics.heightPixels);
        }
        /* 某些浮窗/弹窗场景 Display.getRealMetrics 仍会给窗口尺寸；取所有
         * 来源中面积最大的，保证上报物理屏幕而不是弹窗。 */
        if (manager != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            Rect 最大 = manager.getMaximumWindowMetrics().getBounds();
            if ((long) 最大.width() * 最大.height() >
                (long) bounds.width() * bounds.height()) {
                bounds.set(最大);
            }
        }
        DisplayMetrics 资源尺寸 = getResources().getDisplayMetrics();
        if ((long) 资源尺寸.widthPixels * 资源尺寸.heightPixels >
            (long) bounds.width() * bounds.height()) {
            bounds.set(0, 0, 资源尺寸.widthPixels, 资源尺寸.heightPixels);
        }
        return bounds;
    }

    private int rotation() {
        WindowManager manager = (WindowManager) getSystemService(WINDOW_SERVICE);
        if (manager != null) {
            Display display = manager.getDefaultDisplay();
            if (display != null) {
                return display.getRotation();
            }
        }
        return 0;
    }

    private AccessibilityNodeInfo activeRoot() {
        /*
         * getRootInActiveWindow() 可能返回智能侧边栏/PiP 的小浮窗（例如 43px
         * 宽），而不是用户正在看的主窗口。优先选 focused 的普通应用窗口；
         * 没有 focused 或 focused 太小时，选面积最大的应用窗口。
         */
        List<AccessibilityWindowInfo> windows = getWindows();
        AccessibilityWindowInfo 焦点窗口 = null;
        long 焦点面积 = 0;
        AccessibilityWindowInfo 最大窗口 = null;
        long 最大面积 = 0;
        if (windows != null) {
            Rect 窗口边界 = new Rect();
            for (AccessibilityWindowInfo window : windows) {
                if (window == null || !window.isActive()) {
                    continue;
                }
                int 类型 = window.getType();
                boolean 普通应用 =
                        类型 == AccessibilityWindowInfo.TYPE_APPLICATION;
                /* 最近任务等窗口是 TYPE_SYSTEM；只接受 focused 的系统窗口，
                 * 避免状态栏/导航栏盖过主应用。 */
                if (!普通应用 &&
                        !(类型 == AccessibilityWindowInfo.TYPE_SYSTEM &&
                          window.isFocused())) {
                    continue;
                }
                window.getBoundsInScreen(窗口边界);
                long 面积 = (long) 窗口边界.width() * 窗口边界.height();
                if (普通应用 && 面积 > 最大面积) {
                    最大面积 = 面积;
                    最大窗口 = window;
                }
                if (window.isFocused() && 面积 > 焦点面积) {
                    焦点面积 = 面积;
                    焦点窗口 = window;
                }
            }
        }
        Rect 屏幕 = screenBounds();
        long 屏幕面积 = (long) 屏幕.width() * 屏幕.height();
        AccessibilityWindowInfo 选择 = null;
        if (焦点窗口 != null && (屏幕面积 <= 0 ||
                焦点面积 >= 屏幕面积 / 4)) {
            选择 = 焦点窗口;
        } else if (最大窗口 != null) {
            选择 = 最大窗口;
        }
        if (选择 != null) {
            AccessibilityNodeInfo root = 选择.getRoot();
            if (root != null) {
                return root;
            }
        }
        return getRootInActiveWindow();
    }

    private static String 窗口类型名(int 类型) {
        switch (类型) {
            case AccessibilityWindowInfo.TYPE_APPLICATION:
                return "application";
            case AccessibilityWindowInfo.TYPE_INPUT_METHOD:
                return "input_method";
            case AccessibilityWindowInfo.TYPE_SYSTEM:
                return "system";
            case AccessibilityWindowInfo.TYPE_ACCESSIBILITY_OVERLAY:
                return "accessibility_overlay";
            case AccessibilityWindowInfo.TYPE_SPLIT_SCREEN_DIVIDER:
                return "split_divider";
            case AccessibilityWindowInfo.TYPE_MAGNIFICATION_OVERLAY:
                return "magnification";
            default:
                return "type" + 类型;
        }
    }

    private static final class 窗口快照 {
        final AccessibilityWindowInfo 窗口;
        final AccessibilityNodeInfo 根;
        final Rect 边界;
        final int 类型;
        final int 层级;
        final boolean 聚焦;
        final boolean 活动;
        final String 包名;
        final long 面积;

        窗口快照(AccessibilityWindowInfo 窗口, AccessibilityNodeInfo 根,
                Rect 边界, int 类型, int 层级, boolean 聚焦, boolean 活动,
                String 包名, long 面积) {
            this.窗口 = 窗口;
            this.根 = 根;
            this.边界 = 边界;
            this.类型 = 类型;
            this.层级 = 层级;
            this.聚焦 = 聚焦;
            this.活动 = 活动;
            this.包名 = 包名;
            this.面积 = 面积;
        }

        boolean 浮窗(Rect 屏幕) {
            return 类型 == AccessibilityWindowInfo.TYPE_APPLICATION &&
                    (边界.width() < 屏幕.width() ||
                     边界.height() < 屏幕.height());
        }
    }

    /*
     * 浮窗模式下 getRootInActiveWindow() 只给 Agent 自己的窗口。设备控制必须
     * 同时看到背后的应用，所以按窗口面积从大到小返回所有可交互窗口；默认
     * 跳过输入法和无障碍浮层，避免键盘/侧边栏把真正的应用节点挤掉。
     */
    private List<AccessibilityWindowInfo> 全部窗口列表() {
        List<AccessibilityWindowInfo> 全部 = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            android.util.SparseArray<List<AccessibilityWindowInfo>> 按显示 =
                    getWindowsOnAllDisplays();
            if (按显示 != null) {
                for (int 索引 = 0; 索引 < 按显示.size(); 索引++) {
                    List<AccessibilityWindowInfo> 列表 =
                            按显示.valueAt(索引);
                    if (列表 != null) {
                        全部.addAll(列表);
                    }
                }
            }
            return 全部;
        }
        List<AccessibilityWindowInfo> 旧 = getWindows();
        return 旧 == null ? 全部 : 旧;
    }

    private Rect screenBoundsFor(int 显示号) {
        if (显示号 == Display.DEFAULT_DISPLAY) {
            return screenBounds();
        }
        try {
            DisplayManager 管理器 = (DisplayManager) getSystemService(
                    DISPLAY_SERVICE);
            Display 显示 = 管理器 == null ? null : 管理器.getDisplay(显示号);
            if (显示 != null) {
                DisplayMetrics 指标 = new DisplayMetrics();
                显示.getRealMetrics(指标);
                return new Rect(0, 0, 指标.widthPixels, 指标.heightPixels);
            }
        } catch (Throwable ignored) {
        }
        return screenBounds();
    }

    private List<窗口快照> 窗口快照集(boolean 全部) {
        return 窗口快照集(全部, Display.DEFAULT_DISPLAY);
    }

    private List<窗口快照> 窗口快照集(boolean 全部, int 显示号) {
        List<窗口快照> 结果 = new ArrayList<>();
        List<AccessibilityWindowInfo> windows = 全部窗口列表();
        if (windows == null) {
            return 结果;
        }
        Rect 屏幕 = screenBoundsFor(显示号);
        long 屏幕面积 = (long) 屏幕.width() * 屏幕.height();
        boolean 有应用窗口 = false;
        for (AccessibilityWindowInfo window : windows) {
            if (window != null &&
                    window.getType() == AccessibilityWindowInfo.TYPE_APPLICATION) {
                有应用窗口 = true;
                break;
            }
        }
        Set<Integer> 已见 = new HashSet<>();
        for (AccessibilityWindowInfo window : windows) {
            if (window == null || !已见.add(window.getId())) {
                continue;
            }
            if (显示号 >= 0) {
                int 窗口显示 = Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                        ? window.getDisplayId() : Display.DEFAULT_DISPLAY;
                if (窗口显示 != 显示号) {
                    continue;
                }
            }
            int 类型 = window.getType();
            if (!全部) {
                if (类型 == AccessibilityWindowInfo.TYPE_APPLICATION) {
                    /* 应用窗口全部保留，包括 Agent 浮窗和背后应用。 */
                } else if (类型 == AccessibilityWindowInfo.TYPE_SYSTEM) {
                    if (!window.isFocused() && !window.isActive()) {
                        continue;
                    }
                } else if (类型 == AccessibilityWindowInfo.TYPE_INPUT_METHOD) {
                    if (有应用窗口) {
                        continue;
                    }
                } else {
                    continue;
                }
            }
            Rect 边界 = new Rect();
            window.getBoundsInScreen(边界);
            if (边界.width() <= 0 || 边界.height() <= 0) {
                continue;
            }
            long 面积 = (long) 边界.width() * 边界.height();
            if (!全部 && 面积 < Math.max(1L, 屏幕面积 / 100)) {
                continue;
            }
            AccessibilityNodeInfo 根;
            try {
                根 = window.getRoot();
            } catch (RuntimeException ignored) {
                continue;
            }
            if (根 == null) {
                continue;
            }
            String 包名 = String.valueOf(根.getPackageName());
            结果.add(new 窗口快照(window, 根, 边界, 类型, window.getLayer(),
                    window.isFocused(), window.isActive(), 包名, 面积));
        }
        结果.sort((甲, 乙) -> {
            int 面积比较 = Long.compare(乙.面积, 甲.面积);
            if (面积比较 != 0) {
                return 面积比较;
            }
            return Integer.compare(乙.层级, 甲.层级);
        });
        return 结果;
    }

    private static List<窗口快照> 聚焦优先(List<窗口快照> 窗口列表) {
        List<窗口快照> 排序 = new ArrayList<>(窗口列表);
        排序.sort((甲, 乙) -> {
            if (甲.聚焦 != 乙.聚焦) {
                return 甲.聚焦 ? -1 : 1;
            }
            int 面积比较 = Long.compare(乙.面积, 甲.面积);
            if (面积比较 != 0) {
                return 面积比较;
            }
            return Integer.compare(乙.层级, 甲.层级);
        });
        return 排序;
    }

    private static boolean 节点在屏内(AccessibilityNodeInfo node, Rect 屏幕) {
        if (node == null) {
            return false;
        }
        Rect 边界 = new Rect();
        node.getBoundsInScreen(边界);
        if (边界.width() <= 0 || 边界.height() <= 0) {
            return false;
        }
        if (!屏幕.contains(边界.centerX(), 边界.centerY())) {
            return false;
        }
        return 边界.right > 屏幕.left && 边界.left < 屏幕.right &&
                边界.bottom > 屏幕.top && 边界.top < 屏幕.bottom;
    }

    private static final class 可点节点 {
        AccessibilityNodeInfo 节点;
        int 深度;

        可点节点(AccessibilityNodeInfo 节点, int 深度) {
            this.节点 = 节点;
            this.深度 = 深度;
        }
    }

    private static 可点节点 找可点递归(AccessibilityNodeInfo 节点, float x,
                                      float y, int 深度, boolean 长按) {
        if (节点 == null || !节点.isVisibleToUser()) {
            return null;
        }
        Rect 边界 = new Rect();
        节点.getBoundsInScreen(边界);
        if (!边界.contains((int) x, (int) y)) {
            return null;
        }
        可点节点 最佳 = null;
        int 子数 = 节点.getChildCount();
        for (int 索引 = 0; 索引 < 子数; 索引++) {
            AccessibilityNodeInfo 子 = null;
            try {
                子 = 节点.getChild(索引);
            } catch (Throwable ignored) {
            }
            if (子 == null) {
                continue;
            }
            可点节点 候选 = 找可点递归(子, x, y, 深度 + 1, 长按);
            if (候选 != null && (最佳 == null || 候选.深度 > 最佳.深度)) {
                最佳 = 候选;
            }
        }
        boolean 可点 = 长按 ? 节点.isLongClickable() : 节点.isClickable();
        if (可点 && (最佳 == null || 深度 > 最佳.深度)) {
            最佳 = new 可点节点(节点, 深度);
        }
        return 最佳;
    }

    private AccessibilityNodeInfo 找可点节点(int 显示号, float x, float y,
                                            boolean 长按) {
        可点节点 最佳 = null;
        for (窗口快照 快照 : 窗口快照集(true, 显示号)) {
            可点节点 候选 = 找可点递归(快照.根, x, y, 0, 长按);
            if (候选 != null && (最佳 == null || 候选.深度 > 最佳.深度)) {
                最佳 = 候选;
            }
        }
        return 最佳 == null ? null : 最佳.节点;
    }

    private String virtualTap(JSONObject request) throws JSONException {
        int 显示号 = intField(request, "display", Display.DEFAULT_DISPLAY);
        double x = doubleField(request, "x", -1);
        double y = doubleField(request, "y", -1);
        boolean 长按 = boolField(request, "long_press", false);
        if (x < 0 || y < 0) {
            return error("invalid_point", "x and y are required");
        }
        AccessibilityNodeInfo 目标 = 找可点节点(显示号, (float) x, (float) y,
                                               长按);
        if (目标 == null) {
            return error("no_node",
                    "no clickable accessible node under the point; use "
                    + "device_virtual swipe/tap through input -d for "
                    + "self-drawn content");
        }
        boolean 成功 = 目标.performAction(
                长按 ? AccessibilityNodeInfo.ACTION_LONG_CLICK
                     : AccessibilityNodeInfo.ACTION_CLICK);
        if (!成功 && !长按) {
            目标.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
            成功 = 目标.performAction(AccessibilityNodeInfo.ACTION_CLICK);
        }
        if (!成功) {
            return error("click_failed",
                    "the node rejected the click action; use input -d");
        }
        Rect 边界 = new Rect();
        目标.getBoundsInScreen(边界);
        JSONObject 结果 = okObject();
        结果.put("action", 长按 ? "accessibility_long_click"
                               : "accessibility_click");
        结果.put("display", 显示号);
        结果.put("x", x);
        结果.put("y", y);
        结果.put("package", String.valueOf(目标.getPackageName()));
        结果.put("class", String.valueOf(目标.getClassName()));
        结果.put("text", 目标.getText() != null ? 目标.getText().toString() : "");
        结果.put("desc", 目标.getContentDescription() != null
                ? 目标.getContentDescription().toString() : "");
        结果.put("bounds", 边界.left + "," + 边界.top + "," +
                边界.right + "," + 边界.bottom);
        return 结果.toString();
    }

    private static final class 编辑节点 {
        AccessibilityNodeInfo 节点;
        boolean 聚焦;
        int 深度;

        编辑节点(AccessibilityNodeInfo 节点, boolean 聚焦, int 深度) {
            this.节点 = 节点;
            this.聚焦 = 聚焦;
            this.深度 = 深度;
        }
    }

    private static 编辑节点 找编辑递归(AccessibilityNodeInfo 节点, Rect 点,
                                      int 深度) {
        if (节点 == null || !节点.isVisibleToUser()) {
            return null;
        }
        Rect 边界 = new Rect();
        节点.getBoundsInScreen(边界);
        boolean 包含 = 点 == null || 边界.contains(点.centerX(), 点.centerY());
        if (!包含) {
            return null;
        }
        编辑节点 最佳 = null;
        int 子数 = 节点.getChildCount();
        for (int 索引 = 0; 索引 < 子数; 索引++) {
            AccessibilityNodeInfo 子 = null;
            try {
                子 = 节点.getChild(索引);
            } catch (Throwable ignored) {
            }
            if (子 == null) {
                continue;
            }
            编辑节点 候选 = 找编辑递归(子, 点, 深度 + 1);
            if (候选 != null &&
                (最佳 == null || (候选.聚焦 && !最佳.聚焦) ||
                 (候选.聚焦 == 最佳.聚焦 && 候选.深度 > 最佳.深度))) {
                最佳 = 候选;
            }
        }
        if (节点.isEditable() && (最佳 == null || 节点.isFocused())) {
            最佳 = new 编辑节点(节点, 节点.isFocused(), 深度);
        }
        return 最佳;
    }

    private AccessibilityNodeInfo 找编辑节点(int 显示号, Rect 点) {
        编辑节点 最佳 = null;
        for (窗口快照 快照 : 窗口快照集(true, 显示号)) {
            编辑节点 候选 = 找编辑递归(快照.根, 点, 0);
            if (候选 != null &&
                (最佳 == null || (候选.聚焦 && !最佳.聚焦) ||
                 (候选.聚焦 == 最佳.聚焦 && 候选.深度 > 最佳.深度))) {
                最佳 = 候选;
            }
        }
        return 最佳 == null ? null : 最佳.节点;
    }

    private String virtualType(JSONObject request) throws JSONException {
        int 显示号 = intField(request, "display", Display.DEFAULT_DISPLAY);
        String 文本 = strField(request, "text");
        if (文本 == null) {
            return error("missing_text", "text is required");
        }
        Rect 点 = null;
        if (request.has("x") && request.has("y")) {
            点 = new Rect((int) doubleField(request, "x", 0),
                          (int) doubleField(request, "y", 0),
                          (int) doubleField(request, "x", 0) + 1,
                          (int) doubleField(request, "y", 0) + 1);
        }
        AccessibilityNodeInfo 目标 = 找编辑节点(显示号, 点);
        if (目标 == null) {
            return error("no_editable",
                    "no editable accessible node on this display; use "
                    + "input -d text for ASCII on self-drawn fields");
        }
        try {
            目标.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
        } catch (Throwable ignored) {
        }
        android.os.Bundle 参数 = new android.os.Bundle();
        参数.putCharSequence(
                AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE,
                文本);
        boolean 成功 = 目标.performAction(
                AccessibilityNodeInfo.ACTION_SET_TEXT, 参数);
        if (!成功) {
            目标.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
            成功 = 目标.performAction(
                    AccessibilityNodeInfo.ACTION_SET_TEXT, 参数);
        }
        if (!成功) {
            return error("set_text_failed",
                    "the editable node rejected ACTION_SET_TEXT; use "
                    + "input -d text for ASCII");
        }
        JSONObject 结果 = okObject();
        结果.put("action", "accessibility_set_text");
        结果.put("display", 显示号);
        结果.put("text_length", 文本.length());
        结果.put("package", String.valueOf(目标.getPackageName()));
        结果.put("class", String.valueOf(目标.getClassName()));
        return 结果.toString();
    }

    private String info() throws JSONException {
        Rect bounds = screenBounds();
        JSONObject result = okObject();
        result.put("model", Build.MODEL);
        result.put("brand", Build.BRAND);
        result.put("android", Build.VERSION.RELEASE);
        result.put("sdk", Build.VERSION.SDK_INT);
        result.put("width", bounds.width());
        result.put("height", bounds.height());
        result.put("density", getResources().getDisplayMetrics().densityDpi);
        result.put("rotation", rotation());
        AccessibilityNodeInfo root = activeRoot();
        result.put("package", root != null ? String.valueOf(root.getPackageName()) : "");
        result.put("window_package", 最近窗口包);
        result.put("window_class", 最近窗口类);
        if (最近窗口类.endsWith("Activity") ||
                最近窗口类.contains(".activity.")) {
            result.put("activity", 最近窗口类);
        }
        return result.toString();
    }

    /* ---------------------------- UI 层级 ---------------------------- */

    private static final class DumpState {
        final StringBuilder text = new StringBuilder();
        final int max;
        final boolean all;
        final int screenWidth;
        final int screenHeight;
        int visited;
        int shown;
        int outOfBounds;
        int skipped;
        int 窄工作区宽度;
        final Set<String> 已见 = new HashSet<>();
        boolean truncated;
        String lastPackage;

        DumpState(int max, boolean all, int screenWidth, int screenHeight) {
            this.max = max;
            this.all = all;
            this.screenWidth = screenWidth;
            this.screenHeight = screenHeight;
        }
    }

    private String ui(JSONObject request) throws JSONException {
        boolean all = boolField(request, "all", false);
        int max = intField(request, "max_nodes", 300);
        if (max <= 0) max = 300;
        if (max > 最大节点) max = 最大节点;
        int 显示号 = intField(request, "display", Display.DEFAULT_DISPLAY);
        Rect bounds = screenBoundsFor(显示号);
        List<窗口快照> 原始窗口 = 窗口快照集(all, 显示号);
        List<窗口快照> 窗口列表 = 原始窗口;
        String 包名 = strField(request, "package");
        if (包名 != null) {
            List<窗口快照> 过滤 = new ArrayList<>();
            for (窗口快照 快照 : 原始窗口) {
                if (包名.equals(快照.包名)) {
                    过滤.add(快照);
                }
            }
            窗口列表 = 过滤;
        }
        if (窗口列表.isEmpty() && 包名 != null) {
            StringBuilder 已有 = new StringBuilder();
            Set<String> 已列 = new HashSet<>();
            for (窗口快照 快照 : 原始窗口) {
                if (!已列.add(快照.包名)) {
                    continue;
                }
                if (已有.length() > 0) {
                    已有.append(", ");
                }
                已有.append(快照.包名);
            }
            return error("no_window",
                    "没有包名为 " + 包名 + " 的可读窗口；当前窗口：" +
                    (已有.length() > 0 ? 已有.toString() : "无"));
        }
        AccessibilityNodeInfo root = null;
        窗口快照 主窗口 = null;
        if (!窗口列表.isEmpty()) {
            主窗口 = 窗口列表.get(0);
            root = 主窗口.根;
        } else {
            root = activeRoot();
        }
        if (root == null) {
            return error("no_root", "无法读取当前窗口；请解锁屏幕后重试。");
        }
        DumpState state = new DumpState(max, all, bounds.width(),
                bounds.height());
        state.text.append("# ui backend=accessibility display=")
                .append(显示号)
                .append(" rotation=").append(rotation())
                .append(" screen=").append(bounds.width()).append('x')
                .append(bounds.height())
                .append(" windows=").append(窗口列表.size());
        if (包名 != null) {
            state.text.append(" windows_total=").append(原始窗口.size());
        }
        state.text.append(" package=")
                .append(String.valueOf(root.getPackageName()));
        if (主窗口 != null && 主窗口.浮窗(bounds)) {
            state.text.append(" floating=true");
        }
        state.text.append('\n');
        state.text.append("# windows are listed largest first; each block starts ")
                .append("with # window, so the floating Agent window and the ")
                .append("app behind it can be distinguished\n");
        state.text.append("# format: [index] class text=\"...\" id=\"...\" ")
                .append("bounds=left,top,right,bottom flags; tap the center of ")
                .append("bounds or use device_tap_text; nodes marked ")
                .append("out-of-bounds have unusable coordinates\n");
        if (窗口列表.isEmpty()) {
            AccessibilityWindowInfo 窗口 = root.getWindow();
            if (窗口 != null) {
                Rect 窗口边界 = new Rect();
                窗口.getBoundsInScreen(窗口边界);
                state.text.append("# window 1/1 type=")
                        .append(窗口类型名(窗口.getType()))
                        .append(" bounds=").append(窗口边界.left).append(',')
                        .append(窗口边界.top).append(',')
                        .append(窗口边界.right).append(',')
                        .append(窗口边界.bottom);
                if (窗口边界.width() < bounds.width() ||
                        窗口边界.height() < bounds.height()) {
                    state.text.append(" floating=true");
                }
                state.text.append('\n');
            }
            dumpNode(root, 0, state);
        } else {
            int 序号 = 0;
            for (窗口快照 快照 : 窗口列表) {
                序号++;
                state.lastPackage = null;
                state.text.append("# window ").append(序号).append('/')
                        .append(窗口列表.size())
                        .append(" type=").append(窗口类型名(快照.类型))
                        .append(" display=")
                        .append(Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                                ? 快照.窗口.getDisplayId()
                                : Display.DEFAULT_DISPLAY)
                        .append(" package=").append(快照.包名)
                        .append(" layer=").append(快照.层级)
                        .append(" focused=").append(快照.聚焦)
                        .append(" active=").append(快照.活动)
                        .append(" bounds=").append(快照.边界.left).append(',')
                        .append(快照.边界.top).append(',')
                        .append(快照.边界.right).append(',')
                        .append(快照.边界.bottom);
                if (快照.浮窗(bounds)) {
                    state.text.append(" floating=true");
                }
                state.text.append('\n');
                dumpNode(快照.根, 0, state);
            }
        }
        if (state.skipped > 0) {
            state.text.append("# skipped ").append(state.skipped)
                    .append(" zero-size/duplicate node(s); their coordinates ")
                    .append("are unusable\n");
        }
        if (state.outOfBounds > 0) {
            state.text.append("# warning: ").append(state.outOfBounds)
                    .append(" node(s) had unusable/out-of-screen bounds; ")
                    .append("do not tap those nodes\n");
        }
        if (state.窄工作区宽度 > 0) {
            state.text.append("# warning: launcher workspace reports only ")
                    .append(state.窄工作区宽度)
                    .append("px width; this is a launcher accessibility bug, ")
                    .append("not an Agent coordinate. Reopen the launcher or ")
                    .append("use device_open before tapping desktop icons\n");
        }
        if (state.truncated ||
                state.visited > state.shown + state.skipped) {
            state.text.append("# truncated: showing ").append(state.shown)
                    .append(" of ").append(state.visited)
                    .append(" nodes (raise max_nodes or set all=true)\n");
        }
        boolean 有可读文本 = java.util.regex.Pattern
                .compile("(?:text|desc)=\"[^\"]+\"")
                .matcher(state.text)
                .find();
        if (!有可读文本) {
            state.text.append("# hint: this window has no readable text "
                    + "(self-drawn/canvas). If you can read images, call "
                    + "device_screenshot with attach=true, then tap "
                    + "coordinates from the screenshot.\n");
        }
        if (state.text.indexOf(" row=") >= 0) {
            state.text.append("# list hint: list items carry row=i "
                    + "(1-based); a scrollable container may carry "
                    + "collection rows=n. After scrolling, compare row "
                    + "numbers to avoid re-reading the same rows; if the "
                    + "total is unknown, keep a seen-text set instead.\n");
        }
        JSONObject result = okObject();
        result.put("text", state.text.toString());
        result.put("width", bounds.width());
        result.put("height", bounds.height());
        result.put("rotation", rotation());
        result.put("package", String.valueOf(root.getPackageName()));
        result.put("windows", 窗口列表.size());
        if (包名 != null) {
            result.put("windows_total", 原始窗口.size());
        }
        return result.toString();
    }

    private static boolean 无意义描述(CharSequence value) {
        if (value == null) {
            return false;
        }
        /* ColorOS 最近任务的 ListView 即使在有任务卡时也会把 content-desc
         * 写成“无最近任务”，直接展示会让模型误判。 */
        return "无最近任务".contentEquals(value);
    }

    private static boolean interesting(AccessibilityNodeInfo node) {
        boolean 有描述 = !empty(node.getContentDescription()) &&
                !无意义描述(node.getContentDescription());
        return !empty(node.getText()) || 有描述 ||
                !empty(node.getViewIdResourceName()) || node.isClickable() ||
                node.isLongClickable() || node.isScrollable() || node.isEditable() ||
                node.isFocused() || node.isSelected() || node.isCheckable();
    }

    private static boolean empty(CharSequence value) {
        return value == null || value.length() == 0;
    }

    private static String 清洗文本(String value) {
        if (value == null || value.isEmpty()) {
            return "";
        }
        if (value.indexOf('\0') < 0) {
            return value;
        }
        return value.replace("\0", "");
    }

    private static String textOf(CharSequence value) {
        return value == null ? "" : 清洗文本(value.toString());
    }

    private void dumpNode(AccessibilityNodeInfo node, int depth, DumpState state) {
        if (node == null) {
            return;
        }
        state.visited++;
        Rect bounds = new Rect();
        node.getBoundsInScreen(bounds);
        boolean visible = node.isVisibleToUser();
        /* 回收/虚拟化视图会给出负宽高或比屏幕大几个数量级的坐标；
         * all=true 也不能把这些节点当成可点击目标暴露给模型。 */
        boolean usable = bounds.width() > 0 && bounds.height() > 0 &&
                bounds.width() <= Math.max(state.screenWidth, 1) * 4 &&
                bounds.height() <= Math.max(state.screenHeight, 1) * 4;
        boolean show = visible && usable && (state.all || interesting(node));
        if (!visible || !usable) {
            state.skipped++;
            show = false;
        }
        if (show && !state.all) {
            String 键 = String.valueOf(node.getClassName()) + "\u0001" +
                    textOf(node.getText()) + "\u0001" +
                    textOf(node.getContentDescription()) + "\u0001" +
                    String.valueOf(node.getViewIdResourceName()) + "\u0001" +
                    bounds.left + "," + bounds.top + "," +
                    bounds.right + "," + bounds.bottom;
            if (!state.已见.add(键)) {
                state.skipped++;
                show = false;
            }
        }
        if (show && state.shown < state.max &&
                state.text.length() < 最大文本字节) {
            int indent = Math.min(depth, 12);
            for (int index = 0; index < indent; index++) {
                state.text.append("  ");
            }
            state.text.append('[').append(state.shown).append("] ")
                    .append(node.getClassName() == null ? "node" :
                            node.getClassName());
            CharSequence text = node.getText();
            if (!empty(text)) {
                state.text.append(" text=\"");
                escape(state.text, text.toString());
                state.text.append('"');
            }
            CharSequence desc = node.getContentDescription();
            if (!empty(desc)) {
                state.text.append(" desc=\"");
                escape(state.text, desc.toString());
                state.text.append('"');
            }
            String id = node.getViewIdResourceName();
            if (id != null && !id.isEmpty()) {
                state.text.append(" id=\"");
                escape(state.text, id);
                state.text.append('"');
                if (state.窄工作区宽度 == 0 && id.contains("workspace") &&
                        bounds.width() > 0 &&
                        bounds.width() < state.screenWidth / 4) {
                    state.窄工作区宽度 = bounds.width();
                }
            }
            String packageName = String.valueOf(node.getPackageName());
            if (!packageName.isEmpty() && !packageName.equals(state.lastPackage)) {
                state.text.append(" pkg=\"");
                escape(state.text, packageName);
                state.text.append('"');
                state.lastPackage = packageName;
            }
            state.text.append(" bounds=").append(bounds.left).append(',')
                    .append(bounds.top).append(',').append(bounds.right)
                    .append(',').append(bounds.bottom);
            AccessibilityNodeInfo.CollectionItemInfo 列表项 =
                    node.getCollectionItemInfo();
            if (列表项 != null) {
                int row = 列表项.getRowIndex();
                int column = 列表项.getColumnIndex();
                if (row >= 0) {
                    state.text.append(" row=").append(row + 1);
                }
                if (column > 0) {
                    state.text.append(" col=").append(column + 1);
                }
            }
            AccessibilityNodeInfo.CollectionInfo 集合 =
                    node.getCollectionInfo();
            if (集合 != null) {
                int rows = 集合.getRowCount();
                int columns = 集合.getColumnCount();
                state.text.append(" collection");
                if (rows > 0) {
                    state.text.append(" rows=").append(rows);
                }
                if (columns > 0) {
                    state.text.append(" cols=").append(columns);
                }
            }
            if (bounds.width() <= 0 || bounds.height() <= 0 ||
                    bounds.left < 0 || bounds.top < 0 ||
                    bounds.right > state.screenWidth ||
                    bounds.bottom > state.screenHeight ||
                    bounds.right <= 0 || bounds.bottom <= 0 ||
                    bounds.left >= state.screenWidth ||
                    bounds.top >= state.screenHeight) {
                state.outOfBounds++;
                state.text.append(" out-of-bounds");
            }
            if (node.isClickable()) state.text.append(" clickable");
            if (node.isLongClickable()) state.text.append(" long-clickable");
            if (node.isScrollable()) state.text.append(" scrollable");
            if (node.isEditable()) state.text.append(" editable");
            if (node.isFocused()) state.text.append(" focused");
            if (node.isSelected()) state.text.append(" selected");
            if (node.isCheckable() && node.isChecked()) state.text.append(" checked");
            if (node.isPassword()) state.text.append(" password");
            if (!node.isEnabled()) state.text.append(" disabled");
            state.text.append('\n');
            state.shown++;
            if (state.text.length() >= 最大文本字节) {
                state.truncated = true;
            }
        }
        int children = node.getChildCount();
        for (int index = 0; index < children; index++) {
            AccessibilityNodeInfo child = node.getChild(index);
            if (child != null) {
                dumpNode(child, depth + 1, state);
            }
        }
    }

    private static void escape(StringBuilder out, String value) {
        for (int index = 0; index < value.length(); index++) {
            char ch = value.charAt(index);
            switch (ch) {
                case '\0': break;
                case '\n': out.append("\\n"); break;
                case '\r': out.append("\\r"); break;
                case '\t': out.append("\\t"); break;
                case '"': out.append("\\\""); break;
                case '\\': out.append("\\\\"); break;
                default: out.append(ch); break;
            }
        }
    }

    /* ---------------------------- 手势 ---------------------------- */

    private boolean gesture(GestureDescription description, long timeoutMs)
            throws Exception {
        final CountDownLatch latch = new CountDownLatch(1);
        final AtomicBoolean completed = new AtomicBoolean(false);
        final Handler main = new Handler(Looper.getMainLooper());
        Runnable action = () -> {
            boolean dispatched = dispatchGesture(description,
                    new GestureResultCallback() {
                        @Override
                        public void onCompleted(GestureDescription gesture) {
                            completed.set(true);
                            latch.countDown();
                        }

                        @Override
                        public void onCancelled(GestureDescription gesture) {
                            completed.set(false);
                            latch.countDown();
                        }
                    }, null);
            if (!dispatched) {
                completed.set(false);
                latch.countDown();
            }
        };
        for (int attempt = 0; attempt < 3; attempt++) {
            main.post(action);
            boolean done = latch.await(Math.max(1000, timeoutMs),
                    TimeUnit.MILLISECONDS);
            if (done) {
                return completed.get();
            }
            if (attempt < 2) {
                Thread.sleep(120);
            }
        }
        return false;
    }

    private boolean gesture(Path path, long durationMs) throws Exception {
        GestureDescription.Builder builder = new GestureDescription.Builder();
        builder.addStroke(new GestureDescription.StrokeDescription(
                path, 0, Math.max(1, durationMs)));
        return gesture(builder.build(), durationMs + 3000);
    }

    private boolean tapPoint(int x, int y) throws Exception {
        Path path = new Path();
        path.moveTo(x, y);
        path.lineTo(x + 1, y + 1);
        return gesture(path, 60);
    }

    private String tap(JSONObject request) throws Exception {
        int x = intField(request, "x", -1);
        int y = intField(request, "y", -1);
        if (x < 0 || y < 0) {
            return error("invalid_args", "tap requires x and y");
        }
        Rect screen = screenBounds();
        if (!screen.contains(x, y)) {
            return error("out_of_bounds",
                    "tap 坐标不在屏幕内：屏幕 " + screen.width() + "x" +
                    screen.height());
        }
        /* 弹窗/窗口入场动画期间注入的第一次手势容易被系统吞掉。 */
        try {
            Thread.sleep(100);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
        if (!tapPoint(x, y)) {
            return error("gesture_failed", "无法注入点击手势");
        }
        JSONObject result = okObject();
        result.put("action", "tap");
        result.put("x", x);
        result.put("y", y);
        return result.toString();
    }

    private String longPress(JSONObject request) throws Exception {
        int x = intField(request, "x", -1);
        int y = intField(request, "y", -1);
        int duration = intField(request, "duration_ms", 800);
        if (x < 0 || y < 0) {
            return error("invalid_args", "long_press requires x and y");
        }
        Rect 屏幕 = screenBounds();
        if (!屏幕.contains(x, y)) {
            return error("out_of_bounds",
                    "long_press 坐标不在屏幕内：屏幕 " + 屏幕.width() + "x" +
                            屏幕.height());
        }
        duration = Math.max(300, Math.min(10000, duration));
        Path path = new Path();
        path.moveTo(x, y);
        path.lineTo(x + 1, y + 1);
        if (!gesture(path, duration)) {
            return error("gesture_failed", "无法注入长按手势");
        }
        JSONObject result = okObject();
        result.put("action", "long_press");
        result.put("x", x);
        result.put("y", y);
        result.put("duration_ms", duration);
        return result.toString();
    }

    private static int[] 限制到屏幕(Rect 屏幕, int x, int y) {
        return new int[]{
                Math.max(屏幕.left, Math.min(屏幕.right - 1, x)),
                Math.max(屏幕.top, Math.min(屏幕.bottom - 1, y))
        };
    }

    /* 末点贴边时向内取 1px，避免 hold 段路径长度为 0 被系统当成 tap。 */
    private static int[] 停留偏移(Rect 屏幕, int x, int y) {
        int 横移 = x < 屏幕.right - 1 ? 1 : (x > 屏幕.left ? -1 : 0);
        int 纵移 = 横移 == 0
                ? (y < 屏幕.bottom - 1 ? 1 : (y > 屏幕.top ? -1 : 0))
                : 0;
        return new int[]{x + 横移, y + 纵移};
    }

    private String swipe(JSONObject request) throws Exception {
        int x1 = intField(request, "x1", -1);
        int y1 = intField(request, "y1", -1);
        int x2 = intField(request, "x2", -1);
        int y2 = intField(request, "y2", -1);
        int duration = intField(request, "duration_ms", 300);
        int holdMs = intField(request, "hold_ms", 0);
        JSONArray 请求点 = request.optJSONArray("points");
        Rect 屏幕 = screenBounds();
        List<int[]> 点 = new ArrayList<>();
        if (请求点 != null) {
            for (int index = 0; index < 请求点.length(); index++) {
                int x = -1;
                int y = -1;
                JSONArray 坐标 = 请求点.optJSONArray(index);
                if (坐标 != null) {
                    x = 坐标.optInt(0, -1);
                    y = 坐标.optInt(1, -1);
                } else {
                    JSONObject 对象 = 请求点.optJSONObject(index);
                    if (对象 != null) {
                        x = 对象.optInt("x", -1);
                        y = 对象.optInt("y", -1);
                    }
                }
                if (x < 0 || y < 0 || x > 20000 || y > 20000) {
                    return error("invalid_args",
                            "points[" + index + "] must be [x,y] or {x,y} " +
                                    "with coordinates in 0..20000");
                }
                点.add(限制到屏幕(屏幕, x, y));
            }
        } else {
            if (x1 < 0 || y1 < 0 || x2 < 0 || y2 < 0 ||
                    x1 > 20000 || y1 > 20000 || x2 > 20000 || y2 > 20000) {
                return error("invalid_args", "swipe requires x1,y1,x2,y2");
            }
            点.add(限制到屏幕(屏幕, x1, y1));
            点.add(限制到屏幕(屏幕, x2, y2));
        }
        if (点.size() < 2 || 点.size() > 16) {
            return error("invalid_args", "swipe needs 2..16 points");
        }
        /* 去掉连续重复点；系统会把零长度段当作 tap。 */
        List<int[]> 有效点 = new ArrayList<>();
        for (int[] 当前 : 点) {
            int[] 上一个 = 有效点.isEmpty() ? null
                    : 有效点.get(有效点.size() - 1);
            if (上一个 != null && 上一个[0] == 当前[0] &&
                    上一个[1] == 当前[1]) {
                continue;
            }
            有效点.add(当前);
        }
        duration = Math.max(50, Math.min(5000, duration));
        holdMs = Math.max(0, Math.min(5000, holdMs));
        if (有效点.size() < 2) {
            if (holdMs <= 0) {
                return error("invalid_args",
                        "swipe path has zero length; use device_long_press " +
                                "for a single point");
            }
            int[] 末点 = 有效点.get(0);
            int[] 偏移 = 停留偏移(屏幕, 末点[0], 末点[1]);
            Path 路径 = new Path();
            路径.moveTo(末点[0], 末点[1]);
            路径.lineTo(偏移[0], 偏移[1]);
            if (!gesture(路径, holdMs)) {
                return error("gesture_failed", "无法注入停留手势");
            }
            JSONObject result = okObject();
            result.put("action", "swipe");
            result.put("method", "gesture");
            result.put("points", new JSONArray()
                    .put(new JSONArray().put(末点[0]).put(末点[1])));
            result.put("segments", 0);
            result.put("hold_ms", holdMs);
            result.put("duration_ms", 0);
            result.put("total_ms", holdMs);
            return result.toString();
        }
        double 总长 = 0;
        for (int index = 1; index < 有效点.size(); index++) {
            int[] 前 = 有效点.get(index - 1);
            int[] 后 = 有效点.get(index);
            总长 += Math.hypot(后[0] - 前[0], 后[1] - 前[1]);
        }
        long[] 段时长 = new long[有效点.size() - 1];
        long 已分配 = 0;
        for (int index = 1; index < 有效点.size(); index++) {
            int[] 前 = 有效点.get(index - 1);
            int[] 后 = 有效点.get(index);
            double 段长 = Math.hypot(后[0] - 前[0], 后[1] - 前[1]);
            段时长[index - 1] = Math.max(1,
                    Math.round(duration * (总长 > 0 ? 段长 / 总长 : 0)));
            已分配 += 段时长[index - 1];
        }
        if (已分配 != duration) {
            段时长[段时长.length - 1] += duration - 已分配;
            if (段时长[段时长.length - 1] < 1) {
                段时长[段时长.length - 1] = 1;
            }
        }
        GestureDescription.Builder 构造器 = new GestureDescription.Builder();
        GestureDescription.StrokeDescription 上一段 = null;
        long 起始时间 = 0;
        for (int index = 1; index < 有效点.size(); index++) {
            int[] 前 = 有效点.get(index - 1);
            int[] 后 = 有效点.get(index);
            boolean 继续 = index + 1 < 有效点.size() || holdMs > 0;
            Path 路径 = new Path();
            路径.moveTo(前[0], 前[1]);
            路径.lineTo(后[0], 后[1]);
            if (上一段 == null) {
                上一段 = new GestureDescription.StrokeDescription(
                        路径, 起始时间, 段时长[index - 1], 继续);
                构造器.addStroke(上一段);
            } else {
                /* 续段必须从上一段结束时刻开始；全部传 0 会让时间轴重叠，
                 * 系统直接取消手势。 */
                上一段 = 上一段.continueStroke(
                        路径, 起始时间, 段时长[index - 1], 继续);
                构造器.addStroke(上一段);
            }
            起始时间 += 段时长[index - 1];
        }
        if (holdMs > 0) {
            int[] 末点 = 有效点.get(有效点.size() - 1);
            int[] 偏移 = 停留偏移(屏幕, 末点[0], 末点[1]);
            Path 停留 = new Path();
            停留.moveTo(末点[0], 末点[1]);
            停留.lineTo(偏移[0], 偏移[1]);
            上一段 = 上一段.continueStroke(停留, 起始时间, holdMs, false);
            构造器.addStroke(上一段);
        }
        if (!gesture(构造器.build(), duration + holdMs + 3000)) {
            return error("gesture_failed", "无法注入滑动手势");
        }
        JSONArray 报告点 = new JSONArray();
        for (int[] 坐标 : 有效点) {
            报告点.put(new JSONArray().put(坐标[0]).put(坐标[1]));
        }
        int[] 起点 = 有效点.get(0);
        int[] 终点 = 有效点.get(有效点.size() - 1);
        JSONObject result = okObject();
        result.put("action", "swipe");
        result.put("method", "gesture");
        result.put("points", 报告点);
        result.put("x1", 起点[0]);
        result.put("y1", 起点[1]);
        result.put("x2", 终点[0]);
        result.put("y2", 终点[1]);
        result.put("segments", 有效点.size() - 1);
        result.put("duration_ms", duration);
        result.put("hold_ms", holdMs);
        result.put("total_ms", duration + holdMs);
        return result.toString();
    }

    private 窗口快照 选择滚动窗口(String 包名) {
        List<窗口快照> 窗口列表 = 窗口快照集(false);
        if (包名 != null) {
            窗口快照 最佳 = null;
            for (窗口快照 快照 : 窗口列表) {
                if (包名.equals(快照.包名) &&
                        (最佳 == null || 快照.面积 > 最佳.面积)) {
                    最佳 = 快照;
                }
            }
            return 最佳;
        }
        String 自身 = getPackageName();
        /* 浮窗模式下优先滚动背后的前台应用，而不是 Agent 自己的小窗；
         * 想滚动 Agent 窗口时显式传 package。 */
        for (窗口快照 快照 : 窗口列表) {
            if (快照.聚焦 && !自身.equals(快照.包名)) {
                return 快照;
            }
        }
        for (窗口快照 快照 : 窗口列表) {
            if (快照.类型 == AccessibilityWindowInfo.TYPE_APPLICATION) {
                return 快照;
            }
        }
        for (窗口快照 快照 : 窗口列表) {
            if (快照.聚焦) {
                return 快照;
            }
        }
        return null;
    }

    private String scroll(JSONObject request) throws Exception {
        String direction = request.optString("direction", "up");
        String 包名 = strField(request, "package");
        int percent = intField(request, "percent", 60);
        int duration = intField(request, "duration_ms", 350);
        percent = Math.max(10, Math.min(90, percent));
        duration = Math.max(50, Math.min(5000, duration));
        Rect 屏幕 = screenBounds();
        Rect bounds = new Rect(屏幕);
        Rect 窗口边界 = null;
        窗口快照 窗口 = 选择滚动窗口(包名);
        String 窗口包名 = "";
        if (窗口 != null) {
            窗口边界 = new Rect(窗口.边界);
            bounds = new Rect(窗口边界);
            窗口包名 = 窗口.包名;
            if (!bounds.intersect(屏幕)) {
                return error("invalid_window",
                        "目标窗口完全在屏幕外：" + 窗口边界.left + "," +
                        窗口边界.top + "," + 窗口边界.right + "," +
                        窗口边界.bottom);
            }
        } else if (包名 != null) {
            return error("no_window",
                    "没有包名为 " + 包名 + " 的可滚动窗口；先用 device_ui " +
                    "查看当前窗口列表");
        }
        if (bounds.width() < 20 || bounds.height() < 20) {
            return error("invalid_window", "目标窗口太小，无法滚动");
        }
        int left = bounds.left + 1;
        int right = bounds.right - 1;
        int top = bounds.top + 1;
        int bottom = bounds.bottom - 1;
        int centerX = bounds.centerX();
        int centerY = bounds.centerY();
        int distance = direction.startsWith("l") || direction.startsWith("r")
                ? bounds.width() * percent / 100
                : bounds.height() * percent / 100;
        int x1 = centerX;
        int y1 = centerY;
        int x2 = centerX;
        int y2 = centerY;
        switch (direction) {
            case "up":
                y1 = top + bounds.height() * 3 / 4;
                y2 = y1 - distance;
                break;
            case "down":
                y1 = top + bounds.height() / 4;
                y2 = y1 + distance;
                break;
            case "left":
                x1 = left + bounds.width() * 3 / 4;
                x2 = x1 - distance;
                break;
            case "right":
                x1 = left + bounds.width() / 4;
                x2 = x1 + distance;
                break;
            default:
                return error("invalid_args", "direction must be up/down/left/right");
        }
        x1 = Math.max(left, Math.min(right, x1));
        y1 = Math.max(top, Math.min(bottom, y1));
        x2 = Math.max(left, Math.min(right, x2));
        y2 = Math.max(top, Math.min(bottom, y2));
        Path path = new Path();
        path.moveTo(x1, y1);
        path.lineTo(x2, y2);
        if (!gesture(path, duration)) {
            return error("gesture_failed", "无法注入滚动手势");
        }
        JSONObject result = okObject();
        result.put("action", "scroll");
        result.put("direction", direction);
        result.put("x1", x1);
        result.put("y1", y1);
        result.put("x2", x2);
        result.put("y2", y2);
        result.put("package", 窗口包名);
        Rect 报告边界 = 窗口边界 != null ? 窗口边界 : bounds;
        result.put("window_bounds", 报告边界.left + "," + 报告边界.top + "," +
                报告边界.right + "," + 报告边界.bottom);
        return result.toString();
    }

    /* ---------------------------- 文本定位点击 ---------------------------- */

    private static boolean containsIgnoreCase(String value, String target) {
        if (value == null || target == null) {
            return false;
        }
        return value.toLowerCase(Locale.ROOT)
                .contains(target.toLowerCase(Locale.ROOT));
    }

    private static boolean matches(AccessibilityNodeInfo node, String text,
                                   String id, String desc, boolean exact) {
        boolean has = false;
        if (text != null) {
            has = true;
            String nodeText = textOf(node.getText());
            String nodeDesc = textOf(node.getContentDescription());
            boolean hit = exact
                    ? text.equals(nodeText) || text.equals(nodeDesc)
                    : containsIgnoreCase(nodeText, text) ||
                      containsIgnoreCase(nodeDesc, text);
            if (!hit) {
                return false;
            }
        }
        if (id != null) {
            has = true;
            String viewId = node.getViewIdResourceName();
            if (viewId == null ||
                    (!viewId.equals(id) && !viewId.endsWith(id))) {
                return false;
            }
        }
        if (desc != null) {
            has = true;
            String nodeDesc = textOf(node.getContentDescription());
            boolean hit = exact ? desc.equals(nodeDesc)
                    : containsIgnoreCase(nodeDesc, desc);
            if (!hit) {
                return false;
            }
        }
        return has;
    }

    private static AccessibilityNodeInfo findClickable(AccessibilityNodeInfo node) {
        AccessibilityNodeInfo current = node;
        while (current != null) {
            if (current.isClickable() && current.isEnabled()) {
                return current;
            }
            current = current.getParent();
        }
        return node;
    }

    private AccessibilityNodeInfo findUsableMatch(AccessibilityNodeInfo node,
                                                  String text, String id,
                                                  String desc, boolean exact,
                                                  int wanted, int[] seen,
                                                  int[] offscreen,
                                                  List<String> candidates,
                                                  Rect screen,
                                                  boolean 只接受可点击) {
        if (node == null) {
            return null;
        }
        if (matches(node, text, id, desc, exact)) {
            if (节点在屏内(node, screen)) {
                AccessibilityNodeInfo 目标 = findClickable(node);
                boolean 可点击 = 目标 != null &&
                        目标.isClickable() && 目标.isEnabled();
                if (!只接受可点击 || 可点击) {
                    if (seen[0] == wanted) {
                        return node;
                    }
                    seen[0]++;
                }
            } else {
                /* 桌面第二页、被折叠的列表项等节点仍能被无障碍树看到，但
                 * 坐标在屏幕外；点它们会点到别的窗口或直接失败。 */
                offscreen[0]++;
            }
        } else if (candidates.size() < 8) {
            String value = textOf(node.getText());
            if (value.isEmpty()) {
                value = textOf(node.getContentDescription());
            }
            if (!value.isEmpty() && !candidates.contains(value)) {
                candidates.add(value);
            }
        }
        int children = node.getChildCount();
        for (int index = 0; index < children; index++) {
            AccessibilityNodeInfo child = node.getChild(index);
            AccessibilityNodeInfo found = findUsableMatch(child, text, id,
                    desc, exact, wanted, seen, offscreen, candidates, screen,
                    只接受可点击);
            if (found != null) {
                return found;
            }
        }
        return null;
    }

    private Rect 贴边任务卡边界(AccessibilityNodeInfo node, Rect 屏幕) {
        AccessibilityNodeInfo current = node;
        for (int depth = 0; current != null && depth < 8; depth++) {
            Rect 边界 = new Rect();
            current.getBoundsInScreen(边界);
            if (边界.height() > 屏幕.height() / 3 &&
                    边界.width() > 屏幕.width() / 10 &&
                    边界.width() < 屏幕.width() / 2 &&
                    (边界.left <= 屏幕.left + 2 ||
                     边界.right >= 屏幕.right - 2)) {
                return 边界;
            }
            current = current.getParent();
        }
        return null;
    }

    private boolean 是贴边任务卡菜单(窗口快照 窗口, AccessibilityNodeInfo node,
                                     Rect 屏幕) {
        if (窗口 == null ||
                窗口.类型 != AccessibilityWindowInfo.TYPE_SYSTEM) {
            return false;
        }
        String 标识 = textOf(node.getText()) + " " +
                textOf(node.getContentDescription());
        String viewId = node.getViewIdResourceName();
        boolean 菜单 = 标识.contains("更多") ||
                标识.toLowerCase(Locale.ROOT).contains("menu") ||
                (viewId != null && viewId.toLowerCase(Locale.ROOT)
                        .contains("menu"));
        return 菜单 && 贴边任务卡边界(node, 屏幕) != null;
    }

    private boolean 居中贴边任务卡(窗口快照 窗口, AccessibilityNodeInfo node,
                                   Rect 屏幕, int[] 位移) throws Exception {
        Rect 卡片 = 贴边任务卡边界(node, 屏幕);
        if (卡片 == null) {
            return false;
        }
        int 目标X = 屏幕.centerX();
        位移[0] = 目标X - 卡片.centerX();
        if (位移[0] == 0) {
            /* 已经居中；零长度路径会被系统当成一次长按，不能注入。 */
            return false;
        }
        Path 路径 = new Path();
        路径.moveTo(卡片.centerX(), 卡片.centerY());
        路径.lineTo(目标X, 卡片.centerY());
        if (!gesture(路径, 350)) {
            return false;
        }
        Thread.sleep(400);
        return true;
    }

    private AccessibilityNodeInfo 查找命中节点(List<窗口快照> 窗口列表,
                                              String text, String id,
                                              String desc, boolean exact,
                                              int wanted, int[] seen,
                                              int[] offscreen,
                                              List<String> candidates,
                                              Rect 屏幕,
                                              窗口快照[] 命中窗口,
                                              boolean 只接受可点击) {
        for (窗口快照 快照 : 窗口列表) {
            AccessibilityNodeInfo node = findUsableMatch(快照.根, text, id,
                    desc, exact, wanted, seen, offscreen, candidates, 屏幕,
                    只接受可点击);
            if (node != null) {
                命中窗口[0] = 快照;
                return node;
            }
        }
        return null;
    }

    /* 同一点的最高层窗口；用于区分“ACTION_CLICK 直投节点”和
     * “坐标点击会被浮窗吃掉”。 */
    private static String 遮挡窗口(List<窗口快照> 窗口列表, int x, int y,
                                窗口快照 命中) {
        String 结果 = "";
        int 最高层 = Integer.MIN_VALUE;
        for (窗口快照 快照 : 窗口列表) {
            if (快照 == 命中 || 快照.边界 == null ||
                    !快照.边界.contains(x, y)) {
                continue;
            }
            if (快照.层级 > 最高层) {
                最高层 = 快照.层级;
                结果 = 快照.包名;
            }
        }
        return 结果;
    }

    private String tapText(JSONObject request) throws Exception {
        String text = strField(request, "text");
        String id = strField(request, "resource_id");
        String desc = strField(request, "desc");
        String 包名 = strField(request, "package");
        boolean exact = boolField(request, "exact", false);
        int wanted = Math.max(0, intField(request, "index", 0));
        if (text == null && id == null && desc == null) {
            return error("invalid_args",
                    "tap_text requires text, resource_id, or desc");
        }
        Rect 屏幕 = screenBounds();
        List<窗口快照> 窗口列表 = 窗口快照集(false);
        if (包名 != null) {
            List<窗口快照> 过滤 = new ArrayList<>();
            for (窗口快照 快照 : 窗口列表) {
                if (包名.equals(快照.包名)) {
                    过滤.add(快照);
                }
            }
            窗口列表 = 过滤;
            if (窗口列表.isEmpty()) {
                return error("no_window",
                        "没有包名为 " + 包名 + " 的可读窗口；先用 device_ui " +
                        "查看当前窗口列表");
            }
        }
        窗口列表 = 聚焦优先(窗口列表);
        if (窗口列表.isEmpty()) {
            AccessibilityNodeInfo fallback = activeRoot();
            if (fallback == null) {
                return error("no_root", "无法读取当前窗口");
            }
            AccessibilityWindowInfo 窗口 = fallback.getWindow();
            Rect 边界 = new Rect();
            if (窗口 != null) {
                窗口.getBoundsInScreen(边界);
            } else {
                边界.set(屏幕);
            }
            窗口列表.add(new 窗口快照(窗口, fallback, 边界,
                    AccessibilityWindowInfo.TYPE_APPLICATION, 0, true, true,
                    String.valueOf(fallback.getPackageName()),
                    (long) 边界.width() * 边界.height()));
        }
        int[] seen = {0};
        int[] offscreen = {0};
        List<String> candidates = new ArrayList<>();
        窗口快照[] 命中 = {null};
        AccessibilityNodeInfo node = 查找命中节点(窗口列表, text, id, desc,
                exact, wanted, seen, offscreen, candidates, 屏幕, 命中, true);
        if (node == null) {
            /* 同一段文字可能既是说明文本又是可点击按钮；优先命中可点击
             * 节点，避免把回执打到不可点击的正文上。 */
            seen[0] = 0;
            offscreen[0] = 0;
            candidates.clear();
            node = 查找命中节点(窗口列表, text, id, desc, exact, wanted,
                    seen, offscreen, candidates, 屏幕, 命中, false);
        }
        窗口快照 命中窗口 = 命中[0];
        if (node == null) {
            StringBuilder message = new StringBuilder("no matching node");
            if (seen[0] > 0) {
                message.append(" (only ").append(seen[0])
                        .append(" usable match(es), index out of range)");
            }
            if (offscreen[0] > 0) {
                message.append("; ").append(offscreen[0])
                        .append(" match(es) are off-screen (scroll them into ")
                        .append("view first)");
            }
            if (!candidates.isEmpty()) {
                message.append("; candidates: ");
                for (int index = 0; index < candidates.size(); index++) {
                    if (index > 0) message.append(" | ");
                    message.append(candidates.get(index));
                }
            }
            return error(offscreen[0] > 0 ? "out_of_bounds" : "no_match",
                    message.toString());
        }
        boolean 已居中 = false;
        int[] 居中位移 = {0};
        if (命中窗口 != null && 是贴边任务卡菜单(命中窗口, node, 屏幕)) {
            已居中 = 居中贴边任务卡(命中窗口, node, 屏幕, 居中位移);
            if (已居中) {
                /* 卡片被横向移动后旧节点坐标已经失效，必须在同一个窗口
                 * 重新找一次；把位移叠加到旧 bounds 上会报出错误坐标。 */
                List<窗口快照> 单窗口 = new ArrayList<>();
                单窗口.add(命中窗口);
                int[] 复核seen = {0};
                int[] 复核offscreen = {0};
                List<String> 复核候选 = new ArrayList<>();
                窗口快照[] 复核命中 = {null};
                AccessibilityNodeInfo 复核 = 查找命中节点(单窗口, text, id,
                        desc, exact, wanted, 复核seen, 复核offscreen,
                        复核候选, 屏幕, 复核命中, true);
                if (复核 == null) {
                    复核seen[0] = 0;
                    复核offscreen[0] = 0;
                    复核候选.clear();
                    复核 = 查找命中节点(单窗口, text, id, desc, exact,
                            wanted, 复核seen, 复核offscreen, 复核候选,
                            屏幕, 复核命中, false);
                }
                if (复核 == null) {
                    return error("no_match_after_center",
                            "贴边任务卡已居中，但目标节点消失；请重新 " +
                                    "device_ui 后重试");
                }
                node = 复核;
                命中窗口 = 复核命中[0] != null ? 复核命中[0] : 命中窗口;
            }
        }
        if (!node.refresh()) {
            return error("node_stale",
                    "目标节点在点击前失效；请重试 device_tap_text");
        }
        AccessibilityNodeInfo target = findClickable(node);
        if (target == null || !target.refresh()) {
            return error("node_stale",
                    "目标节点的可点击祖先在点击前失效；请重试");
        }
        Rect 节点边界 = new Rect();
        Rect 目标边界 = new Rect();
        node.getBoundsInScreen(节点边界);
        target.getBoundsInScreen(目标边界);
        Rect 可见 = new Rect(目标边界);
        if (!可见.intersect(屏幕) || 可见.width() <= 0 || 可见.height() <= 0) {
            可见.set(节点边界);
            if (!可见.intersect(屏幕) ||
                    可见.width() <= 0 || 可见.height() <= 0) {
                return error("out_of_bounds",
                        "目标节点完全在屏幕外；先滚动或 device_open 后再试");
            }
        }
        /* 取可见区域的中心，而不是把屏幕外中心硬夹到屏幕边缘；后者会
         * 点到节点外面却回执 clicked=true。 */
        int x = 可见.centerX();
        int y = 可见.centerY();
        String 遮挡 = 遮挡窗口(窗口列表, x, y, 命中窗口);
        String 节点文本 = 清洗文本(textOf(node.getText()));
        String 节点描述 = 清洗文本(textOf(node.getContentDescription()));
        String 节点标识 = 清洗文本(node.getViewIdResourceName());
        String 节点类名 = 清洗文本(String.valueOf(node.getClassName()));
        String 节点包名 = String.valueOf(node.getPackageName());
        String 节点边界文本 = 节点边界.left + "," + 节点边界.top + "," +
                节点边界.right + "," + 节点边界.bottom;
        String 目标边界文本 = 目标边界.left + "," + 目标边界.top + "," +
                目标边界.right + "," + 目标边界.bottom;
        boolean 目标可点击 = target.isClickable() && target.isEnabled();
        boolean clicked = false;
        if (目标可点击) {
            try {
                clicked = target.performAction(
                        AccessibilityNodeInfo.ACTION_CLICK);
            } catch (RuntimeException ignored) {
                clicked = false;
            }
        }
        String clickMethod = clicked ? "action" : "gesture";
        if (!clicked) {
            if (!遮挡.isEmpty()) {
                /* 坐标点击会先命中高层窗口（通常是 Agent 浮窗），此时报
                 * clicked=true 就是假成功。 */
                return error("occluded",
                        "目标节点被 " + 遮挡 + " 窗口遮挡，且 ACTION_CLICK " +
                                "未生效；坐标点击会命中遮挡窗口。请先移动或" +
                                "关闭浮窗后再试。");
            }
            try {
                Thread.sleep(100);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
            if (!tapPoint(x, y)) {
                return error("gesture_failed",
                        "节点不可点击且无法注入坐标点击");
            }
            /* 手势已经注入成功，不能继续报告 clicked=false，否则模型会
             * 以为失败并重复点击。 */
            clicked = true;
            clickMethod = "gesture";
        }
        JSONObject result = okObject();
        result.put("action", "tap_text");
        result.put("x", x);
        result.put("y", y);
        result.put("coord_source",
                "action".equals(clickMethod) ? "node_bounds" : "gesture");
        result.put("text", 节点文本);
        result.put("desc", 节点描述);
        result.put("resource_id", 节点标识);
        result.put("class", 节点类名);
        result.put("clicked", clicked);
        result.put("method", clickMethod);
        result.put("target_clickable", 目标可点击);
        result.put("centered", 已居中);
        if (已居中) {
            result.put("center_shift", 居中位移[0]);
        }
        result.put("matched_bounds", 节点边界文本);
        result.put("target_bounds", 目标边界文本);
        result.put("package", 节点包名);
        result.put("window_bounds", 命中窗口 == null ? "" :
                (命中窗口.边界.left + "," + 命中窗口.边界.top + "," +
                        命中窗口.边界.right + "," + 命中窗口.边界.bottom));
        result.put("offscreen_skipped", offscreen[0]);
        if (!遮挡.isEmpty()) {
            result.put("occluded_by", 遮挡);
        }
        return result.toString();
    }

    /* ---------------------------- 输入 ---------------------------- */

    private AccessibilityNodeInfo focusedEditable() {
        List<窗口快照> 窗口列表 = 聚焦优先(窗口快照集(false));
        for (窗口快照 快照 : 窗口列表) {
            AccessibilityNodeInfo focus = 快照.根.findFocus(
                    AccessibilityNodeInfo.FOCUS_INPUT);
            if (focus != null && focus.isEditable()) {
                return focus;
            }
        }
        for (窗口快照 快照 : 窗口列表) {
            AccessibilityNodeInfo found = findAnyEditable(快照.根);
            if (found != null) {
                return found;
            }
        }
        AccessibilityNodeInfo root = activeRoot();
        if (root == null) {
            return null;
        }
        AccessibilityNodeInfo focus = root.findFocus(
                AccessibilityNodeInfo.FOCUS_INPUT);
        if (focus != null && focus.isEditable()) {
            return focus;
        }
        return findEditable(root);
    }

    private AccessibilityNodeInfo findAnyEditable(AccessibilityNodeInfo node) {
        if (node == null) {
            return null;
        }
        if (node.isEditable() && node.isEnabled()) {
            return node;
        }
        int children = node.getChildCount();
        for (int index = 0; index < children; index++) {
            AccessibilityNodeInfo found = findAnyEditable(node.getChild(index));
            if (found != null) {
                return found;
            }
        }
        return null;
    }

    private AccessibilityNodeInfo findEditable(AccessibilityNodeInfo node) {
        if (node == null) {
            return null;
        }
        if (node.isEditable() && node.isFocused()) {
            return node;
        }
        int children = node.getChildCount();
        for (int index = 0; index < children; index++) {
            AccessibilityNodeInfo found = findEditable(node.getChild(index));
            if (found != null) {
                return found;
            }
        }
        return null;
    }

    /* 坐标点命中的最深层可操作节点。优先 ACTION_CLICK/FOCUS，避免纯手势
     * 点按在部分自绘输入框上只移动焦点、不建立输入连接。 */
    private static AccessibilityNodeInfo nodeAtPoint(
            AccessibilityNodeInfo node, int x, int y) {
        if (node == null || !node.isVisibleToUser()) {
            return null;
        }
        Rect bounds = new Rect();
        node.getBoundsInScreen(bounds);
        if (x < bounds.left || x >= bounds.right ||
                y < bounds.top || y >= bounds.bottom) {
            return null;
        }
        int children = node.getChildCount();
        for (int index = 0; index < children; index++) {
            AccessibilityNodeInfo found =
                    nodeAtPoint(node.getChild(index), x, y);
            if (found != null) {
                return found;
            }
        }
        if (node.isEditable() || node.isClickable()) {
            return node;
        }
        return null;
    }

    private AccessibilityNodeInfo nodeAtPoint(int x, int y) {
        for (窗口快照 snapshot : 窗口快照集(false)) {
            AccessibilityNodeInfo found = nodeAtPoint(snapshot.根, x, y);
            if (found != null) {
                return found;
            }
        }
        return null;
    }

    private static boolean setText(AccessibilityNodeInfo node, String value) {
        Bundle args = new Bundle();
        args.putCharSequence(
                AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE,
                value);
        return node.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, args);
    }

    /* ACTION_SET_TEXT 是同步的，但 IME 可能让节点的 getText() 短暂返回旧值；
     * 读回校验要轮询几帧，避免把成功的清空/替换误报成 verified=false。 */
    private static boolean 等待文本(AccessibilityNodeInfo focus, String expected) {
        for (int 尝试 = 0; 尝试 < 4; 尝试++) {
            if (focus.refresh() && textOf(focus.getText()).equals(expected)) {
                return true;
            }
            try {
                Thread.sleep(40);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return false;
            }
        }
        return false;
    }

    private String typeText(JSONObject request) throws Exception {
        String text = request.optString("text", "");
        boolean clear = boolField(request, "clear", false);
        boolean replace = clear || boolField(request, "replace", false);
        boolean submit = boolField(request, "submit", false);
        int x = intField(request, "x", -1);
        int y = intField(request, "y", -1);
        if (clear) {
            text = "";
        }
        if (text.isEmpty() && !replace) {
            return error("invalid_args", "text is empty");
        }
        if (x >= 0 && y >= 0) {
            AccessibilityNodeInfo target = nodeAtPoint(x, y);
            boolean focused = false;
            if (target != null) {
                focused = target.performAction(
                        AccessibilityNodeInfo.ACTION_CLICK);
                if (!focused) {
                    focused = target.performAction(
                            AccessibilityNodeInfo.ACTION_FOCUS);
                }
            }
            if (!focused && !tapPoint(x, y)) {
                return error("gesture_failed", "无法点击输入框");
            }
            Thread.sleep(180);
        }
        AccessibilityNodeInfo focus = focusedEditable();
        if (focus == null) {
            return error("no_focus",
                    "没有找到聚焦的输入框；请先点击输入框或传入 x,y。");
        }
        focus.refresh();
        String current = textOf(focus.getText());
        String value = replace ? text : current + text;
        boolean done = setText(focus, value);
        if (!done) {
            focus.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
            done = setText(focus, value);
        }
        if (!done) {
            return error("set_text_failed", "输入框不接受 ACTION_SET_TEXT");
        }
        boolean verified = 等待文本(focus, value);
        if (!verified) {
            /* 部分自绘/WebView 输入框第一次 ACTION_SET_TEXT 会被 IME 或
             * 异步绑定吞掉；ACTION_SET_TEXT 是整体替换，重试不会重复追加。 */
            focus.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
            Thread.sleep(80);
            if (focus.refresh() && setText(focus, value)) {
                verified = 等待文本(focus, value);
            }
        }
        if (!verified && value.isEmpty()) {
            /* 空输入框的部分实现会让 getText() 返回 hint（例如“输入任务…”），
             * 把 hint 也当作清空成功的读回值。 */
            String 提示 = textOf(focus.getHintText());
            if (!提示.isEmpty()) {
                verified = 等待文本(focus, 提示);
            }
        }
        focus.refresh();
        String after = textOf(focus.getText());
        boolean submitted = false;
        if (submit && Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            submitted = focus.performAction(
                    AccessibilityNodeInfo.AccessibilityAction.ACTION_IME_ENTER
                            .getId());
        }
        JSONObject result = okObject();
        result.put("action", "type");
        result.put("bytes", text.getBytes(java.nio.charset.StandardCharsets.UTF_8).length);
        result.put("unicode", !isAscii(text));
        result.put("mode", clear ? "clear" : (replace ? "replace" : "append"));
        result.put("before_length", current.length());
        result.put("after_length", verified ? value.length() : after.length());
        result.put("verified", verified);
        result.put("submitted", submitted);
        return result.toString();
    }

    private static boolean isAscii(String text) {
        for (int index = 0; index < text.length(); index++) {
            if (text.charAt(index) >= 0x80) {
                return false;
            }
        }
        return true;
    }

    /* ---------------------------- 按键 ---------------------------- */

    private String key(JSONObject request) throws Exception {
        Object raw = request.opt("key");
        String name = raw == null ? "" : String.valueOf(raw);
        int count = Math.max(1, Math.min(20, intField(request, "count", 1)));
        String normalized = name.toLowerCase(Locale.ROOT);
        int global = -1;
        switch (normalized) {
            case "back": global = GLOBAL_ACTION_BACK; break;
            case "home": global = GLOBAL_ACTION_HOME; break;
            case "recents":
            case "app_switch": global = GLOBAL_ACTION_RECENTS; break;
            case "notification":
            case "notifications": global = GLOBAL_ACTION_NOTIFICATIONS; break;
            case "4": global = GLOBAL_ACTION_BACK; break;
            case "3": global = GLOBAL_ACTION_HOME; break;
            case "187": global = GLOBAL_ACTION_RECENTS; break;
            case "83": global = GLOBAL_ACTION_NOTIFICATIONS; break;
            default: break;
        }
        if (global >= 0) {
            boolean done = true;
            for (int index = 0; index < count; index++) {
                done = performGlobalAction(global) && done;
            }
            if (!done) {
                return error("key_failed", "全局按键失败");
            }
            JSONObject result = okObject();
            result.put("action", "key");
            result.put("key", name);
            result.put("count", count);
            result.put("applied", count);
            return result.toString();
        }
        int applied = 0;
        int selected = -1;
        int deleted = 0;
        boolean 选区已验证 = true;
        boolean 选区使用 = false;
        switch (normalized) {
            case "enter":
            case "66": {
                for (int index = 0; index < count; index++) {
                    AccessibilityNodeInfo focus = focusedEditable();
                    if (focus == null || Build.VERSION.SDK_INT <
                            Build.VERSION_CODES.R ||
                            !focus.performAction(
                                    AccessibilityNodeInfo.AccessibilityAction
                                            .ACTION_IME_ENTER.getId())) {
                        if (applied == 0) {
                            return error("unsupported",
                                    "enter 需要聚焦的输入框且 Android 11+");
                        }
                        break;
                    }
                    applied++;
                    if (index + 1 < count) Thread.sleep(30);
                }
                break;
            }
            case "delete":
            case "backspace":
            case "67": {
                AccessibilityNodeInfo focus = focusedEditable();
                if (focus == null) {
                    return error("no_focus", "没有聚焦的输入框");
                }
                focus.refresh();
                String current = textOf(focus.getText());
                int 长度 = current.length();
                int 选区起 = focus.getTextSelectionStart();
                int 选区止 = focus.getTextSelectionEnd();
                boolean 有选区 = 选区起 >= 0 && 选区止 > 选区起 &&
                        选区起 <= 长度 && 选区止 <= 长度;
                String expected;
                int 删除码点;
                int 光标;
                if (有选区) {
                    /* select_all 之后按一次 delete 必须删掉整个选区，而不是
                     * 再删末尾 count 个字符。count>1 时先删选区，再往前补删。 */
                    int 选区码点 = current.codePointCount(选区起, 选区止);
                    int 额外 = Math.max(0, count - 1);
                    int 前文码点 = current.codePointCount(0, 选区起);
                    int 保留码点 = Math.max(0, 前文码点 - 额外);
                    int 新起 = current.offsetByCodePoints(0, 保留码点);
                    expected = current.substring(0, 新起) +
                            current.substring(选区止);
                    删除码点 = 选区码点 + (前文码点 - 保留码点);
                    光标 = 新起;
                    选区使用 = true;
                    selected = 选区码点;
                } else {
                    int 总码点 = current.codePointCount(0, 长度);
                    删除码点 = Math.min(count, 总码点);
                    int 新长度 = current.offsetByCodePoints(
                            长度, -删除码点);
                    expected = current.substring(0, 新长度);
                    光标 = 新长度;
                }
                if (删除码点 > 0) {
                    boolean done = setText(focus, expected);
                    if (!done) {
                        focus.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
                        done = setText(focus, expected);
                    }
                    if (!done) {
                        return error("set_text_failed", "删除失败");
                    }
                    boolean verified = 等待文本(focus, expected);
                    if (!verified && expected.isEmpty()) {
                        String 提示 = textOf(focus.getHintText());
                        if (!提示.isEmpty()) {
                            verified = 等待文本(focus, 提示);
                        }
                    }
                    if (!verified) {
                        /* 一次批量 SET_TEXT 失败时再试一次，避免连续逐字写入
                         * 把 IME 组合状态留成脏内容。 */
                        focus = focusedEditable();
                        if (focus != null && focus.refresh() &&
                                setText(focus, expected) &&
                                等待文本(focus, expected)) {
                            verified = true;
                        }
                    }
                    if (!verified) {
                        return error("delete_not_verified",
                                "删除后读回文本不匹配：期望 " + expected.length() +
                                        " 字符，实际 " +
                                        textOf(focus == null ? "" :
                                                focus.getText()).length() +
                                        " 字符；可用 device_type " +
                                        "replace=true 重试");
                    }
                    if (focus == null) {
                        focus = focusedEditable();
                    }
                    if (focus != null) {
                        Bundle 光标参数 = new Bundle();
                        光标参数.putInt(
                                AccessibilityNodeInfo
                                        .ACTION_ARGUMENT_SELECTION_START_INT,
                                光标);
                        光标参数.putInt(
                                AccessibilityNodeInfo
                                        .ACTION_ARGUMENT_SELECTION_END_INT,
                                光标);
                        focus.performAction(
                                AccessibilityNodeInfo.ACTION_SET_SELECTION,
                                光标参数);
                    }
                    applied = 删除码点;
                    deleted = 删除码点;
                }
                break;
            }
            case "space":
            case "62": {
                AccessibilityNodeInfo focus = focusedEditable();
                for (int index = 0; index < count; index++) {
                    if (focus == null || !focus.refresh()) {
                        focus = focusedEditable();
                    }
                    if (focus == null) {
                        if (applied == 0) {
                            return error("no_focus", "没有可输入的焦点");
                        }
                        break;
                    }
                    if (!setText(focus,
                            textOf(focus.getText()) + " ")) {
                        if (applied == 0) {
                            return error("set_text_failed", "输入空格失败");
                        }
                        break;
                    }
                    applied++;
                    if (index + 1 < count) Thread.sleep(20);
                }
                break;
            }
            case "tab":
            case "61": {
                AccessibilityNodeInfo focus = focusedEditable();
                for (int index = 0; index < count; index++) {
                    if (focus == null || !focus.refresh()) {
                        focus = focusedEditable();
                    }
                    if (focus == null) {
                        if (applied == 0) {
                            return error("no_focus", "没有可输入的焦点");
                        }
                        break;
                    }
                    if (!setText(focus,
                            textOf(focus.getText()) + "\t")) {
                        if (applied == 0) {
                            return error("set_text_failed", "输入制表符失败");
                        }
                        break;
                    }
                    applied++;
                    if (index + 1 < count) Thread.sleep(20);
                }
                break;
            }
            case "copy":
            case "278":
            case "cut":
            case "277":
            case "paste":
            case "279": {
                int action = normalized.equals("copy") ||
                             normalized.equals("278")
                             ? AccessibilityNodeInfo.ACTION_COPY
                             : (normalized.equals("cut") ||
                                normalized.equals("277")
                                ? AccessibilityNodeInfo.ACTION_CUT
                                : AccessibilityNodeInfo.ACTION_PASTE);
                for (int index = 0; index < count; index++) {
                    AccessibilityNodeInfo focus = focusedEditable();
                    if (focus == null || !focus.performAction(action)) {
                        if (applied == 0) {
                            return error("action_failed",
                                    normalized.startsWith("copy") ||
                                            normalized.equals("278")
                                    ? "复制失败"
                                    : (normalized.startsWith("cut") ||
                                       normalized.equals("277")
                                       ? "剪切失败" : "粘贴失败"));
                        }
                        break;
                    }
                    applied++;
                    if (index + 1 < count) Thread.sleep(20);
                }
                break;
            }
            case "select_all": {
                AccessibilityNodeInfo focus = focusedEditable();
                if (focus == null) {
                    return error("no_focus", "没有聚焦的输入框");
                }
                focus.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
                focus.refresh();
                String current = textOf(focus.getText());
                int 长度 = current.length();
                if (长度 == 0) {
                    applied = 1;
                    selected = 0;
                    break;
                }
                Bundle args = new Bundle();
                args.putInt(AccessibilityNodeInfo.ACTION_ARGUMENT_SELECTION_START_INT, 0);
                args.putInt(AccessibilityNodeInfo.ACTION_ARGUMENT_SELECTION_END_INT,
                        长度);
                if (!focus.performAction(
                        AccessibilityNodeInfo.ACTION_SET_SELECTION, args)) {
                    return error("action_failed",
                            "全选失败：输入框拒绝了 ACTION_SET_SELECTION");
                }
                int 实际起 = -1;
                int 实际止 = -1;
                for (int attempt = 0; attempt < 4; attempt++) {
                    if (focus.refresh()) {
                        实际起 = focus.getTextSelectionStart();
                        实际止 = focus.getTextSelectionEnd();
                        if (实际起 == 0 && 实际止 >= 长度) {
                            break;
                        }
                    }
                    Thread.sleep(30);
                }
                if (实际起 == 0 && 实际止 >= 长度 && 实际止 >= 实际起) {
                    selected = Math.min(长度, 实际止 - 实际起);
                } else if (实际起 < 0 && 实际止 < 0) {
                    /* 部分输入法不回读选区；动作已被接受，但不能声称已验证。 */
                    selected = 长度;
                    选区已验证 = false;
                } else {
                    return error("select_all_failed",
                            "全选未生效：期望选区 0.." + 长度 +
                                    "，实际 " + 实际起 + ".." + 实际止);
                }
                applied = 1;
                break;
            }
            default:
                return error("unsupported",
                        "无障碍后端不支持按键 " + name +
                        "；仅支持 back/home/recents/notifications/" +
                        "enter/delete/space/tab/copy/cut/paste/select_all，" +
                        "音量/电源请使用 adb 或 root 后端。");
        }
        JSONObject result = okObject();
        result.put("action", "key");
        result.put("key", name);
        result.put("count", count);
        result.put("applied", applied);
        if (selected >= 0) {
            result.put("selected_length", selected);
            result.put("selection_verified", 选区已验证);
        }
        if (deleted > 0 || normalized.equals("delete") ||
                normalized.equals("backspace") || normalized.equals("67")) {
            result.put("deleted", deleted);
            result.put("selection_used", 选区使用);
        }
        return result.toString();
    }

    /* ---------------------------- 应用与截屏 ---------------------------- */

    private String 当前前台包名() {
        AccessibilityNodeInfo root = activeRoot();
        return root == null ? "" : String.valueOf(root.getPackageName());
    }

    /* 系统没有公开的 windowingMode 查询；用自己窗口是否明显小于物理屏幕
     * 判断是否处于 ColorOS 浮窗/分屏。 */
    private boolean 处于浮窗模式() {
        Rect 屏幕 = screenBounds();
        String 自身 = getPackageName();
        if (屏幕.width() <= 0 || 屏幕.height() <= 0) {
            return false;
        }
        窗口快照 主窗口 = null;
        for (窗口快照 快照 : 窗口快照集(true)) {
            if (!自身.equals(快照.包名)) {
                continue;
            }
            if (主窗口 == null || 快照.面积 > 主窗口.面积) {
                主窗口 = 快照;
            }
        }
        if (主窗口 == null) {
            return false;
        }
        return 主窗口.边界.width() < 屏幕.width() * 9 / 10 ||
                主窗口.边界.height() < 屏幕.height() * 9 / 10;
    }

    /* 浮窗模式下 activeRoot() 可能是 Agent 自己的窗口；open 的校验必须
     * 看“目标应用是否有可见窗口”，不能只看焦点包名。 */
    private boolean 应用窗口可见(String packageName) {
        if (packageName == null || packageName.isEmpty()) {
            return false;
        }
        Rect 屏幕 = screenBounds();
        long 最小面积 = Math.max(1L,
                (long) 屏幕.width() * 屏幕.height() / 100);
        for (窗口快照 快照 : 窗口快照集(false)) {
            if (packageName.equals(快照.包名) && 快照.面积 >= 最小面积) {
                return true;
            }
        }
        return packageName.equals(当前前台包名());
    }

    private boolean 等待应用可见(String packageName, long 毫秒) {
        long 截止 = System.currentTimeMillis() + 毫秒;
        while (System.currentTimeMillis() < 截止) {
            if (应用窗口可见(packageName)) {
                return true;
            }
            try {
                Thread.sleep(100);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return false;
            }
        }
        return 应用窗口可见(packageName);
    }

    private String 可见包名() {
        StringBuilder builder = new StringBuilder();
        Set<String> 已见 = new HashSet<>();
        for (窗口快照 快照 : 窗口快照集(false)) {
            if (快照.包名.isEmpty() || !已见.add(快照.包名)) {
                continue;
            }
            if (builder.length() > 0) {
                builder.append(", ");
            }
            builder.append(快照.包名);
            if (已见.size() >= 6) {
                break;
            }
        }
        return builder.length() == 0 ? "无法识别" : builder.toString();
    }

    private String 应用标签(String packageName) {
        try {
            CharSequence 标签 = getPackageManager().getApplicationLabel(
                    getPackageManager().getApplicationInfo(packageName, 0));
            return 标签 == null ? "" : 标签.toString();
        } catch (Exception ignored) {
            return "";
        }
    }

    private boolean 是桌面包(String packageName) {
        try {
            Intent home = new Intent(Intent.ACTION_MAIN);
            home.addCategory(Intent.CATEGORY_HOME);
            android.content.pm.ResolveInfo 信息 =
                    getPackageManager().resolveActivity(home, 0);
            return 信息 != null && 信息.activityInfo != null &&
                    packageName.equals(信息.activityInfo.packageName);
        } catch (Exception ignored) {
            return false;
        }
    }

    /* ColorOS 浮窗下从 Agent 任务 startActivity 会让新应用复用/占用 Agent 的
     * 浮窗，甚至把 Agent 顶掉。走桌面包图标点击是系统认可的“从桌面启动”，
     * 目标应用全屏、Agent 浮窗保留。 */
    private JSONObject 通过桌面图标打开(String packageName, String 标签)
            throws Exception {
        if (标签 == null || 标签.isEmpty()) {
            return null;
        }
        performGlobalAction(GLOBAL_ACTION_HOME);
        try {
            Thread.sleep(600);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return null;
        }
        Rect 屏幕 = screenBounds();
        List<窗口快照> 窗口列表 = 聚焦优先(窗口快照集(false));
        for (窗口快照 快照 : 窗口列表) {
            if (快照.类型 != AccessibilityWindowInfo.TYPE_APPLICATION ||
                    getPackageName().equals(快照.包名)) {
                continue;
            }
            if (!快照.包名.contains("launcher") && !快照.聚焦) {
                continue;
            }
            AccessibilityNodeInfo 匹配 = 查找标签(快照.根, 标签, true, 屏幕);
            if (匹配 == null) {
                匹配 = 查找标签(快照.根, 标签, false, 屏幕);
            }
            if (匹配 == null) {
                continue;
            }
            if (!点击节点(匹配, 屏幕)) {
                continue;
            }
            if (等待应用可见(packageName, 1500)) {
                JSONObject 结果 = okObject();
                结果.put("action", "open");
                结果.put("package", packageName);
                结果.put("method", "launcher_icon");
                结果.put("floating", true);
                结果.put("visible", true);
                return 结果;
            }
        }
        return null;
    }

    private String open(JSONObject request) throws Exception {
        String url = strField(request, "url");
        String packageName = strField(request, "package");
        String activity = strField(request, "activity");
        Intent intent;
        if (url != null) {
            intent = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
        } else if (packageName != null) {
            if (activity != null) {
                if (activity.startsWith(".")) {
                    activity = packageName + activity;
                }
                intent = new Intent();
                intent.setComponent(new ComponentName(packageName, activity));
            } else {
                intent = getPackageManager().getLaunchIntentForPackage(packageName);
                if (intent == null) {
                    intent = new Intent(Intent.ACTION_MAIN);
                    intent.addCategory(Intent.CATEGORY_LAUNCHER);
                    intent.setPackage(packageName);
                }
            }
        } else {
            return error("invalid_args", "open requires package or url");
        }
        boolean 浮窗 = 处于浮窗模式();
        if (浮窗 && packageName != null && url == null &&
                !packageName.equals(getPackageName()) &&
                !是桌面包(packageName)) {
            String 标签 = 应用标签(packageName);
            JSONObject 桌面结果 = 通过桌面图标打开(packageName, 标签);
            if (桌面结果 != null) {
                return 桌面结果.toString();
            }
            return error("open_requires_launcher",
                    "Agent 在浮窗中，当前桌面页没有找到「" +
                            (标签.isEmpty() ? packageName : 标签) +
                            "」图标；已阻止 startActivity 以免占用或顶掉 " +
                            "Agent 浮窗。请用 device_tap_text + package=<桌面包> " +
                            "打开，或先手动退出浮窗。");
        }
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK |
                Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
        /*
         * Agent 在 ColorOS 浮窗里时，普通 startActivity 会让目标应用复用
         * 当前 freeform 任务，把 Agent 顶掉。浮窗模式额外要求独立任务，并
         * 给出全屏 launch bounds；部分 ROM 不接受这些选项时退回普通启动，
         * 至少不会静默替换 Agent 会话。
         */
        if (浮窗) {
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_DOCUMENT |
                    Intent.FLAG_ACTIVITY_MULTIPLE_TASK);
        }
        ActivityOptions 选项 = null;
        if (浮窗) {
            try {
                Rect 屏幕 = screenBounds();
                选项 = ActivityOptions.makeBasic();
                选项.setLaunchBounds(new Rect(0, 0, 屏幕.width(),
                        屏幕.height()));
                选项.setLaunchDisplayId(Display.DEFAULT_DISPLAY);
            } catch (Throwable ignored) {
                选项 = null;
            }
        }
        boolean 使用启动选项 = 选项 != null;
        try {
            if (选项 != null) {
                startActivity(intent, 选项.toBundle());
            } else {
                startActivity(intent);
            }
        } catch (RuntimeException 失败) {
            if (选项 == null) {
                throw 失败;
            }
            intent.removeFlags(Intent.FLAG_ACTIVITY_NEW_DOCUMENT |
                    Intent.FLAG_ACTIVITY_MULTIPLE_TASK);
            startActivity(intent);
            使用启动选项 = false;
        }
        if (packageName != null) {
            boolean 可见 = 等待应用可见(packageName, 1500);
            if (!可见) {
                if (选择应用包(packageName)) {
                    JSONObject result = okObject();
                    result.put("action", "open");
                    result.put("package", packageName);
                    result.put("chooser", true);
                    result.put("floating", 浮窗);
                    result.put("launch_options", 使用启动选项);
                    return result.toString();
                }
                Intent 重试 = getPackageManager()
                        .getLaunchIntentForPackage(packageName);
                if (重试 != null) {
                    重试.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK |
                            Intent.FLAG_ACTIVITY_CLEAR_TOP |
                            Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
                    startActivity(重试);
                }
                可见 = 等待应用可见(packageName, 1500);
            }
            if (!可见) {
                return error("open_not_foreground",
                        "启动后没有看到目标应用窗口；当前可见：" + 可见包名());
            }
        }
        JSONObject result = okObject();
        result.put("action", "open");
        if (packageName != null) result.put("package", packageName);
        if (url != null) result.put("url", url);
        result.put("floating", 浮窗);
        result.put("launch_options", 使用启动选项);
        if (packageName != null) {
            result.put("visible", true);
        }
        return result.toString();
    }

    /** 坐标手势可能让 ColorOS 收起 Agent；手势完成后如果发现是迷你窗，
     * 立即按同一套 frame 规则点回去。节点动作不会触发这个收起。 */
    private String 手势后恢复(String 结果) {
        try {
            JSONObject 浮窗 = new JSONObject(floatWindow(new JSONObject()));
            if ("expanded".equals(浮窗.optString("state")) &&
                    浮窗.optBoolean("tapped", false)) {
                JSONObject 返回 = 结果 == null || 结果.isEmpty()
                        ? new JSONObject() : new JSONObject(结果);
                返回.put("float_restored", true);
                return 返回.toString();
            }
        } catch (Throwable ignored) {
        }
        return 结果;
    }

    /** ColorOS 迷你浮窗：按窗口 frame 计算可见点并点击展开。 */
    private String floatWindow(JSONObject request) throws Exception {
        if (Build.VERSION.SDK_INT < 30) {
            return error("float_failed", "requires Android 11+");
        }
        String 品牌 = (Build.BRAND + " " + Build.MANUFACTURER)
                .toLowerCase(Locale.ROOT);
        if (!品牌.contains("oneplus") && !品牌.contains("oppo") &&
                !品牌.contains("realme")) {
            return error("float_failed",
                    "only ColorOS/realme UI mini windows are supported");
        }
        WindowManager 管理 = (WindowManager) getSystemService(
                Context.WINDOW_SERVICE);
        if (管理 == null) {
            return error("float_failed", "window manager unavailable");
        }
        Rect 窗口 = 管理.getCurrentWindowMetrics().getBounds();
        Rect 屏幕 = screenBounds();
        int 宽 = 窗口.width();
        int 高 = 窗口.height();
        boolean 大窗 = 宽 >= 屏幕.width() * 85 / 100 &&
                高 >= 屏幕.height() * 65 / 100;
        boolean 全屏 = 宽 >= 屏幕.width() * 95 / 100 &&
                高 >= 屏幕.height() * 85 / 100 && 窗口.left <= 0;
        boolean 已展开 = 大窗 && 窗口.left < 屏幕.width() * 45 / 100 &&
                窗口.top < 屏幕.height() * 30 / 100;
        JSONObject 结果 = okObject();
        结果.put("action", "float");
        结果.put("bounds", 窗口.flattenToString());
        if (全屏) {
            结果.put("state", "fullscreen");
            结果.put("tapped", false);
            return 结果.toString();
        }
        if (已展开) {
            结果.put("state", "expanded");
            结果.put("tapped", false);
            return 结果.toString();
        }
        if (!大窗) {
            结果.put("state", "floating");
            结果.put("tapped", false);
            结果.put("hint", "not a ColorOS mini window");
            return 结果.toString();
        }
        int x = 窗口.left + 宽 / 8;
        int y = 窗口.top + 高 / 10;
        x = Math.max(0, Math.min(屏幕.width() - 1, x));
        y = Math.max(0, Math.min(屏幕.height() - 1, y));
        if (!tapPoint(x, y)) {
            return error("float_failed", "cannot tap mini window");
        }
        Thread.sleep(1200);
        Rect 后 = 管理.getCurrentWindowMetrics().getBounds();
        结果.put("tapped", true);
        结果.put("x", x);
        结果.put("y", y);
        结果.put("after", 后.flattenToString());
        结果.put("state", 后.left < 窗口.left - 40 ||
                后.width() < 窗口.width() - 40 ? "expanded" : "mini");
        return 结果.toString();
    }

    private AccessibilityNodeInfo 查找标签(AccessibilityNodeInfo root,
                                            String 标签, boolean exact,
                                            Rect 屏幕) {
        int[] seen = {0};
        int[] offscreen = {0};
        List<String> 候选 = new ArrayList<>();
        return findUsableMatch(root, 标签, null, null, exact, 0, seen,
                offscreen, 候选, 屏幕, false);
    }

    private boolean 点击节点(AccessibilityNodeInfo match, Rect 屏幕)
            throws Exception {
        AccessibilityNodeInfo target = findClickable(match);
        if (target == null) {
            return false;
        }
        Rect 边界 = new Rect();
        target.getBoundsInScreen(边界);
        int x = Math.max(屏幕.left,
                Math.min(屏幕.right - 1, 边界.centerX()));
        int y = Math.max(屏幕.top,
                Math.min(屏幕.bottom - 1, 边界.centerY()));
        if (target.performAction(AccessibilityNodeInfo.ACTION_CLICK)) {
            return true;
        }
        return tapPoint(x, y);
    }

    private boolean 点击确认按钮() {
        String[] 标签 = {"仅此一次", "Just once", "总是", "Always",
                "使用此应用", "打开", "Open", "确定", "OK"};
        Rect 屏幕 = screenBounds();
        for (窗口快照 快照 : 聚焦优先(窗口快照集(false))) {
            for (String 文本 : 标签) {
                AccessibilityNodeInfo match = 查找标签(快照.根, 文本,
                        true, 屏幕);
                if (match == null) {
                    match = 查找标签(快照.根, 文本, false, 屏幕);
                }
                if (match != null) {
                    try {
                        if (点击节点(match, 屏幕)) {
                            return true;
                        }
                    } catch (Exception ignored) {
                    }
                }
            }
        }
        return false;
    }

    /* B站等应用装了分身时，启动会落在 intentresolver；按应用标签点主应用，
     * 避免每次都让用户手动再点一次。只在 resolver 窗口里尝试，避免误点。 */
    private boolean 选择应用包(String packageName) {
        try {
            String 当前 = 当前前台包名();
            if (!(当前.contains("resolver") || 当前.contains("chooser") ||
                    "android".equals(当前))) {
                return false;
            }
            String 标签 = String.valueOf(getPackageManager().getApplicationLabel(
                    getPackageManager().getApplicationInfo(packageName, 0)));
            if (标签.isEmpty()) {
                return false;
            }
            Rect 屏幕 = screenBounds();
            for (窗口快照 快照 : 聚焦优先(窗口快照集(false))) {
                AccessibilityNodeInfo match = 查找标签(快照.根, 标签,
                        true, 屏幕);
                if (match == null) {
                    match = 查找标签(快照.根, 标签, false, 屏幕);
                }
                if (match == null) {
                    continue;
                }
                if (!点击节点(match, 屏幕)) {
                    return false;
                }
                if (等待应用可见(packageName, 1500)) {
                    return true;
                }
                if (点击确认按钮()) {
                    return 等待应用可见(packageName, 2000);
                }
                return false;
            }
        } catch (Exception ignored) {
        }
        return false;
    }

    private String apps(JSONObject request) throws Exception {
        boolean thirdParty = boolField(request, "third_party", true);
        String filter = strField(request, "filter");
        int limit = Math.max(1, Math.min(500, intField(request, "limit", 100)));
        PackageManager manager = getPackageManager();
        List<ApplicationInfo> applications = manager.getInstalledApplications(0);
        JSONArray packages = new JSONArray();
        int matched = 0;
        for (ApplicationInfo application : applications) {
            boolean system = (application.flags & ApplicationInfo.FLAG_SYSTEM) != 0;
            if (thirdParty && system) {
                continue;
            }
            String packageName = application.packageName;
            if (filter != null && !containsIgnoreCase(packageName, filter)) {
                continue;
            }
            matched++;
            if (packages.length() < limit) {
                packages.put(packageName);
            }
        }
        JSONObject result = okObject();
        result.put("packages", packages);
        result.put("count", matched);
        result.put("shown", packages.length());
        return result.toString();
    }

    private String screenshot() throws Exception {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) {
            return error("unsupported",
                    "无障碍截屏需要 Android 11（API 30）或更高；" +
                    "请使用 adb 后端或 device_ui。");
        }
        final CountDownLatch latch = new CountDownLatch(1);
        final AtomicReference<Bitmap> bitmapRef = new AtomicReference<>();
        final AtomicReference<String> errorRef = new AtomicReference<>();
        Executor executor = getMainExecutor();
        takeScreenshot(Display.DEFAULT_DISPLAY, executor,
                new TakeScreenshotCallback() {
                    @Override
                    public void onSuccess(ScreenshotResult screenshot) {
                        HardwareBuffer buffer = screenshot.getHardwareBuffer();
                        try {
                            Bitmap bitmap = Bitmap.wrapHardwareBuffer(
                                    buffer, screenshot.getColorSpace());
                            if (bitmap == null) {
                                errorRef.set("cannot wrap screenshot buffer");
                            } else {
                                bitmapRef.set(bitmap.copy(
                                        Bitmap.Config.ARGB_8888, false));
                            }
                        } finally {
                            buffer.close();
                            latch.countDown();
                        }
                    }

                    @Override
                    public void onFailure(int errorCode) {
                        errorRef.set("screenshot failed: " + errorCode);
                        latch.countDown();
                    }
                });
        if (!latch.await(8, TimeUnit.SECONDS)) {
            return error("timeout", "截屏超时");
        }
        Bitmap bitmap = bitmapRef.get();
        if (bitmap == null) {
            return error("screenshot_failed",
                    errorRef.get() == null ? "截屏失败" : errorRef.get());
        }
        File directory = new File(getCacheDir(), "device");
        if (!directory.exists() && !directory.mkdirs()) {
            bitmap.recycle();
            return error("io_error", "无法创建截图缓存目录");
        }
        File file = new File(directory,
                "screenshot-" + System.currentTimeMillis() + ".png");
        try (FileOutputStream output = new FileOutputStream(file)) {
            if (!bitmap.compress(Bitmap.CompressFormat.PNG, 100, output)) {
                bitmap.recycle();
                return error("io_error", "PNG 编码失败");
            }
        }
        int width = bitmap.getWidth();
        int height = bitmap.getHeight();
        bitmap.recycle();
        JSONObject result = okObject();
        result.put("path", file.getAbsolutePath());
        result.put("width", width);
        result.put("height", height);
        Rect 屏幕 = screenBounds();
        result.put("screen_width", 屏幕.width());
        result.put("screen_height", 屏幕.height());
        result.put("full_screen", true);
        result.put("bytes", file.length());
        return result.toString();
    }
}
