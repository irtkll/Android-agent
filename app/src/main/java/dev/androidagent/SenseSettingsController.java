package dev.androidagent;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.hardware.Sensor;
import android.hardware.SensorManager;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.provider.Settings;
import android.widget.TextView;
import android.widget.Toast;

import com.google.android.material.materialswitch.MaterialSwitch;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** 设备感知的开关、类别依赖、权限申请和状态摘要。 */
final class SenseSettingsController {
    private final NativeSettingsActivity 宿主;
    private final SenseSettingsView 视图;
    private final TextView 摘要;
    private final MaterialSwitch 总开关;
    private final MaterialSwitch[] 类别开关;
    private final String[] 类别键;
    private final boolean[] 类别默认;
    private final TextView 查看按钮;

    private JSONObject 最近权限数据;
    private boolean 插件已启用;
    private boolean 更新总开关;
    private boolean 更新类别;
    private String 待启用类别;
    private boolean 待启用听觉;
    private boolean 待启用系统听觉;
    private boolean 待启用摄像头;
    private boolean 待启用运动;
    private boolean 待启用环境;
    private int 刷新代;

    SenseSettingsController(NativeSettingsActivity 宿主,
                            SenseSettingsView 视图) {
        this.宿主 = 宿主;
        this.视图 = 视图;
        摘要 = 视图.摘要文本();
        总开关 = 视图.总开关();
        类别开关 = 视图.类别开关();
        类别键 = 视图.类别键();
        类别默认 = 视图.类别默认();
        查看按钮 = 视图.查看感知按钮();
        for (int 索引 = 0; 索引 < 类别键.length; 索引++) {
            类别开关[索引].setChecked(AgentRuntimeHost.senseCategory(
                    宿主, 类别键[索引], 类别默认[索引]));
            类别开关[索引].setEnabled(
                    AgentRuntimeHost.senseEnabled(宿主));
        }
        绑定开关();
    }

    void 刷新() {
        if (摘要 == null) {
            return;
        }
        /* 先用缓存/默认状态点亮总开关，再异步读状态。设备工具被长任务
         * 占住时（状态查询最长等 20 秒），不能整页停在灰置的“检测中…”。 */
        应用开关状态();
        final int 代 = ++刷新代;
        摘要.setText("感知状态：检测中…");
        new Thread(() -> {
            NativeSettingsActivity.工具结果 结果 =
                    宿主.调用设备工具("device_permissions", new JSONObject());
            String 插件JSON = AgentBridge.nativePlugins();
            boolean 插件状态可用 = 插件列表有效(插件JSON);
            boolean 启用的插件 = 插件已启用(插件JSON, "device.sense");
            /* 宿主刚启动时插件列表可能还没加载完，device.sense 会短暂显示
             * 未启用。重试一次再下结论，避免设置页误报并灰掉开关。 */
            if (插件状态可用 && !启用的插件) {
                try {
                    Thread.sleep(700);
                } catch (InterruptedException 中断) {
                    Thread.currentThread().interrupt();
                }
                String 重试JSON = AgentBridge.nativePlugins();
                if (插件列表有效(重试JSON)) {
                    插件JSON = 重试JSON;
                    启用的插件 = 插件已启用(插件JSON, "device.sense");
                }
            }
            /* 读不到插件列表只说明宿主繁忙，不能据此判定 device.sense
             * 被停用；只有列表有效且明确关闭时才置 false。 */
            boolean 新插件已启用 = 插件状态可用 ? 启用的插件 : true;
            String 感知文本 = 结果.错误 == null
                    ? 格式化状态(结果.数据, 新插件已启用)
                    : "感知状态读取失败：" + 结果.错误;
            final String 最终文本 = 感知文本;
            宿主.runOnUiThread(() -> {
                if (代 != 刷新代 || 宿主.isFinishing() ||
                        宿主.isDestroyed()) {
                    return;
                }
                if (摘要 != null) {
                    摘要.setText(最终文本);
                }
                最近权限数据 = 结果.数据;
                插件已启用 = 新插件已启用;
                应用开关状态();
            });
        }, "settings-permissions").start();
    }

    /** 处理录音、相机、活动识别、身体传感器的权限返回。 */
    boolean 处理权限结果(int requestCode, int[] grantResults) {
        boolean 已授予 = grantResults.length > 0 &&
                grantResults[0] == PackageManager.PERMISSION_GRANTED;
        if (requestCode == 4103) {
            boolean 需要 = 待启用听觉;
            待启用听觉 = false;
            AgentRuntimeHost.setSenseCategory(宿主, "audio", 已授予);
            设置类别值("audio", 已授予);
            if (已授予 && 需要) {
                if (AudioSense.启动(宿主)) {
                    应用类别();
                    Toast.makeText(宿主, "环境声音感知已开启",
                            Toast.LENGTH_SHORT).show();
                } else {
                    AgentRuntimeHost.setSenseCategory(宿主, "audio", false);
                    设置类别值("audio", false);
                    Toast.makeText(宿主, "无法启动麦克风；请检查录音权限",
                            Toast.LENGTH_LONG).show();
                }
            } else if (!已授予) {
                AudioSense.停止();
                Toast.makeText(宿主, "未授予录音权限，环境声音感知未开启",
                        Toast.LENGTH_LONG).show();
            }
            刷新();
            return true;
        }
        if (requestCode == 4106) {
            boolean 需要 = 待启用运动;
            待启用运动 = false;
            AgentRuntimeHost.setSenseCategory(宿主, "motion", true);
            设置类别值("motion", true);
            if (需要) {
                应用类别();
            }
            Toast.makeText(宿主, 已授予 ? "运动传感器感知已开启"
                            : "未授予活动识别权限；加速度/陀螺仪可用，步数不可用",
                    Toast.LENGTH_LONG).show();
            刷新();
            return true;
        }
        if (requestCode == 4107) {
            boolean 需要 = 待启用环境;
            待启用环境 = false;
            AgentRuntimeHost.setSenseCategory(宿主, "environment", true);
            设置类别值("environment", true);
            if (需要) {
                应用类别();
            }
            Toast.makeText(宿主, 已授予 ? "环境传感器感知已开启"
                            : "未授予身体传感器权限；心率不可用",
                    Toast.LENGTH_LONG).show();
            刷新();
            return true;
        }
        if (requestCode == 4105) {
            boolean 需要 = 待启用摄像头;
            待启用摄像头 = false;
            AgentRuntimeHost.setSenseCategory(宿主, "camera", 已授予);
            设置类别值("camera", 已授予);
            if (已授予 && 需要) {
                应用类别();
                Toast.makeText(宿主, "摄像头感知已开启",
                        Toast.LENGTH_SHORT).show();
            } else if (!已授予) {
                Toast.makeText(宿主, "未授予相机权限，摄像头感知未开启",
                        Toast.LENGTH_LONG).show();
            }
            刷新();
            return true;
        }
        return false;
    }

    /** MediaProjection 屏幕/系统声音授权返回。 */
    boolean 处理活动结果(int requestCode, int resultCode, Intent data) {
        if (requestCode != 4104) {
            return false;
        }
        boolean 需要 = 待启用系统听觉;
        待启用系统听觉 = false;
        if (!需要) {
            return true;
        }
        if (resultCode != Activity.RESULT_OK || data == null) {
            AgentRuntimeHost.setSenseCategory(宿主, "audio_system", false);
            设置类别值("audio_system", false);
            Toast.makeText(宿主, "未授权屏幕/系统声音捕获",
                    Toast.LENGTH_LONG).show();
            return true;
        }
        if (!AgentForegroundService.running) {
            AgentForegroundService.start(宿主);
        }
        boolean 成功 = PlaybackAudioSense.启动(宿主, resultCode, data);
        AgentRuntimeHost.setSenseCategory(宿主, "audio_system", 成功);
        设置类别值("audio_system", 成功);
        if (成功) {
            应用类别();
            Toast.makeText(宿主, "系统声音感知已开启",
                    Toast.LENGTH_SHORT).show();
        } else {
            Toast.makeText(宿主,
                    "无法启动系统声音捕获；请确认前台服务和捕获授权",
                    Toast.LENGTH_LONG).show();
        }
        return true;
    }

    void 应用开关状态() {
        if (总开关 == null) {
            return;
        }
        /* 总开关只控制“是否采集”，不改变插件生命周期。 */
        boolean 应开 = AgentRuntimeHost.senseEnabled(宿主);
        总开关.setEnabled(true);
        if (查看按钮 != null) {
            查看按钮.setEnabled(应开 && 插件已启用);
        }
        if (类别开关 != null) {
            更新类别可用(应开 && 插件已启用);
        }
        if (!应开) {
            AudioSense.停止();
            PlaybackAudioSense.停止();
        } else {
            if (AgentRuntimeHost.senseCategory(宿主, "audio_system", false) &&
                    !PlaybackAudioSense.运行中()) {
                /* MediaProjection 授权不能跨进程重启复用，必须重新确认。 */
                AgentRuntimeHost.setSenseCategory(宿主, "audio_system", false);
                设置类别值("audio_system", false);
            }
            if (AgentRuntimeHost.senseCategory(宿主, "audio", false)) {
                AudioSense.启动(宿主);
            }
        }
        更新总开关 = true;
        总开关.setChecked(应开);
        更新总开关 = false;
    }

    private void 更新类别可用(boolean 主开) {
        if (类别开关 == null || 类别键 == null) {
            return;
        }
        JSONObject 数据 = 最近权限数据;
        JSONObject 设备 = 数据 == null ? null : 数据.optJSONObject("device");
        JSONObject 输入 = 数据 == null ? null : 数据.optJSONObject("input");
        boolean 输入可用 = 输入 != null &&
                输入.optBoolean("available", false);
        boolean 无障碍 = 设备 != null &&
                设备.optBoolean("accessibility", false);
        boolean 通知 = 设备 != null &&
                (设备.optBoolean("notifications", false) ||
                        设备.optBoolean("notification_granted", false));
        boolean 自动开启 = false;
        for (int 索引 = 0; 索引 < 类别开关.length &&
                索引 < 类别键.length; 索引++) {
            String 键 = 类别键[索引];
            boolean 依赖 = true;
            if ("touch".equals(键) || "key".equals(键) ||
                    "mouse".equals(键)) {
                依赖 = 输入可用;
            } else if ("text".equals(键) || "interface".equals(键)) {
                依赖 = 无障碍;
            } else if ("visual".equals(键)) {
                依赖 = 输入可用;
            } else if ("notification".equals(键)) {
                依赖 = 通知;
            }
            MaterialSwitch 开关 = 类别开关[索引];
            if (!主开) {
                设置类别值(键, false);
                开关.setEnabled(false);
            } else {
                boolean 未知 = 数据 == null;
                if (!未知 && !依赖) {
                    设置类别值(键, false);
                } else if (依赖 && 键.equals(待启用类别)) {
                    AgentRuntimeHost.setSenseCategory(宿主, 键, true);
                    设置类别值(键, true);
                    待启用类别 = null;
                    自动开启 = true;
                } else {
                    boolean 默认开 = !("visual".equals(键) ||
                            "audio".equals(键) ||
                            "audio_system".equals(键) ||
                            "camera".equals(键) ||
                            "motion".equals(键) ||
                            "environment".equals(键) ||
                            "self".equals(键));
                    设置类别值(键, AgentRuntimeHost.senseCategory(
                            宿主, 键, 默认开));
                }
                开关.setEnabled(true);
            }
        }
        if (自动开启) {
            应用类别();
        }
    }

    private String 依赖缺失(String 键) {
        JSONObject 数据 = 最近权限数据;
        if (数据 == null) {
            return null;
        }
        JSONObject 设备 = 数据.optJSONObject("device");
        JSONObject 输入 = 数据.optJSONObject("input");
        boolean 输入可用 = 输入 != null &&
                输入.optBoolean("available", false);
        boolean 无障碍 = 设备 != null &&
                设备.optBoolean("accessibility", false);
        boolean 通知 = 设备 != null &&
                (设备.optBoolean("notifications", false) ||
                        设备.optBoolean("notification_granted", false));
        if ("touch".equals(键) || "key".equals(键) || "mouse".equals(键) ||
                "visual".equals(键)) {
            return 输入可用 ? null : "device";
        }
        if ("text".equals(键) || "interface".equals(键)) {
            return 无障碍 ? null : "accessibility";
        }
        if ("notification".equals(键)) {
            return 通知 ? null : "notifications";
        }
        return null;
    }

    private boolean 尝试自授权(String 依赖) {
        JSONObject 数据 = 最近权限数据;
        JSONObject 输入 = 数据 == null ? null : 数据.optJSONObject("input");
        boolean 输入可用 = 输入 != null &&
                输入.optBoolean("available", false);
        if (!输入可用) {
            return false;
        }
        final String 能力;
        if ("accessibility".equals(依赖)) {
            能力 = "accessibility";
        } else if ("notifications".equals(依赖)) {
            能力 = "notifications";
        } else {
            return false;
        }
        Toast.makeText(宿主,
                "正在通过 ADB 自动授权，不需要手动打开系统开关…",
                Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            if (!AgentRuntimeHost.ensureStarted(宿主)) {
                宿主.runOnUiThread(() -> {
                    Toast.makeText(宿主, "宿主未启动，改为打开系统设置",
                            Toast.LENGTH_LONG).show();
                    打开依赖设置(依赖);
                });
                return;
            }
            String 原始;
            try {
                JSONObject 参数 = new JSONObject();
                参数.put("capability", 能力);
                原始 = AgentBridge.nativeDeviceTool("device_self_grant",
                        参数.toString());
            } catch (Throwable 错误) {
                原始 = null;
            }
            boolean 成功 = 原始 != null && 原始.contains("\"status\":0");
            宿主.runOnUiThread(() -> {
                if (成功) {
                    Toast.makeText(宿主,
                            "已通过 ADB 启用，等待服务绑定后自动打开类别…",
                            Toast.LENGTH_LONG).show();
                    刷新();
                    new Thread(() -> {
                        try {
                            Thread.sleep(1500);
                        } catch (InterruptedException ignored) {
                        }
                        宿主.runOnUiThread(this::刷新);
                    }, "adb-grant-refresh").start();
                } else {
                    Toast.makeText(宿主,
                            "ADB 自动授权失败，改为打开系统设置",
                            Toast.LENGTH_LONG).show();
                    打开依赖设置(依赖);
                }
            });
        }, "adb-grant").start();
        return true;
    }

    private void 打开依赖设置(String 依赖) {
        if ("accessibility".equals(依赖)) {
            Toast.makeText(宿主,
                    "输入法文本和界面窗口事件来自无障碍服务；请在系统设置里开启 AndroidAgent 设备感知，返回后再打开开关",
                    Toast.LENGTH_LONG).show();
            宿主.打开无障碍设置();
        } else if ("notifications".equals(依赖)) {
            Toast.makeText(宿主,
                    "通知感知需要通知使用权；请在系统设置里允许 AndroidAgent 读取通知，返回后再打开开关",
                    Toast.LENGTH_LONG).show();
            try {
                宿主.startActivity(new Intent(
                        Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS));
            } catch (Throwable 错误) {
                Toast.makeText(宿主, "无法打开通知使用权设置",
                        Toast.LENGTH_LONG).show();
            }
        } else {
            Toast.makeText(宿主,
                    "这个类别需要先打开设备控制（ADB 或 Root）",
                    Toast.LENGTH_LONG).show();
        }
    }

    private boolean 有心率传感器() {
        SensorManager 管理器 = (SensorManager) 宿主.getSystemService(
                Activity.SENSOR_SERVICE);
        return 管理器 != null &&
                管理器.getDefaultSensor(Sensor.TYPE_HEART_RATE) != null;
    }

    private void 应用类别() {
        JSONObject 请求 = NativeSettingsActivity.参数对象(
                "action", "configure",
                "capture_touch", AgentRuntimeHost.senseCategory(宿主, "touch", true),
                "capture_keys", AgentRuntimeHost.senseCategory(宿主, "key", true),
                "capture_mouse", AgentRuntimeHost.senseCategory(宿主, "mouse", true),
                "capture_text", AgentRuntimeHost.senseCategory(宿主, "text", true),
                "capture_interface", AgentRuntimeHost.senseCategory(宿主, "interface", true),
                "notifications", AgentRuntimeHost.senseCategory(宿主, "notification", true),
                "capture_self", AgentRuntimeHost.senseCategory(宿主, "self", false),
                "screen", AgentRuntimeHost.senseCategory(宿主, "screen", true),
                "capture_visual", AgentRuntimeHost.senseCategory(宿主, "visual", false),
                "capture_audio", AgentRuntimeHost.senseCategory(宿主, "audio", false),
                "capture_audio_system", AgentRuntimeHost.senseCategory(
                        宿主, "audio_system", false),
                "capture_camera", AgentRuntimeHost.senseCategory(
                        宿主, "camera", false),
                "capture_motion", AgentRuntimeHost.senseCategory(
                        宿主, "motion", false),
                "capture_environment", AgentRuntimeHost.senseCategory(
                        宿主, "environment", false));
        new Thread(() -> DeviceSense.handle("sense_control", 请求),
                "sense-config").start();
    }

    private void 设置总开关(boolean 开) {
        if (更新总开关) {
            return;
        }
        AgentRuntimeHost.setSenseEnabled(宿主, 开);
        更新总开关 = true;
        总开关.setChecked(开);
        更新总开关 = false;
        final boolean 开关 = 开;
        new Thread(() -> {
            if (!开关) {
                DeviceSense.handle("sense_control",
                        NativeSettingsActivity.参数对象("action", "stop"));
                AudioSense.停止();
                PlaybackAudioSense.停止();
            } else {
                应用类别();
                if (AgentRuntimeHost.senseCategory(宿主, "audio", false)) {
                    AudioSense.启动(宿主);
                }
            }
            宿主.runOnUiThread(this::刷新);
        }, "sense-master").start();
    }

    private String 格式化状态(JSONObject 数据, boolean 插件可用) {
        if (数据 == null) {
            return "感知状态：不可用";
        }
        JSONObject 设备 = 数据.optJSONObject("device");
        JSONObject 输入 = 数据.optJSONObject("input");
        JSONObject root = 数据.optJSONObject("root");
        boolean 设备控制 = 设备 != null && 设备.optBoolean("device_control");
        boolean 输入可用 = 输入 != null && 输入.optBoolean("available");
        boolean root可用 = root != null && root.optBoolean("available");
        StringBuilder 文本 = new StringBuilder();
        文本.append("设备控制：")
                .append(设备控制 ? "已启用" : "未启用");
        String 设备模式 = 设备 == null ? ""
                : 设备模式中文(设备.optString("device_mode", ""));
        if (!设备模式.isEmpty()) {
            文本.append("（").append(设备模式).append("）");
        }
        文本.append('\n').append("精确输入（触摸/按键注入）：")
                .append(输入可用 ? "可用" : "不可用");
        if (输入可用) {
            String 输入后端 = 输入 == null ? ""
                    : 输入.optString("backend", "");
            if (!输入后端.isEmpty()) {
                文本.append("（").append(输入后端).append("）");
            }
        }
        boolean 原始输入 = 设备 != null &&
                设备.optBoolean("raw_input", false);
        boolean 无障碍 = 设备 != null &&
                设备.optBoolean("accessibility", false);
        boolean 通知授权 = 设备 != null &&
                (设备.optBoolean("notifications", false) ||
                        设备.optBoolean("notification_granted", false));
        文本.append('\n').append("触摸/按键采集：")
                .append(输入可用 ? "可用（ADB getevent）"
                        : "不可用（需要 ADB/root）");
        文本.append('\n').append("文本/界面事件采集：")
                .append(无障碍 ? "可用（无障碍）"
                        : "不可用（需要无障碍服务）");
        文本.append('\n').append("通知事件采集：")
                .append(通知授权 ? "可用（通知使用权）"
                        : "不可用（需要通知使用权）");
        if (原始输入 || 无障碍) {
            文本.append('\n').append("可选增强：")
                    .append(原始输入 ? "root getevent " : "")
                    .append(无障碍 ? "无障碍" : "");
        }
        int 传感器数 = 数据.optInt("sensor_count", 0);
        boolean 传感器类别开 = AgentRuntimeHost.senseCategory(
                宿主, "motion", false) ||
                AgentRuntimeHost.senseCategory(宿主, "environment", false);
        String 传感器文本;
        if (!AgentRuntimeHost.senseEnabled(宿主)) {
            传感器文本 = "已关闭（总开关未启用）";
        } else if (传感器数 > 0) {
            传感器文本 = 传感器数 + " 个可用";
        } else if (传感器类别开) {
            传感器文本 = "未检测到";
        } else {
            传感器文本 = "未开启（类别开关关闭）";
        }
        文本.append('\n').append("运动/环境传感器：").append(传感器文本);
        文本.append('\n').append("Root：")
                .append(root可用 ? "可用" : "不可用");
        if (!插件可用) {
            文本.append('\n').append(
                    "插件：device.sense 未启用（感知工具不可用，请在插件管理启用）");
        }
        return 文本.toString();
    }

    private static String 设备模式中文(String 模式) {
        if ("accessibility".equals(模式)) return "无线调试";
        if ("adb-classic".equals(模式)) return "经典 ADB";
        if ("adb-wireless".equals(模式)) return "无线调试";
        if ("root".equals(模式)) return "Root";
        if ("off".equals(模式)) return "关闭";
        return 模式 == null ? "" : 模式;
    }

    private void 设置类别值(String 键, boolean 选中) {
        if (类别键 == null || 类别开关 == null) {
            return;
        }
        for (int 索引 = 0; 索引 < 类别键.length; 索引++) {
            if (键.equals(类别键[索引])) {
                更新类别 = true;
                类别开关[索引].setChecked(选中);
                更新类别 = false;
                return;
            }
        }
    }

    private void 绑定开关() {
        if (总开关 != null) {
            总开关.setOnCheckedChangeListener((button, checked) -> {
                if (更新总开关) {
                    return;
                }
                设置总开关(checked);
            });
        }
        if (类别开关 == null || 类别键 == null) {
            return;
        }
        for (int 索引 = 0; 索引 < 类别开关.length &&
                索引 < 类别键.length; 索引++) {
            final String 键 = 类别键[索引];
            类别开关[索引].setOnCheckedChangeListener((button, checked) -> {
                if (更新类别) {
                    return;
                }
                String 依赖 = 依赖缺失(键);
                if (checked && 依赖 != null) {
                    设置类别值(键, false);
                    待启用类别 = 键;
                    if (尝试自授权(依赖)) {
                        return;
                    }
                    打开依赖设置(依赖);
                    return;
                }
                if ("audio_system".equals(键)) {
                    if (!checked) {
                        AgentRuntimeHost.setSenseCategory(宿主, 键, false);
                        PlaybackAudioSense.停止();
                        应用类别();
                        return;
                    }
                    if (PlaybackAudioSense.运行中()) {
                        AgentRuntimeHost.setSenseCategory(宿主, 键, true);
                        应用类别();
                        return;
                    }
                    MediaProjectionManager 管理器 =
                            (MediaProjectionManager) 宿主.getSystemService(
                                    Activity.MEDIA_PROJECTION_SERVICE);
                    if (管理器 == null) {
                        设置类别值(键, false);
                        Toast.makeText(宿主, "系统不支持屏幕/音频捕获",
                                Toast.LENGTH_LONG).show();
                        return;
                    }
                    待启用系统听觉 = true;
                    宿主.startActivityForResult(
                            管理器.createScreenCaptureIntent(), 4104);
                    return;
                }
                if ("audio".equals(键) && checked &&
                        宿主.checkSelfPermission(
                                Manifest.permission.RECORD_AUDIO) !=
                                PackageManager.PERMISSION_GRANTED) {
                    待启用听觉 = true;
                    宿主.requestPermissions(new String[]{
                            Manifest.permission.RECORD_AUDIO}, 4103);
                    return;
                }
                if ("camera".equals(键) && checked &&
                        宿主.checkSelfPermission(
                                Manifest.permission.CAMERA) !=
                                PackageManager.PERMISSION_GRANTED) {
                    待启用摄像头 = true;
                    宿主.requestPermissions(new String[]{
                            Manifest.permission.CAMERA}, 4105);
                    return;
                }
                if ("motion".equals(键) && checked &&
                        Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q &&
                        宿主.checkSelfPermission(Manifest.permission
                                .ACTIVITY_RECOGNITION) !=
                                PackageManager.PERMISSION_GRANTED) {
                    待启用运动 = true;
                    宿主.requestPermissions(new String[]{
                            Manifest.permission.ACTIVITY_RECOGNITION}, 4106);
                    return;
                }
                if ("environment".equals(键) && checked &&
                        有心率传感器() &&
                        宿主.checkSelfPermission(
                                Manifest.permission.BODY_SENSORS) !=
                                PackageManager.PERMISSION_GRANTED) {
                    待启用环境 = true;
                    宿主.requestPermissions(new String[]{
                            Manifest.permission.BODY_SENSORS}, 4107);
                    return;
                }
                AgentRuntimeHost.setSenseCategory(宿主, 键, checked);
                if ("audio".equals(键)) {
                    if (checked) {
                        AudioSense.启动(宿主);
                    } else {
                        AudioSense.停止();
                    }
                }
                应用类别();
            });
        }
    }

    private static boolean 插件列表有效(String JSON) {
        if (JSON == null) {
            return false;
        }
        try {
            return new JSONObject(JSON).optJSONArray("plugins") != null;
        } catch (JSONException ignored) {
            return false;
        }
    }

    private static boolean 插件已启用(String JSON, String 标识) {
        if (JSON == null || 标识 == null) {
            return false;
        }
        try {
            JSONArray 数组 = new JSONObject(JSON).optJSONArray("plugins");
            if (数组 == null) {
                return false;
            }
            for (int 索引 = 0; 索引 < 数组.length(); 索引++) {
                JSONObject 插件 = 数组.optJSONObject(索引);
                if (插件 != null && 标识.equals(插件.optString("id", ""))) {
                    return 插件.optBoolean("enabled", false);
                }
            }
        } catch (JSONException ignored) {
        }
        return false;
    }
}
