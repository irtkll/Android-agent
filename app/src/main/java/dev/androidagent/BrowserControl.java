package dev.androidagent;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.ViewGroup;

import org.json.JSONException;
import org.json.JSONObject;
import org.json.JSONTokener;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * App 进程里的 WebView 控制入口。宿主插件 tools.browser 通过 JNI
 * browser 事件调用这里，所有 WebView 操作都切到主线程执行。
 *
 * 控制器不缓存 URL/页面状态；页面只在 BrowserPanel 存活时存在。这样
 * 模型看到的状态和用户屏幕上的页面始终是同一个对象。
 */
public final class BrowserControl {
    private static final String TAG = "AndroidAgentBrowser";
    private static final Handler 主线程 = new Handler(Looper.getMainLooper());
    private static final Object 附加锁 = new Object();
    private static volatile BrowserPanel 当前页面;
    private static volatile BrowserPanel 隐藏面板;
    private static volatile CountDownLatch 等待附加;
    private static String 快照脚本;

    private BrowserControl() {
    }

    static void 附加(BrowserPanel 页面) {
        synchronized (附加锁) {
            当前页面 = 页面;
            if (等待附加 != null) {
                等待附加.countDown();
            }
            附加锁.notifyAll();
        }
    }

    static void 解除(BrowserPanel 页面) {
        synchronized (附加锁) {
            if (当前页面 == 页面) {
                当前页面 = null;
            }
        }
    }

    /** JNI 回调线程调用；返回 JSON 文本，绝不让异常穿过 JNI。 */
    public static String handle(String 请求文本) {
        try {
            JSONObject 请求 = new JSONObject(
                    请求文本 == null || 请求文本.isEmpty() ? "{}" : 请求文本);
            String 操作 = 请求.optString("op", "");
            BrowserPanel 页面 = 当前页面;
            if (页面 == null) {
                if (!"open".equals(操作)) {
                    return 错误("browser is not open; call browser_open first");
                }
                页面 = 启动并等待();
                if (页面 == null) {
                    return 错误("cannot open the browser window; bring "
                            + "AndroidAgent to the foreground and retry");
                }
            }
            switch (操作) {
                case "open":
                    return 打开(页面, 请求);
                case "state":
                    return 状态(页面);
                case "snapshot":
                    return 快照(页面, 请求);
                case "click":
                    return 点击(页面, 请求);
                case "type":
                    return 输入(页面, 请求);
                case "key":
                    return 按键(页面, 请求);
                case "mouse":
                    return 鼠标(页面, 请求);
                case "eval":
                    return 求值(页面, 请求);
                case "navigate":
                    return 导航(页面, 请求);
                case "tabs":
                    return 标签操作(页面, 请求);
                case "screenshot":
                    return 截图(页面);
                default:
                    return 错误("unknown browser op: " + 操作);
            }
        } catch (Throwable 异常) {
            Log.w(TAG, "browser request failed", 异常);
            return 错误(异常.getMessage() == null
                    ? 异常.getClass().getSimpleName() : 异常.getMessage());
        }
    }

    private static BrowserPanel 启动并等待() {
        NativeAgentActivity 宿主 = AgentRuntimeHost.get().activity();
        if (宿主 == null || 宿主.isFinishing() || 宿主.isDestroyed()) {
            return null;
        }
        CountDownLatch 闩锁 = new CountDownLatch(1);
        synchronized (附加锁) {
            等待附加 = 闩锁;
        }
        final BrowserPanel 已有 = 隐藏面板;
        try {
            主线程.post(() -> {
                try {
                    BrowserPanel 面板 = 已有;
                    if (面板 == null) {
                        面板 = new BrowserPanel(宿主);
                    } else {
                        隐藏面板 = null;
                    }
                    宿主.显示浏览器面板(面板);
                    附加(面板);
                    宿主.隐藏浏览器恢复入口();
                } catch (Throwable 异常) {
                    Log.w(TAG, "cannot create browser panel", 异常);
                } finally {
                    闩锁.countDown();
                }
            });
            if (!闩锁.await(8, TimeUnit.SECONDS)) {
                return null;
            }
        } catch (InterruptedException 异常) {
            Thread.currentThread().interrupt();
            return null;
        } finally {
            synchronized (附加锁) {
                等待附加 = null;
            }
        }
        return 当前页面;
    }

    /** 由 NativeAgentActivity 的返回键调用；返回 true 表示已消费。 */
    public static boolean 处理返回键() {
        final BrowserPanel 面板 = 当前页面;
        if (面板 == null) {
            return false;
        }
        Runnable 动作 = () -> {
            if (面板.网页可后退()) {
                面板.网页().goBack();
            } else {
                收起面板(面板);
            }
        };
        if (Looper.myLooper() == Looper.getMainLooper()) {
            动作.run();
        } else {
            主线程.post(动作);
        }
        return true;
    }

    /** 收起面板但保留标签页和 WebView，下一次 browser_open 继续。 */
    static void 收起面板(BrowserPanel 面板) {
        if (面板 == null) {
            return;
        }
        if (当前页面 == 面板) {
            当前页面 = null;
        }
        隐藏面板 = 面板;
        Runnable 动作 = () -> {
            ViewGroup 父 = (ViewGroup)面板.getParent();
            if (父 != null) {
                父.removeView(面板);
            }
            NativeAgentActivity 宿主 = AgentRuntimeHost.get().activity();
            if (宿主 != null && !宿主.isFinishing() && !宿主.isDestroyed()) {
                宿主.显示浏览器恢复入口(v -> 恢复面板());
            }
        };
        if (Looper.myLooper() == Looper.getMainLooper()) {
            动作.run();
        } else {
            主线程.post(动作);
        }
    }

    /** 用户点“继续浏览”时把收起的面板重新挂回聊天浮层。 */
    static void 恢复面板() {
        final BrowserPanel 面板 = 隐藏面板;
        NativeAgentActivity 宿主 = AgentRuntimeHost.get().activity();
        if (面板 == null || 宿主 == null) {
            return;
        }
        Runnable 动作 = () -> {
            隐藏面板 = null;
            宿主.显示浏览器面板(面板);
            宿主.隐藏浏览器恢复入口();
            附加(面板);
        };
        if (Looper.myLooper() == Looper.getMainLooper()) {
            动作.run();
        } else {
            主线程.post(动作);
        }
    }

    /** 状态栏/输入法 inset 变化后，按可用高度重算面板高度，保证地址栏可见。 */
    static void 适配面板(int 可用高度) {
        final BrowserPanel 面板 = 当前页面;
        if (面板 == null || 可用高度 <= 0) {
            return;
        }
        Runnable 动作 = () -> 面板.适配高度(可用高度);
        if (Looper.myLooper() == Looper.getMainLooper()) {
            动作.run();
        } else {
            主线程.post(动作);
        }
    }

    /** Activity 销毁时真正释放 WebView；收起的标签不能跨 Activity 存活。 */    static void 释放() {
        BrowserPanel 可见 = 当前页面;
        BrowserPanel 隐藏 = 隐藏面板;
        当前页面 = null;
        隐藏面板 = null;
        NativeAgentActivity 宿主 = AgentRuntimeHost.get().activity();
        if (宿主 != null) {
            宿主.隐藏浏览器恢复入口();
        }
        Runnable 动作 = () -> {
            for (BrowserPanel 面板 : new BrowserPanel[]{可见, 隐藏}) {
                if (面板 == null) {
                    continue;
                }
                ViewGroup 父 = (ViewGroup)面板.getParent();
                if (父 != null) {
                    父.removeView(面板);
                }
                面板.销毁();
            }
        };
        if (Looper.myLooper() == Looper.getMainLooper()) {
            动作.run();
        } else {
            主线程.post(动作);
        }
    }

    private static String 打开(BrowserPanel 页面, JSONObject 请求)
            throws JSONException {
        String URL = 请求.optString("url", "");
        if (URL.isEmpty()) {
            /* 不带 url 时只把收起的浏览器重新显示，保留当前标签和页面。 */
            JSONObject 结果 = 读取状态(页面);
            结果.put("ok", true);
            return 结果.toString();
        }
        if (!URL.startsWith("http://") && !URL.startsWith("https://") &&
                !"about:blank".equals(URL)) {
            return 错误("only http://, https:// and about:blank are allowed");
        }
        long 超时 = 请求.optLong("timeout_ms", 20000);
        if (超时 < 1000) 超时 = 1000;
        if (超时 > 120000) 超时 = 120000;
        CountDownLatch 闩锁 = new CountDownLatch(1);
        boolean 新标签 = 请求.optBoolean("new_tab", false);
        if (新标签) {
            主线程.post(() -> 页面.新建标签并加载(URL, 闩锁));
        } else {
            主线程.post(() -> 页面.开始加载(URL, 闩锁));
        }
        boolean 完成;
        try {
            完成 = 闩锁.await(超时, TimeUnit.MILLISECONDS);
        } catch (InterruptedException 异常) {
            Thread.currentThread().interrupt();
            return 错误("interrupted while waiting for the page");
        }
        JSONObject 结果 = 读取状态(页面);
        结果.put("ok", true);
        结果.put("timed_out", !完成);
        String 加载错误 = 页面.加载错误();
        if (加载错误 != null && !加载错误.isEmpty()) {
            结果.put("load_error", 加载错误);
        }
        return 结果.toString();
    }

    private static String 状态(BrowserPanel 页面) {
        JSONObject 结果 = 读取状态(页面);
        try {
            结果.put("ok", true);
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }

    private static String 快照(BrowserPanel 页面, JSONObject 请求) {
        int 上限 = 请求.optInt("max_chars", 14000);
        if (上限 < 1000) 上限 = 1000;
        if (上限 > 40000) 上限 = 40000;
        boolean 含文本 = 请求.optBoolean("include_text", true);
        String 脚本 = 读取快照脚本(页面.getContext()).replace("__MAX_CHARS__",
                        Integer.toString(上限))
                .replace("__INCLUDE_TEXT__", 含文本 ? "true" : "false");
        String 文本 = 执行JS(页面, 脚本, 10000);
        if (文本 == null) {
            return 错误("page snapshot timed out");
        }
        try {
            JSONObject 结果 = new JSONObject();
            结果.put("ok", true);
            结果.put("snapshot", 文本);
            return 结果.toString();
        } catch (JSONException 异常) {
            return 错误("cannot encode snapshot");
        }
    }

    private static String 点击(BrowserPanel 页面, JSONObject 请求) {
        int 引用 = 请求.optInt("ref", 0);
        if (引用 <= 0) {
            return 错误("ref must be positive");
        }
        long 等待 = 请求.optLong("wait_ms", 500);
        String 脚本 = "(function(){try{"
                + "var el=document.querySelector("
                + JSONObject.quote("[data-agent-ref=\"" + 引用 + "\"]") + ");"
                + "if(!el)return JSON.stringify({error:'missing ref'});"
                + "try{el.focus({preventScroll:true});}catch(e){}"
                + "el.scrollIntoView({block:'center',inline:'center'});"
                + "var r=el.getBoundingClientRect();"
                + "var vv=window.visualViewport;"
                + "var ox=vv?vv.offsetLeft:0,oy=vv?vv.offsetTop:0;"
                + "var vw=vv?vv.width:(window.innerWidth||0);"
                + "var vh=vv?vv.height:(window.innerHeight||0);"
                + "var x=r.left+r.width/2-ox,y=r.top+r.height/2-oy;"
                + "var top=document.elementFromPoint(x,y);"
                + "if(top&&top!==el&&!el.contains(top)&&!top.contains(el)){"
                + "return JSON.stringify({error:'covered',"
                + "tag:(top.tagName||'').toLowerCase(),"
                + "text:(top.innerText||top.textContent||'').slice(0,80)});}"
                + "return JSON.stringify({x:x,y:y,vw:vw,vh:vh,"
                + "w:r.width,h:r.height});"
                + "}catch(e){return JSON.stringify({error:String(e)});}})()";
        String 原始 = 执行JS(页面, 脚本, 5000);
        if (原始 == null) {
            return 错误("browser click timed out");
        }
        double x;
        double y;
        double 视口宽;
        double 视口高;
        try {
            JSONObject 坐标 = new JSONObject(原始);
            if (坐标.has("error")) {
                return 错误("cannot click ref " + 引用 + ": "
                        + 坐标.optString("error"));
            }
            x = 坐标.optDouble("x", Double.NaN);
            y = 坐标.optDouble("y", Double.NaN);
            视口宽 = 坐标.optDouble("vw", 0);
            视口高 = 坐标.optDouble("vh", 0);
            if (Double.isNaN(x) || Double.isNaN(y) ||
                    视口宽 <= 0 || 视口高 <= 0) {
                return 错误("element has no visible clickable area");
            }
        } catch (JSONException 异常) {
            return 错误("cannot read element coordinates");
        }
        final double 页面X = x;
        final double 页面Y = y;
        final double 宽 = 视口宽;
        final double 高 = 视口高;
        final boolean[] 成功 = {false};
        CountDownLatch 闩锁 = new CountDownLatch(1);
        主线程.post(() -> {
            try {
                成功[0] = 页面.注入触摸((float)页面X, (float)页面Y,
                        (float)宽, (float)高);
            } catch (Throwable 异常) {
                Log.w(TAG, "native touch injection failed", 异常);
            } finally {
                闩锁.countDown();
            }
        });
        try {
            if (!闩锁.await(3, TimeUnit.SECONDS)) {
                return 错误("native touch injection timed out");
            }
        } catch (InterruptedException 异常) {
            Thread.currentThread().interrupt();
            return 错误("native touch injection interrupted");
        }
        if (!成功[0]) {
            return 错误("native touch injection failed; the page may be "
                    + "showing a system dialog or the view is not laid out");
        }
        等待毫秒(等待);
        try {
            JSONObject 回包 = new JSONObject();
            回包.put("ok", true);
            回包.put("op", "click");
            回包.put("ref", 引用);
            回包.put("trusted_touch", true);
            回包.put("x", 页面X);
            回包.put("y", 页面Y);
            return 回包.toString();
        } catch (JSONException 异常) {
            return 错误("cannot encode click result");
        }
    }

    private static String 输入(BrowserPanel 页面, JSONObject 请求) {
        int 引用 = 请求.optInt("ref", 0);
        if (引用 <= 0) {
            return 错误("ref must be positive");
        }
        String 文本 = 请求.optString("text", "");
        boolean 提交 = 请求.optBoolean("submit", false);
        long 等待 = 请求.optLong("wait_ms", 300);
        String 定位 = "(function(){"
                + "var el=document.querySelector("
                + JSONObject.quote("[data-agent-ref=\"" + 引用 + "\"]") + ");"
                + "if(!el)return JSON.stringify({error:'missing ref'});"
                + "try{el.focus({preventScroll:true});}catch(e){}"
                + "el.scrollIntoView({block:'center',inline:'center'});"
                + "var r=el.getBoundingClientRect();"
                + "var vv=window.visualViewport;"
                + "var ox=vv?vv.offsetLeft:0,oy=vv?vv.offsetTop:0;"
                + "var vw=vv?vv.width:(window.innerWidth||0);"
                + "var vh=vv?vv.height:(window.innerHeight||0);"
                + "return JSON.stringify({x:r.left+r.width/2-ox,"
                + "y:r.top+r.height/2-oy,vw:vw,vh:vh});"
                + "})()";
        String 坐标结果 = 执行JS(页面, 定位, 5000);
        if (坐标结果 != null) {
            try {
                JSONObject 坐标 = new JSONObject(坐标结果);
                if (!坐标.has("error")) {
                    final double x = 坐标.optDouble("x", Double.NaN);
                    final double y = 坐标.optDouble("y", Double.NaN);
                    final double vw = 坐标.optDouble("vw", 0);
                    final double vh = 坐标.optDouble("vh", 0);
                    if (!Double.isNaN(x) && !Double.isNaN(y) &&
                            vw > 0 && vh > 0) {
                        final boolean[] 原生 = {false};
                        CountDownLatch 闩锁 = new CountDownLatch(1);
                        主线程.post(() -> {
                            try {
                                原生[0] = 页面.原生输入(
                                        (float)x, (float)y, (float)vw,
                                        (float)vh, 文本, 提交);
                            } catch (Throwable 异常) {
                                Log.w(TAG, "native IME input failed", 异常);
                            } finally {
                                闩锁.countDown();
                            }
                        });
                        if (闩锁.await(5, TimeUnit.SECONDS) && 原生[0]) {
                            等待毫秒(等待);
                            JSONObject 回包 = new JSONObject();
                            回包.put("ok", true);
                            回包.put("op", "type");
                            回包.put("ref", 引用);
                            回包.put("trusted_input", true);
                            return 回包.toString();
                        }
                    }
                }
            } catch (Exception ignored) {
            }
        }
        /* InputConnection 不可用时仍保留 value setter 兜底；这种路径的
         * input 事件不是 trusted，但能保证普通表单可编辑。 */
        String 脚本 = "(function(){"
                + "var el=document.querySelector("
                + JSONObject.quote("[data-agent-ref=\"" + 引用 + "\"]") + ");"
                + "if(!el)return 'missing ref';"
                + "var text=" + JSONObject.quote(文本) + ";"
                + "try{el.focus({preventScroll:true});}catch(e){}"
                + "if('value' in el){"
                + "var p=el instanceof HTMLTextAreaElement"
                + "?HTMLTextAreaElement.prototype:HTMLInputElement.prototype;"
                + "var s=Object.getOwnPropertyDescriptor(p,'value');"
                + "if(s&&s.set)s.set.call(el,text);else el.value=text;"
                + "}else if(el.isContentEditable){el.textContent=text;}"
                + "else{return 'not editable';}"
                + "el.dispatchEvent(new Event('input',{bubbles:true}));"
                + "el.dispatchEvent(new Event('change',{bubbles:true}));"
                + (提交
                    ? "if(el.form&&el.form.requestSubmit){el.form.requestSubmit();}"
                      + "else{el.dispatchEvent(new KeyboardEvent('keydown',"
                      + "{bubbles:true,key:'Enter',code:'Enter'}));"
                      + "el.dispatchEvent(new KeyboardEvent('keyup',"
                      + "{bubbles:true,key:'Enter',code:'Enter'}));}"
                    : "")
                + "return 'typed';})()";
        String 结果 = 执行JS(页面, 脚本, 5000);
        if (结果 == null) {
            return 错误("browser type timed out");
        }
        等待毫秒(等待);
        return 操作结果("type", 引用, 结果);
    }

    private static String 按键(BrowserPanel 页面, JSONObject 请求) {
        String 名称 = 请求.optString("key", "");
        int 键码 = 键码(名称);
        if (键码 <= 0) {
            return 错误("unknown key: " + 名称);
        }
        final boolean[] 成功 = {false};
        CountDownLatch 闩锁 = new CountDownLatch(1);
        主线程.post(() -> {
            try {
                成功[0] = 页面.注入按键(键码);
            } catch (Throwable 异常) {
                Log.w(TAG, "native key injection failed", 异常);
            } finally {
                闩锁.countDown();
            }
        });
        try {
            if (!闩锁.await(3, TimeUnit.SECONDS)) {
                return 错误("native key injection timed out");
            }
        } catch (InterruptedException 异常) {
            Thread.currentThread().interrupt();
            return 错误("native key injection interrupted");
        }
        try {
            JSONObject 回包 = new JSONObject();
            回包.put("ok", 成功[0]);
            回包.put("op", "key");
            回包.put("key", 名称);
            回包.put("trusted_key", 成功[0]);
            return 回包.toString();
        } catch (JSONException 异常) {
            return 错误("cannot encode key result");
        }
    }

    private static String 鼠标(BrowserPanel 页面, JSONObject 请求) {
        String 动作 = 请求.optString("action", "click");
        if (!"move".equals(动作) && !"click".equals(动作) &&
                !"wheel".equals(动作)) {
            return 错误("mouse action must be move, click, or wheel");
        }
        double x = 请求.optDouble("x", Double.NaN);
        double y = 请求.optDouble("y", Double.NaN);
        if (Double.isNaN(x) || Double.isNaN(y)) {
            return 错误("x and y are required");
        }
        int 按钮 = 请求.optInt("button", 1);
        double 滚动 = 请求.optDouble("dy", 0);
        String 视口 = 执行JS(页面,
                "JSON.stringify({vw:visualViewport?visualViewport.width:innerWidth,"
                + "vh:visualViewport?visualViewport.height:innerHeight})",
                3000);
        double vw = 0;
        double vh = 0;
        try {
            JSONObject 尺寸 = new JSONObject(视口 == null ? "{}" : 视口);
            vw = 尺寸.optDouble("vw", 0);
            vh = 尺寸.optDouble("vh", 0);
        } catch (JSONException ignored) {
        }
        if (vw <= 0 || vh <= 0) {
            return 错误("cannot read the page viewport");
        }
        final double 页面X = x;
        final double 页面Y = y;
        final double 宽 = vw;
        final double 高 = vh;
        final boolean[] 成功 = {false};
        CountDownLatch 闩锁 = new CountDownLatch(1);
        主线程.post(() -> {
            try {
                成功[0] = 页面.注入鼠标(动作, (float)页面X, (float)页面Y,
                        (float)宽, (float)高, 按钮, (float)滚动);
            } catch (Throwable 异常) {
                Log.w(TAG, "native mouse injection failed", 异常);
            } finally {
                闩锁.countDown();
            }
        });
        try {
            if (!闩锁.await(3, TimeUnit.SECONDS)) {
                return 错误("native mouse injection timed out");
            }
        } catch (InterruptedException 异常) {
            Thread.currentThread().interrupt();
            return 错误("native mouse injection interrupted");
        }
        try {
            JSONObject 回包 = new JSONObject();
            回包.put("ok", 成功[0]);
            回包.put("op", "mouse");
            回包.put("action", 动作);
            if ("click".equals(动作)) {
                回包.put("trusted_touch", 成功[0]);
            } else {
                回包.put("trusted_mouse", 成功[0]);
            }
            return 回包.toString();
        } catch (JSONException 异常) {
            return 错误("cannot encode mouse result");
        }
    }

    private static int 键码(String 名称) {
        String 键 = 名称 == null ? "" : 名称.trim().toLowerCase();
        switch (键) {
            case "enter": return android.view.KeyEvent.KEYCODE_ENTER;
            case "backspace": return android.view.KeyEvent.KEYCODE_DEL;
            case "delete": return android.view.KeyEvent.KEYCODE_FORWARD_DEL;
            case "tab": return android.view.KeyEvent.KEYCODE_TAB;
            case "escape":
            case "esc": return android.view.KeyEvent.KEYCODE_ESCAPE;
            case "space": return android.view.KeyEvent.KEYCODE_SPACE;
            case "arrowup":
            case "up": return android.view.KeyEvent.KEYCODE_DPAD_UP;
            case "arrowdown":
            case "down": return android.view.KeyEvent.KEYCODE_DPAD_DOWN;
            case "arrowleft":
            case "left": return android.view.KeyEvent.KEYCODE_DPAD_LEFT;
            case "arrowright":
            case "right": return android.view.KeyEvent.KEYCODE_DPAD_RIGHT;
            case "home": return android.view.KeyEvent.KEYCODE_MOVE_HOME;
            case "end": return android.view.KeyEvent.KEYCODE_MOVE_END;
            case "pageup": return android.view.KeyEvent.KEYCODE_PAGE_UP;
            case "pagedown": return android.view.KeyEvent.KEYCODE_PAGE_DOWN;
            default: return 0;
        }
    }

    private static String 求值(BrowserPanel 页面, JSONObject 请求) {
        String 脚本 = 请求.optString("script", "");
        if (脚本.isEmpty()) {
            return 错误("script is required");
        }
        long 超时 = 请求.optLong("timeout_ms", 5000);
        if (超时 < 500) 超时 = 500;
        if (超时 > 30000) 超时 = 30000;
        /* 不用 eval/new Function：严格 CSP 的站点会拒绝 unsafe-eval。
         * 直接把表达式嵌进 IIFE，由 WebView 编译执行。 */
        String 包装 = "(function(){try{var r=(function(){return ("
                + 脚本 + ");})();return JSON.stringify("
                + "r===undefined?null:r);}catch(e){return JSON.stringify("
                + "{error:String(e)});}})()";
        String 结果 = 执行JS(页面, 包装, 超时);
        if (结果 == null) {
            return 错误("browser eval timed out");
        }
        try {
            JSONObject 回包 = new JSONObject();
            回包.put("ok", true);
            Object 值;
            try {
                值 = new JSONTokener(结果).nextValue();
            } catch (JSONException 异常) {
                值 = 结果;
            }
            回包.put("result", 值);
            return 回包.toString();
        } catch (JSONException 异常) {
            return 错误("cannot encode eval result");
        }
    }

    private static String 标签操作(BrowserPanel 页面, JSONObject 请求)
            throws JSONException {
        String 动作 = 请求.optString("action", "list");
        if ("list".equals(动作)) {
            JSONObject 回包 = new JSONObject();
            回包.put("ok", true);
            回包.put("tab_index", 页面.状态JSON().optInt("tab_index", 0));
            回包.put("tabs", 页面.标签JSON());
            return 回包.toString();
        }
        if ("new".equals(动作)) {
            String URL = 请求.optString("url", "about:blank");
            if (!URL.startsWith("http://") && !URL.startsWith("https://") &&
                    !"about:blank".equals(URL)) {
                return 错误("only http://, https:// and about:blank are allowed");
            }
            long 超时 = 请求.optLong("timeout_ms", 20000);
            if (超时 < 1000) 超时 = 1000;
            if (超时 > 120000) 超时 = 120000;
            CountDownLatch 闩锁 = new CountDownLatch(1);
            主线程.post(() -> 页面.新建标签并加载(URL, 闩锁));
            boolean 完成;
            try {
                完成 = 闩锁.await(超时, TimeUnit.MILLISECONDS);
            } catch (InterruptedException 异常) {
                Thread.currentThread().interrupt();
                return 错误("interrupted while opening a tab");
            }
            JSONObject 结果 = 读取状态(页面);
            结果.put("ok", true);
            结果.put("timed_out", !完成);
            return 结果.toString();
        }
        if ("select".equals(动作)) {
            int 索引 = 请求.optInt("index", -1);
            final boolean[] 成功 = {false};
            CountDownLatch 闩锁 = new CountDownLatch(1);
            主线程.post(() -> {
                try {
                    成功[0] = 页面.选择标签(索引);
                } finally {
                    闩锁.countDown();
                }
            });
            try {
                闩锁.await(3, TimeUnit.SECONDS);
            } catch (InterruptedException 异常) {
                Thread.currentThread().interrupt();
            }
            JSONObject 结果 = 读取状态(页面);
            结果.put("ok", 成功[0]);
            if (!成功[0]) {
                结果.put("error", "invalid tab index");
            }
            return 结果.toString();
        }
        if ("close".equals(动作)) {
            int 索引 = 请求.optInt("index", -1);
            final int 目标 = 索引 >= 0 ? 索引
                    : 页面.状态JSON().optInt("tab_index", 0);
            CountDownLatch 闩锁 = new CountDownLatch(1);
            主线程.post(() -> {
                try {
                    页面.关闭标签(目标);
                } finally {
                    闩锁.countDown();
                }
            });
            try {
                闩锁.await(3, TimeUnit.SECONDS);
            } catch (InterruptedException 异常) {
                Thread.currentThread().interrupt();
            }
            JSONObject 结果 = new JSONObject();
            结果.put("ok", true);
            结果.put("closed", 目标);
            return 结果.toString();
        }
        return 错误("tabs action must be list, new, select, or close");
    }

    private static String 导航(BrowserPanel 页面, JSONObject 请求)
            throws JSONException {
        String 动作 = 请求.optString("action", "");
        switch (动作) {
            case "back":
            case "forward":
            case "reload": {
                CountDownLatch 闩锁 = new CountDownLatch(1);
                主线程.post(() -> {
                    if ("back".equals(动作)) {
                        if (页面.网页可后退()) 页面.网页().goBack();
                    } else if ("forward".equals(动作)) {
                        if (页面.网页可前进()) 页面.网页().goForward();
                    } else {
                        页面.网页().reload();
                    }
                    主线程.postDelayed(闩锁::countDown, 300);
                });
                try {
                    闩锁.await(3, TimeUnit.SECONDS);
                } catch (InterruptedException 异常) {
                    Thread.currentThread().interrupt();
                }
                JSONObject 结果 = 读取状态(页面);
                结果.put("ok", true);
                return 结果.toString();
            }
            case "close": {
                收起面板(页面);
                JSONObject 结果 = new JSONObject();
                结果.put("ok", true);
                结果.put("closed", true);
                return 结果.toString();
            }
            default:
                return 错误("action must be back, forward, reload, or close");
        }
    }

    private static String 截图(BrowserPanel 页面) {
        final String[] 结果 = {null};
        CountDownLatch 闩锁 = new CountDownLatch(1);
        主线程.post(() -> {
            try {
                结果[0] = 页面.截图JSON().toString();
            } catch (Throwable 异常) {
                Log.w(TAG, "browser screenshot failed", 异常);
            } finally {
                闩锁.countDown();
            }
        });
        try {
            if (!闩锁.await(10, TimeUnit.SECONDS)) {
                return 错误("browser screenshot timed out");
            }
        } catch (InterruptedException 异常) {
            Thread.currentThread().interrupt();
            return 错误("browser screenshot interrupted");
        }
        return 结果[0] == null ? 错误("browser screenshot failed") : 结果[0];
    }

    private static JSONObject 读取状态(BrowserPanel 页面) {
        final JSONObject[] 结果 = {new JSONObject()};
        CountDownLatch 闩锁 = new CountDownLatch(1);
        主线程.post(() -> {
            结果[0] = 页面.状态JSON();
            闩锁.countDown();
        });
        try {
            闩锁.await(3, TimeUnit.SECONDS);
        } catch (InterruptedException 异常) {
            Thread.currentThread().interrupt();
        }
        return 结果[0];
    }

    private static String 执行JS(BrowserPanel 页面, String 脚本,
                                 long 超时毫秒) {
        final String[] 结果 = {null};
        CountDownLatch 闩锁 = new CountDownLatch(1);
        主线程.post(() -> {
            try {
                页面.网页().evaluateJavascript(脚本, 值 -> {
                    结果[0] = 解码JS字符串(值);
                    闩锁.countDown();
                });
            } catch (Throwable 异常) {
                Log.w(TAG, "evaluateJavascript failed", 异常);
                闩锁.countDown();
            }
        });
        try {
            if (!闩锁.await(超时毫秒, TimeUnit.MILLISECONDS)) {
                return null;
            }
        } catch (InterruptedException 异常) {
            Thread.currentThread().interrupt();
            return null;
        }
        return 结果[0];
    }

    private static String 解码JS字符串(String 值) {
        if (值 == null || "null".equals(值)) {
            return null;
        }
        try {
            Object 解析 = new JSONTokener(值).nextValue();
            return 解析 instanceof String ? (String)解析 : 值;
        } catch (JSONException 异常) {
            return 值;
        }
    }

    private static String 操作结果(String 操作, int 引用, String 结果) {
        try {
            JSONObject 回包 = new JSONObject();
            回包.put("ok", true);
            回包.put("op", 操作);
            回包.put("ref", 引用);
            回包.put("result", 结果 == null ? "" : 结果);
            return 回包.toString();
        } catch (JSONException 异常) {
            return 错误("cannot encode browser result");
        }
    }

    private static String 读取快照脚本(Context 上下文) {
        if (快照脚本 != null) {
            return 快照脚本;
        }
        try (InputStream 输入 = 上下文.getAssets().open(
                "browser_snapshot.js");
             ByteArrayOutputStream 输出 = new ByteArrayOutputStream()) {
            byte[] 缓冲 = new byte[8192];
            int 数量;
            while ((数量 = 输入.read(缓冲)) > 0) {
                输出.write(缓冲, 0, 数量);
            }
            快照脚本 = 输出.toString(StandardCharsets.UTF_8.name());
        } catch (Throwable 异常) {
            Log.w(TAG, "cannot read browser_snapshot.js", 异常);
            快照脚本 = "document.title";
        }
        return 快照脚本;
    }

    private static void 等待毫秒(long 毫秒) {
        if (毫秒 <= 0) {
            return;
        }
        try {
            Thread.sleep(Math.min(毫秒, 5000));
        } catch (InterruptedException 异常) {
            Thread.currentThread().interrupt();
        }
    }

    private static String 错误(String 消息) {
        try {
            JSONObject 结果 = new JSONObject();
            结果.put("ok", false);
            结果.put("error", 消息 == null || 消息.isEmpty()
                    ? "browser request failed" : 消息);
            return 结果.toString();
        } catch (JSONException 异常) {
            return "{\"ok\":false,\"error\":\"browser request failed\"}";
        }
    }
}
