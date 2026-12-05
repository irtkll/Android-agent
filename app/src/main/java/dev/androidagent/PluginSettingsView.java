package dev.androidagent;

import android.content.Context;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.google.android.material.button.MaterialButton;

/** 插件管理 section；只负责入口和摘要，启停协议仍在插件管理面板。 */
public final class PluginSettingsView extends LinearLayout {
    private final TextView 摘要;

    public PluginSettingsView(Context 上下文, Runnable 管理插件) {
        super(上下文);
        setOrientation(VERTICAL);
        TextView 标题 = SettingsUiKit.小节标题(this, 上下文, "插件");
        标题.setPadding(0, SettingsUiKit.dp(上下文, 14), 0,
                SettingsUiKit.dp(上下文, 6));
        摘要 = SettingsUiKit.文本(上下文, "插件开关立即生效，状态由宿主维护",
                13f, SettingsUiKit.正文(上下文));
        摘要.setPadding(SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 6),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 8));
        addView(摘要);
        MaterialButton 管理 = SettingsUiKit.按钮(上下文, "管理插件");
        管理.setOnClickListener(v -> {
            if (管理插件 != null) {
                管理插件.run();
            }
        });
        addView(管理);
    }

    public void 设置摘要(String 文本) {
        摘要.setText(文本 == null ? "" : 文本);
    }
}
