package dev.androidagent;

import android.content.Context;
import android.view.ViewGroup;
import android.widget.LinearLayout;

import com.google.android.material.card.MaterialCardView;

/**
 * 设置页的显式分组卡片。
 *
 * 由组合根把每个业务 section 明确放进一张卡片，替代过去按 child 类型和
 * 顺序猜测分组的“统一设置卡片”。内容容器只负责排版，不解释业务。
 */
public final class SettingsSectionCardView extends MaterialCardView {
    private final LinearLayout 内容;

    public SettingsSectionCardView(Context 上下文) {
        super(上下文);
        setRadius(SettingsUiKit.dp(上下文, 20));
        setCardElevation(0);
        setStrokeWidth(0);
        setUseCompatPadding(false);
        setCardBackgroundColor(UiStyle.色(上下文,
                com.google.android.material.R.attr.colorSurfaceContainer,
                0xFF12171D));
        int 横向 = SettingsUiKit.dp(上下文, 16);
        内容 = new LinearLayout(上下文);
        内容.setOrientation(LinearLayout.VERTICAL);
        内容.setPadding(横向, SettingsUiKit.dp(上下文, 8), 横向,
                SettingsUiKit.dp(上下文, 12));
        addView(内容, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    public LinearLayout 内容() {
        return 内容;
    }

    /** 加入滚动内容区，并保留 section 之间的统一间距。 */
    public void 添加到(LinearLayout 父) {
        父.addView(this, SettingsUiKit.卡片间距(父.getContext()));
    }
}
