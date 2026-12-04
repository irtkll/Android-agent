package dev.androidagent.uiauto;

import com.android.uiautomator.core.UiDevice;
import com.android.uiautomator.testrunner.UiAutomatorTestCase;

import android.accessibilityservice.AccessibilityService;
import android.accessibilityservice.AccessibilityServiceInfo;
import android.app.UiAutomation;
import android.content.res.Resources;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.util.SparseArray;
import android.view.MotionEvent;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityWindowInfo;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.FileOutputStream;
import java.io.InputStream;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.Locale;

/**
 * ADB 模式的 UI 自动化助手。由 `uiautomator runtest` 以 shell 身份运行，
 * 通过 UiAutomation 提供多窗口节点树、ACTION_SET_TEXT、选区删除和多段手势。
 * 不依赖用户开启无障碍服务。
 */
public final class DeviceAutomation extends UiAutomatorTestCase {
    private static final String 输出路径 = "/data/local/tmp/aa-uiauto-out.json";
    private static final int 最大节点 = 2000;
    private static int 显示宽 = 0;
    private static int 显示高 = 0;

    public void testRun() throws Exception {
        JSONObject 结果 = new JSONObject();
        try {
            Bundle 参数 = getParams();
            String 操作 = 参数 == null ? "" : 参数.getString("op", "");
            String 文本参数 = 参数 == null ? "{}" : 参数.getString("args", "{}");
            JSONObject 请求 = new JSONObject(
                    文本参数 == null || 文本参数.isEmpty() ? "{}" : 文本参数);
            UiAutomation 自动化 = 获取自动化();
            结果.put("ok", true);
            结果.put("backend", "adb-uiautomator");
            if ("dump".equals(操作)) {
                导出界面(自动化, 请求, 结果);
            } else if ("tap_text".equals(操作)) {
                点击文本(自动化, 请求, 结果);
            } else if ("type".equals(操作)) {
                输入文本(自动化, 请求, 结果);
            } else if ("key".equals(操作)) {
                按键(自动化, 请求, 结果);
            } else if ("swipe".equals(操作)) {
                滑动(自动化, 请求, 结果);
            } else if ("scroll".equals(操作)) {
                滚动(自动化, 请求, 结果);
            } else if ("tap".equals(操作)) {
                点击坐标(自动化, 请求, 结果, false);
            } else if ("long_press".equals(操作)) {
                点击坐标(自动化, 请求, 结果, true);
            } else {
                错误(结果, "unsupported", "unknown op: " + 操作);
            }
        } catch (Throwable 异常) {
            结果 = new JSONObject();
            错误(结果, "device_error",
                    异常.getClass().getSimpleName() + ": " + 异常.getMessage());
        }
        写文件(输出路径, 结果.toString());
    }

    /* ---------------------------- 基础设施 ---------------------------- */

    private UiAutomation 获取自动化() throws Exception {
        Object 设备 = getUiDevice();
        try {
            Method 宽方法 = 设备.getClass().getDeclaredMethod("getDisplayWidth");
            宽方法.setAccessible(true);
            显示宽 = (Integer) 宽方法.invoke(设备);
            Method 高方法 = 设备.getClass().getDeclaredMethod("getDisplayHeight");
            高方法.setAccessible(true);
            显示高 = (Integer) 高方法.invoke(设备);
        } catch (Throwable 忽略) {
        }
        Method 桥方法 = 设备.getClass().getDeclaredMethod("getAutomatorBridge");
        桥方法.setAccessible(true);
        Object 桥 = 桥方法.invoke(设备);
        Field 字段 = null;
        for (Class<?> 类 = 桥.getClass(); 类 != null; 类 = 类.getSuperclass()) {
            try {
                字段 = 类.getDeclaredField("mUiAutomation");
                break;
            } catch (NoSuchFieldException 忽略) {
            }
        }
        if (字段 == null) {
            throw new NoSuchFieldException("mUiAutomation");
        }
        字段.setAccessible(true);
        UiAutomation 自动化 = (UiAutomation) 字段.get(桥);
        AccessibilityServiceInfo 信息 = 自动化.getServiceInfo();
        if (信息 != null) {
            信息.eventTypes = AccessibilityEvent.TYPES_ALL_MASK;
            信息.feedbackType = AccessibilityServiceInfo.FEEDBACK_GENERIC;
            信息.notificationTimeout = 0;
            信息.flags |= AccessibilityServiceInfo
                    .FLAG_RETRIEVE_INTERACTIVE_WINDOWS;
            信息.flags |= AccessibilityServiceInfo
                    .FLAG_REQUEST_ENHANCED_WEB_ACCESSIBILITY;
            信息.flags |= AccessibilityServiceInfo
                    .FLAG_REQUEST_TOUCH_EXPLORATION_MODE;
            信息.flags |= AccessibilityServiceInfo
                    .FLAG_REQUEST_ACCESSIBILITY_BUTTON;
            信息.flags |= AccessibilityServiceInfo
                    .FLAG_INCLUDE_NOT_IMPORTANT_VIEWS;
            信息.flags |= AccessibilityServiceInfo
                    .FLAG_REPORT_VIEW_IDS;
            自动化.setServiceInfo(信息);
        }
        Thread.sleep(150);
        return 自动化;
    }

    private static void 错误(JSONObject 结果, String 代码, String 消息) {
        try {
            结果.put("ok", false);
            结果.put("backend", "adb-uiautomator");
            结果.put("code", 代码);
            结果.put("error", 消息 == null ? "device error" : 消息);
        } catch (Exception 忽略) {
        }
    }

    private static void 写文件(String 路径, String 内容) {
        try {
            FileOutputStream 输出 = new FileOutputStream(路径);
            输出.write(内容.getBytes("UTF-8"));
            输出.close();
        } catch (Throwable 忽略) {
        }
    }

    private static String 文本(CharSequence 值) {
        return 值 == null ? "" : 值.toString();
    }

    private static String 转义(String 值) {
        if (值 == null) {
            return "";
        }
        StringBuilder 结果 = new StringBuilder();
        for (int 索引 = 0; 索引 < 值.length(); 索引++) {
            char 字符 = 值.charAt(索引);
            switch (字符) {
                case '\0':
                    break;
                case '\n':
                    结果.append("\\n");
                    break;
                case '\r':
                    结果.append("\\r");
                    break;
                case '\t':
                    结果.append("\\t");
                    break;
                case '"':
                    结果.append("\\\"");
                    break;
                case '\\':
                    结果.append("\\\\");
                    break;
                default:
                    结果.append(字符);
                    break;
            }
        }
        return 结果.toString();
    }

    private static Rect 显示屏幕矩形(int 显示号, List<窗口> 窗口列表) {
        if (显示号 == 0) {
            return 屏幕矩形();
        }
        Rect 结果 = new Rect();
        for (窗口 项 : 窗口列表) {
            if (项.边界.width() <= 0 || 项.边界.height() <= 0) {
                continue;
            }
            if (结果.isEmpty()) {
                结果.set(项.边界);
            } else {
                结果.union(项.边界);
            }
        }
        return 结果;
    }

    private static Rect 屏幕矩形() {
        if (显示宽 > 0 && 显示高 > 0) {
            return new Rect(0, 0, 显示宽, 显示高);
        }
        DisplayMetrics 指标 = Resources.getSystem().getDisplayMetrics();
        return new Rect(0, 0, 指标.widthPixels, 指标.heightPixels);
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

    private static final class 窗口 {
        AccessibilityWindowInfo 信息;
        AccessibilityNodeInfo 根;
        Rect 边界;
        int 类型;
        int 层级;
        boolean 聚焦;
        boolean 活动;
        String 包名;
        long 面积;
    }

    private static List<窗口> 窗口列表(UiAutomation 自动化) {
        return 窗口列表(自动化, 0);
    }

    private static List<窗口> 窗口列表(UiAutomation 自动化, int 显示号) {
        List<窗口> 结果 = new ArrayList<窗口>();
        List<AccessibilityWindowInfo> 原始 = null;
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                SparseArray<List<AccessibilityWindowInfo>> 按显示 =
                        自动化.getWindowsOnAllDisplays();
                if (按显示 != null) {
                    原始 = 按显示.get(显示号);
                }
                if ((原始 == null || 原始.isEmpty()) && 显示号 == 0) {
                    原始 = 自动化.getWindows();
                }
            } else if (显示号 == 0) {
                原始 = 自动化.getWindows();
            }
        } catch (Throwable 异常) {
            return 结果;
        }
        if (原始 == null) {
            return 结果;
        }
        for (AccessibilityWindowInfo 信息 : 原始) {
            if (信息 == null) {
                continue;
            }
            Rect 边界 = new Rect();
            信息.getBoundsInScreen(边界);
            if (边界.width() <= 0 || 边界.height() <= 0) {
                continue;
            }
            AccessibilityNodeInfo 根;
            try {
                根 = 信息.getRoot();
            } catch (Throwable 异常) {
                continue;
            }
            if (根 == null) {
                continue;
            }
            窗口 项 = new 窗口();
            项.信息 = 信息;
            项.根 = 根;
            项.边界 = 边界;
            项.类型 = 信息.getType();
            项.层级 = 信息.getLayer();
            项.聚焦 = 信息.isFocused();
            项.活动 = 信息.isActive();
            项.包名 = 文本(根.getPackageName());
            项.面积 = (long) 边界.width() * 边界.height();
            结果.add(项);
        }
        Collections.sort(结果, new Comparator<窗口>() {
            @Override
            public int compare(窗口 甲, 窗口 乙) {
                int 面积比较 = Long.compare(乙.面积, 甲.面积);
                if (面积比较 != 0) {
                    return 面积比较;
                }
                return Integer.compare(乙.层级, 甲.层级);
            }
        });
        return 结果;
    }

    private static boolean 浮窗(窗口 项, Rect 屏幕) {
        return 项.类型 == AccessibilityWindowInfo.TYPE_APPLICATION &&
                (项.边界.width() < 屏幕.width() ||
                        项.边界.height() < 屏幕.height());
    }

    private static boolean 在屏内(AccessibilityNodeInfo 节点, Rect 屏幕) {
        if (节点 == null) {
            return false;
        }
        Rect 边界 = new Rect();
        节点.getBoundsInScreen(边界);
        if (边界.width() <= 0 || 边界.height() <= 0) {
            return false;
        }
        if (!屏幕.contains(边界.centerX(), 边界.centerY())) {
            return false;
        }
        return 边界.right > 屏幕.left && 边界.left < 屏幕.right &&
                边界.bottom > 屏幕.top && 边界.top < 屏幕.bottom;
    }

    private static boolean 无意义描述(String 值) {
        return "无最近任务".equals(值);
    }

    private static boolean 节点有趣(AccessibilityNodeInfo 节点) {
        String 描述 = 文本(节点.getContentDescription());
        return !文本(节点.getText()).isEmpty() ||
                (!描述.isEmpty() && !无意义描述(描述)) ||
                !文本(节点.getViewIdResourceName()).isEmpty() ||
                节点.isClickable() || 节点.isLongClickable() ||
                节点.isScrollable() || 节点.isEditable() ||
                节点.isFocused() || 节点.isSelected() ||
                节点.isCheckable();
    }

    private static String 边界文本(Rect 边界) {
        return 边界.left + "," + 边界.top + "," +
                边界.right + "," + 边界.bottom;
    }

    /* ---------------------------- dump ---------------------------- */

    private static void 导出界面(UiAutomation 自动化, JSONObject 请求,
                              JSONObject 结果) throws Exception {
        int 显示号 = Math.max(0, 请求.optInt("display", 0));
        String 包名 = 请求.optString("package", "");
        boolean 全部 = 请求.optBoolean("all", false);
        int 上限 = 请求.optInt("max_nodes", 300);
        if (上限 <= 0) {
            上限 = 300;
        }
        if (上限 > 最大节点) {
            上限 = 最大节点;
        }
        List<窗口> 全部窗口 = 窗口列表(自动化, 显示号);
        Rect 屏幕 = 显示屏幕矩形(显示号, 全部窗口);
        List<窗口> 选中 = new ArrayList<窗口>();
        for (窗口 项 : 全部窗口) {
            if (包名.isEmpty() || 包名.equals(项.包名)) {
                选中.add(项);
            }
        }
        if (!包名.isEmpty() && 选中.isEmpty()) {
            错误(结果, "no_window",
                    "no nodes for package '" + 包名 + "' in the adb dump; available: " +
                            可见包名(全部窗口));
            return;
        }
        StringBuilder 文本 = new StringBuilder();
        文本.append("# ui backend=adb-uiautomator ui=uiautomator display=")
                .append(显示号)
                .append(" rotation=")
                .append(屏幕.width() > 屏幕.height() ? 1 : 0)
                .append(" screen=").append(屏幕.width()).append('x')
                .append(屏幕.height())
                .append(" windows=").append(选中.size())
                .append(" windows_total=").append(全部窗口.size());
        String 焦点包 = "";
        for (窗口 项 : 选中) {
            if (项.聚焦 && !项.包名.isEmpty()) {
                焦点包 = 项.包名;
                break;
            }
        }
        文本.append(" focus=").append(焦点包.isEmpty() ? "unknown" : 焦点包)
                .append('\n');
        int[] 数量 = {0};
        boolean[] 截断 = {false};
        for (int 索引 = 0; 索引 < 选中.size(); 索引++) {
            窗口 项 = 选中.get(索引);
            文本.append("# window ").append(索引 + 1).append('/')
                    .append(选中.size())
                    .append(" type=").append(窗口类型名(项.类型))
                    .append(" package=").append(项.包名)
                    .append(" layer=").append(项.层级)
                    .append(" focused=").append(项.聚焦)
                    .append(" active=").append(项.活动)
                    .append(" floating=").append(浮窗(项, 屏幕))
                    .append(" bounds=").append(边界文本(项.边界))
                    .append('\n');
            导出节点(文本, 项.根, 0, 数量, 上限, 全部, 屏幕, 截断);
        }
        if (截断[0] || 数量[0] >= 上限) {
            文本.append("# truncated: showing ").append(数量[0])
                    .append(" nodes (raise max_nodes or set all=true)\n");
        }
        boolean 有可读文本 = java.util.regex.Pattern
                .compile("(?:text|desc)=\"[^\"]+\"")
                .matcher(文本)
                .find();
        String 界面文本 = 文本.toString();
        String 小写 = 界面文本.toLowerCase(Locale.US);
        boolean 可能验证 = 小写.contains("验证") || 小写.contains("滑块") ||
                小写.contains("拼图") || 小写.contains("拖动") ||
                小写.contains("captcha") || 小写.contains("verify") ||
                小写.contains("slide to");
        boolean 有WebView = 界面文本.contains("WebView");
        if (可能验证) {
            文本.append("# warning: possible human verification/captcha on "
                            + "screen. Use device_screenshot and a slow "
                            + "multi-point device_swipe on the visible handle; "
                            + "if the self-drawn challenge keeps rejecting "
                            + "synthetic input, ask the user to complete it "
                            + "manually.\n");
        } else if (有WebView && 数量[0] < 30) {
            文本.append("# hint: WebView/custom-rendered content with few "
                            + "readable nodes; use device_screenshot for visual "
                            + "grounding. Verification sliders may need a slow "
                            + "drag or manual completion.\n");
        }
        if (!有可读文本) {
            文本.append("# hint: this window has no readable text "
                            + "(self-drawn/canvas). If you can read images, "
                            + "call device_screenshot with attach=true, then "
                            + "tap coordinates from the screenshot.\n");
        }
        if (文本.indexOf(" row=") >= 0) {
            文本.append("# list hint: list items carry row=i (1-based); a "
                            + "scrollable container may carry collection "
                            + "rows=n. After scrolling, compare row numbers to "
                            + "avoid re-reading the same rows; if the total is "
                            + "unknown, keep a seen-text set instead.\n");
        }
        结果.put("text", 文本.toString());
        结果.put("windows", 选中.size());
        结果.put("windows_total", 全部窗口.size());
        结果.put("nodes", 数量[0]);
        结果.put("package", 包名);
        结果.put("truncated", 截断[0]);
        结果.put("possible_captcha", 可能验证);
        结果.put("webview", 有WebView);
    }

    private static String 可见包名(List<窗口> 窗口列表) {
        StringBuilder 结果 = new StringBuilder();
        List<String> 已见 = new ArrayList<String>();
        for (窗口 项 : 窗口列表) {
            if (项.包名.isEmpty() || 已见.contains(项.包名)) {
                continue;
            }
            if (结果.length() > 0) {
                结果.append(", ");
            }
            结果.append(项.包名);
            已见.add(项.包名);
            if (已见.size() >= 8) {
                break;
            }
        }
        return 结果.length() == 0 ? "(unknown)" : 结果.toString();
    }

    private static void 导出节点(StringBuilder 输出,
                              AccessibilityNodeInfo 节点, int 深度,
                              int[] 数量, int 上限, boolean 全部,
                              Rect 屏幕, boolean[] 截断) {
        if (节点 == null || 数量[0] >= 上限) {
            if (节点 != null) {
                截断[0] = true;
            }
            return;
        }
        Rect 边界 = new Rect();
        节点.getBoundsInScreen(边界);
        boolean 可见 = 节点.isVisibleToUser();
        boolean 可用 = 边界.width() > 0 && 边界.height() > 0 &&
                边界.width() <= Math.max(屏幕.width(), 1) * 4 &&
                边界.height() <= Math.max(屏幕.height(), 1) * 4;
        if ((全部 || 节点有趣(节点)) && 可见 && 可用) {
            for (int 缩进 = 0; 缩进 < 深度 + 2; 缩进++) {
                输出.append("  ");
            }
            输出.append('[').append(数量[0]).append("] ")
                    .append(文本(节点.getClassName()))
                    .append(" text=\"").append(转义(文本(节点.getText())))
                    .append("\" id=\"")
                    .append(转义(文本(节点.getViewIdResourceName())))
                    .append("\" bounds=").append(边界文本(边界));
            /* 列表容器把行号暴露出来，长列表滚动时模型才能判断自己
             * 当前在哪一行、是否重复读了同一屏。 */
            AccessibilityNodeInfo.CollectionItemInfo 列表项 =
                    节点.getCollectionItemInfo();
            if (列表项 != null) {
                int 行 = 列表项.getRowIndex();
                int 列 = 列表项.getColumnIndex();
                if (行 >= 0) {
                    输出.append(" row=").append(行 + 1);
                }
                if (列 > 0) {
                    输出.append(" col=").append(列 + 1);
                }
            }
            AccessibilityNodeInfo.CollectionInfo 集合 =
                    节点.getCollectionInfo();
            if (集合 != null) {
                int 行数 = 集合.getRowCount();
                int 列数 = 集合.getColumnCount();
                输出.append(" collection");
                if (行数 > 0) {
                    输出.append(" rows=").append(行数);
                }
                if (列数 > 0) {
                    输出.append(" cols=").append(列数);
                }
            }
            if (!文本(节点.getContentDescription()).isEmpty()) {
                输出.append(" desc=\"")
                        .append(转义(文本(节点.getContentDescription())))
                        .append('"');
            }
            if (节点.isClickable()) {
                输出.append(" clickable");
            }
            if (节点.isLongClickable()) {
                输出.append(" long-clickable");
            }
            if (节点.isScrollable()) {
                输出.append(" scrollable");
            }
            if (节点.isEditable()) {
                输出.append(" editable");
            }
            if (节点.isFocused()) {
                输出.append(" focused");
            }
            if (节点.isSelected()) {
                输出.append(" selected");
            }
            if (节点.isCheckable() && 节点.isChecked()) {
                输出.append(" checked");
            }
            if (节点.isPassword()) {
                输出.append(" password");
            }
            if (!节点.isEnabled()) {
                输出.append(" disabled");
            }
            if (!屏幕.contains(边界.centerX(), 边界.centerY())) {
                输出.append(" out-of-bounds");
            }
            输出.append('\n');
            数量[0]++;
        }
        int 子节点 = 节点.getChildCount();
        for (int 索引 = 0; 索引 < 子节点; 索引++) {
            AccessibilityNodeInfo 子 = 节点.getChild(索引);
            if (子 != null) {
                导出节点(输出, 子, 深度 + 1, 数量, 上限, 全部, 屏幕, 截断);
            }
        }
    }

    /* ---------------------------- 节点匹配 ---------------------------- */

    private static boolean 包含(String 值, String 目标) {
        return 值 != null && 目标 != null &&
                值.toLowerCase(Locale.ROOT)
                        .contains(目标.toLowerCase(Locale.ROOT));
    }

    private static boolean 匹配(AccessibilityNodeInfo 节点, String 文本,
                               String 标识, String 描述, boolean 精确) {
        boolean 有 = false;
        if (文本 != null) {
            有 = true;
            String 节点文本 = 文本(节点.getText());
            String 节点描述 = 文本(节点.getContentDescription());
            boolean 命中 = 精确
                    ? 文本.equals(节点文本) || 文本.equals(节点描述)
                    : 包含(节点文本, 文本) || 包含(节点描述, 文本);
            if (!命中) {
                return false;
            }
        }
        if (标识 != null) {
            有 = true;
            String 视图 = 节点.getViewIdResourceName();
            if (视图 == null ||
                    (!视图.equals(标识) && !视图.endsWith(标识))) {
                return false;
            }
        }
        if (描述 != null) {
            有 = true;
            boolean 命中 = 精确
                    ? 描述.equals(文本(节点.getContentDescription()))
                    : 包含(文本(节点.getContentDescription()), 描述);
            if (!命中) {
                return false;
            }
        }
        return 有;
    }

    private static boolean 在WebView节点内(AccessibilityNodeInfo 节点) {
        AccessibilityNodeInfo 当前 = 节点;
        for (int 深度 = 0; 当前 != null && 深度 < 64; 深度++) {
            String 类名 = 文本(当前.getClassName());
            if (类名.contains("WebView")) {
                return true;
            }
            当前 = 当前.getParent();
        }
        return false;
    }

    private static AccessibilityNodeInfo 找可点击(
            AccessibilityNodeInfo 节点) {
        AccessibilityNodeInfo 当前 = 节点;
        while (当前 != null) {
            if (当前.isClickable() && 当前.isEnabled()) {
                return 当前;
            }
            当前 = 当前.getParent();
        }
        return 节点;
    }

    private static AccessibilityNodeInfo 查找匹配(
            AccessibilityNodeInfo 节点, String 文本, String 标识,
            String 描述, boolean 精确, int 目标序号, int[] 已见,
            int[] 屏外, List<String> 候选, Rect 屏幕,
            boolean 只接受可点击) {
        if (节点 == null) {
            return null;
        }
        if (匹配(节点, 文本, 标识, 描述, 精确)) {
            if (在屏内(节点, 屏幕)) {
                AccessibilityNodeInfo 目标 = 找可点击(节点);
                boolean 可点击 = 目标.isClickable() && 目标.isEnabled();
                if (!只接受可点击 || 可点击) {
                    if (已见[0] == 目标序号) {
                        return 节点;
                    }
                    已见[0]++;
                }
            } else {
                屏外[0]++;
            }
        } else if (候选.size() < 8) {
            String 值 = 文本(节点.getText());
            if (值.isEmpty()) {
                值 = 文本(节点.getContentDescription());
            }
            if (!值.isEmpty() && !候选.contains(值)) {
                候选.add(值);
            }
        }
        int 子节点 = 节点.getChildCount();
        for (int 索引 = 0; 索引 < 子节点; 索引++) {
            AccessibilityNodeInfo 找到 = 查找匹配(
                    节点.getChild(索引), 文本, 标识, 描述, 精确,
                    目标序号, 已见, 屏外, 候选, 屏幕, 只接受可点击);
            if (找到 != null) {
                return 找到;
            }
        }
        return null;
    }

    private static String 遮挡窗口(List<窗口> 窗口列表, int x, int y,
                                窗口 命中) {
        String 结果 = "";
        int 最高 = Integer.MIN_VALUE;
        for (窗口 项 : 窗口列表) {
            if (项 == 命中 || 项.边界 == null ||
                    !项.边界.contains(x, y)) {
                continue;
            }
            if (项.层级 > 最高) {
                最高 = 项.层级;
                结果 = 项.包名;
            }
        }
        return 结果;
    }

    /* ---------------------------- 手势 ---------------------------- */

    private static boolean 注入事件(UiAutomation 自动化, MotionEvent 事件) {
        boolean 成功 = 自动化.injectInputEvent(事件, true);
        事件.recycle();
        return 成功;
    }

    private static boolean 点按(UiAutomation 自动化, int x, int y,
                              long 时长) throws Exception {
        long 按下时间 = SystemClock.uptimeMillis();
        MotionEvent 按下 = MotionEvent.obtain(按下时间, 按下时间,
                MotionEvent.ACTION_DOWN, x, y, 0);
        if (!注入事件(自动化, 按下)) {
            return false;
        }
        Thread.sleep(Math.max(1, 时长));
        long 抬起时间 = SystemClock.uptimeMillis();
        MotionEvent 抬起 = MotionEvent.obtain(按下时间, 抬起时间,
                MotionEvent.ACTION_UP, x, y, 0);
        return 注入事件(自动化, 抬起);
    }

    private static boolean 注入滑动(UiAutomation 自动化, List<int[]> 点,
                                 long 时长, long 停留) throws Exception {
        if (点.size() < 2) {
            return false;
        }
        long 总长 = 0;
        for (int 索引 = 1; 索引 < 点.size(); 索引++) {
            int[] 前 = 点.get(索引 - 1);
            int[] 后 = 点.get(索引);
            总长 += (long) Math.hypot(后[0] - 前[0], 后[1] - 前[1]);
        }
        long[] 段时长 = new long[点.size() - 1];
        long 已分配 = 0;
        for (int 索引 = 1; 索引 < 点.size(); 索引++) {
            int[] 前 = 点.get(索引 - 1);
            int[] 后 = 点.get(索引);
            double 段长 = Math.hypot(后[0] - 前[0], 后[1] - 前[1]);
            段时长[索引 - 1] = Math.max(1, Math.round(
                    时长 * (总长 > 0 ? 段长 / 总长 : 1.0 / 段时长.length)));
            已分配 += 段时长[索引 - 1];
        }
        if (已分配 != 时长) {
            段时长[段时长.length - 1] += 时长 - 已分配;
            if (段时长[段时长.length - 1] < 1) {
                段时长[段时长.length - 1] = 1;
            }
        }
        long 按下时间 = SystemClock.uptimeMillis();
        int[] 起点 = 点.get(0);
        MotionEvent 按下 = MotionEvent.obtain(按下时间, 按下时间,
                MotionEvent.ACTION_DOWN, 起点[0], 起点[1], 0);
        if (!注入事件(自动化, 按下)) {
            return false;
        }
        long 开始 = SystemClock.uptimeMillis();
        long 已用 = 0;
        for (int 索引 = 1; 索引 < 点.size(); 索引++) {
            int[] 前 = 点.get(索引 - 1);
            int[] 后 = 点.get(索引);
            long 段 = 段时长[索引 - 1];
            int 步数 = Math.max(1, (int) (段 / 16));
            for (int 步 = 1; 步 <= 步数; 步++) {
                long 目标时刻 = 开始 + 已用 + 段 * 步 / 步数;
                long 等待 = 目标时刻 - SystemClock.uptimeMillis();
                if (等待 > 0) {
                    Thread.sleep(等待);
                }
                int x = 前[0] + (后[0] - 前[0]) * 步 / 步数;
                int y = 前[1] + (后[1] - 前[1]) * 步 / 步数;
                MotionEvent 移动 = MotionEvent.obtain(按下时间,
                        SystemClock.uptimeMillis(), MotionEvent.ACTION_MOVE,
                        x, y, 0);
                if (!注入事件(自动化, 移动)) {
                    return false;
                }
            }
            已用 += 段;
        }
        if (停留 > 0) {
            Thread.sleep(停留);
        }
        int[] 终点 = 点.get(点.size() - 1);
        MotionEvent 抬起 = MotionEvent.obtain(按下时间,
                SystemClock.uptimeMillis(), MotionEvent.ACTION_UP,
                终点[0], 终点[1], 0);
        return 注入事件(自动化, 抬起);
    }

    private static int[] 限制点(Rect 屏幕, int x, int y) {
        return new int[]{
                Math.max(屏幕.left, Math.min(屏幕.right - 1, x)),
                Math.max(屏幕.top, Math.min(屏幕.bottom - 1, y))
        };
    }

    private static int[] 停留偏移(Rect 屏幕, int x, int y) {
        int 横移 = x < 屏幕.right - 1 ? 1 : (x > 屏幕.left ? -1 : 0);
        int 纵移 = 横移 == 0
                ? (y < 屏幕.bottom - 1 ? 1 : (y > 屏幕.top ? -1 : 0))
                : 0;
        return new int[]{x + 横移, y + 纵移};
    }

    /* ---------------------------- tap_text ---------------------------- */

    private static void 点击文本(UiAutomation 自动化, JSONObject 请求,
                              JSONObject 结果) throws Exception {
        String 文本 = 请求.has("text") ? 请求.optString("text", "") : null;
        String 标识 = 请求.has("resource_id")
                ? 请求.optString("resource_id", "") : null;
        String 描述 = 请求.has("desc") ? 请求.optString("desc", "") : null;
        String 包名 = 请求.optString("package", "");
        boolean 精确 = 请求.optBoolean("exact", false);
        int 序号 = Math.max(0, 请求.optInt("index", 0));
        int 等待 = Math.max(0, Math.min(5000, 请求.optInt("wait_ms", 0)));
        int 显示号 = Math.max(0, 请求.optInt("display", 0));
        if ((文本 == null || 文本.isEmpty()) &&
                (标识 == null || 标识.isEmpty()) &&
                (描述 == null || 描述.isEmpty())) {
            错误(结果, "invalid_args", "tap_text requires text, resource_id, or desc");
            return;
        }
        List<窗口> 全部窗口 = 窗口列表(自动化, 显示号);
        Rect 屏幕 = 显示屏幕矩形(显示号, 全部窗口);
        List<窗口> 选中 = new ArrayList<窗口>();
        for (窗口 项 : 全部窗口) {
            if (包名.isEmpty() || 包名.equals(项.包名)) {
                选中.add(项);
            }
        }
        if (!包名.isEmpty() && 选中.isEmpty()) {
            错误(结果, "no_window",
                    "no window for package '" + 包名 + "'; available: " +
                            可见包名(全部窗口));
            return;
        }
        int[] 已见 = {0};
        int[] 屏外 = {0};
        List<String> 候选 = new ArrayList<String>();
        AccessibilityNodeInfo 节点 = null;
        窗口 命中 = null;
        /* 先精确匹配，再退回包含匹配；避免点“搜索”时命中“清除搜索”。 */
        boolean[] 模式 = 精确
                ? new boolean[]{true} : new boolean[]{true, false};
        for (int 模式索引 = 0; 模式索引 < 模式.length && 节点 == null;
             模式索引++) {
            for (int 可点击索引 = 0; 可点击索引 < 2 && 节点 == null;
                 可点击索引++) {
                已见[0] = 0;
                屏外[0] = 0;
                候选.clear();
                for (窗口 项 : 选中) {
                    节点 = 查找匹配(项.根, 文本, 标识, 描述, 模式[模式索引],
                            序号, 已见, 屏外, 候选, 屏幕, 可点击索引 == 0);
                    if (节点 != null) {
                        命中 = 项;
                        break;
                    }
                }
            }
        }
        if (节点 == null) {
            StringBuilder 消息 = new StringBuilder("no matching node");
            if (已见[0] > 0) {
                消息.append(" (only ").append(已见[0])
                        .append(" usable match(es), index out of range)");
            }
            if (屏外[0] > 0) {
                消息.append("; ").append(屏外[0])
                        .append(" match(es) are off-screen");
            }
            if (!候选.isEmpty()) {
                消息.append("; candidates: ");
                for (int 索引 = 0; 索引 < 候选.size(); 索引++) {
                    if (索引 > 0) {
                        消息.append(" | ");
                    }
                    消息.append(候选.get(索引));
                }
            }
            错误(结果, 屏外[0] > 0 ? "out_of_bounds" : "no_match",
                    消息.toString());
            结果.put("offscreen_skipped", 屏外[0]);
            return;
        }
        AccessibilityNodeInfo 目标 = 找可点击(节点);
        Rect 节点边界 = new Rect();
        Rect 目标边界 = new Rect();
        节点.getBoundsInScreen(节点边界);
        目标.getBoundsInScreen(目标边界);
        Rect 可见 = new Rect(目标边界);
        if (!可见.intersect(屏幕) || 可见.width() <= 0 ||
                可见.height() <= 0) {
            可见.set(节点边界);
            if (!可见.intersect(屏幕) || 可见.width() <= 0 ||
                    可见.height() <= 0) {
                错误(结果, "out_of_bounds",
                        "target node is completely off-screen");
                return;
            }
        }
        int x = 可见.centerX();
        int y = 可见.centerY();
        String 遮挡 = 遮挡窗口(全部窗口, x, y, 命中);
        String 节点文本 = 文本(节点.getText());
        String 节点描述 = 文本(节点.getContentDescription());
        String 节点标识 = 文本(节点.getViewIdResourceName());
        String 节点类名 = 文本(节点.getClassName());
        String 节点包名 = 文本(节点.getPackageName());
        String 节点边界文本 = 边界文本(节点边界);
        String 目标边界文本 = 边界文本(目标边界);
        boolean 目标可点击 = 目标.isClickable() && 目标.isEnabled();
        boolean WebView内 = 在WebView节点内(节点) || 在WebView节点内(目标);
        if (WebView内) {
            /* WebView 的可点击祖先通常是整块 WebView；真正要点的 DOM
             * 文本节点没有 clickable 标记，必须按节点中心注入触摸。 */
            可见.set(节点边界);
            if (!可见.intersect(屏幕) || 可见.width() <= 0 ||
                    可见.height() <= 0) {
                错误(结果, "out_of_bounds",
                        "WebView text node is off-screen");
                return;
            }
            x = 可见.centerX();
            y = 可见.centerY();
        }
        boolean 已点击 = false;
        if (目标可点击 && !WebView内) {
            try {
                已点击 = 目标.performAction(
                        AccessibilityNodeInfo.ACTION_CLICK);
            } catch (Throwable 异常) {
                已点击 = false;
            }
        }
        String 方法 = 已点击 ? "action" : "gesture";
        if (!已点击) {
            if (!遮挡.isEmpty()) {
                错误(结果, "occluded",
                        "target is covered by " + 遮挡 +
                                " and ACTION_CLICK failed; coordinate tap " +
                                "would hit the covering window");
                结果.put("occluded_by", 遮挡);
                return;
            }
            if (!点按(自动化, x, y, 100)) {
                错误(结果, "gesture_failed", "cannot inject tap gesture");
                return;
            }
            已点击 = true;
        }
        if (等待 > 0) {
            Thread.sleep(等待);
        }
        结果.put("action", "tap_text");
        结果.put("x", x);
        结果.put("y", y);
        结果.put("coord_source",
                "action".equals(方法) ? "node_bounds" : "gesture");
        结果.put("text", 节点文本);
        结果.put("desc", 节点描述);
        结果.put("resource_id", 节点标识);
        结果.put("class", 节点类名);
        结果.put("clicked", 已点击);
        结果.put("method", 方法);
        结果.put("webview_gesture", WebView内);
        结果.put("target_clickable", 目标可点击);
        结果.put("matched_bounds", 节点边界文本);
        结果.put("target_bounds", 目标边界文本);
        结果.put("package", 节点包名);
        结果.put("window_bounds", 命中 == null ? "" : 边界文本(命中.边界));
        结果.put("offscreen_skipped", 屏外[0]);
        if (!遮挡.isEmpty()) {
            结果.put("occluded_by", 遮挡);
        }
    }

    /* ---------------------------- 输入 ---------------------------- */

    private static AccessibilityNodeInfo 找可编辑(
            AccessibilityNodeInfo 节点) {
        if (节点 == null) {
            return null;
        }
        if (节点.isEditable() && 节点.isEnabled()) {
            return 节点;
        }
        int 子节点 = 节点.getChildCount();
        for (int 索引 = 0; 索引 < 子节点; 索引++) {
            AccessibilityNodeInfo 找到 = 找可编辑(节点.getChild(索引));
            if (找到 != null) {
                return 找到;
            }
        }
        return null;
    }

    private static AccessibilityNodeInfo 聚焦输入框(UiAutomation 自动化) {
        return 聚焦输入框(自动化, 0);
    }

    private static AccessibilityNodeInfo 聚焦输入框(UiAutomation 自动化,
                                                  int 显示号) {
        List<窗口> 窗口列表 = 窗口列表(自动化, 显示号);
        for (窗口 项 : 窗口列表) {
            AccessibilityNodeInfo 焦点 = 项.根.findFocus(
                    AccessibilityNodeInfo.FOCUS_INPUT);
            if (焦点 != null && 焦点.isEditable()) {
                return 焦点;
            }
        }
        for (窗口 项 : 窗口列表) {
            AccessibilityNodeInfo 找到 = 找可编辑(项.根);
            if (找到 != null) {
                return 找到;
            }
        }
        return null;
    }

    private static boolean 设置文本(AccessibilityNodeInfo 节点, String 值) {
        Bundle 参数 = new Bundle();
        参数.putCharSequence(
                AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE,
                值);
        return 节点.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, 参数);
    }

    private static boolean 等待文本(AccessibilityNodeInfo 节点, String 期望)
            throws Exception {
        for (int 尝试 = 0; 尝试 < 4; 尝试++) {
            if (节点.refresh() && 文本(节点.getText()).equals(期望)) {
                return true;
            }
            Thread.sleep(40);
        }
        return false;
    }

    /* 坐标点命中的最深层可操作节点。优先用 ACTION_CLICK/FOCUS 聚焦，
     * 因为纯手势点按在部分自绘输入框上只移动焦点、不建立输入连接。 */
    private static AccessibilityNodeInfo 坐标节点(
            AccessibilityNodeInfo 节点, int x, int y) {
        if (节点 == null || !节点.isVisibleToUser()) {
            return null;
        }
        Rect 边界 = new Rect();
        节点.getBoundsInScreen(边界);
        if (x < 边界.left || x >= 边界.right ||
                y < 边界.top || y >= 边界.bottom) {
            return null;
        }
        int 子节点 = 节点.getChildCount();
        for (int 索引 = 0; 索引 < 子节点; 索引++) {
            AccessibilityNodeInfo 找到 =
                    坐标节点(节点.getChild(索引), x, y);
            if (找到 != null) {
                return 找到;
            }
        }
        if (节点.isEditable() || 节点.isClickable()) {
            return 节点;
        }
        return null;
    }

    private static AccessibilityNodeInfo 坐标节点(
            UiAutomation 自动化, int x, int y) {
        return 坐标节点(自动化, x, y, 0);
    }

    private static AccessibilityNodeInfo 坐标节点(
            UiAutomation 自动化, int x, int y, int 显示号) {
        for (窗口 项 : 窗口列表(自动化, 显示号)) {
            AccessibilityNodeInfo 找到 = 坐标节点(项.根, x, y);
            if (找到 != null) {
                return 找到;
            }
        }
        return null;
    }

    private static void 输入文本(UiAutomation 自动化, JSONObject 请求,
                              JSONObject 结果) throws Exception {
        String 值 = 请求.optString("text", "");
        boolean 清空 = 请求.optBoolean("clear", false);
        boolean 替换 = 清空 || 请求.optBoolean("replace", false);
        boolean 提交 = 请求.optBoolean("submit", false);
        int x = 请求.optInt("x", -1);
        int y = 请求.optInt("y", -1);
        int 显示号 = Math.max(0, 请求.optInt("display", 0));
        if (清空) {
            值 = "";
        }
        if (值.isEmpty() && !替换) {
            错误(结果, "invalid_args", "text is empty");
            return;
        }
        if (x >= 0 && y >= 0) {
            AccessibilityNodeInfo 目标 = 坐标节点(自动化, x, y, 显示号);
            boolean 聚焦 = false;
            if (目标 != null) {
                聚焦 = 目标.performAction(
                        AccessibilityNodeInfo.ACTION_CLICK);
                if (!聚焦) {
                    聚焦 = 目标.performAction(
                            AccessibilityNodeInfo.ACTION_FOCUS);
                }
            }
            if (!聚焦 && 显示号 == 0 &&
                    !点按(自动化, x, y, 60)) {
                错误(结果, "gesture_failed", "cannot tap input field");
                return;
            }
            if (!聚焦 && 显示号 != 0) {
                错误(结果, "no_focus",
                        "no editable node under x,y on display " + 显示号
                        + "; tap through input -d first");
                return;
            }
            Thread.sleep(180);
        }
        AccessibilityNodeInfo 焦点 = 聚焦输入框(自动化, 显示号);
        if (焦点 == null) {
            错误(结果, "no_focus",
                    "no focused editable field; tap it first or pass x,y");
            return;
        }
        焦点.refresh();
        String 当前 = 文本(焦点.getText());
        String 期望 = 替换 ? 值 : 当前 + 值;
        boolean 完成 = 设置文本(焦点, 期望);
        if (!完成) {
            焦点.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
            完成 = 设置文本(焦点, 期望);
        }
        if (!完成) {
            错误(结果, "set_text_failed",
                    "the field rejected ACTION_SET_TEXT");
            return;
        }
        boolean 已验证 = 等待文本(焦点, 期望);
        if (!已验证) {
            /* 自绘/WebView 输入框可能吞掉第一次 ACTION_SET_TEXT；整体
             * 替换重试不会造成追加重复。 */
            焦点.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
            Thread.sleep(80);
            if (焦点.refresh() && 设置文本(焦点, 期望)) {
                已验证 = 等待文本(焦点, 期望);
            }
        }
        if (!已验证 && 期望.isEmpty()) {
            String 提示 = 文本(焦点.getHintText());
            if (!提示.isEmpty()) {
                已验证 = 等待文本(焦点, 提示);
            }
        }
        焦点.refresh();
        String 之后 = 文本(焦点.getText());
        boolean 已提交 = false;
        if (提交 && Build.VERSION.SDK_INT >= 30) {
            已提交 = 焦点.performAction(
                    AccessibilityNodeInfo.AccessibilityAction
                            .ACTION_IME_ENTER.getId());
        }
        结果.put("action", "type");
        结果.put("bytes", 值.getBytes("UTF-8").length);
        结果.put("unicode", !是ASCII(值));
        结果.put("mode", 清空 ? "clear" : (替换 ? "replace" : "append"));
        结果.put("before_length", 当前.length());
        结果.put("after_length", 已验证 ? 期望.length() : 之后.length());
        结果.put("verified", 已验证);
        结果.put("submitted", 已提交);
    }

    private static boolean 是ASCII(String 值) {
        for (int 索引 = 0; 索引 < 值.length(); 索引++) {
            if (值.charAt(索引) >= 0x80) {
                return false;
            }
        }
        return true;
    }

    /* ---------------------------- 按键 ---------------------------- */

    private static void 执行Shell(UiAutomation 自动化, String 命令)
            throws Exception {
        ParcelFileDescriptor 描述符 = 自动化.executeShellCommand(命令);
        if (描述符 == null) {
            return;
        }
        InputStream 输入 = new ParcelFileDescriptor.AutoCloseInputStream(
                描述符);
        byte[] 缓冲 = new byte[4096];
        while (输入.read(缓冲) >= 0) {
        }
        输入.close();
    }

    private static void 按键(UiAutomation 自动化, JSONObject 请求,
                          JSONObject 结果) throws Exception {
        String 名称 = String.valueOf(请求.opt("key"));
        String 规范 = 名称.toLowerCase(Locale.ROOT);
        int 次数 = Math.max(1, Math.min(20, 请求.optInt("count", 1)));
        int 等待 = Math.max(0, Math.min(5000, 请求.optInt("wait_ms", 0)));
        int 全局 = -1;
        if ("back".equals(规范) || "4".equals(规范)) {
            全局 = AccessibilityService.GLOBAL_ACTION_BACK;
        } else if ("home".equals(规范) || "3".equals(规范)) {
            全局 = AccessibilityService.GLOBAL_ACTION_HOME;
        } else if ("recents".equals(规范) || "app_switch".equals(规范) ||
                "187".equals(规范)) {
            全局 = AccessibilityService.GLOBAL_ACTION_RECENTS;
        } else if ("notification".equals(规范) ||
                "notifications".equals(规范) || "83".equals(规范)) {
            全局 = AccessibilityService.GLOBAL_ACTION_NOTIFICATIONS;
        }
        int 已应用 = 0;
        int 选中 = -1;
        if (全局 >= 0) {
            for (int 索引 = 0; 索引 < 次数; 索引++) {
                if (!自动化.performGlobalAction(全局)) {
                    错误(结果, "key_failed", "global action failed");
                    return;
                }
                已应用++;
            }
        } else if ("enter".equals(规范) || "66".equals(规范)) {
            for (int 索引 = 0; 索引 < 次数; 索引++) {
                AccessibilityNodeInfo 焦点 = 聚焦输入框(自动化);
                if (焦点 == null || Build.VERSION.SDK_INT < 30 ||
                        !焦点.performAction(
                                AccessibilityNodeInfo.AccessibilityAction
                                        .ACTION_IME_ENTER.getId())) {
                    if (已应用 == 0) {
                        错误(结果, "unsupported",
                                "enter requires a focused field on Android 11+");
                        return;
                    }
                    break;
                }
                已应用++;
            }
        } else if ("delete".equals(规范) ||
                "backspace".equals(规范) || "67".equals(规范)) {
            AccessibilityNodeInfo 焦点 = 聚焦输入框(自动化);
            if (焦点 == null) {
                错误(结果, "no_focus", "no focused editable field");
                return;
            }
            焦点.refresh();
            String 当前 = 文本(焦点.getText());
            int 长度 = 当前.length();
            int 起 = 焦点.getTextSelectionStart();
            int 止 = 焦点.getTextSelectionEnd();
            boolean 有选区 = 起 >= 0 && 止 > 起 && 起 <= 长度 && 止 <= 长度;
            String 期望;
            int 删除码点;
            int 光标;
            if (有选区) {
                int 选区码点 = 当前.codePointCount(起, 止);
                int 额外 = Math.max(0, 次数 - 1);
                int 前文 = 当前.codePointCount(0, 起);
                int 保留 = Math.max(0, 前文 - 额外);
                int 新起 = 当前.offsetByCodePoints(0, 保留);
                期望 = 当前.substring(0, 新起) + 当前.substring(止);
                删除码点 = 选区码点 + (前文 - 保留);
                光标 = 新起;
                选中 = 选区码点;
            } else {
                int 总码点 = 当前.codePointCount(0, 长度);
                删除码点 = Math.min(次数, 总码点);
                int 新长 = 当前.offsetByCodePoints(长度, -删除码点);
                期望 = 当前.substring(0, 新长);
                光标 = 新长;
            }
            if (删除码点 > 0) {
                boolean 完成 = 设置文本(焦点, 期望);
                if (!完成) {
                    焦点.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
                    完成 = 设置文本(焦点, 期望);
                }
                if (!完成) {
                    错误(结果, "set_text_failed", "delete failed");
                    return;
                }
                boolean 已验证 = 等待文本(焦点, 期望);
                if (!已验证 && 期望.isEmpty()) {
                    String 提示 = 文本(焦点.getHintText());
                    if (!提示.isEmpty()) {
                        已验证 = 等待文本(焦点, 提示);
                    }
                }
                if (!已验证) {
                    if (焦点.refresh() && 设置文本(焦点, 期望) &&
                            等待文本(焦点, 期望)) {
                        已验证 = true;
                    }
                }
                if (!已验证) {
                    错误(结果, "delete_not_verified",
                            "text readback does not match after delete");
                    return;
                }
                Bundle 选区 = new Bundle();
                选区.putInt(
                        AccessibilityNodeInfo
                                .ACTION_ARGUMENT_SELECTION_START_INT,
                        光标);
                选区.putInt(
                        AccessibilityNodeInfo
                                .ACTION_ARGUMENT_SELECTION_END_INT,
                        光标);
                焦点.performAction(
                        AccessibilityNodeInfo.ACTION_SET_SELECTION, 选区);
                已应用 = 删除码点;
            }
        } else if ("select_all".equals(规范)) {
            AccessibilityNodeInfo 焦点 = 聚焦输入框(自动化);
            if (焦点 == null) {
                错误(结果, "no_focus", "no focused editable field");
                return;
            }
            焦点.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
            焦点.refresh();
            String 当前 = 文本(焦点.getText());
            int 长度 = 当前.length();
            if (长度 == 0) {
                已应用 = 1;
                选中 = 0;
            } else {
                Bundle 选区 = new Bundle();
                选区.putInt(
                        AccessibilityNodeInfo
                                .ACTION_ARGUMENT_SELECTION_START_INT, 0);
                选区.putInt(
                        AccessibilityNodeInfo
                                .ACTION_ARGUMENT_SELECTION_END_INT, 长度);
                if (!焦点.performAction(
                        AccessibilityNodeInfo.ACTION_SET_SELECTION, 选区)) {
                    错误(结果, "action_failed",
                            "field rejected ACTION_SET_SELECTION");
                    return;
                }
                int 实际起 = -1;
                int 实际止 = -1;
                for (int 尝试 = 0; 尝试 < 4; 尝试++) {
                    if (焦点.refresh()) {
                        实际起 = 焦点.getTextSelectionStart();
                        实际止 = 焦点.getTextSelectionEnd();
                        if (实际起 == 0 && 实际止 >= 长度) {
                            break;
                        }
                    }
                    Thread.sleep(30);
                }
                if (实际起 == 0 && 实际止 >= 长度) {
                    选中 = Math.min(长度, 实际止 - 实际起);
                } else if (实际起 < 0 && 实际止 < 0) {
                    选中 = 长度;
                    结果.put("selection_verified", false);
                } else {
                    错误(结果, "select_all_failed",
                            "selection readback mismatch: " + 实际起 +
                                    ".." + 实际止 + " / " + 长度);
                    return;
                }
                已应用 = 1;
            }
        } else if ("space".equals(规范) || "62".equals(规范) ||
                "tab".equals(规范) || "61".equals(规范)) {
            AccessibilityNodeInfo 焦点 = 聚焦输入框(自动化);
            if (焦点 == null) {
                错误(结果, "no_focus", "no focused editable field");
                return;
            }
            String 追加 = "tab".equals(规范) || "61".equals(规范)
                    ? "\t" : " ";
            for (int 索引 = 0; 索引 < 次数; 索引++) {
                if (!焦点.refresh()) {
                    焦点 = 聚焦输入框(自动化);
                }
                if (焦点 == null || !设置文本(焦点,
                        文本(焦点.getText()) + 追加)) {
                    if (已应用 == 0) {
                        错误(结果, "set_text_failed",
                                "cannot append key text");
                        return;
                    }
                    break;
                }
                已应用++;
            }
        } else {
            int 键码 = -1;
            try {
                键码 = Integer.parseInt(规范);
            } catch (NumberFormatException 忽略) {
                键码 = 键码表(规范);
            }
            if (键码 <= 0) {
                错误(结果, "unsupported",
                        "unsupported key in adb uiautomator backend: " + 名称);
                return;
            }
            StringBuilder 命令 = new StringBuilder("input keyevent");
            for (int 索引 = 0; 索引 < 次数; 索引++) {
                命令.append(' ').append(键码);
            }
            执行Shell(自动化, 命令.toString());
            已应用 = 次数;
        }
        if (等待 > 0) {
            Thread.sleep(等待);
        }
        结果.put("action", "key");
        结果.put("key", 名称);
        结果.put("count", 次数);
        结果.put("applied", 已应用);
        if (选中 >= 0) {
            结果.put("selected_length", 选中);
        }
        if (!结果.has("selection_verified") && 选中 >= 0) {
            结果.put("selection_verified", true);
        }
        if ("delete".equals(规范) || "backspace".equals(规范) ||
                "67".equals(规范)) {
            结果.put("deleted", 已应用);
            结果.put("selection_used", 选中 >= 0);
        }
    }

    private static int 键码表(String 名称) {
        if ("volume_up".equals(名称)) return 24;
        if ("volume_down".equals(名称)) return 25;
        if ("power".equals(名称)) return 26;
        if ("menu".equals(名称)) return 82;
        if ("search".equals(名称)) return 84;
        if ("move_home".equals(名称)) return 122;
        if ("move_end".equals(名称)) return 123;
        if ("volume_mute".equals(名称)) return 164;
        return -1;
    }

    /* ---------------------------- 滑动 ---------------------------- */

    private static void 滑动(UiAutomation 自动化, JSONObject 请求,
                          JSONObject 结果) throws Exception {
        Rect 屏幕 = 屏幕矩形();
        int 时长 = Math.max(50, Math.min(5000,
                请求.optInt("duration_ms", 300)));
        int 停留 = Math.max(0, Math.min(5000,
                请求.optInt("hold_ms", 0)));
        List<int[]> 点 = new ArrayList<int[]>();
        JSONArray 数组 = 请求.optJSONArray("points");
        if (数组 != null) {
            for (int 索引 = 0; 索引 < 数组.length(); 索引++) {
                JSONArray 坐标 = 数组.optJSONArray(索引);
                int x = -1;
                int y = -1;
                if (坐标 != null) {
                    x = 坐标.optInt(0, -1);
                    y = 坐标.optInt(1, -1);
                } else {
                    JSONObject 对象 = 数组.optJSONObject(索引);
                    if (对象 != null) {
                        x = 对象.optInt("x", -1);
                        y = 对象.optInt("y", -1);
                    }
                }
                if (x < 0 || y < 0) {
                    错误(结果, "invalid_args",
                            "points[" + 索引 + "] must be [x,y] or {x,y}");
                    return;
                }
                点.add(限制点(屏幕, x, y));
            }
        } else {
            int x1 = 请求.optInt("x1", -1);
            int y1 = 请求.optInt("y1", -1);
            int x2 = 请求.optInt("x2", -1);
            int y2 = 请求.optInt("y2", -1);
            if (x1 < 0 || y1 < 0 || x2 < 0 || y2 < 0) {
                错误(结果, "invalid_args", "swipe requires points or x1,y1,x2,y2");
                return;
            }
            点.add(限制点(屏幕, x1, y1));
            点.add(限制点(屏幕, x2, y2));
        }
        if (点.size() < 2 || 点.size() > 16) {
            错误(结果, "invalid_args", "swipe needs 2..16 points");
            return;
        }
        List<int[]> 有效 = new ArrayList<int[]>();
        for (int[] 当前 : 点) {
            int[] 上一个 = 有效.isEmpty() ? null : 有效.get(有效.size() - 1);
            if (上一个 != null && 上一个[0] == 当前[0] &&
                    上一个[1] == 当前[1]) {
                continue;
            }
            有效.add(当前);
        }
        if (有效.size() < 2) {
            if (停留 <= 0) {
                错误(结果, "invalid_args",
                        "swipe path has zero length");
                return;
            }
            int[] 末点 = 有效.get(0);
            if (!点按(自动化, 末点[0], 末点[1], 停留)) {
                错误(结果, "gesture_failed", "cannot inject hold gesture");
                return;
            }
            结果.put("action", "swipe");
            结果.put("method", "gesture");
            结果.put("segments", 0);
            结果.put("hold_ms", 停留);
            结果.put("total_ms", 停留);
            return;
        }
        if (!注入滑动(自动化, 有效, 时长, 停留)) {
            错误(结果, "gesture_failed", "cannot inject swipe gesture");
            return;
        }
        结果.put("action", "swipe");
        结果.put("method", "gesture");
        结果.put("segments", 有效.size() - 1);
        结果.put("duration_ms", 时长);
        结果.put("hold_ms", 停留);
        结果.put("total_ms", 时长 + 停留);
    }

    /* ---------------------------- 滚动 ---------------------------- */

    private static AccessibilityNodeInfo 找可滚动节点(
            AccessibilityNodeInfo 节点, Rect 屏幕, int 深度) {
        if (节点 == null || 深度 > 64) {
            return null;
        }
        Rect 边界 = new Rect();
        节点.getBoundsInScreen(边界);
        boolean 可见 = 边界.width() > 0 && 边界.height() > 0 &&
                节点.isVisibleToUser() && Rect.intersects(边界, 屏幕);
        AccessibilityNodeInfo 最佳 = 可见 && 节点.isScrollable()
                ? 节点 : null;
        int 最佳面积 = 最佳 != null ? 边界.width() * 边界.height() : 0;
        int 子节点 = 节点.getChildCount();
        for (int 索引 = 0; 索引 < 子节点; 索引++) {
            AccessibilityNodeInfo 候选 = 找可滚动节点(
                    节点.getChild(索引), 屏幕, 深度 + 1);
            if (候选 == null) {
                continue;
            }
            Rect 候选边界 = new Rect();
            候选.getBoundsInScreen(候选边界);
            int 面积 = 候选边界.width() * 候选边界.height();
            if (面积 > 最佳面积) {
                最佳 = 候选;
                最佳面积 = 面积;
            }
        }
        return 最佳;
    }

    private static void 滚动(UiAutomation 自动化, JSONObject 请求,
                          JSONObject 结果) throws Exception {
        String 方向 = 请求.optString("direction", "up");
        String 包名 = 请求.optString("package", "");
        int 比例 = Math.max(10, Math.min(90, 请求.optInt("percent", 45)));
        int 时长 = Math.max(50, Math.min(2000,
                请求.optInt("duration_ms", 300)));
        int 等待 = Math.max(0, Math.min(5000,
                请求.optInt("wait_ms", 300)));
        boolean 垂直 = "up".equals(方向) || "down".equals(方向);
        if (!垂直 && !"left".equals(方向) && !"right".equals(方向)) {
            错误(结果, "invalid_args",
                    "direction must be up, down, left, or right");
            return;
        }
        List<窗口> 全部窗口 = 窗口列表(自动化);
        Rect 屏幕 = 屏幕矩形();
        List<窗口> 选中 = new ArrayList<窗口>();
        for (窗口 项 : 全部窗口) {
            if (包名.isEmpty() || 包名.equals(项.包名)) {
                选中.add(项);
            }
        }
        if (!包名.isEmpty() && 选中.isEmpty()) {
            错误(结果, "no_window",
                    "no window for package '" + 包名 + "'; available: " +
                            可见包名(全部窗口));
            return;
        }
        窗口 目标窗口 = null;
        for (窗口 项 : 选中) {
            if (项.聚焦) {
                目标窗口 = 项;
                break;
            }
        }
        if (目标窗口 == null && !选中.isEmpty()) {
            目标窗口 = 选中.get(0);
        }
        if (目标窗口 == null) {
            错误(结果, "no_window", "no scrollable window");
            return;
        }
        AccessibilityNodeInfo 可滚动 = 找可滚动节点(
                目标窗口.根, 屏幕, 0);
        int 动作 = "up".equals(方向) || "left".equals(方向)
                ? AccessibilityNodeInfo.ACTION_SCROLL_FORWARD
                : AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD;
        boolean 成功 = false;
        Rect 区域 = new Rect(目标窗口.边界);
        if (可滚动 != null) {
            Rect 边界 = new Rect();
            可滚动.getBoundsInScreen(边界);
            if (边界.width() > 0 && 边界.height() > 0) {
                区域.set(边界);
            }
            try {
                成功 = 可滚动.performAction(动作);
            } catch (Throwable 异常) {
                成功 = false;
            }
        }
        if (成功) {
            if (等待 > 0) {
                Thread.sleep(等待);
            }
            结果.put("action", "scroll");
            结果.put("method", "action");
            结果.put("direction", 方向);
            结果.put("scrollable", true);
            结果.put("percent", 比例);
            结果.put("bounds", 边界文本(区域));
            结果.put("package", 目标窗口.包名);
            return;
        }
        /* 语义滚动失败时退回短手势；起止点避开窗口边缘，减少列表顶部
         * 的下拉刷新和系统手势误触。 */
        if (!区域.intersect(屏幕) || 区域.width() <= 0 ||
                区域.height() <= 0) {
            区域.set(屏幕);
        }
        int 宽 = 区域.width();
        int 高 = 区域.height();
        int x1, y1, x2, y2;
        if (垂直) {
            x1 = x2 = 区域.left + 宽 / 2;
            int 位移 = 高 * 比例 / 100;
            if ("up".equals(方向)) {
                y1 = 区域.top + 高 * 70 / 100;
                y2 = y1 - 位移;
            } else {
                y1 = 区域.top + 高 * 30 / 100;
                y2 = y1 + 位移;
            }
            int 安全 = Math.max(1, 高 * 10 / 100);
            y2 = Math.max(区域.top + 安全,
                    Math.min(区域.bottom - 安全, y2));
        } else {
            y1 = y2 = 区域.top + 高 / 2;
            int 位移 = 宽 * 比例 / 100;
            if ("left".equals(方向)) {
                x1 = 区域.left + 宽 * 70 / 100;
                x2 = x1 - 位移;
            } else {
                x1 = 区域.left + 宽 * 30 / 100;
                x2 = x1 + 位移;
            }
            int 安全 = Math.max(1, 宽 * 10 / 100);
            x2 = Math.max(区域.left + 安全,
                    Math.min(区域.right - 安全, x2));
        }
        List<int[]> 点 = new ArrayList<int[]>();
        点.add(限制点(屏幕, x1, y1));
        点.add(限制点(屏幕, x2, y2));
        if (!注入滑动(自动化, 点, 时长, 0)) {
            错误(结果, "gesture_failed", "cannot inject scroll gesture");
            return;
        }
        if (等待 > 0) {
            Thread.sleep(等待);
        }
        结果.put("action", "scroll");
        结果.put("method", "gesture");
        结果.put("direction", 方向);
        结果.put("scrollable", false);
        结果.put("percent", 比例);
        结果.put("x1", 点.get(0)[0]);
        结果.put("y1", 点.get(0)[1]);
        结果.put("x2", 点.get(1)[0]);
        结果.put("y2", 点.get(1)[1]);
        结果.put("bounds", 边界文本(区域));
        结果.put("package", 目标窗口.包名);
        if ("down".equals(方向)) {
            结果.put("pull_to_refresh_risk", true);
        }
    }

    /* ---------------------------- 坐标点击 ---------------------------- */

    private static void 点击坐标(UiAutomation 自动化, JSONObject 请求,
                              JSONObject 结果, boolean 长按)
            throws Exception {
        int x = 请求.optInt("x", -1);
        int y = 请求.optInt("y", -1);
        int 等待 = Math.max(0, Math.min(5000, 请求.optInt("wait_ms", 0)));
        if (x < 0 || y < 0) {
            错误(结果, "invalid_args", "tap requires x and y");
            return;
        }
        Rect 屏幕 = 屏幕矩形();
        if (!屏幕.contains(x, y)) {
            错误(结果, "out_of_bounds", "coordinate is outside the screen");
            return;
        }
        long 时长 = 长按
                ? Math.max(300, Math.min(10000,
                        请求.optInt("duration_ms", 800)))
                : 60;
        if (!点按(自动化, x, y, 时长)) {
            错误(结果, "gesture_failed", "cannot inject gesture");
            return;
        }
        if (等待 > 0) {
            Thread.sleep(等待);
        }
        结果.put("action", 长按 ? "long_press" : "tap");
        结果.put("x", x);
        结果.put("y", y);
        if (长按) {
            结果.put("duration_ms", 时长);
        }
    }
}
