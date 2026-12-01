package dev.androidagent;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.TextUtils;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import androidx.annotation.NonNull;
import androidx.recyclerview.widget.RecyclerView;

import com.google.android.material.card.MaterialCardView;
import com.google.android.material.color.MaterialColors;

import org.json.JSONObject;

import java.util.List;

/** 轨迹列表：模型响应显示卡片总耗时、耗时分解和吞吐，工具显示参数、耗时与结果。 */
public final class TraceAdapter extends RecyclerView.Adapter<TraceAdapter.Holder> {
    private static final int 折叠行数 = 5;
    private static final int 最大正文字符 = 20000;

    private final Context context;
    private final List<TraceEntry> entries;
    private final AttachmentPreview.监听 预览监听;
    private final int surfaceHigh;
    private final int onSurface;
    private final int onSurfaceVariant;
    private final int primary;
    private final int tertiary;
    private final int error;
    private final int surface;

    public TraceAdapter(Context context, List<TraceEntry> entries,
                        AttachmentPreview.监听 预览监听) {
        this.context = context;
        this.entries = entries;
        this.预览监听 = 预览监听;
        surface = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorSurface, Color.BLACK);
        surfaceHigh = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorSurfaceContainerHigh,
                Color.DKGRAY);
        onSurface = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE);
        onSurfaceVariant = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY);
        primary = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorPrimary, Color.WHITE);
        tertiary = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorTertiary, Color.WHITE);
        error = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorError, Color.RED);
    }

    @NonNull
    @Override
    public Holder onCreateViewHolder(@NonNull ViewGroup parent, int viewType) {
        float density = context.getResources().getDisplayMetrics().density;
        MaterialCardView card = new MaterialCardView(context);
        card.setRadius(12 * density);
        card.setCardElevation(0);
        card.setStrokeWidth(0);
        card.setUseCompatPadding(false);
        card.setPreventCornerOverlap(false);
        card.setContentPadding(0, 0, 0, 0);
        card.setCardBackgroundColor(surfaceHigh);
        card.setClickable(true);
        card.setFocusable(true);
        RecyclerView.LayoutParams cardParams = new RecyclerView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        cardParams.bottomMargin = (int) (3 * density);
        card.setLayoutParams(cardParams);

        LinearLayout body = new LinearLayout(context);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding((int) (12 * density), (int) (8 * density),
                (int) (12 * density), (int) (9 * density));
        card.addView(body, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        body.addView(header, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView label = new TextView(context);
        label.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        label.setTypeface(Typeface.DEFAULT_BOLD);
        label.setLetterSpacing(0.08f);
        header.addView(label, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView title = new TextView(context);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(onSurface);
        title.setSingleLine(true);
        title.setEllipsize(TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams titleParams = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        titleParams.setMarginStart((int) (8 * density));
        header.addView(title, titleParams);

        TextView meta = new TextView(context);
        meta.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        meta.setTextColor(onSurfaceVariant);
        meta.setGravity(Gravity.END);
        header.addView(meta, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView rawToggle = new TextView(context);
        rawToggle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        rawToggle.setTextColor(primary);
        rawToggle.setSingleLine(true);
        rawToggle.setPadding((int) (10 * density), (int) (4 * density), 0,
                (int) (4 * density));
        header.addView(rawToggle, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView metrics = new TextView(context);
        metrics.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        metrics.setTextColor(primary);
        metrics.setPadding(0, (int) (5 * density), 0, 0);
        body.addView(metrics, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView tokens = new TextView(context);
        tokens.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tokens.setTextColor(onSurfaceVariant);
        tokens.setPadding(0, (int) (3 * density), 0, 0);
        body.addView(tokens, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView content = new TextView(context);
        content.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        content.setTextColor(onSurface);
        content.setLineSpacing(0, 1.18f);
        content.setEllipsize(TextUtils.TruncateAt.END);
        content.setPadding(0, (int) (6 * density), 0, 0);
        body.addView(content, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout attachments = new LinearLayout(context);
        attachments.setOrientation(LinearLayout.VERTICAL);
        attachments.setVisibility(View.GONE);
        attachments.setPadding(0, (int) (4 * density), 0, 0);
        body.addView(attachments, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        Holder holder = new Holder(card, label, title, meta, rawToggle,
                metrics, tokens, content);
        holder.attachments = attachments;
        return holder;
    }

    @Override
    public void onBindViewHolder(@NonNull Holder holder, int position) {
        TraceEntry entry = entries.get(position);
        int labelColor = onSurfaceVariant;
        String labelText = "用户";
        String title = "回合 " + entry.turn;
        String metaText = "";
        CharSequence contentText;
        boolean monospace = false;

        if (entry.type == TraceEntry.MODEL) {
            labelText = "模型";
            labelColor = primary;
            title = "响应 #" + entry.modelIndex;
            metaText = entry.step > 0
                    ? "第 " + (entry.step + 1) + " 步" : "";
            long 卡片耗时 = entry.cardDuration();
            if (卡片耗时 > 0) {
                metaText += (metaText.isEmpty() ? "" : " · ") +
                        "总耗时 " + TraceEntry.formatDuration(卡片耗时);
            }
            contentText = modelBody(entry);
            holder.metrics.setVisibility(View.VISIBLE);
            holder.metrics.setText(entry.metricsText());
            String tokenText = entry.tokenText();
            holder.tokens.setVisibility(tokenText.isEmpty()
                    ? View.GONE : View.VISIBLE);
            holder.tokens.setText(tokenText);
        } else if (entry.type == TraceEntry.TOOL) {
            labelText = "工具";
            labelColor = tertiary;
            title = entry.name;
            if (entry.pending) {
                metaText = "执行中…";
            } else {
                metaText = entry.error ? "失败" : "成功";
                if (entry.durationMs >= 0) {
                    metaText += " · " +
                            TraceEntry.formatDuration(entry.durationMs);
                }
            }
            contentText = toolBody(entry);
            monospace = true;
            holder.metrics.setVisibility(View.GONE);
            holder.tokens.setVisibility(View.GONE);
        } else if (entry.type == TraceEntry.ERROR) {
            labelText = "错误";
            labelColor = error;
            title = "运行失败";
            metaText = "";
            contentText = limit(entry.content);
            holder.metrics.setVisibility(View.GONE);
            holder.tokens.setVisibility(View.GONE);
        } else {
            contentText = entry.content.isEmpty()
                    ? "（空消息）" : limit(entry.content);
            holder.metrics.setVisibility(View.GONE);
            holder.tokens.setVisibility(View.GONE);
        }

        boolean 可原始 = entry.type == TraceEntry.MODEL ||
                entry.type == TraceEntry.TOOL ||
                entry.type == TraceEntry.TURN;
        if (可原始) {
            holder.rawToggle.setVisibility(View.VISIBLE);
            holder.rawToggle.setText(entry.rawMode ? "预览" : "原始");
            holder.rawToggle.setOnClickListener(v -> {
                int 位置 = holder.getBindingAdapterPosition();
                if (位置 == RecyclerView.NO_POSITION) {
                    return;
                }
                entry.rawMode = !entry.rawMode;
                notifyItemChanged(位置);
            });
            if (entry.rawMode) {
                contentText = entry.原始数据();
                monospace = true;
                holder.metrics.setVisibility(View.GONE);
                holder.tokens.setVisibility(View.GONE);
            }
        } else {
            holder.rawToggle.setVisibility(View.GONE);
            holder.rawToggle.setOnClickListener(null);
        }

        holder.card.setCardBackgroundColor(entry.type == TraceEntry.TURN
                ? surface : surfaceHigh);
        holder.label.setText(labelText);
        holder.label.setTextColor(labelColor);
        holder.title.setText(title);
        holder.meta.setText(metaText);
        holder.meta.setTextColor(entry.type == TraceEntry.TOOL && entry.error
                ? error : onSurfaceVariant);
        boolean 显示原始 = 可原始 && entry.rawMode;
        if (holder.attachments != null) {
            holder.attachments.removeAllViews();
            if (entry.type == TraceEntry.TURN && !显示原始 &&
                    entry.attachments.length() > 0) {
                holder.attachments.setVisibility(View.VISIBLE);
                float density = context.getResources()
                        .getDisplayMetrics().density;
                for (int 索引 = 0; 索引 < entry.attachments.length();
                     索引++) {
                    JSONObject 附件 = entry.attachments.optJSONObject(索引);
                    if (附件 == null) {
                        continue;
                    }
                    View 行 = AttachmentPreview.创建行(context,
                            附件.optString("path", ""),
                            附件.optString("mime", ""),
                            附件.optString("name", ""),
                            onSurface, onSurfaceVariant, 预览监听);
                    LinearLayout.LayoutParams 参数 =
                            new LinearLayout.LayoutParams(
                                    ViewGroup.LayoutParams.MATCH_PARENT,
                                    ViewGroup.LayoutParams.WRAP_CONTENT);
                    参数.bottomMargin = (int) (1 * density);
                    holder.attachments.addView(行, 参数);
                }
            } else {
                holder.attachments.setVisibility(View.GONE);
            }
        }
        holder.content.setText(contentText);
        holder.content.setTypeface(monospace
                ? Typeface.MONOSPACE : Typeface.DEFAULT);
        holder.content.setMaxLines(显示原始 || entry.expanded
                ? Integer.MAX_VALUE : 折叠行数);
        holder.content.setEllipsize(显示原始 || entry.expanded
                ? null : TextUtils.TruncateAt.END);
        holder.card.setContentDescription(title + (显示原始
                ? "，当前显示原始内容" : "，点击"
                + (entry.expanded ? "收起" : "展开")));
        holder.card.setClickable(!显示原始);
        holder.card.setOnClickListener(显示原始 ? null : v -> {
            int 位置 = holder.getBindingAdapterPosition();
            if (位置 == RecyclerView.NO_POSITION) {
                return;
            }
            entry.expanded = !entry.expanded;
            notifyItemChanged(位置);
        });
    }

    private static String modelBody(TraceEntry entry) {
        String 工具调用 = entry.工具调用摘要();
        if (!entry.expanded) {
            if (!entry.content.isEmpty()) {
                return limit(entry.content);
            }
            if (!entry.reasoning.isEmpty()) {
                return "思考：" + limit(entry.reasoning);
            }
            if (!工具调用.isEmpty()) {
                return "工具调用：" + 工具调用;
            }
            return "（本步没有文本输出或工具调用）";
        }
        StringBuilder 文本 = new StringBuilder();
        if (!entry.reasoning.isEmpty()) {
            文本.append("思考过程\n").append(limit(entry.reasoning));
        }
        if (!entry.content.isEmpty()) {
            if (文本.length() > 0) 文本.append("\n\n");
            文本.append(limit(entry.content));
        }
        if (!工具调用.isEmpty()) {
            if (文本.length() > 0) 文本.append("\n\n");
            文本.append("工具调用：").append(工具调用);
        }
        if (文本.length() == 0) {
            文本.append("（本步没有文本输出或工具调用）");
        }
        return 文本.toString();
    }

    private CharSequence toolBody(TraceEntry entry) {
        if (!entry.expanded) {
            return limit(entry.arguments);
        }
        SpannableStringBuilder 文本 = new SpannableStringBuilder();
        追加小节标题(文本, "参数\n");
        文本.append(limit(entry.arguments));
        文本.append("\n\n");
        追加小节标题(文本, "结果\n");
        if (entry.pending) {
            文本.append("执行中…");
        } else if (entry.result.isEmpty()) {
            文本.append("（无输出）");
        } else {
            文本.append(ToolOutputRenderer.渲染(context,
                    limit(entry.result)));
        }
        return 文本;
    }

    private void 追加小节标题(SpannableStringBuilder 文本, String 标题) {
        int 起点 = 文本.length();
        文本.append(标题);
        文本.setSpan(new ForegroundColorSpan(onSurfaceVariant), 起点,
                文本.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        文本.setSpan(new StyleSpan(Typeface.BOLD), 起点, 文本.length(),
                Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    }

    private static String limit(String text) {
        if (text == null) {
            return "";
        }
        if (text.length() <= 最大正文字符) {
            return text;
        }
        return text.substring(0, 最大正文字符) + "\n…（内容已截断）";
    }

    @Override
    public int getItemCount() {
        return entries.size();
    }

    static final class Holder extends RecyclerView.ViewHolder {
        final MaterialCardView card;
        final TextView label;
        final TextView title;
        final TextView meta;
        final TextView rawToggle;
        final TextView metrics;
        final TextView tokens;
        final TextView content;
        LinearLayout attachments;

        Holder(MaterialCardView card, TextView label, TextView title,
               TextView meta, TextView rawToggle, TextView metrics,
               TextView tokens, TextView content) {
            super(card);
            this.card = card;
            this.label = label;
            this.title = title;
            this.meta = meta;
            this.rawToggle = rawToggle;
            this.metrics = metrics;
            this.tokens = tokens;
            this.content = content;
        }
    }
}
