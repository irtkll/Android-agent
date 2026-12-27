package dev.androidagent;

import dev.androidagent.ThinkingLevel.思考档位;
import static dev.androidagent.ThinkingLevel.取思考档位;
import static dev.androidagent.ThinkingLevel.规范化思考值;
import dev.androidagent.UiModels.停止后消息;
import dev.androidagent.UiModels.附件;
import dev.androidagent.UiModels.项目会话组;
import dev.androidagent.UiModels.历史项;
import static dev.androidagent.AgentUiProtocol.MODE_LABELS;
import static dev.androidagent.AgentUiProtocol.MODE_VALUES;
import static dev.androidagent.AgentUiProtocol.继续文本;
import static dev.androidagent.AgentUiProtocol.继续标记;
import static dev.androidagent.AgentUiProtocol.截图标记;
import static dev.androidagent.AgentUiProtocol.音频标记;

import android.app.Activity;
import android.app.Dialog;
import android.content.ContentResolver;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.PowerManager;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.webkit.MimeTypeMap;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.PopupMenu;
import android.widget.HorizontalScrollView;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.NonNull;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.core.graphics.Insets;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.recyclerview.widget.DefaultItemAnimator;
import androidx.recyclerview.widget.LinearLayoutManager;
import androidx.recyclerview.widget.RecyclerView;

import com.google.android.material.appbar.MaterialToolbar;
import com.google.android.material.button.MaterialButton;
import com.google.android.material.card.MaterialCardView;
import com.google.android.material.chip.Chip;
import com.google.android.material.chip.ChipGroup;
import com.google.android.material.color.MaterialColors;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import com.google.android.material.textfield.TextInputEditText;
import com.google.android.material.textfield.TextInputLayout;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.ConcurrentLinkedQueue;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

public final class NativeAgentActivity extends AppCompatActivity implements AgentBridge.Listener {
    private static final int 事件合并间隔毫秒 = 100;

    final Handler main = new Handler(Looper.getMainLooper());
    private long 上次宿主重启 = 0;
    private final Runnable 内核泵 = new Runnable() {
        @Override
        public void run() {
            AgentBridge.nativePump();
            long 现在 = SystemClock.elapsedRealtime();
            if (!AgentBridge.nativeInitialized() && !stopping &&
                    !isFinishing() && !isDestroyed() &&
                    现在 - 上次宿主重启 > 10000) {
                上次宿主重启 = 现在;
                new Thread(() -> {
                    boolean 成功 = AgentRuntimeHost.ensureStarted(
                            NativeAgentActivity.this);
                    if (成功) {
                        runOnUiThread(() -> {
                            if (!isFinishing() && !isDestroyed()) {
                                loadHistory();
                                updateUsageFromHistory();
                            }
                        });
                    }
                }, "host-supervisor").start();
            }
            main.postDelayed(this, 8);
        }
    };
    private final ChatState chat = new ChatState();
    private final List<Message> messages = chat.messages;
    private final ConcurrentLinkedQueue<String> 事件队列 =
            new ConcurrentLinkedQueue<>();
    private final AtomicBoolean 事件排程中 = new AtomicBoolean(false);
    private final Set<Integer> 待刷新消息 = new LinkedHashSet<>();
    final ExecutorService 命令执行器 = Executors.newSingleThreadExecutor();
    final List<附件> 附件列表 = new ArrayList<>();
    private final AttachmentController attachmentController =
            new AttachmentController(this);
    ActivityResultLauncher<String[]> 文件选择器;
    private ActivityResultLauncher<Uri> 目录选择器;
    private ActivityResultLauncher<Intent> 存储权限启动器;
    HorizontalScrollView 附件滚动;
    LinearLayout 附件行;
    private LinearLayout 重生成附件行;
    private List<附件> 重生成原附件;
    MessageAdapter adapter;
    RecyclerView recycler;
    LinearLayout composer;
    LinearLayout chipsRow;
    MaterialCardView inputCard;
    EditText input;
    MaterialButton sendButton;
    MaterialButton 回到底部;
    MaterialButton 继续生成按钮;
    TextView modelChip;
    TextView thinkingChip;
    TextView modeChip;
    UsageRingView usageRing;
    TextView usageText;
    private final UsagePanelController usagePanel =
            new UsagePanelController(this, chat);
    MaterialToolbar toolbar;
    private FrameLayout 顶部槽;
    private FrameLayout 内容槽;
    private FrameLayout 底部槽;
    private FrameLayout 浮层槽;
    private View 浏览器恢复入口;
    LinearLayout 用量槽;
    private AndroidUiHost.Host 界面宿主;
    private volatile JSONObject config;
    boolean running;
    private boolean stopping;
    private final List<Integer> 待插入消息索引 = new ArrayList<>();
    private boolean 忽略事件;
    /* 用户已点停止但旧回合还在收尾：迟到的文本/工具事件继续保留，
     * 但不再把 UI 拉回运行态。 */
    private boolean 停止等待;
    /* 用户点过停止但还没收到 done；超时清 UI 也不能清掉它。 */
    private boolean 旧回合未收尾;
    /* 停止过程中用户又发的消息：等旧回合 done 后再原子地开始新回合。 */
    private 停止后消息 待发送消息;
    boolean 草稿会话;
    private volatile boolean 后台模式检查中;
    private boolean root失效已提示;
    String 当前会话ID = "";
    String 当前会话标题 = "";
    String 当前会话指纹 = "";
    boolean 命令执行中;
    /* 最后一个模型步骤是否输出了正文/推理；用来区分“模型主动收尾”和
     * 空响应、停止、错误等需要用户继续的情况。 */
    private boolean 待滚动;
    boolean 跟随底部 = true;
    private int 滚动重试;
    private Runnable 待执行操作;
    /* 续写回合的 turn_start 不能清掉已有 assistant 索引，否则新内容会
     * 另起一个气泡；只有普通新回合才重置。 */
    /* 断流后 UI 会插一条错误卡片；续写成功时把它移除，避免旧错误留在
     * 已完整的新回复下面。 */
    private int 续写错误索引 = -1;
    /* 新任务页的提示气泡不是真实回复，发送第一条消息时移除，避免被当成
     * 续写目标。 */
    private int 草稿占位索引 = -1;
    private boolean 待折叠本轮;
    private boolean 待生成文件摘要;
    /* 当前回合的“本轮修改”卡片。折叠过程会把 turnStartIndex 清成 -1，
     * 之后才生成的摘要不能靠下标判断，否则会覆盖上一轮的摘要。 */
    private Message 本轮摘要;
    private boolean 待完成后刷新;
    private int 摘要代;
    private int 历史加载代;
    private int 会话信息代;
    private int 会话模型代;
    private final Map<String, int[]> 本轮文件变更 = new LinkedHashMap<>();
    private final Map<String, String> 本轮差异文本 = new LinkedHashMap<>();
    private final Map<String, StringBuilder> 本轮差异序列 =
            new LinkedHashMap<>();
    /* 会话 JSONL 只保存模型消息，diff 卡片和“本轮修改”摘要属于界面数据。
     * 按会话落一份旁路记录，重开会话时按用户消息序号插回原位置。 */
    private boolean 有会话模型;
    private String 会话模型档案 = "";
    private String 会话模型名称 = "";
    private String 会话思考强度 = "";
    private String 草稿模型档案 = "";
    private String 草稿思考强度 = "";
    private String 当前状态 = "正在思考…";
    final List<TraceEntry> 轨迹项 = new ArrayList<>();
    private final List<TraceEntry> 轨迹待配对工具 = new ArrayList<>();
    private TraceEntry 轨迹当前模型;
    private int 轨迹模型序号;
    private int 轨迹回合序号;
    private boolean 轨迹需要刷新;
    TraceSheet 轨迹面板;
    JobsSheet 后台任务面板;
    SenseSheet 感知面板;
    private volatile AlertDialog permissionDialog;
    private volatile CountDownLatch permissionLatch;
    private volatile boolean 取消授权;
    /* 多会话/并行工具可能同时请求授权；串行显示，避免后一个请求把前一个
     * 的 latch 覆盖成拒绝。 */
    private final Object 授权锁 = new Object();
    private volatile AlertDialog 提问对话框;
    private volatile CountDownLatch 提问Latch;
    Dialog 会话面板;
    private final Runnable 停止超时任务 = () -> {
        if (!停止等待) {
            return;
        }
        停止等待 = false;
        if (adapter != null) {
            adapter.setStatus(null);
        }
        异步取消();
    };

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        处理调试意图(intent, false);
    }

    /** 调试版诊断入口：不经过模型，直接验证无障碍服务或完整设备工具链。 */
    private boolean 处理调试意图(Intent intent, boolean 结束活动) {
        if (intent == null || (getApplicationInfo().flags &
                android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) == 0) {
            return false;
        }
        String 设备测试 = intent.getStringExtra("device_probe");
        if (设备测试 != null && !设备测试.isEmpty()) {
            new Thread(() -> {
                try {
                    Thread.sleep(1000);
                } catch (InterruptedException ignored) {
                }
                String 结果 = DeviceControl.handle(设备测试);
                android.util.Log.i("AndroidAgentDeviceProbe",
                        结果 == null ? "null" : 结果);
                if (结束活动) {
                    runOnUiThread(this::finish);
                }
            }, "device-probe").start();
            return true;
        }
        if (intent.hasExtra("export_diagnostics")) {
            new Thread(() -> {
                java.io.File 文件 = RunLog.currentFile();
                android.util.Log.i("AndroidAgentDeviceProbe",
                        文件 == null ? "export failed"
                                     : 文件.getAbsolutePath());
                if (结束活动) {
                    runOnUiThread(this::finish);
                }
            }, "export-diagnostics").start();
            return true;
        }
        String 浏览器测试 = intent.getStringExtra("browser_probe");
        if (浏览器测试 != null && !浏览器测试.isEmpty()) {
            final String 请求 = 浏览器测试.startsWith("{")
                    ? 浏览器测试
                    : ("shot".equals(浏览器测试)
                       ? "{\"op\":\"screenshot\"}"
                       : "{\"op\":\"open\",\"url\":"
                         + org.json.JSONObject.quote(浏览器测试)
                         + ",\"timeout_ms\":15000}");
            android.util.Log.i("AndroidAgentBrowserProbe",
                    "request=" + 请求);
            new Thread(() -> {
                try {
                    Thread.sleep(800);
                } catch (InterruptedException ignored) {
                }
                String 结果 = BrowserControl.handle(请求);
                android.util.Log.i("AndroidAgentBrowserProbe",
                        结果 == null ? "null" : 结果);
            }, "browser-probe").start();
            return true;
        }
        String 设备工具 = intent.getStringExtra("device_tool_probe");
        if (设备工具 != null && !设备工具.isEmpty()) {
            String 设备参数 = intent.getStringExtra("device_tool_args");
            new Thread(() -> {
                boolean 需启动 = !AgentBridge.nativeInitialized();
                String 结果;
                if (需启动) {
                    if (!AgentRuntimeHost.ensureStarted(this)) {
                        结果 = "nativeInit failed";
                        android.util.Log.i("AndroidAgentDeviceProbe", 结果);
                        if (结束活动) {
                            runOnUiThread(this::finish);
                        }
                        return;
                    }
                }
                结果 = AgentBridge.nativeDeviceTool(设备工具, 设备参数);
                android.util.Log.i("AndroidAgentDeviceProbe",
                        结果 == null ? "null" : 结果);
                if (需启动 && 结束活动) {
                    AgentBridge.nativeShutdown();
                }
                if (结束活动) {
                    runOnUiThread(this::finish);
                }
            }, "device-tool-probe").start();
            return true;
        }
        String 命令 = intent.getStringExtra("command_probe");
        if (命令 != null && !命令.isEmpty()) {
            String 命令参数 = intent.getStringExtra("command_args");
            new Thread(() -> {
                boolean 需启动 = !AgentBridge.nativeInitialized();
                String 结果;
                if (需启动) {
                    if (!AgentRuntimeHost.ensureStarted(this)) {
                        结果 = "nativeInit failed";
                        android.util.Log.i("AndroidAgentDeviceProbe", 结果);
                        if (结束活动) {
                            runOnUiThread(this::finish);
                        }
                        return;
                    }
                }
                结果 = AgentBridge.nativeCommand(命令, 命令参数);
                android.util.Log.i("AndroidAgentDeviceProbe",
                        结果 == null ? "null" : 结果);
                if (需启动 && 结束活动) {
                    AgentBridge.nativeShutdown();
                }
                if (结束活动) {
                    runOnUiThread(this::finish);
                }
            }, "command-probe").start();
            return true;
        }
        String 历史会话 = intent.getStringExtra("history_probe");
        if (历史会话 != null) {
            new Thread(() -> {
                boolean 需启动 = !AgentBridge.nativeInitialized();
                if (需启动) {
                    if (!AgentRuntimeHost.ensureStarted(this)) {
                        android.util.Log.i("AndroidAgentDeviceProbe",
                                "nativeInit failed");
                        return;
                    }
                }
                boolean 打开 = 历史会话.isEmpty() ||
                        AgentBridge.nativeOpenSession(历史会话);
                String JSON = AgentBridge.nativeHistory();
                int 消息数 = -1;
                try {
                    JSONObject 对象 = new JSONObject(JSON == null ? "{}" : JSON);
                    JSONArray 数组 = 对象.optJSONArray("messages");
                    消息数 = 数组 == null ? -2 : 数组.length();
                } catch (JSONException ignored) {
                    消息数 = -3;
                }
                String 当前 = "";
                try {
                    JSONObject 对象 = new JSONObject(
                            AgentBridge.nativeCurrentSession());
                    当前 = 对象.optString("id", "");
                } catch (Exception ignored) {
                }
                android.util.Log.i("AndroidAgentDeviceProbe",
                        "history open=" + 打开 + " len="
                                + (JSON == null ? -1 : JSON.length())
                                + " messages=" + 消息数 + " current=" + 当前);
                if (需启动) {
                    AgentBridge.nativeShutdown();
                }
            }, "history-probe").start();
            return true;
        }
        String 列表探针 = intent.getStringExtra("list_probe");
        if (列表探针 != null) {
            new Thread(() -> {
                if (!AgentBridge.nativeInitialized()) {
                    if (!AgentRuntimeHost.ensureStarted(this)) {
                        android.util.Log.i("AndroidAgentDeviceProbe",
                                "nativeInit failed");
                        return;
                    }
                }
                String 列表 = AgentBridge.nativeList(列表探针);
                String 当前 = AgentBridge.nativeCurrentSession();
                android.util.Log.i("AndroidAgentDeviceProbe",
                        "list=" + 列表 + " current=" + 当前);
            }, "list-probe").start();
            return true;
        }
        String 新建会话 = intent.getStringExtra("new_chat_probe");
        if (新建会话 != null) {
            new Thread(() -> {
                if (!AgentBridge.nativeInitialized()) {
                    if (!AgentRuntimeHost.ensureStarted(this)) {
                        android.util.Log.i("AndroidAgentDeviceProbe",
                                "nativeInit failed");
                        return;
                    }
                }
                boolean 成功 = AgentBridge.nativeNewChat();
                String 当前 = "";
                try {
                    JSONObject 对象 = new JSONObject(
                            AgentBridge.nativeCurrentSession());
                    当前 = 对象.optString("id", "");
                } catch (Exception ignored) {
                }
                android.util.Log.i("AndroidAgentDeviceProbe",
                        "new_chat ok=" + 成功 + " current=" + 当前);
            }, "new-chat-probe").start();
            return true;
        }
        if (intent.getStringExtra("continue_probe") != null) {
            runOnUiThread(this::继续生成);
            return true;
        }
        if (intent.getStringExtra("sessions_probe") != null) {
            runOnUiThread(this::showConversationList);
            return true;
        }
        if (intent.getStringExtra("cancel_probe") != null) {
            new Thread(() -> {
                AgentBridge.nativeCancel();
                try {
                    Thread.sleep(1000);
                } catch (InterruptedException ignored) {
                }
                android.util.Log.i("AndroidAgentDeviceProbe",
                        "after cancel busy=" + AgentBridge.nativeBusy());
            }, "cancel-probe").start();
            return true;
        }
        String 发送文本 = intent.getStringExtra("send_probe");
        if (发送文本 != null) {
            new Thread(() -> {
                if (!AgentBridge.nativeInitialized()) {
                    if (!AgentRuntimeHost.ensureStarted(this)) {
                        android.util.Log.i("AndroidAgentDeviceProbe",
                                "nativeInit failed");
                        return;
                    }
                }
                boolean 发送 = AgentBridge.nativeSend(发送文本);
                for (int 索引 = 0; 索引 < 120 &&
                            AgentBridge.nativeBusy(); 索引++) {
                    try {
                        Thread.sleep(500);
                    } catch (InterruptedException ignored) {
                        break;
                    }
                }
                int 消息数 = -1;
                try {
                    JSONObject 对象 = new JSONObject(
                            AgentBridge.nativeHistory());
                    JSONArray 数组 = 对象.optJSONArray("messages");
                    消息数 = 数组 == null ? -2 : 数组.length();
                } catch (Exception ignored) {
                }
                android.util.Log.i("AndroidAgentDeviceProbe",
                        "send accepted=" + 发送 + " busy="
                                + AgentBridge.nativeBusy()
                                + " messages=" + 消息数);
            }, "send-probe").start();
            return true;
        }
        String 载入会话 = intent.getStringExtra("load_history_probe");
        if (载入会话 != null) {
            new Thread(() -> {
                if (!AgentBridge.nativeInitialized()) {
                    if (!AgentRuntimeHost.ensureStarted(this)) {
                        android.util.Log.i("AndroidAgentDeviceProbe",
                                "nativeInit failed");
                        return;
                    }
                }
                boolean 打开 = 载入会话.isEmpty() ||
                        AgentBridge.nativeOpenSession(载入会话);
                runOnUiThread(() -> {
                    if (打开) {
                        loadHistory();
                    }
                });
            }, "load-history-probe").start();
            return true;
        }
        return false;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (处理调试意图(getIntent(), true)) {
            return;
        }
        AgentBridge.setContext(this);
        AgentBridge.copyPluginManifest(getFilesDir().getAbsolutePath());
        创建界面槽();
        文件选择器 = registerForActivityResult(
                new ActivityResultContracts.OpenMultipleDocuments(),
                this::导入附件);
        getSharedPreferences("native_usage_state", MODE_PRIVATE)
                .edit().clear().apply();
        目录选择器 = registerForActivityResult(
                new ActivityResultContracts.OpenDocumentTree(),
                this::处理项目目录);
        存储权限启动器 = registerForActivityResult(
                new ActivityResultContracts.StartActivityForResult(),
                result -> {
                    if (Build.VERSION.SDK_INT >= 30 &&
                            Environment.isExternalStorageManager()) {
                        目录选择器.launch(null);
                    } else {
                        Toast.makeText(this, "没有存储目录权限",
                                Toast.LENGTH_SHORT).show();
                    }
                });
        /* 宿主的 fork/exec 和握手最长可达 60 秒，绝不能放在 UI 主线程。 */
        new Thread(() -> {
            boolean 成功 = false;
            try {
                成功 = AgentRuntimeHost.ensureStarted(getApplicationContext());
            } catch (Throwable t) {
                android.util.Log.e("AgentRuntimeHost",
                        "ensureStarted failed", t);
            }
            final boolean 结果 = 成功;
            main.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                if (!结果) {
                    Toast.makeText(this, "Agent 初始化失败",
                            Toast.LENGTH_LONG).show();
                    finish();
                    return;
                }
                AgentRuntimeHost.get().attach(this);
                宿主就绪初始化();
            });
        }, "agent-host-start").start();
    }

    private void 宿主就绪初始化() {
        String 后台模式 = AgentRuntimeHost.mode(this);
        if ("root".equals(后台模式)) {
            /* root 宿主本身常驻，不需要前台服务；有它反而多一个通知。 */
            AgentForegroundService.stop(this);
        } else if (AgentRuntimeHost.backgroundEnabled(this)) {
            if (!AgentForegroundService.start(this)) {
                AgentRuntimeHost.setBackgroundEnabled(this, false);
            }
        }
        应用已保存项目();
        loadConfig();
        挂载界面插件();
        loadHistory();
        updateChips();
        updateUsageFromHistory();
        刷新当前会话信息();
        应用设备控制模式();
    }

    /** App 启动时只做一次后端激活；失败就关闭总开关，避免“开关开着但
     * 后端未连接”。无线先让 NsdManager 重新发现一次端点。 */
    private void 应用设备控制模式() {
        if (!AgentRuntimeHost.deviceEnabled(this)) {
            new Thread(() -> AgentBridge.nativeDeviceTool(
                    "device_backend", "{\"mode\":\"off\"}"),
                    "device-backend-off").start();
            return;
        }
        String 模式 = AgentRuntimeHost.deviceMode(this);
        String 后端模式 = AgentRuntimeHost.是ADB模式(模式) ? "adb" : 模式;
        new Thread(() -> {
            boolean 成功 = 应用设备后端(后端模式);
            if (!成功) {
                AgentBridge.nativeDeviceTool("device_backend",
                        "{\"mode\":\"off\"}");
                AgentRuntimeHost.setDeviceEnabled(this, false);
                android.util.Log.i("AndroidAgentDeviceProbe",
                        "device_backend apply failed mode=" + 模式);
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) {
                        return;
                    }
                    Toast.makeText(this,
                            "设备控制未连接，已自动关闭；请重新打开或重新配对",
                            Toast.LENGTH_LONG).show();
                });
            }
        }, "device-backend-apply").start();
    }

    private boolean 应用设备后端(String 后端模式) {
        String 结果 = AgentBridge.nativeDeviceTool(
                "device_backend",
                "{\"mode\":\"" + 后端模式 + "\"}");
        return 结果 != null && 结果.contains("\"status\":0");
    }

    private void loadConfig() {
        String json = AgentBridge.nativeConfig();
        应用配置JSON(json);
    }

    private void loadConfigAsync() {
        if (isFinishing() || isDestroyed()) {
            return;
        }
        命令执行器.execute(() -> {
            String json = AgentBridge.nativeConfig();
            main.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                应用配置JSON(json);
                updateChips();
                updateUsageRing();
            });
        });
    }

    private void 应用配置JSON(String json) {
        if (json != null) {
            try {
                config = new JSONObject(json);
            } catch (JSONException ignored) {
                /* 保留上一份配置，避免宿主忙/超时时把模型档案清空。 */
            }
        }
        if (config == null) {
            config = new JSONObject();
        }
        补全档案思考强度(config);
        JSONObject profile = currentProfile();
        if (profile != null) {
            applyProfileToTop(profile);
        }
        chat.contextWindow = config.optLong("context_window", 0);
    }

    static void 补全档案思考强度(JSONObject 根) {
        if (根 == null) {
            return;
        }
        JSONArray 档案列表 = 根.optJSONArray("profiles");
        if (档案列表 == null) {
            return;
        }
        String 默认强度 = 根.optString("reasoning_effort", "auto");
        JSONObject 当前档案 = null;
        String 当前名称 = 根.optString("current_profile", "");
        for (int 索引 = 0; 索引 < 档案列表.length(); 索引++) {
            JSONObject 档案 = 档案列表.optJSONObject(索引);
            if (档案 == null) {
                continue;
            }
            String 当前 = 档案.optString("reasoning_effort", 默认强度);
            思考档位 档位 = 取思考档位(档案);
            String 规范值 = 规范化思考值(档位, 当前);
            try {
                档案.put("reasoning_effort", 规范值);
            } catch (JSONException ignored) {
            }
            if (当前名称.equals(档案.optString("name", ""))) {
                当前档案 = 档案;
            }
        }
        if (当前档案 == null && 档案列表.length() > 0) {
            当前档案 = 档案列表.optJSONObject(0);
        }
        if (当前档案 != null) {
            try {
                根.put("reasoning_effort", 规范化思考值(
                        取思考档位(当前档案),
                        根.optString("reasoning_effort", "auto")));
            } catch (JSONException ignored) {
            }
        }
    }

    private SharedPreferences 项目偏好() {
        return getSharedPreferences("native_projects", Context.MODE_PRIVATE);
    }

    private String 默认项目路径() {
        return new File(getFilesDir(), "workspace").getAbsolutePath();
    }

    JSONArray 读取项目列表() {
        JSONArray 列表 = null;
        try {
            列表 = new JSONArray(项目偏好().getString("items", "[]"));
        } catch (JSONException ignored) {
        }
        if (列表 == null) {
            列表 = new JSONArray();
        }
        if (列表.length() == 0) {
            try {
                JSONObject 默认 = new JSONObject();
                默认.put("name", "默认项目");
                默认.put("path", 默认项目路径());
                列表.put(默认);
            } catch (JSONException ignored) {
            }
            项目偏好().edit().putString("items", 列表.toString()).apply();
        }
        return 列表;
    }

    private void 保存项目列表(JSONArray 列表) {
        项目偏好().edit().putString("items", 列表.toString()).apply();
    }

    static String 清理项目名称(String 名称) {
        if (名称 == null) {
            return "";
        }
        int 分隔 = 名称.indexOf("  ·  /");
        if (分隔 > 0) {
            名称 = 名称.substring(0, 分隔);
        }
        int 当前 = 名称.indexOf("  （当前）");
        if (当前 > 0) {
            名称 = 名称.substring(0, 当前);
        }
        return 名称.trim();
    }

    String 项目名称(String 路径) {
        JSONArray 列表 = 读取项目列表();
        for (int 索引 = 0; 索引 < 列表.length(); 索引++) {
            JSONObject 项 = 列表.optJSONObject(索引);
            if (项 != null && 路径.equals(项.optString("path", ""))) {
                String 名称 = 清理项目名称(项.optString("name", ""));
                if (!名称.isEmpty()) {
                    return 名称;
                }
            }
        }
        File 目录 = new File(路径);
        return 目录.getName().isEmpty() ? "项目" : 目录.getName();
    }

    private boolean 项目目录可写(String 路径) {
        if (路径 == null || 路径.isEmpty()) {
            return false;
        }
        File 项目 = new File(路径);
        if (!项目.isDirectory()) {
            return false;
        }
        File 元数据 = new File(项目, ".agent");
        if (!元数据.isDirectory() && !元数据.mkdirs()) {
            return false;
        }
        File 探测 = null;
        try {
            探测 = File.createTempFile(".agent-write-", ".tmp", 元数据);
            return true;
        } catch (Exception ignored) {
            return false;
        } finally {
            if (探测 != null) {
                探测.delete();
            }
        }
    }

    String 当前项目路径() {
        String 路径 = 项目偏好().getString("current_path", "");
        if (路径.isEmpty() || !项目目录可写(路径)) {
            路径 = 默认项目路径();
        }
        return 路径;
    }

    String 当前项目名称() {
        return 项目名称(当前项目路径());
    }

    private void 记录项目(String 路径, String 名称) {
        名称 = 清理项目名称(名称);
        if (名称.isEmpty()) {
            名称 = "项目";
        }
        JSONArray 列表 = 读取项目列表();
        boolean 已存在 = false;
        for (int 索引 = 0; 索引 < 列表.length(); 索引++) {
            JSONObject 项 = 列表.optJSONObject(索引);
            if (项 == null || !路径.equals(项.optString("path", ""))) {
                continue;
            }
            try {
                项.put("name", 名称);
            } catch (JSONException ignored) {
            }
            已存在 = true;
            break;
        }
        if (!已存在) {
            try {
                JSONObject 项 = new JSONObject();
                项.put("name", 名称);
                项.put("path", 路径);
                列表.put(项);
            } catch (JSONException ignored) {
            }
        }
        保存项目列表(列表);
        项目偏好().edit()
                .putString("current_path", 路径)
                .putString("current_name", 名称)
                .apply();
    }

    private String 宿主工作区() {
        String JSON = AgentBridge.nativeWorkspaceInfo();
        if (JSON == null) {
            return "";
        }
        try {
            return new JSONObject(JSON).optString("workspace", "");
        } catch (JSONException ignored) {
            return "";
        }
    }

    /** 判断两个路径是否指向同一目录。C 侧的工作区经过 realpath，Android
     * 上 `/data/user/0` 会解析成 `/data/data`，和偏好里保存的路径字符串
     * 不同但实际是同一目录；直接用 equals 会把这类事件全部过滤掉。 */
    private static boolean 同一路径(String 左, String 右) {
        if (左 == null || 右 == null) {
            return false;
        }
        if (左.equals(右)) {
            return true;
        }
        if (左.isEmpty() || 右.isEmpty()) {
            return false;
        }
        try {
            return new File(左).getCanonicalPath().equals(
                    new File(右).getCanonicalPath());
        } catch (IOException ignored) {
            return false;
        }
    }

    /** 宿主进程可能比 Activity 活得久；启动/恢复时把宿主的当前工作区
     * 拉回界面保存的项目，避免列表和打开会话操作落到旧目录。 */
    private boolean 同步宿主工作区() {
        String 路径 = 当前项目路径();
        if (同一路径(路径, 宿主工作区())) {
            return true;
        }
        return AgentBridge.nativeSetWorkspace(路径);
    }

    private void 应用已保存项目() {
        String 路径 = 项目偏好().getString("current_path", "");
        String 默认 = 默认项目路径();
        if (路径.isEmpty() || !项目目录可写(路径)) {
            if (!路径.isEmpty()) {
                Toast.makeText(this, "项目目录不可写，已切回默认项目",
                        Toast.LENGTH_LONG).show();
            }
            路径 = 默认;
        }
        if (!同步宿主工作区()) {
            if (!路径.equals(默认) && AgentBridge.nativeSetWorkspace(默认)) {
                Toast.makeText(this, "项目工作区不可用，已切回默认项目",
                        Toast.LENGTH_LONG).show();
                路径 = 默认;
            } else {
                Toast.makeText(this, "无法打开项目工作区",
                        Toast.LENGTH_LONG).show();
            }
        }
        记录项目(路径, 项目名称(路径));
    }

    private void 处理项目目录(Uri 目录) {
        if (目录 == null) {
            return;
        }
        try {
            getContentResolver().takePersistableUriPermission(目录,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION |
                            Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        } catch (Exception ignored) {
        }
        String 文档 = "";
        try {
            文档 = DocumentsContract.getTreeDocumentId(目录);
        } catch (Exception ignored) {
        }
        int 冒号 = 文档.indexOf(':');
        String 卷 = 冒号 >= 0 ? 文档.substring(0, 冒号) : 文档;
        String 相对 = 冒号 >= 0 ? 文档.substring(冒号 + 1) : "";
        if (!"primary".equals(卷)) {
            Toast.makeText(this, "目前只支持主存储目录",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        File 根 = Environment.getExternalStorageDirectory();
        File 项目 = 相对.isEmpty() ? 根 : new File(根, 相对);
        try {
            项目 = 项目.getCanonicalFile();
        } catch (Exception ignored) {
        }
        if (!项目.isDirectory() || !项目.canWrite() ||
                项目.getParentFile() == null ||
                项目.getAbsolutePath().equals(根.getAbsolutePath())) {
            Toast.makeText(this, "目录不可写或不是具体项目目录",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        String 路径 = 项目.getAbsolutePath();
        if (!项目目录可写(路径)) {
            Toast.makeText(this, "无法在项目目录创建 .agent 状态文件",
                    Toast.LENGTH_LONG).show();
            return;
        }
        String 名称 = 项目.getName().isEmpty() ? "项目" : 项目.getName();
        记录项目(路径, 名称);
        切换项目(路径, 名称);
    }

    private void 请求项目目录() {
        if (Build.VERSION.SDK_INT >= 30 &&
                !Environment.isExternalStorageManager()) {
            new MaterialAlertDialogBuilder(this)
                    .setTitle("需要存储目录权限")
                    .setMessage("选择项目目录需要授予“所有文件访问权限”，仅用于读写你选择的项目目录。")
                    .setPositiveButton("去授权", (d, w) -> {
                        Intent 意图 = new Intent(
                                Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                Uri.parse("package:" + getPackageName()));
                        try {
                            存储权限启动器.launch(意图);
                        } catch (ActivityNotFoundException e) {
                            try {
                                存储权限启动器.launch(new Intent(
                                        Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                            } catch (ActivityNotFoundException ignored) {
                                Toast.makeText(this, "无法打开存储权限设置",
                                        Toast.LENGTH_SHORT).show();
                            }
                        }
                    })
                    .setNegativeButton("取消", null)
                    .show();
            return;
        }
        目录选择器.launch(null);
    }

    void showProjectMenu() {
        JSONArray 列表 = 读取项目列表();
        String[] 名称 = new String[列表.length() + 1];
        String[] 项目名 = new String[列表.length() + 1];
        String[] 路径 = new String[列表.length() + 1];
        String 当前 = 当前项目路径();
        for (int 索引 = 0; 索引 < 列表.length(); 索引++) {
            JSONObject 项 = 列表.optJSONObject(索引);
            String 项目路径 = 项 == null ? "" : 项.optString("path", "");
            String 名称值 = 项 == null ? "项目" : 项.optString("name", "项目");
            路径[索引] = 项目路径;
            项目名[索引] = 名称值;
            名称[索引] = truncate(名称值 + "  ·  " + 项目路径, 72) +
                    (项目路径.equals(当前) ? "  （当前）" : "");
        }
        名称[列表.length()] = "打开其他文件夹…";
        new MaterialAlertDialogBuilder(this)
                .setTitle("项目")
                .setItems(名称, (d, which) -> {
                    if (which == 列表.length()) {
                        请求项目目录();
                    } else {
                        切换项目(路径[which], 项目名[which]);
                    }
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void 切换项目(String 路径, String 名称) {
        if (路径.equals(当前项目路径())) {
            return;
        }
        忽略事件 = true;
        命令执行中 = true;
        final String 会话 = 当前会话ID;
        /* nativeSetWorkspace/nativeSessionRunning 是同步 IPC，不能占住主线程。 */
        命令执行器.execute(() -> {
            boolean 成功 = AgentBridge.nativeSetWorkspace(路径);
            boolean 仍在运行 = 成功 &&
                    AgentBridge.nativeSessionRunning(会话);
            main.post(() -> {
                命令执行中 = false;
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                if (!成功) {
                    忽略事件 = false;
                    Toast.makeText(this, "无法打开项目目录",
                            Toast.LENGTH_SHORT).show();
                    return;
                }
                记录项目(路径, 名称);
                更新项目标题();
                loadConfigAsync();
                updateChips();
                刷新当前会话信息();
                setRunning(false);
                待完成后刷新 = false;
                if (!草稿会话 && !仍在运行) {
                    loadHistory();
                    updateUsageFromHistory();
                } else if (!草稿会话) {
                    messages.clear();
                    adapter.replace(messages);
                    清空轨迹();
                    更新轨迹面板();
                    待完成后刷新 = true;
                }
                setRunning(仍在运行);
                忽略事件 = false;
                scrollToBottom();
            });
        });
    }

    private void 选择项目并新建() {
        JSONArray 列表 = 读取项目列表();
        String[] 名称 = new String[列表.length() + 1];
        String[] 项目名 = new String[列表.length() + 1];
        String[] 路径 = new String[列表.length() + 1];
        String 当前 = 当前项目路径();
        for (int 索引 = 0; 索引 < 列表.length(); 索引++) {
            JSONObject 项 = 列表.optJSONObject(索引);
            String 项目路径 = 项 == null ? "" : 项.optString("path", "");
            String 名称值 = 项 == null ? "项目" : 项.optString("name", "项目");
            路径[索引] = 项目路径;
            项目名[索引] = 名称值;
            名称[索引] = truncate(名称值 + "  ·  " + 项目路径, 72) +
                    (项目路径.equals(当前) ? "  （当前）" : "");
        }
        名称[列表.length()] = "选择其他目录…";
        new MaterialAlertDialogBuilder(this)
                .setTitle("新建会话 · 选择项目")
                .setItems(名称, (d, which) -> {
                    if (which == 列表.length()) {
                        请求项目目录();
                    } else {
                        切换项目并新建(路径[which], 项目名[which]);
                    }
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void 切换项目并新建(String 路径, String 名称) {
        if (路径.equals(当前项目路径())) {
            新建会话入口();
            return;
        }
        忽略事件 = true;
        命令执行器.execute(() -> {
            boolean 成功 = AgentBridge.nativeSetWorkspace(路径);
            main.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                if (!成功) {
                    忽略事件 = false;
                    Toast.makeText(this, "无法打开项目目录",
                            Toast.LENGTH_SHORT).show();
                    return;
                }
                记录项目(路径, 名称);
                更新项目标题();
                loadConfigAsync();
                updateChips();
                刷新当前会话信息();
                newChat();
            });
        });
    }

    private void 更新项目标题() {
        if (toolbar != null) {
            ShellUiPlugin.设置项目副标题(this, toolbar);
        }
    }

    /** 顶栏主标题显示当前会话名，而不是固定的应用名。 */
    void 更新会话标题() {
        if (toolbar == null) {
            return;
        }
        String 标题 = 草稿会话 ? "新任务"
                : (当前会话标题 == null ? "" : 当前会话标题.trim());
        if (标题.isEmpty()) {
            标题 = 当前会话ID.isEmpty() ? "Android Agent" : "当前任务";
        }
        toolbar.setTitle(truncate(标题, 24));
        toolbar.setContentDescription("会话 " + 标题
                + "，切换项目 " + 当前项目名称());
    }

    int dp(float value) {
        return UiStyle.dp(this, value);
    }

    private void 隐藏输入法() {
        InputMethodManager 输入法 = (InputMethodManager)
                getSystemService(INPUT_METHOD_SERVICE);
        if (输入法 != null && input != null) {
            输入法.hideSoftInputFromWindow(input.getWindowToken(), 0);
        }
    }

    private void 折叠本轮过程() {
        int 起 = chat.turnStartIndex;
        chat.turnStartIndex = -1;
        if (起 < 0 || 起 >= messages.size()) {
            return;
        }
        int 末 = messages.size() - 1;
        int 最后助手 = -1;
        for (int 索引 = 起; 索引 <= 末; 索引++) {
            if (messages.get(索引).role == Message.ASSISTANT) {
                最后助手 = 索引;
            }
        }
        List<Integer> 过程 = new ArrayList<>();
        for (int 索引 = 起; 索引 <= 末; 索引++) {
            int 角色 = messages.get(索引).role;
            if (角色 == Message.REASONING || 角色 == Message.TOOL ||
                    角色 == Message.TOOL_OUTPUT || 角色 == Message.DIFF ||
                    (角色 == Message.ASSISTANT && 索引 != 最后助手)) {
                过程.add(索引);
            }
        }
        if (过程.isEmpty()) {
            return;
        }
        List<Message> 过程消息 = new ArrayList<>();
        for (int 索引 : 过程) {
            过程消息.add(messages.get(索引));
        }
        Message 摘要 = Message.process(统计过程步数(过程消息),
                统计过程耗时(过程消息));
        for (int 索引 : 过程) {
            messages.get(索引).processHidden = true;
            摘要.过程索引.add(索引 + 1);
        }
        messages.add(起, 摘要);
        adapter.replace(messages);
        跟随底部 = true;
        scrollToBottom();
    }

    /** 工作过程时间线按可见行计步：思考、每次工具调用、非最终回复和差异各算一步。 */
    private static int 统计过程步数(List<Message> 过程) {
        int 工具数量 = 0;
        int 输出数量 = 0;
        for (Message 消息 : 过程) {
            if (消息.role == Message.TOOL) {
                工具数量++;
            } else if (消息.role == Message.TOOL_OUTPUT) {
                输出数量++;
            }
        }
        int 已配对输出 = Math.min(工具数量, 输出数量);
        int 输出序号 = 0;
        int 步数 = 0;
        for (Message 消息 : 过程) {
            if (消息.role == Message.REASONING) {
                if (!TextUtils.isEmpty(消息.content)) {
                    步数++;
                }
            } else if (消息.role == Message.TOOL) {
                步数++;
            } else if (消息.role == Message.TOOL_OUTPUT) {
                boolean 已配对 = 输出序号++ < 已配对输出;
                if (!已配对 && !TextUtils.isEmpty(消息.content)) {
                    步数++;
                }
            } else if (消息.role == Message.ASSISTANT) {
                if (!TextUtils.isEmpty(消息.content)) {
                    步数++;
                }
            } else if (消息.role == Message.DIFF) {
                步数++;
            }
        }
        return 步数;
    }

    /** 工作过程可见行的卡片耗时之和；所有行加起来就是摘要里的总耗时。 */
    private static long 统计过程耗时(List<Message> 过程) {
        int 工具数量 = 0;
        int 输出数量 = 0;
        for (Message 消息 : 过程) {
            if (消息.role == Message.TOOL) {
                工具数量++;
            } else if (消息.role == Message.TOOL_OUTPUT) {
                输出数量++;
            }
        }
        int 已配对输出 = Math.min(工具数量, 输出数量);
        int 输出序号 = 0;
        long 总耗时 = 0;
        for (Message 消息 : 过程) {
            boolean 可见;
            if (消息.role == Message.REASONING ||
                    消息.role == Message.ASSISTANT) {
                可见 = !TextUtils.isEmpty(消息.content);
            } else if (消息.role == Message.TOOL) {
                可见 = true;
            } else if (消息.role == Message.TOOL_OUTPUT) {
                可见 = 输出序号++ >= 已配对输出 &&
                        !TextUtils.isEmpty(消息.content);
            } else {
                可见 = 消息.role == Message.DIFF;
            }
            if (可见 && 消息.durationMs > 0) {
                总耗时 += 消息.durationMs;
            }
        }
        return 总耗时;
    }

    private void 折叠历史过程() {
        if (messages.isEmpty()) {
            return;
        }
        List<Message> 结果 = new ArrayList<>();
        int 索引 = 0;
        while (索引 < messages.size()) {
            Message 当前 = messages.get(索引);
            结果.add(当前);
            索引++;
            if (当前.role != Message.USER) {
                continue;
            }
            int 段末 = 索引;
            while (段末 < messages.size() &&
                    messages.get(段末).role != Message.USER) {
                段末++;
            }
            int 最后助手 = -1;
            for (int 项 = 索引; 项 < 段末; 项++) {
                if (messages.get(项).role == Message.ASSISTANT) {
                    最后助手 = 项;
                }
            }
            List<Message> 过程 = new ArrayList<>();
            List<Message> 保留 = new ArrayList<>();
            for (int 项 = 索引; 项 < 段末; 项++) {
                Message 消息 = messages.get(项);
                boolean 是过程 = 消息.role == Message.REASONING ||
                        消息.role == Message.TOOL ||
                        消息.role == Message.TOOL_OUTPUT ||
                        消息.role == Message.DIFF ||
                        (消息.role == Message.ASSISTANT && 项 != 最后助手);
                if (是过程) {
                    过程.add(消息);
                } else {
                    保留.add(消息);
                }
            }
            if (过程.isEmpty()) {
                结果.addAll(保留);
            } else {
                结果.add(Message.process(统计过程步数(过程),
                        统计过程耗时(过程)));
                for (Message 消息 : 过程) {
                    消息.processHidden = true;
                    结果.add(消息);
                }
                结果.addAll(保留);
            }
            索引 = 段末;
        }
        messages.clear();
        messages.addAll(结果);
        for (int 项 = 0; 项 < messages.size(); 项++) {
            Message 消息 = messages.get(项);
            if (消息.role != Message.PROCESS) {
                continue;
            }
            消息.过程索引.clear();
            for (int 子项 = 项 + 1; 子项 < messages.size() &&
                    messages.get(子项).processHidden; 子项++) {
                消息.过程索引.add(子项);
            }
        }
    }

    private void 收起推理消息() {
        for (int 索引 = 0; 索引 < messages.size(); 索引++) {
            Message 消息 = messages.get(索引);
            if (消息.role == Message.REASONING && 消息.expanded) {
                消息.expanded = false;
                adapter.update(索引);
            }
        }
    }

    private void 更新状态(String 基础) {
        当前状态 = 基础;
        String 显示 = 基础;
        if (running && chat.tokensPerSecond > 0.0) {
            显示 += String.format(Locale.US, " · %.1f tok/s", chat.tokensPerSecond);
        }
        adapter.setStatus(显示);
    }

    private void applyResponsiveMetrics() {
        if (recycler == null || composer == null || usageRing == null ||
                sendButton == null) {
            return;
        }
        int widthDp = getResources().getConfiguration().screenWidthDp;
        int 最大内容宽度 = 840;
        int 边距 = 16;
        if (widthDp > 最大内容宽度) {
            边距 += (widthDp - 最大内容宽度) / 2;
        }
        int 聊天边距 = dp(边距);
        int 输入边距 = Math.max(dp(10), dp(边距 - 2));
        recycler.setPadding(聊天边距, dp(12), 聊天边距, dp(24));
        composer.setPadding(输入边距, dp(8), 输入边距, dp(8));

        int 环尺寸 = widthDp < 360 ? 24 : (widthDp < 400 ? 26 : 28);
        ViewGroup.LayoutParams 环参数 = usageRing.getLayoutParams();
        if (环参数 != null) {
            环参数.width = dp(环尺寸);
            环参数.height = dp(环尺寸);
            usageRing.setLayoutParams(环参数);
        }
        usageRing.setCompact(widthDp < 400);

        int 发送尺寸 = widthDp < 360 ? 40 : 44;
        ViewGroup.LayoutParams 发送参数 = sendButton.getLayoutParams();
        if (发送参数 != null) {
            发送参数.width = dp(发送尺寸);
            发送参数.height = dp(发送尺寸);
            sendButton.setLayoutParams(发送参数);
        }
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        applyResponsiveMetrics();
        updateChips();
    }

    @Override
    public void onBackPressed() {
        if (BrowserControl.处理返回键()) {
            return;
        }
        super.onBackPressed();
    }

    /** tools.browser 的 WebView 面板挂在聊天浮层上，不再启动全屏 Activity。 */
    public void 显示浏览器面板(View 面板) {
        if (浮层槽 == null || 面板 == null) {
            return;
        }
        int 上限 = (int)(getResources().getDisplayMetrics().heightPixels * 0.72f);
        int 高度 = 浮层槽.getHeight() > 0
                ? (int)(浮层槽.getHeight() * 0.62f)
                : (int)(getResources().getDisplayMetrics().heightPixels * 0.56f);
        if (浮层槽.getHeight() > 0) {
            上限 = Math.max(dp(280), 浮层槽.getHeight() - dp(72));
        }
        高度 = Math.max(dp(300), Math.min(高度, 上限));
        FrameLayout.LayoutParams 参数 = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 高度, Gravity.BOTTOM);
        参数.setMargins(dp(6), dp(6), dp(6), dp(6));
        浮层槽.addView(面板, 参数);
    }

    /** 浏览器收起后，在聊天浮层上留一个“继续浏览”入口。 */
    public void 显示浏览器恢复入口(View.OnClickListener 点击) {
        if (浮层槽 == null) {
            return;
        }
        隐藏浏览器恢复入口();
        TextView 入口 = new TextView(this);
        入口.setText("继续浏览");
        入口.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        入口.setTextColor(Color.rgb(24, 24, 27));
        入口.setGravity(Gravity.CENTER);
        入口.setPadding(dp(14), 0, dp(14), 0);
        android.graphics.drawable.GradientDrawable 背景 =
                new android.graphics.drawable.GradientDrawable();
        背景.setColor(Color.rgb(134, 239, 172));
        背景.setCornerRadius(dp(18));
        入口.setBackground(背景);
        入口.setElevation(dp(4));
        入口.setOnClickListener(点击);
        FrameLayout.LayoutParams 参数 = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(36),
                Gravity.BOTTOM | Gravity.END);
        参数.setMargins(0, 0, dp(16), dp(92));
        浮层槽.addView(入口, 参数);
        浏览器恢复入口 = 入口;
    }

    public void 隐藏浏览器恢复入口() {
        if (浏览器恢复入口 == null) {
            return;
        }
        if (浮层槽 != null) {
            浮层槽.removeView(浏览器恢复入口);
        }
        浏览器恢复入口 = null;
    }

    private void 创建界面槽() {
        顶部槽 = new FrameLayout(this);
        内容槽 = new FrameLayout(this);
        底部槽 = new FrameLayout(this);
        浮层槽 = new FrameLayout(this);

        LinearLayout 列 = new LinearLayout(this);
        列.setOrientation(LinearLayout.VERTICAL);
        列.addView(顶部槽, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        列.addView(内容槽, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        列.addView(底部槽, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        FrameLayout 根 = new FrameLayout(this);
        根.setBackgroundResource(R.drawable.bg_app);
        根.addView(列, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        根.addView(浮层槽, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        setContentView(根);
        界面宿主 = new AndroidUiHost.Host(this, 顶部槽, 内容槽, 底部槽,
                                          浮层槽);

        WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
        ViewCompat.setOnApplyWindowInsetsListener(根, (view, insets) -> {
            Insets bars = insets.getInsets(WindowInsetsCompat.Type.systemBars());
            Insets ime = insets.getInsets(WindowInsetsCompat.Type.ime());
            view.setPadding(bars.left, bars.top, bars.right,
                    Math.max(bars.bottom, ime.bottom));
            view.post(() -> {
                if (adapter != null && recycler != null) {
                    scrollToBottom();
                }
                if (浮层槽 != null) {
                    BrowserControl.适配面板(浮层槽.getHeight());
                }
            });
            return insets;
        });
    }

    private void 挂载界面插件() {
        AndroidUiHost.mount(this, 界面宿主);
        if (adapter == null) {
            adapter = new MessageAdapter(this);
        }
        刷新界面动作可见性();
        if (toolbar == null && recycler == null && composer == null) {
            显示界面插件恢复入口();
        }
    }

    private void 刷新界面动作可见性() {
        if (toolbar == null) {
            return;
        }
        toolbar.getMenu().findItem(R.id.action_sessions).setVisible(
                AndroidUiHost.has("ui.android.sessions"));
        toolbar.getMenu().findItem(R.id.action_jobs).setVisible(
                AndroidUiHost.has("ui.android.jobs"));
        toolbar.getMenu().findItem(R.id.action_trace).setVisible(
                AndroidUiHost.has("ui.android.trace"));
        toolbar.getMenu().findItem(R.id.action_sense).setVisible(
                AndroidUiHost.has("ui.android.sense"));
        toolbar.getMenu().findItem(R.id.action_new_chat).setVisible(
                AndroidUiHost.has("ui.android.chat") ||
                AndroidUiHost.has("ui.android.composer"));
    }

    private void 显示界面插件恢复入口() {
        LinearLayout 恢复 = new LinearLayout(this);
        恢复.setOrientation(LinearLayout.VERTICAL);
        恢复.setGravity(Gravity.CENTER);
        恢复.setPadding(dp(24), dp(24), dp(24), dp(24));
        TextView 提示 = new TextView(this);
        提示.setText("界面插件不可用。\n可以打开设置重新启用 UI 插件后重启。");
        提示.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        提示.setGravity(Gravity.CENTER);
        提示.setTextColor(MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE));
        恢复.addView(提示);
        MaterialButton 设置 = new MaterialButton(this);
        设置.setText("打开设置");
        设置.setAllCaps(false);
        设置.setOnClickListener(v -> startActivity(
                new Intent(this, NativeSettingsActivity.class)));
        恢复.addView(设置);
        顶部槽.addView(恢复, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    Chip chip(int background, int textColor) {
        Chip chip = new Chip(this);
        chip.setCheckable(false);
        chip.setClickable(true);
        chip.setFocusable(true);
        chip.setEnsureMinTouchTargetSize(false);
        chip.setChipMinHeight(dp(36));
        chip.setChipCornerRadius(dp(18));
        chip.setChipStrokeWidth(0);
        chip.setChipBackgroundColor(
                android.content.res.ColorStateList.valueOf(background));
        chip.setTextColor(textColor);
        chip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        chip.setPadding(dp(12), 0, dp(12), 0);
        chip.setRippleColor(android.content.res.ColorStateList.valueOf(0x33FFFFFF));
        return chip;
    }

    private void loadHistory() {
        loadHistory(false);
    }

    private void loadHistory(boolean 保留文件差异) {
        if (adapter == null || recycler == null || running ||
                isFinishing() || isDestroyed()) {
            return;
        }
        final int 代 = ++历史加载代;
        /* nativeBusy/nativeHistory 是同步 IPC（最长 2s/30s），不能放在主线程。 */
        命令执行器.execute(() -> {
            boolean 忙 = AgentBridge.nativeBusy();
            String json = 忙 ? null : AgentBridge.nativeHistory();
            /* 会话信息可能还没异步回到主线程，和 history 一起取出。 */
            String 会话JSON = 忙 ? null : AgentBridge.nativeCurrentSession();
            main.post(() -> {
                if (代 != 历史加载代 || isFinishing() || isDestroyed()) {
                    return;
                }
                if (忙) {
                    待完成后刷新 = true;
                    setRunning(true);
                    return;
                }
                if (会话JSON != null) {
                    try {
                        JSONObject 会话对象 = new JSONObject(会话JSON);
                        String id = 会话对象.optString("id", "");
                        if (!id.isEmpty()) {
                            当前会话ID = id;
                        }
                        当前会话标题 = UiModels.单行标题(
                                会话对象.optString("title", ""));
                    } catch (JSONException ignored) {
                    }
                }
                应用历史(json, 保留文件差异);
            });
        });
    }

    private void 应用历史(String json, boolean 保留文件差异) {
        if (adapter == null || recycler == null) {
            return;
        }
        /* 历史 JSONL 不保存 diff 卡片，重建会话时保留已上屏的卡片。 */
        忽略事件 = false;
        草稿会话 = false;
        草稿占位索引 = -1;
        续写错误索引 = -1;
        更新会话标题();
        List<Message> 已有差异 = new ArrayList<>();
        if (保留文件差异) {
            for (Message 消息 : messages) {
                if (消息.role == Message.DIFF) {
                    消息.processHidden = false;
                    消息.过程展开 = false;
                    消息.过程索引.clear();
                    已有差异.add(消息);
                }
            }
        }
        messages.clear();
        if (继续生成按钮 != null) {
            继续生成按钮.setVisibility(View.GONE);
        }        附件列表.clear();
        刷新附件栏();
        if (json != null) {
            try {
                JSONArray array = new JSONObject(json).optJSONArray("messages");
                if (array != null) {
                    /* 每轮结束（下一条 user 之前）补一张“本轮修改”摘要。
                     * JSONL 里只存 role=diff，摘要本身是派生界面数据。 */
                    Map<String, int[]> 历史回合变更 = new LinkedHashMap<>();
                    Map<String, StringBuilder> 历史回合差异 =
                            new LinkedHashMap<>();
                    for (int i = 0; i < array.length(); i++) {
                        JSONObject item = array.optJSONObject(i);
                        if (item == null) continue;
                        int 本项起点 = messages.size();
                        String role = item.optString("role");
                        String content = item.optString("content", "");
                        String reasoning = item.optString("reasoning", "");
                        if ("user".equals(role) &&
                                (继续文本.equals(content) ||
                                 继续标记.equals(content) ||
                                 content.startsWith(截图标记) ||
                                 content.startsWith(音频标记))) {
                            continue;
                        }
                        if ("user".equals(role)) {
                            追加历史文件摘要(messages, 历史回合变更,
                                    历史回合差异);
                            历史回合变更.clear();
                            历史回合差异.clear();
                        }
                        if ("diff".equals(role)) {
                            String 差异 = item.optString("diff", "");
                            if (!差异.isEmpty()) {
                                String 路径 = item.optString("path", "");
                                messages.add(Message.diff(
                                        路径, 差异,
                                        item.optBoolean("created"),
                                        item.optBoolean("deleted")));
                                int[] 计数 = 历史回合变更.get(路径);
                                if (计数 == null) {
                                    计数 = new int[2];
                                    历史回合变更.put(路径, 计数);
                                }
                                int[] 增量 = 统计差异(差异);
                                计数[0] += 增量[0];
                                计数[1] += 增量[1];
                                StringBuilder 历史 = 历史回合差异.get(路径);
                                if (历史 == null) {
                                    历史 = new StringBuilder();
                                    历史回合差异.put(路径, 历史);
                                }
                                if (历史.length() > 0) {
                                    历史.append('\n');
                                }
                                历史.append(差异);
                            }
                            continue;
                        }
                        if ("user".equals(role)) {
                            List<Message.Attachment> 附件列表 =
                                    new ArrayList<>();
                            JSONArray 附件 = item.optJSONArray("attachments");
                            if (附件 != null) {
                                for (int j = 0; j < 附件.length(); j++) {
                                    JSONObject 项 = 附件.optJSONObject(j);
                                    if (项 == null) continue;
                                    String 路径 = 项.optString("path", "");
                                    附件列表.add(new Message.Attachment(
                                            路径,
                                            项.optString("mime", ""), null));
                                }
                            }
                            if (!content.isEmpty() || !附件列表.isEmpty()) {
                                messages.add(Message.user(
                                        content.isEmpty() ? "（附件）" : content,
                                        附件列表));
                            }
                        } else if ("assistant".equals(role)) {
                            Message 用量载体 = null;
                            Message 推理载体 = null;
                            Message 助手载体 = null;
                            if (!reasoning.isEmpty()) {
                                Message 消息 = Message.reasoning(reasoning);
                                messages.add(消息);
                                用量载体 = 消息;
                                推理载体 = 消息;
                            }
                            JSONArray calls = item.optJSONArray("tool_calls");
                            if (calls != null) {
                                for (int j = 0; j < calls.length(); j++) {
                                    JSONObject call = calls.optJSONObject(j);
                                    if (call != null) {
                                        Message 消息 = Message.tool(
                                                call.optString("name", "工具"),
                                                call.optString("args", "{}"));
                                        messages.add(消息);
                                        用量载体 = 消息;
                                    }
                                }
                            }
                            if (!content.isEmpty()) {
                                Message 消息 = Message.assistant(content);
                                messages.add(消息);
                                用量载体 = 消息;
                                助手载体 = 消息;
                            }
                            JSONObject 用量对象 = item.optJSONObject("usage");
                            if (用量载体 != null && 用量对象 != null) {
                                用量载体.usage = 解析用量(用量对象);
                            }
                            long 卡片耗时 = 0;
                            if (用量对象 != null) {
                                卡片耗时 = 用量对象.optLong("prepare_ms", 0) +
                                        用量对象.optLong("total_ms", 0);
                                if (卡片耗时 <= 0) {
                                    卡片耗时 =
                                            用量对象.optLong("transmit_ms", 0) +
                                            用量对象.optLong("first_token_ms", 0) +
                                            用量对象.optLong("generation_ms", 0);
                                }
                            }
                            if (卡片耗时 > 0) {
                                if (推理载体 != null) {
                                    推理载体.durationMs = 卡片耗时;
                                } else if (助手载体 != null) {
                                    助手载体.durationMs = 卡片耗时;
                                }
                            }
                        } else if ("tool".equals(role)) {
                            /* 工具结果由轨迹重建按 tool_call_id 配对。 */
                            if (!content.isEmpty() ||
                                    item.optBoolean("tool_error", false)) {
                                Message 输出 = Message.toolOutput(content,
                                        item.optBoolean("tool_error", false));
                                输出.durationMs = item.optLong("tool_ms", -1);
                                messages.add(输出);
                            }
                        }
                        JSONObject 回合状态 = item.optJSONObject("turn_state");
                        if (回合状态 != null && messages.size() > 本项起点) {
                            Message 载体 = messages.get(messages.size() - 1);
                            载体.hasTurnState = true;
                            载体.canContinue =
                                    回合状态.optBoolean("can_continue", false);
                            载体.autoRetryable =
                                    回合状态.optBoolean("retryable", false);
                            载体.turnError =
                                    回合状态.optString("error", "");
                        }
                    }
                    /* 最后一轮如果正是刚结束、摘要还要由 live 事件生成的回合，
                     * 这里不要重复补卡；重开会话时才需要恢复它。 */
                    if (!待生成文件摘要 && !running &&
                            chat.turnStartIndex < 0) {
                        追加历史文件摘要(messages, 历史回合变更,
                                历史回合差异);
                    }
                    /* 历史工具调用与结果按顺序配对，把 tool_ms 补到工具行上，
                     * 工作过程时间线才能在重开会话后继续显示每步耗时。 */
                    List<Message> 工具行 = new ArrayList<>();
                    List<Message> 输出行 = new ArrayList<>();
                    for (Message 消息 : messages) {
                        if (消息.role == Message.TOOL) {
                            工具行.add(消息);
                        } else if (消息.role == Message.TOOL_OUTPUT) {
                            输出行.add(消息);
                        }
                    }
                    int 配对数 = Math.min(工具行.size(), 输出行.size());
                    for (int 项 = 0; 项 < 配对数; 项++) {
                        long 工具耗时 = 输出行.get(项).durationMs;
                        if (工具耗时 >= 0) {
                            工具行.get(项).durationMs = 工具耗时;
                        }
                    }
                    重建轨迹(array);
                } else {
                    清空轨迹();
                }
            } catch (JSONException ignored) {
                清空轨迹();
            }
        } else {
            清空轨迹();
        }
        更新轨迹面板();
        boolean 历史可继续 = false;
        String 上一条错误 = "";
        List<Message> 重建消息 = new ArrayList<>();
        for (Message 消息 : messages) {
            重建消息.add(消息);
            if (消息.role == Message.USER) {
                /* 新回合默认保留继续入口；turn_state 落盘后以它为准。 */
                历史可继续 = true;
            }
            if (!消息.hasTurnState) {
                continue;
            }
            /* can_continue 由 agent 维护：模型自然收尾为 false，截断/错误/
             * 停止为 true；旧数据迁移后统一按这个标志判断。 */
            历史可继续 = 消息.canContinue;
            String 错误 = 消息.turnError == null ? "" : 消息.turnError;
            if (!错误.isEmpty() && !错误.equals(上一条错误)) {
                /* 每个回合的错误保留在原来的位置，不能只保留最后一条：
                 * 否则重启后较早的 HTTP/TLS 错误会被后面的恢复提示覆盖。 */
                重建消息.add(Message.error(错误));
                上一条错误 = 错误;
            }
        }
        messages.clear();
        messages.addAll(重建消息);
        if (继续生成按钮 != null) {
            继续生成按钮.setVisibility(历史可继续
                    ? View.VISIBLE : View.GONE);
        }
        if (messages.isEmpty()) {
            messages.add(Message.assistant(
                    "工作区已经准备好。直接描述任务即可；文件修改和 Shell 命令会先请求授权。"));
        }
        /* 先插入错误消息，再折叠过程；否则 PROCESS 的 过程索引 会因插入
         * 错误消息而整体错位，表现为点不开/滚动后过程消失。 */
        折叠历史过程();
        adapter.replace(messages);
        for (Message 差异 : 已有差异) {
            messages.add(差异);
            adapter.add(差异);
        }
        待滚动 = !已有差异.isEmpty();
        跟随底部 = true;
        scrollToBottom();
    }

    private void 清空轨迹() {
        轨迹项.clear();
        轨迹待配对工具.clear();
        轨迹当前模型 = null;
        轨迹模型序号 = 0;
        轨迹回合序号 = 0;
        轨迹需要刷新 = true;
    }

    private void 重建轨迹(JSONArray array) {
        清空轨迹();
        if (array == null) {
            return;
        }
        for (int 索引 = 0; 索引 < array.length(); 索引++) {
            JSONObject item = array.optJSONObject(索引);
            if (item == null) continue;
            String role = item.optString("role", "");
            String content = item.optString("content", "");
            if ("user".equals(role)) {
                if (继续文本.equals(content) ||
                        继续标记.equals(content) ||
                        content.startsWith(截图标记) ||
                        content.startsWith(音频标记)) {
                    continue;
                }
                轨迹回合序号++;
                TraceEntry 回合项 = TraceEntry.turn(轨迹回合序号,
                        content.isEmpty() ? "（附件）" : content);
                JSONArray 历史附件 = item.optJSONArray("attachments");
                if (历史附件 != null) {
                    for (int 附件索引 = 0; 附件索引 < 历史附件.length();
                         附件索引++) {
                        JSONObject 附件项 =
                                历史附件.optJSONObject(附件索引);
                        if (附件项 == null) {
                            continue;
                        }
                        回合项.添加附件(附件项.optString("path", ""),
                                附件项.optString("mime", ""),
                                附件项.optString("name", ""));
                    }
                }
                轨迹项.add(回合项);
            } else if ("assistant".equals(role)) {
                轨迹模型序号++;
                TraceEntry model = TraceEntry.model(轨迹模型序号, 0,
                        轨迹回合序号);
                model.content = content;
                model.reasoning = item.optString("reasoning", "");
                model.pending = false;
                应用轨迹用量(model, item.optJSONObject("usage"));
                轨迹项.add(model);
                JSONArray calls = item.optJSONArray("tool_calls");
                if (calls != null) {
                    for (int 调用 = 0; 调用 < calls.length(); 调用++) {
                        JSONObject call = calls.optJSONObject(调用);
                        if (call == null) continue;
                        String 调用标识 = call.optString("id", "");
                        String 工具名 = call.optString("name", "工具");
                        String 工具参数 = call.optString("args", "{}");
                        model.添加工具调用(调用标识, 工具名, 工具参数);
                        TraceEntry tool = TraceEntry.tool(0, 调用标识,
                                工具名, 工具参数);
                        轨迹项.add(tool);
                        轨迹待配对工具.add(tool);
                    }
                }
            } else if ("tool".equals(role)) {
                完成轨迹工具(item.optString("tool_call_id", ""), content,
                        item.optBoolean("tool_error", false),
                        item.optLong("tool_ms", -1));
            }
        }
        标记未完成轨迹工具("（未返回结果）");
        轨迹需要刷新 = true;
    }

    private void 应用轨迹用量(TraceEntry entry, JSONObject usage) {
        if (entry == null || usage == null) {
            return;
        }
        entry.usageJson = usage.toString();
        entry.inputTokens = usage.optLong("input", 0);
        entry.outputTokens = usage.optLong("output", 0);
        entry.cacheRead = usage.optLong("cache_read", 0);
        entry.cacheWrite = usage.optLong("cache_write", 0);
        entry.cacheRate = usage.optDouble("cache_rate", 0);
        entry.cacheValid = usage.optBoolean("cache_valid", false);
        entry.firstTokenMs = usage.optLong("first_token_ms", 0);
        entry.prepareMs = usage.optLong("prepare_ms", 0);
        entry.transmitMs = usage.optLong("transmit_ms", 0);
        entry.generationMs = usage.optLong("generation_ms", 0);
        entry.totalMs = usage.optLong("total_ms", 0);
        entry.metricsValid = usage.optBoolean("valid", true) &&
                (entry.firstTokenMs > 0 || entry.prepareMs > 0 ||
                        entry.transmitMs > 0 ||
                        entry.generationMs > 0 ||
                        entry.totalMs > 0 || entry.inputTokens > 0 ||
                        entry.outputTokens > 0);
        entry.pending = false;
    }

    /* 后台结果可能在 UI 重建后才到达；没有 tool_start 卡片时补一张，
     * 否则轨迹里只看得到错误文字、看不到工具卡片。 */
    private void 确保轨迹工具(int step, String callId, String name,
                               String args) {
        if (callId == null || callId.isEmpty() || name == null ||
                name.isEmpty()) {
            return;
        }
        for (TraceEntry entry : 轨迹项) {
            if (entry.type == TraceEntry.TOOL && callId.equals(entry.callId)) {
                return;
            }
        }
        for (TraceEntry entry : 轨迹待配对工具) {
            if (callId.equals(entry.callId)) {
                return;
            }
        }
        TraceEntry 工具轨迹 = TraceEntry.tool(step, callId, name, args);
        工具轨迹.pending = false;
        轨迹项.add(工具轨迹);
    }

    private void 完成轨迹工具(String callId, String result, boolean error,
                               long durationMs) {        TraceEntry target = null;
        if (callId != null && !callId.isEmpty()) {
            for (TraceEntry entry : 轨迹待配对工具) {
                if (callId.equals(entry.callId)) {
                    target = entry;
                    break;
                }
            }
            /* 后台工具可能在 done 时已被标成“未返回结果”，结果晚到时
             * 仍要回到原卡片，而不是新建一张或直接丢掉。 */
            if (target == null) {
                for (TraceEntry entry : 轨迹项) {
                    if (entry.type == TraceEntry.TOOL &&
                            callId.equals(entry.callId)) {
                        target = entry;
                        break;
                    }
                }
            }
        }
        if (target == null && !轨迹待配对工具.isEmpty()) {
            target = 轨迹待配对工具.get(0);
        }
        if (target == null) {
            return;
        }
        target.result = result == null ? "" : result;
        target.error = error;
        target.durationMs = durationMs;
        target.pending = false;
        轨迹待配对工具.remove(target);
    }

    private void 标记未完成轨迹工具(String 文本) {
        for (TraceEntry entry : 轨迹待配对工具) {
            entry.pending = false;
            entry.error = true;
            if (entry.result.isEmpty()) {
                entry.result = 文本;
            }
        }
        轨迹待配对工具.clear();
    }

    private TraceEntry 开始轨迹模型(int step) {
        if (轨迹当前模型 != null) {
            轨迹当前模型.pending = false;
        }
        轨迹模型序号++;
        TraceEntry model = TraceEntry.model(轨迹模型序号, step,
                轨迹回合序号);
        model.pending = true;
        轨迹项.add(model);
        轨迹当前模型 = model;
        轨迹需要刷新 = true;
        return model;
    }

    private TraceEntry 当前或最近轨迹模型() {
        if (轨迹当前模型 != null) {
            return 轨迹当前模型;
        }
        for (int 索引 = 轨迹项.size() - 1; 索引 >= 0; 索引--) {
            TraceEntry entry = 轨迹项.get(索引);
            if (entry.type == TraceEntry.MODEL) {
                return entry;
            }
        }
        return 开始轨迹模型(-1);
    }

    private void 追加轨迹校验(int step) {
        if (轨迹当前模型 == null) {
            开始轨迹模型(step);
            return;
        }
        if (step < 0 || 轨迹当前模型.step == step) {
            return;
        }
        if (轨迹当前模型.step < 0) {
            轨迹当前模型.step = step;
            return;
        }
        for (int 索引 = 轨迹项.size() - 1; 索引 >= 0; 索引--) {
            TraceEntry entry = 轨迹项.get(索引);
            if (entry.type == TraceEntry.MODEL &&
                    entry.turn == 轨迹回合序号 && entry.step == step) {
                轨迹当前模型 = entry;
                轨迹需要刷新 = true;
                return;
            }
        }
        开始轨迹模型(step);
    }

    private void 截断轨迹最后一轮() {
        int 起点 = -1;
        for (int 索引 = 轨迹项.size() - 1; 索引 >= 0; 索引--) {
            if (轨迹项.get(索引).type == TraceEntry.TURN) {
                起点 = 索引;
                break;
            }
        }
        if (起点 >= 0 && 起点 < 轨迹项.size()) {
            轨迹项.subList(起点, 轨迹项.size()).clear();
        }
        轨迹待配对工具.clear();
        轨迹当前模型 = null;
        轨迹回合序号 = 0;
        轨迹模型序号 = 0;
        for (TraceEntry entry : 轨迹项) {
            if (entry.type == TraceEntry.TURN) 轨迹回合序号++;
            if (entry.type == TraceEntry.MODEL) 轨迹模型序号++;
        }
        轨迹需要刷新 = true;
    }

    private void 刷新轨迹面板() {
        轨迹需要刷新 = true;
        更新轨迹面板();
    }

    private void 更新轨迹面板() {
        if (!轨迹需要刷新) {
            return;
        }
        轨迹需要刷新 = false;
        if (轨迹面板 != null && 轨迹面板.isShowing()) {
            轨迹面板.refresh();
        }
    }

    /** 附件预览只允许当前工作区内的 canonical 路径，绝对路径/`..` 不能
     * 借预览读取 App 私有文件。 */
    File 解析附件文件(String path) {
        if (path == null || path.isEmpty()) {
            return null;
        }
        try {
            File 根 = new File(当前项目路径()).getCanonicalFile();
            File 候选 = new File(path);
            if (!候选.isAbsolute()) {
                候选 = new File(根, path);
            }
            File 规范 = 候选.getCanonicalFile();
            String 根路径 = 根.getPath();
            String 规范路径 = 规范.getPath();
            if (规范路径.equals(根路径) ||
                    规范路径.startsWith(根路径 + File.separator)) {
                return 规范.isFile() ? 规范 : null;
            }
        } catch (IOException ignored) {
        }
        return null;
    }

    void showAttachmentPreview(String path, String mime, String name) {
        if (!AndroidUiHost.has("ui.android.attachment_preview")) {
            Toast.makeText(this, "附件预览插件未启用", Toast.LENGTH_SHORT).show();
            return;
        }
        File 文件 = 解析附件文件(path);
        if (文件 == null) {
            Toast.makeText(this, "附件不在当前工作区内", Toast.LENGTH_SHORT).show();
            return;
        }
        AttachmentPreview.显示(this, 文件, mime, name);
    }

    private void showJobs() {
        if (后台任务面板 != null && 后台任务面板.isShowing()) {
            return;
        }
        后台任务面板 = new JobsSheet(this);
        后台任务面板.show();
    }

    private void showTrace() {
        if (轨迹面板 != null) {
            轨迹面板.dismiss();
        }
        String 标题 = 当前会话标题 == null ? "" : 当前会话标题.trim();
        if (标题.isEmpty()) {
            标题 = "当前任务";
        }
        轨迹面板 = new TraceSheet(this, 轨迹项,
                标题 + "  ·  " + 当前项目名称(),
                this::showAttachmentPreview);
        轨迹面板.show();
    }

    String 首令牌平均文本() {
        long 合计 = 0;
        long 最近 = 0;
        long 最近准备 = 0;
        long 最近传输 = 0;
        long 最近总时长 = 0;
        int 次数 = 0;
        for (TraceEntry entry : 轨迹项) {
            if (entry.type == TraceEntry.MODEL && entry.hasMetrics() &&
                    entry.firstTokenMs > 0) {
                合计 += entry.firstTokenMs;
                最近 = entry.firstTokenMs;
                次数++;
            }
            if (entry.type == TraceEntry.MODEL && entry.hasMetrics() &&
                    entry.prepareMs > 0) {
                最近准备 = entry.prepareMs;
            }
            if (entry.type == TraceEntry.MODEL && entry.hasMetrics() &&
                    entry.transmitMs > 0) {
                最近传输 = entry.transmitMs;
            }
            if (entry.type == TraceEntry.MODEL && entry.hasMetrics() &&
                    entry.totalMs > 0) {
                最近总时长 = entry.totalMs;
            }
        }
        if (次数 == 0) {
            return "首 Token 平均：未知（尚无计时数据）";
        }
        return String.format(Locale.US,
                "首 Token 平均：%s（共 %d 次 · 最近 %s · 准备 %s · 传输 %s · 总时长 %s）",
                TraceEntry.formatDuration(合计 / 次数), 次数,
                TraceEntry.formatDuration(最近),
                TraceEntry.formatDuration(最近准备),
                TraceEntry.formatDuration(最近传输),
                TraceEntry.formatDuration(最近总时长));
    }

    boolean 输入有内容() {
        if (!附件列表.isEmpty()) {
            return true;
        }
        return input != null && input.getText() != null &&
                input.getText().toString().trim().length() > 0;
    }

    private JSONArray 当前附件JSON() {
        JSONArray 数组 = new JSONArray();
        for (附件 项 : 附件列表) {
            try {
                JSONObject 条目 = new JSONObject();
                条目.put("path", 项.相对路径);
                条目.put("mime", 项.MIME);
                数组.put(条目);
            } catch (JSONException ignored) {
            }
        }
        return 数组;
    }

    private List<Message.Attachment> 当前消息附件() {
        List<Message.Attachment> 列表 = new ArrayList<>();
        for (附件 项 : 附件列表) {
            列表.add(new Message.Attachment(项.相对路径, 项.MIME, 项.名称));
        }
        return 列表;
    }

    void 更新发送按钮状态() {
        if (sendButton == null) {
            return;
        }
        boolean 停止 = running && !输入有内容();
        sendButton.setText("");
        sendButton.setIconResource(停止
                ? R.drawable.ic_stop : R.drawable.ic_send);
        sendButton.setIconSize(dp(停止 ? 18 : 21));
        sendButton.setIconPadding(0);
        sendButton.setBackgroundTintList(
                android.content.res.ColorStateList.valueOf(
                        MaterialColors.getColor(this, 停止
                                        ? com.google.android.material.R.attr
                                                .colorError
                                        : com.google.android.material.R.attr
                                                .colorPrimary,
                                Color.WHITE)));
        sendButton.setIconTint(android.content.res.ColorStateList.valueOf(
                MaterialColors.getColor(this,
                        停止 ? com.google.android.material.R.attr.colorOnError
                                : com.google.android.material.R.attr
                                        .colorOnPrimary,
                        Color.BLACK)));
    }

    /** 模型响应中发送消息：等当前步骤完成后，在下一步开始前插入。 */
    private void 发送中插入(String text, boolean 有附件) {
        if (text.startsWith("/")) {
            Toast.makeText(this, "模型响应中不能执行斜杠命令，请先停止",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        if (!同步宿主工作区()) {
            addError("当前项目工作区不可用，请重新选择项目");
            return;
        }
        JSONArray 附件JSON = 当前附件JSON();
        List<Message.Attachment> 消息附件 = 当前消息附件();
        String 附件JSON文本 = 附件JSON.toString();
        try {
            命令执行器.execute(() -> {
                boolean 已接受 = 有附件
                        ? AgentBridge.nativeSendWithAttachments(text, 附件JSON文本)
                        : AgentBridge.nativeSend(text);
                main.post(() -> {
                    if (isFinishing() || isDestroyed()) {
                        return;
                    }
                    处理插入结果(已接受, text, 消息附件, 有附件);
                });
            });
        } catch (RuntimeException e) {
            Toast.makeText(this, "Agent 已关闭，无法插入",
                    Toast.LENGTH_SHORT).show();
        }
    }

    private void 处理插入结果(boolean 已接受, String text,
                             List<Message.Attachment> 消息附件,
                             boolean 有附件) {
        if (!已接受) {
            input.setText(text);
            更新发送按钮状态();
            Toast.makeText(this, "无法插入：当前对话没有运行或待处理消息已满",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        int 索引 = messages.size();
        messages.add(Message.user(text.isEmpty() ? "（附件）" : text,
                消息附件));
        adapter.add(messages.get(索引));
        待插入消息索引.add(索引);
        input.setText("");
        隐藏输入法();
        if (有附件) {
            附件列表.clear();
            刷新附件栏();
        }
        更新状态("已发送 · 当前步骤完成后插入");
        Toast.makeText(this,
                "已发送，当前步骤完成后插入；不会打断正在执行的步骤",
                Toast.LENGTH_SHORT).show();
        scrollToBottom();
    }

    private void 取消插入消息() {
        for (int 索引 : 待插入消息索引) {
            if (索引 < 0 || 索引 >= messages.size()) {
                continue;
            }
            Message 消息 = messages.get(索引);
            if (消息.role == Message.USER &&
                    !消息.content.endsWith("（已停止，未发送）")) {
                消息.content = 消息.content + "（已停止，未发送）";
                if (索引 < adapter.size()) {
                    adapter.update(索引);
                }
            }
        }
        待插入消息索引.clear();
    }

    /** 停止还没收尾时用户又发消息：只入队，等旧回合 done 后原子地开始
     * 新回合。此时不能往消息列表里插用户气泡，否则迟到的旧事件会排到
     * 它后面。 */
    private void 排队停止后发送(String text, boolean 有附件) {
        if (text.isEmpty() && !有附件) {
            return;
        }
        if (!有附件 && text.startsWith("/")) {
            Toast.makeText(this, "正在停止旧回合，稍后再执行命令",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        if (待发送消息 != null) {
            Toast.makeText(this, "已有一条消息在等待停止完成，请稍后再发",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        停止后消息 请求 = new 停止后消息();
        请求.text = text;
        请求.有附件 = 有附件;
        请求.附件 = 当前消息附件();
        请求.附件JSON = 当前附件JSON().toString();
        待发送消息 = 请求;
        input.setText("");
        隐藏输入法();
        if (有附件) {
            附件列表.clear();
            刷新附件栏();
        }
        更新状态("正在停止旧回合，停止完成后自动发送…");
        Toast.makeText(this, "已排队；旧回合停止后自动发送",
                Toast.LENGTH_SHORT).show();
        scrollToBottom();
    }

    private void 启动排队发送() {
        停止后消息 请求 = 待发送消息;
        if (请求 == null || isFinishing() || isDestroyed()) {
            待发送消息 = null;
            return;
        }
        if (!发送前置检查()) {
            /* 排队期间配置或工作区变了：把消息还给输入框，别静默丢弃。 */
            待发送消息 = null;
            input.setText(请求.text);
            更新发送按钮状态();
            更新状态("就绪");
            return;
        }
        待发送消息 = null;
        旧回合未收尾 = false;
        停止等待 = false;
        stopping = false;
        /* 旧回合的迟到事件已经全部处理完，先折叠它的过程，再插入排队
         * 用户消息，保证新回合从干净的消息序列开始。 */
        if (chat.turnStartIndex >= 0) {
            折叠本轮过程();
        }
        待折叠本轮 = false;
        待生成文件摘要 = false;
        摘要代++;
        本轮摘要 = null;
        本轮文件变更.clear();
        本轮差异文本.clear();
        本轮差异序列.clear();
        继续生成按钮.setVisibility(View.GONE);
        int 用户索引 = messages.size();
        messages.add(Message.user(请求.text.isEmpty() ? "（附件）" : 请求.text,
                请求.附件));
        adapter.add(messages.get(用户索引));
        chat.turnStartIndex = messages.size();
        chat.currentAssistant = -1;
        chat.currentReasoning = -1;
        chat.currentTool = -1;
        chat.sawError = false;
        chat.stepHasBody = false;
        chat.tokensPerSecond = 0.0;
        chat.cacheValid = false;
        chat.cacheRate = 0;
        chat.cacheReadTokens = 0;
        chat.cacheWriteTokens = 0;
        当前状态 = "正在思考…";
        事件队列.clear();
        待刷新消息.clear();
        待滚动 = false;
        setRunning(true);
        跟随底部 = true;
        更新状态("正在思考…");
        main.removeCallbacks(等待模型提示);
        main.postDelayed(等待模型提示, 15000);
        try {
            命令执行器.execute(() -> {
                boolean 已启动 = 请求.有附件
                        ? AgentBridge.nativeSendWithAttachments(
                                请求.text, 请求.附件JSON)
                        : AgentBridge.nativeSend(请求.text);
                main.post(() -> {
                    if (isFinishing() || isDestroyed()) {
                        return;
                    }
                    处理发送结果(已启动, 请求.text, 请求.附件, 请求.有附件);
                });
            });
        } catch (RuntimeException e) {
            setRunning(false);
            addError("Agent 已关闭，无法发送");
        }
    }

    /** 所有发送路径的公共前置检查：API Key 与工作区。排队发送（旧回合还没
     * 收尾）原来跳过这套检查，消息先入队、回合结束后才失败，等于白丢一条
     * 用户消息，所以统一提到最前面。 */
    private boolean 发送前置检查() {
        String 密钥 = config == null ? "" : config.optString("api_key", "");
        if (密钥.isEmpty()) {
            JSONObject 当前档案 = currentProfile();
            if (当前档案 != null) {
                密钥 = 当前档案.optString("api_key", "");
            }
        }
        if (密钥.isEmpty()) {
            addError("API Key 为空，请在设置中填写后再发送");
            return false;
        }
        if (!同步宿主工作区()) {
            addError("当前项目工作区不可用，请重新选择项目");
            return false;
        }
        return true;
    }

    void send() {
        if (命令执行中) return;
        chat.continuing = false;
        续写错误索引 = -1;
        String 输入文本 = input.getText() == null ? ""
                : input.getText().toString().trim();
        boolean 有附件输入 = !附件列表.isEmpty();
        if (输入文本.isEmpty() && !有附件输入) {
            return;
        }
        /* API Key / 工作区检查必须在所有发送分支之前：排队发送和运行中插入
         * 原来各走各的路径，会把注定失败的消息先塞进队列或会话。 */
        if (!发送前置检查()) {
            return;
        }
        if (旧回合未收尾) {
            排队停止后发送(输入文本, 有附件输入);
            return;
        }
        if (running) {
            发送中插入(输入文本, 有附件输入);
            return;
        }
        if (继续生成按钮 != null) {
            继续生成按钮.setVisibility(View.GONE);
        }
        chat.turnStartIndex = -1;
        待折叠本轮 = false;
        待生成文件摘要 = false;
        摘要代++;
        本轮摘要 = null;
        本轮文件变更.clear();
        本轮差异文本.clear();
        本轮差异序列.clear();
        String text = 输入文本;
        boolean 有附件 = 有附件输入;
        if (text.isEmpty() && !有附件) return;
        if (!有附件 && text.startsWith("/")) {
            messages.add(Message.user(text));
            adapter.add(messages.get(messages.size() - 1));
            input.setText("");
            String 命令文本 = text.substring(1).trim();
            int 空格 = 命令文本.indexOf(' ');
            String 名称 = 空格 < 0 ? 命令文本 : 命令文本.substring(0, 空格);
            String 参数 = 空格 < 0 ? "" : 命令文本.substring(空格 + 1).trim();
            executeCommand(名称, 参数);
            return;
        }
        if (草稿会话) {
            if (!AgentBridge.nativeNewChat()) {
                Toast.makeText(this, "无法创建新会话", Toast.LENGTH_SHORT).show();
                return;
            }
            草稿会话 = false;
            更新会话标题();
            /* nativeNewChat 已经切换活动会话；立刻读出新 ID，避免把草稿
             * 模型写到上一个会话。 */
            String 新会话JSON = AgentBridge.nativeCurrentSession();
            String 新会话ID = "";
            if (新会话JSON != null) {
                try {
                    新会话ID = new JSONObject(新会话JSON).optString("id", "");
                } catch (JSONException ignored) {
                }
            }
            if (!新会话ID.isEmpty()) {
                当前会话ID = 新会话ID;
            }
            if (!草稿模型档案.isEmpty() && !当前会话ID.isEmpty()) {
                AgentBridge.nativeSetSessionModel(当前会话ID, 草稿模型档案,
                        草稿思考强度.isEmpty() ? "" : 草稿思考强度);
                刷新会话模型();
            }
            刷新当前会话信息();
            草稿模型档案 = "";
            草稿思考强度 = "";
        }
        忽略事件 = false;
        if (草稿占位索引 >= 0 && 草稿占位索引 < messages.size()) {
            messages.remove(草稿占位索引);
            草稿占位索引 = -1;
            adapter.replace(messages);
        }
        JSONArray 附件JSON = 当前附件JSON();
        List<Message.Attachment> 消息附件 = 当前消息附件();
        messages.add(Message.user(text.isEmpty() ? "（附件）" : text,
                消息附件));
        adapter.add(messages.get(messages.size() - 1));
        chat.turnStartIndex = messages.size();
        input.setText("");
        隐藏输入法();
        chat.currentAssistant = -1;
        chat.currentReasoning = -1;
        chat.currentTool = -1;
        chat.sawError = false;
        chat.stepHasBody = false;
        stopping = false;
        停止等待 = false;
        main.removeCallbacks(停止超时任务);
        chat.tokensPerSecond = 0.0;
        chat.cacheValid = false;
        chat.cacheRate = 0;
        chat.cacheReadTokens = 0;
        chat.cacheWriteTokens = 0;
        当前状态 = "正在思考…";
        事件队列.clear();
        待刷新消息.clear();
        待滚动 = false;
        setRunning(true);
        跟随底部 = true;
        if (回到底部 != null) {
            回到底部.setVisibility(View.GONE);
        }
        更新状态("正在思考…");
        main.removeCallbacks(等待模型提示);
        main.postDelayed(等待模型提示, 15000);
        String 附件JSON文本 = 附件JSON.toString();
        try {
            命令执行器.execute(() -> {
                boolean 已启动 = 有附件
                        ? AgentBridge.nativeSendWithAttachments(text, 附件JSON文本)
                        : AgentBridge.nativeSend(text);
                main.post(() -> {
                    if (isFinishing() || isDestroyed()) {
                        return;
                    }
                    处理发送结果(已启动, text, 消息附件, 有附件);
                });
            });
        } catch (RuntimeException e) {
            setRunning(false);
            addError("Agent 已关闭，无法发送");
        }
    }

    private void 处理发送结果(boolean 已启动, String text,
                             List<Message.Attachment> 消息附件,
                             boolean 有附件) {
        if (!已启动) {
            setRunning(false);
            addError("无法启动 Agent 回合");
        } else {
            轨迹回合序号++;
            TraceEntry 回合项 = TraceEntry.turn(轨迹回合序号,
                    text.isEmpty() ? "（附件）" : text);
            for (Message.Attachment 项 : 消息附件) {
                回合项.添加附件(项.path, 项.mime, 项.name);
            }
            轨迹项.add(回合项);
            轨迹当前模型 = null;
            轨迹待配对工具.clear();
            刷新轨迹面板();
            if (有附件) {
                附件列表.clear();
                刷新附件栏();
            }
        }
        scrollToBottom();
    }

    void 继续生成() {
        if (running || 命令执行中) {
            return;
        }
        忽略事件 = false;
        继续生成按钮.setVisibility(View.GONE);
        int 尾部角色 = 尾部消息角色();
        boolean 续写模式 = 尾部角色 == Message.ASSISTANT ||
                尾部角色 == Message.REASONING;
        int 续写索引 = -1;
        if (续写模式) {
            for (int 索引 = messages.size() - 1; 索引 >= 0; 索引--) {
                if (messages.get(索引).role == Message.ASSISTANT) {
                    续写索引 = 索引;
                    break;
                }
            }
        }
        续写错误索引 = -1;
        if (续写模式) {
            for (int 索引 = 续写索引 + 1; 索引 < messages.size(); 索引++) {
                if (messages.get(索引).role == Message.ERROR) {
                    续写错误索引 = 索引;
                }
            }
        }
        /* 只有 reasoning、没有正文就断流时，界面上没有 assistant 气泡；
         * 新建一个空 assistant 作为续写目标，避免把内容接到上一条已完成
         * 回复上。 */
        boolean 尾部有推理 = 尾部角色 == Message.REASONING;
        if (尾部有推理) {
            messages.add(Message.assistant(""));
            续写索引 = messages.size() - 1;
            adapter.add(messages.get(续写索引));
        }
        chat.currentAssistant = 续写索引;
        chat.currentReasoning = -1;
        chat.currentTool = -1;
        chat.sawError = false;
        chat.stepHasBody = false;
        stopping = false;
        停止等待 = false;
        main.removeCallbacks(停止超时任务);
        chat.tokensPerSecond = 0.0;
        chat.cacheValid = false;
        chat.cacheRate = 0;
        chat.cacheReadTokens = 0;
        chat.cacheWriteTokens = 0;
        当前状态 = "正在继续…";
        事件队列.clear();
        待刷新消息.clear();
        if (续写索引 >= 0) {
            messages.get(续写索引).canContinue = false;
        }
        待滚动 = false;
        chat.turnStartIndex = messages.size();
        轨迹当前模型 = null;
        待折叠本轮 = false;
        待生成文件摘要 = false;
        摘要代++;
        本轮摘要 = null;
        本轮文件变更.clear();
        本轮差异文本.clear();
        本轮差异序列.clear();
        setRunning(true);
        跟随底部 = true;
        更新状态("正在继续…");
        main.removeCallbacks(等待模型提示);
        main.postDelayed(等待模型提示, 15000);
        chat.continuing = true;
        /* nativeSend 会等宿主控制通道，不能在 UI 线程调用；否则宿主
         * 正在跑 ADB/工具时会把输入分发卡过 5 秒触发 ANR。 */
        new Thread(() -> {
            boolean 成功 = AgentBridge.nativeSend(继续标记);
            if (!成功) {
                main.post(() -> {
                    if (!stopping && !isFinishing()) {
                        chat.continuing = false;
                        setRunning(false);
                        addError("无法继续生成");
                    }
                });
            }
        }, "agent-continue").start();
        scrollToBottom();
    }

    void 打开设置() {
        if (命令执行中) {
            return;
        }
        startActivity(new Intent(this, NativeSettingsActivity.class));
    }

    private void newChat() {
        if (命令执行中) return;
        if (running) {
            /* 旧会话转入后台继续运行；新会话只是一个前台草稿。 */
            忽略事件 = true;
            stopping = false;
            setRunning(false);
        }
        草稿会话 = true;
        chat.continuing = false;
        续写错误索引 = -1;
        草稿模型档案 = 有会话模型 ? 会话模型档案 : currentProfileName();
        草稿思考强度 = 有会话模型 ? 会话思考强度
                : (config == null ? "auto"
                : config.optString("reasoning_effort", "auto"));
        更新会话标题();
        messages.clear();
        清空轨迹();
        更新轨迹面板();
        摘要代++;
        if (继续生成按钮 != null) {
            继续生成按钮.setVisibility(View.GONE);
        }
        本轮摘要 = null;
        本轮文件变更.clear();
        本轮差异文本.clear();
        本轮差异序列.clear();
        草稿占位索引 = -1;
        adapter.replace(messages);
        附件列表.clear();
        刷新附件栏();
        input.setText("");
        chat.currentAssistant = -1;
        chat.currentReasoning = -1;
        chat.currentTool = -1;
        stopping = false;
        事件队列.clear();
        待刷新消息.clear();
        待滚动 = false;
        跟随底部 = true;
        重置用量显示();
        刷新当前会话信息();
        scrollToBottom();
    }

    void showRegenerateDialog(int position) {
        if (running || 命令执行中 || position < 0 ||
                position >= messages.size() ||
                messages.get(position).role != Message.USER) {
            return;
        }
        Message 原消息 = messages.get(position);
        String 原文 = 原消息.content == null ? "" : 原消息.content;
        if (原文.isEmpty() && 原消息.attachments.isEmpty()) {
            Toast.makeText(this, "这条消息没有可重新发送的内容",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        重生成原附件 = new ArrayList<>(附件列表);
        附件列表.clear();
        for (Message.Attachment 项 : 原消息.attachments) {
            附件列表.add(new 附件(项.path, 项.name, 项.mime, null));
        }
        刷新附件栏();

        EditText 输入 = new EditText(this);
        输入.setText("（附件）".equals(原文) ? "" : 原文);
        输入.setSelection(输入.getText().length());
        输入.setMinLines(2);
        输入.setMaxLines(8);
        输入.setInputType(InputType.TYPE_CLASS_TEXT |
                InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        LinearLayout 容器 = new LinearLayout(this);
        容器.setOrientation(LinearLayout.VERTICAL);
        容器.setPadding(dp(24), 0, dp(24), 0);
        容器.addView(输入, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        重生成附件行 = new LinearLayout(this);
        重生成附件行.setOrientation(LinearLayout.HORIZONTAL);
       重生成附件行.setGravity(Gravity.CENTER_VERTICAL);
        HorizontalScrollView 滚动 = new HorizontalScrollView(this);
        滚动.setHorizontalScrollBarEnabled(false);
        滚动.addView(重生成附件行);
        LinearLayout.LayoutParams 滚动参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        滚动参数.topMargin = dp(8);
        容器.addView(滚动, 滚动参数);
        MaterialButton 添加附件 = SessionPanelViews.面板按钮(this, "＋ 添加附件");
        添加附件.setOnClickListener(v -> 文件选择器.launch(new String[]{
                "text/*", "image/*", "application/json"}));
        容器.addView(添加附件, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(40)));
        TextView 警告 = new TextView(this);
        警告.setText("旧回答会从当前会话删除。重新生成不会还原工作区文件；需要撤销文件修改，请先恢复回合起点的检查点。");
        警告.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        警告.setTextColor(MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY));
        警告.setLineSpacing(dp(2), 1f);
        警告.setPadding(0, dp(8), 0, 0);
        容器.addView(警告);
        刷新重生成附件行();

        AlertDialog 对话框 = new MaterialAlertDialogBuilder(this)
                .setTitle("重新生成")
                .setView(容器)
                .setPositiveButton("重新发送", null)
                .setNegativeButton("取消", (d, w) -> {
                    恢复重生成附件();
                })
                .setOnCancelListener(d -> 恢复重生成附件())
                .create();
        对话框.setOnShowListener(d -> 对话框.getButton(
                android.content.DialogInterface.BUTTON_POSITIVE)
                .setOnClickListener(v -> {
            String 新文本 = 输入.getText().toString().trim();
            if (新文本.isEmpty() && 附件列表.isEmpty()) {
                Toast.makeText(this, "内容不能为空",
                        Toast.LENGTH_SHORT).show();
                return;
            }
            重生成附件行 = null;
            重生成原附件 = null;
            对话框.dismiss();
            执行重新生成(position, 新文本);
        }));
        对话框.show();
    }

    void 刷新重生成附件行() {
        if (重生成附件行 == null) {
            return;
        }
        重生成附件行.removeAllViews();
        int 表面 = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorSurfaceContainerHigh,
                Color.DKGRAY);
        int 主文本 = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE);
        for (附件 项 : new ArrayList<>(附件列表)) {
            Chip 标签 = chip(表面, 主文本);
            标签.setText(项.名称);
            标签.setCloseIconVisible(true);
            标签.setEnsureMinTouchTargetSize(false);
            if (项.缩略图 != null) {
                标签.setChipIcon(new BitmapDrawable(getResources(), 项.缩略图));
                标签.setChipIconVisible(true);
            }
            标签.setOnCloseIconClickListener(v -> {
                附件列表.remove(项);
                刷新附件栏();
                刷新重生成附件行();
            });
            重生成附件行.addView(标签);
        }
    }

    private void 恢复重生成附件() {
        if (重生成原附件 != null) {
            附件列表.clear();
            附件列表.addAll(重生成原附件);
        }
        重生成原附件 = null;
        重生成附件行 = null;
        刷新附件栏();
    }

    private void 执行重新生成(int position, String 新文本) {
        if (running || 命令执行中) {
            return;
        }
        命令执行中 = true;
        adapter.setStatus("正在重新生成…");
        待滚动 = true;
        scrollToBottom();
        命令执行器.execute(() -> {
            boolean 成功 = AgentBridge.nativeDropLastTurn(继续文本);
            main.post(() -> {
                命令执行中 = false;
                adapter.setStatus(null);
                if (!成功) {
                    addError("无法重新生成：会话回退失败");
                    return;
                }
                if (position >= 0 && position < messages.size()) {
                    int 最后用户序号 = -1;
                    for (Message 消息 : messages) {
                        if (消息.role == Message.USER) {
                            最后用户序号++;
                        }
                    }
                    messages.subList(position, messages.size()).clear();
                }
                adapter.replace(messages);
                chat.currentAssistant = -1;
                chat.currentReasoning = -1;
                chat.currentTool = -1;
                chat.turnStartIndex = -1;
                待折叠本轮 = false;
                待生成文件摘要 = false;
                本轮摘要 = null;
                本轮文件变更.clear();
                本轮差异文本.clear();
                本轮差异序列.clear();
                截断轨迹最后一轮();
                更新轨迹面板();
                updateUsageFromHistory();
                跟随底部 = true;
                input.setText(新文本);
                send();
            });
        });
    }

    void showRequestActions(int position, View anchor) {
        if (running || 命令执行中 || position < 0 ||
                position >= messages.size() ||
                messages.get(position).role != Message.USER) {
            return;
        }
        int 用户序号 = -1;
        int 用户总数 = 0;
        for (int 索引 = 0; 索引 < messages.size(); 索引++) {
            if (messages.get(索引).role == Message.USER) {
                用户总数++;
                if (索引 <= position) {
                    用户序号 = 用户总数 - 1;
                }
            }
        }
        final int 序号 = 用户序号;
        final View 锚 = anchor;
        命令执行中 = true;
        /* nativeList(checkpoints) 最长 30 秒，不能占住主线程。 */
        命令执行器.execute(() -> {
            List<历史项> 列表 = 读取历史项("checkpoints");
            main.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                命令执行中 = false;
                显示请求操作(锚, 序号, 列表);
            });
        });
    }

    private void 显示请求操作(View anchor, int 用户序号,
                              List<历史项> 列表) {
        List<历史项> 自动检查点 = new ArrayList<>();
        for (历史项 项 : 列表) {
            if (!"auto".equals(项.kind)) {
                continue;
            }
            /* 只认当前会话；没有 session_id 的旧检查点无法可靠映射，跳过。 */
            if (!当前会话ID.isEmpty() &&
                    !当前会话ID.equals(项.sessionId)) {
                continue;
            }
            自动检查点.add(项);
        }
        /* 检查点与用户消息按 turns 精确对应；没有精确快照就不提供操作，
         * 绝不拿其它回合的检查点顶替。 */
        历史项 检查点 = null;
        for (历史项 项 : 自动检查点) {
            if (项.turns == 用户序号) {
                检查点 = 项;
                break;
            }
        }
        if (检查点 == null) {
            Toast.makeText(this, "这条消息没有对应检查点",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        显示检查点操作(检查点, 用户序号, anchor);
    }

    private void 显示检查点操作(历史项 检查点, int 用户序号, View anchor) {
        PopupMenu 菜单 = new PopupMenu(this, anchor);
        菜单.getMenu().add("请求 " + (用户序号 + 1) + " · " +
                检查点.标题()).setEnabled(false);
        菜单.getMenu().add("恢复检查点");
        菜单.getMenu().add("Fork Conversation");
        菜单.setOnMenuItemClickListener(item -> {
            String 标题 = item.getTitle().toString();
            if ("恢复检查点".equals(标题)) {
                new MaterialAlertDialogBuilder(this)
                        .setTitle("恢复检查点？")
                        .setMessage("恢复此请求前的工作区，并移除这条请求之后的内容。")
                        .setPositiveButton("恢复", (d, w) ->
                                executeCommand("rollback", 检查点.id))
                        .setNegativeButton("取消", null)
                        .show();
                return true;
            }
            if ("Fork Conversation".equals(标题)) {
                showForkDialog(检查点);
                return true;
            }
            return false;
        });
        菜单.show();
    }

    private void showForkDialog(历史项 检查点) {
        EditText 输入 = new EditText(this);
        输入.setHint("新对话名称，例如 fix-scheduler-idea");
        输入.setSingleLine(true);
        LinearLayout 容器 = new LinearLayout(this);
        容器.setPadding(dp(24), 0, dp(24), 0);
        容器.addView(输入, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        new MaterialAlertDialogBuilder(this)
                .setTitle("Fork Conversation")
                .setMessage("从检查点 " + 检查点.标题() +
                        " 在同一工作区新建会话，从该轮继续；" +
                        "当前会话保留，工作区文件不改动。")
                .setView(容器)
                .setPositiveButton("创建", (dialog, which) -> {
                    String 名称 = 输入.getText().toString().trim();
                    if (名称.isEmpty()) {
                        Toast.makeText(this, "名称不能为空",
                                Toast.LENGTH_SHORT).show();
                        return;
                    }
                    executeCommand("fork-checkpoint",
                            检查点.id + " " + 名称);
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void 刷新当前会话信息() {
        if (isFinishing() || isDestroyed()) {
            return;
        }
        final int 代 = ++会话信息代;
        final boolean 草稿 = 草稿会话;
        命令执行器.execute(() -> {
            String JSON = AgentBridge.nativeCurrentSession();
            String 模型JSON = null;
            if (!草稿 && JSON != null) {
                try {
                    String id = new JSONObject(JSON).optString("id", "");
                    if (!id.isEmpty()) {
                        模型JSON = AgentBridge.nativeSessionModel(id);
                    }
                } catch (JSONException ignored) {
                }
            }
            final String 会话JSON = JSON;
            final String 模型JSON最终 = 模型JSON;
            main.post(() -> {
                if (代 != 会话信息代 || isFinishing() || isDestroyed()) {
                    return;
                }
                应用当前会话JSON(会话JSON, 模型JSON最终);
            });
        });
    }

    private void 应用当前会话JSON(String JSON, String 模型JSON) {
        当前会话ID = "";
        当前会话标题 = "";
        当前会话指纹 = "";
        if (JSON != null) {
            try {
                JSONObject 对象 = new JSONObject(JSON);
                当前会话ID = 对象.optString("id", "");
                当前会话标题 = UiModels.单行标题(对象.optString("title", ""));
                当前会话指纹 = 对象.optString("fingerprint", "");
            } catch (JSONException ignored) {
            }
        }
        更新会话标题();
        应用会话模型(模型JSON);
    }

    private void 刷新会话模型() {
        if (config == null || isFinishing() || isDestroyed()) {
            return;
        }
        if (草稿会话) {
            应用会话模型(null);
            return;
        }
        final int 代 = ++会话模型代;
        final String id = 当前会话ID;
        命令执行器.execute(() -> {
            String JSON = id.isEmpty() ? null
                    : AgentBridge.nativeSessionModel(id);
            main.post(() -> {
                if (代 != 会话模型代 || isFinishing() || isDestroyed()) {
                    return;
                }
                应用会话模型(JSON);
            });
        });
    }

    /** 只做主线程字段更新；nativeSessionModel 已在后台取好。 */
    private void 应用会话模型(String JSON) {
        if (config == null) {
            return;
        }
        if (草稿会话) {
            JSONObject profile = profileByName(草稿模型档案);
            if (profile == null) {
                profile = currentProfile();
            }
            有会话模型 = profile != null;
            会话模型档案 = profile == null ? ""
                    : profile.optString("name", "");
            会话模型名称 = profile == null
                    ? config.optString("model", "未配置")
                    : profile.optString("model", config.optString("model", ""));
            String 档案思考 = profile == null
                    ? config.optString("reasoning_effort", "auto")
                    : profile.optString("reasoning_effort",
                    config.optString("reasoning_effort", "auto"));
            会话思考强度 = 草稿思考强度.isEmpty() ? 档案思考 : 草稿思考强度;
            chat.contextWindow = profile == null
                    ? config.optLong("context_window", 0)
                    : profile.optLong("context_window",
                    config.optLong("context_window", 0));
            if (modelChip != null) {
                updateChips();
            }
            if (usageRing != null) {
                updateUsageRing();
            }
            return;
        }
        boolean 有效 = false;
        String 档案 = "";
        String 模型 = "";
        String 思考 = "";
        long 窗口 = config.optLong("context_window", 0);
        if (!当前会话ID.isEmpty() && JSON != null) {
            try {
                JSONObject 对象 = new JSONObject(JSON);
                档案 = 对象.optString("profile", "");
                if (!档案.isEmpty()) {
                    模型 = 对象.optString("model", "");
                    思考 = 对象.optString("reasoning_effort", "");
                    窗口 = 对象.optLong("context_window", 窗口);
                    有效 = true;
                }
            } catch (JSONException ignored) {
            }
        }
        有会话模型 = 有效;
        会话模型档案 = 档案;
        会话模型名称 = 模型;
        会话思考强度 = 思考;
        chat.contextWindow = 窗口;
        if (modelChip != null) {
            updateChips();
        }
        if (usageRing != null) {
            updateUsageRing();
        }
    }

    private final SessionListController sessionListController =
            new SessionListController(this);

    void 新建会话入口() {
        newChat();
    }

    void showConversationList() {
        隐藏输入法();
        sessionListController.showConversationList();
    }

    void showSessionActions(历史项 项, View anchor) {
        PopupMenu 菜单 = new PopupMenu(this, anchor);
        菜单.getMenu().add("重命名");
        菜单.getMenu().add(项.current ? "删除当前会话" : "删除会话");
        菜单.setOnMenuItemClickListener(item -> {
            String 标题 = item.getTitle().toString();
            if ("重命名".equals(标题)) {
                重命名会话(项);
                return true;
            }
            if (标题.startsWith("删除")) {
                删除会话(项);
                return true;
            }
            return false;
        });
        菜单.show();
    }

    private void 重命名会话(历史项 项) {
        关闭会话面板();
        EditText 输入 = new EditText(this);
        输入.setHint("会话名称");
        输入.setSingleLine(true);
        输入.setText(项.标题());
        输入.setSelection(输入.getText().length());
        LinearLayout 容器 = new LinearLayout(this);
        容器.setPadding(dp(24), 0, dp(24), 0);
        容器.addView(输入, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        new MaterialAlertDialogBuilder(this)
                .setTitle("重命名会话")
                .setView(容器)
                .setPositiveButton("重命名", (d, w) -> {
                    String 名称 = 输入.getText().toString().trim();
                    if (名称.isEmpty()) {
                        Toast.makeText(this, "名称不能为空",
                                Toast.LENGTH_SHORT).show();
                        return;
                    }
                    命令执行器.execute(() -> {
                        boolean 成功 = AgentBridge.nativeRenameSession(
                                项.id, 名称);
                        main.post(() -> {
                            if (成功) {
                                刷新当前会话信息();
                            } else {
                                Toast.makeText(this, "重命名失败",
                                        Toast.LENGTH_SHORT).show();
                            }
                        });
                    });
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void 删除会话(历史项 项) {
        关闭会话面板();
        命令执行器.execute(() -> {
            boolean 运行中 = AgentBridge.nativeSessionRunning(项.id);
            main.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                删除会话确认(项, 运行中);
            });
        });
    }

    private void 删除会话确认(历史项 项, boolean 运行中) {
        if (运行中) {
            if (项.current) {
                确认中断("删除会话", () -> 删除会话(项));
            } else {
                Toast.makeText(this, "该会话正在后台运行，请先切换到该会话并停止",
                        Toast.LENGTH_SHORT).show();
            }
            return;
        }
        new MaterialAlertDialogBuilder(this)
                .setTitle("删除会话？")
                .setMessage(项.current
                        ? "删除当前会话后，聊天记录会被清空。"
                        : "会话「" + 项.标题() + "」会从磁盘删除，无法恢复。")
                .setPositiveButton("删除", (d, w) -> {
                    命令执行中 = true;
                    adapter.setStatus("正在删除会话…");
                    命令执行器.execute(() -> {
                        boolean 成功 = AgentBridge.nativeDeleteSession(项.id);
                        main.post(() -> {
                            命令执行中 = false;
                            adapter.setStatus(null);
                            if (!成功) {
                                Toast.makeText(this, "删除会话失败",
                                        Toast.LENGTH_SHORT).show();
                                return;
                            }
                            if (项.current && !草稿会话) {
                                loadHistory();
                                updateUsageFromHistory();
                            }
                            刷新当前会话信息();
                            Toast.makeText(this, "会话已删除",
                                    Toast.LENGTH_SHORT).show();
                        });
                    });
                })
                .setNegativeButton("取消", null)
                .show();
    }

    void 关闭会话面板() {
        if (会话面板 != null) {
            会话面板.dismiss();
            会话面板 = null;
        }
    }

    void 确认打开(历史项 项) {
        关闭会话面板();
        /* 空闲时直接切换；只有当前回合仍在跑、需要用户确认中断风险时才弹窗。 */
        if (!running && !旧回合未收尾 && 待发送消息 == null &&
                !命令执行中) {
            执行打开会话(项);
            return;
        }
        new MaterialAlertDialogBuilder(this)
                .setTitle("打开会话？")
                .setMessage("当前对话会在后台继续运行，然后打开「" + 项.标题() + "」。")
                .setPositiveButton("打开", (d, w) -> 执行打开会话(项))
                .setNegativeButton("取消", null)
                .show();
    }

    private void 执行打开会话(历史项 项) {
        if (命令执行中) {
            return;
        }
        命令执行中 = true;
        忽略事件 = true;
        adapter.setStatus("正在打开会话…");
        待滚动 = true;
        scrollToBottom();
        命令执行器.execute(() -> {
            boolean 成功 = 同步宿主工作区() &&
                    AgentBridge.nativeOpenSession(项.id);
            main.post(() -> {
                命令执行中 = false;
                adapter.setStatus(null);
                if (成功) {
                    刷新当前会话信息();
                    boolean 仍在运行 = AgentBridge.nativeSessionRunning(项.id);
                    setRunning(false);
                    待完成后刷新 = false;
                    if (!仍在运行) {
                        loadHistory();
                        updateUsageFromHistory();
                    } else {
                        messages.clear();
                        adapter.replace(messages);
                        清空轨迹();
                        更新轨迹面板();
                        待完成后刷新 = true;
                    }
                    setRunning(仍在运行);
                    忽略事件 = false;
                    if (仍在运行) {
                        更新状态("该会话仍在后台运行，完成后自动刷新…");
                    }
                } else {
                    忽略事件 = false;
                    addError("打开会话失败");
                }
            });
        });
    }

    void 确认打开其他项目(String 路径, String 名称, 历史项 项) {
        关闭会话面板();
        new MaterialAlertDialogBuilder(this)
                .setTitle("切换项目并打开？")
                .setMessage("当前对话会在后台继续运行；将切换到「" + 名称 +
                        "」并打开「" + 项.标题() + "」。")
                .setPositiveButton("切换并打开", (d, w) ->
                        执行切换项目并打开(路径, 名称, 项))
                .setNegativeButton("取消", null)
                .show();
    }

    private void 执行切换项目并打开(String 路径, String 名称, 历史项 项) {
        if (命令执行中) {
            return;
        }
        命令执行中 = true;
        忽略事件 = true;
        adapter.setStatus("正在切换项目…");
        待滚动 = true;
        scrollToBottom();
        命令执行器.execute(() -> {
            boolean 切换成功 = AgentBridge.nativeSetWorkspace(路径);
            boolean 打开成功 = 切换成功 &&
                    AgentBridge.nativeOpenSession(项.id);
            boolean 仍在运行 = 打开成功 &&
                    AgentBridge.nativeSessionRunning(项.id);
            main.post(() -> {
                命令执行中 = false;
                adapter.setStatus(null);
                if (!切换成功) {
                    忽略事件 = false;
                    addError("切换项目失败");
                    return;
                }
                记录项目(路径, 名称);
                更新项目标题();
                loadConfigAsync();
                updateChips();
                刷新当前会话信息();
                setRunning(false);
                待完成后刷新 = false;
                if (打开成功 && !仍在运行) {
                    loadHistory();
                    updateUsageFromHistory();
                } else if (打开成功 && 仍在运行) {
                    messages.clear();
                    adapter.replace(messages);
                    清空轨迹();
                    更新轨迹面板();
                    待完成后刷新 = true;
                }
                setRunning(打开成功 && 仍在运行);
                忽略事件 = false;
                if (!打开成功) {
                    addError("切换项目成功，但打开会话失败");
                } else if (仍在运行) {
                    更新状态("该会话仍在后台运行，完成后自动刷新…");
                }
            });
        });
    }

    void 确认切换(历史项 项) {
        if (running) {
            待执行操作 = () -> 确认切换(项);
            stop();
            return;
        }
        new MaterialAlertDialogBuilder(this)
                .setTitle("切换到分支？")
                .setMessage("恢复「" + 项.标题() +
                        "」的工作区和会话，当前工作区会被覆盖。")
                .setPositiveButton("切换", (d, w) ->
                        executeCommand("switch", 项.id))
                .setNegativeButton("取消", null)
                .show();
    }

    private void 导入附件(List<Uri> uris) {
        attachmentController.导入附件(uris);
    }

    private 附件 读取附件(Uri uri) {
        return attachmentController.读取附件(uri);
    }

    private void 刷新附件栏() {
        attachmentController.刷新附件栏();
    }

    List<历史项> 读取历史项(String 类型) {
        return 解析历史项(AgentBridge.nativeList(类型), true);
    }

    List<历史项> 读取工作区会话(String 路径, boolean 是当前工作区) {
        return 解析历史项(AgentBridge.nativeWorkspaceSessions(路径),
                是当前工作区);
    }

    private List<历史项> 解析历史项(String JSON, boolean 是当前工作区) {
        List<历史项> 结果 = new ArrayList<>();
        if (JSON == null) {
            return 结果;
        }
        try {
            JSONArray 数组 = new JSONObject(JSON).optJSONArray("items");
            if (数组 != null) {
                for (int 索引 = 0; 索引 < 数组.length(); 索引++) {
                    JSONObject 对象 = 数组.optJSONObject(索引);
                    if (对象 == null) {
                        continue;
                    }
                    String id = 对象.optString("id", "");
                    if (id.isEmpty()) {
                        continue;
                    }
                    String 类型值 = 对象.optString("kind", "");
                    String 指纹 = 对象.optString("fingerprint", "");
                    boolean 当前 = 是当前工作区 &&
                            对象.optBoolean("current", false);
                    /* 会话文件就是列表的唯一依据：不按内容指纹去重，
                     * 否则空会话或内容相同的会话会直接从列表消失。 */
                    结果.add(new 历史项(id, 类型值,
                            对象.optString("created_at", ""),
                            对象.optLong("files", 0),
                            对象.optBoolean("session", false),
                            对象.optString("session_id", ""),
                            对象.optLong("turns", -1), 指纹,
                            对象.optString("title", ""), 当前));
                }
            }
        } catch (JSONException ignored) {
        }
        return 结果;
    }

    private static String 规范化命令(String 名称) {
        if (名称 == null) {
            return "";
        }
        switch (名称) {
            case "检查点":
                return "checkpoint";
            case "检查点列表":
                return "checkpoints";
            case "回滚":
                return "rollback";
            case "变更":
            case "查看变更":
                return "changes";
            case "分支":
                return "branch";
            case "分支列表":
                return "branches";
            case "切换":
                return "switch";
            default:
                return 名称;
        }
    }

    private void executeCommand(String 名称, String 参数) {
        if (running || 命令执行中 || 名称 == null || 名称.isEmpty()) {
            return;
        }
        final String 规范名称 = 规范化命令(名称);
        final String 规范参数 = 参数 == null ? "" : 参数;
        命令执行中 = true;
        adapter.setStatus("正在执行命令…");
        待滚动 = true;
        scrollToBottom();
        命令执行器.execute(() -> {
            String JSON = AgentBridge.nativeCommand(规范名称, 规范参数);
            main.post(() -> 完成命令(规范名称, JSON));
        });
    }

    private void 完成命令(String 名称, String JSON) {
        命令执行中 = false;
        int 状态码 = -1;
        String 输出 = "";
        String 错误 = "";
        try {
            JSONObject 结果 = JSON == null ? new JSONObject() : new JSONObject(JSON);
            状态码 = 结果.optInt("status", -1);
            输出 = 结果.optString("output", "");
            错误 = 结果.optString("error", "");
        } catch (JSONException e) {
            错误 = "命令返回格式错误";
        }
        if (状态码 == 0 &&
                ("rollback".equals(名称) || "switch".equals(名称) ||
                 "fork-checkpoint".equals(名称))) {
            loadHistory(true);
            updateUsageFromHistory();
            待滚动 = true;
        }
        adapter.setStatus(null);
        if (状态码 == 0) {
            刷新当前会话信息();
        }
        if (状态码 != 0) {
            addError(错误.isEmpty() ? "命令执行失败" : 错误);
        } else if (输出 != null && !输出.isEmpty()) {
            Message 消息 = Message.toolOutput(输出, false);
            消息.title = "命令输出";
            messages.add(消息);
            adapter.add(messages.get(messages.size() - 1));
            待滚动 = true;
            scrollToBottom();
        }
    }

    private void 确认中断(String 动作, Runnable 操作) {
        new MaterialAlertDialogBuilder(this)
                .setTitle("正在生成")
                .setMessage("当前回合仍在生成，"
                        + 动作 + "会立即停止它。继续吗？")
                .setPositiveButton("停止并" + 动作, (d, w) -> {
                    待执行操作 = 操作;
                    stop();
                })
                .setNegativeButton("取消", null)
                .show();
    }

    void stop() {
        if (!running) {
            return;
        }
        stopping = true;
        停止等待 = true;
        旧回合未收尾 = true;
        取消插入消息();
        待刷新消息.clear();
        取消授权对话框();
        /* 先恢复界面，再把取消请求放到工作线程：IPC 在宿主繁忙时最多
         * 等 2 秒，不能卡住 UI。 */
        setRunning(false);
        main.removeCallbacks(停止超时任务);
        main.postDelayed(停止超时任务, 5000);
        if (chat.turnStartIndex >= 0) {
            /* 停止后还可能有迟到的文本/工具事件；先不要折叠，否则消息索引
             * 会整体位移，迟到的流式内容会写到错误的气泡上。等 done 后
             * 再折叠。 */
            待折叠本轮 = true;
        } else {
            待折叠本轮 = false;
        }
        继续生成按钮.setVisibility(View.GONE);
        当前状态 = "已停止";
        更新状态("已停止");
        if (adapter != null) {
            adapter.setStatus(null);
        }
        Toast.makeText(this, "已停止", Toast.LENGTH_SHORT).show();
        异步取消();
    }

    private void 异步取消() {
        /* 不能排进命令执行器：那里可能正有 nativeSend/会话切换在等宿主，
         * 取消必须独立线程立即发出去。 */
        new Thread(AgentBridge::nativeCancel, "agent-cancel").start();
    }

    private void 取消授权对话框() {
        CountDownLatch 闩锁 = permissionLatch;
        AlertDialog 对话框 = permissionDialog;
        CountDownLatch 提问闩锁 = 提问Latch;
        AlertDialog 提问框 = 提问对话框;
        if (闩锁 == null && 对话框 == null &&
                提问闩锁 == null && 提问框 == null) {
            return;
        }
        取消授权 = true;
        AgentNotifications.清除权限请求(this);
        Runnable 收尾 = () -> {
            if (对话框 != null && 对话框.isShowing()) {
                对话框.dismiss();
            }
            if (permissionDialog != null && permissionDialog.isShowing()) {
                permissionDialog.dismiss();
            }
            if (提问框 != null && 提问框.isShowing()) {
                提问框.dismiss();
            }
            if (提问对话框 != null && 提问对话框.isShowing()) {
                提问对话框.dismiss();
            }
            if (闩锁 != null) {
                闩锁.countDown();
            }
            if (提问闩锁 != null) {
                提问闩锁.countDown();
            }
        };
        /* onDestroy 在主线程调用本方法后马上 nativeShutdown；后者会 join
         * 正卡在 latch.await 的回调线程。如果再 post 到主线程，countDown
         * 永远等不到，形成最长 5 分钟的 ANR 死锁。 */
        if (Looper.myLooper() == Looper.getMainLooper()) {
            收尾.run();
        } else {
            main.post(收尾);
        }
    }

    private void addError(String text) {
        messages.add(Message.error(text));
        adapter.add(messages.get(messages.size() - 1));
        待滚动 = true;
        scrollToBottom();
    }

    @Override
    public void onEvent(String json) {
        if (json == null || json.isEmpty() || 忽略事件) {
            return;
        }
        事件队列.add(json);
        if (事件排程中.compareAndSet(false, true)) {
            main.postDelayed(this::排空事件, 事件合并间隔毫秒);
        }
    }

    private void 排空事件() {
        事件排程中.set(false);
        if (忽略事件) {
            事件队列.clear();
            return;
        }
        String json;
        int 处理数量 = 0;
        while ((json = 事件队列.poll()) != null && 处理数量++ < 4096) {
            handleEvent(json);
        }
        for (int 索引 : 待刷新消息) {
            if (索引 >= 0 && 索引 < adapter.size()) {
                adapter.update(索引);
            }
        }
        待刷新消息.clear();
        if (!running && !停止等待 && !旧回合未收尾) {
                if (待折叠本轮) {
                待折叠本轮 = false;
                折叠本轮过程();
            }
            if (待生成文件摘要) {
                待生成文件摘要 = false;
                请求净文件摘要();
            }
        }
        if (待滚动) {
            待滚动 = false;
            scrollToBottom();
        }
        更新轨迹面板();
        if (!事件队列.isEmpty() && 事件排程中.compareAndSet(false, true)) {
            main.postDelayed(this::排空事件, 事件合并间隔毫秒);
        }
    }

    private void 标记刷新(int 索引) {
        if (索引 >= 0 && 索引 < messages.size()) {
            待刷新消息.add(索引);
            待滚动 = true;
        }
    }

    private final Runnable 等待模型提示 = () -> {
        if (!running) {
            return;
        }
        if (chat.currentAssistant < 0 && chat.currentReasoning < 0 &&
                chat.currentTool < 0 && !chat.sawError) {
            更新状态("正在等待模型响应…");
            待滚动 = true;
        }
    };

    private void handleEvent(String json) {
        main.removeCallbacks(等待模型提示);
        try {
            JSONObject event = new JSONObject(json);
            String 事件会话 = event.optString("session", "");
            if (!事件会话.isEmpty() && !当前会话ID.isEmpty() &&
                    !事件会话.equals(当前会话ID)) {
                return;
            }
            String 事件工作区 = event.optString("workspace", "");
            if (!事件工作区.isEmpty() &&
                    !同一路径(事件工作区, 当前项目路径())) {
                return;
            }
            String type = event.optString("type");
            switch (type) {
                case "turn_start":
                    if (停止等待) {
                        /* 停止过程中不把 UI 拉回运行态；迟到的文本仍会保留。 */
                        break;
                    }
                    if (!running) {
                        setRunning(true);
                    }
                    if (!待插入消息索引.isEmpty()) {
                        /* 注入消息已在本次模型请求前追加到会话；UI 的乐观
                         * 消息无需再按回合追踪。 */
                        待插入消息索引.clear();
                    }
                    if (!chat.continuing) {
                        chat.currentAssistant = -1;
                    }
                    chat.currentReasoning = -1;
                    chat.currentTool = -1;
                    chat.sawError = false;
                    chat.stepHasBody = false;
                    开始轨迹模型(event.optInt("step", 0));
                    更新状态("正在思考…");
                    待滚动 = true;
                    break;
                case "text": {
                    String text = event.optString("text");
                    if (text == null || text.isEmpty()) break;
                    int 步 = event.optInt("step", 0);
                    追加轨迹校验(步);
                    当前或最近轨迹模型().content += text;
                    轨迹需要刷新 = true;
                    int 文本前 = messages.size();
                    ChatReducer.apply(chat, ChatEvent.text(步, text));
                    if (messages.size() > 文本前) {
                        adapter.add(messages.get(chat.currentAssistant));
                    } else {
                        标记刷新(chat.currentAssistant);
                    }
                    if (!停止收尾中()) {
                        adapter.setStreaming(true);
                        更新状态("正在输出…");
                    }
                    break;
                }
                case "reasoning": {
                    String text = event.optString("text");
                    if (text == null || text.isEmpty()) break;
                    int 步 = event.optInt("step", 0);
                    追加轨迹校验(步);
                    当前或最近轨迹模型().reasoning += text;
                    轨迹需要刷新 = true;
                    int 推理前 = messages.size();
                    ChatReducer.apply(chat, ChatEvent.reasoning(步, text));
                    if (messages.size() > 推理前) {
                        adapter.add(messages.get(chat.currentReasoning));
                    } else {
                        标记刷新(chat.currentReasoning);
                    }
                    if (!停止收尾中()) {
                        更新状态("正在思考…");
                    }
                    break;
                }
                case "tool_start": {
                    String name = event.optString("tool", "工具");
                    String args = event.optString("args", "");
                    int 步 = event.optInt("step", 0);
                    追加轨迹校验(步);
                    String 调用标识 = event.optString("call_id", "");
                    当前或最近轨迹模型().添加工具调用(调用标识, name, args);
                    TraceEntry 工具轨迹 = TraceEntry.tool(步,
                            调用标识, name, args);
                    轨迹项.add(工具轨迹);
                    轨迹待配对工具.add(工具轨迹);
                    轨迹需要刷新 = true;
                    int 工具索引 = messages.size();
                    ChatReducer.apply(chat,
                            ChatEvent.toolStart(步, 调用标识, name, args));
                    adapter.add(messages.get(工具索引));
                    if (!停止收尾中()) {
                        更新状态("正在运行 " + name + "…");
                    }
                    待滚动 = true;
                    break;
                }
                case "tool_end": {
                    String result = event.optString("result", "");
                    boolean error = event.optBoolean("error");
                    int 步 = event.optInt("step", 0);
                    long 工具耗时 = event.optLong("duration_ms", -1);
                    String 调用标识 = event.optString("call_id", "");
                    确保轨迹工具(步, 调用标识,
                            event.optString("tool", ""),
                            event.optString("args", "{}"));
                    完成轨迹工具(调用标识, result, error, 工具耗时);
                    轨迹需要刷新 = true;
                    int 输出索引 = messages.size();
                    ChatReducer.apply(chat, ChatEvent.toolEnd(
                            步, event.optString("call_id", ""), result, error,
                            工具耗时));
                    adapter.add(messages.get(输出索引));
                    if (!停止收尾中()) {
                        更新状态("正在继续…");
                    }
                    待滚动 = true;
                    break;
                }
                case "error": {
                    if (停止收尾中()) {
                        break;
                    }
                    chat.sawError = true;
                    轨迹项.add(TraceEntry.error(
                            event.optString("text", "未知错误")));
                    轨迹需要刷新 = true;
                    String 错误文本 = event.optString("text", "未知错误");
                    int 错误索引 = messages.size();
                    ChatReducer.apply(chat, ChatEvent.error(错误文本));
                    adapter.add(messages.get(错误索引));
                    更新状态("处理错误…");
                    待滚动 = true;
                    break;
                }
                case "restored": {
                    long 文件数 = event.optLong("files", 0);
                    Message 通知 = Message.toolOutput(
                            "已恢复工作区 " + 文件数 + " 个文件", false);
                    通知.title = "工作区恢复";
                    messages.add(通知);
                    adapter.add(messages.get(messages.size() - 1));
                    待滚动 = true;
                    break;
                }
                case "file_diff": {
                    String 路径 = event.optString("path", "");
                    String 差异 = event.optString("diff", "");
                        if (!差异.isEmpty()) {
                            /* observe 的 diff 可能在本回合 done 之后才到；
                             * 只要还没被摘要清空，就属于刚才这一轮。 */
                            本轮文件变更.put(路径, 统计差异(差异));
                            本轮差异文本.put(路径, 差异);
                            StringBuilder 历史 = 本轮差异序列.get(路径);
                            if (历史 == null) {
                                历史 = new StringBuilder();
                                本轮差异序列.put(路径, 历史);
                            }
                            if (历史.length() > 0 &&
                                    历史.charAt(历史.length() - 1) != '\n') {
                                历史.append('\n');
                            }
                            历史.append(差异);
                            int 变更索引 = messages.size();
                            ChatReducer.apply(chat, ChatEvent.fileDiff(
                                    路径, 差异, event.optBoolean("created"),
                                    event.optBoolean("deleted")));
                            adapter.add(messages.get(变更索引));
                            if (!running && !待生成文件摘要) {
                                刷新本轮修改摘要();
                            }
                            待滚动 = true;
                        }
                    break;
                }
                case "usage": {
                    int 用量步 = event.optInt("step", 0);
                    ChatEvent 用量事件 = ChatEvent.usage(用量步);
                    用量事件.input = event.optLong("input", 0);
                    用量事件.output = event.optLong("output", 0);
                    用量事件.cacheRead = event.optLong("cache_read", 0);
                    用量事件.cacheWrite = event.optLong("cache_write", 0);
                    用量事件.cacheValid = event.optBoolean("cache_valid", false);
                    用量事件.cacheRate = event.optDouble("cache_rate", 0);
                    用量事件.estimated = event.optBoolean("estimated", false);
                    用量事件.firstTokenMs = event.optLong("first_token_ms", 0);
                    用量事件.generationMs = event.optLong("generation_ms", 0);
                    用量事件.totalMs = event.optLong("total_ms", 0);
                    用量事件.contextWindow = event.optLong(
                            "context_window", chat.contextWindow);
                    JSONArray 分类 = event.optJSONArray("categories");
                    if (分类 != null) {
                        for (int 索引 = 0; 索引 < 用量事件.categories.length &&
                             索引 < 分类.length(); 索引++) {
                            用量事件.categories[索引] = 分类.optLong(索引, 0);
                        }
                    }
                    ChatReducer.apply(chat, 用量事件);
                    追加轨迹校验(用量步);
                    应用轨迹用量(当前或最近轨迹模型(), event);
                    轨迹需要刷新 = true;
                    updateUsageRing();
                    break;
                }
                case "retry": {
                    if (停止收尾中()) {
                        break;
                    }
                    String 文本 = event.optString("text", "");
                    更新状态(文本.isEmpty() ? "连接失败，正在重试…" : 文本);
                    break;
                }
                case "step_end": {
                    int 步 = event.optInt("step", 0);
                    long 耗时 = event.optLong("duration_ms", 0);
                    if (耗时 > 0) {
                        for (int 索引 = 轨迹项.size() - 1;
                             索引 >= 0; 索引--) {
                            TraceEntry 项 = 轨迹项.get(索引);
                            if (项.type == TraceEntry.MODEL &&
                                    项.step == 步) {
                                项.stepMs = 耗时;
                                break;
                            }
                        }
                        ChatReducer.apply(chat,
                                ChatEvent.stepEnd(步, 耗时));
                        轨迹需要刷新 = true;
                    }
                    break;
                }
                case "done": {
                    boolean 本次续写 = chat.continuing;
                    chat.continuing = false;
                    int status = event.optInt("status", 0);
                    String error = event.optString("error", "");
                    boolean 用户停止 = stopping;
                    stopping = false;
                    停止等待 = false;
                    旧回合未收尾 = false;
                    main.removeCallbacks(停止超时任务);
                    boolean 需要刷新 = 待完成后刷新;
                    boolean 有插入 = !待插入消息索引.isEmpty();
                    boolean 待发送 = 待发送消息 != null;
                    待完成后刷新 = false;
                    if (用户停止) {
                        取消插入消息();
                    } else {
                        待插入消息索引.clear();
                    }
                    if (本次续写 && status == 0 && !用户停止 && !需要刷新 &&
                        续写错误索引 >= 0 &&
                        续写错误索引 < messages.size()) {
                        messages.remove(续写错误索引);
                        adapter.replace(messages);
                    }
                    续写错误索引 = -1;
                    setRunning(false);
                    adapter.setStatus(null);
                    if (!需要刷新 && status != 0 && !chat.sawError && !error.isEmpty() &&
                            !error.contains("cancel")) {
                        addError(error);
                    } else if (!需要刷新 && status == 0 && !chat.stepHasBody && !用户停止) {
                        addError("模型返回了空响应：没有文本或工具调用");
                    }
                    /* 模型是否自然收尾由 Provider 的 finish_reason /
                     * stop_reason 决定，宿主随 done 事件带回。 */
                    boolean 模型主动结束 =
                            event.optBoolean("model_ended", status == 0);
                    if (status == 0 && !模型主动结束 && !用户停止 &&
                            error.isEmpty()) {
                        addError("模型响应未自然结束，可能被截断；"
                                + "可点“继续生成”补全");
                    }
                    继续生成按钮.setVisibility(模型主动结束
                            ? View.GONE : View.VISIBLE);
                    if (用户停止 && !待发送) {
                        Runnable 待执行 = 待执行操作;
                        待执行操作 = null;
                        if (待执行 != null) {
                            main.post(待执行);
                        }
                    }
                    待折叠本轮 = chat.turnStartIndex >= 0;
                    待生成文件摘要 = true;
                    待滚动 = true;
                    标记未完成轨迹工具("（未返回结果）");
                    if (轨迹当前模型 != null) {
                        轨迹当前模型.pending = false;
                    }
                    轨迹需要刷新 = true;
                    刷新当前会话信息();
                    if (待发送) {
                        启动排队发送();
                    } else if (需要刷新 && !有插入) {
                        loadHistory();
                        updateUsageFromHistory();
                    } else {
                        更新轨迹面板();
                    }
                    break;
                }
                case "cancelled":
                    待滚动 = true;
                    break;
            }
        } catch (JSONException ignored) {
        }
    }

    private boolean 停止收尾中() {
        return 停止等待 || 旧回合未收尾;
    }

    /** 停止/失败后是否还能续写：只看最后一条有意义的 UI 消息。
     * tool/tool 输出/user 结尾都不能续写，避免把工具气泡当成 assistant。 */
    private int 尾部消息角色() {
        for (int 索引 = messages.size() - 1; 索引 >= 0; 索引--) {
            int 角色 = messages.get(索引).role;
            if (角色 == Message.ERROR || 角色 == Message.PROCESS ||
                    角色 == Message.DIFF) {
                continue;
            }
            return 角色;
        }
        return -1;
    }

    @Override
    public String onPermission(String sessionId, String tool, String args) {
        synchronized (授权锁) {
            if (stopping || isFinishing()) {
                return 权限结果(false, "agent is stopping");
            }
            return 执行授权(sessionId, tool, args);
        }
    }

    private String 执行授权(String sessionId, String tool, String args) {
        if (!AndroidUiHost.has("ui.android.permission")) {
            return 权限结果(false, "授权 UI 插件未启用");
        }
        CountDownLatch latch = new CountDownLatch(1);
        AtomicBoolean allowed = new AtomicBoolean(false);
        AtomicReference<String> 反馈 = new AtomicReference<>("");
        取消授权 = false;
        permissionLatch = latch;
        String shownArgs = args == null ? "{}" : args;
        if (shownArgs.length() > 1200) shownArgs = shownArgs.substring(0, 1200) + "…";
        final String dialogArgs = shownArgs;
        boolean 后台会话 = sessionId != null && !sessionId.isEmpty() &&
                !sessionId.equals(当前会话ID);
        String 标题 = 后台会话 ? "后台会话请求工具授权" : "允许工具运行？";
        PowerManager 电源 = (PowerManager) getSystemService(POWER_SERVICE);
        boolean 屏幕关闭 = 电源 != null && !电源.isInteractive();
        if (!AgentRuntimeHost.get().isUiVisible() || 屏幕关闭) {
            AgentNotifications.权限请求(this, tool);
        }
        main.post(() -> {
            if (取消授权 || permissionLatch != latch) {
                latch.countDown();
                return;
            }
            LinearLayout 内容 = new LinearLayout(this);
            内容.setOrientation(LinearLayout.VERTICAL);
            内容.setPadding(dp(20), dp(8), dp(20), dp(4));
            TextView 说明 = new TextView(this);
            说明.setText(tool + "\n\n" + dialogArgs);
            说明.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
            说明.setTextColor(MaterialColors.getColor(this,
                    com.google.android.material.R.attr.colorOnSurfaceVariant,
                    Color.LTGRAY));
            说明.setTextIsSelectable(true);
            说明.setMaxLines(10);
            说明.setEllipsize(TextUtils.TruncateAt.END);
            内容.addView(说明, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
            EditText 输入 = new EditText(this);
            输入.setHint("给模型的说明或问题；点“发送给模型”会拒绝本次工具");
            输入.setInputType(InputType.TYPE_CLASS_TEXT |
                    InputType.TYPE_TEXT_FLAG_MULTI_LINE);
            输入.setMinLines(2);
            输入.setMaxLines(4);
            输入.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
            输入.setPadding(0, dp(8), 0, 0);
            内容.addView(输入, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
            AlertDialog 对话框 = new MaterialAlertDialogBuilder(this)
                    .setTitle(标题)
                    .setView(内容)
                    .setPositiveButton("允许", (d, w) -> {
                        allowed.set(true);
                        latch.countDown();
                    })
                    .setNegativeButton("拒绝", (d, w) -> {
                        allowed.set(false);
                        latch.countDown();
                    })
                    .setNeutralButton("发送给模型", null)
                    .setCancelable(false)
                    .create();
            对话框.setOnShowListener(d -> 对话框.getButton(
                    android.content.DialogInterface.BUTTON_NEUTRAL)
                    .setOnClickListener(v -> {
                        String 文本 = 输入.getText() == null ? ""
                                : 输入.getText().toString().trim();
                        if (文本.isEmpty()) {
                            Toast.makeText(this, "请先输入要发送给模型的内容",
                                    Toast.LENGTH_SHORT).show();
                            return;
                        }
                        反馈.set(文本);
                        allowed.set(false);
                        latch.countDown();
                        对话框.dismiss();
                    }));
            permissionDialog = 对话框;
            对话框.show();
        });
        try {
            if (!latch.await(5, TimeUnit.MINUTES)) {
                return 权限结果(false, "");
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return 权限结果(false, "");
        } finally {
            AgentNotifications.清除权限请求(this);
            AlertDialog 待关闭 = permissionDialog;
            if (permissionLatch == latch) {
                permissionLatch = null;
                permissionDialog = null;
            }
            if (待关闭 != null) {
                main.post(() -> {
                    if (待关闭.isShowing()) {
                        待关闭.dismiss();
                    }
                });
            }
        }
        return 权限结果(allowed.get(), 反馈.get());
    }

    private static String 权限结果(boolean 允许, String 消息) {
        try {
            JSONObject 结果 = new JSONObject();
            结果.put("allow", 允许);
            结果.put("message", 消息 == null ? "" : 消息);
            return 结果.toString();
        } catch (JSONException 忽略) {
            return "{\"allow\":false,\"message\":\"\"}";
        }
    }

    @Override
    public String onAskUser(String sessionId, String question,
                            String placeholder, String optionsJson,
                            boolean multiple) {
        if (!AndroidUiHost.has("ui.android.ask_user")) {
            return null;
        }
        if (提问Latch != null) {
            return null;
        }
        List<String> 选项列表 = new ArrayList<>();
        try {
            JSONArray 选项数组 = new JSONArray(
                    optionsJson == null || optionsJson.isEmpty()
                            ? "[]" : optionsJson);
            int 数量 = Math.min(选项数组.length(), 12);
            for (int 索引 = 0; 索引 < 数量; 索引++) {
                String 选项 = 选项数组.optString(索引, "").trim();
                if (!选项.isEmpty()) {
                    选项列表.add(选项);
                }
            }
        } catch (JSONException 忽略) {
        }
        boolean 有选项 = !选项列表.isEmpty();
        CountDownLatch latch = new CountDownLatch(1);
        AtomicReference<String> 回答 = new AtomicReference<>(null);
        提问Latch = latch;
        boolean 后台会话 = sessionId != null && !sessionId.isEmpty() &&
                !sessionId.equals(当前会话ID);
        String 标题 = 后台会话 ? "后台会话的模型提问" : "模型向你提问";
        main.post(() -> {
            if (提问Latch != latch) {
                latch.countDown();
                return;
            }
            LinearLayout 内容 = new LinearLayout(this);
            内容.setOrientation(LinearLayout.VERTICAL);
            内容.setPadding(dp(20), dp(8), dp(20), dp(4));
            TextView 问题 = new TextView(this);
            问题.setText(question == null ? "" : question);
            问题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
            问题.setTextColor(MaterialColors.getColor(this,
                    com.google.android.material.R.attr.colorOnSurface,
                    Color.WHITE));
            问题.setTextIsSelectable(true);
            问题.setLineSpacing(dp(2), 1f);
            问题.setMaxLines(12);
            问题.setEllipsize(TextUtils.TruncateAt.END);
            内容.addView(问题, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));

            final RadioGroup 单选组 = 有选项 && !multiple
                    ? new RadioGroup(this) : null;
            final List<CheckBox> 多选控件 = new ArrayList<>();
            final EditText 输入 = new EditText(this);
            if (有选项) {
                TextView 提示 = new TextView(this);
                提示.setText(multiple ? "可多选" : "请选择一项");
                提示.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
                提示.setTextColor(MaterialColors.getColor(this,
                        com.google.android.material.R.attr.colorOnSurfaceVariant,
                        Color.LTGRAY));
                提示.setPadding(0, dp(4), 0, dp(2));
                内容.addView(提示);
                ScrollView 滚动 = new ScrollView(this);
                LinearLayout 选项容器 = new LinearLayout(this);
                选项容器.setOrientation(LinearLayout.VERTICAL);
                if (multiple) {
                    for (String 选项 : 选项列表) {
                        CheckBox 框 = new CheckBox(this);
                        框.setText(选项);
                        框.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
                        框.setPadding(dp(4), dp(4), dp(4), dp(4));
                        多选控件.add(框);
                        选项容器.addView(框, new LinearLayout.LayoutParams(
                                ViewGroup.LayoutParams.MATCH_PARENT,
                                ViewGroup.LayoutParams.WRAP_CONTENT));
                    }
                } else {
                    单选组.setOrientation(LinearLayout.VERTICAL);
                    for (String 选项 : 选项列表) {
                        RadioButton 按钮 = new RadioButton(this);
                        按钮.setId(View.generateViewId());
                        按钮.setText(选项);
                        按钮.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
                        按钮.setPadding(dp(4), dp(4), dp(4), dp(4));
                        单选组.addView(按钮, new LinearLayout.LayoutParams(
                                ViewGroup.LayoutParams.MATCH_PARENT,
                                ViewGroup.LayoutParams.WRAP_CONTENT));
                    }
                    选项容器.addView(单选组, new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.MATCH_PARENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT));
                }
                滚动.addView(选项容器, new ViewGroup.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));
                int 高度 = Math.min(dp(220),
                        dp(42) * 选项列表.size() + dp(6));
                内容.addView(滚动, new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, 高度));
            }
            输入.setInputType(InputType.TYPE_CLASS_TEXT |
                    InputType.TYPE_TEXT_FLAG_MULTI_LINE);
            输入.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
            输入.setPadding(0, dp(8), 0, 0);
            if (有选项) {
                输入.setHint("也可以输入自己的回答（可选）");
                输入.setMinLines(1);
                输入.setMaxLines(3);
            } else {
                输入.setHint(placeholder == null || placeholder.isEmpty()
                        ? "输入回答" : placeholder);
                输入.setMinLines(2);
                输入.setMaxLines(6);
            }
            内容.addView(输入, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));

            AlertDialog 对话框 = new MaterialAlertDialogBuilder(this)
                    .setTitle(标题)
                    .setView(内容)
                    .setPositiveButton("发送", null)
                    .setNegativeButton("取消", (d, w) -> {
                        回答.set(null);
                        latch.countDown();
                    })
                    .setOnCancelListener(d -> {
                        回答.set(null);
                        latch.countDown();
                    })
                    .setCancelable(true)
                    .create();
            对话框.setOnShowListener(d -> 对话框.getButton(
                    android.content.DialogInterface.BUTTON_POSITIVE)
                    .setOnClickListener(v -> {
                        String 文本 = "";
                        String 自定义 = 输入.getText() == null ? ""
                                : 输入.getText().toString().trim();
                        if (有选项) {
                            List<String> 已选 = new ArrayList<>();
                            if (multiple) {
                                for (CheckBox 框 : 多选控件) {
                                    if (框.isChecked()) {
                                        已选.add(框.getText().toString());
                                    }
                                }
                            } else {
                                int 选中 = 单选组 == null
                                        ? -1 : 单选组.getCheckedRadioButtonId();
                                if (选中 >= 0) {
                                    RadioButton 按钮 =
                                            单选组.findViewById(选中);
                                    if (按钮 != null) {
                                        已选.add(按钮.getText().toString());
                                    }
                                }
                            }
                            if (已选.isEmpty() && 自定义.isEmpty()) {
                                Toast.makeText(this, "请选择或输入回答",
                                        Toast.LENGTH_SHORT).show();
                                return;
                            }
                            if (已选.isEmpty()) {
                                文本 = 自定义;
                            } else {
                                文本 = TextUtils.join("、", 已选);
                                if (!自定义.isEmpty()) {
                                    文本 += "\n补充：" + 自定义;
                                }
                            }
                        } else {
                            文本 = 自定义;
                            if (文本.isEmpty()) {
                                Toast.makeText(this, "请输入回答",
                                        Toast.LENGTH_SHORT).show();
                                return;
                            }
                        }
                        回答.set(文本);
                        latch.countDown();
                        对话框.dismiss();
                    }));
            提问对话框 = 对话框;
            对话框.show();
        });
        try {
            if (!latch.await(30, TimeUnit.MINUTES)) {
                return null;
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return null;
        } finally {
            AlertDialog 待关闭 = 提问对话框;
            if (提问Latch == latch) {
                提问Latch = null;
                提问对话框 = null;
            }
            if (待关闭 != null) {
                main.post(() -> {
                    if (待关闭.isShowing()) {
                        待关闭.dismiss();
                    }
                });
            }
        }
        return 回答.get();
    }

    private void setRunning(boolean value) {
        running = value;
        if (value && 继续生成按钮 != null) {
            继续生成按钮.setVisibility(View.GONE);
        }
        if (!value) {
            main.removeCallbacks(等待模型提示);
            main.removeCallbacks(停止超时任务);
            if (adapter != null) {
                adapter.setStreaming(false);
                adapter.setStatus(null);
                收起推理消息();
            }
        }
        更新发送按钮状态();
    }

    private void 执行待执行操作(Runnable 操作, int 尝试) {
        if (操作 == null) {
            return;
        }
        /* nativeBusy 是同步 IPC，宿主忙时每次最多等 2 秒；放到工作线程，
         * 避免“停止并切换会话/删除会话”把主线程卡住。 */
        命令执行器.execute(() -> {
            boolean 忙 = AgentBridge.nativeBusy();
            main.post(() -> {
                if (忙 && 尝试 < 60) {
                    main.postDelayed(() -> 执行待执行操作(操作, 尝试 + 1), 80);
                } else {
                    操作.run();
                }
            });
        });
    }

    void scrollToBottom() {
        if (!跟随底部 || adapter == null || recycler == null) {
            return;
        }
        if (adapter.totalSize() == 0) return;
        滚动重试 = 0;
        recycler.post(this::对齐最后一条);
        recycler.postDelayed(() -> {
            if (跟随底部) {
                滚动重试 = 0;
                对齐最后一条();
            }
        }, 80);
    }

    private void 对齐最后一条() {
        if (!跟随底部 || 滚动重试++ > 4) {
            return;
        }
        int 最后 = Math.max(0, adapter.totalSize() - 1);
        RecyclerView.LayoutManager 布局 = recycler.getLayoutManager();
        if (!(布局 instanceof LinearLayoutManager)) {
            recycler.scrollToPosition(最后);
            return;
        }
        LinearLayoutManager 线性 = (LinearLayoutManager) 布局;
        View 子视图 = 线性.findViewByPosition(最后);
        if (子视图 == null) {
            线性.scrollToPositionWithOffset(最后, 0);
            recycler.post(this::对齐最后一条);
            return;
        }
        int 可视底部 = recycler.getHeight() - recycler.getPaddingBottom();
        int 差值 = 线性.getDecoratedBottom(子视图) - 可视底部;
        if (差值 > 0) {
            recycler.scrollBy(0, 差值);
            recycler.post(this::对齐最后一条);
            return;
        }
        if (回到底部 != null) {
            回到底部.setVisibility(View.GONE);
        }
    }

    private String currentProfileName() {
        return config == null ? "" : config.optString("current_profile", "");
    }

    private JSONObject currentProfile() {
        if (config == null) return null;
        JSONArray profiles = config.optJSONArray("profiles");
        if (profiles == null) return null;
        String name = currentProfileName();
        for (int i = 0; i < profiles.length(); i++) {
            JSONObject profile = profiles.optJSONObject(i);
            if (profile != null && name.equals(profile.optString("name"))) {
                return profile;
            }
        }
        return profiles.optJSONObject(0);
    }

    private JSONObject profileByName(String name) {
        if (config == null || name == null || name.isEmpty()) return null;
        JSONArray profiles = config.optJSONArray("profiles");
        if (profiles == null) return null;
        for (int i = 0; i < profiles.length(); i++) {
            JSONObject profile = profiles.optJSONObject(i);
            if (profile != null && name.equals(profile.optString("name"))) {
                return profile;
            }
        }
        return null;
    }

    private void updateChips() {
        if (config == null) return;
        if (modelChip == null || thinkingChip == null || modeChip == null) {
            return;
        }
        String model = 有会话模型
                ? 会话模型名称 : config.optString("model", "未配置");
        modelChip.setText("模型 · " + truncate(model, 14));
        modelChip.setContentDescription("模型 " + model);
        String thinking = 有会话模型 && !会话思考强度.isEmpty()
                ? 会话思考强度 : config.optString("reasoning_effort", "auto");
        JSONObject 档位来源 = 有会话模型
                ? profileByName(会话模型档案) : currentProfile();
        if (档位来源 == null) {
            档位来源 = currentProfile();
        }
        思考档位 档位 = 取思考档位(档位来源);
        int thinkingIndex = 0;
        for (int 索引 = 0; 索引 < 档位.值.length; 索引++) {
            if (档位.值[索引].equals(thinking)) {
                thinkingIndex = 索引;
                break;
            }
        }
        String thinkingLabel = 档位.标签[thinkingIndex];
        thinkingChip.setText("思考 · " + thinkingLabel);
        thinkingChip.setContentDescription("思考强度 " + thinkingLabel);
        String mode = config.optString("work_mode", "auto");
        int modeIndex = indexOf(MODE_VALUES, mode);
        String modeLabel = MODE_LABELS[Math.max(0, modeIndex)];
        modeChip.setText("模式 · " + modeLabel);
        modeChip.setContentDescription("工作模式 " + modeLabel);
    }

    private static int indexOf(String[] values, String value) {
        for (int i = 0; i < values.length; i++) {
            if (values[i].equals(value)) return i;
        }
        return 0;
    }

    static String truncate(String text, int max) {
        return text.length() <= max ? text : text.substring(0, max - 1) + "…";
    }

    void showModelMenu() {
        if (running) {
            Toast.makeText(this, "请求进行中，停止后可切换模型",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        if (config == null) return;
        JSONArray profiles = config.optJSONArray("profiles");
        if (profiles == null || profiles.length() == 0) return;
        String[] names = new String[profiles.length()];
        String current = 有会话模型 ? 会话模型档案 : currentProfileName();
        int checked = 0;
        for (int i = 0; i < profiles.length(); i++) {
            JSONObject profile = profiles.optJSONObject(i);
            names[i] = profile == null ? "未命名" : profile.optString("name", "未命名");
            if (names[i].equals(current)) checked = i;
        }
        new MaterialAlertDialogBuilder(this)
                .setTitle("模型档案")
                .setSingleChoiceItems(names, checked, (dialog, which) -> {
                    if (草稿会话 || 当前会话ID.isEmpty()) {
                        草稿模型档案 = names[which];
                        草稿思考强度 = "";
                        刷新会话模型();
                    } else {
                        final String 会话 = 当前会话ID;
                        final String 档案 = names[which];
                        dialog.dismiss();
                        命令执行器.execute(() -> {
                            boolean ok = AgentBridge.nativeSetSessionModel(
                                    会话, 档案, "");
                            main.post(() -> {
                                if (isFinishing() || isDestroyed()) {
                                    return;
                                }
                                if (!ok) {
                                    Toast.makeText(this,
                                            "当前会话运行中，停止后才能切换模型",
                                            Toast.LENGTH_SHORT).show();
                                    return;
                                }
                                刷新会话模型();
                            });
                        });
                        return;
                    }
                    dialog.dismiss();
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void applyProfileToTop(JSONObject profile) {
        if (config == null || profile == null) return;
        try {
            config.put("provider", profile.optString("provider",
                    config.optString("provider", "")));
            config.put("base_url", profile.optString("base_url",
                    config.optString("base_url", "")));
            config.put("model", profile.optString("model",
                    config.optString("model", "")));
            config.put("api_key", profile.optString("api_key",
                    config.optString("api_key", "")));
            config.put("context_window", profile.optLong("context_window", 0));
            long maxTokens = profile.optLong("max_tokens", 0);
            if (maxTokens > 0) config.put("max_tokens", maxTokens);
            config.put("reasoning_effort", profile.optString("reasoning_effort",
                    config.optString("reasoning_effort", "auto")));
            String profileName = profile.optString("name", "");
            if (!profileName.isEmpty()) {
                config.put("current_profile", profileName);
            }
        } catch (JSONException ignored) {
        }
    }

    void showThinkingMenu() {
        if (running) {
            Toast.makeText(this, "请求进行中，停止后可调整思考强度",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        String 当前值 = 有会话模型 && !会话思考强度.isEmpty()
                ? 会话思考强度 : (config == null ? "auto"
                : config.optString("reasoning_effort", "auto"));
        JSONObject 档位来源 = 有会话模型
                ? profileByName(会话模型档案) : currentProfile();
        if (档位来源 == null) {
            档位来源 = currentProfile();
        }
        思考档位 档位 = 取思考档位(档位来源);
        int checked = 0;
        for (int 索引 = 0; 索引 < 档位.值.length; 索引++) {
            if (档位.值[索引].equals(当前值)) {
                checked = 索引;
                break;
            }
        }
        new MaterialAlertDialogBuilder(this)
                .setTitle("思考强度")
                .setSingleChoiceItems(档位.标签, checked, (dialog, which) -> {
                    String 值 = 档位.值[which];
                    if (草稿会话 || 当前会话ID.isEmpty()) {
                        草稿思考强度 = 值;
                        刷新会话模型();
                    } else {
                        String 档案 = 会话模型档案.isEmpty()
                                ? currentProfileName() : 会话模型档案;
                        if (!AgentBridge.nativeSetSessionModel(
                                当前会话ID, 档案, 值)) {
                            Toast.makeText(this, "当前会话运行中，停止后才能调整思考强度",
                                    Toast.LENGTH_SHORT).show();
                            return;
                        }
                        刷新会话模型();
                    }
                    dialog.dismiss();
                })
                .setNegativeButton("取消", null)
                .show();
    }

    void showModeMenu() {
        if (running) {
            Toast.makeText(this, "请求进行中，停止后可切换模式",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        int checked = indexOf(MODE_VALUES,
                config == null ? "auto" : config.optString("work_mode", "auto"));
        new MaterialAlertDialogBuilder(this)
                .setTitle("工作模式")
                .setSingleChoiceItems(MODE_LABELS, checked, (dialog, which) -> {
                    putActive("work_mode", MODE_VALUES[which]);
                    applyConfig(true);
                    dialog.dismiss();
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void putActive(String key, String value) {
        if (config == null) return;
        try {
            config.put(key, value);
            JSONObject profile = currentProfile();
            if (profile != null) profile.put(key, value);
        } catch (JSONException ignored) {
        }
    }

    private void applyConfig(boolean refresh) {
        if (config == null || running || isFinishing() || isDestroyed()) {
            return;
        }
        final String 配置JSON = config.toString();
        命令执行器.execute(() -> {
            boolean ok = AgentBridge.nativeApplyConfig(配置JSON);
            main.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                if (!ok) {
                    Toast.makeText(this, "配置应用失败",
                            Toast.LENGTH_LONG).show();
                    return;
                }
                loadConfigAsync();
                if (refresh) {
                    // Reloaded agent keeps its session; history is still valid.
                    scrollToBottom();
                }
            });
        });
    }

    private static Message.Usage 解析用量(JSONObject 对象) {
        Message.Usage 用量 = new Message.Usage();
        if (对象 == null) {
            return 用量;
        }
        用量.input = 对象.optLong("input", 0);
        用量.output = 对象.optLong("output", 0);
        用量.cacheRead = 对象.optLong("cache_read", 0);
        用量.cacheWrite = 对象.optLong("cache_write", 0);
        用量.cacheRate = 对象.optDouble("cache_rate", 0);
        用量.cacheValid = 对象.optBoolean("cache_valid", false);
        用量.firstTokenMs = 对象.optLong("first_token_ms", 0);
        用量.generationMs = 对象.optLong("generation_ms", 0);
        用量.totalMs = 对象.optLong("total_ms", 0);
        用量.estimated = 对象.optBoolean("estimated", false);
        用量.valid = 对象.optBoolean("valid", true);
        JSONArray 分类 = 对象.optJSONArray("categories");
        if (分类 != null) {
            for (int 索引 = 0;
                 索引 < 用量.categories.length && 索引 < 分类.length();
                 索引++) {
                用量.categories[索引] = 分类.optLong(索引, 0);
            }
        }
        return 用量;
    }

    private void updateUsageFromHistory() {
        Message.Usage 最新 = null;
        for (Message message : messages) {
            if (message.usage != null) {
                最新 = message.usage;
            }
        }
        if (最新 != null) {
            chat.inputTokens = 最新.input;
            chat.outputTokens = 最新.output;
            chat.cacheReadTokens = 最新.cacheRead;
            chat.cacheWriteTokens = 最新.cacheWrite;
            chat.cacheValid = 最新.valid && 最新.cacheValid;
            chat.cacheRate = chat.cacheValid ? 最新.cacheRate : 0;
            chat.tokensPerSecond = 最新.generationMs > 0 && 最新.output > 0
                    ? 最新.output * 1000.0 / 最新.generationMs : 0.0;
            System.arraycopy(最新.categories, 0, chat.categoryTokens, 0,
                    chat.categoryTokens.length);
            if (chat.contextWindow <= 0 && config != null) {
                chat.contextWindow = config.optLong("context_window", 0);
            }
            updateUsageRing();
            return;
        }
        /* 没有 provider 用量时不再由 UI 估算 token；用量/分类由 C 侧
         * context.usage 通过事件提供。 */
        重置用量显示();
    }

    private void 重置用量显示() {
        chat.inputTokens = 0;
        chat.outputTokens = 0;
        chat.cacheReadTokens = 0;
        chat.cacheWriteTokens = 0;
        chat.cacheRate = 0;
        chat.cacheValid = false;
        chat.tokensPerSecond = 0.0;
        java.util.Arrays.fill(chat.categoryTokens, 0);
        updateUsageRing();
    }

    private void 请求净文件摘要() {
        final int 代 = 摘要代;
        main.postDelayed(() -> {
            if (代 == 摘要代) {
                生成本轮文件摘要();
            }
        }, 2500);
    }

    /** 历史 JSONL 只有 role=diff；重开会话时按回合聚合成“本轮修改”卡片。 */
    private static void 追加历史文件摘要(List<Message> 目标,
                                     Map<String, int[]> 变更,
                                     Map<String, StringBuilder> 差异) {
        if (变更.isEmpty()) {
            return;
        }
        List<Message.FileChange> 列表 = new ArrayList<>();
        for (Map.Entry<String, int[]> 项 : 变更.entrySet()) {
            StringBuilder 文本 = 差异.get(项.getKey());
            列表.add(new Message.FileChange(项.getKey(),
                    项.getValue()[0], 项.getValue()[1],
                    文本 == null ? "" : 文本.toString()));
        }
        目标.add(Message.fileSummary(列表));
    }

    private List<Message.FileChange> 本轮变更列表() {        Map<String, String> 历史差异 = new LinkedHashMap<>();
        for (Map.Entry<String, StringBuilder> 项 : 本轮差异序列.entrySet()) {
            历史差异.put(项.getKey(), 项.getValue().toString());
        }
        List<Message.FileChange> 变更 = new ArrayList<>();
        for (Map.Entry<String, int[]> 项 : 本轮文件变更.entrySet()) {
            String 差异 = 历史差异.get(项.getKey());
            if (差异 == null) {
                差异 = 本轮差异文本.get(项.getKey());
            }
            变更.add(new Message.FileChange(项.getKey(),
                    项.getValue()[0], 项.getValue()[1], 差异));
        }
        return 变更;
    }

    /** 生成或原地刷新“本轮修改”卡片。observe 的 diff 可能在 done 之后
     * 陆续到达；不能只在 done 后 2.5 秒生成一次，否则后到的文件不会进卡片。 */
    private void 刷新本轮修改摘要() {
        List<Message.FileChange> 变更 = 本轮变更列表();
        if (变更.isEmpty()) {
            return;
        }
        Message 摘要 = Message.fileSummary(变更);
        int 索引 = 本轮摘要 == null ? -1 : messages.indexOf(本轮摘要);
        if (索引 >= 0) {
            messages.set(索引, 摘要);
            adapter.update(索引);
        } else {
            messages.add(摘要);
            adapter.add(messages.get(messages.size() - 1));
        }
        本轮摘要 = 摘要;
        待滚动 = true;
        scrollToBottom();
    }

    private void 生成本轮文件摘要() {
        刷新本轮修改摘要();
    }

    /** 用检查点净差异补齐当前回合的 diff。旁路记录缺失时（旧版本回合、
     * 旁路文件清理）至少让“工作过程”和“本轮修改”恢复文件修改，并把
     * 结果写回旁路，后续重开不再依赖“最新检查点”。 */
    private static int[] 统计差异(String 差异) {
        int 增加 = 0;
        int 删除 = 0;
        String[] 行 = 差异.split("\n");
        for (String 当前 : 行) {
            if (当前.startsWith("+") && !当前.startsWith("+++")) {
                增加++;
            } else if (当前.startsWith("-") && !当前.startsWith("---")) {
                删除++;
            }
        }
        return new int[]{增加, 删除};
    }

    private void updateUsageRing() {
        usagePanel.updateRing();
    }

    void showUsage() {
        usagePanel.show();
    }

    public boolean 是否当前会话(String id) {
        return id == null || id.isEmpty() || id.equals(当前会话ID);
    }

    @Override
    protected void onPause() {
        AgentRuntimeHost.get().setUiVisible(false);
        super.onPause();
    }

    @Override
    protected void onResume() {
        super.onResume();
        AgentRuntimeHost.get().setUiVisible(true);
        AgentNotifications.清除权限请求(this);
        检查后台模式反馈();
        if (!AgentRuntimeHost.hostAlive(this)) {
            new Thread(() -> {
                AgentBridge.nativeShutdown();
                boolean 成功 = AgentRuntimeHost.ensureStarted(this);
                boolean 项目已恢复 = 成功 && 同步宿主工作区();
                runOnUiThread(() -> {
                    if (!成功) {
                        Toast.makeText(this, "后台模式宿主启动失败",
                                Toast.LENGTH_LONG).show();
                        return;
                    }
                    if (isFinishing() || isDestroyed()) {
                        return;
                    }
                    AgentRuntimeHost.get().attach(this);
                    if (!项目已恢复) {
                        Toast.makeText(this, "项目工作区恢复失败",
                                Toast.LENGTH_LONG).show();
                    }
                    loadConfig();
                    loadHistory();
                    刷新当前会话信息();
                });
            }, "resume-host-start").start();
        }
        String 当前后台模式 = AgentRuntimeHost.mode(this);
        if ("root".equals(当前后台模式)) {
            AgentForegroundService.stop(this);
        } else if (AgentRuntimeHost.backgroundEnabled(this)) {
            if (!AgentForegroundService.start(this)) {
                AgentRuntimeHost.setBackgroundEnabled(this, false);
            }
        }
        if (config != null) {
            /* nativeConfig 会等宿主回复；host 忙时不能卡住主线程，否则
             * 无障碍的 getRoot/手势回调（依赖主线程）会一起卡死。 */
            new Thread(() -> {
                loadConfig();
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) {
                        return;
                    }
                    updateChips();
                    updateUsageRing();
                });
            }, "resume-config").start();
        }
        if (recycler != null) {
            recycler.post(() -> {
                recycler.clearFocus();
                重置文本选择(recycler);
            });
        }
    }

    private void 检查后台模式反馈() {
        if (后台模式检查中 ||
                !"root".equals(AgentRuntimeHost.mode(this)) ||
                root失效已提示) {
            return;
        }
        后台模式检查中 = true;
        new Thread(() -> {
            boolean 可用 = RootCheck.available();
            runOnUiThread(() -> {
                后台模式检查中 = false;
                if (可用) {
                    root失效已提示 = false;
                    return;
                }
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                root失效已提示 = true;
                显示Root失效对话框();
            });
        }, "root-permission-check").start();
    }

    private void 显示Root失效对话框() {
        new MaterialAlertDialogBuilder(this)
                .setTitle("Root 权限已失效")
                .setMessage("当前是 Root 后台模式，但 App 已经无法获得 root。\n\n" +
                        "请重新在 KSU 中给 dev.androidagent 授予 root，或切换到其他模式。" +
                        "切换模式会重启宿主，正在执行的回合会中断。")
                .setPositiveButton("重新检测", (dialog, which) -> {
                    root失效已提示 = false;
                    检查后台模式反馈();
                })
                .setNeutralButton("切换到普通模式",
                        (dialog, which) -> 切换后台模式("normal"))
                .setNegativeButton("取消", null)
                .setCancelable(false)
                .show();
    }

    private void 切换后台模式(String 模式) {
        Toast.makeText(this, "正在切换后台模式…", Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            AgentBridge.nativeCancel();
            AgentBridge.nativeShutdown();
            try {
                Thread.sleep(800);
            } catch (InterruptedException ignored) {
            }
            java.io.File 目录 = getFilesDir();
            new java.io.File(目录, "host.pid").delete();
            new java.io.File(目录, "host-ui.sock").delete();
            new java.io.File(目录, "host.lock").delete();
            AgentRuntimeHost.preferences(this).edit()
                    .putString("mode", 模式).apply();
            runOnUiThread(() -> {
                Intent 重启 = new Intent(this, NativeAgentActivity.class);
                重启.addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP |
                        Intent.FLAG_ACTIVITY_NEW_TASK);
                finish();
                startActivity(重启);
            });
        }, "background-mode-switch").start();
    }

    private void 重置文本选择(View 视图) {
        if (视图 instanceof TextView) {
            TextView 文本 = (TextView) 视图;
            if (文本.isTextSelectable()) {
                文本.setTextIsSelectable(false);
                文本.setTextIsSelectable(true);
                文本.clearFocus();
            }
            return;
        }
        if (视图 instanceof ViewGroup) {
            ViewGroup 组 = (ViewGroup) 视图;
            for (int 索引 = 0; 索引 < 组.getChildCount(); 索引++) {
                重置文本选择(组.getChildAt(索引));
            }
        }
    }

    @Override
    protected void onDestroy() {
        running = false;
        stopping = true;
        BrowserControl.释放();
        main.removeCallbacks(等待模型提示);
        main.removeCallbacks(停止超时任务);
        main.removeCallbacks(内核泵);
        /* 延迟 Runnable 可能在 shutdownNow 之后触发。 */
        main.removeCallbacksAndMessages(null);
        if (后台任务面板 != null) {
            后台任务面板.dismiss();
            后台任务面板 = null;
        }
        if (感知面板 != null) {
            感知面板.dismiss();
            感知面板 = null;
        }
        AgentRuntimeHost.get().detach(this);
        AndroidUiHost.detachAll();
        取消授权对话框();
        命令执行器.shutdownNow();
        boolean 需关闭宿主 = !"root".equals(AgentRuntimeHost.mode(this)) &&
                !(AgentRuntimeHost.backgroundEnabled(this) &&
                  AgentForegroundService.running);
        if (需关闭宿主) {
            /* 先停止 pump，否则 nativeShutdown 后 1.5 秒又被自动拉起。 */
            AgentRuntimeHost.get().stopPump();
            AgentBridge.nativeShutdown();
        }
        super.onDestroy();
    }

    /** UI 插件只按 C 内核的启用结果挂接视图，不解析依赖或冲突。 */
}
