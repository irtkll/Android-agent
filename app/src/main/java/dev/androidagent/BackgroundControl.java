package dev.androidagent;

import android.app.ActivityManager;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.provider.Settings;
import android.util.Log;

import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;

/** frontend.android 的 background.control 实现：只管理 App 层服务。 */
public final class BackgroundControl {
    private BackgroundControl() {
    }

    public static String handle(String requestJson) {
        try {
            JSONObject 请求 = new JSONObject(
                    requestJson == null || requestJson.isEmpty()
                            ? "{}" : requestJson);
            String 操作 = 请求.optString("op", "status");
            Context context = AgentRuntimeHost.get().applicationContext();
            if (context == null) {
                return 错误("app context unavailable");
            }
            if ("start".equals(操作)) {
                if (!AgentRuntimeHost.notificationGranted(context)) {
                    return 错误("通知权限未授予：Android 13+ 必须允许通知，" +
                            "前台服务才能稳定保活");
                }
                AgentRuntimeHost.setBackgroundEnabled(context, true);
                if (!AgentForegroundService.start(context)) {
                    AgentRuntimeHost.setBackgroundEnabled(context, false);
                    return 错误("前台服务启动失败，请检查通知权限和系统限制");
                }
                for (int 索引 = 0; 索引 < 12; 索引++) {
                    if (serviceRunning(context)) {
                        return 结果(true, 状态(context));
                    }
                    try {
                        Thread.sleep(50);
                    } catch (InterruptedException e) {
                        Thread.currentThread().interrupt();
                        break;
                    }
                }
                AgentRuntimeHost.setBackgroundEnabled(context, false);
                return 错误("前台服务没有进入运行状态");
            }
            if ("stop".equals(操作)) {
                AgentRuntimeHost.setBackgroundEnabled(context, false);
                AgentForegroundService.stop(context);
                return 结果(true, 状态(context));
            }
            if ("stop_host".equals(操作)) {
                /* 先停 pump；否则 nativeShutdown 后自动重启逻辑会把宿主
                 * 重新拉起来。 */
                AgentRuntimeHost.get().stopPump();
                new Handler(Looper.getMainLooper()).postDelayed(
                        AgentBridge::nativeShutdown, 300);
                return 结果(true, 状态(context));
            }
            if ("ensure_turn".equals(操作)) {
                /* Agent 回合开始：后台保护插件请求确保前台服务存活。
                 * 只在用户开启后台运行时接管，不改变开关状态。 */
                if (AgentRuntimeHost.backgroundEnabled(context) &&
                        AgentRuntimeHost.notificationGranted(context)) {
                    AgentForegroundService.确保运行(context);
                }
                return 结果(true, 状态(context));
            }
            if ("open_settings".equals(操作)) {
                String 页面 = 打开后台设置(context);
                if (页面 == null) {
                    return 错误("无法打开系统后台设置");
                }
                JSONObject 数据 = 状态(context);
                try {
                    boolean 应用详情 = ("android.settings." +
                            "APPLICATION_DETAILS_SETTINGS").equals(页面);
                    数据.put("page", 页面);
                    数据.put("hint", 应用详情
                            ? "已打开应用详情页；请点“耗电管理”（或“电池”），" +
                              "把“允许应用后台行为”打开，再返回 App"
                            : "已打开系统后台设置页；请允许本应用后台运行，" +
                              "再返回 App");
                } catch (Exception ignored) {
                }
                return 结果(true, 数据);
            }
            if ("attach".equals(操作) || "status".equals(操作)) {
                return 结果(true, 状态(context));
            }
            return 错误("unknown background operation");
        } catch (Exception error) {
            return 错误(error.getMessage() == null
                    ? "invalid background request" : error.getMessage());
        }
    }

    /** 打开系统里本应用的后台/耗电设置页。
     *
     * 各 ROM 的“按应用后台页”是不同 Activity，且多数不导出；这里按
     * “能直接打开就打开、不能就退回标准应用详情页”的顺序尝试，不把
     * 某个厂商的页面当成功能依赖。返回实际打开的页面，失败返回 null。 */
    public static String 打开后台设置(Context context) {
        if (context == null) {
            return null;
        }
        String 包名 = context.getPackageName();
        String 标签 = 应用标签(context, 包名);
        for (Intent 意图 : 后台设置候选(包名, 标签)) {
            String 页面 = 启动设置页(context, 意图);
            if (页面 != null) {
                return 页面;
            }
        }
        return null;
    }

    private static String 应用标签(Context context, String 包名) {
        try {
            return String.valueOf(context.getApplicationInfo().loadLabel(
                    context.getPackageManager()));
        } catch (Throwable ignored) {
            return 包名;
        }
    }

    private static List<Intent> 后台设置候选(String 包名, String 标签) {
        List<Intent> 候选 = new ArrayList<>();
        /* 已知的按应用后台/耗电页：只当跳转提示，打不开就跳过。 */
        Intent 欧加 = 显式意图("com.oplus.battery",
                "com.oplus.powermanager.fuelgaue.PowerControlActivity");
        if (欧加 != null) {
            欧加.putExtra("title", 标签);
            欧加.putExtra("pkgName", 包名);
            欧加.putExtra("drainType", "APP");
            欧加.putExtra("high_power", false);
            候选.add(欧加);
        }
        Intent 小米 = 显式意图("com.miui.powerkeeper",
                "com.miui.powerkeeper.ui.HiddenAppsConfigActivity");
        if (小米 != null) {
            小米.putExtra("package_name", 包名);
            小米.putExtra("package_label", 标签);
            候选.add(小米);
        }
        Intent 华为 = 显式意图("com.huawei.systemmanager",
                "com.huawei.systemmanager.startupmgr.ui." +
                        "StartupNormalAppListActivity");
        if (华为 != null) {
            候选.add(华为);
        }
        /* 标准兜底：任何 Android 都能打开的应用详情页。 */
        候选.add(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                Uri.parse("package:" + 包名)));
        候选.add(new Intent(
                Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS));
        候选.add(new Intent(Settings.ACTION_SETTINGS));
        return 候选;
    }

    private static Intent 显式意图(String 包, String 类) {
        Intent 意图 = new Intent();
        意图.setComponent(new ComponentName(包, 类));
        return 意图;
    }

    /** 只启动已导出且能解析的页面；系统未导出的按应用页普通 App
     * 无权启动，跳过并回退到标准应用详情页。 */
    private static String 启动设置页(Context context, Intent 意图) {
        ComponentName 组件 = 意图.getComponent();
        if (组件 != null) {
            ActivityInfo 信息;
            try {
                信息 = context.getPackageManager().getActivityInfo(组件, 0);
            } catch (Throwable 不存在) {
                return null;
            }
            if (!信息.exported) {
                return null;
            }
        } else {
            try {
                if (意图.resolveActivity(context.getPackageManager()) == null) {
                    return null;
                }
            } catch (Throwable 错误) {
                return null;
            }
        }
        try {
            意图.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            context.startActivity(意图);
            return 组件 != null ? 组件.flattenToShortString()
                    : String.valueOf(意图.getAction());
        } catch (Throwable 错误) {
            Log.w("BackgroundControl", "打开系统后台设置失败: " + 意图, 错误);
            return null;
        }
    }

    public static boolean serviceRunning(Context context) {
        if (AgentForegroundService.running) {
            return true;
        }
        ActivityManager manager = (ActivityManager) context.getSystemService(
                Context.ACTIVITY_SERVICE);
        if (manager == null) {
            return false;
        }
        for (ActivityManager.RunningServiceInfo info :
                manager.getRunningServices(Integer.MAX_VALUE)) {
            if (info.service.getClassName().equals(
                    AgentForegroundService.class.getName())) {
                return info.foreground;
            }
        }
        return false;
    }

    private static JSONObject 状态(Context context) {
        JSONObject 结果 = new JSONObject();
        try {
            String 模式 = AgentRuntimeHost.mode(context);
            boolean 服务 = serviceRunning(context);
            boolean 开关 = AgentRuntimeHost.backgroundEnabled(context);
            boolean 宿主 = AgentRuntimeHost.hostAlive(context);
            boolean 通知 = AgentRuntimeHost.notificationGranted(context);
            boolean rootOk = "root".equals(模式) && RootCheck.available();
            boolean 活跃 = "root".equals(模式)
                    ? (rootOk && 宿主)
                    : (开关 && 服务 && 宿主 && 通知);
            String 原因 = "";
            if (!活跃) {
                if (!"root".equals(模式) && !开关) {
                    原因 = "开关已关闭";
                } else if (!宿主) {
                    原因 = "Agent 宿主未启动";
                } else if (!"root".equals(模式) && !服务) {
                    原因 = "前台服务没有运行";
                } else if (!"root".equals(模式) && !通知) {
                    原因 = "通知权限未授予";
                } else if ("root".equals(模式) && !rootOk) {
                    原因 = "Root 权限失效/未授予";
                }
            }
            结果.put("active", 活跃);
            结果.put("reason", 原因);
            结果.put("service", 服务);
            结果.put("enabled", 开关);
            结果.put("mode", 模式);
            结果.put("initialized", 宿主);
            boolean accessibility = DeviceAccessibilityService.isEnabled();
            boolean adbKey = new File(context.getFilesDir(),
                    "adbkey.der").exists();
            结果.put("ready", "root".equals(模式) ? rootOk : 通知);
            结果.put("host_pid", 读取宿主PID(context));
            结果.put("root_ok", rootOk);
            结果.put("notification", 通知);
            结果.put("battery_optimized", 电池优化中(context));
            结果.put("accessibility", accessibility);
            结果.put("adb_key", adbKey);
        } catch (Exception ignored) {
        }
        return 结果;
    }

    private static long 读取宿主PID(Context context) {
        File 文件 = new File(context.getFilesDir(), "host.pid");
        try (BufferedReader 读取 = new BufferedReader(new FileReader(文件))) {
            return Long.parseLong(读取.readLine().trim());
        } catch (Throwable ignored) {
            return 0;
        }
    }

    private static boolean 电池优化中(Context context) {
        try {
            PowerManager power = (PowerManager) context.getSystemService(
                    Context.POWER_SERVICE);
            return power != null &&
                    !power.isIgnoringBatteryOptimizations(
                            context.getPackageName());
        } catch (Throwable error) {
            return true;
        }
    }

    private static String 结果(boolean ok, JSONObject 状态) {
        try {
            JSONObject 结果 = new JSONObject();
            结果.put("ok", ok);
            结果.put("data", 状态);
            return 结果.toString();
        } catch (Exception ignored) {
            return "{\"ok\":false}";
        }
    }

    private static String 错误(String 消息) {
        try {
            JSONObject 结果 = new JSONObject();
            结果.put("ok", false);
            结果.put("error", 消息 == null ? "" : 消息);
            return 结果.toString();
        } catch (Exception ignored) {
            return "{\"ok\":false,\"error\":\"\"}";
        }
    }
}
