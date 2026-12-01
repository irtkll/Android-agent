package dev.androidagent;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.text.Layout;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.text.method.LinkMovementMethod;
import android.text.style.LineBackgroundSpan;
import android.text.style.StyleSpan;
import android.text.style.TabStopSpan;

import androidx.annotation.NonNull;
import androidx.appcompat.widget.AppCompatTextView;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

import io.noties.markwon.Markwon;

/** 助手消息正文。
 *
 *  整条消息只有一个 TextView：表格用制表符 + {@link TabStopSpan} 排成网格，
 *  单元格文字仍是真实字符，所以长按可以跨单元格拖动选择，“全选”也会选中
 *  表格内容；网格线和行底色由 {@link 网格} 逐行绘制。 */
public final class MarkdownBodyView extends AppCompatTextView {

    private final Markwon markwon;
    private final MarkdownRenderer.配色 配色;
    private String 源 = "";
    private int 已用宽度 = -1;
    private boolean 纯文本;

    public MarkdownBodyView(@NonNull Context context, @NonNull Markwon markwon) {
        super(context);
        this.markwon = markwon;
        配色 = MarkdownRenderer.配色.取(context);
        setTextIsSelectable(true);
    }

    /** 流式输出期间退化为纯文本，避免每个 token 重新排版。 */
    public void 设置纯文本(CharSequence 文本) {
        纯文本 = true;
        源 = "";
        已用宽度 = -1;
        setText(文本);
    }

    public void 设置Markdown(String 文本) {
        纯文本 = false;
        final String 新 = 文本 == null ? "" : 文本;
        if (!新.equals(源)) {
            源 = 新;
            已用宽度 = -1;
        }
        if (getWidth() > 0) {
            排版(getWidth());
        } else {
            /* 还没量过宽度，先显示原文；onSizeChanged 会立刻重排。 */
            setText(源);
        }
    }

    @Override
    protected void onSizeChanged(int 宽, int 高, int 旧宽, int 旧高) {
        super.onSizeChanged(宽, 高, 旧宽, 旧高);
        if (!纯文本 && 宽 > 0 && 宽 != 已用宽度) {
            排版(宽);
        }
    }

    private void 排版(int 宽) {
        已用宽度 = 宽;
        final SpannableStringBuilder 输出 = new SpannableStringBuilder();
        final List<MarkdownTable.段> 分段 = MarkdownTable.切分(源);
        final int 可用 = Math.max(1,
                宽 - getPaddingLeft() - getPaddingRight());
        for (MarkdownTable.段 段 : 分段) {
            if (输出.length() > 0) {
                补空行(输出);
            }
            if (段.表格 != null) {
                追加表格(输出, 段.表格, 可用);
            } else {
                输出.append(markwon.toMarkdown(段.文本));
            }
        }
        去尾部换行(输出);
        setText(输出);
        setMovementMethod(LinkMovementMethod.getInstance());
    }

    private void 追加表格(SpannableStringBuilder 输出,
                           MarkdownTable.表格块 表格, int 可用) {
        final int 列数 = Math.max(1, 表格.表头.size());
        final int 内边距 = 配色.像素(6);
        final TextPaint 画笔 = new TextPaint(getPaint());
        画笔.setTextSize(getTextSize());
        final float 空格宽 = Math.max(1f, 画笔.measureText(" "));

        /* 先把每个单元格渲染成带样式的 Spanned（加粗/行内代码/链接）。 */
        final List<List<Spanned>> 单元格 =
                new ArrayList<>(1 + 表格.数据行.size());
        final List<Spanned> 表头 = new ArrayList<>(列数);
        for (int 列 = 0; 列 < 列数; 列++) {
            表头.add(样式文本(列 < 表格.表头.size()
                    ? 表格.表头.get(列) : ""));
        }
        单元格.add(表头);
        for (List<String> 行 : 表格.数据行) {
            final List<Spanned> 行单元 = new ArrayList<>(列数);
            for (int 列 = 0; 列 < 列数; 列++) {
                行单元.add(样式文本(列 < 行.size() ? 行.get(列) : ""));
            }
            单元格.add(行单元);
        }

        /* 自然宽度 -> 分配列宽。 */
        final int[] 自然 = new int[列数];
        for (int 列 = 0; 列 < 列数; 列++) {
            int 宽 = 0;
            for (List<Spanned> 行 : 单元格) {
                宽 = Math.max(宽, 静态宽度(行.get(列), 画笔));
            }
            自然[列] = 宽 + 内边距 * 2;
        }
        final int[] 列宽 = new int[列数];
        分配列宽(自然, 列宽, Math.max(1, 可用), 内边距);

        /* 每格按列宽预换行，记录每个物理行的行数。 */
        final List<List<StaticLayout>> 布局 =
                new ArrayList<>(单元格.size());
        final List<int[]> 行数 = new ArrayList<>(单元格.size());
        for (List<Spanned> 行 : 单元格) {
            final List<StaticLayout> 行布局 = new ArrayList<>(列数);
            final int[] 计数 = new int[列数];
            for (int 列 = 0; 列 < 列数; 列++) {
                final int 内容宽 = Math.max(1,
                        列宽[列] - 内边距 * 2);
                final Spanned 文本 = 行.get(列);
                final StaticLayout 格布局 = StaticLayout.Builder
                        .obtain(文本, 0, 文本.length(), 画笔, 内容宽)
                        .setIncludePad(false)
                        .setBreakStrategy(
                                Layout.BREAK_STRATEGY_HIGH_QUALITY)
                        .setHyphenationFrequency(
                                Layout.HYPHENATION_FREQUENCY_NONE)
                        .build();
                行布局.add(格布局);
                计数[列] = 有效行数(格布局);
            }
            布局.add(行布局);
            行数.add(计数);
        }

        final int 表起 = 输出.length();
        final List<Integer> 行起点 = new ArrayList<>();
        final List<Integer> 行对应 = new ArrayList<>();
        final List<Boolean> 行首 = new ArrayList<>();
        final List<Boolean> 行尾 = new ArrayList<>();

        for (int 行号 = 0; 行号 < 单元格.size(); 行号++) {
            int 视觉行数 = 1;
            for (int 列 = 0; 列 < 列数; 列++) {
                视觉行数 = Math.max(视觉行数, 行数.get(行号)[列]);
            }
            for (int 视觉 = 0; 视觉 < 视觉行数; 视觉++) {
                行起点.add(输出.length());
                行对应.add(行号);
                行首.add(视觉 == 0);
                行尾.add(视觉 == 视觉行数 - 1);
                for (int 列 = 0; 列 < 列数; 列++) {
                    输出.append('\t');
                    if (视觉 >= 行数.get(行号)[列]) {
                        continue;
                    }
                    final StaticLayout 格布局 = 布局.get(行号).get(列);
                    final int 内容宽 =
                            (int) Math.ceil(格布局.getLineWidth(视觉));
                    final int 目标 = 列宽[列] - 内边距 * 2;
                    final int 偏移 = 目标 - 内容宽;
                    final int 对齐 = 列 < 表格.对齐.size()
                            ? 表格.对齐.get(列) : MarkdownTable.左对齐;
                    int 空格 = 0;
                    if (对齐 == MarkdownTable.居中) {
                        空格 = Math.max(0,
                                Math.round(偏移 / 2f / 空格宽));
                    } else if (对齐 == MarkdownTable.右对齐) {
                        空格 = Math.max(0, Math.round(偏移 / 空格宽));
                    }
                    for (int 位 = 0; 位 < 空格; 位++) {
                        输出.append(' ');
                    }
                    final int 起 = 输出.length();
                    输出.append(单元格.get(行号).get(列),
                            格布局.getLineStart(视觉),
                            格布局.getLineEnd(视觉));
                    if (行号 == 0 && 输出.length() > 起) {
                        输出.setSpan(new StyleSpan(Typeface.BOLD), 起,
                                输出.length(),
                                Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    }
                }
                输出.append('\n');
            }
        }
        final int 表止 = 输出.length();
        int 表宽 = 0;
        for (int 宽 : 列宽) {
            表宽 += 宽;
        }
        输出.setSpan(new 网格(配色, 列宽, 表宽, 行起点, 行对应, 行首,
                        行尾), 表起, 表止, Spanned.SPAN_INCLUSIVE_INCLUSIVE);
        int 累积 = 0;
        for (int 列 = 0; 列 < 列数; 列++) {
            输出.setSpan(new TabStopSpan.Standard(累积 + 内边距), 表起,
                    表止, Spanned.SPAN_INCLUSIVE_INCLUSIVE);
            累积 += 列宽[列];
        }
    }

    private Spanned 样式文本(String 文本) {
        final SpannableStringBuilder 结果 = new SpannableStringBuilder(
                markwon.toMarkdown(文本 == null ? ""
                        : 文本.replace("\t", " ")));
        去尾部换行(结果);
        return 结果;
    }

    private static int 静态宽度(Spanned 文本, TextPaint 画笔) {
        if (文本.length() == 0) {
            return 0;
        }
        final StaticLayout 布局 = StaticLayout.Builder
                .obtain(文本, 0, 文本.length(), 画笔, 100000)
                .setIncludePad(false)
                .build();
        int 宽 = 0;
        for (int 行 = 0; 行 < 布局.getLineCount(); 行++) {
            if (布局.getLineStart(行) == 布局.getLineEnd(行)) {
                continue;
            }
            宽 = Math.max(宽, (int) Math.ceil(布局.getLineWidth(行)));
        }
        return 宽;
    }

    private static int 有效行数(StaticLayout 布局) {
        int 行数 = 布局.getLineCount();
        while (行数 > 1 && 布局.getLineStart(行数 - 1) ==
                布局.getLineEnd(行数 - 1)) {
            行数--;
        }
        return 行数;
    }

    private void 分配列宽(int[] 自然, int[] 列宽, int 可用, int 内边距) {
        final int 列数 = 自然.length;
        final int 最小 = Math.min(内边距 * 2 + 配色.像素(24),
                Math.max(1, 可用 / 列数));
        if ((long) 最小 * 列数 > 可用) {
            final int 每列 = Math.max(1, 可用 / 列数);
            Arrays.fill(列宽, 每列);
            列宽[列数 - 1] += 可用 - 每列 * 列数;
            return;
        }
        int 自然总宽 = 0;
        for (int 宽 : 自然) {
            自然总宽 += 宽;
        }
        if (自然总宽 <= 可用) {
            final int 剩余 = 可用 - 自然总宽;
            int 已用 = 0;
            for (int 列 = 0; 列 < 列数; 列++) {
                final int 追加 = 自然总宽 > 0
                        ? (int) ((long) 剩余 * 自然[列] / 自然总宽)
                        : 剩余 / 列数;
                列宽[列] = Math.max(最小, 自然[列] + 追加);
                已用 += 列宽[列];
            }
            列宽[列数 - 1] = Math.max(最小,
                    列宽[列数 - 1] + 可用 - 已用);
            return;
        }
        int 已用 = 0;
        for (int 列 = 0; 列 < 列数; 列++) {
            列宽[列] = Math.max(最小, (int) ((long) 自然[列] * 可用 /
                    自然总宽));
            已用 += 列宽[列];
        }
        int 超出 = 已用 - 可用;
        while (超出 > 0) {
            int 最宽 = -1;
            for (int 列 = 0; 列 < 列数; 列++) {
                if (列宽[列] > 最小 &&
                        (最宽 < 0 || 列宽[列] > 列宽[最宽])) {
                    最宽 = 列;
                }
            }
            if (最宽 < 0) {
                break;
            }
            final int 减少 = Math.min(超出, 列宽[最宽] - 最小);
            列宽[最宽] -= 减少;
            超出 -= 减少;
        }
        if (超出 < 0) {
            列宽[0] += -超出;
        }
    }

    private static void 补空行(SpannableStringBuilder 输出) {
        int 换行 = 0;
        for (int 位置 = 输出.length() - 1;
             位置 >= 0 && 输出.charAt(位置) == '\n' && 换行 < 2;
             位置--) {
            换行++;
        }
        while (换行 < 2) {
            输出.append('\n');
            换行++;
        }
    }

    private static void 去尾部换行(SpannableStringBuilder 文本) {
        while (文本.length() > 0 &&
                文本.charAt(文本.length() - 1) == '\n') {
            文本.delete(文本.length() - 1, 文本.length());
        }
    }

    /** 逐行绘制表格的行底色和网格线；选择高亮由 TextView 在背景之后绘制。 */
    private static final class 网格 implements LineBackgroundSpan {

        private final MarkdownRenderer.配色 配色;
        private final int[] 列宽;
        private final int 表宽;
        private final List<Integer> 行起点;
        private final List<Integer> 行对应;
        private final List<Boolean> 行首;
        private final List<Boolean> 行尾;
        private final Paint 画笔 = new Paint(Paint.ANTI_ALIAS_FLAG);

        网格(MarkdownRenderer.配色 配色, int[] 列宽, int 表宽,
             List<Integer> 行起点, List<Integer> 行对应,
             List<Boolean> 行首, List<Boolean> 行尾) {
            this.配色 = 配色;
            this.列宽 = 列宽;
            this.表宽 = 表宽;
            this.行起点 = 行起点;
            this.行对应 = 行对应;
            this.行首 = 行首;
            this.行尾 = 行尾;
        }

        @Override
        public void drawBackground(Canvas canvas, Paint paint, int left,
                                   int right, int top, int baseline,
                                   int bottom, CharSequence text, int start,
                                   int end, int lineNumber) {
            final int 索引 = Collections.binarySearch(行起点, start);
            if (索引 < 0) {
                return;
            }
            final int 行 = 行对应.get(索引);
            final int 背景 = 行 == 0 ? 配色.表头背景
                    : (行 % 2 == 1 ? 配色.奇数行背景 : 0);
            if (背景 != 0) {
                画笔.setStyle(Paint.Style.FILL);
                画笔.setColor(背景);
                canvas.drawRect(0, top, 表宽, bottom, 画笔);
            }
            final int 粗 = Math.max(1, 配色.像素(1));
            画笔.setStyle(Paint.Style.FILL);
            画笔.setColor(配色.边框);
            if (行首.get(索引)) {
                canvas.drawRect(0, top, 表宽, top + 粗, 画笔);
            }
            if (行尾.get(索引)) {
                canvas.drawRect(0, bottom - 粗, 表宽, bottom, 画笔);
            }
            canvas.drawRect(0, top, 粗, bottom, 画笔);
            int x = 0;
            for (int 列 = 0; 列 < 列宽.length; 列++) {
                x += 列宽[列];
                canvas.drawRect(x - 粗, top, x, bottom, 画笔);
            }
        }
    }
}
