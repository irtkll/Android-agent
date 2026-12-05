package dev.androidagent;

import android.content.Context;
import android.widget.LinearLayout;
import android.widget.TextView;

/** 工作区环境 section；只负责展示当前工作区，不承载切换逻辑。 */
public final class WorkspaceSettingsView extends LinearLayout {
    private final TextView 路径;

    public WorkspaceSettingsView(Context 上下文) {
        super(上下文);
        setOrientation(VERTICAL);
        TextView 标题 = SettingsUiKit.小节标题(this, 上下文, "环境");
        标题.setPadding(0, SettingsUiKit.dp(上下文, 14), 0,
                SettingsUiKit.dp(上下文, 6));
        路径 = SettingsUiKit.文本(上下文, "", 13f,
                SettingsUiKit.正文(上下文));
        路径.setPadding(SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 6),
                SettingsUiKit.dp(上下文, 4),
                SettingsUiKit.dp(上下文, 10));
        addView(路径);
    }

    public void 设置工作区(String 工作区) {
        路径.setText(工作区 == null ? "" : 工作区);
    }
}
