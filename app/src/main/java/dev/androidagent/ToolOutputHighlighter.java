package dev.androidagent;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;

import com.google.android.material.color.MaterialColors;

import java.util.Locale;

/** 把 shell 的 status/exit_code/stdout/stderr 元信息与真正输出区分开。 */
public final class ToolOutputHighlighter {
    private static final int 成功色 = 0xFF7EE7A8;
    private static final int 警告色 = 0xFFF4C77B;
    private static final int 错误输出色 = 0xFFFF9E97;

    private ToolOutputHighlighter() {
    }

    public static CharSequence 高亮(Context context, String 文本) {
        String 内容 = 文本 == null ? "" : 文本;
        SpannableStringBuilder 结果 = new SpannableStringBuilder(内容);
        int 主色 = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorPrimary, Color.WHITE);
        int 错误色 = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorError, Color.RED);
        int 弱色 = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY);

        int 位置 = 0;
        int 段 = 0;
        while (位置 < 内容.length()) {
            int 换行 = 内容.indexOf('\n', 位置);
            int 行尾 = 换行 < 0 ? 内容.length() : 换行;
            String 行 = 内容.substring(位置, 行尾);
            String 去尾 = 行.endsWith("\r")
                    ? 行.substring(0, 行.length() - 1) : 行;
            String 小写 = 去尾.toLowerCase(Locale.US);
            if (小写.startsWith("status:")) {
                样式键值(结果, 位置, 行尾, 行, 主色, 弱色);
                样式值(结果, 位置, 行尾, 行,
                        小写.contains("ok") ? 成功色 :
                                (小写.contains("timeout") ? 警告色 : 错误色));
                段 = 0;
            } else if (小写.startsWith("exit_code:")) {
                样式键值(结果, 位置, 行尾, 行, 弱色, 弱色);
                String 值 = 值部分(行);
                int 退出码 = 0;
                try {
                    退出码 = Integer.parseInt(值.trim());
                } catch (NumberFormatException ignored) {
                }
                样式值(结果, 位置, 行尾, 行,
                        退出码 == 0 ? 成功色 : 错误色);
                段 = 0;
            } else if (小写.equals("stdout:") || 小写.startsWith("stdout:")) {
                样式整行(结果, 位置, 行尾, 主色, true);
                段 = 1;
            } else if (小写.equals("stderr:") || 小写.startsWith("stderr:")) {
                样式整行(结果, 位置, 行尾, 错误色, true);
                段 = 2;
            } else if (去尾.startsWith("[") && 去尾.endsWith("]")) {
                样式整行(结果, 位置, 行尾, 警告色, false);
            } else if (去尾.trim().equals("(empty)")) {
                样式整行(结果, 位置, 行尾, 弱色, false);
                结果.setSpan(new StyleSpan(Typeface.ITALIC), 位置, 行尾,
                        Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            } else if (段 == 2 && !去尾.isEmpty()) {
                结果.setSpan(new ForegroundColorSpan(错误输出色),
                        位置, 行尾, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            }
            if (换行 < 0) {
                break;
            }
            位置 = 换行 + 1;
        }
        return 结果;
    }

    private static void 样式键值(SpannableStringBuilder 结果, int 行首,
                                  int 行尾, String 行, int 键色, int 分隔色) {
        int 冒号 = 行.indexOf(':');
        if (冒号 < 0) {
            return;
        }
        结果.setSpan(new ForegroundColorSpan(键色), 行首, 行首 + 冒号,
                Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        结果.setSpan(new StyleSpan(Typeface.BOLD), 行首, 行首 + 冒号,
                Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        结果.setSpan(new ForegroundColorSpan(分隔色), 行首 + 冒号,
                行首 + 冒号 + 1, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    }

    private static void 样式值(SpannableStringBuilder 结果, int 行首,
                               int 行尾, String 行, int 颜色) {
        int 冒号 = 行.indexOf(':');
        if (冒号 < 0) {
            return;
        }
        int 值起 = 冒号 + 1;
        while (值起 < 行.length() && 行.charAt(值起) == ' ') {
            值起++;
        }
        结果.setSpan(new ForegroundColorSpan(颜色), 行首 + 值起, 行尾,
                Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    }

    private static void 样式整行(SpannableStringBuilder 结果, int 行首,
                                int 行尾, int 颜色, boolean 粗体) {
        结果.setSpan(new ForegroundColorSpan(颜色), 行首, 行尾,
                Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        if (粗体) {
            结果.setSpan(new StyleSpan(Typeface.BOLD), 行首, 行尾,
                    Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
    }

    private static String 值部分(String 行) {
        int 冒号 = 行.indexOf(':');
        return 冒号 < 0 ? "" : 行.substring(冒号 + 1);
    }
}
