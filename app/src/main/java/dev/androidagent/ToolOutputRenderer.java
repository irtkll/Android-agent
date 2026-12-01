package dev.androidagent;

import android.content.Context;
import android.graphics.Color;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;

import com.google.android.material.color.MaterialColors;

/** 工具输出渲染：shell 元信息高亮；文件工具里的 unified diff 走和“本轮修改”相同的解析。 */
public final class ToolOutputRenderer {
    private ToolOutputRenderer() {
    }

    public static CharSequence 渲染(Context context, String 文本) {
        String 内容 = 文本 == null ? "" : 文本;
        int 差异起点 = 查找统一差异(内容);
        if (差异起点 < 0) {
            return ToolOutputHighlighter.高亮(context, 内容);
        }
        SpannableStringBuilder 结果 = new SpannableStringBuilder();
        if (差异起点 > 0) {
            int 前缀起点 = 结果.length();
            结果.append(内容, 0, 差异起点);
            int 弱色 = MaterialColors.getColor(context,
                    com.google.android.material.R.attr.colorOnSurfaceVariant,
                    Color.LTGRAY);
            结果.setSpan(new ForegroundColorSpan(弱色), 前缀起点,
                    结果.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        int 内容起点 = 结果.length();
        Message 差异 = Message.diff("", 内容.substring(差异起点), false, false);
        结果.append(差异.content);
        DiffHighlighter.应用(结果, 内容起点, 结果.length(),
                差异.差异高亮, 内容起点);
        return 结果;
    }

    private static int 查找统一差异(String 文本) {
        int 位置 = 0;
        while (位置 < 文本.length()) {
            int 行尾 = 文本.indexOf('\n', 位置);
            int 结束 = 行尾 < 0 ? 文本.length() : 行尾;
            if (文本.startsWith("--- ", 位置)) {
                int 下一起 = 行尾 < 0 ? 文本.length() : 行尾 + 1;
                if (下一起 < 文本.length() &&
                        文本.startsWith("+++ ", 下一起)) {
                    return 位置;
                }
            }
            位置 = 结束 + 1;
        }
        return -1;
    }
}
