package dev.androidagent;

import android.graphics.Color;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import com.google.android.material.button.MaterialButton;
import com.google.android.material.card.MaterialCardView;

/** 会话/检查点列表面板的纯 View 构建器。 */
final class SessionPanelViews {
    private SessionPanelViews() {
    }

    /** 抽屉里的滚动列表；标题和底部“新建会话”固定在抽屉里。 */
    static LinearLayout 创建历史列表(NativeAgentActivity activity) {
        LinearLayout 内容 = new LinearLayout(activity);
        内容.setOrientation(LinearLayout.VERTICAL);
        内容.setPadding(0, 0, 0, activity.dp(12));
        内容.setBackgroundColor(Color.TRANSPARENT);
        return 内容;
    }

    static ScrollView 滚动包裹(NativeAgentActivity activity,
                             LinearLayout 内容) {
        ScrollView 滚动 = new ScrollView(activity);
        滚动.setFillViewport(false);
        滚动.setBackgroundColor(Color.TRANSPARENT);
        滚动.addView(内容, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        return 滚动;
    }

    static TextView 空列表提示(NativeAgentActivity activity, String 文本) {
        TextView 视图 = UiStyle.文本(activity, 文本, 13.5f,
                UiStyle.次要正文(activity));
        视图.setGravity(Gravity.CENTER);
        视图.setPadding(activity.dp(24), activity.dp(32),
                activity.dp(24), activity.dp(32));
        return 视图;
    }

    /** 面板中的一行：圆角卡片 + 标题/说明，整行可点。 */
    static void 添加历史行(NativeAgentActivity activity, LinearLayout 内容,
                          UiModels.历史项 项, String 动作, Runnable 回调) {
        MaterialCardView 卡片 = new MaterialCardView(activity);
        卡片.setRadius(activity.dp(16));
        卡片.setCardElevation(0);
        卡片.setStrokeWidth(0);
        卡片.setCardBackgroundColor(UiStyle.色(activity,
                com.google.android.material.R.attr.colorSurfaceContainer,
                0xFF12171D));
        卡片.setUseCompatPadding(false);
        卡片.setClickable(true);
        卡片.setFocusable(true);
        卡片.setRippleColor(android.content.res.ColorStateList.valueOf(
                0x1FFFFFFF));

        LinearLayout 行 = new LinearLayout(activity);
        行.setOrientation(LinearLayout.HORIZONTAL);
        行.setGravity(Gravity.CENTER_VERTICAL);
        行.setPadding(activity.dp(14), activity.dp(10),
                activity.dp(12), activity.dp(10));
        卡片.addView(行);

        LinearLayout 文本区 = new LinearLayout(activity);
        文本区.setOrientation(LinearLayout.VERTICAL);
        TextView 标题 = UiStyle.中粗(activity, 项.标题(), 14f,
                UiStyle.正文(activity));
        标题.setSingleLine(true);
        文本区.addView(标题);
        TextView 详情 = UiStyle.文本(activity, 项.详情(), 11.5f,
                UiStyle.次要正文(activity));
        详情.setPadding(0, activity.dp(3), 0, 0);
        文本区.addView(详情);
        行.addView(文本区, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView 箭头 = UiStyle.文本(activity, "›", 14f,
                UiStyle.次要正文(activity));
        LinearLayout.LayoutParams 箭头参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        箭头参数.setMarginStart(activity.dp(8));
        行.addView(箭头, 箭头参数);
        卡片.setContentDescription(动作 + " " + 项.标题());
        卡片.setOnClickListener(v -> 回调.run());

        LinearLayout.LayoutParams 参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        参数.setMargins(activity.dp(12), activity.dp(3),
                activity.dp(12), activity.dp(3));
        内容.addView(卡片, 参数);
    }

    static MaterialButton 面板按钮(NativeAgentActivity activity, String 文本) {
        MaterialButton 按钮 = new MaterialButton(activity);
        按钮.setText(文本);
        按钮.setAllCaps(false);
        按钮.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        按钮.setMinWidth(0);
        按钮.setMinimumWidth(0);
        按钮.setMinHeight(0);
        按钮.setMinimumHeight(0);
        按钮.setInsetTop(0);
        按钮.setInsetBottom(0);
        按钮.setPadding(activity.dp(14), 0, activity.dp(14), 0);
        按钮.setCornerRadius(activity.dp(99));
        按钮.setTextColor(UiStyle.主色(activity));
        按钮.setBackgroundTintList(android.content.res.ColorStateList.valueOf(
                UiStyle.色(activity, com.google.android.material.R.attr
                        .colorSurfaceContainerHighest, 0xFF1F262F)));
        按钮.setStrokeWidth(0);
        return 按钮;
    }

    static void 添加面板底部(NativeAgentActivity activity, LinearLayout 内容,
                            String 文本, Runnable 回调) {
        boolean 主动作 = 文本.contains("新建") || 文本.contains("继续");
        MaterialButton 按钮 = new MaterialButton(activity);
        按钮.setText(文本);
        按钮.setAllCaps(false);
        按钮.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        按钮.setCornerRadius(activity.dp(16));
        按钮.setInsetTop(0);
        按钮.setInsetBottom(0);
        按钮.setStrokeWidth(0);
        if (主动作) {
            按钮.setTextColor(UiStyle.色(activity,
                    com.google.android.material.R.attr.colorOnPrimary,
                    0xFF032019));
            按钮.setBackgroundTintList(
                    android.content.res.ColorStateList.valueOf(
                            UiStyle.主色(activity)));
        } else {
            按钮.setTextColor(UiStyle.次要正文(activity));
            按钮.setBackgroundTintList(
                    android.content.res.ColorStateList.valueOf(
                            Color.TRANSPARENT));
        }
        按钮.setOnClickListener(v -> 回调.run());
        LinearLayout.LayoutParams 参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, activity.dp(46));
        参数.setMargins(activity.dp(16), activity.dp(6),
                activity.dp(16), 0);
        内容.addView(按钮, 参数);
    }
}
