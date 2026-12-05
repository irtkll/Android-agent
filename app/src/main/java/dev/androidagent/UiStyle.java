package dev.androidagent;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.google.android.material.color.MaterialColors;

/**
 * 墨曜 · Jade 设计令牌与常用构件。
 * 颜色全部从 Material 主题解析，保证主题、对话框、菜单和自绘 View 同步。
 */
final class UiStyle {
    private UiStyle() {
    }

    static final float 圆角小组件 = 14f;
    static final float 圆角卡片 = 18f;
    static final float 圆角大卡片 = 22f;
    static final float 圆角面板 = 28f;

    static int dp(Context context, float value) {
        return (int) (value * context.getResources().getDisplayMetrics().density
                + 0.5f);
    }

    static int 色(Context context, int 属性, int 默认) {
        return MaterialColors.getColor(context, 属性, 默认);
    }

    static int 主色(Context context) {
        return 色(context, com.google.android.material.R.attr.colorPrimary,
                0xFF7BEAC5);
    }

    static int 亮面(Context context) {
        return 色(context,
                com.google.android.material.R.attr.colorSurfaceContainerHigh,
                0xFF181E26);
    }

    static int 表面(Context context) {
        return 色(context,
                com.google.android.material.R.attr.colorSurface, 0xFF0B0E12);
    }

    static int 正文(Context context) {
        return 色(context,
                com.google.android.material.R.attr.colorOnSurface, 0xFFEDF2F7);
    }

    static int 次要正文(Context context) {
        return 色(context,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                0xFF99A5B4);
    }

    static int 描边色(Context context) {
        return 色(context,
                com.google.android.material.R.attr.colorOutlineVariant,
                0xFF1E252E);
    }

    static int 错误色(Context context) {
        return 色(context,
                com.google.android.material.R.attr.colorError, 0xFFFFB0A8);
    }

    static int 透明度(int color, float alpha) {
        return Color.argb(Math.round(255f * Math.max(0f,
                Math.min(1f, alpha))), Color.red(color), Color.green(color),
                Color.blue(color));
    }

    static GradientDrawable 圆角(Context context, int 填充, float 半径) {
        GradientDrawable 背景 = new GradientDrawable();
        背景.setColor(填充);
        背景.setCornerRadius(半径 * context.getResources()
                .getDisplayMetrics().density);
        return 背景;
    }

    static GradientDrawable 描边圆角(Context context, int 填充,
                                 int 描边, float 半径, float 线宽) {
        GradientDrawable 背景 = 圆角(context, 填充, 半径);
        背景.setStroke(Math.max(1, dp(context, 线宽)), 描边);
        return 背景;
    }

    static GradientDrawable 顶部圆角(Context context, int 填充, float 半径) {
        GradientDrawable 背景 = new GradientDrawable();
        背景.setColor(填充);
        float 像素 = 半径 * context.getResources().getDisplayMetrics().density;
        背景.setCornerRadii(new float[]{像素, 像素, 像素, 像素, 0, 0, 0, 0});
        return 背景;
    }

    /** 左侧抽屉/侧边面板：只圆右侧两角。 */
    static GradientDrawable 右侧圆角(Context context, int 填充, float 半径) {
        GradientDrawable 背景 = new GradientDrawable();
        背景.setColor(填充);
        float 像素 = 半径 * context.getResources().getDisplayMetrics().density;
        背景.setCornerRadii(new float[]{0, 0, 像素, 像素, 像素, 像素, 0, 0});
        return 背景;
    }

    static Drawable 波纹(Context context) {
        TypedValue 值 = new TypedValue();
        if (context.getTheme().resolveAttribute(
                android.R.attr.selectableItemBackgroundBorderless, 值, true) &&
                值.resourceId != 0) {
            return context.getDrawable(值.resourceId);
        }
        return null;
    }

    static TextView 文本(Context context, CharSequence 内容, float 字号,
                        int 颜色) {
        TextView 视图 = new TextView(context);
        视图.setText(内容);
        视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 字号);
        视图.setTextColor(颜色);
        return 视图;
    }

    static TextView 中粗(Context context, CharSequence 内容, float 字号,
                        int 颜色) {
        TextView 视图 = 文本(context, 内容, 字号, 颜色);
        视图.setTypeface(Typeface.create("sans-serif-medium",
                Typeface.NORMAL));
        return 视图;
    }

    /** 全大写风格的小标签（中英混排时靠字距和字重拉开层级）。 */
    static TextView 标签(Context context, CharSequence 内容, int 颜色) {
        TextView 视图 = 文本(context, 内容, 11f, 颜色);
        视图.setTypeface(Typeface.create("sans-serif-medium",
                Typeface.NORMAL));
        视图.setLetterSpacing(0.08f);
        return 视图;
    }

    static ImageButton 图标按钮(Context context, int 图标, int 颜色,
                              String 描述) {
        ImageButton 按钮 = new ImageButton(context, null,
                android.R.attr.borderlessButtonStyle);
        按钮.setImageResource(图标);
        按钮.setImageTintList(ColorStateList.valueOf(颜色));
        按钮.setBackground(波纹(context));
        按钮.setContentDescription(描述);
        按钮.setPadding(dp(context, 9), dp(context, 9), dp(context, 9),
                dp(context, 9));
        return 按钮;
    }

    static View 分隔线(Context context) {
        View 线 = new View(context);
        线.setBackgroundColor(透明度(描边色(context), 0.7f));
        return 线;
    }

    static View 拖拽条(Context context) {
        View 条 = new View(context);
        条.setBackground(圆角(context,
                透明度(次要正文(context), 0.45f), 2f));
        FrameLayout 包裹 = new FrameLayout(context);
        FrameLayout.LayoutParams 参数 = new FrameLayout.LayoutParams(
                dp(context, 36), dp(context, 4), Gravity.CENTER_HORIZONTAL);
        参数.topMargin = dp(context, 10);
        参数.bottomMargin = dp(context, 2);
        包裹.addView(条, 参数);
        包裹.setLayoutParams(new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        return 包裹;
    }

    /** 统一底部面板：28dp 顶部圆角、surfaceContainer 底色、透明窗口。 */
    static void 样式面板(FrameLayout sheet, Context context) {
        if (sheet == null) {
            return;
        }
        sheet.setBackground(顶部圆角(context,
                色(context, com.google.android.material.R.attr
                        .colorSurfaceContainerLow, 0xFF0E1217), 圆角面板));
        sheet.setClipToOutline(true);
        sheet.setPadding(0, 0, 0, 0);
    }

    /** 整页底部面板：固定高度并展开，供会话/任务/轨迹/感知复用。 */
    static void 配置整页面板(
            com.google.android.material.bottomsheet.BottomSheetDialog dialog,
            Context context, float 高度比例) {
        配置整页面板(dialog, context, 高度比例, true);
    }

    /** 整页底部面板；可拖动为 false 时只允许点关闭/返回退出。 */
    static void 配置整页面板(
            com.google.android.material.bottomsheet.BottomSheetDialog dialog,
            Context context, float 高度比例, boolean 可拖动) {
        dialog.setOnShowListener(已显示 -> {
            FrameLayout sheet = dialog.findViewById(
                    com.google.android.material.R.id.design_bottom_sheet);
            if (sheet == null) {
                return;
            }
            ViewGroup.LayoutParams 参数 = sheet.getLayoutParams();
            参数.height = (int) (context.getResources()
                    .getDisplayMetrics().heightPixels * 高度比例);
            sheet.setLayoutParams(参数);
            样式面板(sheet, context);
            View 父 = (View) sheet.getParent();
            if (父 != null) {
                父.setBackgroundColor(Color.TRANSPARENT);
            }
            com.google.android.material.bottomsheet.BottomSheetBehavior<
                    FrameLayout> 行为 =
                    com.google.android.material.bottomsheet
                            .BottomSheetBehavior.from(sheet);
            行为.setHideable(true);
            行为.setDraggable(可拖动);
            行为.setSkipCollapsed(true);
            行为.setState(com.google.android.material.bottomsheet
                    .BottomSheetBehavior.STATE_EXPANDED);
        });
        if (dialog.getWindow() != null) {
            dialog.getWindow().setDimAmount(0.6f);
        }
    }

    static void 入场动画(View view, float 起始位移Dp) {
        if (view == null) {
            return;
        }
        float 位移 = dp(view.getContext(), 起始位移Dp);
        view.setAlpha(0f);
        view.setTranslationY(位移);
        view.animate().alpha(1f).translationY(0f).setDuration(280)
                .setInterpolator(new android.view.animation
                        .DecelerateInterpolator(1.4f)).start();
    }

    /** 面板统一头部：大标题、说明和右上角关闭按钮。 */
    static LinearLayout 面板头部(Context context, String 标题, String 说明,
                              Runnable 关闭) {
        LinearLayout 列 = new LinearLayout(context);
        列.setOrientation(LinearLayout.VERTICAL);
        列.setPadding(dp(context, 20), dp(context, 10), dp(context, 12),
                dp(context, 6));

        LinearLayout 行 = new LinearLayout(context);
        行.setOrientation(LinearLayout.HORIZONTAL);
        行.setGravity(Gravity.CENTER_VERTICAL);
        TextView 标题视图 = 中粗(context, 标题, 19f, 正文(context));
        行.addView(标题视图, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (关闭 != null) {
            ImageButton 按钮 = 图标按钮(context, R.drawable.ic_close,
                    次要正文(context), "关闭");
            行.addView(按钮, new LinearLayout.LayoutParams(dp(context, 36),
                    dp(context, 36)));
        }
        列.addView(行);

        if (说明 != null && !说明.isEmpty()) {
            TextView 说明视图 = 文本(context, 说明, 12f, 次要正文(context));
            说明视图.setLineSpacing(dp(context, 2), 1f);
            LinearLayout.LayoutParams 参数 = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            参数.topMargin = dp(context, 2);
            列.addView(说明视图, 参数);
        }
        return 列;
    }

    static int 混合颜色(int 底, int 上, float 比例) {
        float 反 = 1f - 比例;
        return Color.rgb(
                Math.round(Color.red(底) * 反 + Color.red(上) * 比例),
                Math.round(Color.green(底) * 反 + Color.green(上) * 比例),
                Math.round(Color.blue(底) * 反 + Color.blue(上) * 比例));
    }
}
