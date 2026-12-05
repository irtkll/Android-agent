package dev.androidagent;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.TextView;

import androidx.annotation.NonNull;
import androidx.recyclerview.widget.RecyclerView;

import com.google.android.material.card.MaterialCardView;
import com.google.android.material.color.MaterialColors;
import com.google.android.material.progressindicator.CircularProgressIndicator;

import io.noties.markwon.Markwon;

/** 按消息类型创建 RecyclerView 行；只负责视图骨架，不处理绑定状态。 */
final class MessageRowFactory {
    private static final int TYPE_STATUS = 1000;

    private final Context context;
    private final Markwon markwon;
    private final float 密度;
    private final int surface;
    private final int surfaceHigh;
    private final int container;
    private final int onSurface;
    private final int onSurfaceVariant;
    private final int primary;
    private final int onPrimary;
    private final int primaryContainer;
    private final int onPrimaryContainer;
    private final int error;
    private final int errorContainer;
    private final int outline;
    private final int userBubble;
    private final int userStroke;
    private final int userText;
    private final int codeSurface;
    private final int tertiary;

    MessageRowFactory(Context context, Markwon markwon) {
        this.context = context;
        this.markwon = markwon;
        密度 = context.getResources().getDisplayMetrics().density;
        surface = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorSurface, Color.BLACK);
        surfaceHigh = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorSurfaceContainerHigh,
                Color.DKGRAY);
        container = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorSurfaceContainer,
                0xFF12171D);
        onSurface = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE);
        onSurfaceVariant = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY);
        primary = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorPrimary, Color.WHITE);
        onPrimary = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnPrimary, Color.BLACK);
        primaryContainer = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorPrimaryContainer,
                Color.BLUE);
        onPrimaryContainer = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnPrimaryContainer,
                Color.WHITE);
        error = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorError, Color.RED);
        errorContainer = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorErrorContainer,
                Color.DKGRAY);
        outline = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOutline,
                0xFF2F3946);
        tertiary = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorTertiary,
                0xFFF4C77B);
        userBubble = context.getColor(R.color.chat_user_bubble);
        userStroke = context.getColor(R.color.chat_user_stroke);
        userText = context.getColor(R.color.chat_user_text);
        codeSurface = context.getColor(R.color.chat_code_surface);
    }

    MessageAdapter.Holder 创建(@NonNull ViewGroup parent, int viewType) {
        float density = context.getResources().getDisplayMetrics().density;
        if (viewType == TYPE_STATUS) {
            LinearLayout row = new LinearLayout(context);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding((int) (16 * density), (int) (4 * density),
                    (int) (16 * density), (int) (10 * density));
            row.setLayoutParams(new RecyclerView.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
            CircularProgressIndicator spinner =
                    new CircularProgressIndicator(context);
            spinner.setIndeterminate(true);
            spinner.setIndicatorSize((int) (14 * density));
            spinner.setTrackThickness((int) (2 * density));
            spinner.setIndicatorColor(primary);
            LinearLayout.LayoutParams spinnerParams =
                    new LinearLayout.LayoutParams((int) (14 * density),
                            (int) (14 * density));
            row.addView(spinner, spinnerParams);
            TextView label = new TextView(context);
            label.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            label.setTextColor(onSurfaceVariant);
            LinearLayout.LayoutParams labelParams =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            labelParams.setMarginStart((int) (9 * density));
            row.addView(label, labelParams);
            return new MessageAdapter.Holder(row, null, label, label, TYPE_STATUS);
        }
        LinearLayout row = new LinearLayout(context);
        row.setOrientation(LinearLayout.VERTICAL);
        RecyclerView.LayoutParams params = new RecyclerView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        params.bottomMargin = (int) (4 * density);
        row.setLayoutParams(params);
        if (viewType == Message.USER) {
            LinearLayout bubbleRow = new LinearLayout(context);
            bubbleRow.setGravity(Gravity.END);
            MaterialCardView card = 用户气泡();
            LinearLayout content = new LinearLayout(context);
            content.setOrientation(LinearLayout.VERTICAL);
            TextView body = bodyText(15.5f, userText);
            body.setPadding((int) (16 * density), (int) (11 * density),
                    (int) (16 * density), (int) (11 * density));
            content.addView(body);
            LinearLayout attachments = new LinearLayout(context);
            attachments.setOrientation(LinearLayout.VERTICAL);
            attachments.setVisibility(View.GONE);
            attachments.setPadding((int) (12 * density), 0,
                    (int) (12 * density), (int) (10 * density));
            content.addView(attachments);
            card.addView(content);
            bubbleRow.addView(card);
            row.addView(bubbleRow);

            LinearLayout actions = new LinearLayout(context);
            actions.setOrientation(LinearLayout.HORIZONTAL);
            actions.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
            actions.setPadding(0, (int) (2 * density), (int) (2 * density), 0);
            actions.setVisibility(View.GONE);
            ImageButton requestAction = 小图标(R.drawable.ic_history,
                    "此请求的检查点操作");
            ImageButton regenerate = 小图标(R.drawable.ic_refresh,
                    "重新生成");
            LinearLayout.LayoutParams 小图标参数 =
                    new LinearLayout.LayoutParams((int) (30 * density),
                            (int) (30 * density));
            actions.addView(requestAction, 小图标参数);
            actions.addView(regenerate,
                    new LinearLayout.LayoutParams(小图标参数));
            row.addView(actions);

            MessageAdapter.Holder holder = new MessageAdapter.Holder(row, card, null, body, viewType);
            holder.action = requestAction;
            holder.regen = regenerate;
            holder.attachments = attachments;
            holder.actions = actions;
            return holder;
        }
        if (viewType == Message.ASSISTANT) {
            LinearLayout line = new LinearLayout(context);
            line.setOrientation(LinearLayout.HORIZONTAL);
            line.setGravity(Gravity.CENTER_VERTICAL);
            BrandOrb orb = new BrandOrb(context);
            LinearLayout.LayoutParams 头像参数 =
                    new LinearLayout.LayoutParams((int) (20 * density),
                            (int) (20 * density));
            头像参数.setMarginEnd((int) (8 * density));
            line.addView(orb, 头像参数);
            TextView 名字 = UiStyle.标签(context, "AGENT", primary);
            名字.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
            名字.setLetterSpacing(0.14f);
            line.addView(名字, new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            ImageButton copy = 小图标(R.drawable.ic_copy, "复制回复");
            line.addView(copy, new LinearLayout.LayoutParams(
                    (int) (28 * density), (int) (28 * density)));
            row.addView(line);

            MarkdownBodyView body = 创建Markdown正文();
            LinearLayout.LayoutParams 正文参数 = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            正文参数.topMargin = (int) (5 * density);
            row.addView(body, 正文参数);
            MessageAdapter.Holder assistantHolder = new MessageAdapter.Holder(row, null, null, body, viewType);
            assistantHolder.copy = copy;
            assistantHolder.markdownBody = body;
            return assistantHolder;
        }
        if (viewType == Message.PROCESS) {
            MaterialCardView card = card(16, container);
            LinearLayout content = new LinearLayout(context);
            content.setOrientation(LinearLayout.VERTICAL);
            int 横向 = (int) (12 * density);
            content.setPadding(横向, (int) (7 * density), 横向,
                    (int) (7 * density));
            TextView title = new TextView(context);
            title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            title.setTypeface(Typeface.create("sans-serif-medium",
                    Typeface.NORMAL));
            title.setTextColor(onSurfaceVariant);
            title.setIncludeFontPadding(false);
            content.addView(title);
            LinearLayout timeline = new LinearLayout(context);
            timeline.setOrientation(LinearLayout.VERTICAL);
            timeline.setPadding(0, (int) (2 * density), 0, 0);
            content.addView(timeline);
            card.addView(content);
            row.addView(card);
            card.setClickable(true);
            card.setFocusable(true);
            card.setRippleColor(ColorStateList.valueOf(0x22FFFFFF));
            MessageAdapter.Holder 过程Holder = new MessageAdapter.Holder(row, card, title,
                    new TextView(context), viewType);
            过程Holder.timeline = timeline;
            return 过程Holder;
        }

        if (viewType == Message.FILE_SUMMARY) {
            MaterialCardView card = card(16, container);
            LinearLayout content = new LinearLayout(context);
            content.setOrientation(LinearLayout.VERTICAL);
            int 横向 = (int) (12 * density);
            content.setPadding(横向, (int) (8 * density), 横向,
                    (int) (6 * density));
            LinearLayout header = new LinearLayout(context);
            header.setOrientation(LinearLayout.HORIZONTAL);
            header.setGravity(Gravity.CENTER_VERTICAL);
            TextView 图标 = 徽标文字("±", primary);
            LinearLayout.LayoutParams 图标参数 = new LinearLayout.LayoutParams(
                    (int) (18 * density), (int) (18 * density));
            图标参数.setMarginEnd((int) (8 * density));
            header.addView(图标, 图标参数);
            TextView title = new TextView(context);
            title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            title.setTypeface(Typeface.create("sans-serif-medium",
                    Typeface.NORMAL));
            title.setTextColor(onSurface);
            title.setIncludeFontPadding(false);
            header.addView(title, new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            TextView stats = new TextView(context);
            stats.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            stats.setIncludeFontPadding(false);
            LinearLayout.LayoutParams statsParams =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            statsParams.setMarginStart((int) (8 * density));
            header.addView(stats, statsParams);
            content.addView(header);
            LinearLayout files = new LinearLayout(context);
            files.setOrientation(LinearLayout.VERTICAL);
            files.setPadding(0, (int) (3 * density), 0, 0);
            files.setVisibility(View.GONE);
            content.addView(files);
            card.addView(content);
            row.addView(card);
            card.setClickable(true);
            card.setFocusable(true);
            card.setRippleColor(ColorStateList.valueOf(0x22FFFFFF));
            MessageAdapter.Holder 摘要Holder = new MessageAdapter.Holder(row, card, title,
                    new TextView(context), viewType);
            摘要Holder.files = files;
            摘要Holder.stats = stats;
            return 摘要Holder;
        }

        boolean 紧凑 = viewType == Message.REASONING ||
                viewType == Message.TOOL ||
                viewType == Message.TOOL_OUTPUT ||
                viewType == Message.DIFF ||
                viewType == Message.PROCESS;
        MaterialCardView card = card(16,
                viewType == Message.ERROR ? errorContainer : container);
        if (viewType == Message.ERROR) {
            card.setStrokeWidth((int) density);
            card.setStrokeColor(UiStyle.透明度(error, 0.4f));
        }
        LinearLayout content = new LinearLayout(context);
        content.setOrientation(LinearLayout.VERTICAL);
        int 横向 = (int) ((紧凑 ? 10 : 14) * density);
        int 上 = (int) ((紧凑 ? 8 : 12) * density);
        int 下 = (int) ((紧凑 ? 8 : 12) * density);
        content.setPadding(横向, 上, 横向, 下);
        TextView title = new TextView(context);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 紧凑 ? 11.5f : 12f);
        title.setTypeface(Typeface.create("sans-serif-medium",
                Typeface.NORMAL));
        int 标题色 = viewType == Message.ERROR ? error
                : (viewType == Message.TOOL ||
                   viewType == Message.TOOL_OUTPUT ? primary
                : (viewType == Message.DIFF ? tertiary : onSurfaceVariant));
        title.setTextColor(标题色);
        title.setIncludeFontPadding(false);
        content.addView(title);
        TextView body = bodyText(紧凑 ? 12.5f : 14f,
                viewType == Message.ERROR ? onSurface : onSurfaceVariant);
        body.setPadding(0, (int) ((紧凑 ? 4 : 7) * density), 0, 0);
        if (紧凑) {
            body.setLineSpacing(0, 1.18f);
        }
        if (viewType == Message.TOOL || viewType == Message.TOOL_OUTPUT ||
                viewType == Message.DIFF) {
            body.setTypeface(Typeface.MONOSPACE);
            body.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            body.setTextColor(onSurface);
        }
        if (viewType == Message.DIFF) {
            代码背景(body);
        }
        content.addView(body);
        card.addView(content);
        row.addView(card);
        card.setClickable(true);
        card.setFocusable(true);
        card.setRippleColor(ColorStateList.valueOf(0x22FFFFFF));
        return new MessageAdapter.Holder(row, card, title, body, viewType);
    }

    MaterialCardView card(float radiusDp, int color) {
        MaterialCardView card = new MaterialCardView(context);
        card.setRadius(radiusDp * 密度);
        card.setCardElevation(0);
        card.setStrokeWidth(0);
        card.setCardBackgroundColor(color);
        card.setUseCompatPadding(false);
        card.setPreventCornerOverlap(false);
        card.setContentPadding(0, 0, 0, 0);
        return card;
    }

    MaterialCardView 用户气泡() {
        MaterialCardView card = new MaterialCardView(context);
        card.setRadius(20 * 密度);
        card.setCardElevation(0);
        card.setStrokeWidth(Math.max(1, (int) 密度));
        card.setStrokeColor(userStroke);
        card.setCardBackgroundColor(userBubble);
        card.setUseCompatPadding(false);
        card.setPreventCornerOverlap(false);
        card.setContentPadding(0, 0, 0, 0);
        return card;
    }

    ImageButton 小图标(int 图标, String 描述) {
        ImageButton 按钮 = new ImageButton(context, null,
                android.R.attr.borderlessButtonStyle);
        按钮.setImageResource(图标);
        按钮.setImageTintList(ColorStateList.valueOf(onSurfaceVariant));
        按钮.setBackgroundColor(Color.TRANSPARENT);
        按钮.setPadding((int) (5 * 密度), (int) (5 * 密度),
                (int) (5 * 密度), (int) (5 * 密度));
        按钮.setContentDescription(描述);
        return 按钮;
    }

    TextView 徽标文字(String 符号, int 颜色) {
        TextView 视图 = new TextView(context);
        视图.setText(符号);
        视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        视图.setTextColor(颜色);
        视图.setTypeface(Typeface.create("sans-serif-medium",
                Typeface.NORMAL));
        视图.setGravity(Gravity.CENTER);
        视图.setIncludeFontPadding(false);
        圆形徽标(视图, 颜色);
        return 视图;
    }

    TextView bodyText(float sp, int color) {
        TextView body = new TextView(context);
        body.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        body.setTextColor(color);
        body.setIncludeFontPadding(true);
        body.setLineSpacing(0, 1.22f);
        body.setTextIsSelectable(true);
        return body;
    }

    void 圆形徽标(TextView 视图, int 颜色) {
        GradientDrawable 背景 = new GradientDrawable();
        背景.setShape(GradientDrawable.OVAL);
        背景.setColor(UiStyle.透明度(颜色, 0.14f));
        视图.setBackground(背景);
        视图.setGravity(Gravity.CENTER);
    }

    void 代码背景(TextView 视图) {
        视图.setBackground(UiStyle.描边圆角(context, codeSurface,
                UiStyle.透明度(outline, 0.8f), 10f, 1f));
        视图.setPadding((int) (10 * 密度), (int) (8 * 密度),
                (int) (10 * 密度), (int) (8 * 密度));
    }

    /** 助手正文用单 TextView 渲染，表格在同一条文本里排成网格。 */
    MarkdownBodyView 创建Markdown正文() {
        MarkdownBodyView body = new MarkdownBodyView(context, markwon);
        body.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        body.setTextColor(onSurface);
        body.setIncludeFontPadding(true);
        body.setLineSpacing(0, 1.24f);
        body.setTextIsSelectable(true);
        body.setPadding(0, 0, 0, (int) (6 * 密度));
        return body;
    }

}
