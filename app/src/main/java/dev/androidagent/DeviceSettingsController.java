package dev.androidagent;

import android.Manifest;
import android.app.Activity;
import android.content.ClipData;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import android.text.InputType;
import android.util.TypedValue;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AlertDialog;

import com.google.android.material.button.MaterialButton;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import com.google.android.material.materialswitch.MaterialSwitch;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/** 设备控制后端、ADB/无线调试配对、日志导出和模式切换。 */
final class DeviceSettingsController {
    private final NativeSettingsActivity 宿主;
    private final DeviceSettingsView 视图;
    private final Runnable 感知刷新;
    private final TextView 设备摘要;
    private final MaterialButton 设备模式按钮;
    private final MaterialSwitch 设备控制开关;
    private final TextView ADB状态文本;

    private boolean 更新设备控制开关;
    private boolean 设备开关操作中;
    private boolean 无线待返回启用;
    private boolean 无障碍待授权;
    private boolean 设备模式待应用;
    private JSONObject ADB状态缓存;
    private boolean ADB操作中;
    private String ADB期望认证;
    private MaterialButton 无线调试按钮;
    private com.google.android.material.button.MaterialButtonToggleGroup ADB授权组;
    private MaterialButton ADB经典按钮;
    private MaterialButton ADB无线按钮;
    private MaterialButton ADB配对按钮;
    private boolean 更新ADB授权;

    DeviceSettingsController(NativeSettingsActivity 宿主,
                             Runnable 感知刷新) {
        this.宿主 = 宿主;
        this.感知刷新 = 感知刷新;
        视图 = new DeviceSettingsView(宿主,
                "设备控制模式：" + 设备模式名称() + "（点击切换）",
                this::显示设备模式选择, this::导出日志);
        设备摘要 = 视图.设备摘要文本();
        设备模式按钮 = 视图.设备模式按钮();
        设备控制开关 = 视图.设备控制开关();
        ADB状态文本 = 视图.ADB状态文本();
        设备控制开关.setChecked(AgentRuntimeHost.deviceEnabled(宿主));
        设备控制开关.setOnCheckedChangeListener((button, checked) -> {
            if (更新设备控制开关) {
                return;
            }
            设置设备控制开关(checked);
        });
        刷新设备摘要();
    }

    DeviceSettingsView 视图() {
        return 视图;
    }

    void onResume() {
        if (设备模式待应用) {
            设备模式待应用 = false;
        }
        if (无线待返回启用 && 设备控制开关 != null &&
                AgentRuntimeHost.DEVICE_WIRELESS.equals(
                        AgentRuntimeHost.deviceMode(宿主))) {
            boolean 已打开 = 系统无线调试开关已打开();
            无线待返回启用 = false;
            if (已打开) {
                设置设备控制开关(true);
                return;
            }
        }
        if (无障碍待授权 && 设备控制开关 != null &&
                AgentRuntimeHost.DEVICE_ACCESSIBILITY.equals(
                        AgentRuntimeHost.deviceMode(宿主))) {
            if (DeviceAccessibilityService.isEnabled()) {
                无障碍待授权 = false;
                设置设备控制开关(true);
                return;
            }
            无障碍待授权 = false;
            AgentRuntimeHost.setDeviceEnabled(宿主, false);
            同步设备控制开关();
            Toast.makeText(宿主, "无障碍服务未开启，设备控制已关闭",
                    Toast.LENGTH_LONG).show();
        }
        同步设备控制开关();
        if (!AgentRuntimeHost.deviceEnabled(宿主)) {
            new Thread(() -> AgentBridge.nativeDeviceTool(
                    "device_backend", "{\"mode\":\"off\"}"),
                    "device-control-resume-off").start();
        }
        刷新设备摘要();
    }

    void 刷新ADB() {
        刷新ADB状态();
    }

    boolean 处理权限结果(int requestCode, int[] grantResults) {
        if (requestCode != 4108) {
            return false;
        }
        boolean 已授予 = grantResults.length > 0 &&
                grantResults[0] == android.content.pm.PackageManager
                        .PERMISSION_GRANTED;
        if (已授予 && PairingNotification.show(宿主)) {
            Toast.makeText(宿主, "已显示配对通知，正在打开无线调试设置",
                    Toast.LENGTH_LONG).show();
            打开无线调试设置(false);
        } else {
            Toast.makeText(宿主,
                    "通知不可用；请回到配对卡片点“打开系统设置”",
                    Toast.LENGTH_LONG).show();
        }
        return true;
    }

    private void 记录诊断(String 文本) {
        RunLog.append("device", 文本);
    }

    private void 同步设备控制开关() {
        if (设备控制开关 == null || 设备开关操作中) {
            return;
        }
        更新设备控制开关 = true;
        设备控制开关.setChecked(AgentRuntimeHost.deviceEnabled(宿主));
        更新设备控制开关 = false;
    }

    private static final class 激活结果 {
        final String 错误;
        final boolean 需要配对;

        激活结果(String 错误, boolean 需要配对) {
            this.错误 = 错误;
            this.需要配对 = 需要配对;
        }
    }

    private static boolean 配对相关错误(String 错误) {
        if (错误 == null) {
            return false;
        }
        String 小写 = 错误.toLowerCase(java.util.Locale.ROOT);
        return 小写.contains("not paired") ||
                小写.contains("pairing") ||
                小写.contains("re-pair") ||
                小写.contains("authenticate") ||
                小写.contains("unauthorized") ||
                小写.contains("handshake") ||
                小写.contains("permission") ||
                小写.contains("protocol fault") ||
                小写.contains("tls") ||
                小写.contains("closed") ||
                错误.contains("未配对") ||
                错误.contains("配对");
    }

    /** 设备控制总开关。只有后端真正可用时才保持开启；失败立即关回去。 */
    private void 设置设备控制开关(boolean 开) {
        if (更新设备控制开关 || 设备开关操作中) {
            return;
        }
        设备开关操作中 = true;
        String 模式 = AgentRuntimeHost.deviceMode(宿主);
        记录诊断("device_control_on mode=" + 模式);
        if (!开) {
            无障碍待授权 = false;
            无线待返回启用 = false;
            更新设备控制开关 = true;
            设备控制开关.setEnabled(false);
            更新设备控制开关 = false;
            if (ADB状态文本 != null) {
                ADB状态文本.setText("设备控制：正在关闭…");
            }
            new Thread(() -> {
                AgentBridge.nativeDeviceTool("device_backend",
                        "{\"mode\":\"off\"}");
                宿主.runOnUiThread(() -> {
                    设备开关操作中 = false;
                    AgentRuntimeHost.setDeviceEnabled(宿主, false);
                    更新设备控制开关 = true;
                    设备控制开关.setEnabled(true);
                    设备控制开关.setChecked(false);
                    更新设备控制开关 = false;
                    if (ADB状态文本 != null) {
                        ADB状态文本.setText("设备控制：已关闭");
                    }
                    Toast.makeText(宿主, "设备控制已关闭",
                            Toast.LENGTH_SHORT).show();
                    刷新设备摘要();
                    感知刷新.run();
                });
            }, "device-control-off").start();
            return;
        }
        if (AgentRuntimeHost.DEVICE_ACCESSIBILITY.equals(模式) &&
                !DeviceAccessibilityService.isEnabled()) {
            设备开关操作中 = false;
            无障碍待授权 = true;
            /* 先检查权限：服务没开时开关保持关闭，避免显示一个实际不可用的
             * “已开启”。用户开启服务返回后 onResume 再打开开关。 */
            AgentRuntimeHost.setDeviceEnabled(宿主, false);
            更新设备控制开关 = true;
            设备控制开关.setChecked(false);
            设备控制开关.setEnabled(true);
            更新设备控制开关 = false;
            刷新设备摘要();
            if (设备摘要 != null) {
                设备摘要.setText("当前设备控制模式：无障碍（未启用）\n"
                        + "已打开系统无障碍设置；开启 AndroidAgent 设备控制后返回，"
                        + "会自动打开开关。");
            }
            Toast.makeText(宿主,
                    "已打开无障碍设置；开启服务后返回会自动打开开关",
                    Toast.LENGTH_LONG).show();
            打开无障碍设置();
            return;
        }
        if (AgentRuntimeHost.DEVICE_WIRELESS.equals(模式) &&
                Build.VERSION.SDK_INT >= 30) {
            /* 系统无线调试开关关着时，mDNS 发现要等 6 秒才超时，而且旧逻辑
             * 会把“发现不到端口”误判成需要配对。很多 ROM 也不接受应用通过
             * Settings.Global 打开该开关，所以这里不再尝试写入，直接打开
             * 系统页；不跑发现，不做配对。 */
            if (!系统无线调试开关已打开()) {
                设备开关操作中 = false;
                AgentRuntimeHost.setDeviceEnabled(宿主, false);
                更新设备控制开关 = true;
                设备控制开关.setEnabled(true);
                设备控制开关.setChecked(false);
                更新设备控制开关 = false;
                if (ADB状态文本 != null) {
                    ADB状态文本.setText(
                            "系统无线调试开关已关闭；请在系统页面打开后再回来");
                }
                Toast.makeText(宿主,
                        "系统无线调试开关未打开，已打开无线调试设置",
                        Toast.LENGTH_LONG).show();
                无线待返回启用 = true;
                打开无线调试设置(false);
                return;
            }
        }
        更新设备控制开关 = true;
        设备控制开关.setEnabled(false);
        /* 只有后端验证成功才让开关保持开启；连接期间显示“正在连接”，
         * 不再把开关画成灰色开启状态。 */
        设备控制开关.setChecked(false);
        更新设备控制开关 = false;
        AgentRuntimeHost.setDeviceEnabled(宿主, true);
        if (ADB状态文本 != null) {
            ADB状态文本.setText("设备控制：正在连接 "
                    + 设备模式名称() + "…");
        }
        Toast.makeText(宿主, "正在连接设备控制…", Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            /* 上次 runner 异常可能让宿主把 tools.device 写进 disabled；
             * 打开设备控制前先纠正，否则后面所有 ADB 工具都是 -17。 */
            AgentRuntimeHost.确保设备插件启用(宿主);
            激活结果 结果 = 激活设备模式(模式);
            if (结果.错误 != null) {
                AgentBridge.nativeDeviceTool("device_backend",
                        "{\"mode\":\"off\"}");
            }
            宿主.runOnUiThread(() -> {
                记录诊断("activation mode=" + 模式 + " error=" +
                        (结果.错误 == null ? "(ok)" : 结果.错误) +
                        " need_pair=" + 结果.需要配对 +
                        " paired=" + 缓存已配对());
                设备开关操作中 = false;
                更新设备控制开关 = true;
                设备控制开关.setEnabled(true);
                设备控制开关.setChecked(结果.错误 == null);
                更新设备控制开关 = false;
                AgentRuntimeHost.setDeviceEnabled(宿主, 结果.错误 == null);
                if (结果.错误 == null) {
                    Toast.makeText(宿主, "设备控制已启用：" + 设备模式名称(),
                            Toast.LENGTH_LONG).show();
                } else if (AgentRuntimeHost.是无线模式(模式)) {
                    /* 已经配对过、系统配对列表里还有本 App 的 key 时，
                     * 端口变了只需要重新发现连接端口，不能再弹配对；
                     * 只有配对被撤销/认证失败才进入配对流程。 */
                    if (结果.需要配对 || !缓存已配对()) {
                        自动进入无线配对();
                    } else {
                        Toast.makeText(宿主,
                                "无线调试已配对，正在重新发现连接端口…",
                                Toast.LENGTH_LONG).show();
                        重试无线连接();
                    }
                } else {
                    Toast.makeText(宿主,
                            "无法启用设备控制：" + 结果.错误,
                            Toast.LENGTH_LONG).show();
                }
                刷新设备摘要();
                刷新ADB状态();
                感知刷新.run();
            });
        }, "device-control-on").start();
    }

    private 激活结果 激活设备模式(String 模式) {
        if (AgentRuntimeHost.DEVICE_WIRELESS.equals(模式)) {
            String 提示 = null;
            if (Build.VERSION.SDK_INT >= 30) {
                提示 = AgentRuntimeHost.尝试开启无线调试(宿主);
            }
            NativeSettingsActivity.工具结果 状态 = 宿主.调用设备工具("device_adb_status",
                    new JSONObject());
            if (状态.数据 == null) {
                String 原因 = 状态.错误 == null ? "无法读取 ADB 状态"
                                               : 状态.错误;
                return new 激活结果(原因, 配对相关错误(原因));
            }
            ADB状态缓存 = 状态.数据;
            记录诊断("adb_status paired=" +
                    状态.数据.optBoolean("paired", false) +
                    " port=" + 状态.数据.optInt("port", 0) +
                    " backend=" + 状态.数据.optString("backend", "") +
                    " ready=" + 状态.数据.optBoolean("ready", false));
            if (!状态.数据.optBoolean("paired", false)) {
                return new 激活结果(提示 != null ? 提示 : "无线调试尚未配对",
                        true);
            }
            NativeSettingsActivity.工具结果 配置 = 宿主.调用设备工具("device_adb_config",
                    NativeSettingsActivity.参数对象("auth", "wireless"));
            if (配置.数据 == null) {
                String 原因 = 配置.错误 == null
                        ? "无法保存无线 ADB 配置" : 配置.错误;
                return new 激活结果(原因, 配对相关错误(原因));
            }
            ADB状态缓存 = 配置.数据;
        } else if (AgentRuntimeHost.DEVICE_CLASSIC.equals(模式)) {
            NativeSettingsActivity.工具结果 配置 = 宿主.调用设备工具("device_adb_config",
                    NativeSettingsActivity.参数对象("auth", "classic"));
            if (配置.数据 == null) {
                return new 激活结果(配置.错误 == null
                        ? "无法保存经典 ADB 配置" : 配置.错误, false);
            }
            ADB状态缓存 = 配置.数据;
        }
        String 后端模式 = AgentRuntimeHost.是ADB模式(模式) ? "adb" : 模式;
        NativeSettingsActivity.工具结果 后端 = 宿主.调用设备工具("device_backend",
                NativeSettingsActivity.参数对象("mode", 后端模式));
        if (后端.数据 == null && AgentRuntimeHost.DEVICE_WIRELESS.equals(模式)) {
            记录诊断("backend error=" +
                    (后端.错误 == null ? "(empty)" : 后端.错误));
        }
        if (后端.数据 == null) {
            String 原因 = 后端.错误 == null
                    ? "该模式当前不可用" : 后端.错误;
            return new 激活结果(原因, 配对相关错误(原因));
        }
        return new 激活结果(null, false);
    }

    /** 用系统 NsdManager 解析当前无线调试端点，写入插件并刷新缓存。 */
    private boolean 缓存已配对() {
        return ADB状态缓存 != null &&
                ADB状态缓存.optBoolean("paired", false);
    }

    private boolean 系统无线调试开关已打开() {
        try {
            return Settings.Global.getInt(宿主.getContentResolver(),
                    "adb_wifi_enabled", 0) == 1;
        } catch (Throwable ignored) {
            return false;
        }
    }

    private void 检查配对状态(Runnable 已配对动作, Runnable 未配对动作) {
        if (ADB状态缓存 != null) {
            Runnable 动作 = 缓存已配对() ? 已配对动作 : 未配对动作;
            宿主.runOnUiThread(动作);
            return;
        }
        new Thread(() -> {
            NativeSettingsActivity.工具结果 状态 = 宿主.调用设备工具("device_adb_status",
                    new JSONObject());
            boolean 配对 = 状态.数据 != null &&
                    状态.数据.optBoolean("paired", false);
            if (状态.数据 != null) {
                ADB状态缓存 = 状态.数据;
            }
            宿主.runOnUiThread(配对 ? 已配对动作 : 未配对动作);
        }, "adb-paired-check").start();
    }

    private void 重试无线连接() {
        if (ADB操作中) {
            return;
        }
        ADB操作中 = true;
        ADB期望认证 = "wireless";
        if (ADB状态文本 != null) {
            ADB状态文本.setText("无线调试：正在发现连接端口…");
        }
        Toast.makeText(宿主, "正在重新连接无线调试…", Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            NativeSettingsActivity.工具结果 发现 = 宿主.调用设备工具("device_adb_config",
                    NativeSettingsActivity.参数对象("action", "discover"));
            if (发现.数据 == null) {
                /* 原生 mDNS 有时会拿到旧端口；让系统 NsdManager 再发现一次，
                 * 回调里会 set_port + device_backend。 */
                AgentRuntimeHost.重新发现无线端口(宿主);
            }
            NativeSettingsActivity.工具结果 后端 = 发现.数据 == null ? null : 宿主.调用设备工具(
                    "device_backend", NativeSettingsActivity.参数对象("mode", "adb"));
            String 原因 = 发现.数据 == null
                    ? (发现.错误 == null ? "没有发现无线调试连接端口"
                                        : 发现.错误)
                    : (后端 == null || 后端.数据 == null
                            ? (后端 == null || 后端.错误 == null
                                    ? "ADB 后端连接失败" : 后端.错误)
                            : null);
            final NativeSettingsActivity.工具结果 最终发现 = 发现;
            final String 最终原因 = 原因;
            宿主.runOnUiThread(() -> {
                ADB操作中 = false;
                ADB期望认证 = null;
                if (最终发现.数据 != null) {
                    ADB状态缓存 = 最终发现.数据;
                }
                if (最终原因 == null) {
                    保存设备模式(AgentRuntimeHost.DEVICE_WIRELESS);
                    设备模式待应用 = false;
                    if (设备模式按钮 != null) {
                        设备模式按钮.setText(
                                "设备控制模式：无线调试（点击切换）");
                    }
                    Toast.makeText(宿主, "无线调试已连接",
                            Toast.LENGTH_LONG).show();
                } else {
                    Toast.makeText(宿主,
                            "无线调试连接失败：" + 最终原因,
                            Toast.LENGTH_LONG).show();
                }
                刷新设备摘要();
                刷新ADB状态();
            });
        }, "adb-wireless-retry").start();
    }

    private void 显示配对对话框() {
        显示配对对话框(true);
    }

    private void 显示配对对话框(boolean 显示配对卡) {
        if (ADB状态缓存 != null) {
            显示配对对话框内部(显示配对卡);
            return;
        }
        检查配对状态(() -> {
        }, () -> 显示配对对话框内部(显示配对卡));
    }

    private void 显示配对对话框内部(boolean 显示配对卡) {
        boolean 已配对 = 缓存已配对();
        保存设备模式(AgentRuntimeHost.DEVICE_WIRELESS);
        设备模式待应用 = false;
        AgentRuntimeHost.setDeviceEnabled(宿主, false);
        同步设备控制开关();
        new Thread(() -> AgentBridge.nativeDeviceTool(
                "device_backend", "{\"mode\":\"off\"}"),
                "device-control-pair-off").start();
        if (设备模式按钮 != null) {
            设备模式按钮.setText("设备控制模式：无线调试（点击切换）");
        }
        if (ADB状态文本 != null && !已配对) {
            ADB状态文本.setText("无线调试：等待输入系统显示的 6 位配对码");
        }
        if (显示配对卡) {
            PairingNotification.show(宿主);
        }
        LinearLayout 内容 = new LinearLayout(宿主);
        内容.setOrientation(LinearLayout.VERTICAL);
        int 边距 = dp(20);
        内容.setPadding(边距, dp(8), 边距, 0);

        TextView 说明 = new TextView(宿主);
        说明.setText((已配对 ? "当前已有配对记录；重新配对会替换它。\n\n" : "") +
                "1. 打开系统“无线调试”，点“使用配对码配对设备”，" +
                "会弹出一个窗口，里面有 WLAN 配对码和 IP 地址和端口。\n" +
                "2. 把 6 位配对码填到下面；把弹窗里的 IP:端口 也填到“配对地址”。" +
                "这个端口通常不是无线调试主页显示的端口。\n" +
                "3. 配对地址留空会尝试自动发现；OnePlus 等 ROM 的 mDNS 经常超时，" +
                "手动填更快。\n" +
                "4. 配对成功后会自动连接无线调试连接端口。\n\n" +
                "如果系统无线调试开关打不开，请先临时断开 VPN（如 " +
                "Tailscale）再开启；系统的 Wi-Fi 检测会被 VPN 网络误判。");
        说明.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        内容.addView(说明);

        EditText 配对码 = new EditText(宿主);
        配对码.setHint("6 位配对码");
        配对码.setInputType(InputType.TYPE_CLASS_NUMBER);
        配对码.setFilters(new android.text.InputFilter[]{
                new android.text.InputFilter.LengthFilter(6)});
        内容.addView(配对码);

        EditText 地址 = new EditText(宿主);
        地址.setHint("配对地址 IP:端口（系统配对弹窗里的，例如 192.168.2.141:41283）");
        地址.setInputType(InputType.TYPE_CLASS_TEXT);
        内容.addView(地址);

        AdbNsdDiscovery 配对发现 = new AdbNsdDiscovery(宿主, 60000);
        int 已有配对端口 = AgentRuntimeHost.配对端口();
        if (已有配对端口 > 0) {
            地址.setText("127.0.0.1:" + 已有配对端口);
        }
        androidx.appcompat.app.AlertDialog 对话框 =
                new MaterialAlertDialogBuilder(宿主)
                        .setTitle("配对 Android 11 无线调试")
                        .setView(内容)
                        .setPositiveButton("开始配对", null)
                        .setNeutralButton("打开系统设置", null)
                        .setNegativeButton("取消", null)
                        .create();
        对话框.setOnDismissListener(忽略 -> 配对发现.停止());
        对话框.setOnShowListener(忽略 -> 对话框
                .getButton(androidx.appcompat.app.AlertDialog.BUTTON_POSITIVE)
                .setOnClickListener(v -> {
                    String 码 = 配对码.getText().toString().trim();
                    if (码.length() != 6) {
                        Toast.makeText(宿主, "请输入 6 位配对码",
                                Toast.LENGTH_SHORT).show();
                        return;
                    }
                    String 地址值 = 地址.getText().toString().trim();
                    String 主机 = null;
                    int 端口 = 0;
                    if (!地址值.isEmpty()) {
                        int 冒号 = 地址值.lastIndexOf(':');
                        if (冒号 <= 0 || 冒号 + 1 >= 地址值.length()) {
                            Toast.makeText(宿主,
                                    "地址格式应为 IP:端口",
                                    Toast.LENGTH_SHORT).show();
                            return;
                        }
                        主机 = 地址值.substring(0, 冒号);
                        try {
                            端口 = Integer.parseInt(
                                    地址值.substring(冒号 + 1));
                        } catch (NumberFormatException 异常) {
                            端口 = 0;
                        }
                        if (端口 <= 0 || 端口 > 65535) {
                            Toast.makeText(宿主, "端口无效",
                                    Toast.LENGTH_SHORT).show();
                            return;
                        }
                    }
                    v.setEnabled(false);
                    配对发现.停止();
                    Toast.makeText(宿主, "正在配对，请保持无线调试页面开启…",
                            Toast.LENGTH_LONG).show();
                    JSONObject 参数 = NativeSettingsActivity.参数对象("code", 码);
                    if (主机 != null) {
                        NativeSettingsActivity.参数对象(参数, "host", 主机, "pair_port", 端口);
                    }
                    开始配对(对话框, 参数);
                }));
        对话框.show();
        配对发现.开始(宿主, AdbNsdDiscovery.配对服务类型, 端口 -> {
            if (!对话框.isShowing() || 端口 <= 0 || 端口 > 65535) {
                return;
            }
            if (!地址.getText().toString().trim().isEmpty()) {
                return;
            }
            地址.setText("127.0.0.1:" + 端口);
            AgentRuntimeHost.记录配对端口(端口);
            Toast.makeText(宿主, "已自动发现配对端口 " + 端口,
                    Toast.LENGTH_SHORT).show();
        });
        对话框.getButton(androidx.appcompat.app.AlertDialog.BUTTON_NEUTRAL)
                .setOnClickListener(v -> 打开无线调试设置());
    }

    private void 开始配对(androidx.appcompat.app.AlertDialog 对话框,
                         JSONObject 参数) {
        ADB操作中 = true;
        ADB期望认证 = "wireless";
        if (ADB状态文本 != null) {
            ADB状态文本.setText("无线调试：正在配对，请保持系统配对弹窗开启…");
        }
        new Thread(() -> {
            NativeSettingsActivity.工具结果 配对 = 宿主.调用设备工具("device_adb_pair", 参数);
            if (配对.数据 == null) {
                String 原因 = 配对.错误 == null ? "未知错误" : 配对.错误;
                if (原因.contains("pairing service") ||
                        原因.contains("mDNS") ||
                        原因.contains("timeout")) {
                    原因 += "；请把系统“与设备配对”弹窗里的 IP:端口 填到“配对地址”再试";
                }
                final String 显示原因 = 原因;
                宿主.runOnUiThread(() -> {
                    ADB操作中 = false;
                    ADB期望认证 = null;
                    Toast.makeText(宿主, "配对失败：" + 显示原因,
                            Toast.LENGTH_LONG).show();
                    对话框.dismiss();
                    刷新ADB状态();
                });
                return;
            }
            boolean 有端口 = 配对.数据.optBoolean("port_discovered", false);
            if (!有端口) {
                NativeSettingsActivity.工具结果 发现 = 宿主.调用设备工具("device_adb_config",
                        NativeSettingsActivity.参数对象("action", "discover"));
                有端口 = 发现.数据 != null &&
                        发现.数据.optInt("port", 0) > 0;
            }
            boolean 已发现 = 有端口;
            NativeSettingsActivity.工具结果 配置 = 已发现
                    ? 宿主.调用设备工具("device_adb_config",
                            NativeSettingsActivity.参数对象("auth", "wireless"))
                    : null;
            宿主.runOnUiThread(() -> {
                if (!已发现) {
                    ADB操作中 = false;
                    ADB期望认证 = null;
                    Toast.makeText(宿主,
                            "配对成功，但未发现无线调试连接端口。" +
                            "请确认无线调试仍开启，然后点“配对无线调试…”刷新。",
                            Toast.LENGTH_LONG).show();
                    对话框.dismiss();
                    刷新ADB状态();
                    return;
                }
                if (配置 == null || 配置.数据 == null) {
                    ADB操作中 = false;
                    ADB期望认证 = null;
                    Toast.makeText(宿主,
                            "配对成功，但保存无线配置失败：" +
                            (配置 == null ? "未知错误" : 配置.错误),
                            Toast.LENGTH_LONG).show();
                    对话框.dismiss();
                    刷新ADB状态();
                    return;
                }
                ADB状态缓存 = 配置.数据;
                保存设备模式(AgentRuntimeHost.DEVICE_WIRELESS);
                设备模式待应用 = false;
                对话框.dismiss();
                ADB操作中 = false;
                ADB期望认证 = null;
                if (设备模式按钮 != null) {
                    设备模式按钮.setText("设备控制模式：无线调试（点击切换）");
                }
                Toast.makeText(宿主, "无线调试配对成功，正在连接",
                        Toast.LENGTH_LONG).show();
                刷新设备摘要();
                刷新ADB状态();
                设置设备控制开关(true);
            });
        }, "adb-pair").start();
    }

    private int dp(int 值) {
        return UiStyle.dp(宿主, 值);
    }

    private String 设备模式名称() {
        String 模式 = AgentRuntimeHost.deviceMode(宿主);
        if (AgentRuntimeHost.DEVICE_CLASSIC.equals(模式)) {
            return "经典 ADB";
        }
        if (AgentRuntimeHost.DEVICE_WIRELESS.equals(模式)) {
            return "无线调试";
        }
        if (AgentRuntimeHost.DEVICE_ROOT.equals(模式)) {
            return "Root";
        }
        return "无障碍";
    }

    private void 刷新设备摘要() {
        if (设备摘要 == null) {
            return;
        }
        String 模式 = AgentRuntimeHost.deviceMode(宿主);
        boolean 无线 = AgentRuntimeHost.DEVICE_WIRELESS.equals(模式);
        boolean 经典 = AgentRuntimeHost.DEVICE_CLASSIC.equals(模式);
        boolean adb = 无线 || 经典;
        boolean 已启用 = AgentRuntimeHost.deviceEnabled(宿主);
        String 说明;
        if (无线) {
            boolean 已配对 = ADB状态缓存 != null &&
                    ADB状态缓存.optBoolean("paired", false);
            int 端口 = ADB状态缓存 == null ? 0
                                          : ADB状态缓存.optInt("port", 0);
            说明 = "无线调试（Android 11 配对）：" +
                    (已配对
                            ? "已配对" + (端口 > 0 ? "，连接端口 " + 端口
                                                  : "，等待发现连接端口")
                            : "尚未配对，打开开关会先引导配对") +
                    "。\n配对一次后自动发现端口并连接，不需要 USB。";
        } else if (经典) {
            说明 = "经典 ADB：连接 127.0.0.1:5555 的已有 adbd"
                    + "（需要手动 adb tcpip 或终端启动）。\n"
                    + "普通手机推荐改用无线调试。";
        } else if (AgentRuntimeHost.DEVICE_ROOT.equals(模式)) {
            说明 = "Root 模式：宿主持有 root 时直接执行设备操作。";
        } else {
            说明 = DeviceAccessibilityService.isEnabled()
                    ? "无障碍服务已开启。"
                    : "无障碍服务未开启（启用前需要先开启服务）。";
        }
        设备摘要.setText("当前设备控制模式：" + 设备模式名称() +
                (已启用 ? "（已启用）" : "（未启用）") + "\n" + 说明);
        if (设备控制开关 != null) {
            同步设备控制开关();
        }
        if (无线调试按钮 != null) {
            无线调试按钮.setVisibility(无线 ? View.VISIBLE : View.GONE);
        }
        if (ADB授权组 != null) {
            ADB授权组.setVisibility(View.GONE);
        }
        if (ADB状态文本 != null) {
            ADB状态文本.setVisibility(adb ? View.VISIBLE : View.GONE);
        }
        if (ADB配对按钮 != null) {
            boolean 已配对 = ADB状态缓存 != null &&
                    ADB状态缓存.optBoolean("paired", false);
            ADB配对按钮.setVisibility(无线 ? View.VISIBLE : View.GONE);
            ADB配对按钮.setText(已配对 ? "重新配对无线调试…"
                                        : "配对无线调试…");
        }
    }

    private void 应用ADB授权选择() {
        if (ADB授权组 == null || ADB经典按钮 == null) {
            return;
        }
        String 认证 = ADB期望认证;
        if (认证 == null && ADB状态缓存 != null) {
            认证 = ADB状态缓存.optString("auth");
        }
        boolean 无线 = "wireless".equals(认证);
        更新ADB授权 = true;
        ADB授权组.check(无线 ? ADB无线按钮.getId() : ADB经典按钮.getId());
        更新ADB授权 = false;
    }

    private void 刷新ADB状态() {
        if (ADB状态文本 == null || ADB操作中) {
            return;
        }
        final String 界面模式 = AgentRuntimeHost.deviceMode(宿主);
        ADB状态文本.setText("正在读取 ADB 状态…");
        new Thread(() -> {
            NativeSettingsActivity.工具结果 结果 = 宿主.调用设备工具("device_adb_status",
                    new JSONObject());
            宿主.runOnUiThread(() -> {
                if (ADB操作中) {
                    return;
                }
                if (结果.数据 == null) {
                    ADB状态文本.setText("ADB 状态读取失败：" +
                            (结果.错误 == null ? "未知错误" : 结果.错误));
                    return;
                }
                ADB状态缓存 = 结果.数据;
                boolean 无线 = AgentRuntimeHost.DEVICE_WIRELESS.equals(
                        界面模式);
                boolean 已配对 = 结果.数据.optBoolean("paired", false);
                int 端口 = 结果.数据.optInt("port", 0);
                String 文本;
                if (无线) {
                    文本 = 已配对
                            ? "无线调试：已配对" +
                              (端口 > 0 ? "，连接端口 " + 端口
                                        : "，尚未发现连接端口（点“配对”刷新）")
                            : "无线调试：尚未配对";
                    String GUID = 结果.数据.optString("guid", "");
                    if (已配对 && !GUID.isEmpty()) {
                        文本 += "\n设备：" + GUID;
                    }
                    try {
                        if (Settings.Global.getInt(宿主.getContentResolver(),
                                "adb_wifi_enabled", 0) != 1) {
                            文本 += "\n系统无线调试开关：已关闭";
                        }
                    } catch (Throwable ignored) {
                    }
                } else {
                    文本 = "经典 ADB：连接 127.0.0.1:" +
                            结果.数据.optInt("classic_port", 5555);
                }
                String 后端 = 结果.数据.optString("backend", "");
                if (!后端.isEmpty() &&
                        AgentRuntimeHost.deviceEnabled(宿主)) {
                    boolean 已连接 = 结果.数据.optBoolean("ready", false);
                    文本 += "\n后端：" + 后端 +
                            (已连接 ? "（已连接）" : "（未连接）");
                }
                文本 += "\n设备控制：" +
                        (AgentRuntimeHost.deviceEnabled(宿主)
                                ? "已启用" : "未启用");
                ADB状态文本.setText(文本);
                刷新设备摘要();
                同步设备控制开关();
            });
        }, "adb-status").start();
    }

    private void 保存设备模式(String 模式) {
        AgentRuntimeHost.preferences(宿主).edit()
                .putString("device_mode", 模式).apply();
    }

    void 打开无障碍设置() {
        try {
            宿主.startActivity(new Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS));
        } catch (Exception error) {
            Toast.makeText(宿主, "无法打开无障碍设置", Toast.LENGTH_SHORT)
                    .show();
        }
    }

    private boolean 尝试直接无线调试组件() {
        Intent 直接 = new Intent();
        直接.setComponent(new ComponentName(
                "com.android.settings",
                "com.android.settings.Settings$WirelessDebuggingActivity"));
        直接.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        if (直接.resolveActivity(宿主.getPackageManager()) != null) {
            try {
                宿主.startActivity(直接);
                return true;
            } catch (Exception ignored) {
            }
        }
        return false;
    }

    private boolean 尝试无线调试片段() {
        Intent 页面 = new Intent();
        页面.setComponent(new ComponentName(
                "com.android.settings",
                "com.android.settings.SubSettings"));
        页面.putExtra(":settings:show_fragment",
                "com.android.settings.development.WirelessDebuggingFragment");
        页面.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            宿主.startActivity(页面);
            return true;
        } catch (Exception ignored) {
            return false;
        }
    }

    private void 打开开发者选项() {
        try {
            宿主.startActivity(new Intent(
                    Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            return;
        } catch (Exception ignored) {
        }
        try {
            宿主.startActivity(new Intent(Settings.ACTION_SETTINGS)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            return;
        } catch (Exception ignored) {
        }
        Toast.makeText(宿主, "无法打开无线调试/开发者选项设置",
                Toast.LENGTH_LONG).show();
    }

    private void 打开无线调试设置() {
        打开无线调试设置(true);
    }

    /** 无线调试开关打开但尚未配对：自动跳系统页面，同时保留通知输入框
     * 和 App 内配对对话框（部分 ROM 的通知不支持 RemoteInput）。 */
    private void 自动进入无线配对() {
        记录诊断("auto_pair mode=wireless");
        boolean 通知 = PairingNotification.show(宿主);
        if (ADB状态文本 != null) {
            ADB状态文本.setText(通知
                    ? "无线调试：请在系统页面点“使用配对码配对设备”，"
                            + "然后下拉通知栏输入 6 位配对码"
                    : "无线调试：请在配对卡片中点“打开系统设置”，"
                            + "输入系统显示的 6 位配对码");
        }
        显示配对对话框(false);
        if (通知) {
            Toast.makeText(宿主,
                    "已打开无线调试页面；可下拉通知栏或回到这里输入配对码",
                    Toast.LENGTH_LONG).show();
        } else {
            Toast.makeText(宿主,
                    "通知不可用；从系统设置返回后在这张配对卡片输入配对码",
                    Toast.LENGTH_LONG).show();
            if (Build.VERSION.SDK_INT >= 33 &&
                    宿主.checkSelfPermission(
                            Manifest.permission.POST_NOTIFICATIONS) !=
                            PackageManager.PERMISSION_GRANTED) {
                宿主.requestPermissions(new String[]{
                        Manifest.permission.POST_NOTIFICATIONS}, 4108);
            }
        }
        /* 无线没连上就必须打开系统无线调试页，让用户开开关或配对。 */
        打开无线调试设置(false);
    }

    private void 导出日志() {
        List<File> 日志 = RunLog.list(宿主);
        if (日志.isEmpty()) {
            Toast.makeText(宿主, "还没有运行日志", Toast.LENGTH_SHORT).show();
            return;
        }
        String[] 名称 = new String[日志.size()];
        boolean[] 选中 = new boolean[日志.size()];
        for (int 索引 = 0; 索引 < 日志.size(); 索引++) {
            名称[索引] = RunLog.describe(日志.get(索引));
        }
        androidx.appcompat.app.AlertDialog 对话框 =
                new MaterialAlertDialogBuilder(宿主)
                        .setTitle("选择要导出的运行日志")
                        .setMultiChoiceItems(名称, 选中,
                                (dialog, which, checked) ->
                                        选中[which] = checked)
                        .setNegativeButton("取消", null)
                        .setPositiveButton("导出", null)
                        .create();
        对话框.setOnShowListener(忽略 -> 对话框.getButton(
                androidx.appcompat.app.AlertDialog.BUTTON_POSITIVE)
                .setOnClickListener(v -> {
                    ArrayList<File> 选择 = new ArrayList<>();
                    for (int 索引 = 0; 索引 < 日志.size(); 索引++) {
                        if (选中[索引]) {
                            选择.add(日志.get(索引));
                        }
                    }
                    if (选择.isEmpty()) {
                        Toast.makeText(宿主, "至少选择一份日志",
                                Toast.LENGTH_SHORT).show();
                        return;
                    }
                    对话框.dismiss();
                    分享日志(选择);
                }));
        对话框.show();
    }

    private void 分享日志(List<File> 日志) {
        ArrayList<Uri> 地址 = new ArrayList<>();
        ClipData 剪贴 = null;
        try {
            for (File 文件 : 日志) {
                Uri uri = androidx.core.content.FileProvider.getUriForFile(
                        宿主, 宿主.getPackageName() + ".files", 文件);
                地址.add(uri);
                if (剪贴 == null) {
                    剪贴 = ClipData.newRawUri("AndroidAgent log", uri);
                } else {
                    剪贴.addItem(new ClipData.Item(uri));
                }
            }
            Intent 发送 = new Intent(Intent.ACTION_SEND_MULTIPLE);
            发送.setType("text/plain");
            发送.putParcelableArrayListExtra(Intent.EXTRA_STREAM, 地址);
            发送.setClipData(剪贴);
            发送.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            宿主.startActivity(Intent.createChooser(发送, "发送运行日志"));
        } catch (Throwable 错误) {
            Toast.makeText(宿主, "导出失败：" + 错误.getMessage(),
                    Toast.LENGTH_LONG).show();
        }
    }

    private void 打开无线调试设置(boolean 显示配对卡) {
        if (显示配对卡 && !缓存已配对()) {
            PairingNotification.show(宿主);
        }
        if (显示配对卡) {
            if (ADB状态文本 != null) {
                ADB状态文本.setText("无线调试：正在打开系统设置…");
            }
        }
        if (Build.VERSION.SDK_INT < 30) {
            Toast.makeText(宿主, "系统版本低于 Android 11，不支持无线调试配对",
                    Toast.LENGTH_LONG).show();
            return;
        }
        /* ADB/无线调试模式不调用 su：root 是 Root 后端专用的。
         * 这里只用公开的 Settings 入口；ROM 拦截时回退开发者选项，
         * 让用户自己点“无线调试”。 */
        final String 开启提示 =
                AgentRuntimeHost.尝试开启无线调试ForPairing(宿主);
        if (开启提示 != null) {
            Toast.makeText(宿主, 开启提示, Toast.LENGTH_LONG).show();
        }
        /* 系统页立即打开；开关写入和后续连接都不应该挡在跳转前面。 */
        if (尝试直接无线调试组件()) {
            return;
        }
        if (尝试无线调试片段()) {
            return;
        }
        打开开发者选项();
    }

    /** 只保存模式；真正启用由“设备控制”开关完成。 */
    private void 选择设备模式(String 模式) {
        if (!AgentRuntimeHost.DEVICE_ACCESSIBILITY.equals(模式) &&
                !AgentRuntimeHost.DEVICE_CLASSIC.equals(模式) &&
                !AgentRuntimeHost.DEVICE_WIRELESS.equals(模式) &&
                !AgentRuntimeHost.DEVICE_ROOT.equals(模式)) {
            return;
        }
        保存设备模式(模式);
        设备模式待应用 = false;
        无线待返回启用 = false;
        boolean 无障碍无服务 =
                AgentRuntimeHost.DEVICE_ACCESSIBILITY.equals(模式) &&
                !DeviceAccessibilityService.isEnabled();
        无障碍待授权 = 无障碍无服务;
        AgentRuntimeHost.setDeviceEnabled(宿主, false);
        new Thread(() -> AgentBridge.nativeDeviceTool(
                "device_backend", "{\"mode\":\"off\"}"),
                "device-control-mode-off").start();
        if (设备模式按钮 != null) {
            设备模式按钮.setText("设备控制模式：" + 设备模式名称() +
                    "（点击切换）");
        }
        同步设备控制开关();
        刷新设备摘要();
        刷新ADB状态();
        if (无障碍无服务) {
            if (设备摘要 != null) {
                设备摘要.setText("当前设备控制模式：无障碍（未启用）\n"
                        + "已打开系统无障碍设置；开启 AndroidAgent 设备控制后返回，"
                        + "会自动打开开关。");
            }
            Toast.makeText(宿主,
                    "已打开无障碍设置；开启服务后返回会自动打开开关",
                    Toast.LENGTH_LONG).show();
            打开无障碍设置();
            return;
        }
        if (AgentRuntimeHost.DEVICE_WIRELESS.equals(模式)) {
            Toast.makeText(宿主, "已选择无线调试；打开开关开始配对或连接",
                    Toast.LENGTH_LONG).show();
            return;
        }
        Toast.makeText(宿主, "已选择 " + 设备模式名称() + "；打开开关启用",
                Toast.LENGTH_LONG).show();
    }

    /** 设备模式选择对话框；只保存模式，真正启用由控制开关完成。 */
    private void 显示设备模式选择() {
        String[] 模式 = {
                AgentRuntimeHost.DEVICE_CLASSIC,
                AgentRuntimeHost.DEVICE_WIRELESS,
                AgentRuntimeHost.DEVICE_ROOT,
        };
        String[] 名称 = {"经典 ADB", "无线调试", "Root"};
        int 当前 = 0;
        String 已选 = AgentRuntimeHost.deviceMode(宿主);
        for (int 索引 = 0; 索引 < 模式.length; 索引++) {
            if (模式[索引].equals(已选)) {
                当前 = 索引;
            }
        }
        new MaterialAlertDialogBuilder(宿主)
                .setTitle("选择设备控制后端")
                .setSingleChoiceItems(名称, 当前, (dialog, which) -> {
                    dialog.dismiss();
                    选择设备模式(模式[which]);
                })
                .setNegativeButton("取消", null)
                .show();
    }

    /** 后台开关只把用户操作转给 Activity 的后台服务流程。 */
}
