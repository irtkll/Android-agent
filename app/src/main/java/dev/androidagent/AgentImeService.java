package dev.androidagent;

import android.content.Context;
import android.content.Intent;
import android.os.Handler;
import android.os.Looper;
import android.inputmethodservice.InputMethodService;
import android.util.Log;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.widget.FrameLayout;

/**
 * ADB 文本注入桥：一个没有可见键盘的 InputMethodService。
 *
 * 为什么需要它：Android 的 /dev/input 只有 keycode，没有 Unicode 文本；
 * 纯 adb 的 input text 也不能输入中文。UiAutomation 助手在部分 ROM 上会
 * 因为 uiautomator 测试框架的 CLASSPATH/部署问题不可用。这个 IME 用
 * InputConnection.commitText 直接提交任意 Unicode，由 adb shell 的
 * ime enable/ime set + am broadcast 驱动，不依赖无障碍。
 *
 * 文本先进入静态队列；广播可能比系统绑定 IME 早，onStartInput 会再取一次。
 */
public final class AgentImeService extends InputMethodService {
    private static final String TAG = "AgentIme";
    static final String ACTION_INPUT = "dev.androidagent.ADB_INPUT_TEXT";
    static final String EXTRA_TEXT = "text";
    static final String EXTRA_SUBMIT = "submit";
    static final String EXTRA_REPLACE = "replace";
    static final String EXTRA_CLEAR = "clear";

    private static final Object 锁 = new Object();
    private static String 待提交文本;
    private static boolean 待提交回车;
    private static boolean 待提交替换;
    private static boolean 待提交清空;
    private static volatile AgentImeService 实例;

    private final Handler 主线程 = new Handler(Looper.getMainLooper());
    private int 重试次数;

    @Override
    public void onCreate() {
        super.onCreate();
        实例 = this;
        Log.i(TAG, "IME service created");
    }

    @Override
    public void onDestroy() {
        Log.i(TAG, "IME service destroyed");
        实例 = null;
        super.onDestroy();
    }

    /* 不显示键盘；返回 0x0 视图，系统不会为输入法预留高度。 */
    @Override
    public View onCreateInputView() {
        FrameLayout 空白 = new FrameLayout(this);
        空白.setLayoutParams(new ViewGroup.LayoutParams(0, 0));
        return 空白;
    }

    @Override
    public void onStartInput(EditorInfo attribute, boolean restarting) {
        super.onStartInput(attribute, restarting);
        Log.i(TAG, "onStartInput restarting=" + restarting);
        提交待处理();
    }

    @Override
    public void onStartInputView(EditorInfo info, boolean restarting) {
        super.onStartInputView(info, restarting);
        Log.i(TAG, "onStartInputView restarting=" + restarting);
        提交待处理();
    }

    /* 由 AgentImeReceiver 在广播线程调用；只缓存，不在这里碰 InputConnection。 */
    static void 接收(Context context, Intent intent) {
        if (intent == null) {
            return;
        }
        String 文本 = intent.getStringExtra(EXTRA_TEXT);
        synchronized (锁) {
            待提交文本 = 文本 == null ? "" : 文本;
            待提交回车 = intent.getBooleanExtra(EXTRA_SUBMIT, false);
            待提交清空 = intent.getBooleanExtra(EXTRA_CLEAR, false);
            待提交替换 = 待提交清空 ||
                    intent.getBooleanExtra(EXTRA_REPLACE, false);
        }
        Log.i(TAG, "broadcast queued bytes=" +
                (文本 == null ? 0 : 文本.length()) +
                " instance=" + (实例 != null));
        AgentImeService 服务 = 实例;
        if (服务 != null) {
            服务.提交待处理();
        }
    }

    private void 提交待处理() {
        String 文本;
        boolean 回车;
        boolean 替换;
        boolean 清空;
        synchronized (锁) {
            if (待提交文本 == null) {
                return;
            }
            文本 = 待提交文本;
            回车 = 待提交回车;
            替换 = 待提交替换;
            清空 = 待提交清空;
            待提交文本 = null;
            待提交回车 = false;
            待提交替换 = false;
            待提交清空 = false;
        }
        InputConnection 连接 = getCurrentInputConnection();
        if (连接 == null) {
            Log.i(TAG, "no input connection, retry=" + 重试次数);
            /* 系统还没把输入连接交给 IME；放回队列并短暂重试。 */
            synchronized (锁) {
                待提交文本 = 文本;
                待提交回车 = 回车;
                待提交替换 = 替换;
                待提交清空 = 清空;
            }
            if (重试次数++ < 12) {
                主线程.postDelayed(this::提交待处理, 80);
            } else {
                重试次数 = 0;
            }
            return;
        }
        重试次数 = 0;
        Log.i(TAG, "commit bytes=" + 文本.length() + " replace=" + 替换 +
                " clear=" + 清空 + " submit=" + 回车);
        if (清空) {
            文本 = "";
        }
        if (替换) {
            boolean 已全选 = 连接.performContextMenuAction(
                    android.R.id.selectAll);
            if (!已全选) {
                /* 部分 WebView/自绘输入框不实现 selectAll 菜单动作，
                 * 退回 Ctrl+A；commitText 会替换选区。 */
                连接.sendKeyEvent(new KeyEvent(0, 0,
                        KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_A, 0,
                        KeyEvent.META_CTRL_ON));
                连接.sendKeyEvent(new KeyEvent(0, 0,
                        KeyEvent.ACTION_UP, KeyEvent.KEYCODE_A, 0,
                        KeyEvent.META_CTRL_ON));
            }
            try {
                Thread.sleep(30);
            } catch (InterruptedException 中断) {
                Thread.currentThread().interrupt();
            }
        }
        连接.commitText(文本, 1);
        if (回车) {
            连接.sendKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN,
                    KeyEvent.KEYCODE_ENTER));
            连接.sendKeyEvent(new KeyEvent(KeyEvent.ACTION_UP,
                    KeyEvent.KEYCODE_ENTER));
        }
    }
}
