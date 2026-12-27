package dev.androidagent;

import android.Manifest;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.database.ContentObserver;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Locale;

/**
 * 进程级 Agent 回调宿主。
 *
 * Activity 只是可替换的 UI；root 模式下宿主和这个对象在 App UI 进程被杀后
 * 仍然属于 root 宿主进程，重新打开 App 时重新 attach 即可。
 */
public final class AgentRuntimeHost implements AgentBridge.Listener {
    private static final String PREFS = "agent_background";
    private static final String KEY_MODE = "mode";
    private static final String KEY_AUTO_APPROVE = "auto_approve";
    private static final String KEY_ENABLED = "enabled";
    private static final String KEY_DEVICE_ENABLED = "device_enabled";
    private static final String KEY_SENSE_ENABLED = "sense_enabled";
    public static final String DEVICE_ACCESSIBILITY = "accessibility";
    public static final String DEVICE_CLASSIC = "adb-classic";
    public static final String DEVICE_WIRELESS = "adb-wireless";
    public static final String DEVICE_ROOT = "root";
    private static final AgentRuntimeHost INSTANCE = new AgentRuntimeHost();
    private static ContentObserver 无线调试观察者;
    private static AdbNsdDiscovery nsd发现;
    private static AdbNsdDiscovery 配对发现;
    private static volatile int 配对端口;
    private static volatile long 上次无线刷新;

    private final Handler main = new Handler(Looper.getMainLooper());
    private final StringBuilder 最近回复 = new StringBuilder();
    private volatile NativeAgentActivity ui;
    private volatile Context appContext;
    private volatile boolean uiVisible;
    private volatile boolean pumping;
    private volatile boolean wanted = true;
    private volatile boolean 重启中;
    private int 重启次数;
    private long 上次设备插件检查;
    private volatile boolean 设备插件检查中;
    private boolean autoApprove;

    private final Runnable pump = new Runnable() {
        @Override
        public void run() {
            if (!wanted) {
                pumping = false;
                return;
            }
            if (!AgentBridge.nativeInitialized()) {
                pumping = false;
                /* 宿主子进程可能被 LMK/异常杀掉，而 App 前台服务和通知卡片
                 * 还在；这里自动重建宿主，避免界面看起来“停止运行”但通知
                 * 还挂着。限定次数，避免 nativeInit 持续失败时无限重启。 */
                Context 上下文 = appContext;
                if (!重启中 && 上下文 != null && 重启次数 < 5) {
                    重启中 = true;
                    重启次数++;
                    main.postDelayed(() -> new Thread(() -> {
                        try {
                            if (!wanted) {
                                return;
                            }
                            ensureStarted(上下文);
                        } finally {
                            重启中 = false;
                            if (wanted && !AgentBridge.nativeInitialized()) {
                                startPump();
                            }
                        }
                    }, "agent-host-restart").start(), 1500);
                }
                return;
            }
            重启次数 = 0;
            Context 插件上下文 = appContext;
            if (插件上下文 != null && !设备插件检查中) {
                long 现在 = System.currentTimeMillis();
                if (现在 - 上次设备插件检查 >= 5000) {
                    上次设备插件检查 = 现在;
                    设备插件检查中 = true;
                    new Thread(() -> {
                        try {
                            确保设备插件启用(插件上下文);
                        } finally {
                            设备插件检查中 = false;
                        }
                    }, "device-plugin-watchdog").start();
                }
            }
            AgentBridge.nativePump();
            int delay = ui == null ? 100 : 8;
            main.postDelayed(this, delay);
        }
    };

    private AgentRuntimeHost() {
    }

    public static AgentRuntimeHost get() {
        return INSTANCE;
    }

    public NativeAgentActivity activity() {
        return ui;
    }

    /** 宿主启动时只同步采集状态；device.sense 插件由插件管理维护，
     * 不因感知总开关而启停。 */
    private static void 同步感知采集状态(Context context) {
        final boolean 目标 = senseEnabled(context);
        if (目标 && senseCategory(context, "audio", false)) {
            AudioSense.启动(context);
        } else {
            AudioSense.停止();
        }
        try {
            JSONObject 请求 = new JSONObject();
            请求.put("action", 目标 ? "configure" : "stop");
            DeviceSense.handle("sense_control", 请求);
        } catch (JSONException ignored) {
        }
    }

    public static synchronized boolean ensureStarted(Context context) {
        if (context == null) {
            return false;
        }
        INSTANCE.wanted = true;
        INSTANCE.appContext = context.getApplicationContext();
        INSTANCE.autoApprove = preferences(context).getBoolean(
                KEY_AUTO_APPROVE, false);
        准备界面助手(context);
        AgentBridge.setContext(context);
        RunLog.ensureStarted(context);
        AgentBridge.nativeSetRunLogPath(RunLog.currentPath());
        DeviceSense.ensureStarted(context);
        AgentBridge.copyPluginManifest(
                context.getFilesDir().getAbsolutePath());
        if (AgentBridge.nativeInitialized()) {
            INSTANCE.startPump();
            确保前端插件启用();
            确保设备插件启用(context);
            同步感知采集状态(context);
            监听无线调试(context);
            尝试开启无线调试(context);
            开始Nsd发现(context);
            return true;
        }
        String mode = preferences(context).getString(KEY_MODE, "normal");
        boolean root = "root".equals(mode);
        boolean 成功 = AgentBridge.nativeInit(
                context.getFilesDir().getAbsolutePath(), INSTANCE, root);
        if (成功) {
            INSTANCE.startPump();
            确保前端插件启用();
            确保设备插件启用(context);
            同步感知采集状态(context);
            监听无线调试(context);
            尝试开启无线调试(context);
            开始Nsd发现(context);
        } else {
            Log.e("AgentRuntimeHost", "nativeInit failed mode=" + mode);
        }
        return 成功;
    }

    /** App 进程被杀时，frontend.android 的 runner 会因 UI socket EOF 退出；
     * 宿主可能把它记为停用，而 nativeInit 复用还活着的宿主时不会重建配置。
     * 这里在每次 attach 前检查一次并重新启用，避免 UI 永远连不上。 */
    private static void 确保前端插件启用() {
        try {
            String json = AgentBridge.nativePlugins();
            if (json == null) {
                return;
            }
            JSONArray plugins = new JSONObject(json).optJSONArray("plugins");
            if (plugins == null) {
                return;
            }
            for (int 索引 = 0; 索引 < plugins.length(); 索引++) {
                JSONObject 项 = plugins.optJSONObject(索引);
                if (项 == null ||
                        !"frontend.android".equals(项.optString("id", ""))) {
                    continue;
                }
                if (!项.optBoolean("enabled", true)) {
                    AgentBridge.nativePluginSetEnabledResult(
                            "frontend.android", true);
                    Log.i("AgentRuntimeHost",
                            "re-enabled frontend.android after UI disconnect");
                }
                return;
            }
        } catch (Throwable 错误) {
            Log.w("AgentRuntimeHost", "frontend plugin check failed", 错误);
        }
    }

    /** tools.device 是设备控制/ADB 状态的必需插件。它可能因为一次 runner
     * 异常被宿主写进 disabled_plugins；这里在启动、打开开关和 5 秒看门狗
     * 里主动纠正，避免 ADB 状态和所有设备工具永久 -17。 */
    public static void 确保设备插件启用(Context context) {
        if (context == null) {
            return;
        }
        try {
            String json = AgentBridge.nativePlugins();
            if (json == null) {
                return;
            }
            JSONArray plugins = new JSONObject(json).optJSONArray("plugins");
            if (plugins == null) {
                return;
            }
            for (int 索引 = 0; 索引 < plugins.length(); 索引++) {
                JSONObject 项 = plugins.optJSONObject(索引);
                if (项 == null ||
                        !"tools.device".equals(项.optString("id", ""))) {
                    continue;
                }
                if (!项.optBoolean("enabled", true)) {
                    AgentBridge.nativePluginSetEnabledResult(
                            "tools.device", true);
                    Log.i("AgentRuntimeHost",
                            "re-enabled tools.device after runner failure");
                }
                return;
            }
        } catch (Throwable 错误) {
            Log.w("AgentRuntimeHost", "device plugin check failed", 错误);
        }
    }

    /** ADB 助手以 shell 身份运行。debug 版由 shell 用 run-as 读私有目录；
     * release 版 run-as 不可用，因此同时复制到外部私有目录，shell 可直接
     * 从 /sdcard/Android/data/<包名>/files 复制。 */
    private static void 准备界面助手(Context context) {
        File 内部 = new File(context.getFilesDir(), "aa-uiauto.jar");
        复制助手资源(context, 内部);
        File 外部目录 = context.getExternalFilesDir(null);
        if (外部目录 != null) {
            复制助手资源(context, new File(外部目录, "aa-uiauto.jar"));
        }
    }

    private static void 复制助手资源(Context context, File 目标) {
        try (InputStream 输入 = context.getAssets().open("aa-uiauto.jar");
             OutputStream 输出 = new FileOutputStream(目标)) {
            byte[] 缓冲 = new byte[8192];
            int 长度;
            while ((长度 = 输入.read(缓冲)) > 0) {
                输出.write(缓冲, 0, 长度);
            }
        } catch (Throwable 错误) {
            Log.w("AgentRuntimeHost", "uiauto asset copy failed: " + 目标,
                    错误);
        }
    }

    /** 无线调试关闭再打开后 adbd 的 TLS 端口会变化；监听系统设置，
     * 自动用 mDNS 重新发现端口并重连。 */
    private static synchronized void 监听无线调试(Context context) {
        if (无线调试观察者 != null) {
            return;
        }
        Context 应用 = context.getApplicationContext();
        Handler 主线程 = new Handler(应用.getMainLooper());
        无线调试观察者 = new ContentObserver(主线程) {
            @Override
            public void onChange(boolean 自己修改) {
                if (自己修改) {
                    return;
                }
                主线程.post(() -> new Thread(() ->
                        刷新无线端口(应用), "adb-wifi-port").start());
            }
        };
        应用.getContentResolver().registerContentObserver(
                Settings.Global.getUriFor("adb_wifi_enabled"),
                false, 无线调试观察者);
    }

    private static void 刷新无线端口(Context context) {
        long 现在 = System.currentTimeMillis();
        if (现在 - 上次无线刷新 < 2000) {
            return;
        }
        上次无线刷新 = 现在;
        try {
            Thread.sleep(1800);
        } catch (InterruptedException ignored) {
        }
        int 开启 = 0;
        try {
            开启 = Settings.Global.getInt(context.getContentResolver(),
                    "adb_wifi_enabled", 0);
        } catch (Throwable ignored) {
        }
        String 模式 = deviceMode(context);
        if (!deviceEnabled(context)) {
            return;
        }
        if (开启 != 1) {
            if (是无线模式(模式)) {
                AgentBridge.nativeDeviceTool("device_adb_config",
                        "{\"action\":\"offline\"}");
            }
            return;
        }
        if (!是无线模式(模式)) {
            return;
        }
        String 结果 = null;
        for (int 尝试 = 0; 尝试 < 2; 尝试++) {
            结果 = AgentBridge.nativeDeviceTool("device_adb_config",
                    "{\"action\":\"discover\"}");
            if (结果 != null && 结果.contains("\"status\":0")) {
                break;
            }
            try {
                Thread.sleep(1500);
            } catch (InterruptedException ignored) {
            }
        }
        if (结果 == null || !结果.contains("\"status\":0")) {
            /* 自写 mDNS 在部分 ROM 上不可用；用标准 NsdManager 再发现一次。 */
            开始Nsd发现(context);
            return;
        }
        AgentBridge.nativeDeviceTool("device_backend",
                "{\"mode\":\"adb\"}");
    }

    /** Shizuku 同款：有 WRITE_SECURE_SETTINGS 时直接打开无线调试，
     * 然后由 NsdManager 自动发现端口并连接。返回 null 表示已开启或无需处理。 */
    public static String 尝试开启无线调试(Context context) {
        return 尝试开启无线调试(context, false);
    }

    /** 配对流程不要求总开关已经打开：用户点开无线调试就是为了先完成配对。 */
    public static String 尝试开启无线调试ForPairing(Context context) {
        return 尝试开启无线调试(context, true);
    }

    private static String 尝试开启无线调试(Context context, boolean 配对流程) {
        if (context == null) {
            return "缺少应用上下文";
        }
        if (Build.VERSION.SDK_INT < 30) {
            return "系统版本低于 Android 11，不支持无线调试";
        }
        if (!是无线模式(deviceMode(context)) ||
                (!配对流程 && !deviceEnabled(context))) {
            return null;
        }
        if (无线调试开启(context)) {
            return null;
        }
        if (context.checkSelfPermission(
                android.Manifest.permission.WRITE_SECURE_SETTINGS) !=
                android.content.pm.PackageManager.PERMISSION_GRANTED) {
            Log.i("AgentRuntimeHost",
                    "wireless debugging is off; grant WRITE_SECURE_SETTINGS " +
                    "via adb/Shizuku to auto-enable");
            return "缺少 WRITE_SECURE_SETTINGS，无法自动开启无线调试";
        }
        try {
            android.content.ContentResolver cr =
                    context.getContentResolver();
            Settings.Global.putInt(cr, "adb_wifi_enabled", 1);
            Settings.Global.putInt(cr, Settings.Global.ADB_ENABLED, 1);
            Settings.Global.putLong(cr, "adb_allowed_connection_time", 0L);
            Log.i("AgentRuntimeHost", "auto-enabled wireless debugging");
        } catch (Throwable 错误) {
            Log.w("AgentRuntimeHost", "enable wireless debugging failed", 错误);
            return "开启无线调试失败：" + 错误.getMessage();
        }
        new Handler(Looper.getMainLooper()).postDelayed(() -> {
            开始Nsd发现(context);
        }, 1500);
        return null;
    }

    private static boolean 无线调试开启(Context context) {
        try {
            return Settings.Global.getInt(context.getContentResolver(),
                    "adb_wifi_enabled", 0) == 1;
        } catch (Throwable ignored) {
            return false;
        }
    }

    /** 启动系统 NsdManager 发现；找到端点后写入插件并重连。 */
    private static void 启动Nsd发现(Context context) {
        if (context == null || Build.VERSION.SDK_INT < 30) {
            return;
        }
        if (nsd发现 == null) {
            nsd发现 = new AdbNsdDiscovery(context);
        }
        Context 应用 = context.getApplicationContext();
        nsd发现.开始(应用, 端口 -> {
            new Thread(() -> {
                if (!AgentBridge.nativeInitialized() ||
                        !deviceEnabled(应用) ||
                        !是无线模式(deviceMode(应用))) {
                    return;
                }
                String 设置 = AgentBridge.nativeDeviceTool(
                        "device_adb_config",
                        "{\"action\":\"set_port\",\"host\":\"127.0.0.1\"," +
                                "\"port\":" + 端口 + "}");
                if (设置 == null || !设置.contains("\"status\":0")) {
                    Log.w("AgentRuntimeHost",
                            "nsd set_port failed: " + 设置);
                    return;
                }
                String 切换 = AgentBridge.nativeDeviceTool(
                        "device_backend", "{\"mode\":\"adb\"}");
                if (切换 != null && 切换.contains("\"status\":0")) {
                    setDeviceEnabled(应用, true);
                    /* 可能有旧的 mDNS 记录；这个端口能用就停止继续尝试，
                     * 避免后续过期端口把刚建立的连接覆盖掉。 */
                    if (nsd发现 != null) {
                        nsd发现.停止();
                    }
                }
                Log.i("AgentRuntimeHost", "nsd port " + 端口 +
                        " apply=" + 切换);
                RunLog.append("adb", "nsd port=" + 端口 +
                        " apply=" + (切换 == null ? "null" : 切换));
            }, "adb-nsd-port").start();
        });
    }

    /** 配对服务只在系统“与设备配对”弹窗打开时短暂广播；连接服务的
     * NsdManager 发现不能代替它。这里单独维护一个长时间配对发现，结果
     * 供配对通知/对话框直接使用，避免依赖原生 mDNS。 */
    public static synchronized void 开始配对发现(Context context) {
        if (context == null || Build.VERSION.SDK_INT < 30) {
            return;
        }
        配对端口 = 0;
        Context 应用 = context.getApplicationContext();
        if (配对发现 == null) {
            配对发现 = new AdbNsdDiscovery(应用, 60000);
        } else {
            配对发现.停止();
        }
        配对发现.开始(应用, AdbNsdDiscovery.配对服务类型,
                端口 -> 配对端口 = 端口);
    }

    public static int 配对端口() {
        return 配对端口;
    }

    public static void 记录配对端口(int 端口) {
        if (端口 > 0 && 端口 <= 65535) {
            配对端口 = 端口;
        }
    }

    public static void 清空配对端口() {
        配对端口 = 0;
    }

    /** 已配对但连接端口变化时，重新用 NsdManager 发现连接端口。 */
    public static void 重新发现无线端口(Context context) {
        开始Nsd发现(context);
    }

    /** Shizuku 同款 NsdManager 发现；找到端口后写入插件并重连。 */
    private static synchronized void 开始Nsd发现(Context context) {
        if (context == null || Build.VERSION.SDK_INT < 30 ||
                !是无线模式(deviceMode(context)) ||
                !deviceEnabled(context) ||
                !无线调试开启(context)) {
            return;
        }
        启动Nsd发现(context);
    }

    public static SharedPreferences preferences(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    public static String mode(Context context) {
        String 值 = preferences(context).getString(KEY_MODE, "normal");
        return "root".equals(值) ? "root" : "normal";
    }

    public static boolean autoApprove(Context context) {
        return preferences(context).getBoolean(KEY_AUTO_APPROVE, false);
    }

    public static boolean backgroundEnabled(Context context) {
        return preferences(context).getBoolean(KEY_ENABLED, false);
    }

    public static String deviceMode(Context context) {
        String 值 = preferences(context).getString("device_mode",
                DEVICE_WIRELESS);
        if (DEVICE_CLASSIC.equals(值) || DEVICE_WIRELESS.equals(值) ||
                DEVICE_ROOT.equals(值)) {
            return 值;
        }
        /* 设备控制不再使用无障碍；旧设置迁移到无线调试。 */
        return DEVICE_WIRELESS;
    }

    public static boolean 是ADB模式(String 模式) {
        return DEVICE_CLASSIC.equals(模式) || DEVICE_WIRELESS.equals(模式);
    }

    public static boolean 是无线模式(String 模式) {
        return DEVICE_WIRELESS.equals(模式);
    }

    /** 设备控制总开关，默认关闭。 */
    public static boolean deviceEnabled(Context context) {
        return preferences(context).getBoolean(KEY_DEVICE_ENABLED, false);
    }

    public static void setDeviceEnabled(Context context, boolean enabled) {
        preferences(context).edit().putBoolean(KEY_DEVICE_ENABLED, enabled)
                .apply();
    }

    public static void setBackgroundEnabled(Context context, boolean enabled) {
        preferences(context).edit().putBoolean(KEY_ENABLED, enabled).apply();
    }

    /** 设备感知总开关，默认关闭；插件状态在宿主启动时同步。 */
    public static boolean senseEnabled(Context context) {
        return preferences(context).getBoolean(KEY_SENSE_ENABLED, false);
    }

    public static void setSenseEnabled(Context context, boolean enabled) {
        preferences(context).edit().putBoolean(KEY_SENSE_ENABLED, enabled)
                .apply();
    }

    /** 单个感知类别的开关，默认开启；由 device.sense 的采集器读取。 */
    public static boolean senseCategory(Context context, String 类别,
                                        boolean 默认值) {
        return preferences(context).getBoolean("sense_" + 类别, 默认值);
    }

    public static void setSenseCategory(Context context, String 类别,
                                        boolean 开启) {
        preferences(context).edit().putBoolean("sense_" + 类别, 开启)
                .apply();
    }

    /** 模式前提：普通模式必须有通知权限；Root 模式需要 Root 授权。 */
    public static boolean backgroundPrerequisiteMet(Context context) {
        String mode = mode(context);
        if ("root".equals(mode)) {
            return RootCheck.available();
        }
        return notificationGranted(context);
    }

    public static boolean notificationGranted(Context context) {
        if (Build.VERSION.SDK_INT < 33) {
            return true;
        }
        return context.checkSelfPermission(
                Manifest.permission.POST_NOTIFICATIONS) ==
                PackageManager.PERMISSION_GRANTED;
    }

    /** host.pid 是实际进程；root 进程可能被 /proc hidepid 隐藏，用 kill(pid,0) 判断。 */
    public static boolean hostAlive(Context context) {
        java.io.File PID = new java.io.File(context.getFilesDir(), "host.pid");
        try (java.io.BufferedReader 读取 = new java.io.BufferedReader(
                new java.io.FileReader(PID))) {
            long 值 = Long.parseLong(读取.readLine().trim());
            return 值 > 1 && AgentBridge.nativePidAlive(值);
        } catch (Throwable ignored) {
            return AgentBridge.nativeInitialized();
        }
    }

    public Context applicationContext() {
        return appContext;
    }

    public static boolean backgroundPluginEnabled() {
        try {
            String json = AgentBridge.nativePlugins();
            if (json == null) {
                return false;
            }
            JSONObject 根 = new JSONObject(json);
            org.json.JSONArray 插件 = 根.optJSONArray("plugins");
            if (插件 == null) {
                return false;
            }
            for (int 索引 = 0; 索引 < 插件.length(); 索引++) {
                JSONObject 项 = 插件.optJSONObject(索引);
                if (项 != null && "runtime.background".equals(
                        项.optString("id", ""))) {
                    return 项.optBoolean("enabled", false);
                }
            }
        } catch (Exception ignored) {
        }
        return false;
    }

    public void attach(NativeAgentActivity activity) {
        ui = activity;
        if (activity != null) {
            appContext = activity.getApplicationContext();
            autoApprove = preferences(activity).getBoolean(
                    KEY_AUTO_APPROVE, false);
            wanted = true;
        }
        startPump();
    }

    public void detach(NativeAgentActivity activity) {
        if (ui == activity) {
            ui = null;
            uiVisible = false;
        }
    }

    public void setUiVisible(boolean visible) {
        uiVisible = visible;
    }

    public boolean isUiVisible() {
        return uiVisible;
    }

    public void reloadAutoApprove() {
        Context context = appContext;
        if (context != null) {
            autoApprove = preferences(context).getBoolean(
                    KEY_AUTO_APPROVE, false);
        }
    }

    private synchronized void startPump() {
        if (!pumping) {
            pumping = true;
            main.removeCallbacks(pump);
            main.post(pump);
        }
    }

    /** 明确停止宿主监督。onDestroy/stop_host/模式切换必须先调用它，
     * 否则 pump 会在 nativeShutdown 后 1.5 秒把宿主重新拉起来。 */
    public synchronized void stopPump() {
        wanted = false;
        pumping = false;
        main.removeCallbacks(pump);
    }

    @Override
    public void onEvent(String json) {
        if (Looper.myLooper() != Looper.getMainLooper()) {
            main.post(() -> onEvent(json));
            return;
        }
        final NativeAgentActivity activity = ui;
        final boolean 活动可用 = activity != null && !activity.isDestroyed();
        try {
            JSONObject 事件 = new JSONObject(json);
            String 类型 = 事件.optString("type", "");
            synchronized (最近回复) {
                if ("turn_start".equals(类型)) {
                    最近回复.setLength(0);
                } else if ("text".equals(类型)) {
                    if (最近回复.length() < 2000) {
                        最近回复.append(事件.optString("text", ""));
                    }
                } else if ("done".equals(类型)) {
                    int 状态 = 事件.optInt("status", 0);
                    String 错误 = 事件.optString("error", "");
                    boolean 取消 = 状态 == -7 ||
                            错误.toLowerCase(Locale.ROOT).contains("cancel");
                    boolean 当前会话 = !活动可用 ||
                            activity.是否当前会话(
                                    事件.optString("session", ""));
                    boolean 前台 = uiVisible && 活动可用 && 当前会话;
                    if (!取消 && !前台 && appContext != null) {
                        String 详情 = !错误.isEmpty()
                                ? 错误 : 最近回复.toString();
                        AgentNotifications.回合结束(appContext, 状态 != 0,
                                详情);
                    }
                    最近回复.setLength(0);
                }
            }
        } catch (Throwable ignored) {
            synchronized (最近回复) {
                最近回复.setLength(0);
            }
        }
        if (!活动可用) {
            return;
        }
        activity.onEvent(json);
    }

    @Override
    public String onPermission(String sessionId, String tool, String args) {
        NativeAgentActivity activity = ui;
        if (activity != null && !activity.isDestroyed()) {
            return activity.onPermission(sessionId, tool, args);
        }
        if (autoApprove) {
            return permission(true, "root 后台自动授权");
        }
        return permission(false,
                "Agent 在后台运行，无法弹出授权；请打开 App 后重试");
    }

    @Override
    public String onAskUser(String sessionId, String question,
                            String placeholder, String optionsJson,
                            boolean multiple) {
        NativeAgentActivity activity = ui;
        if (activity != null && !activity.isDestroyed()) {
            return activity.onAskUser(sessionId, question, placeholder,
                    optionsJson, multiple);
        }
        return null;
    }

    private static String permission(boolean allow, String message) {
        try {
            JSONObject 结果 = new JSONObject();
            结果.put("allow", allow);
            结果.put("message", message == null ? "" : message);
            return 结果.toString();
        } catch (Exception ignored) {
            return allow
                    ? "{\"allow\":true,\"message\":\"\"}"
                    : "{\"allow\":false,\"message\":\"\"}";
        }
    }
}
