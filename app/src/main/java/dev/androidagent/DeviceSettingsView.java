package dev.androidagent;

import android.content.Context;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.google.android.material.button.MaterialButton;
import com.google.android.material.materialswitch.MaterialSwitch;

/**
 * 设备控制后端与后台运行 section 的布局。
 *
 * 只负责卡片内容和按钮摆放；设备模式切换、ADB 状态、后台服务的启停
 * 协议仍由 NativeSettingsActivity 处理，通过构造参数回调进入 Activity。
 */
public final class DeviceSettingsView extends LinearLayout {
    private final TextView 设备摘要;
    private final MaterialButton 设备模式按钮;
    private final MaterialSwitch 设备控制开关;
    private final TextView ADB状态文本;

    public DeviceSettingsView(Context 上下文, String 设备模式文本,
                              Runnable 切换设备模式, Runnable 导出日志) {
        super(上下文);
        setOrientation(VERTICAL);

        TextView 设备标题 = SettingsUiKit.小节标题(this, 上下文,
                "设备控制后端（ADB/Root）");
        设备标题.setPadding(0, SettingsUiKit.dp(上下文, 10), 0,
                SettingsUiKit.dp(上下文, 6));

        设备摘要 = SettingsUiKit.文本(上下文, "", 13f,
                SettingsUiKit.正文(上下文));
        设备摘要.setPadding(SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 6),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 8));
        addView(设备摘要);

        设备模式按钮 = SettingsUiKit.胶囊按钮(上下文, 设备模式文本);
        设备模式按钮.setOnClickListener(v -> {
            if (切换设备模式 != null) {
                切换设备模式.run();
            }
        });
        addView(设备模式按钮, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        设备控制开关 = SettingsUiKit.开关行(this, 上下文, "启用设备控制",
                false, true, null);

        ADB状态文本 = SettingsUiKit.文本(上下文, "", 12.5f,
                SettingsUiKit.正文(上下文));
        ADB状态文本.setPadding(SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 6),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 4));
        addView(ADB状态文本);

        MaterialButton 导出按钮 = SettingsUiKit.胶囊按钮(上下文,
                "导出运行日志");
        导出按钮.setOnClickListener(v -> {
            if (导出日志 != null) {
                导出日志.run();
            }
        });
        addView(导出按钮, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    public TextView 设备摘要文本() {
        return 设备摘要;
    }

    public MaterialButton 设备模式按钮() {
        return 设备模式按钮;
    }

    public MaterialSwitch 设备控制开关() {
        return 设备控制开关;
    }

    public TextView ADB状态文本() {
        return ADB状态文本;
    }
}
