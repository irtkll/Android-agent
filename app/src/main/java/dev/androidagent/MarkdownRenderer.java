package dev.androidagent;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;

import androidx.annotation.NonNull;

import com.google.android.material.color.MaterialColors;

import io.noties.markwon.AbstractMarkwonPlugin;
import io.noties.markwon.Markwon;
import io.noties.markwon.core.MarkwonTheme;
import io.noties.markwon.ext.strikethrough.StrikethroughPlugin;
import io.noties.markwon.ext.tables.TablePlugin;
import io.noties.markwon.ext.tasklist.TaskListPlugin;
import io.noties.markwon.linkify.LinkifyPlugin;

/** 助手消息 Markdown 渲染器：统一主题，并补齐表格、删除线、任务列表、
 *  自动链接等 MessageAdapter 之前缺失的扩展。 */
public final class MarkdownRenderer {

    private MarkdownRenderer() {
    }

    /** 从 Material 主题解析出的配色/尺寸，供 Markwon 和表格控件共用。 */
    public static final class 配色 {
        public final float 密度;
        public final int 前景;
        public final int 主色;
        public final int 代码背景;
        public final int 边框;
        public final int 奇数行背景;
        public final int 表头背景;
        public final int 背景;

        private 配色(Context context) {
            密度 = context.getResources().getDisplayMetrics().density;
            前景 = 取颜色(context,
                    com.google.android.material.R.attr.colorOnSurface,
                    Color.WHITE);
            主色 = 取颜色(context,
                    com.google.android.material.R.attr.colorPrimary,
                    Color.CYAN);
            代码背景 = 取颜色(context,
                    com.google.android.material.R.attr
                            .colorSurfaceContainerHighest,
                    0xFF2A2A2A);
            边框 = 取颜色(context,
                    com.google.android.material.R.attr.colorOutlineVariant,
                    0xFF444444);
            奇数行背景 = 取颜色(context,
                    com.google.android.material.R.attr
                            .colorSurfaceContainerHigh,
                    0xFF262626);
            背景 = 取颜色(context,
                    com.google.android.material.R.attr.colorSurface,
                    0xFF121212);
            表头背景 = 带透明度(主色, 0.16f);
        }

        public static 配色 取(@NonNull Context context) {
            return new 配色(context);
        }

        public int 像素(int dp) {
            return (int) (密度 * dp + 0.5f);
        }
    }

    @NonNull
    public static Markwon 创建(Context context) {
        final 配色 色 = 配色.取(context);
        final float 密度 = 色.密度;

        return Markwon.builder(context)
                .usePlugin(new AbstractMarkwonPlugin() {
                    @Override
                    public void configureTheme(@NonNull MarkwonTheme.Builder 主题) {
                        主题.linkColor(色.主色)
                                .isLinkUnderlined(false)
                                .headingTypeface(Typeface.DEFAULT_BOLD)
                                /* 标题只用字号和字重区分，去掉默认的下划横线。 */
                                .headingBreakHeight(0)
                                .headingTextSizeMultipliers(new float[]{
                                        1.5f, 1.32f, 1.18f, 1.06f, 1.0f,
                                        0.95f})
                                .codeTypeface(Typeface.MONOSPACE)
                                .codeBlockTypeface(Typeface.MONOSPACE)
                                .codeTextColor(色.前景)
                                .codeBackgroundColor(带透明度(色.代码背景,
                                        0.9f))
                                .codeBlockTextColor(色.前景)
                                .codeBlockBackgroundColor(色.代码背景)
                                .blockQuoteColor(带透明度(色.主色, 0.55f))
                                .blockQuoteWidth(像素(密度, 3))
                                .thematicBreakColor(色.边框)
                                .thematicBreakHeight(像素(密度, 1));
                    }
                })
                .usePlugin(StrikethroughPlugin.create())
                .usePlugin(TaskListPlugin.create(色.主色, 色.主色,
                        色.背景))
                .usePlugin(LinkifyPlugin.create())
                /* 兜底：嵌套在引用/列表里、没被 MarkdownTable 切出来的表格
                 * 仍由 Markwon 画（无法选中，但至少有版式）。 */
                .usePlugin(TablePlugin.create(主题 -> 主题
                        .tableCellPadding(像素(密度, 8))
                        .tableBorderWidth(像素(密度, 1))
                        .tableBorderColor(色.边框)
                        .tableHeaderRowBackgroundColor(色.表头背景)
                        .tableOddRowBackgroundColor(色.奇数行背景)
                        .tableEvenRowBackgroundColor(Color.TRANSPARENT)))
                .build();
    }

    private static int 取颜色(Context context, int 属性, int 默认值) {
        return MaterialColors.getColor(context, 属性, 默认值);
    }

    private static int 带透明度(int 颜色, float 透明度) {
        return Color.argb((int) (255 * 透明度),
                Color.red(颜色), Color.green(颜色), Color.blue(颜色));
    }

    private static int 像素(float 密度, int dp) {
        return (int) (密度 * dp + 0.5f);
    }
}
