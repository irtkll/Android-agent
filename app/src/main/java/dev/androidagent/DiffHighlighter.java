package dev.androidagent;

import android.graphics.Typeface;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.BackgroundColorSpan;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;

import java.util.List;

/** 统一 diff 的行级红绿着色与行内变化高亮，供聊天卡片和工具输出共用。 */
public final class DiffHighlighter {
    private DiffHighlighter() {
    }

    public static CharSequence 渲染(Message 消息) {
        return 渲染(消息, 0);
    }

    /** 折叠状态只渲染前 maxLines 行，避免每次 bind 扫描完整 diff。 */
    public static CharSequence 渲染(Message 消息, int maxLines) {
        String 文本 = 消息.content == null ? "" : 消息.content;
        int 结束 = 文本.length();
        if (maxLines > 0) {
            int 行 = 0;
            for (int i = 0; i < 文本.length(); i++) {
                if (文本.charAt(i) == '\n' && ++行 >= maxLines) {
                    结束 = i;
                    break;
                }
            }
        }
        SpannableStringBuilder 结果 =
                new SpannableStringBuilder(文本, 0, 结束);
        应用(结果, 0, 结束, 消息.差异高亮, 0);
        return 结果;
    }

    /**
     * 对 [范围起点, 范围终点) 内的行做 +/- 着色，并按 高亮偏移 应用行内变化区间。
     */
    public static void 应用(SpannableStringBuilder 结果, int 范围起点,
                           int 范围终点, List<int[]> 高亮, int 高亮偏移) {
        if (结果 == null || 范围起点 >= 范围终点) {
            return;
        }
        String 文本 = 结果.toString();
        int 开始 = 范围起点;
        while (开始 < 范围终点) {
            int 结束 = 文本.indexOf('\n', 开始);
            if (结束 < 0 || 结束 > 范围终点) {
                结束 = 范围终点;
            }
            if (结束 > 开始) {
                char 首字符 = 文本.charAt(开始);
                if (首字符 == '+' && !文本.startsWith("+++", 开始)) {
                    结果.setSpan(new ForegroundColorSpan(0xFF7EE7A8),
                            开始, 结束, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    结果.setSpan(new BackgroundColorSpan(0x332EA043),
                            开始, 结束, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                } else if (首字符 == '-' &&
                        !文本.startsWith("---", 开始)) {
                    结果.setSpan(new ForegroundColorSpan(0xFFFF9E97),
                            开始, 结束, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    结果.setSpan(new BackgroundColorSpan(0x33F85149),
                            开始, 结束, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                }
            }
            开始 = 结束 + 1;
        }
        if (高亮 == null) {
            return;
        }
        for (int[] 区间 : 高亮) {
            if (区间.length < 3) {
                continue;
            }
            int 起 = 区间[0] + 高亮偏移;
            int 终 = 区间[1] + 高亮偏移;
            if (起 < 范围起点 || 终 > 范围终点 || 起 >= 终) {
                continue;
            }
            boolean 新增 = 区间[2] == 1;
            结果.setSpan(new BackgroundColorSpan(
                            新增 ? 0x8A2EA043 : 0x8AF85149),
                    起, 终, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            结果.setSpan(new ForegroundColorSpan(
                            新增 ? 0xFFC8F7D8 : 0xFFFFCAC6),
                    起, 终, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            结果.setSpan(new StyleSpan(Typeface.BOLD),
                    起, 终, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
    }
}
