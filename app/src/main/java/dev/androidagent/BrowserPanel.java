package dev.androidagent;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Message;
import android.os.SystemClock;
import android.text.InputType;
import android.util.Base64;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.KeyCharacterMap;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.webkit.JsPromptResult;
import android.webkit.JsResult;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.concurrent.CountDownLatch;

/**
 * 聊天页面里的悬浮浏览器面板。一个面板内有多个标签页，每个标签页一个
 * 系统 WebView；关闭面板只是收起，标签和页面状态保留，再打开时继续。
 *
 * URL 栏可编辑；target=_blank / window.open 会创建新标签。点击、键盘、
 * 鼠标和输入都走 WebView 的原生输入管线，不是 JS 合成事件。
 */
public final class BrowserPanel extends FrameLayout {
    private final Activity 宿主;
    private final ArrayList<标签页> 标签列表 = new ArrayList<>();
    private int 当前标签 = -1;
    private EditText 地址;
    private ProgressBar 进度条;
    private FrameLayout 网页容器;
    private LinearLayout 标签条;
    private boolean 已销毁;

    public BrowserPanel(Activity 宿主) {
        super(宿主);
        this.宿主 = 宿主;
        GradientDrawable 背景 = new GradientDrawable();
        背景.setColor(Color.rgb(24, 24, 27));
        背景.setCornerRadius(dp(14));
        setBackground(背景);
        setClipToOutline(true);
        setElevation(dp(10));
        setClickable(true);
        创建界面();
        新建标签("about:blank");
    }

    private void 创建界面() {
        LinearLayout 列 = new LinearLayout(宿主);
        列.setOrientation(LinearLayout.VERTICAL);

        LinearLayout 工具栏 = new LinearLayout(宿主);
        工具栏.setOrientation(LinearLayout.HORIZONTAL);
        工具栏.setGravity(Gravity.CENTER_VERTICAL);
        工具栏.setPadding(dp(3), dp(3), dp(3), dp(3));

        Button 后退 = 小按钮("‹", 20);
        后退.setOnClickListener(v -> {
            WebView 网页 = 网页();
            if (网页 != null && 网页.canGoBack()) {
                网页.goBack();
            }
        });
        工具栏.addView(后退, new LinearLayout.LayoutParams(dp(36), dp(40)));

        Button 前进 = 小按钮("›", 20);
        前进.setOnClickListener(v -> {
            WebView 网页 = 网页();
            if (网页 != null && 网页.canGoForward()) {
                网页.goForward();
            }
        });
        工具栏.addView(前进, new LinearLayout.LayoutParams(dp(36), dp(40)));

        Button 刷新 = 小按钮("⟳", 19);
        刷新.setOnClickListener(v -> {
            WebView 网页 = 网页();
            if (网页 != null) {
                网页.reload();
            }
        });
        工具栏.addView(刷新, new LinearLayout.LayoutParams(dp(36), dp(40)));

        地址 = new EditText(宿主);
        地址.setSingleLine(true);
        地址.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        地址.setInputType(InputType.TYPE_CLASS_TEXT |
                InputType.TYPE_TEXT_VARIATION_URI |
                InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        地址.setImeOptions(EditorInfo.IME_ACTION_GO);
        地址.setTextColor(Color.rgb(228, 228, 231));
        地址.setHintTextColor(Color.rgb(113, 113, 122));
        地址.setHint("输入网址");
        地址.setBackgroundColor(Color.TRANSPARENT);
        地址.setPadding(dp(6), 0, dp(6), 0);
        地址.setSelectAllOnFocus(true);
        地址.setOnEditorActionListener((v, 动作, 事件) -> {
            if (动作 == EditorInfo.IME_ACTION_GO ||
                    动作 == EditorInfo.IME_ACTION_DONE) {
                加载地址栏();
                return true;
            }
            return false;
        });
        工具栏.addView(地址, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));

        Button 新标签按钮 = 小按钮("+", 18);
        新标签按钮.setOnClickListener(v -> {
            新建标签("about:blank");
            地址.requestFocus();
            地址.selectAll();
        });
        工具栏.addView(新标签按钮, new LinearLayout.LayoutParams(dp(36), dp(40)));

        Button 收起 = 小按钮("收起", 11);
        收起.setOnClickListener(v -> BrowserControl.收起面板(this));
        工具栏.addView(收起, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(40)));
        列.addView(工具栏, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        HorizontalScrollView 标签滚动 = new HorizontalScrollView(宿主);
        标签滚动.setHorizontalScrollBarEnabled(false);
        标签滚动.setFillViewport(false);
        标签条 = new LinearLayout(宿主);
        标签条.setOrientation(LinearLayout.HORIZONTAL);
        标签条.setPadding(dp(2), 0, dp(2), dp(2));
        标签滚动.addView(标签条, new HorizontalScrollView.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        列.addView(标签滚动, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(30)));

        进度条 = new ProgressBar(宿主, null,
                android.R.attr.progressBarStyleHorizontal);
        进度条.setMax(100);
        进度条.setProgress(0);
        列.addView(进度条, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(2)));

        网页容器 = new FrameLayout(宿主);
        列.addView(网页容器, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        addView(列, new LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
    }

    private void 加载地址栏() {
        String 文本 = 地址.getText().toString().trim();
        if (文本.isEmpty()) {
            return;
        }
        if (!文本.startsWith("http://") && !文本.startsWith("https://") &&
                !"about:blank".equals(文本)) {
            文本 = "https://" + 文本;
        }
        if (文本.startsWith("http://") || 文本.startsWith("https://") ||
                "about:blank".equals(文本)) {
            地址.clearFocus();
            开始加载(文本, new CountDownLatch(1));
        }
    }

    void 销毁() {
        if (已销毁) {
            return;
        }
        已销毁 = true;
        for (标签页 标签 : 标签列表) {
            标签.销毁();
        }
        标签列表.clear();
        网页容器.removeAllViews();
        当前标签 = -1;
    }

    WebView 网页() {
        标签页 标签 = 当前();
        return 标签 == null ? null : 标签.网页;
    }

    boolean 网页可后退() {
        WebView 网页 = 网页();
        return 网页 != null && 网页.canGoBack();
    }

    boolean 网页可前进() {
        WebView 网页 = 网页();
        return 网页 != null && 网页.canGoForward();
    }

    String 加载错误() {
        标签页 标签 = 当前();
        return 标签 == null ? "" : 标签.错误;
    }

    private 标签页 当前() {
        return 当前标签 >= 0 && 当前标签 < 标签列表.size()
                ? 标签列表.get(当前标签) : null;
    }

    标签页 新建标签(String URL) {
        标签页 标签 = new 标签页();
        标签列表.add(标签);
        选择标签(标签列表.size() - 1);
        if (URL != null && !URL.isEmpty() && !"about:blank".equals(URL)) {
            开始加载(URL, new CountDownLatch(1));
        }
        return 标签;
    }

    void 新建标签并加载(String URL, CountDownLatch 闩锁) {
        新建标签("about:blank");
        开始加载(URL, 闩锁);
    }

    /** 输入法弹出时根布局变矮；面板必须跟着缩，否则地址栏会被顶出屏幕。 */
    void 适配高度(int 可用高度) {
        if (可用高度 <= 0) {
            return;
        }
        int 目标 = (int)(可用高度 * 0.62f);
        int 上限 = Math.max(dp(220), 可用高度 - dp(12));
        目标 = Math.max(dp(220), Math.min(目标, 上限));
        ViewGroup.LayoutParams 参数 = getLayoutParams();
        if (参数 != null && 参数.height != 目标) {
            参数.height = 目标;
            setLayoutParams(参数);
        }
    }

    boolean 选择标签(int 索引) {
        if (索引 < 0 || 索引 >= 标签列表.size()) {
            return false;
        }
        标签页 标签 = 标签列表.get(索引);
        网页容器.removeAllViews();
        当前标签 = 索引;
        网页容器.addView(标签.网页, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        更新当前标签界面();
        刷新标签条();
        return true;
    }

    boolean 关闭标签(int 索引) {
        if (索引 < 0 || 索引 >= 标签列表.size()) {
            return false;
        }
        if (标签列表.size() <= 1) {
            BrowserControl.收起面板(this);
            return true;
        }
        boolean 是当前 = 索引 == 当前标签;
        标签页 标签 = 标签列表.remove(索引);
        if (是当前) {
            网页容器.removeAllViews();
        }
        标签.销毁();
        if (索引 <= 当前标签) {
            当前标签--;
        }
        if (当前标签 < 0) {
            当前标签 = 0;
        }
        if (当前标签 >= 标签列表.size()) {
            当前标签 = 标签列表.size() - 1;
        }
        标签页 新当前 = 标签列表.get(当前标签);
        网页容器.removeAllViews();
        网页容器.addView(新当前.网页, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        更新当前标签界面();
        刷新标签条();
        return true;
    }

    JSONArray 标签JSON() {
        JSONArray 数组 = new JSONArray();
        for (int 索引 = 0; 索引 < 标签列表.size(); 索引++) {
            标签页 标签 = 标签列表.get(索引);
            JSONObject 项 = new JSONObject();
            try {
                项.put("index", 索引);
                项.put("title", 标签.标题);
                项.put("url", 标签.URL);
                项.put("active", 索引 == 当前标签);
            } catch (JSONException ignored) {
            }
            数组.put(项);
        }
        return 数组;
    }

    void 开始加载(String URL, CountDownLatch 闩锁) {
        标签页 标签 = 当前();
        if (标签 == null || 已销毁) {
            闩锁.countDown();
            return;
        }
        标签.闩锁 = 闩锁;
        标签.错误 = "";
        标签.装载中 = true;
        标签.进度 = 0;
        标签.URL = URL;
        更新当前标签界面();
        标签.网页.loadUrl(URL);
    }

    private void 更新当前标签界面() {
        标签页 标签 = 当前();
        if (标签 == null) {
            return;
        }
        if (地址 != null && !地址.hasFocus()) {
            地址.setText(标签.URL == null ? "" : 标签.URL);
        }
        if (进度条 != null) {
            int 进度 = 标签.装载中 ? 标签.进度 : 100;
            进度条.setProgress(进度);
        }
    }

    private void 刷新标签条() {
        if (标签条 == null) {
            return;
        }
        标签条.removeAllViews();
        for (int 索引 = 0; 索引 < 标签列表.size(); 索引++) {
            标签页 标签 = 标签列表.get(索引);
            LinearLayout 片 = new LinearLayout(宿主);
            片.setOrientation(LinearLayout.HORIZONTAL);
            片.setGravity(Gravity.CENTER_VERTICAL);
            GradientDrawable 背景 = new GradientDrawable();
            背景.setColor(索引 == 当前标签
                    ? Color.rgb(45, 45, 50) : Color.rgb(31, 31, 35));
            背景.setCornerRadius(dp(7));
            片.setBackground(背景);
            片.setPadding(dp(7), 0, dp(2), 0);

            TextView 标题 = new TextView(宿主);
            String 文本 = 标签.标题;
            if (文本 == null || 文本.isEmpty()) {
                文本 = 标签.URL == null || 标签.URL.isEmpty()
                        || "about:blank".equals(标签.URL)
                        ? "新标签" : 标签.URL;
            }
            if (文本.length() > 14) {
                文本 = 文本.substring(0, 14) + "…";
            }
            标题.setText(文本);
            标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
            标题.setTextColor(索引 == 当前标签
                    ? Color.rgb(244, 244, 245) : Color.rgb(161, 161, 170));
            标题.setSingleLine(true);
            final int 目标 = 索引;
            标题.setOnClickListener(v -> 选择标签(目标));
            片.addView(标题, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.MATCH_PARENT));

            Button 关 = 小按钮("×", 13);
            关.setOnClickListener(v -> 关闭标签(目标));
            片.addView(关, new LinearLayout.LayoutParams(dp(26), dp(28)));
            LinearLayout.LayoutParams 片参数 = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, dp(28));
            片参数.setMargins(0, 0, dp(4), 0);
            标签条.addView(片, 片参数);
        }
    }

    /**
     * 把页面 CSS 坐标映射成 WebView 视图坐标，并注入原生触摸事件。
     * WebView.dispatchTouchEvent 走 Chromium 输入管线，页面看到的是
     * isTrusted=true 的触摸，不是 JS 合成的 click/dispatchEvent。
     */
    boolean 注入触摸(float 页面X, float 页面Y, float 视口宽, float 视口高) {
        WebView 视图 = 网页();
        if (视图 == null || 视口宽 <= 0 || 视口高 <= 0 ||
                视图.getWidth() <= 0 || 视图.getHeight() <= 0) {
            return false;
        }
        float 缩放X = 视图.getWidth() / 视口宽;
        float 缩放Y = 视图.getHeight() / 视口高;
        float x = 页面X * 缩放X;
        float y = 页面Y * 缩放Y;
        long 按下时间 = SystemClock.uptimeMillis();
        MotionEvent 按下 = MotionEvent.obtain(
                按下时间, 按下时间, MotionEvent.ACTION_DOWN, x, y, 0);
        MotionEvent 抬起 = MotionEvent.obtain(
                按下时间, 按下时间 + 50, MotionEvent.ACTION_UP, x, y, 0);
        按下.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        抬起.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        boolean 成功 = 视图.dispatchTouchEvent(按下);
        SystemClock.sleep(50);
        成功 = 视图.dispatchTouchEvent(抬起) && 成功;
        按下.recycle();
        抬起.recycle();
        return 成功;
    }

    boolean 原生输入(float 页面X, float 页面Y, float 视口宽, float 视口高,
                     String 文本, boolean 提交) {
        if (已销毁 || !注入触摸(页面X, 页面Y, 视口宽, 视口高)) {
            return false;
        }
        if (可键盘输入(文本) && 原生键盘文本(文本)) {
            if (提交) {
                注入按键(KeyEvent.KEYCODE_ENTER);
            }
            return true;
        }
        WebView 视图 = 网页();
        if (视图 == null) {
            return false;
        }
        InputConnection 连接 = 视图.onCreateInputConnection(new EditorInfo());
        if (连接 == null) {
            return false;
        }
        连接.beginBatchEdit();
        连接.deleteSurroundingText(100000, 100000);
        连接.commitText(文本, 1);
        连接.endBatchEdit();
        if (提交) {
            连接.sendKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN,
                    KeyEvent.KEYCODE_ENTER));
            连接.sendKeyEvent(new KeyEvent(KeyEvent.ACTION_UP,
                    KeyEvent.KEYCODE_ENTER));
        }
        return true;
    }

    private boolean 可键盘输入(String 文本) {
        if (文本 == null || 文本.isEmpty()) {
            return false;
        }
        for (int 索引 = 0; 索引 < 文本.length(); 索引++) {
            char 字符 = 文本.charAt(索引);
            if (字符 < 0x20 || 字符 > 0x7e) {
                return false;
            }
        }
        return true;
    }

    private boolean 原生键盘文本(String 文本) {
        WebView 视图 = 网页();
        if (视图 == null) {
            return false;
        }
        KeyCharacterMap 映射 = KeyCharacterMap.load(
                KeyCharacterMap.VIRTUAL_KEYBOARD);
        KeyEvent[] 事件 = 映射 == null ? null
                : 映射.getEvents(文本.toCharArray());
        if (事件 == null || 事件.length == 0) {
            return false;
        }
        boolean 成功 = true;
        for (KeyEvent 按键 : 事件) {
            按键.setSource(InputDevice.SOURCE_KEYBOARD);
            成功 = 视图.dispatchKeyEvent(按键) && 成功;
        }
        return 成功;
    }

    boolean 注入按键(int 键码) {
        WebView 视图 = 网页();
        if (视图 == null || 键码 <= 0) {
            return false;
        }
        long 现在 = SystemClock.uptimeMillis();
        KeyEvent 按下 = new KeyEvent(现在, 现在, KeyEvent.ACTION_DOWN,
                键码, 0);
        KeyEvent 抬起 = new KeyEvent(现在, 现在 + 30, KeyEvent.ACTION_UP,
                键码, 0);
        按下.setSource(InputDevice.SOURCE_KEYBOARD);
        抬起.setSource(InputDevice.SOURCE_KEYBOARD);
        boolean 成功 = 视图.dispatchKeyEvent(按下);
        成功 = 视图.dispatchKeyEvent(抬起) && 成功;
        return 成功;
    }

    boolean 注入鼠标(String 动作, float 页面X, float 页面Y,
                     float 视口宽, float 视口高, int 按钮, float 滚动量) {
        WebView 视图 = 网页();
        if (视图 == null || 视口宽 <= 0 || 视口高 <= 0 ||
                视图.getWidth() <= 0 || 视图.getHeight() <= 0) {
            return false;
        }
        if ("click".equals(动作)) {
            return 注入触摸(页面X, 页面Y, 视口宽, 视口高);
        }
        float x = 页面X * (视图.getWidth() / 视口宽);
        float y = 页面Y * (视图.getHeight() / 视口高);
        long 现在 = SystemClock.uptimeMillis();
        if ("wheel".equals(动作)) {
            MotionEvent 滚动 = MotionEvent.obtain(
                    现在, 现在, MotionEvent.ACTION_SCROLL, x, y, 0);
            滚动.setSource(InputDevice.SOURCE_MOUSE);
            隐藏方法(滚动, "setAxisValue", new Class[]{int.class, float.class},
                    new Object[]{MotionEvent.AXIS_VSCROLL, 滚动量});
            boolean 成功 = 视图.dispatchGenericMotionEvent(滚动);
            滚动.recycle();
            return 成功;
        }
        MotionEvent 悬停 = MotionEvent.obtain(
                现在, 现在, MotionEvent.ACTION_HOVER_MOVE, x, y, 0);
        悬停.setSource(InputDevice.SOURCE_MOUSE);
        视图.dispatchGenericMotionEvent(悬停);
        悬停.recycle();
        return true;
    }

    JSONObject 状态JSON() {
        JSONObject 结果 = new JSONObject();
        标签页 标签 = 当前();
        try {
            WebView 网页 = 标签 == null ? null : 标签.网页;
            结果.put("url", 标签 == null ? "" : 标签.URL);
            结果.put("title", 标签 == null ? "" : 标签.标题);
            结果.put("loading", 标签 != null && 标签.装载中);
            结果.put("progress", 标签 == null ? 0 : 标签.进度);
            结果.put("can_go_back", 网页 != null && 网页.canGoBack());
            结果.put("can_go_forward", 网页 != null && 网页.canGoForward());
            结果.put("tab_index", 当前标签);
            结果.put("tab_count", 标签列表.size());
            结果.put("tabs", 标签JSON());
            if (网页 != null) {
                结果.put("view_width", 网页.getWidth());
                结果.put("view_height", 网页.getHeight());
                结果.put("scale", 网页.getScale());
                结果.put("content_height", 网页.getContentHeight());
            }
        } catch (JSONException ignored) {
        }
        return 结果;
    }

    JSONObject 截图JSON() {
        JSONObject 结果 = new JSONObject();
        WebView 视图 = 网页();
        if (视图 == null || 视图.getWidth() <= 0 || 视图.getHeight() <= 0) {
            try {
                结果.put("ok", false);
                结果.put("error", "browser view is not visible");
            } catch (JSONException ignored) {
            }
            return 结果;
        }
        Bitmap 位图 = null;
        try {
            位图 = Bitmap.createBitmap(视图.getWidth(), 视图.getHeight(),
                    Bitmap.Config.ARGB_8888);
            Canvas 画布 = new Canvas(位图);
            视图.draw(画布);
            ByteArrayOutputStream 输出 = new ByteArrayOutputStream();
            位图.compress(Bitmap.CompressFormat.PNG, 100, 输出);
            byte[] 字节 = 输出.toByteArray();
            结果.put("ok", true);
            结果.put("width", 位图.getWidth());
            结果.put("height", 位图.getHeight());
            结果.put("bytes", 字节.length);
            结果.put("data", Base64.encodeToString(字节, Base64.NO_WRAP));
        } catch (Throwable 异常) {
            try {
                结果.put("ok", false);
                结果.put("error", 异常.getMessage() == null
                        ? "browser screenshot failed" : 异常.getMessage());
            } catch (JSONException ignored) {
            }
        } finally {
            if (位图 != null) {
                位图.recycle();
            }
        }
        return 结果;
    }

    private Button 小按钮(String 文本, int 字号) {
        Button 按钮 = new Button(宿主);
        按钮.setText(文本);
        按钮.setTextSize(TypedValue.COMPLEX_UNIT_SP, 字号);
        按钮.setAllCaps(false);
        按钮.setBackgroundColor(Color.TRANSPARENT);
        按钮.setTextColor(Color.rgb(228, 228, 231));
        按钮.setPadding(dp(4), 0, dp(4), 0);
        按钮.setMinWidth(0);
        按钮.setMinimumWidth(0);
        return 按钮;
    }

    private int dp(int 值) {
        return UiStyle.dp(getContext(), 值);
    }

    /** MotionEvent 的 setAxisValue 是隐藏 API，用反射补齐。 */
    private void 隐藏方法(MotionEvent 事件, String 名称, Class<?>[] 类型,
                          Object[] 参数) {
        try {
            Method 方法 = MotionEvent.class.getMethod(名称, 类型);
            方法.invoke(事件, 参数);
        } catch (Throwable ignored) {
        }
    }

    private final class 标签页 {
        final WebView 网页;
        String 标题 = "";
        String URL = "";
        boolean 装载中;
        int 进度;
        CountDownLatch 闩锁;
        String 错误 = "";
        boolean 已销毁;

        public 标签页() {
            网页 = new WebView(宿主);
            网页.setBackgroundColor(Color.WHITE);
            WebSettings 设置 = 网页.getSettings();
            设置.setJavaScriptEnabled(true);
            设置.setDomStorageEnabled(true);
            设置.setDatabaseEnabled(true);
            设置.setLoadsImagesAutomatically(true);
            设置.setSupportMultipleWindows(true);
            设置.setJavaScriptCanOpenWindowsAutomatically(true);
            设置.setLoadWithOverviewMode(true);
            设置.setUseWideViewPort(true);
            设置.setSupportZoom(true);
            设置.setBuiltInZoomControls(true);
            设置.setDisplayZoomControls(false);
            设置.setMediaPlaybackRequiresUserGesture(false);
            设置.setMixedContentMode(
                    WebSettings.MIXED_CONTENT_COMPATIBILITY_MODE);
            网页.setWebViewClient(new 页面客户端(this));
            网页.setWebChromeClient(new 页面Chrome客户端(this));
        }

        void 销毁() {
            if (已销毁) {
                return;
            }
            已销毁 = true;
            网页.stopLoading();
            网页.loadUrl("about:blank");
            网页.setWebChromeClient(null);
            网页.setWebViewClient(null);
            ViewGroup 父 = (ViewGroup)网页.getParent();
            if (父 != null) {
                父.removeView(网页);
            }
            网页.destroy();
        }
    }

    private final class 页面客户端 extends WebViewClient {
        private final 标签页 标签;

        页面客户端(标签页 标签) {
            this.标签 = 标签;
        }

        @Override
        public boolean shouldOverrideUrlLoading(WebView 视图,
                                                WebResourceRequest 请求) {
            if (请求 == null || 请求.getUrl() == null) {
                return true;
            }
            String 协议 = 请求.getUrl().getScheme();
            return !("http".equals(协议) || "https".equals(协议) ||
                    "about".equals(协议));
        }

        @Override
        public void onPageStarted(WebView 视图, String URL,
                                  android.graphics.Bitmap 图标) {
            标签.装载中 = true;
            标签.URL = URL == null ? "" : URL;
            if (标签 == 当前()) {
                更新当前标签界面();
            }
        }

        @Override
        public void onPageFinished(WebView 视图, String URL) {
            标签.装载中 = false;
            标签.进度 = 100;
            标签.URL = URL == null ? "" : URL;
            if (标签 == 当前()) {
                更新当前标签界面();
            }
            刷新标签条();
            CountDownLatch 闩锁 = 标签.闩锁;
            if (闩锁 != null) {
                闩锁.countDown();
            }
        }

        @Override
        public void onReceivedError(WebView 视图, WebResourceRequest 请求,
                                    WebResourceError 错误) {
            if (请求 != null && !请求.isForMainFrame()) {
                return;
            }
            标签.错误 = 错误 == null ? "page load failed"
                    : (错误.getDescription() == null
                       ? "page load failed" : 错误.getDescription().toString());
            标签.装载中 = false;
            标签.进度 = 100;
            if (标签 == 当前()) {
                更新当前标签界面();
            }
            CountDownLatch 闩锁 = 标签.闩锁;
            if (闩锁 != null) {
                闩锁.countDown();
            }
        }
    }

    private final class 页面Chrome客户端 extends WebChromeClient {
        private final 标签页 标签;

        页面Chrome客户端(标签页 标签) {
            this.标签 = 标签;
        }

        @Override
        public void onProgressChanged(WebView 视图, int 进度) {
            标签.进度 = 进度;
            if (标签 == 当前() && 进度条 != null) {
                进度条.setProgress(进度);
            }
        }

        @Override
        public void onReceivedTitle(WebView 视图, String 标题) {
            标签.标题 = 标题 == null ? "" : 标题;
            刷新标签条();
        }

        @Override
        public boolean onCreateWindow(WebView 视图, boolean 是对话框,
                                      boolean 是用户手势, Message 结果消息) {
            标签页 新标签 = 新建标签("about:blank");
            if (结果消息 != null && 结果消息.obj instanceof
                    WebView.WebViewTransport) {
                WebView.WebViewTransport 传输 =
                        (WebView.WebViewTransport) 结果消息.obj;
                传输.setWebView(新标签.网页);
                结果消息.sendToTarget();
                return true;
            }
            return false;
        }

        @Override
        public void onCloseWindow(WebView 视图) {
            for (int 索引 = 0; 索引 < 标签列表.size(); 索引++) {
                if (标签列表.get(索引).网页 == 视图) {
                    关闭标签(索引);
                    return;
                }
            }
        }

        @Override
        public boolean onJsAlert(WebView 视图, String URL, String 消息,
                                 JsResult 结果) {
            结果.confirm();
            return true;
        }

        @Override
        public boolean onJsConfirm(WebView 视图, String URL, String 消息,
                                   JsResult 结果) {
            结果.cancel();
            return true;
        }

        @Override
        public boolean onJsPrompt(WebView 视图, String URL, String 消息,
                                  String 默认值, JsPromptResult 结果) {
            结果.cancel();
            return true;
        }
    }
}
