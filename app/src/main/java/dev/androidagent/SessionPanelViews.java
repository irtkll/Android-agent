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
import com.google.android.material.color.MaterialColors;

/** 会话/检查点列表面板的纯 View 构建器。 */
final class SessionPanelViews {
    private SessionPanelViews() {
    }

    static LinearLayout 创建历史面板(NativeAgentActivity activity, String 标题,
                                  String 说明) {
        LinearLayout 内容 = new LinearLayout(activity);
        内容.setOrientation(LinearLayout.VERTICAL);
        内容.setPadding(activity.dp(22), activity.dp(18),
                activity.dp(22), activity.dp(48));
        内容.setBackgroundColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorSurfaceContainerHigh,
                Color.DKGRAY));
        TextView 标题视图 = new TextView(activity);
        标题视图.setText(标题);
        标题视图.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurface,
                Color.WHITE));
        标题视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        标题视图.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        内容.addView(标题视图);
        TextView 说明视图 = new TextView(activity);
        说明视图.setText(说明);
        说明视图.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY));
        说明视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        说明视图.setPadding(0, activity.dp(6), 0, activity.dp(10));
        内容.addView(说明视图);
        return 内容;
    }

    static ScrollView 滚动包裹(NativeAgentActivity activity,
                             LinearLayout 内容) {
        ScrollView 滚动 = new ScrollView(activity);
        滚动.setFillViewport(false);
        滚动.setBackgroundColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorSurfaceContainerHigh,
                Color.DKGRAY));
        滚动.addView(内容, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        return 滚动;
    }

    static TextView 空列表提示(NativeAgentActivity activity, String 文本) {
        TextView 视图 = new TextView(activity);
        视图.setText(文本);
        视图.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY));
        视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        视图.setPadding(activity.dp(4), activity.dp(20),
                activity.dp(4), activity.dp(20));
        return 视图;
    }

    static void 添加历史行(NativeAgentActivity activity, LinearLayout 内容,
                          UiModels.历史项 项, String 动作, Runnable 回调) {
        LinearLayout 行 = new LinearLayout(activity);
        行.setOrientation(LinearLayout.HORIZONTAL);
        行.setGravity(Gravity.CENTER_VERTICAL);
        行.setPadding(activity.dp(18), activity.dp(10),
                activity.dp(4), activity.dp(10));
        LinearLayout 文本区 = new LinearLayout(activity);
        文本区.setOrientation(LinearLayout.VERTICAL);
        TextView 标题 = new TextView(activity);
        标题.setText(项.标题());
        标题.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurface,
                Color.WHITE));
        标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        文本区.addView(标题);
        TextView 详情 = new TextView(activity);
        详情.setText(项.详情());
        详情.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY));
        详情.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        详情.setPadding(0, activity.dp(3), 0, 0);
        文本区.addView(详情);
        行.addView(文本区, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        MaterialButton 按钮 = 面板按钮(activity, 动作);
        按钮.setOnClickListener(v -> 回调.run());
        行.addView(按钮, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, activity.dp(40)));
        内容.addView(行);
        View 分隔线 = new View(activity);
        分隔线.setBackgroundColor(0x1FFFFFFF);
        内容.addView(分隔线, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, activity.dp(1)));
    }

    static MaterialButton 面板按钮(NativeAgentActivity activity, String 文本) {
        MaterialButton 按钮 = new MaterialButton(activity, null,
                android.R.attr.borderlessButtonStyle);
        按钮.setText(文本);
        按钮.setAllCaps(false);
        按钮.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        按钮.setMinWidth(0);
        按钮.setMinimumWidth(0);
        按钮.setInsetTop(0);
        按钮.setInsetBottom(0);
        按钮.setPadding(activity.dp(10), 0, activity.dp(10), 0);
        按钮.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorPrimary, Color.WHITE));
        return 按钮;
    }

    static void 添加面板底部(NativeAgentActivity activity, LinearLayout 内容,
                            String 文本, Runnable 回调) {
        MaterialButton 按钮 = 面板按钮(activity, 文本);
        按钮.setOnClickListener(v -> 回调.run());
        LinearLayout.LayoutParams 参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, activity.dp(44));
        参数.topMargin = activity.dp(10);
        内容.addView(按钮, 参数);
    }
}
