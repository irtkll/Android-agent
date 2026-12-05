package dev.androidagent;

import android.content.Context;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.google.android.material.button.MaterialButton;
import com.google.android.material.materialswitch.MaterialSwitch;

/**
 * 设备感知 section 的布局。
 *
 * 只负责标题、说明、类别开关和操作按钮的摆放；采集策略、权限申请、
 * ADB 自授权等业务仍由 NativeSettingsActivity 决定，通过构造参数回调和
 * 暴露的控件引用进入 Activity。
 */
public final class SenseSettingsView extends LinearLayout {
    private final MaterialSwitch 总开关;
    private final TextView 摘要;
    private final MaterialButton 查看按钮;
    private final LinearLayout 高级区域;
    private final String[] 类别键;
    private final boolean[] 类别默认;
    private final MaterialSwitch[] 类别开关;

    public SenseSettingsView(Context 上下文, String[] 类别键,
                             String[] 类别名称, boolean[] 类别默认,
                             Runnable 查看感知,
                             Runnable 后台运行设置, Runnable 刷新状态) {
        super(上下文);
        setOrientation(VERTICAL);
        this.类别键 = 类别键;
        this.类别默认 = 类别默认;

        TextView 标题 = SettingsUiKit.小节标题(this, 上下文, "设备感知");
        标题.setPadding(0, SettingsUiKit.dp(上下文, 10), 0,
                SettingsUiKit.dp(上下文, 6));

        总开关 = new MaterialSwitch(上下文);
        总开关.setText("启用设备感知");
        总开关.setPadding(SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 2),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 2));
        总开关.setEnabled(false);
        addView(总开关, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView 感知条件 = SettingsUiKit.说明(this, 上下文,
                "总开关只启停采集，不改变 device.sense 插件生命周期。"
                        + "触摸/按键/鼠标走 ADB getevent，屏幕/视觉走 ADB 截图哈希；"
                        + "输入法文本/界面窗口的被动事件需要无障碍，通知需要通知使用权；"
                        + "这些权限只用于被动感知，device_* 控制仍走 ADB，不需要无障碍。"
                        + "传感器/摄像头/声音不依赖这些。"
                        + "依赖未满足的类别仍可点击，会直接打开对应系统设置。");

        TextView 类别标题 = SettingsUiKit.文本(上下文, "感知类别", 12f,
                SettingsUiKit.次要(上下文));
        类别标题.setPadding(SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 8),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 2));
        addView(类别标题);

        类别开关 = new MaterialSwitch[类别键.length];
        for (int 索引 = 0; 索引 < 类别键.length; 索引++) {
            MaterialSwitch 开关 = SettingsUiKit.开关行(this, 上下文,
                    类别名称[索引],
                    AgentRuntimeHost.senseCategory(上下文, 类别键[索引],
                            类别默认[索引]),
                    AgentRuntimeHost.senseEnabled(上下文), null);
            类别开关[索引] = 开关;
        }

        摘要 = SettingsUiKit.文本(上下文, "感知状态：检测中…", 13f,
                SettingsUiKit.正文(上下文));
        摘要.setLineSpacing(SettingsUiKit.dp(上下文, 3), 1f);
        摘要.setPadding(SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 6),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 8));
        addView(摘要);

        查看按钮 = SettingsUiKit.胶囊按钮(上下文, "查看感知");
        查看按钮.setOnClickListener(v -> {
            if (查看感知 != null) {
                查看感知.run();
            }
        });
        LinearLayout 高级区域视图 = new LinearLayout(上下文);
        高级区域视图.setOrientation(VERTICAL);
        高级区域视图.setVisibility(View.GONE);
        高级区域 = 高级区域视图;
        MaterialButton 高级按钮 = SettingsUiKit.胶囊按钮(上下文,
                "高级设备设置");
        高级按钮.setOnClickListener(v -> {
            boolean 显示 = 高级区域.getVisibility() != View.VISIBLE;
            高级区域.setVisibility(显示 ? View.VISIBLE : View.GONE);
            高级按钮.setText(显示 ? "收起高级设置" : "高级设备设置");
        });
        SettingsUiKit.操作行(this, 上下文, 查看按钮, 高级按钮);

        MaterialButton 后台运行按钮 = SettingsUiKit.胶囊按钮(上下文,
                "后台运行设置（耗电管理）");
        后台运行按钮.setOnClickListener(v -> {
            if (后台运行设置 != null) {
                后台运行设置.run();
            }
        });
        MaterialButton 刷新按钮 = SettingsUiKit.胶囊按钮(上下文, "刷新状态");
        刷新按钮.setOnClickListener(v -> {
            if (刷新状态 != null) {
                刷新状态.run();
            }
        });
        SettingsUiKit.操作行(this, 上下文, 后台运行按钮, 刷新按钮);

        addView(高级区域);

        TextView 提示 = SettingsUiKit.文本(上下文,
                "设备控制是应用选择的后端（ADB/Root），"
                        + "不是 Android 运行时权限；设置页不直接申请权限，"
                        + "统一走 device.access 插件。",
                12f, SettingsUiKit.次要(上下文));
        提示.setPadding(SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 6));
        addView(提示);
    }

    public MaterialSwitch 总开关() {
        return 总开关;
    }

    public MaterialSwitch[] 类别开关() {
        return 类别开关;
    }

    public String[] 类别键() {
        return 类别键;
    }

    public boolean[] 类别默认() {
        return 类别默认;
    }

    public TextView 摘要文本() {
        return 摘要;
    }

    public MaterialButton 查看感知按钮() {
        return 查看按钮;
    }

    public LinearLayout 高级区域() {
        return 高级区域;
    }
}
