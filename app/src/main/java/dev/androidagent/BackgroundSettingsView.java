package dev.androidagent;

import android.content.Context;
import android.graphics.Typeface;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.google.android.material.button.MaterialButton;
import com.google.android.material.materialswitch.MaterialSwitch;

/** 后台运行 section 的布局：状态、开关、电池豁免和模式选择。 */
public final class BackgroundSettingsView extends LinearLayout {
    private final TextView 状态文本;
    private final MaterialSwitch 开关;
    private final TextView 摘要文本;
    private final MaterialButton 电池豁免按钮;
    private final MaterialButton 模式按钮;
    private final MaterialButton 系统后台按钮;

    public BackgroundSettingsView(Context 上下文, boolean root模式,
                                  String 模式文本, Runnable 切换模式,
                                  Runnable 请求电池豁免,
                                  Runnable 打开系统后台设置) {
        super(上下文);
        setOrientation(VERTICAL);

        TextView 标题 = SettingsUiKit.小节标题(this, 上下文,
                "后台运行（应用内开关）");
        标题.setPadding(0, SettingsUiKit.dp(上下文, 10), 0,
                SettingsUiKit.dp(上下文, 6));

        状态文本 = SettingsUiKit.文本(上下文, "后台运行：检测中…", 15f,
                SettingsUiKit.正文(上下文));
        状态文本.setTypeface(Typeface.DEFAULT_BOLD);
        状态文本.setPadding(SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 4));
        addView(状态文本);

        开关 = SettingsUiKit.开关行(this, 上下文,
                root模式
                        ? "Root 模式：宿主常驻，无需前台服务"
                        : "开启后台运行",
                false, !root模式, null);

        摘要文本 = SettingsUiKit.文本(上下文, "", 13f,
                SettingsUiKit.正文(上下文));
        摘要文本.setPadding(SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 6),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 8));
        addView(摘要文本);

        电池豁免按钮 = SettingsUiKit.胶囊按钮(上下文,
                "申请电池优化豁免");
        电池豁免按钮.setVisibility(View.GONE);
        电池豁免按钮.setOnClickListener(v -> {
            if (请求电池豁免 != null) {
                请求电池豁免.run();
            }
        });
        addView(电池豁免按钮, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        MaterialButton 系统后台按钮 = SettingsUiKit.胶囊按钮(上下文,
                "打开系统后台设置（应用详情 → 耗电管理）");
        this.系统后台按钮 = 系统后台按钮;
        系统后台按钮.setOnClickListener(v -> {
            if (打开系统后台设置 != null) {
                打开系统后台设置.run();
            }
        });
        addView(系统后台按钮, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        模式按钮 = SettingsUiKit.胶囊按钮(上下文, 模式文本);
        模式按钮.setOnClickListener(v -> {
            if (切换模式 != null) {
                切换模式.run();
            }
        });
        addView(模式按钮, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    public TextView 状态文本() {
        return 状态文本;
    }

    public MaterialSwitch 开关() {
        return 开关;
    }

    public TextView 摘要文本() {
        return 摘要文本;
    }

    public MaterialButton 电池豁免按钮() {
        return 电池豁免按钮;
    }

    public MaterialButton 模式按钮() {
        return 模式按钮;
    }

    public MaterialButton 系统后台按钮() {
        return 系统后台按钮;
    }
}
