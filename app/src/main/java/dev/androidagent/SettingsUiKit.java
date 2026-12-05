package dev.androidagent;

import android.content.Context;
import android.util.TypedValue;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.google.android.material.button.MaterialButton;
import com.google.android.material.card.MaterialCardView;
import com.google.android.material.materialswitch.MaterialSwitch;

/**
 * 设置页共用的轻量 UI 原语。
 *
 * 这里只放真正重复的布局/样式构造，不承载业务逻辑；各 Section 和
 * 声明式渲染器复用它，避免每个页面各写一套卡片、输入框和按钮。
 */
public final class SettingsUiKit {
    private SettingsUiKit() {
    }

    public static int dp(Context 上下文, int 值) {
        return UiStyle.dp(上下文, 值);
    }

    public static int 正文(Context 上下文) {
        return UiStyle.正文(上下文);
    }

    public static int 次要(Context 上下文) {
        return UiStyle.次要正文(上下文);
    }

    public static TextView 文本(Context 上下文, String 文本, float 字号,
                                int 颜色) {
        return UiStyle.文本(上下文, 文本, 字号, 颜色);
    }

    /** section 小标题，样式由 XML 单一维护。 */
    public static TextView 小节标题(LinearLayout 父, Context 上下文,
                                    String 文本) {
        TextView 标题 = (TextView) LayoutInflater.from(上下文)
                .inflate(R.layout.settings_section_header, 父, false);
        标题.setText(文本);
        父.addView(标题);
        return 标题;
    }

    /** section 说明文字，统一字号、行距和四周留白。 */
    public static TextView 说明(LinearLayout 父, Context 上下文,
                                String 文本) {
        TextView 说明 = (TextView) LayoutInflater.from(上下文)
                .inflate(R.layout.settings_note, 父, false);
        说明.setText(文本);
        父.addView(说明);
        return 说明;
    }

    /** 横向操作行；按钮的换行由调用方决定，行本身只负责对齐。 */
    public static LinearLayout 操作行(LinearLayout 父, Context 上下文,
                                     View... 按钮) {
        LinearLayout 行 = (LinearLayout) LayoutInflater.from(上下文)
                .inflate(R.layout.settings_action_row, 父, false);
        for (View 子 : 按钮) {
            if (子 != null) {
                行.addView(子);
            }
        }
        父.addView(行);
        return 行;
    }

    /** 卡片之间的统一外边距，返回新的 LayoutParams。 */
    public static LinearLayout.LayoutParams 卡片间距(Context 上下文) {
        LinearLayout.LayoutParams 参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        参数.bottomMargin = dp(上下文, 14);
        return 参数;
    }

    public static MaterialButton 按钮(Context 上下文, String 文本) {
        MaterialButton 按钮 = new MaterialButton(上下文);
        按钮.setText(文本);
        按钮.setAllCaps(false);
        按钮.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        按钮.setTextColor(正文(上下文));
        按钮.setBackgroundTintList(
                android.content.res.ColorStateList.valueOf(
                        UiStyle.色(上下文,
                                com.google.android.material.R.attr
                                        .colorSurfaceContainerHighest,
                                0xFF1F262F)));
        按钮.setCornerRadius(dp(上下文, 99));
        按钮.setInsetTop(0);
        按钮.setInsetBottom(0);
        按钮.setMinHeight(0);
        按钮.setMinimumHeight(0);
        按钮.setPadding(dp(上下文, 12), 0, dp(上下文, 12), 0);
        按钮.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(上下文, 36)));
        return 按钮;
    }

    /** 设置卡片里的胶囊形操作按钮，用于各 section 的操作行。 */
    public static MaterialButton 胶囊按钮(Context 上下文, String 文本) {
        MaterialButton 按钮 = new MaterialButton(上下文);
        按钮.setText(文本);
        按钮.setAllCaps(false);
        按钮.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        按钮.setTextColor(正文(上下文));
        按钮.setCornerRadius(dp(上下文, 99));
        按钮.setBackgroundTintList(
                android.content.res.ColorStateList.valueOf(
                        UiStyle.色(上下文,
                                com.google.android.material.R.attr
                                        .colorSurfaceContainerHighest,
                                0xFF1F262F)));
        按钮.setStrokeWidth(0);
        按钮.setInsetTop(0);
        按钮.setInsetBottom(0);
        按钮.setMinHeight(0);
        按钮.setMinimumHeight(0);
        按钮.setPadding(dp(上下文, 14), 0, dp(上下文, 14), 0);
        LinearLayout.LayoutParams 参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(上下文, 38));
        参数.setMarginEnd(dp(上下文, 8));
        按钮.setLayoutParams(参数);
        return 按钮;
    }

    public static EditText 字段(LinearLayout 父, Context 上下文,
                                String 标签, String 提示, String 值,
                                boolean 密码, boolean 多行) {
        return 字段(父, 上下文, 标签, 提示, 值, 密码, 多行, 13f);
    }

    /** 统一的“标签 + 输入卡片”行；编辑器的字号/单行/密码由参数决定。 */
    public static EditText 字段(LinearLayout 父, Context 上下文,
                                String 标签, String 提示, String 值,
                                boolean 密码, boolean 多行, float 字号) {
        View 行 = LayoutInflater.from(上下文)
                .inflate(R.layout.settings_field_row, 父, false);
        TextView 标签视图 = 行.findViewById(R.id.field_label);
        标签视图.setText(标签);
        EditText 输入 = 行.findViewById(R.id.field_input);
        输入.setHint(提示);
        输入.setText(值 == null ? "" : 值);
        输入.setTextSize(TypedValue.COMPLEX_UNIT_SP, 字号);
        输入.setSingleLine(!多行);
        输入.setHintTextColor(UiStyle.透明度(次要(上下文), 0.7f));
        if (密码) {
            输入.setInputType(android.text.InputType.TYPE_CLASS_TEXT |
                    android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD);
        }
        View 卡片 = 行.findViewById(R.id.field_card);
        卡片.setClickable(true);
        卡片.setFocusable(true);
        if (卡片 instanceof MaterialCardView) {
            ((MaterialCardView) 卡片).setRippleColor(
                    android.content.res.ColorStateList.valueOf(0x33FFFFFF));
        }
        卡片.setOnClickListener(v -> {
            输入.requestFocus();
            输入.setSelection(输入.getText().length());
        });
        父.addView(行);
        return 输入;
    }

    /** 用 XML 行布局创建开关，避免每个 section 重复设置 padding/高度。 */
    public static MaterialSwitch 开关行(LinearLayout 父, Context 上下文,
                                        String 文本, boolean 选中,
                                        boolean 可用,
                                        android.widget.CompoundButton
                                                .OnCheckedChangeListener 监听) {
        MaterialSwitch 开关 = (MaterialSwitch) LayoutInflater.from(上下文)
                .inflate(R.layout.settings_switch_row, 父, false);
        开关.setText(文本);
        开关.setChecked(选中);
        开关.setEnabled(可用);
        开关.setOnCheckedChangeListener(监听);
        父.addView(开关);
        return 开关;
    }
}
