package dev.androidagent;

import android.Manifest;
import android.app.ActivityManager;
import android.content.ClipData;
import android.content.ComponentName;
import android.content.Intent;
import android.media.projection.MediaProjectionManager;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.Color;
import android.hardware.Sensor;
import android.hardware.SensorManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.provider.Settings;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AppCompatActivity;
import androidx.core.graphics.Insets;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;

import com.google.android.material.appbar.MaterialToolbar;
import com.google.android.material.bottomsheet.BottomSheetBehavior;
import com.google.android.material.bottomsheet.BottomSheetDialog;
import com.google.android.material.button.MaterialButton;
import com.google.android.material.button.MaterialButtonToggleGroup;
import com.google.android.material.card.MaterialCardView;
import com.google.android.material.color.MaterialColors;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import com.google.android.material.materialswitch.MaterialSwitch;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public final class NativeSettingsActivity extends AppCompatActivity {
    private final Handler 主线程 = new Handler(Looper.getMainLooper());
    private final Runnable 自动保存任务 = this::自动保存;
    private final ExecutorService 保存执行器 =
            Executors.newSingleThreadExecutor();
    private JSONObject root;
    private String profileName = "";
    private EditText nameEdit;
    private EditText urlEdit;
    private EditText modelEdit;
    private EditText keyEdit;
    private EditText contextEdit;
    private TextView pluginSummary;
    private MaterialButton pluginManageButton;
    private TextView 设备摘要;
    private MaterialButton 设备模式按钮;
    private MaterialSwitch 设备控制开关;
    private boolean 更新设备控制开关;
    private boolean 设备开关操作中;
    /* 因系统无线调试开关关闭而跳到系统页；返回时若已打开就自动继续启用。 */
    private boolean 无线待返回启用;
    /* 用户已打开无障碍模式开关，但系统服务还没开；返回设置页后自动生效。 */
    private boolean 无障碍待授权;
    private MaterialButton 无线调试按钮;
    private MaterialButtonToggleGroup ADB授权组;
    private MaterialButton ADB经典按钮;
    private MaterialButton ADB无线按钮;
    private MaterialButton ADB配对按钮;
    private TextView ADB状态文本;
    private boolean 更新ADB授权;
    private JSONObject ADB状态缓存;
    private boolean ADB操作中;
    private String ADB期望认证;
    private boolean 设备模式待应用;
    private MaterialSwitch 后台开关;
    private boolean 更新后台开关;
    private boolean 待启用后台;
    private TextView 后台摘要视图;
    private TextView 后台状态视图;
    private MaterialButton 电池豁免按钮;
    private TextView 感知摘要;
    private MaterialSwitch 感知总开关;
    private boolean 更新感知总开关;
    private JSONObject 最近权限数据;
    private boolean 感知插件已启用;
    private LinearLayout 设备高级区域;
    private MaterialSwitch[] 感知类别开关;
    private String[] 感知类别键;
    private boolean 待启用听觉;
    private boolean 待启用系统听觉;
    private String 待启用感知类别;
    private boolean 待启用摄像头;
    private boolean 待启用运动;
    private boolean 待启用环境;
    private boolean 更新感知类别;
    private MaterialButton 权限刷新按钮;
    private MaterialButton 查看感知按钮;
    private volatile int 权限刷新代;
    private TextView workspaceLabel;
    private MaterialButtonToggleGroup providerGroup;
    private MaterialButton openAiButton;
    private MaterialButton anthropicButton;
    private ScrollView 滚动区域;
    private View 根视图;
    private LinearLayout 内容区域;
    private TextView 保存状态;
    private BottomSheetDialog 插件管理面板;
    private boolean 载入字段;
    private boolean 有未保存修改;
    private int 保存代;
    private boolean 密钥已编辑;
    private boolean 配置可用 = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        /* 先用空配置把界面搭出来，nativeConfig 放到后台：宿主忙时它会
         * 等 10 秒，放在主线程会直接 ANR。配置读取完成前禁止自动保存，
         * 否则空 root 会覆盖磁盘上的密钥和档案。 */
        root = new JSONObject();
        buildUi();
        loadFields();
        if (保存状态 != null) {
            保存状态.setText("正在加载配置…");
        }
        new Thread(() -> {
            String json = AgentBridge.nativeConfig();
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                配置可用 = json != null;
                try {
                    root = json == null ? new JSONObject()
                                        : new JSONObject(json);
                } catch (JSONException e) {
                    配置可用 = false;
                    root = new JSONObject();
                }
                NativeAgentActivity.补全档案思考强度(root);
                profileName = root.optString("current_profile", "");
                loadFields();
                if (!配置可用 && 保存状态 != null) {
                    保存状态.setText("配置读取失败，已禁用自动保存");
                }
            });
        }, "settings-config").start();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (设备模式待应用) {
            设备模式待应用 = false;
        }
        if (无线待返回启用 && 设备控制开关 != null &&
                AgentRuntimeHost.DEVICE_WIRELESS.equals(
                        AgentRuntimeHost.deviceMode(this))) {
            boolean 已打开 = 系统无线调试开关已打开();
            无线待返回启用 = false;
            if (已打开) {
                设置设备控制开关(true);
                return;
            }
        }
        if (无障碍待授权 && 设备控制开关 != null &&
                AgentRuntimeHost.DEVICE_ACCESSIBILITY.equals(
                        AgentRuntimeHost.deviceMode(this))) {
            if (DeviceAccessibilityService.isEnabled()) {
                无障碍待授权 = false;
                设置设备控制开关(true);
                return;
            }
            /* 从无障碍设置返回但服务仍未开启：开关必须回到关闭，
             * 不能显示一个实际不可用的“已开启”。 */
            无障碍待授权 = false;
            AgentRuntimeHost.setDeviceEnabled(this, false);
            同步设备控制开关();
            Toast.makeText(this, "无障碍服务未开启，设备控制已关闭",
                    Toast.LENGTH_LONG).show();
        }
        同步设备控制开关();
        if (!AgentRuntimeHost.deviceEnabled(this)) {
            new Thread(() -> AgentBridge.nativeDeviceTool(
                    "device_backend", "{\"mode\":\"off\"}"),
                    "device-control-resume-off").start();
        }
        刷新设备摘要();
        /* 先让设置页完成第一帧，再发起 ADB/权限查询；这些查询在宿主忙时
         * 可能占几百毫秒，放在 onResume 同步阶段会让页面显得“卡几秒”。 */
        主线程.postDelayed(() -> {
            if (isFinishing() || isDestroyed()) {
                return;
            }
            刷新ADB状态();
            刷新权限摘要();
        }, 120);
    }

    private void 同步设备控制开关() {
        if (设备控制开关 == null || 设备开关操作中) {
            return;
        }
        更新设备控制开关 = true;
        设备控制开关.setChecked(AgentRuntimeHost.deviceEnabled(this));
        更新设备控制开关 = false;
    }

    private static final class 工具结果 {
        final JSONObject 数据;
        final String 错误;

        工具结果(JSONObject 数据, String 错误) {
            this.数据 = 数据;
            this.错误 = 错误;
        }
    }

    private static JSONObject 参数对象(Object... 键值) {
        JSONObject 对象 = new JSONObject();
        for (int 索引 = 0; 索引 + 1 < 键值.length; 索引 += 2) {
            try {
                对象.put(String.valueOf(键值[索引]), 键值[索引 + 1]);
            } catch (JSONException ignored) {
            }
        }
        return 对象;
    }

    private void 记录诊断(String 文本) {
        RunLog.append("device", 文本);
    }

    private 工具结果 调用设备工具(String 工具, JSONObject 参数) {
        for (int 尝试 = 0; 尝试 < 2; 尝试++) {
            try {
                String 原始 = AgentBridge.nativeDeviceTool(
                        工具, 参数.toString());
                if (原始 == null) {
                    if (尝试 == 0 && 短暂等待()) {
                        continue;
                    }
                    return new 工具结果(null, "宿主没有返回结果");
                }
                JSONObject 外壳 = new JSONObject(原始);
                int 状态 = 外壳.optInt("status", -1);
                String 错误 = 外壳.optString("error", "");
                if (状态 != 0) {
                    记录诊断("tool=" + 工具 + " status=" + 状态 +
                            " error=" + (错误.isEmpty() ? "(empty)" : 错误));
                    /* 宿主/插件 runner 正在启动时 tools.device 可能尚未注册，
                     * 表现为 -17/unknown tool 或 -1；稍等后重试一次。 */
                    if ((状态 == -17 || 状态 == -1) && 尝试 == 0 &&
                            短暂等待()) {
                        continue;
                    }
                    return new 工具结果(
                            null,
                            错误.isEmpty()
                                    ? "工具调用失败（" + 工具 + "，status=" +
                                            状态 + "）"
                                    : 错误);
                }
                String 文本 = 外壳.optString("text", "");
                JSONObject 数据;
                if (文本.isEmpty()) {
                    数据 = new JSONObject();
                } else {
                    try {
                        数据 = new JSONObject(文本);
                    } catch (JSONException 非JSON) {
                        /* device_backend/device_shell 等工具返回纯文本；状态 0
                         * 就是成功，不能因为不是 JSON 把整个调用判成失败。 */
                        数据 = new JSONObject();
                        数据.put("text", 文本);
                    }
                }
                return new 工具结果(数据, null);
            } catch (Exception 异常) {
                if (尝试 == 0 && 短暂等待()) {
                    continue;
                }
                return new 工具结果(null, 异常.getMessage());
            }
        }
        return new 工具结果(null, "工具调用失败（" + 工具 + "）");
    }

    private static boolean 短暂等待() {
        try {
            Thread.sleep(250);
            return true;
        } catch (InterruptedException 中断) {
            Thread.currentThread().interrupt();
            return false;
        }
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
        String 模式 = AgentRuntimeHost.deviceMode(this);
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
                runOnUiThread(() -> {
                    设备开关操作中 = false;
                    AgentRuntimeHost.setDeviceEnabled(this, false);
                    更新设备控制开关 = true;
                    设备控制开关.setEnabled(true);
                    设备控制开关.setChecked(false);
                    更新设备控制开关 = false;
                    if (ADB状态文本 != null) {
                        ADB状态文本.setText("设备控制：已关闭");
                    }
                    Toast.makeText(this, "设备控制已关闭",
                            Toast.LENGTH_SHORT).show();
                    刷新设备摘要();
                    刷新权限摘要();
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
            AgentRuntimeHost.setDeviceEnabled(this, false);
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
            Toast.makeText(this,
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
                AgentRuntimeHost.setDeviceEnabled(this, false);
                更新设备控制开关 = true;
                设备控制开关.setEnabled(true);
                设备控制开关.setChecked(false);
                更新设备控制开关 = false;
                if (ADB状态文本 != null) {
                    ADB状态文本.setText(
                            "系统无线调试开关已关闭；请在系统页面打开后再回来");
                }
                Toast.makeText(this,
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
        AgentRuntimeHost.setDeviceEnabled(this, true);
        if (ADB状态文本 != null) {
            ADB状态文本.setText("设备控制：正在连接 "
                    + 设备模式名称() + "…");
        }
        Toast.makeText(this, "正在连接设备控制…", Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            /* 上次 runner 异常可能让宿主把 tools.device 写进 disabled；
             * 打开设备控制前先纠正，否则后面所有 ADB 工具都是 -17。 */
            AgentRuntimeHost.确保设备插件启用(this);
            激活结果 结果 = 激活设备模式(模式);
            if (结果.错误 != null) {
                AgentBridge.nativeDeviceTool("device_backend",
                        "{\"mode\":\"off\"}");
            }
            runOnUiThread(() -> {
                记录诊断("activation mode=" + 模式 + " error=" +
                        (结果.错误 == null ? "(ok)" : 结果.错误) +
                        " need_pair=" + 结果.需要配对 +
                        " paired=" + 缓存已配对());
                设备开关操作中 = false;
                更新设备控制开关 = true;
                设备控制开关.setEnabled(true);
                设备控制开关.setChecked(结果.错误 == null);
                更新设备控制开关 = false;
                AgentRuntimeHost.setDeviceEnabled(this, 结果.错误 == null);
                if (结果.错误 == null) {
                    Toast.makeText(this, "设备控制已启用：" + 设备模式名称(),
                            Toast.LENGTH_LONG).show();
                } else if (AgentRuntimeHost.是无线模式(模式)) {
                    /* 已经配对过、系统配对列表里还有本 App 的 key 时，
                     * 端口变了只需要重新发现连接端口，不能再弹配对；
                     * 只有配对被撤销/认证失败才进入配对流程。 */
                    if (结果.需要配对 || !缓存已配对()) {
                        自动进入无线配对();
                    } else {
                        Toast.makeText(this,
                                "无线调试已配对，正在重新发现连接端口…",
                                Toast.LENGTH_LONG).show();
                        重试无线连接();
                    }
                } else {
                    Toast.makeText(this,
                            "无法启用设备控制：" + 结果.错误,
                            Toast.LENGTH_LONG).show();
                }
                刷新设备摘要();
                刷新ADB状态();
                刷新权限摘要();
            });
        }, "device-control-on").start();
    }

    private 激活结果 激活设备模式(String 模式) {
        if (AgentRuntimeHost.DEVICE_WIRELESS.equals(模式)) {
            String 提示 = null;
            if (Build.VERSION.SDK_INT >= 30) {
                提示 = AgentRuntimeHost.尝试开启无线调试(this);
            }
            工具结果 状态 = 调用设备工具("device_adb_status",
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
            工具结果 配置 = 调用设备工具("device_adb_config",
                    参数对象("auth", "wireless"));
            if (配置.数据 == null) {
                String 原因 = 配置.错误 == null
                        ? "无法保存无线 ADB 配置" : 配置.错误;
                return new 激活结果(原因, 配对相关错误(原因));
            }
            ADB状态缓存 = 配置.数据;
        } else if (AgentRuntimeHost.DEVICE_CLASSIC.equals(模式)) {
            工具结果 配置 = 调用设备工具("device_adb_config",
                    参数对象("auth", "classic"));
            if (配置.数据 == null) {
                return new 激活结果(配置.错误 == null
                        ? "无法保存经典 ADB 配置" : 配置.错误, false);
            }
            ADB状态缓存 = 配置.数据;
        }
        String 后端模式 = AgentRuntimeHost.是ADB模式(模式) ? "adb" : 模式;
        工具结果 后端 = 调用设备工具("device_backend",
                参数对象("mode", 后端模式));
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
            return Settings.Global.getInt(getContentResolver(),
                    "adb_wifi_enabled", 0) == 1;
        } catch (Throwable ignored) {
            return false;
        }
    }

    private void 检查配对状态(Runnable 已配对动作, Runnable 未配对动作) {
        if (ADB状态缓存 != null) {
            Runnable 动作 = 缓存已配对() ? 已配对动作 : 未配对动作;
            runOnUiThread(动作);
            return;
        }
        new Thread(() -> {
            工具结果 状态 = 调用设备工具("device_adb_status",
                    new JSONObject());
            boolean 配对 = 状态.数据 != null &&
                    状态.数据.optBoolean("paired", false);
            if (状态.数据 != null) {
                ADB状态缓存 = 状态.数据;
            }
            runOnUiThread(配对 ? 已配对动作 : 未配对动作);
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
        Toast.makeText(this, "正在重新连接无线调试…", Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            工具结果 发现 = 调用设备工具("device_adb_config",
                    参数对象("action", "discover"));
            if (发现.数据 == null) {
                /* 原生 mDNS 有时会拿到旧端口；让系统 NsdManager 再发现一次，
                 * 回调里会 set_port + device_backend。 */
                AgentRuntimeHost.重新发现无线端口(this);
            }
            工具结果 后端 = 发现.数据 == null ? null : 调用设备工具(
                    "device_backend", 参数对象("mode", "adb"));
            String 原因 = 发现.数据 == null
                    ? (发现.错误 == null ? "没有发现无线调试连接端口"
                                        : 发现.错误)
                    : (后端 == null || 后端.数据 == null
                            ? (后端 == null || 后端.错误 == null
                                    ? "ADB 后端连接失败" : 后端.错误)
                            : null);
            final 工具结果 最终发现 = 发现;
            final String 最终原因 = 原因;
            runOnUiThread(() -> {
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
                    Toast.makeText(this, "无线调试已连接",
                            Toast.LENGTH_LONG).show();
                } else {
                    Toast.makeText(this,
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
        AgentRuntimeHost.setDeviceEnabled(this, false);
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
            PairingNotification.show(this);
        }
        LinearLayout 内容 = new LinearLayout(this);
        内容.setOrientation(LinearLayout.VERTICAL);
        int 边距 = dp(20);
        内容.setPadding(边距, dp(8), 边距, 0);

        TextView 说明 = new TextView(this);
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

        EditText 配对码 = new EditText(this);
        配对码.setHint("6 位配对码");
        配对码.setInputType(InputType.TYPE_CLASS_NUMBER);
        配对码.setFilters(new android.text.InputFilter[]{
                new android.text.InputFilter.LengthFilter(6)});
        内容.addView(配对码);

        EditText 地址 = new EditText(this);
        地址.setHint("配对地址 IP:端口（系统配对弹窗里的，例如 192.168.2.141:41283）");
        地址.setInputType(InputType.TYPE_CLASS_TEXT);
        内容.addView(地址);

        AdbNsdDiscovery 配对发现 = new AdbNsdDiscovery(this, 60000);
        int 已有配对端口 = AgentRuntimeHost.配对端口();
        if (已有配对端口 > 0) {
            地址.setText("127.0.0.1:" + 已有配对端口);
        }
        androidx.appcompat.app.AlertDialog 对话框 =
                new MaterialAlertDialogBuilder(this)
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
                        Toast.makeText(this, "请输入 6 位配对码",
                                Toast.LENGTH_SHORT).show();
                        return;
                    }
                    String 地址值 = 地址.getText().toString().trim();
                    String 主机 = null;
                    int 端口 = 0;
                    if (!地址值.isEmpty()) {
                        int 冒号 = 地址值.lastIndexOf(':');
                        if (冒号 <= 0 || 冒号 + 1 >= 地址值.length()) {
                            Toast.makeText(this,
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
                            Toast.makeText(this, "端口无效",
                                    Toast.LENGTH_SHORT).show();
                            return;
                        }
                    }
                    v.setEnabled(false);
                    配对发现.停止();
                    Toast.makeText(this, "正在配对，请保持无线调试页面开启…",
                            Toast.LENGTH_LONG).show();
                    JSONObject 参数 = 参数对象("code", 码);
                    if (主机 != null) {
                        参数对象(参数, "host", 主机, "pair_port", 端口);
                    }
                    开始配对(对话框, 参数);
                }));
        对话框.show();
        配对发现.开始(this, AdbNsdDiscovery.配对服务类型, 端口 -> {
            if (!对话框.isShowing() || 端口 <= 0 || 端口 > 65535) {
                return;
            }
            if (!地址.getText().toString().trim().isEmpty()) {
                return;
            }
            地址.setText("127.0.0.1:" + 端口);
            AgentRuntimeHost.记录配对端口(端口);
            Toast.makeText(this, "已自动发现配对端口 " + 端口,
                    Toast.LENGTH_SHORT).show();
        });
        对话框.getButton(androidx.appcompat.app.AlertDialog.BUTTON_NEUTRAL)
                .setOnClickListener(v -> 打开无线调试设置());
    }

    private static void 参数对象(JSONObject 对象, Object... 键值) {
        for (int 索引 = 0; 索引 + 1 < 键值.length; 索引 += 2) {
            try {
                对象.put(String.valueOf(键值[索引]), 键值[索引 + 1]);
            } catch (JSONException ignored) {
            }
        }
    }

    private void 开始配对(androidx.appcompat.app.AlertDialog 对话框,
                         JSONObject 参数) {
        ADB操作中 = true;
        ADB期望认证 = "wireless";
        if (ADB状态文本 != null) {
            ADB状态文本.setText("无线调试：正在配对，请保持系统配对弹窗开启…");
        }
        new Thread(() -> {
            工具结果 配对 = 调用设备工具("device_adb_pair", 参数);
            if (配对.数据 == null) {
                String 原因 = 配对.错误 == null ? "未知错误" : 配对.错误;
                if (原因.contains("pairing service") ||
                        原因.contains("mDNS") ||
                        原因.contains("timeout")) {
                    原因 += "；请把系统“与设备配对”弹窗里的 IP:端口 填到“配对地址”再试";
                }
                final String 显示原因 = 原因;
                runOnUiThread(() -> {
                    ADB操作中 = false;
                    ADB期望认证 = null;
                    Toast.makeText(this, "配对失败：" + 显示原因,
                            Toast.LENGTH_LONG).show();
                    对话框.dismiss();
                    刷新ADB状态();
                });
                return;
            }
            boolean 有端口 = 配对.数据.optBoolean("port_discovered", false);
            if (!有端口) {
                工具结果 发现 = 调用设备工具("device_adb_config",
                        参数对象("action", "discover"));
                有端口 = 发现.数据 != null &&
                        发现.数据.optInt("port", 0) > 0;
            }
            boolean 已发现 = 有端口;
            工具结果 配置 = 已发现
                    ? 调用设备工具("device_adb_config",
                            参数对象("auth", "wireless"))
                    : null;
            runOnUiThread(() -> {
                if (!已发现) {
                    ADB操作中 = false;
                    ADB期望认证 = null;
                    Toast.makeText(this,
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
                    Toast.makeText(this,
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
                Toast.makeText(this, "无线调试配对成功，正在连接",
                        Toast.LENGTH_LONG).show();
                刷新设备摘要();
                刷新ADB状态();
                设置设备控制开关(true);
            });
        }, "adb-pair").start();
    }

    private String 设备模式名称() {
        String 模式 = AgentRuntimeHost.deviceMode(this);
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
        String 模式 = AgentRuntimeHost.deviceMode(this);
        boolean 无线 = AgentRuntimeHost.DEVICE_WIRELESS.equals(模式);
        boolean 经典 = AgentRuntimeHost.DEVICE_CLASSIC.equals(模式);
        boolean adb = 无线 || 经典;
        boolean 已启用 = AgentRuntimeHost.deviceEnabled(this);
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
        final String 界面模式 = AgentRuntimeHost.deviceMode(this);
        ADB状态文本.setText("正在读取 ADB 状态…");
        new Thread(() -> {
            工具结果 结果 = 调用设备工具("device_adb_status",
                    new JSONObject());
            runOnUiThread(() -> {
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
                        if (Settings.Global.getInt(getContentResolver(),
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
                        AgentRuntimeHost.deviceEnabled(this)) {
                    boolean 已连接 = 结果.数据.optBoolean("ready", false);
                    文本 += "\n后端：" + 后端 +
                            (已连接 ? "（已连接）" : "（未连接）");
                }
                文本 += "\n设备控制：" +
                        (AgentRuntimeHost.deviceEnabled(this)
                                ? "已启用" : "未启用");
                ADB状态文本.setText(文本);
                刷新设备摘要();
                同步设备控制开关();
            });
        }, "adb-status").start();
    }

    private void 保存设备模式(String 模式) {
        AgentRuntimeHost.preferences(this).edit()
                .putString("device_mode", 模式).apply();
    }

    private void 打开无障碍设置() {
        try {
            startActivity(new Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS));
        } catch (Exception error) {
            Toast.makeText(this, "无法打开无障碍设置", Toast.LENGTH_SHORT)
                    .show();
        }
    }

    private boolean 尝试直接无线调试组件() {
        Intent 直接 = new Intent();
        直接.setComponent(new ComponentName(
                "com.android.settings",
                "com.android.settings.Settings$WirelessDebuggingActivity"));
        直接.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        if (直接.resolveActivity(getPackageManager()) != null) {
            try {
                startActivity(直接);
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
            startActivity(页面);
            return true;
        } catch (Exception ignored) {
            return false;
        }
    }

    private void 打开开发者选项() {
        try {
            startActivity(new Intent(
                    Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            return;
        } catch (Exception ignored) {
        }
        try {
            startActivity(new Intent(Settings.ACTION_SETTINGS)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            return;
        } catch (Exception ignored) {
        }
        Toast.makeText(this, "无法打开无线调试/开发者选项设置",
                Toast.LENGTH_LONG).show();
    }

    private void 打开无线调试设置() {
        打开无线调试设置(true);
    }

    /** 无线调试开关打开但尚未配对：自动跳系统页面，同时保留通知输入框
     * 和 App 内配对对话框（部分 ROM 的通知不支持 RemoteInput）。 */
    private void 自动进入无线配对() {
        记录诊断("auto_pair mode=wireless");
        boolean 通知 = PairingNotification.show(this);
        if (ADB状态文本 != null) {
            ADB状态文本.setText(通知
                    ? "无线调试：请在系统页面点“使用配对码配对设备”，"
                            + "然后下拉通知栏输入 6 位配对码"
                    : "无线调试：请在配对卡片中点“打开系统设置”，"
                            + "输入系统显示的 6 位配对码");
        }
        显示配对对话框(false);
        if (通知) {
            Toast.makeText(this,
                    "已打开无线调试页面；可下拉通知栏或回到这里输入配对码",
                    Toast.LENGTH_LONG).show();
        } else {
            Toast.makeText(this,
                    "通知不可用；从系统设置返回后在这张配对卡片输入配对码",
                    Toast.LENGTH_LONG).show();
            if (Build.VERSION.SDK_INT >= 33 &&
                    checkSelfPermission(
                            Manifest.permission.POST_NOTIFICATIONS) !=
                            PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{
                        Manifest.permission.POST_NOTIFICATIONS}, 4108);
            }
        }
        /* 无线没连上就必须打开系统无线调试页，让用户开开关或配对。 */
        打开无线调试设置(false);
    }

    private void 导出日志() {
        List<File> 日志 = RunLog.list(this);
        if (日志.isEmpty()) {
            Toast.makeText(this, "还没有运行日志", Toast.LENGTH_SHORT).show();
            return;
        }
        String[] 名称 = new String[日志.size()];
        boolean[] 选中 = new boolean[日志.size()];
        for (int 索引 = 0; 索引 < 日志.size(); 索引++) {
            名称[索引] = RunLog.describe(日志.get(索引));
        }
        androidx.appcompat.app.AlertDialog 对话框 =
                new MaterialAlertDialogBuilder(this)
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
                        Toast.makeText(this, "至少选择一份日志",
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
                        this, getPackageName() + ".files", 文件);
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
            startActivity(Intent.createChooser(发送, "发送运行日志"));
        } catch (Throwable 错误) {
            Toast.makeText(this, "导出失败：" + 错误.getMessage(),
                    Toast.LENGTH_LONG).show();
        }
    }

    private void 打开无线调试设置(boolean 显示配对卡) {
        if (显示配对卡 && !缓存已配对()) {
            PairingNotification.show(this);
        }
        if (显示配对卡) {
            if (ADB状态文本 != null) {
                ADB状态文本.setText("无线调试：正在打开系统设置…");
            }
        }
        if (Build.VERSION.SDK_INT < 30) {
            Toast.makeText(this, "系统版本低于 Android 11，不支持无线调试配对",
                    Toast.LENGTH_LONG).show();
            return;
        }
        /* ADB/无线调试模式不调用 su：root 是 Root 后端专用的。
         * 这里只用公开的 Settings 入口；ROM 拦截时回退开发者选项，
         * 让用户自己点“无线调试”。 */
        final String 开启提示 =
                AgentRuntimeHost.尝试开启无线调试ForPairing(this);
        if (开启提示 != null) {
            Toast.makeText(this, 开启提示, Toast.LENGTH_LONG).show();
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
        AgentRuntimeHost.setDeviceEnabled(this, false);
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
            Toast.makeText(this,
                    "已打开无障碍设置；开启服务后返回会自动打开开关",
                    Toast.LENGTH_LONG).show();
            打开无障碍设置();
            return;
        }
        if (AgentRuntimeHost.DEVICE_WIRELESS.equals(模式)) {
            Toast.makeText(this, "已选择无线调试；打开开关开始配对或连接",
                    Toast.LENGTH_LONG).show();
            return;
        }
        Toast.makeText(this, "已选择 " + 设备模式名称() + "；打开开关启用",
                Toast.LENGTH_LONG).show();
    }

    private String 后台模式名称() {
        return "root".equals(AgentRuntimeHost.mode(this))
                ? "Root 宿主" : "普通模式";
    }

    private void 刷新后台摘要(TextView 视图, TextView 状态视图) {
        if (视图 == null) {
            return;
        }
        String 模式 = 后台模式名称();
        视图.setText("模式：" + 模式 + "\n前台服务：" +
                (BackgroundControl.serviceRunning(this) ? "运行中" : "未运行") +
                "\n正在检测权限…");
        if (状态视图 != null) {
            状态视图.setText("后台运行：检测中…");
        }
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
                    ? 数据.optString("mode", AgentRuntimeHost.mode(this))
                    : AgentRuntimeHost.mode(this);
            boolean 服务 = 数据 != null && 数据.optBoolean("service", false);
            boolean 初始化 = 数据 != null &&
                    数据.optBoolean("initialized", false);
            boolean 通知 = 数据 != null &&
                    数据.optBoolean("notification", false);
            boolean 电池 = 数据 == null ||
                    数据.optBoolean("battery_optimized", true);
            boolean root可用 = 数据 != null &&
                    数据.optBoolean("root_ok", false);
            long 宿主 = 数据 != null ? 数据.optLong("host_pid", 0) : 0;
            boolean 插件 = AgentRuntimeHost.backgroundPluginEnabled();
            if ("root".equals(模式值) && 服务) {
                /* root 宿主常驻，不需要前台服务。 */
                AgentForegroundService.stop(this);
                服务 = false;
            }
            boolean 后台状态 = 数据 != null &&
                    数据.optBoolean("active", false);
            /* 前台服务/宿主是“后台运行”的本体；runtime.background 插件
             * 偶发读取延迟不能把已经在运行的服务显示成未开启。 */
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
                文本.append("宿主 PID：").append(宿主 > 0
                        ? Long.toString(宿主) : "未运行").append('\n');
            } else {
                文本.append("前台服务：").append(服务 ? "运行中" : "未运行")
                        .append('\n');
            }
            if (!"root".equals(模式值)) {
                文本.append("宿主：").append(初始化
                        ? "已启动（普通 UID）" : "未启动").append('\n');
                文本.append("普通模式：前台服务 + 电池优化白名单\n");
                文本.append("宿主 PID：").append(宿主 > 0
                        ? Long.toString(宿主) : "未运行").append('\n');
            }
            文本.append("通知权限：").append(通知 ? "已允许" : "未允许")
                    .append('\n');
            文本.append("电池优化：").append(电池 ? "仍受限" : "已豁免");
            文本.append('\n').append(
                    "提示：普通模式还需在应用详情里点“耗电管理”，" +
                            "开启“允许应用后台行为”");
            String 结果 = 文本.toString();
            String 状态结果 = 状态文本.toString();
            runOnUiThread(() -> {
                视图.setText(结果);
                if (状态视图 != null) {
                    状态视图.setText(状态结果);
                }
                if (后台开关 != null) {
                    更新后台开关 = true;
                    后台开关.setChecked(活跃);
                    更新后台开关 = false;
                }
                if (电池豁免按钮 != null) {
                    电池豁免按钮.setVisibility(
                            电池 && !"root".equals(模式值)
                                    ? View.VISIBLE : View.GONE);
                }
            });
        }, "background-status").start();
    }

    private void 打开系统后台设置() {
        new Thread(() -> {
            String 页面 = BackgroundControl.打开后台设置(this);
            boolean 应用详情 = ("android.settings." +
                    "APPLICATION_DETAILS_SETTINGS").equals(页面);
            runOnUiThread(() -> Toast.makeText(this,
                    页面 == null ? "无法打开系统设置"
                            : (应用详情
                            ? "请在应用详情里点“耗电管理”，把“允许应用后台行为”打开"
                            : "请允许本应用后台运行"),
                    Toast.LENGTH_LONG).show());
        }, "open-background-settings").start();
    }

    private void 请求通知权限() {
        if (Build.VERSION.SDK_INT >= 33 &&
                !AgentRuntimeHost.notificationGranted(this)) {
            requestPermissions(new String[]{
                    Manifest.permission.POST_NOTIFICATIONS}, 4102);
        }
    }

    /** 感知状态来自 device.access / device.sense；权限插件本身没有 UI。 */
    private void 刷新权限摘要() {
        if (感知摘要 == null) {
            return;
        }
        final int 代 = ++权限刷新代;
        感知摘要.setText("感知状态：检测中…");
        new Thread(() -> {
            工具结果 结果 = 调用设备工具("device_permissions", new JSONObject());
            String 插件JSON = AgentBridge.nativePlugins();
            boolean 插件状态可用 = 插件列表有效(插件JSON);
            boolean 插件启用 = 插件已启用(插件JSON, "device.sense");
            String 感知文本 = 结果.错误 == null
                    ? 格式化感知状态(结果.数据)
                    : "感知状态读取失败：" + 结果.错误;
            runOnUiThread(() -> {
                if (代 != 权限刷新代 || isFinishing() || isDestroyed()) {
                    return;
                }
                if (感知摘要 != null) {
                    感知摘要.setText(感知文本);
                }
                最近权限数据 = 结果.数据;
                if (插件状态可用) {
                    感知插件已启用 = 插件启用;
                } else if (AgentRuntimeHost.senseEnabled(this)) {
                    /* 宿主正在启动时插件列表读不到，不要因此把用户已打开的
                     * 感知显示成关闭；启用状态由后续同步继续校正。 */
                    感知插件已启用 = true;
                }
                应用感知开关状态();
            });
        }, "settings-permissions").start();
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

    private void 应用感知开关状态() {
        if (感知总开关 == null) {
            return;
        }
        /* 总开关只控制“是否采集”，不改变插件生命周期；插件保持加载，
         * 否则开关一次就要重启 runner，慢且会让感知工具短暂消失。 */
        boolean 应开 = AgentRuntimeHost.senseEnabled(this);
        感知总开关.setEnabled(true);
        if (查看感知按钮 != null) {
            查看感知按钮.setEnabled(应开 && 感知插件已启用);
        }
        if (感知类别开关 != null) {
            更新感知类别可用(应开 && 感知插件已启用);
        }
        if (!应开) {
            AudioSense.停止();
            PlaybackAudioSense.停止();
        } else {
            if (AgentRuntimeHost.senseCategory(this, "audio_system", false) &&
                    !PlaybackAudioSense.运行中()) {
                /* MediaProjection 授权不能跨进程重启复用，必须重新确认。 */
                AgentRuntimeHost.setSenseCategory(this, "audio_system", false);
                设置类别开关值("audio_system", false);
            }
            if (AgentRuntimeHost.senseCategory(this, "audio", false)) {
                AudioSense.启动(this);
            }
        }
        更新感知总开关 = true;
        感知总开关.setChecked(应开);
        更新感知总开关 = false;
    }

    /** 每个感知类别自己判断依赖；总开关只负责采集启停。 */
    private void 更新感知类别可用(boolean 主开) {
        if (感知类别开关 == null || 感知类别键 == null) {
            return;
        }
        JSONObject 数据 = 最近权限数据;
        JSONObject 设备 = 数据 == null ? null
                : 数据.optJSONObject("device");
        JSONObject 输入 = 数据 == null ? null
                : 数据.optJSONObject("input");
        boolean 输入可用 = 输入 != null &&
                输入.optBoolean("available", false);
        boolean 无障碍 = 设备 != null &&
                设备.optBoolean("accessibility", false);
        boolean 通知 = 设备 != null &&
                (设备.optBoolean("notifications", false) ||
                 设备.optBoolean("notification_granted", false));
        boolean 自动开启 = false;
        for (int 索引 = 0; 索引 < 感知类别开关.length &&
                索引 < 感知类别键.length; 索引++) {
            String 键 = 感知类别键[索引];            boolean 依赖 = true;
            if ("touch".equals(键) || "key".equals(键) ||
                    "mouse".equals(键)) {
                /* 触摸/按键/鼠标由 tools.device 的 getevent 流提供。 */
                依赖 = 输入可用;
            } else if ("text".equals(键)) {
                /* ADB 可以在模型请求时轮询聚焦输入框文本；无障碍只是更快
                 * 的事件流，不是唯一通道。 */
                依赖 = 输入可用 || 无障碍;
            } else if ("interface".equals(键)) {
                依赖 = 无障碍;
            } else if ("visual".equals(键)) {
                /* 视觉检测是 ADB screencap 哈希，不依赖无障碍。 */
                依赖 = 输入可用;
            } else if ("notification".equals(键)) {
                依赖 = 通知;
            }
            MaterialSwitch 开关 = 感知类别开关[索引];
            if (!主开) {
                设置类别开关值(键, false);
                开关.setEnabled(false);
            } else {
                boolean 未知 = 数据 == null;
                /* 依赖不满足时保持可点击：点击后提示缺什么并直接打开对应
                 * 系统设置，而不是给一个没有任何反应的灰色开关。 */
                if (!未知 && !依赖) {
                    设置类别开关值(键, false);
                } else if (依赖 && 键.equals(待启用感知类别)) {
                    /* 用户为了开启这个类别去过系统设置，返回时权限已授予：
                     * 直接替他打开，不用再点一次。 */
                    AgentRuntimeHost.setSenseCategory(this, 键, true);
                    设置类别开关值(键, true);
                    待启用感知类别 = null;
                    自动开启 = true;
                } else {
                    boolean 默认开 = !("visual".equals(键) ||
                            "audio".equals(键) ||
                            "audio_system".equals(键) ||
                            "camera".equals(键) ||
                            "motion".equals(键) ||
                            "environment".equals(键));
                    设置类别开关值(键, AgentRuntimeHost.senseCategory(
                            this, 键, 默认开));
                }
                开关.setEnabled(true);
            }
        }
        if (自动开启) {
            应用感知类别();
        }
    }

    /* 返回缺失的依赖名，null 表示可用。只在设置页的开关点击时使用；
     * 真实采集仍由 DeviceSense/AgentRuntimeHost 的权限状态决定。 */
    private String 感知依赖缺失(String 键) {
        JSONObject 数据 = 最近权限数据;
        if (数据 == null) {
            return null;
        }
        JSONObject 设备 = 数据 == null ? null
                : 数据.optJSONObject("device");
        JSONObject 输入 = 数据 == null ? null
                : 数据.optJSONObject("input");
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
        if ("text".equals(键)) {
            return (输入可用 || 无障碍) ? null : "accessibility";
        }
        if ("interface".equals(键)) {
            return 无障碍 ? null : "accessibility";
        }
        if ("notification".equals(键)) {
            return 通知 ? null : "notifications";
        }
        return null;
    }

    /** ADB 后端可用时，用 shell 身份把本 App 的无障碍/通知监听合并进
     * 系统授权列表；这比自己跳转系统设置再让用户手点更直接。失败时才
     * 回退到系统设置页面。 */
    private boolean 尝试用ADB自授权(String 依赖) {
        JSONObject 数据 = 最近权限数据;
        JSONObject 输入 = 数据 == null ? null
                : 数据.optJSONObject("input");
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
        Toast.makeText(this,
                "正在通过 ADB 自动授权，不需要手动打开系统开关…",
                Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            if (!AgentRuntimeHost.ensureStarted(this)) {
                runOnUiThread(() -> {
                    Toast.makeText(this, "宿主未启动，改为打开系统设置",
                            Toast.LENGTH_LONG).show();
                    打开感知依赖设置(依赖);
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
            runOnUiThread(() -> {
                if (成功) {
                    Toast.makeText(this,
                            "已通过 ADB 启用，等待服务绑定后自动打开类别…",
                            Toast.LENGTH_LONG).show();
                    刷新权限摘要();
                    /* 无障碍/通知监听绑定有延迟，再刷新一次让待启用类别
                     * 自动打开。 */
                    new Thread(() -> {
                        try {
                            Thread.sleep(1500);
                        } catch (InterruptedException ignored) {
                        }
                        runOnUiThread(this::刷新权限摘要);
                    }, "adb-grant-refresh").start();
                } else {
                    Toast.makeText(this,
                            "ADB 自动授权失败，改为打开系统设置",
                            Toast.LENGTH_LONG).show();
                    打开感知依赖设置(依赖);
                }
            });
        }, "adb-grant").start();
        return true;
    }

    private void 打开感知依赖设置(String 依赖) {
        if ("accessibility".equals(依赖)) {
            Toast.makeText(this,
                    "输入法文本和界面窗口事件来自无障碍服务；请在系统设置里开启 AndroidAgent 设备感知，返回后再打开开关",
                    Toast.LENGTH_LONG).show();
            打开无障碍设置();
        } else if ("notifications".equals(依赖)) {
            Toast.makeText(this,
                    "通知感知需要通知使用权；请在系统设置里允许 AndroidAgent 读取通知，返回后再打开开关",
                    Toast.LENGTH_LONG).show();
            try {
                startActivity(new Intent(
                        Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS));
            } catch (Throwable 错误) {
                Toast.makeText(this, "无法打开通知使用权设置",
                        Toast.LENGTH_LONG).show();
            }
        } else {
            Toast.makeText(this,
                    "这个类别需要先打开设备控制（ADB 或 Root）",
                    Toast.LENGTH_LONG).show();
        }
    }

    private boolean 有心率传感器() {
        SensorManager 管理器 = (SensorManager) getSystemService(SENSOR_SERVICE);
        return 管理器 != null &&
                管理器.getDefaultSensor(Sensor.TYPE_HEART_RATE) != null;
    }

    private void 应用感知类别() {
        JSONObject 请求 = 参数对象("action", "configure",
                "capture_touch", AgentRuntimeHost.senseCategory(this, "touch", true),
                "capture_keys", AgentRuntimeHost.senseCategory(this, "key", true),
                "capture_mouse", AgentRuntimeHost.senseCategory(this, "mouse", true),
                "capture_text", AgentRuntimeHost.senseCategory(this, "text", true),
                "capture_interface", AgentRuntimeHost.senseCategory(this, "interface", true),
                "notifications", AgentRuntimeHost.senseCategory(this, "notification", true),
                "screen", AgentRuntimeHost.senseCategory(this, "screen", true),
                "capture_visual", AgentRuntimeHost.senseCategory(this, "visual", false),
                "capture_audio", AgentRuntimeHost.senseCategory(this, "audio", false),
                "capture_audio_system", AgentRuntimeHost.senseCategory(
                        this, "audio_system", false),
                "capture_camera", AgentRuntimeHost.senseCategory(
                        this, "camera", false),
                "capture_motion", AgentRuntimeHost.senseCategory(
                        this, "motion", false),
                "capture_environment", AgentRuntimeHost.senseCategory(
                        this, "environment", false));
        new Thread(() -> DeviceSense.handle("sense_control", 请求),
                "sense-config").start();
    }

    private void 设置感知总开关(boolean 开) {
        if (更新感知总开关) {
            return;
        }
        /* 总开关只切换采集状态，不调用插件管理启停 device.sense。插件
         * 生命周期由“插件管理”面板负责，避免开关一次就重启 runner。 */
        AgentRuntimeHost.setSenseEnabled(this, 开);
        更新感知总开关 = true;
        感知总开关.setChecked(开);
        更新感知总开关 = false;
        final boolean 开关 = 开;
        new Thread(() -> {
            if (!开关) {
                DeviceSense.handle("sense_control",
                        参数对象("action", "stop"));
                AudioSense.停止();
                PlaybackAudioSense.停止();
            } else {
                应用感知类别();
                if (AgentRuntimeHost.senseCategory(this, "audio", false)) {
                    AudioSense.启动(this);
                }
            }
            runOnUiThread(this::刷新权限摘要);
        }, "sense-master").start();
    }

    private String 格式化感知状态(JSONObject 数据) {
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
        文本.append('\n').append("输入法文本采集：")
                .append(无障碍 ? "可用（无障碍）"
                        : (输入可用 ? "可用（ADB 聚焦输入框轮询）"
                                    : "不可用（需要 ADB 或无障碍）"));
        文本.append('\n').append("界面窗口事件采集：")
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
                this, "motion", false) ||
                AgentRuntimeHost.senseCategory(this, "environment", false);
        String 传感器文本;
        if (!AgentRuntimeHost.senseEnabled(this)) {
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
        if (!感知插件已启用) {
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

    private static String 后台模式中文(String 模式) {
        if ("root".equals(模式)) return "Root 宿主";
        if ("normal".equals(模式)) return "普通模式";
        return 模式 == null ? "" : 模式;
    }

    private void 请求电池豁免() {
        PowerManager 电源 = (PowerManager) getSystemService(POWER_SERVICE);
        if (电源 != null && 电源.isIgnoringBatteryOptimizations(
                getPackageName())) {
            return;
        }
        try {
            Intent 请求 = new Intent(
                    Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                    Uri.parse("package:" + getPackageName()));
            startActivity(请求);
        } catch (Exception error) {
            try {
                startActivity(new Intent(
                        Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS));
            } catch (Exception ignored) {
                Toast.makeText(this, "无法打开电池优化设置",
                        Toast.LENGTH_SHORT).show();
            }
        }
    }

    private void 启动后台运行() {
        if (!AgentRuntimeHost.notificationGranted(this)) {
            待启用后台 = false;
            AgentRuntimeHost.setBackgroundEnabled(this, false);
            if (后台开关 != null) {
                更新后台开关 = true;
                后台开关.setChecked(false);
                更新后台开关 = false;
            }
            Toast.makeText(this, "后台运行需要通知权限；请允许通知后重试",
                    Toast.LENGTH_LONG).show();
            return;
        }
        if (后台状态视图 != null) {
            后台状态视图.setText("后台运行：正在初始化宿主…");
        }
        new Thread(() -> {
            /* 通知权限被收回时前台服务会被系统停掉，宿主也可能已经
             * nativeShutdown；必须先重新初始化宿主，否则插件启用失败，
             * 表现就是“通知卡片有了但开关还是未开启”。 */
            boolean 宿主 = AgentRuntimeHost.ensureStarted(this);
            boolean 服务 = 宿主 && AgentForegroundService.start(this);
            /* 插件开关通过宿主控制面执行，宿主负责依赖和配置校验；
             * UI 只发一次命令并显示最终状态。 */
            boolean 插件 = 服务 && (AgentBridge.nativeSetPluginEnabled(
                    "runtime.background", true) ||
                    AgentRuntimeHost.backgroundPluginEnabled());
            boolean 成功 = 宿主 && 服务 && 插件;
            android.util.Log.i("BackgroundStart",
                    "host=" + 宿主 + " service=" + 服务 +
                            " plugin=" + 插件 + " success=" + 成功);
            AgentRuntimeHost.setBackgroundEnabled(this, 成功);
            runOnUiThread(() -> {
                if (后台开关 != null) {
                    更新后台开关 = true;
                    后台开关.setChecked(成功);
                    更新后台开关 = false;
                }
                if (后台状态视图 != null) {
                    后台状态视图.setText(成功
                            ? "✅ 后台运行：已开启"
                            : "后台运行：启动失败");
                }
                Toast.makeText(this, 成功 ? "后台运行已开启"
                                          : "宿主或前台服务启动失败",
                        Toast.LENGTH_SHORT).show();
                刷新后台摘要(后台摘要视图, 后台状态视图);
            });
        }, "background-start").start();
    }

    private void 设置类别开关值(String 键, boolean 选中) {
        if (感知类别键 == null || 感知类别开关 == null) {
            return;
        }
        for (int 索引 = 0; 索引 < 感知类别键.length; 索引++) {
            if (键.equals(感知类别键[索引])) {
                更新感知类别 = true;
                感知类别开关[索引].setChecked(选中);
                更新感知类别 = false;
                return;
            }
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode,
                                    Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != 4104) {
            return;
        }
        boolean 需要 = 待启用系统听觉;
        待启用系统听觉 = false;
        if (!需要) {
            return;
        }
        if (resultCode != RESULT_OK || data == null) {
            AgentRuntimeHost.setSenseCategory(this, "audio_system", false);
            设置类别开关值("audio_system", false);
            Toast.makeText(this, "未授权屏幕/系统声音捕获",
                    Toast.LENGTH_LONG).show();
            return;
        }
        boolean 成功;
        if (!AgentForegroundService.running) {
            AgentForegroundService.start(this);
        }
        成功 = PlaybackAudioSense.启动(this, resultCode, data);
        AgentRuntimeHost.setSenseCategory(this, "audio_system", 成功);
        设置类别开关值("audio_system", 成功);
        if (成功) {
            应用感知类别();
            Toast.makeText(this, "系统声音感知已开启",
                    Toast.LENGTH_SHORT).show();
        } else {
            Toast.makeText(this,
                    "无法启动系统声音捕获；请确认前台服务和捕获授权",
                    Toast.LENGTH_LONG).show();
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode,
                                           String[] permissions,
                                           int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == 4108) {
            boolean 已授予 = grantResults.length > 0 &&
                    grantResults[0] == PackageManager.PERMISSION_GRANTED;
            if (已授予 && PairingNotification.show(this)) {
                Toast.makeText(this, "已显示配对通知，正在打开无线调试设置",
                        Toast.LENGTH_LONG).show();
                打开无线调试设置(false);
            } else {
                Toast.makeText(this,
                        "通知不可用；请回到配对卡片点“打开系统设置”",
                        Toast.LENGTH_LONG).show();
            }
            return;
        }
        if (requestCode == 4103) {
            boolean 已授予 = grantResults.length > 0 &&
                    grantResults[0] == PackageManager.PERMISSION_GRANTED;
            boolean 需要 = 待启用听觉;
            待启用听觉 = false;
            AgentRuntimeHost.setSenseCategory(this, "audio", 已授予);
            设置类别开关值("audio", 已授予);
            if (已授予 && 需要) {
                if (AudioSense.启动(this)) {
                    应用感知类别();
                    Toast.makeText(this, "环境声音感知已开启",
                            Toast.LENGTH_SHORT).show();
                } else {
                    AgentRuntimeHost.setSenseCategory(this, "audio", false);
                    设置类别开关值("audio", false);
                    Toast.makeText(this, "无法启动麦克风；请检查录音权限",
                            Toast.LENGTH_LONG).show();
                }
            } else if (!已授予) {
                AudioSense.停止();
                Toast.makeText(this, "未授予录音权限，环境声音感知未开启",
                        Toast.LENGTH_LONG).show();
            }
            刷新权限摘要();
            return;
        }
        if (requestCode == 4106) {
            boolean 已授予 = grantResults.length > 0 &&
                    grantResults[0] == PackageManager.PERMISSION_GRANTED;
            boolean 需要 = 待启用运动;
            待启用运动 = false;
            AgentRuntimeHost.setSenseCategory(this, "motion", true);
            设置类别开关值("motion", true);
            if (需要) {
                应用感知类别();
            }
            Toast.makeText(this, 已授予 ? "运动传感器感知已开启"
                            : "未授予活动识别权限；加速度/陀螺仪可用，步数不可用",
                    Toast.LENGTH_LONG).show();
            刷新权限摘要();
            return;
        }
        if (requestCode == 4107) {
            boolean 已授予 = grantResults.length > 0 &&
                    grantResults[0] == PackageManager.PERMISSION_GRANTED;
            boolean 需要 = 待启用环境;
            待启用环境 = false;
            AgentRuntimeHost.setSenseCategory(this, "environment", true);
            设置类别开关值("environment", true);
            if (需要) {
                应用感知类别();
            }
            Toast.makeText(this, 已授予 ? "环境传感器感知已开启"
                            : "未授予身体传感器权限；心率不可用",
                    Toast.LENGTH_LONG).show();
            刷新权限摘要();
            return;
        }
        if (requestCode == 4105) {
            boolean 已授予 = grantResults.length > 0 &&
                    grantResults[0] == PackageManager.PERMISSION_GRANTED;
            boolean 需要 = 待启用摄像头;
            待启用摄像头 = false;
            AgentRuntimeHost.setSenseCategory(this, "camera", 已授予);
            设置类别开关值("camera", 已授予);
            if (已授予 && 需要) {
                应用感知类别();
                Toast.makeText(this, "摄像头感知已开启",
                        Toast.LENGTH_SHORT).show();
            } else if (!已授予) {
                Toast.makeText(this, "未授予相机权限，摄像头感知未开启",
                        Toast.LENGTH_LONG).show();
            }
            刷新权限摘要();
            return;
        }
        if (requestCode != 4102) {
            return;
        }
        boolean 已授予 = grantResults.length > 0 &&
                grantResults[0] == PackageManager.PERMISSION_GRANTED;
        boolean 需要启动 = 待启用后台;
        待启用后台 = false;
        if (已授予 && 需要启动) {
            启动后台运行();
        } else if (!已授予) {
            AgentRuntimeHost.setBackgroundEnabled(this, false);
            if (后台开关 != null) {
                更新后台开关 = true;
                后台开关.setChecked(false);
                更新后台开关 = false;
            }
            Toast.makeText(this, "未授予通知权限，后台运行没有开启",
                    Toast.LENGTH_LONG).show();
            刷新后台摘要(后台摘要视图, 后台状态视图);
        }
    }


    /** 把设置页的各个 section 套成和聊天卡片一致的圆角卡片。 */
    private void 统一设置卡片(LinearLayout content) {
        int 卡片色 = UiStyle.色(this,
                com.google.android.material.R.attr.colorSurfaceContainer,
                0xFF12171D);
        int 次要文字 = UiStyle.次要正文(this);
        java.util.List<View> 卡片项 = new java.util.ArrayList<>();
        java.util.List<View> 普通项 = new java.util.ArrayList<>();
        for (int i = 0; i < content.getChildCount(); i++) {
            View 子 = content.getChildAt(i);
            if (子 instanceof LinearLayout && 子.getVisibility() == View.VISIBLE) {
                卡片项.add(子);
            } else {
                普通项.add(子);
            }
        }
        content.removeAllViews();
        for (View 子 : 卡片项) {
            com.google.android.material.card.MaterialCardView 卡片 =
                    new com.google.android.material.card.MaterialCardView(this);
            卡片.setRadius(dp(20));
            卡片.setCardElevation(0);
            卡片.setCardBackgroundColor(卡片色);
            卡片.setStrokeWidth(0);
            卡片.setUseCompatPadding(false);
            LinearLayout 区域 = (LinearLayout) 子;
            if (区域.getChildCount() > 0 &&
                    区域.getChildAt(0) instanceof TextView) {
                TextView 标题 = (TextView) 区域.getChildAt(0);
                标题.setTextColor(次要文字);
                标题.setTypeface(android.graphics.Typeface.create(
                        "sans-serif-medium", android.graphics.Typeface.NORMAL));
                标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
                标题.setLetterSpacing(0.08f);
                标题.setIncludeFontPadding(false);
            }
            区域.setPadding(dp(16), dp(8), dp(16), dp(12));
            卡片.addView(子, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
            LinearLayout.LayoutParams 参数 = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            参数.bottomMargin = dp(14);
            content.addView(卡片, 参数);
        }
        for (View 子 : 普通项) {
            content.addView(子);
        }
    }

    private int dp(float value) {
        return (int) (value * getResources().getDisplayMetrics().density);
    }

    private void buildUi() {
        int surface = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorSurface, Color.BLACK);
        int onSurface = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE);
        int onVariant = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY);
        int surfaceHigh = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorSurfaceContainerHigh,
                Color.DKGRAY);

        LinearLayout shell = new LinearLayout(this);
        shell.setOrientation(LinearLayout.VERTICAL);
        shell.setBackgroundResource(R.drawable.bg_app);

        MaterialToolbar toolbar = new MaterialToolbar(this);
        toolbar.setTitle("设置");
        toolbar.setTitleTextAppearance(this,
                R.style.TextAppearance_AndroidAgent_ToolbarTitle);
        toolbar.setTitleTextColor(onSurface);
        toolbar.setBackgroundColor(Color.TRANSPARENT);
        toolbar.setNavigationIcon(R.drawable.ic_arrow_back);
        toolbar.setNavigationContentDescription("返回");
        toolbar.setNavigationOnClickListener(v -> 关闭设置());
        toolbar.setMinimumHeight(dp(56));
        shell.addView(toolbar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        滚动区域 = new ScrollView(this);
        滚动区域.setFillViewport(true);
        内容区域 = new LinearLayout(this);
        内容区域.setOrientation(LinearLayout.VERTICAL);
        内容区域.setPadding(dp(16), dp(12), dp(16), dp(32));
        LinearLayout content = 内容区域;
        LinearLayout providerSection = new LinearLayout(this);
        providerSection.setOrientation(LinearLayout.VERTICAL);
        content.addView(providerSection, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        LinearLayout workspaceSection = new LinearLayout(this);
        workspaceSection.setOrientation(LinearLayout.VERTICAL);
        content.addView(workspaceSection, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        LinearLayout pluginSection = new LinearLayout(this);
        pluginSection.setOrientation(LinearLayout.VERTICAL);
        content.addView(pluginSection, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView profileLabel = new TextView(this);
        profileLabel.setText("默认模型档案（新会话）");
        profileLabel.setTextColor(onVariant);
        profileLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        profileLabel.setPadding(0, dp(10), 0, dp(6));
        providerSection.addView(profileLabel);

        LinearLayout profileActions = new LinearLayout(this);
        profileActions.setOrientation(LinearLayout.HORIZONTAL);
        MaterialButton switchButton = tonal("切换默认", surfaceHigh, onSurface);
        MaterialButton newButton = tonal("新建", surfaceHigh, onSurface);
        MaterialButton deleteButton = tonal("删除", surfaceHigh, onSurface);
        switchButton.setOnClickListener(v -> showProfilePicker());
        newButton.setOnClickListener(v -> createProfile());
        deleteButton.setOnClickListener(v -> deleteProfile());
        profileActions.addView(switchButton);
        profileActions.addView(newButton);
        profileActions.addView(deleteButton);
        providerSection.addView(profileActions);

        nameEdit = addField(providerSection, "档案名称", false);
        urlEdit = addField(providerSection, "API 地址", false);

        TextView formatLabel = new TextView(this);
        formatLabel.setText("接口格式");
        formatLabel.setTextColor(onVariant);
        formatLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        formatLabel.setPadding(0, dp(12), 0, dp(6));
        providerSection.addView(formatLabel);
        providerGroup = new MaterialButtonToggleGroup(this);
        providerGroup.setSingleSelection(true);
        providerGroup.setSelectionRequired(true);
        openAiButton = new MaterialButton(this, null,
                com.google.android.material.R.attr.materialButtonOutlinedStyle);
        openAiButton.setText("OpenAI 兼容");
        openAiButton.setAllCaps(false);
        openAiButton.setCheckable(true);
        openAiButton.setId(1001);
        anthropicButton = new MaterialButton(this, null,
                com.google.android.material.R.attr.materialButtonOutlinedStyle);
        anthropicButton.setText("Anthropic");
        anthropicButton.setAllCaps(false);
        anthropicButton.setCheckable(true);
        anthropicButton.setId(1002);
        providerGroup.addView(openAiButton);
        providerGroup.addView(anthropicButton);
        providerGroup.addOnButtonCheckedListener((group, checkedId, isChecked) -> {
            if (isChecked && !载入字段) {
                安排自动保存();
            }
        });
        providerSection.addView(providerGroup);

        modelEdit = addField(providerSection, "模型", false);
        keyEdit = addField(providerSection, "API Key", true);
        keyEdit.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count,
                                          int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before,
                                      int count) {
            }

            @Override
            public void afterTextChanged(Editable s) {
                if (!载入字段) {
                    密钥已编辑 = true;
                }
            }
        });
        contextEdit = addField(providerSection, "上下文窗口", false);

        TextView workspaceTitle = new TextView(this);
        workspaceTitle.setText("环境");
        workspaceTitle.setTextColor(onVariant);
        workspaceTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        workspaceTitle.setPadding(0, dp(14), 0, dp(6));
        workspaceSection.addView(workspaceTitle);
        workspaceLabel = new TextView(this);
        workspaceLabel.setTextColor(onSurface);
        workspaceLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        workspaceLabel.setPadding(dp(4), dp(6), dp(4), dp(10));
        workspaceSection.addView(workspaceLabel);

        TextView pluginTitle = new TextView(this);
        pluginTitle.setText("插件");
        pluginTitle.setTextColor(onVariant);
        pluginTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        pluginTitle.setPadding(0, dp(10), 0, dp(6));
        pluginSection.addView(pluginTitle);

        pluginSummary = new TextView(this);
        pluginSummary.setTextColor(onSurface);
        pluginSummary.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        pluginSummary.setPadding(dp(4), dp(6), dp(4), dp(8));
        pluginSection.addView(pluginSummary);

        pluginManageButton = tonal("管理插件", surfaceHigh, onSurface);
        pluginManageButton.setOnClickListener(v -> showPluginManager());
        pluginSection.addView(pluginManageButton,
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout senseSection = new LinearLayout(this);
        senseSection.setOrientation(LinearLayout.VERTICAL);
        content.addView(senseSection, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView senseTitle = new TextView(this);
        senseTitle.setText("设备感知");
        senseTitle.setTextColor(onVariant);
        senseTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        senseTitle.setPadding(0, dp(10), 0, dp(6));
        senseSection.addView(senseTitle);
        感知总开关 = new MaterialSwitch(this);
        感知总开关.setText("启用设备感知");
        感知总开关.setPadding(dp(4), dp(2), dp(4), dp(2));
        感知总开关.setEnabled(false);
        感知总开关.setOnCheckedChangeListener((button, checked) -> {
            if (更新感知总开关) {
                return;
            }
            设置感知总开关(checked);
        });
        senseSection.addView(感知总开关,
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView 感知条件 = new TextView(this);
        感知条件.setText("总开关只启停采集，不改变 device.sense 插件生命周期。"
                + "触摸/按键/鼠标走 ADB getevent，屏幕/视觉走 ADB 截图哈希；"
                + "输入法文本/界面窗口的被动事件需要无障碍，通知需要通知使用权；"
                + "这些权限只用于被动感知，device_* 控制仍走 ADB，不需要无障碍。"
                + "传感器/摄像头/声音不依赖这些。"
                + "依赖未满足的类别仍可点击，会直接打开对应系统设置。");
        感知条件.setTextColor(onVariant);
        感知条件.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        感知条件.setLineSpacing(0, 1.2f);
        感知条件.setPadding(dp(4), dp(2), dp(4), dp(4));
        senseSection.addView(感知条件);
        TextView 类别标题 = new TextView(this);
        类别标题.setText("感知类别");
        类别标题.setTextColor(onVariant);
        类别标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        类别标题.setPadding(dp(4), dp(8), dp(4), dp(2));
        senseSection.addView(类别标题);
        String[] 类别键 = {"touch", "key", "mouse", "text",
                "interface", "notification", "screen", "visual", "audio",
                "audio_system", "camera", "motion", "environment"};
        String[] 类别名称 = {"屏幕触摸和手势", "物理键盘按键", "鼠标移动和点击",
                "输入法输入文本", "界面窗口和控件", "通知", "屏幕亮灭和旋转",
                "屏幕内容变化（视觉检测）", "环境声音（听觉）",
                "系统声音（听觉，屏幕录制授权）",
                "摄像头（拍照/视觉输入）",
                "运动与姿态传感器（加速度/陀螺仪/步数）",
                "环境传感器（光照/距离/气压/温湿度）"};
        boolean[] 类别默认 = {true, true, true, true, true, true, true,
                false, false, false, false, false, false};
        感知类别键 = 类别键;
        感知类别开关 = new MaterialSwitch[类别键.length];
        for (int 索引 = 0; 索引 < 类别键.length; 索引++) {
            MaterialSwitch 类别开关 = new MaterialSwitch(this);
            类别开关.setText(类别名称[索引]);
            类别开关.setPadding(dp(4), dp(1), dp(4), dp(1));
            类别开关.setChecked(AgentRuntimeHost.senseCategory(
                    this, 类别键[索引], 类别默认[索引]));
            类别开关.setEnabled(AgentRuntimeHost.senseEnabled(this));
            final String 键 = 类别键[索引];
            类别开关.setOnCheckedChangeListener((button, checked) -> {
                if (更新感知类别) {
                    return;
                }
                String 依赖 = 感知依赖缺失(键);
                if (checked && 依赖 != null) {
                    设置类别开关值(键, false);
                    待启用感知类别 = 键;
                    if (尝试用ADB自授权(依赖)) {
                        return;
                    }
                    打开感知依赖设置(依赖);
                    return;
                }
                if ("audio_system".equals(键)) {
                    if (!checked) {
                        AgentRuntimeHost.setSenseCategory(this, 键, false);
                        PlaybackAudioSense.停止();
                        应用感知类别();
                        return;
                    }
                    if (PlaybackAudioSense.运行中()) {
                        AgentRuntimeHost.setSenseCategory(this, 键, true);
                        应用感知类别();
                        return;
                    }
                    MediaProjectionManager 管理器 =
                            (MediaProjectionManager)getSystemService(
                                    MEDIA_PROJECTION_SERVICE);
                    if (管理器 == null) {
                        设置类别开关值(键, false);
                        Toast.makeText(this, "系统不支持屏幕/音频捕获",
                                Toast.LENGTH_LONG).show();
                        return;
                    }
                    待启用系统听觉 = true;
                    startActivityForResult(管理器.createScreenCaptureIntent(),
                            4104);
                    return;
                }
                if ("audio".equals(键) && checked &&
                        checkSelfPermission(Manifest.permission.RECORD_AUDIO) !=
                                PackageManager.PERMISSION_GRANTED) {
                    待启用听觉 = true;
                    requestPermissions(new String[]{
                            Manifest.permission.RECORD_AUDIO}, 4103);
                    return;
                }
                if ("camera".equals(键) && checked &&
                        checkSelfPermission(Manifest.permission.CAMERA) !=
                                PackageManager.PERMISSION_GRANTED) {
                    待启用摄像头 = true;
                    requestPermissions(new String[]{
                            Manifest.permission.CAMERA}, 4105);
                    return;
                }
                if ("motion".equals(键) && checked &&
                        Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q &&
                        checkSelfPermission(
                                Manifest.permission.ACTIVITY_RECOGNITION) !=
                                PackageManager.PERMISSION_GRANTED) {
                    待启用运动 = true;
                    requestPermissions(new String[]{
                            Manifest.permission.ACTIVITY_RECOGNITION}, 4106);
                    return;
                }
                if ("environment".equals(键) && checked &&
                        有心率传感器() &&
                        checkSelfPermission(Manifest.permission.BODY_SENSORS) !=
                                PackageManager.PERMISSION_GRANTED) {
                    待启用环境 = true;
                    requestPermissions(new String[]{
                            Manifest.permission.BODY_SENSORS}, 4107);
                    return;
                }
                AgentRuntimeHost.setSenseCategory(this, 键, checked);
                if ("audio".equals(键)) {
                    if (checked) {
                        AudioSense.启动(this);
                    } else {
                        AudioSense.停止();
                    }
                }
                应用感知类别();
            });
            感知类别开关[索引] = 类别开关;
            senseSection.addView(类别开关,
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.MATCH_PARENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT));
        }
        感知摘要 = new TextView(this);
        感知摘要.setTextColor(onSurface);
        感知摘要.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        感知摘要.setLineSpacing(dp(3), 1f);
        感知摘要.setPadding(dp(4), dp(6), dp(4), dp(8));
        感知摘要.setText("感知状态：检测中…");
        senseSection.addView(感知摘要);
        LinearLayout senseActions = new LinearLayout(this);
        senseActions.setOrientation(LinearLayout.HORIZONTAL);
        查看感知按钮 = tonal("查看感知", surfaceHigh, onSurface);
        查看感知按钮.setOnClickListener(v -> new SenseSheet(this).show());
        设备高级区域 = new LinearLayout(this);
        设备高级区域.setOrientation(LinearLayout.VERTICAL);
        设备高级区域.setVisibility(View.GONE);
        MaterialButton 高级设置按钮 = tonal("高级设备设置", surfaceHigh,
                onSurface);
        高级设置按钮.setOnClickListener(v -> {
            boolean 显示 = 设备高级区域.getVisibility() != View.VISIBLE;
            设备高级区域.setVisibility(显示 ? View.VISIBLE : View.GONE);
            高级设置按钮.setText(显示 ? "收起高级设置" : "高级设备设置");
        });
        senseActions.addView(查看感知按钮);
        senseActions.addView(高级设置按钮);
        senseSection.addView(senseActions);
        LinearLayout senseActions2 = new LinearLayout(this);
        senseActions2.setOrientation(LinearLayout.HORIZONTAL);
        MaterialButton 后台运行设置按钮 = tonal(
                "后台运行设置（耗电管理）", surfaceHigh, onSurface);
        后台运行设置按钮.setOnClickListener(v -> 打开系统后台设置());
        权限刷新按钮 = tonal("刷新状态", surfaceHigh, onSurface);
        权限刷新按钮.setOnClickListener(v -> 刷新权限摘要());
        senseActions2.addView(后台运行设置按钮);
        senseActions2.addView(权限刷新按钮);
        senseSection.addView(senseActions2);
        senseSection.addView(设备高级区域);
        TextView senseHint = new TextView(this);
        senseHint.setText("设备控制是应用选择的后端（ADB/Root），"
                + "不是 Android 运行时权限；设置页不直接申请权限，"
                + "统一走 device.access 插件。");
        senseHint.setTextColor(onVariant);
        senseHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        senseHint.setPadding(dp(4), dp(4), dp(4), dp(6));
        senseSection.addView(senseHint);

        LinearLayout deviceSection = new LinearLayout(this);
        deviceSection.setOrientation(LinearLayout.VERTICAL);
        设备高级区域.addView(deviceSection, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView deviceTitle = new TextView(this);
        deviceTitle.setText("设备控制后端（ADB/Root）");
        deviceTitle.setTextColor(onVariant);
        deviceTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        deviceTitle.setPadding(0, dp(10), 0, dp(6));
        deviceSection.addView(deviceTitle);
        设备摘要 = new TextView(this);
        设备摘要.setTextColor(onSurface);
        设备摘要.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        设备摘要.setPadding(dp(4), dp(6), dp(4), dp(8));
        deviceSection.addView(设备摘要);
        MaterialButton 设备模式按钮 = tonal(
                "设备控制模式：" + 设备模式名称() + "（点击切换）",
                surfaceHigh, onSurface);
        this.设备模式按钮 = 设备模式按钮;
        设备模式按钮.setOnClickListener(v -> {
            String[] 模式 = {
                    AgentRuntimeHost.DEVICE_CLASSIC,
                    AgentRuntimeHost.DEVICE_WIRELESS,
                    AgentRuntimeHost.DEVICE_ROOT,
            };
            String[] 名称 = {"经典 ADB", "无线调试", "Root"};
            int 当前 = 0;
            String 已选 = AgentRuntimeHost.deviceMode(this);
            for (int 索引 = 0; 索引 < 模式.length; 索引++) {
                if (模式[索引].equals(已选)) {
                    当前 = 索引;
                }
            }
            new MaterialAlertDialogBuilder(this)
                    .setTitle("选择设备控制后端")
                    .setSingleChoiceItems(名称, 当前, (dialog, which) -> {
                        dialog.dismiss();
                        选择设备模式(模式[which]);
                    })
                    .setNegativeButton("取消", null)
                    .show();
        });
        deviceSection.addView(设备模式按钮,
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));
        设备控制开关 = new MaterialSwitch(this);
        设备控制开关.setText("启用设备控制");
        设备控制开关.setPadding(dp(4), dp(2), dp(4), dp(6));
        设备控制开关.setChecked(AgentRuntimeHost.deviceEnabled(this));
        设备控制开关.setOnCheckedChangeListener((button, checked) -> {
            if (更新设备控制开关) {
                return;
            }
            设置设备控制开关(checked);
        });
        deviceSection.addView(设备控制开关, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        ADB状态文本 = new TextView(this);
        ADB状态文本.setTextColor(onSurface);
        ADB状态文本.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        ADB状态文本.setPadding(dp(4), dp(6), dp(4), dp(4));
        deviceSection.addView(ADB状态文本);
        MaterialButton 导出诊断按钮 = tonal("导出运行日志", surfaceHigh,
                onSurface);
        导出诊断按钮.setOnClickListener(v -> 导出日志());
        deviceSection.addView(导出诊断按钮,
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));
        刷新设备摘要();

        LinearLayout backgroundSection = new LinearLayout(this);
        backgroundSection.setOrientation(LinearLayout.VERTICAL);
        设备高级区域.addView(backgroundSection, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView backgroundTitle = new TextView(this);
        backgroundTitle.setText("后台运行（应用内开关）");
        backgroundTitle.setTextColor(onVariant);
        backgroundTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        backgroundTitle.setPadding(0, dp(10), 0, dp(6));
        backgroundSection.addView(backgroundTitle);
        TextView backgroundStatus = new TextView(this);
        backgroundStatus.setTextColor(onSurface);
        backgroundStatus.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        backgroundStatus.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        backgroundStatus.setPadding(dp(4), dp(4), dp(4), dp(4));
        backgroundStatus.setText("后台运行：检测中…");
        backgroundSection.addView(backgroundStatus);
        后台开关 = new MaterialSwitch(this);
        MaterialSwitch backgroundSwitch = 后台开关;
        boolean root模式 = "root".equals(AgentRuntimeHost.mode(this));
        backgroundSwitch.setText(root模式
                ? "Root 模式：宿主常驻，无需前台服务"
                : "开启后台运行");
        backgroundSwitch.setChecked(false);
        backgroundSwitch.setEnabled(!root模式);
        backgroundSwitch.setPadding(dp(4), dp(2), dp(4), dp(6));
        backgroundSection.addView(backgroundSwitch);
        TextView backgroundSummary = new TextView(this);
        backgroundSummary.setTextColor(onSurface);
        backgroundSummary.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        backgroundSummary.setPadding(dp(4), dp(6), dp(4), dp(8));
        backgroundSection.addView(backgroundSummary);
        后台摘要视图 = backgroundSummary;
        后台状态视图 = backgroundStatus;
        电池豁免按钮 = tonal("申请电池优化豁免", surfaceHigh, onSurface);
        电池豁免按钮.setVisibility(View.GONE);
        电池豁免按钮.setOnClickListener(v -> 请求电池豁免());
        backgroundSection.addView(电池豁免按钮,
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));
        /* 独立额外选项：普通模式在部分系统上还需要厂商自己的“允许后台
         * 运行”开关；这里打开系统的按应用后台/耗电页。 */
        MaterialButton 系统后台按钮 = tonal(
                "打开系统后台设置（应用详情 → 耗电管理）",
                surfaceHigh, onSurface);
        系统后台按钮.setOnClickListener(v -> new Thread(() -> {
            String 页面 = BackgroundControl.打开后台设置(this);
            boolean 应用详情 = ("android.settings." +
                    "APPLICATION_DETAILS_SETTINGS").equals(页面);
            runOnUiThread(() -> Toast.makeText(this,
                    页面 == null ? "无法打开系统设置"
                            : (应用详情
                            ? "请在应用详情里点“耗电管理”，把“允许应用后台行为”打开"
                            : "请允许本应用后台运行"),
                    Toast.LENGTH_LONG).show());
        }, "open-background-settings").start());
        backgroundSection.addView(系统后台按钮,
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));
        backgroundSwitch.setOnCheckedChangeListener((button, checked) -> {
            if (更新后台开关) {
                return;
            }
            if (!checked) {
                待启用后台 = false;
                AgentRuntimeHost.setBackgroundEnabled(this, false);
                AgentForegroundService.stop(this);
                backgroundStatus.setText("后台运行：正在停止…");
                new Thread(() -> AgentBridge.nativeSetPluginEnabled(
                        "runtime.background", false),
                        "background-plugin-off").start();
                Toast.makeText(this, "正在停止后台运行",
                        Toast.LENGTH_SHORT).show();
                主线程.postDelayed(() ->
                        刷新后台摘要(backgroundSummary, backgroundStatus),
                        800);
                return;
            }
            if (!AgentRuntimeHost.notificationGranted(this)) {
                待启用后台 = true;
                更新后台开关 = true;
                backgroundSwitch.setChecked(false);
                更新后台开关 = false;
                请求通知权限();
                Toast.makeText(this,
                        "后台运行需要通知权限；请允许通知",
                        Toast.LENGTH_LONG).show();
                return;
            }
            启动后台运行();
        });
        刷新后台摘要(backgroundSummary, backgroundStatus);
        MaterialButton backgroundModeButton = tonal(
                "后台模式：" + 后台模式名称() + "（点击切换）",
                surfaceHigh, onSurface);
        backgroundModeButton.setOnClickListener(v -> {
            String[] 模式 = {"root", "normal"};
            String[] 名称 = {"Root 宿主", "普通模式（前台服务+电池白名单）"};
            int 当前 = 0;
            String 已选 = AgentRuntimeHost.mode(this);
            for (int 索引 = 0; 索引 < 模式.length; 索引++) {
                if (模式[索引].equals(已选)) {
                    当前 = 索引;
                }
            }
            new MaterialAlertDialogBuilder(this)
                    .setTitle("选择后台运行模式")
                    .setSingleChoiceItems(名称, 当前, (dialog, which) -> {
                        AgentRuntimeHost.preferences(this).edit()
                                .putString("mode", 模式[which]).apply();
                        dialog.dismiss();
                        backgroundModeButton.setText(
                                "后台模式：" + 名称[which] + "（点击切换）");
                        if (!模式[which].equals(已选)) {
                            new Thread(() -> {
                                AgentBridge.nativeCancel();
                                AgentBridge.nativeShutdown();
                                try {
                                    Thread.sleep(700);
                                } catch (InterruptedException ignored) {
                                }
                                java.io.File 目录 = getFilesDir();
                                new java.io.File(目录, "host.pid").delete();
                                new java.io.File(目录, "host-ui.sock").delete();
                                new java.io.File(目录, "host.lock").delete();
                            }, "background-mode-stop").start();
                        }
                        刷新后台摘要(backgroundSummary, backgroundStatus);
                        if ("root".equals(模式[which])) {
                            new Thread(() -> {
                                boolean 可用 = RootCheck.available();
                                runOnUiThread(() -> Toast.makeText(this,
                                        可用
                                                ? "Root 宿主模式已选择；重启 App 后生效"
                                                : "Root 权限未授予/已失效；请在 KSU 中授权",
                                        Toast.LENGTH_LONG).show());
                            }, "root-mode-check").start();
                        } else {
                            Toast.makeText(this,
                                    "普通模式已选择：前台服务 + 电池优化白名单；重启 App 后生效",
                                    Toast.LENGTH_LONG).show();
                        }
                    })
                    .setNegativeButton("取消", null)
                    .show();
        });
        backgroundSection.addView(backgroundModeButton,
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));

        providerSection.setVisibility(AndroidUiHost.registered(
                "ui.android.settings.provider") ? View.VISIBLE : View.GONE);
        workspaceSection.setVisibility(AndroidUiHost.registered(
                "ui.android.settings.workspace")
                ? View.VISIBLE : View.GONE);
        pluginSection.setVisibility(AndroidUiHost.registered(
                "ui.android.settings.plugins")
                ? View.VISIBLE : View.GONE);

        统一设置卡片(content);

        保存状态 = new TextView(this);
        保存状态.setText("修改会自动保存");
        保存状态.setTextColor(onVariant);
        保存状态.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        保存状态.setGravity(Gravity.CENTER);
        保存状态.setPadding(0, dp(18), 0, 0);
        content.addView(保存状态);

        滚动区域.addView(content);
        shell.addView(滚动区域, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        setContentView(shell);
        根视图 = shell;
        侧滑返回.绑定(this, shell, this::关闭设置);
        WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
        ViewCompat.setOnApplyWindowInsetsListener(shell, (view, insets) -> {
            Insets bars = insets.getInsets(WindowInsetsCompat.Type.systemBars());
            Insets ime = insets.getInsets(WindowInsetsCompat.Type.ime());
            view.setPadding(bars.left, bars.top, bars.right,
                    Math.max(bars.bottom, ime.bottom));
            return insets;
        });
        applyResponsiveMetrics();
    }

    private void applyResponsiveMetrics() {
        if (内容区域 == null) {
            return;
        }
        int widthDp = getResources().getConfiguration().screenWidthDp;
        int 最大表单宽度 = 720;
        int 边距 = 16;
        if (widthDp > 最大表单宽度) {
            边距 += (widthDp - 最大表单宽度) / 2;
        }
        内容区域.setPadding(dp(边距), dp(12), dp(边距), dp(32));
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        applyResponsiveMetrics();
    }

    private MaterialButton tonal(String text, int background, int color) {
        MaterialButton button = new MaterialButton(this);
        button.setText(text);
        button.setAllCaps(false);
        button.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        button.setTextColor(color);
        button.setCornerRadius(dp(99));
        button.setBackgroundTintList(android.content.res.ColorStateList.valueOf(
                UiStyle.色(this, com.google.android.material.R.attr
                        .colorSurfaceContainerHighest, 0xFF1F262F)));
        button.setStrokeWidth(0);
        button.setInsetTop(0);
        button.setInsetBottom(0);
        button.setMinHeight(0);
        button.setMinimumHeight(0);
        button.setPadding(dp(14), 0, dp(14), 0);
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(38));
        params.setMarginEnd(dp(8));
        button.setLayoutParams(params);
        return button;
    }

    private EditText addField(LinearLayout content, String label,
                              boolean password) {
        TextView labelView = UiStyle.文本(this, label, 11.5f,
                UiStyle.次要正文(this));
        LinearLayout.LayoutParams labelParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        labelParams.topMargin = dp(14);
        content.addView(labelView, labelParams);

        MaterialCardView card = new MaterialCardView(this);
        card.setRadius(dp(12));
        card.setCardElevation(0);
        card.setStrokeWidth(0);
        card.setCardBackgroundColor(UiStyle.色(this,
                com.google.android.material.R.attr.colorSurface,
                0xFF0B0E12));
        card.setUseCompatPadding(false);
        EditText edit = new EditText(this);
        edit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f);
        edit.setTextColor(UiStyle.正文(this));
        edit.setHintTextColor(UiStyle.透明度(
                UiStyle.次要正文(this), 0.7f));
        edit.setSingleLine(true);
        edit.setBackgroundColor(Color.TRANSPARENT);
        edit.setPadding(dp(12), dp(9), dp(12), dp(9));
        if (password) {
            edit.setInputType(InputType.TYPE_CLASS_TEXT |
                    InputType.TYPE_TEXT_VARIATION_PASSWORD);
        }
        edit.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count,
                                          int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before,
                                      int count) {
            }

            @Override
            public void afterTextChanged(Editable s) {
                if (!载入字段) {
                    安排自动保存();
                }
            }
        });
        card.addView(edit);
        card.setClickable(true);
        card.setFocusable(true);
        card.setRippleColor(android.content.res.ColorStateList.valueOf(0x33FFFFFF));
        card.setOnClickListener(v -> {
            edit.requestFocus();
            edit.setSelection(edit.getText().length());
        });
        LinearLayout.LayoutParams cardParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        cardParams.topMargin = dp(6);
        content.addView(card, cardParams);
        return edit;
    }

    private JSONObject profile() {
        JSONArray profiles = root.optJSONArray("profiles");
        if (profiles == null) return null;
        for (int i = 0; i < profiles.length(); i++) {
            JSONObject item = profiles.optJSONObject(i);
            if (item != null && profileName.equals(item.optString("name"))) {
                return item;
            }
        }
        return profiles.optJSONObject(0);
    }

    private int 停用数量(boolean 界面) {
        JSONArray 数组 = root.optJSONArray(
                界面 ? "disabled_ui_plugins" : "disabled_plugins");
        return 数组 == null ? 0 : 数组.length();
    }

    private void 刷新插件摘要() {
        if (pluginSummary == null) {
            return;
        }
        pluginSummary.setText("插件开关立即生效，状态由宿主维护");
    }

    private static String 数组文本(JSONArray 数组) {
        if (数组 == null || 数组.length() == 0) {
            return "";
        }
        StringBuilder 文本 = new StringBuilder();
        for (int 索引 = 0; 索引 < 数组.length(); 索引++) {
            if (文本.length() > 0) {
                文本.append("、");
            }
            文本.append(数组.optString(索引, ""));
        }
        return 文本.toString();
    }

    private static String 插件状态文本(boolean 启用) {
        return 启用 ? "运行中" : "已停用";
    }

    private void showPluginManager() {
        new Thread(() -> {
            String json = AgentBridge.nativePlugins();
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                if (json == null) {
                    Toast.makeText(this, "无法读取插件列表",
                            Toast.LENGTH_SHORT).show();
                    return;
                }
                showPluginManager(json);
            });
        }, "settings-plugins").start();
    }

    private void showPluginManager(String json) {
        JSONArray plugins;
        JSONArray conflicts;
        try {
            JSONObject 对象 = new JSONObject(json);
            plugins = 对象.optJSONArray("plugins");
            conflicts = 对象.optJSONArray("conflicts");
        } catch (JSONException e) {
            Toast.makeText(this, "插件列表格式错误", Toast.LENGTH_SHORT).show();
            return;
        }
        if (plugins == null) {
            return;
        }
        int surface = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorSurface, Color.BLACK);
        int onSurface = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE);
        int onVariant = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY);
        int surfaceHigh = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorSurfaceContainerHigh,
                Color.DKGRAY);

        LinearLayout 列表 = new LinearLayout(this);
        列表.setOrientation(LinearLayout.VERTICAL);
        列表.setBackgroundColor(surface);
        列表.setPadding(dp(18), dp(14), dp(18), dp(28));

        TextView 标题 = new TextView(this);
        标题.setText("插件管理");
        标题.setTextColor(onSurface);
        标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        列表.addView(标题);

        TextView 说明 = new TextView(this);
        说明.setText("开关通过宿主控制面立即生效；禁用/启用状态由宿主配置维护。");
        说明.setTextColor(onVariant);
        说明.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        说明.setLineSpacing(0, 1.2f);
        说明.setPadding(0, dp(6), 0, dp(8));
        列表.addView(说明);

        int 停用数量 = 0;
        for (int 索引 = 0; 索引 < plugins.length(); 索引++) {
            JSONObject 插件 = plugins.optJSONObject(索引);
            if (插件 == null) {
                continue;
            }
            if (!插件.optBoolean("enabled", true)) {
                停用数量++;
            }
        }
        TextView 统计 = new TextView(this);
        统计.setText("宿主插件 " + plugins.length() + " 个"
                + (停用数量 > 0 ? " · 已停用 " + 停用数量 + " 个" : ""));
        统计.setTextColor(onVariant);
        统计.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        统计.setPadding(0, 0, 0, dp(8));
        列表.addView(统计);

        if (conflicts != null && conflicts.length() > 0) {
            StringBuilder 文本 = new StringBuilder();
            for (int 索引 = 0; 索引 < conflicts.length(); 索引++) {
                JSONArray 对 = conflicts.optJSONArray(索引);
                if (对 == null) {
                    continue;
                }
                if (文本.length() > 0) {
                    文本.append("；");
                }
                文本.append(对.optString(0, ""))
                        .append(" ↔ ")
                        .append(对.optString(1, ""));
            }
            TextView 冲突 = new TextView(this);
            冲突.setText("插件冲突：" + 文本 + "。同一组互斥插件只能启用一个。");
            冲突.setTextColor(Color.rgb(200, 90, 80));
            冲突.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            冲突.setLineSpacing(0, 1.2f);
            冲突.setPadding(0, 0, 0, dp(8));
            列表.addView(冲突);
        }

        EditText 搜索 = new EditText(this);
        搜索.setHint("搜索插件名称或标识");
        搜索.setSingleLine(true);
        搜索.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        搜索.setTextColor(onSurface);
        搜索.setHintTextColor(onVariant);
        列表.addView(搜索, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        final java.util.List<View> 行列表 = new java.util.ArrayList<>();
        final java.util.List<String> 键列表 = new java.util.ArrayList<>();
        for (int 索引 = 0; 索引 < plugins.length(); 索引++) {
            JSONObject 插件 = plugins.optJSONObject(索引);
            if (插件 == null) {
                continue;
            }
            String 标识 = 插件.optString("id", "");
            String 名称 = 插件.optString("name", 标识);
            String 版本 = 插件.optString("version", "");
            String 描述 = 插件.optString("description", "");
            boolean 启用 = 插件.optBoolean("enabled", true);
            String 依赖 = 数组文本(插件.optJSONArray("dependencies"));
            String 提供 = 数组文本(插件.optJSONArray("provides"));
            String 平替 = 数组文本(插件.optJSONArray("replaces"));

            MaterialCardView 卡片 = new MaterialCardView(this);
            卡片.setCardBackgroundColor(surfaceHigh);
            卡片.setRadius(dp(12));
            卡片.setCardElevation(0);
            卡片.setStrokeWidth(0);
            LinearLayout 行 = new LinearLayout(this);
            行.setOrientation(LinearLayout.VERTICAL);
            行.setPadding(dp(14), dp(10), dp(8), dp(12));

            LinearLayout 标题行 = new LinearLayout(this);
            标题行.setOrientation(LinearLayout.HORIZONTAL);
            标题行.setGravity(Gravity.CENTER_VERTICAL);
            LinearLayout 文本列 = new LinearLayout(this);
            文本列.setOrientation(LinearLayout.VERTICAL);

            TextView 插件名 = new TextView(this);
            插件名.setText(名称.isEmpty() ? 标识 : 名称);
            插件名.setTextColor(onSurface);
            插件名.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
            文本列.addView(插件名);

            TextView 元信息 = new TextView(this);
            元信息.setText(标识 + (版本.isEmpty() ? "" : " · v" + 版本));
            元信息.setTextColor(onVariant);
            元信息.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
            文本列.addView(元信息);

            TextView 状态 = new TextView(this);
            状态.setText(插件状态文本(启用));
            状态.setTextColor(启用 ? onVariant : Color.rgb(200, 90, 80));
            状态.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
            文本列.addView(状态);

            标题行.addView(文本列, new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            Switch 开关 = new Switch(this);
            开关.setChecked(启用);
            开关.setEnabled(true);
            开关.setShowText(false);
            开关.setContentDescription("启用插件 " + 标识);
            final boolean[] 忽略 = {false};
            开关.setOnCheckedChangeListener((button, 选中) -> {
                if (忽略[0]) {
                    return;
                }
                忽略[0] = true;
                button.setEnabled(false);
                状态.setText(选中 ? "正在启用…" : "正在停用…");
                状态.setTextColor(onVariant);
                new Thread(() -> {
                    String 结果 = AgentBridge.nativePluginSetEnabledResult(
                            标识, 选中);
                    boolean 成功 = false;
                    String 错误 = "";
                    String 警告 = "";
                    try {
                        JSONObject 对象 = new JSONObject(
                                结果 == null ? "{}" : 结果);
                        成功 = 对象.optBoolean("ok", false);
                        错误 = 对象.optString("error", "");
                        警告 = 对象.optString("warning", "");
                        if (!成功 && 错误.isEmpty()) {
                            错误 = 结果 == null ? "宿主没有返回结果"
                                               : "宿主拒绝了这次插件切换";
                        }
                    } catch (JSONException 异常) {
                        错误 = "插件切换结果格式错误";
                    }
                    final boolean 最终成功 = 成功;
                    final String 最终错误 = 错误;
                    final String 最终警告 = 警告;
                    runOnUiThread(() -> {
                        if (isFinishing() || isDestroyed()) {
                            return;
                        }
                        忽略[0] = true;
                        button.setEnabled(true);
                        button.setChecked(最终成功 ? 选中 : !选中);
                        忽略[0] = false;
                        if (最终成功) {
                            状态.setText(插件状态文本(选中));
                            状态.setTextColor(选中
                                    ? onVariant
                                    : Color.rgb(200, 90, 80));
                            刷新权限摘要();
                            刷新插件管理面板();
                            if (保存状态 != null) {
                                保存状态.setText("插件设置已立即生效");
                            }
                            if (!最终警告.isEmpty()) {
                                Toast.makeText(this,
                                        "已生效，但配置未保存：" + 最终警告,
                                        Toast.LENGTH_LONG).show();
                            }
                            return;
                        }
                        状态.setText(插件状态文本(!选中));
                        状态.setTextColor(!选中
                                ? Color.rgb(200, 90, 80) : onVariant);
                        new MaterialAlertDialogBuilder(this)
                                .setTitle((选中 ? "无法启用 " : "无法停用 ")
                                        + 标识)
                                .setMessage(最终错误)
                                .setPositiveButton("知道了", null)
                                .show();
                    });
                }, "plugin-toggle-" + 标识).start();
            });
            标题行.addView(开关, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
            行.addView(标题行);

            if (!描述.isEmpty()) {
                TextView 插件描述 = new TextView(this);
                插件描述.setText(描述);
                插件描述.setTextColor(onVariant);
                插件描述.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
                插件描述.setLineSpacing(0, 1.15f);
                插件描述.setPadding(0, dp(4), dp(8), 0);
                行.addView(插件描述);
            }
            if (!依赖.isEmpty() || !提供.isEmpty() || !平替.isEmpty()) {
                TextView 关系 = new TextView(this);
                StringBuilder 文本 = new StringBuilder();
                if (!依赖.isEmpty()) {
                    文本.append("依赖：").append(依赖);
                }
                if (!提供.isEmpty()) {
                    if (文本.length() > 0) {
                        文本.append("  ");
                    }
                    文本.append("提供：").append(提供);
                }
                if (!平替.isEmpty()) {
                    if (文本.length() > 0) {
                        文本.append("  ");
                    }
                    文本.append("平替：").append(平替);
                }
                关系.setText(文本);
                关系.setTextColor(onVariant);
                关系.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
                关系.setPadding(0, dp(2), dp(8), 0);
                行.addView(关系);
            }
            卡片.addView(行);
            LinearLayout.LayoutParams 卡片参数 =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.MATCH_PARENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            卡片参数.topMargin = dp(8);
            列表.addView(卡片, 卡片参数);
            行列表.add(卡片);
            键列表.add((名称 + " " + 标识 + " " + 描述 + " " + 依赖 + " "
                    + 提供 + " " + 平替).toLowerCase(Locale.US));
        }

        搜索.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count,
                                          int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before,
                                      int count) {
            }

            @Override
            public void afterTextChanged(Editable s) {
                String 关键字 = s.toString().trim().toLowerCase(Locale.US);
                for (int 索引 = 0; 索引 < 行列表.size(); 索引++) {
                    行列表.get(索引).setVisibility(
                            关键字.isEmpty() ||
                            键列表.get(索引).contains(关键字)
                                    ? View.VISIBLE : View.GONE);
                }
            }
        });

        ScrollView 滚动 = new ScrollView(this);
        滚动.setFillViewport(true);
        滚动.addView(列表);
        BottomSheetDialog 面板 = new BottomSheetDialog(this);
        面板.setContentView(滚动);
        面板.setOnShowListener(v -> {
            FrameLayout sheet = 面板.findViewById(
                    com.google.android.material.R.id.design_bottom_sheet);
            if (sheet == null) {
                return;
            }
            ViewGroup.LayoutParams 参数 = sheet.getLayoutParams();
            参数.height = (int) (getResources().getDisplayMetrics().heightPixels
                    * 0.9f);
            sheet.setLayoutParams(参数);
            BottomSheetBehavior<FrameLayout> 行为 =
                    BottomSheetBehavior.from(sheet);
            行为.setHideable(true);
            行为.setDraggable(false);
            行为.setState(BottomSheetBehavior.STATE_EXPANDED);
            行为.setSkipCollapsed(true);
            sheet.setPadding(0, 0, 0, 0);
        });
        面板.setOnDismissListener(d -> {
            if (插件管理面板 == 面板) {
                插件管理面板 = null;
            }
            刷新插件摘要();
        });
        插件管理面板 = 面板;
        面板.show();
        面板返回.绑定(面板);
    }

    /** 插件启停后重新拉宿主列表，避免统计、依赖和状态停留在旧快照。 */
    private void 刷新插件管理面板() {
        if (插件管理面板 == null || !插件管理面板.isShowing()) {
            return;
        }
        new Thread(() -> {
            String json = AgentBridge.nativePlugins();
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                if (json == null) {
                    Toast.makeText(this, "无法刷新插件列表",
                            Toast.LENGTH_SHORT).show();
                    return;
                }
                if (插件管理面板 != null) {
                    插件管理面板.dismiss();
                    插件管理面板 = null;
                }
                showPluginManager(json);
            });
        }, "settings-plugins-refresh").start();
    }

    private void loadFields() {
        载入字段 = true;
        JSONObject profile = profile();
        if (profile == null) {
            profile = new JSONObject();
        }
        if (profileName == null || profileName.isEmpty()) {
            profileName = profile.optString("name", "默认");
        }
        nameEdit.setText(profileName);
        String provider = profile.optString("provider",
                root.optString("provider", "anthropic"));
        providerGroup.check("anthropic".equals(provider)
                ? anthropicButton.getId() : openAiButton.getId());
        urlEdit.setText(profile.optString("base_url",
                root.optString("base_url", "")));
        modelEdit.setText(profile.optString("model",
                root.optString("model", "")));
        keyEdit.setText(profile.optString("api_key",
                root.optString("api_key", "")));
        long context = profile.optLong("context_window",
                root.optLong("context_window", 0));
        contextEdit.setText(context > 0
                ? String.format(Locale.US, "%d", context) : "0");
        String 工作区 = root.optString("workspace", "");
        if (工作区.isEmpty()) {
            工作区 = new java.io.File(getFilesDir(), "workspace")
                    .getAbsolutePath();
        }
        workspaceLabel.setText(工作区);
        root.remove("allow_shell");
        刷新插件摘要();
        载入字段 = false;
        有未保存修改 = false;
        密钥已编辑 = false;
        if (保存状态 != null) {
            保存状态.setText("修改会自动保存");
        }
    }

    private void showProfilePicker() {
        JSONArray profiles = root.optJSONArray("profiles");
        if (profiles == null || profiles.length() == 0) return;
        String[] names = new String[profiles.length()];
        int checked = 0;
        for (int i = 0; i < profiles.length(); i++) {
            JSONObject item = profiles.optJSONObject(i);
            names[i] = item == null ? "未命名" : item.optString("name", "未命名");
            if (names[i].equals(profileName)) checked = i;
        }
        new MaterialAlertDialogBuilder(this)
                .setTitle("切换默认模型档案")
                .setSingleChoiceItems(names, checked, (dialog, which) -> {
                    立即保存();
                    profileName = names[which];
                    try {
                        root.put("current_profile", profileName);
                    } catch (JSONException ignored) {
                    }
                    loadFields();
                    有未保存修改 = true;
                    安排自动保存();
                    dialog.dismiss();
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void createProfile() {
        EditText edit = new EditText(this);
        edit.setHint("档案名称");
        edit.setSingleLine(true);
        LinearLayout wrapper = new LinearLayout(this);
        wrapper.setPadding(dp(24), 0, dp(24), 0);
        wrapper.addView(edit, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        new MaterialAlertDialogBuilder(this)
                .setTitle("新建模型档案")
                .setView(wrapper)
                .setPositiveButton("创建", (dialog, which) -> {
                    String name = edit.getText().toString().trim();
                    if (name.isEmpty()) return;
                    立即保存();
                    try {
                        JSONObject source = profile();
                        JSONObject copy = source == null
                                ? new JSONObject() : new JSONObject(source.toString());
                        copy.put("name", name);
                        JSONArray profiles = root.optJSONArray("profiles");
                        if (profiles == null) {
                            profiles = new JSONArray();
                            root.put("profiles", profiles);
                        }
                        profiles.put(copy);
                        profileName = name;
                        root.put("current_profile", name);
                        loadFields();
                        有未保存修改 = true;
                        安排自动保存();
                    } catch (JSONException ignored) {
                    }
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void deleteProfile() {
        JSONArray profiles = root.optJSONArray("profiles");
        if (profiles == null || profiles.length() <= 1) {
            Toast.makeText(this, "至少保留一个模型档案", Toast.LENGTH_SHORT).show();
            return;
        }
        new MaterialAlertDialogBuilder(this)
                .setTitle("删除默认模型档案？")
                .setPositiveButton("删除", (dialog, which) -> {
                    立即保存();
                    JSONArray remaining = new JSONArray();
                    for (int i = 0; i < profiles.length(); i++) {
                        JSONObject item = profiles.optJSONObject(i);
                        if (item != null &&
                                !profileName.equals(item.optString("name"))) {
                            remaining.put(item);
                        }
                    }
                    try {
                        root.put("profiles", remaining);
                        profileName = remaining.optJSONObject(0)
                                .optString("name", "默认");
                        root.put("current_profile", profileName);
                    } catch (JSONException ignored) {
                    }
                    loadFields();
                    有未保存修改 = true;
                    安排自动保存();
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private long parseContext(String value) {
        if (value == null) return 0;
        String text = value.trim().toLowerCase(Locale.US);
        double multiplier = 1;
        if (text.endsWith("k")) {
            multiplier = 1000;
            text = text.substring(0, text.length() - 1);
        } else if (text.endsWith("m")) {
            multiplier = 1000000;
            text = text.substring(0, text.length() - 1);
        }
        try {
            double number = Double.parseDouble(text);
            long result = (long) (number * multiplier + 0.5);
            return Math.max(0, result);
        } catch (NumberFormatException e) {
            return -1;
        }
    }

    private void 安排自动保存() {
        if (载入字段) {
            return;
        }
        有未保存修改 = true;
        保存代++;
        if (保存状态 != null) {
            保存状态.setText("正在保存…");
        }
        主线程.removeCallbacks(自动保存任务);
        主线程.postDelayed(自动保存任务, 600);
    }

    private void 立即保存() {
        主线程.removeCallbacks(自动保存任务);
        if (有未保存修改) {
            自动保存();
        }
    }

    private void 自动保存() {
        if (载入字段 || !有未保存修改) {
            return;
        }
        if (!配置可用) {
            保存状态.setText("配置读取失败，未保存");
            return;
        }
        long context = parseContext(contextEdit.getText().toString());
        if (context < 0) {
            contextEdit.setError("格式：1000000、1M 或 128k");
            保存状态.setText("上下文格式不对");
            return;
        }
        contextEdit.setError(null);
        String name = nameEdit.getText().toString().trim();
        if (name.isEmpty()) {
            nameEdit.setError("档案名称不能为空");
            保存状态.setText("档案名称不能为空");
            return;
        }
        nameEdit.setError(null);
        try {
            JSONObject profile = profile();
            if (profile == null) {
                profile = new JSONObject();
                JSONArray profiles = root.optJSONArray("profiles");
                if (profiles == null) {
                    profiles = new JSONArray();
                    root.put("profiles", profiles);
                }
                profiles.put(profile);
            }
            String provider = providerGroup.getCheckedButtonId() ==
                    anthropicButton.getId() ? "anthropic" : "openai";
            String baseUrl = urlEdit.getText().toString().trim();
            String model = modelEdit.getText().toString().trim();
            String key = keyEdit.getText().toString();
            String 已有密钥 = profile.optString("api_key",
                    root.optString("api_key", ""));
            if (!密钥已编辑 && key.isEmpty() && !已有密钥.isEmpty()) {
                key = 已有密钥;
            }
            profile.put("name", name);
            profile.put("provider", provider);
            profile.put("base_url", baseUrl);
            profile.put("model", model);
            profile.put("api_key", key);
            profile.put("context_window", context);
            JSONObject 思考视图 = new JSONObject(profile.toString());
            思考视图.put("model", model);
            思考视图.put("provider", provider);
            ThinkingLevel.思考档位 档位 =
                    ThinkingLevel.取思考档位(思考视图);
            String 思考值 = ThinkingLevel.规范化思考值(
                    档位, profile.optString("reasoning_effort",
                            root.optString("reasoning_effort", "auto")));
            profile.put("reasoning_effort", 思考值);
            root.put("current_profile", name);
            root.put("provider", provider);
            root.put("base_url", baseUrl);
            root.put("model", model);
            root.put("api_key", key);
            root.put("context_window", context);
            root.put("reasoning_effort", 思考值);
            root.remove("allow_shell");
            final String 配置JSON = root.toString();
            final int 代 = 保存代;
            保存状态.setText("正在保存…");
            if (保存执行器.isShutdown()) {
                return;
            }
            保存执行器.execute(() -> {
                boolean 成功 = AgentBridge.nativeApplyConfig(配置JSON);
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) {
                        return;
                    }
                    if (!成功) {
                        保存状态.setText("保存失败，Agent 可能仍在运行");
                        return;
                    }
                    profileName = name;
                    if (代 == 保存代) {
                        有未保存修改 = false;
                    }
                    保存状态.setText("已自动保存");
                });
            });
        } catch (JSONException e) {
            保存状态.setText("配置 JSON 无效");
        }
    }

    private void 关闭设置() {
        立即保存();
        if (根视图 != null && 根视图.getTranslationX() == 0f) {
            根视图.animate().translationX(根视图.getWidth())
                    .setDuration(180)
                    .withEndAction(this::finish)
                    .start();
        } else {
            finish();
        }
        overridePendingTransition(0, 0);
    }

    @Override
    protected void onPause() {
        立即保存();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        主线程.removeCallbacks(自动保存任务);
        保存执行器.shutdown();
        super.onDestroy();
    }
}
