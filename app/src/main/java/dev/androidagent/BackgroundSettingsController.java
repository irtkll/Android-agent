package dev.androidagent;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.PowerManager;
import android.provider.Settings;
import android.view.View;
import android.widget.TextView;
import android.widget.Toast;

import com.google.android.material.dialog.MaterialAlertDialogBuilder;

import org.json.JSONException;
import org.json.JSONObject;

/** 后台运行模式、前台服务、通知权限和电池优化。 */
final class BackgroundSettingsController {
    static final int 通知请求码 = 4102;

    private final Activity 宿主;
    private final BackgroundSettingsView 视图;
    private boolean 更新开关;
    private boolean 待启用后台;

    BackgroundSettingsController(Activity 宿主, BackgroundSettingsView 视图) {
        this.宿主 = 宿主;
        this.视图 = 视图;
        绑定开关();
        刷新();
    }

    BackgroundSettingsView 视图() {
        return 视图;
    }

    static String 模式名称(Activity 宿主) {
        return "root".equals(AgentRuntimeHost.mode(宿主))
                ? "Root 宿主" : "普通模式";
    }

    void 刷新() {
        刷新摘要();
    }

    /** Activity 返回前台时调用，重新读取服务状态。 */
    void onResume() {
        刷新();
    }

    boolean 处理权限结果(int requestCode, int[] grantResults) {
        if (requestCode != 通知请求码) {
            return false;
        }
        boolean 已授予 = grantResults.length > 0 &&
                grantResults[0] == android.content.pm.PackageManager
                        .PERMISSION_GRANTED;
        boolean 需要启动 = 待启用后台;
        待启用后台 = false;
        if (已授予 && 需要启动) {
            启动();
        } else if (!已授予) {
            AgentRuntimeHost.setBackgroundEnabled(宿主, false);
            设置开关(false);
            Toast.makeText(宿主, "未授予通知权限，后台运行没有开启",
                    Toast.LENGTH_LONG).show();
            刷新();
        }
        return true;
    }

    private void 绑定开关() {
        视图.开关().setOnCheckedChangeListener((button, checked) -> {
            if (更新开关) {
                return;
            }
            if (!checked) {
                待启用后台 = false;
                AgentRuntimeHost.setBackgroundEnabled(宿主, false);
                AgentForegroundService.stop(宿主);
                视图.状态文本().setText("后台运行：正在停止…");
                new Thread(() -> AgentBridge.nativeSetPluginEnabled(
                        "runtime.background", false),
                        "background-plugin-off").start();
                Toast.makeText(宿主, "正在停止后台运行",
                        Toast.LENGTH_SHORT).show();
                new android.os.Handler(android.os.Looper.getMainLooper())
                        .postDelayed(this::刷新, 800);
                return;
            }
            if (!AgentRuntimeHost.notificationGranted(宿主)) {
                待启用后台 = true;
                设置开关(false);
                请求通知权限();
                Toast.makeText(宿主,
                        "后台运行需要通知权限；请允许通知",
                        Toast.LENGTH_LONG).show();
                return;
            }
            启动();
        });
    }

    private void 刷新摘要() {
        TextView 摘要 = 视图.摘要文本();
        TextView 状态 = 视图.状态文本();
        摘要.setText("模式：" + 模式名称(宿主) + "\n前台服务：" +
                (BackgroundControl.serviceRunning(宿主) ? "运行中" : "未运行") +
                "\n正在检测权限…");
        状态.setText("后台运行：检测中…");
        new Thread(() -> {
            JSONObject 状态对象 = null;
            try {
                状态对象 = new JSONObject(
                        BackgroundControl.handle("{\"op\":\"status\"}"));
            } catch (JSONException ignored) {
            }
            JSONObject 数据 = 状态对象 == null
                    ? null : 状态对象.optJSONObject("data");
            String 模式值 = 数据 != null
                    ? 数据.optString("mode", AgentRuntimeHost.mode(宿主))
                    : AgentRuntimeHost.mode(宿主);
            boolean 服务 = 数据 != null && 数据.optBoolean("service", false);
            boolean 初始化 = 数据 != null &&
                    数据.optBoolean("initialized", false);
            boolean 通知 = 数据 != null &&
                    数据.optBoolean("notification", false);
            boolean 电池 = 数据 == null ||
                    数据.optBoolean("battery_optimized", true);
            boolean root可用 = 数据 != null &&
                    数据.optBoolean("root_ok", false);
            long 宿主进程 = 数据 != null ? 数据.optLong("host_pid", 0) : 0;
            boolean 插件 = AgentRuntimeHost.backgroundPluginEnabled();
            if ("root".equals(模式值) && 服务) {
                /* root 宿主常驻，不需要前台服务。 */
                AgentForegroundService.stop(宿主);
                服务 = false;
            }
            boolean 后台状态 = 数据 != null &&
                    数据.optBoolean("active", false);
            boolean 活跃 = 后台状态;
            String 后台原因 = 数据 != null
                    ? 数据.optString("reason", "") : "无法读取后台状态";
            android.util.Log.i("BackgroundStatus",
                    "plugin=" + 插件 + " active=" +
                            (数据 != null && 数据.optBoolean("active", false)) +
                            " enabled=" +
                            (数据 != null && 数据.optBoolean("enabled", false)) +
                            " service=" + 服务 + " host=" + 初始化 +
                            " reason=" + 后台原因);
            StringBuilder 状态文本 = new StringBuilder();
            状态文本.append(活跃 ? "✅ 后台运行：已开启"
                    : "❌ 后台运行：未开启");
            if (!活跃) {
                if (!后台原因.isEmpty()) {
                    状态文本.append("\n原因：").append(后台原因);
                }
                if (!插件) {
                    状态文本.append("\n原因：runtime.background 插件未启用");
                }
            } else if (!插件) {
                状态文本.append("\n提示：runtime.background 插件状态读取异常，")
                        .append("后台服务仍在运行");
            }
            StringBuilder 文本 = new StringBuilder();
            文本.append("模式：")
                    .append("root".equals(模式值) ? "Root 宿主" : "普通模式")
                    .append('\n');
            if ("root".equals(模式值)) {
                文本.append("前台服务：不需要（Root 宿主常驻）\n");
                文本.append("Root 权限：")
                        .append(root可用 ? "已授予" : "已失效/未授予")
                        .append("（Root 宿主运行权限）\n");
                文本.append("宿主 PID：").append(宿主进程 > 0
                        ? Long.toString(宿主进程) : "未运行").append('\n');
            } else {
                文本.append("前台服务：").append(服务 ? "运行中" : "未运行")
                        .append('\n');
            }
            if (!"root".equals(模式值)) {
                文本.append("宿主：").append(初始化
                        ? "已启动（普通 UID）" : "未启动").append('\n');
                文本.append("普通模式：前台服务 + 电池优化白名单\n");
                文本.append("宿主 PID：").append(宿主进程 > 0
                        ? Long.toString(宿主进程) : "未运行").append('\n');
            }
            文本.append("通知权限：").append(通知 ? "已允许" : "未允许")
                    .append('\n');
            文本.append("电池优化：").append(电池 ? "仍受限" : "已豁免");
            文本.append('\n').append(
                    "提示：普通模式还需在应用详情里点“耗电管理”，" +
                            "开启“允许应用后台行为”");
            String 结果 = 文本.toString();
            String 状态结果 = 状态文本.toString();
            宿主.runOnUiThread(() -> {
                if (宿主.isFinishing() || 宿主.isDestroyed()) {
                    return;
                }
                摘要.setText(结果);
                状态.setText(状态结果);
                设置开关(活跃);
                视图.电池豁免按钮().setVisibility(
                        电池 && !"root".equals(模式值)
                                ? View.VISIBLE : View.GONE);
            });
        }, "background-status").start();
    }

    private void 设置开关(boolean 选中) {
        更新开关 = true;
        视图.开关().setChecked(选中);
        更新开关 = false;
    }

    private void 请求通知权限() {
        if (Build.VERSION.SDK_INT >= 33 &&
                !AgentRuntimeHost.notificationGranted(宿主)) {
            宿主.requestPermissions(new String[]{
                    Manifest.permission.POST_NOTIFICATIONS}, 通知请求码);
        }
    }

    private void 启动() {
        if (!AgentRuntimeHost.notificationGranted(宿主)) {
            待启用后台 = false;
            AgentRuntimeHost.setBackgroundEnabled(宿主, false);
            设置开关(false);
            Toast.makeText(宿主,
                    "后台运行需要通知权限；请允许通知后重试",
                    Toast.LENGTH_LONG).show();
            return;
        }
        视图.状态文本().setText("后台运行：正在初始化宿主…");
        new Thread(() -> {
            /* 通知权限被收回时前台服务会被系统停掉，宿主也可能已经
             * nativeShutdown；必须先重新初始化宿主，否则插件启用失败。 */
            boolean 已启动 = AgentRuntimeHost.ensureStarted(宿主);
            boolean 服务 = 已启动 && AgentForegroundService.start(宿主);
            boolean 插件 = 服务 && (AgentBridge.nativeSetPluginEnabled(
                    "runtime.background", true) ||
                    AgentRuntimeHost.backgroundPluginEnabled());
            boolean 成功 = 已启动 && 服务 && 插件;
            android.util.Log.i("BackgroundStart",
                    "host=" + 已启动 + " service=" + 服务 +
                            " plugin=" + 插件 + " success=" + 成功);
            AgentRuntimeHost.setBackgroundEnabled(宿主, 成功);
            宿主.runOnUiThread(() -> {
                if (宿主.isFinishing() || 宿主.isDestroyed()) {
                    return;
                }
                设置开关(成功);
                视图.状态文本().setText(成功
                        ? "✅ 后台运行：已开启"
                        : "后台运行：启动失败");
                Toast.makeText(宿主, 成功 ? "后台运行已开启"
                                : "宿主或前台服务启动失败",
                        Toast.LENGTH_SHORT).show();
                刷新();
            });
        }, "background-start").start();
    }

    private void 请求电池豁免() {
        PowerManager 电源 = (PowerManager) 宿主.getSystemService(
                Activity.POWER_SERVICE);
        if (电源 != null && 电源.isIgnoringBatteryOptimizations(
                宿主.getPackageName())) {
            return;
        }
        try {
            Intent 请求 = new Intent(
                    Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                    Uri.parse("package:" + 宿主.getPackageName()));
            宿主.startActivity(请求);
        } catch (Exception 异常) {
            try {
                宿主.startActivity(new Intent(
                        Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS));
            } catch (Exception ignored) {
                Toast.makeText(宿主, "无法打开电池优化设置",
                        Toast.LENGTH_SHORT).show();
            }
        }
    }

    void 打开系统后台设置() {
        new Thread(() -> {
            String 页面 = BackgroundControl.打开后台设置(宿主);
            boolean 应用详情 = ("android.settings." +
                    "APPLICATION_DETAILS_SETTINGS").equals(页面);
            宿主.runOnUiThread(() -> Toast.makeText(宿主,
                    页面 == null ? "无法打开系统设置"
                            : (应用详情
                            ? "请在应用详情里点“耗电管理”，把“允许应用后台行为”打开"
                            : "请允许本应用后台运行"),
                    Toast.LENGTH_LONG).show());
        }, "open-background-settings").start();
    }

    private void 显示模式选择() {
        String[] 模式 = {"root", "normal"};
        String[] 名称 = {"Root 宿主", "普通模式（前台服务+电池白名单）"};
        int 当前 = 0;
        String 已选 = AgentRuntimeHost.mode(宿主);
        for (int 索引 = 0; 索引 < 模式.length; 索引++) {
            if (模式[索引].equals(已选)) {
                当前 = 索引;
            }
        }
        new MaterialAlertDialogBuilder(宿主)
                .setTitle("选择后台运行模式")
                .setSingleChoiceItems(名称, 当前, (dialog, which) -> {
                    AgentRuntimeHost.preferences(宿主).edit()
                            .putString("mode", 模式[which]).apply();
                    dialog.dismiss();
                    视图.模式按钮().setText(
                            "后台模式：" + 名称[which] + "（点击切换）");
                    if (!模式[which].equals(已选)) {
                        new Thread(() -> {
                            AgentBridge.nativeCancel();
                            AgentBridge.nativeShutdown();
                            try {
                                Thread.sleep(700);
                            } catch (InterruptedException ignored) {
                            }
                            java.io.File 目录 = 宿主.getFilesDir();
                            new java.io.File(目录, "host.pid").delete();
                            new java.io.File(目录, "host-ui.sock").delete();
                            new java.io.File(目录, "host.lock").delete();
                        }, "background-mode-stop").start();
                    }
                    刷新();
                    if ("root".equals(模式[which])) {
                        new Thread(() -> {
                            boolean 可用 = RootCheck.available();
                            宿主.runOnUiThread(() -> Toast.makeText(宿主,
                                    可用
                                            ? "Root 宿主模式已选择；重启 App 后生效"
                                            : "Root 权限未授予/已失效；请在 KSU 中授权",
                                    Toast.LENGTH_LONG).show());
                        }, "root-mode-check").start();
                    } else {
                        Toast.makeText(宿主,
                                "普通模式已选择：前台服务 + 电池优化白名单；重启 App 后生效",
                                Toast.LENGTH_LONG).show();
                    }
                })
                .setNegativeButton("取消", null)
                .show();
    }

    void 绑定视图回调() {
        视图.电池豁免按钮().setOnClickListener(v -> 请求电池豁免());
        视图.系统后台按钮().setOnClickListener(v -> 打开系统后台设置());
        视图.模式按钮().setOnClickListener(v -> 显示模式选择());
    }
}
