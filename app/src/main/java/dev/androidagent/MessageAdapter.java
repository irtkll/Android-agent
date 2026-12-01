package dev.androidagent;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.text.SpannableStringBuilder;
import android.text.TextUtils;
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

import java.util.ArrayList;
import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

public final class MessageAdapter extends RecyclerView.Adapter<MessageAdapter.Holder> {
    private static final int TYPE_STATUS = 1000;

    private final Context context;
    private final Markwon markwon;
    private final List<Message> messages = new ArrayList<>();
    private boolean statusVisible;
    private String statusText = "";
    private boolean streaming;
    private final int surface;
    private final int surfaceHigh;
    private final int onSurface;
    private final int onSurfaceVariant;
    private final int primary;
    private final int onPrimary;
    private final int primaryContainer;
    private final int onPrimaryContainer;
    private final int error;
    private final int errorContainer;
    private 请求操作监听 请求操作监听;

    public interface 请求操作监听 {
        void onRequestAction(int position, View anchor);
    }

    public interface 重新生成监听 {
        void onRegenerate(int position);
    }

    private 重新生成监听 重新生成监听;
    private AttachmentPreview.监听 附件预览监听;

    public void setRequestActionListener(请求操作监听 监听) {
        请求操作监听 = 监听;
    }

    public void setRegenerateListener(重新生成监听 监听) {
        重新生成监听 = 监听;
    }

    public void setAttachmentPreviewListener(AttachmentPreview.监听 监听) {
        附件预览监听 = 监听;
    }

    public MessageAdapter(Context context) {
        this.context = context;
        markwon = MarkdownRenderer.创建(context);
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
    }

    public void replace(List<Message> items) {
        messages.clear();
        messages.addAll(items);
        statusVisible = false;
        streaming = false;
        notifyDataSetChanged();
    }

    public void clear() {
        messages.clear();
        statusVisible = false;
        streaming = false;
        notifyDataSetChanged();
    }

    public void add(Message message) {
        messages.add(message);
        notifyItemInserted(messages.size() - 1);
    }

    public void update(int index) {
        if (index >= 0 && index < messages.size()) {
            notifyItemChanged(index);
        }
    }

    public void setStreaming(boolean value) {
        streaming = value;
    }

    public void refreshAll() {
        notifyDataSetChanged();
    }

    public void setStatus(String text) {
        if (text == null || text.isEmpty()) {
            if (statusVisible) {
                statusVisible = false;
                notifyItemRemoved(messages.size());
            }
            return;
        }
        if (statusVisible && text.equals(statusText)) {
            return;
        }
        boolean wasVisible = statusVisible;
        statusText = text;
        statusVisible = true;
        if (wasVisible) {
            notifyItemChanged(messages.size());
        } else {
            notifyItemInserted(messages.size());
        }
    }

    public int size() {
        return messages.size();
    }

    public int totalSize() {
        return messages.size() + (statusVisible ? 1 : 0);
    }

    public Message get(int index) {
        return messages.get(index);
    }

    @Override
    public int getItemViewType(int position) {
        if (statusVisible && position == messages.size()) {
            return TYPE_STATUS;
        }
        return messages.get(position).role;
    }

    @NonNull
    @Override
    public Holder onCreateViewHolder(@NonNull ViewGroup parent, int viewType) {
        float density = context.getResources().getDisplayMetrics().density;
        if (viewType == TYPE_STATUS) {
            LinearLayout row = new LinearLayout(context);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding((int) (16 * density), (int) (6 * density),
                    (int) (16 * density), (int) (12 * density));
            row.setLayoutParams(new RecyclerView.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
            CircularProgressIndicator spinner =
                    new CircularProgressIndicator(context);
            spinner.setIndeterminate(true);
            spinner.setIndicatorSize((int) (16 * density));
            spinner.setTrackThickness((int) (2 * density));
            spinner.setIndicatorColor(primary);
            LinearLayout.LayoutParams spinnerParams =
                    new LinearLayout.LayoutParams((int) (16 * density),
                            (int) (16 * density));
            row.addView(spinner, spinnerParams);
            TextView label = new TextView(context);
            label.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
            label.setTextColor(onSurfaceVariant);
            LinearLayout.LayoutParams labelParams =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            labelParams.setMarginStart((int) (10 * density));
            row.addView(label, labelParams);
            return new Holder(row, null, label, label, TYPE_STATUS);
        }
        LinearLayout row = new LinearLayout(context);
        row.setOrientation(LinearLayout.VERTICAL);
        RecyclerView.LayoutParams params = new RecyclerView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        params.bottomMargin = (int) (10 * density);
        row.setLayoutParams(params);
        if (viewType == Message.USER) {
            LinearLayout bubbleRow = new LinearLayout(context);
            bubbleRow.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
            ImageButton requestAction = new ImageButton(context, null,
                    android.R.attr.borderlessButtonStyle);
            requestAction.setImageResource(R.drawable.ic_history);
            requestAction.setImageTintList(ColorStateList.valueOf(
                    onSurfaceVariant));
            requestAction.setContentDescription("此请求的检查点操作");
            requestAction.setBackgroundColor(Color.TRANSPARENT);
            requestAction.setPadding((int) (5 * density), (int) (5 * density),
                    (int) (5 * density), (int) (5 * density));
            LinearLayout.LayoutParams actionParams =
                    new LinearLayout.LayoutParams((int) (32 * density),
                            (int) (32 * density));
            actionParams.setMarginEnd((int) (2 * density));
            bubbleRow.addView(requestAction, actionParams);
            ImageButton regenerate = new ImageButton(context, null,
                    android.R.attr.borderlessButtonStyle);
            regenerate.setImageResource(R.drawable.ic_refresh);
            regenerate.setImageTintList(ColorStateList.valueOf(
                    onSurfaceVariant));
            regenerate.setContentDescription("重新生成");
            regenerate.setBackgroundColor(Color.TRANSPARENT);
            regenerate.setPadding((int) (5 * density), (int) (5 * density),
                    (int) (5 * density), (int) (5 * density));
            LinearLayout.LayoutParams regenParams =
                    new LinearLayout.LayoutParams((int) (32 * density),
                            (int) (32 * density));
            regenParams.setMarginEnd((int) (2 * density));
            bubbleRow.addView(regenerate, regenParams);
            MaterialCardView card = card(20, primaryContainer);
            LinearLayout content = new LinearLayout(context);
            content.setOrientation(LinearLayout.VERTICAL);
            TextView body = bodyText(15.5f, onPrimaryContainer);
            content.addView(body);
            LinearLayout attachments = new LinearLayout(context);
            attachments.setOrientation(LinearLayout.VERTICAL);
            attachments.setVisibility(View.GONE);
            attachments.setPadding((int) (14 * density), 0,
                    (int) (14 * density), (int) (12 * density));
            content.addView(attachments);
            card.addView(content);
            bubbleRow.addView(card);
            row.addView(bubbleRow);
            Holder holder = new Holder(row, card, null, body, viewType);
            holder.action = requestAction;
            holder.regen = regenerate;
            holder.attachments = attachments;
            return holder;
        }
        if (viewType == Message.ASSISTANT) {
            LinearLayout line = new LinearLayout(context);
            line.setOrientation(LinearLayout.HORIZONTAL);
            TextView avatar = new TextView(context);
            avatar.setText("✦");
            avatar.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
            avatar.setTextColor(primary);
            avatar.setPadding(0, (int) (2 * density), (int) (10 * density), 0);
            line.addView(avatar, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
            MarkdownBodyView body = 创建Markdown正文();
            line.addView(body, new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            ImageButton copy = new ImageButton(context, null,
                    android.R.attr.borderlessButtonStyle);
            copy.setImageResource(R.drawable.ic_copy);
            copy.setImageTintList(ColorStateList.valueOf(onSurfaceVariant));
            copy.setBackgroundColor(Color.TRANSPARENT);
            copy.setContentDescription("复制回复");
            copy.setPadding((int) (4 * density), (int) (4 * density),
                    (int) (4 * density), (int) (4 * density));
            line.addView(copy, new LinearLayout.LayoutParams(
                    (int) (30 * density), (int) (30 * density)));
            row.addView(line);
            Holder assistantHolder = new Holder(row, null, null, body, viewType);
            assistantHolder.copy = copy;
            assistantHolder.markdownBody = body;
            return assistantHolder;
        }
        if (viewType == Message.PROCESS) {
            MaterialCardView card = card(12, surfaceHigh);
            LinearLayout content = new LinearLayout(context);
            content.setOrientation(LinearLayout.VERTICAL);
            int 横向 = (int) (10 * density);
            content.setPadding(横向, (int) (6 * density), 横向,
                    (int) (7 * density));
            TextView title = new TextView(context);
            title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            title.setTypeface(Typeface.DEFAULT_BOLD);
            title.setTextColor(primary);
            title.setIncludeFontPadding(false);
            content.addView(title);
            LinearLayout timeline = new LinearLayout(context);
            timeline.setOrientation(LinearLayout.VERTICAL);
            timeline.setPadding(0, (int) (3 * density), 0, 0);
            content.addView(timeline);
            card.addView(content);
            row.addView(card);
            card.setClickable(true);
            card.setFocusable(true);
            card.setRippleColor(ColorStateList.valueOf(0x33FFFFFF));
            Holder 过程Holder = new Holder(row, card, title,
                    new TextView(context), viewType);
            过程Holder.timeline = timeline;
            return 过程Holder;
        }

        boolean 紧凑 = viewType == Message.REASONING ||
                viewType == Message.TOOL ||
                viewType == Message.TOOL_OUTPUT ||
                viewType == Message.DIFF ||
                viewType == Message.PROCESS;
        MaterialCardView card = card(紧凑 ? 14 : 18,
                viewType == Message.ERROR ? errorContainer : surface);
        LinearLayout content = new LinearLayout(context);
        content.setOrientation(LinearLayout.VERTICAL);
        int 横向 = (int) ((紧凑 ? 8 : 14) * density);
        int 上 = (int) ((紧凑 ? 5 : 14) * density);
        int 下 = (int) ((紧凑 ? 5 : 14) * density);
        content.setPadding(横向, 上, 横向, 下);
        TextView title = new TextView(context);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 紧凑 ? 11.5f : 12f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(viewType == Message.ERROR ? error : primary);
        if (紧凑) {
            title.setIncludeFontPadding(false);
        }
        content.addView(title);
        TextView body = bodyText(紧凑 ? 13f : 14f, viewType == Message.ERROR
                ? onSurface : onSurfaceVariant);
        body.setPadding(0, (int) ((紧凑 ? 2 : 6) * density), 0,
                (int) ((紧凑 ? 0 : 3) * density));
        if (紧凑) {
            body.setIncludeFontPadding(false);
            body.setLineSpacing(0, 1.1f);
        }
        if (viewType == Message.TOOL || viewType == Message.TOOL_OUTPUT ||
                viewType == Message.DIFF || viewType == Message.FILE_SUMMARY) {
            body.setTypeface(Typeface.MONOSPACE);
            body.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
            body.setTextColor(onSurface);
        }
        content.addView(body);
        card.addView(content);
        row.addView(card);
        card.setClickable(true);
        card.setFocusable(true);
        card.setRippleColor(ColorStateList.valueOf(0x33FFFFFF));
        return new Holder(row, card, title, body, viewType);
    }

    private MaterialCardView card(float radiusDp, int color) {
        float density = context.getResources().getDisplayMetrics().density;
        MaterialCardView card = new MaterialCardView(context);
        card.setRadius(radiusDp * density);
        card.setCardElevation(0);
        card.setStrokeWidth(0);
        card.setCardBackgroundColor(color);
        card.setUseCompatPadding(false);
        card.setPreventCornerOverlap(false);
        card.setContentPadding(0, 0, 0, 0);
        return card;
    }

    private TextView bodyText(float sp, int color) {
        TextView body = new TextView(context);
        body.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        body.setTextColor(color);
        body.setIncludeFontPadding(true);
        body.setLineSpacing(0, 1.18f);
        body.setTextIsSelectable(true);
        float density = context.getResources().getDisplayMetrics().density;
        body.setPadding(0, 0, 0, (int) (8 * density));
        return body;
    }

    @Override
    public void onBindViewHolder(@NonNull Holder holder, int position) {
        if (statusVisible && position == messages.size()) {
            holder.title.setText(statusText);
            return;
        }
        Message message = messages.get(position);
        ViewGroup.LayoutParams 行参数 = holder.itemView.getLayoutParams();
        if (行参数 != null) {
            行参数.height = message.processHidden ? 0
                    : ViewGroup.LayoutParams.WRAP_CONTENT;
            if (行参数 instanceof ViewGroup.MarginLayoutParams) {
                ViewGroup.MarginLayoutParams 边距 =
                        (ViewGroup.MarginLayoutParams) 行参数;
                boolean 过程 = message.role == Message.REASONING ||
                        message.role == Message.TOOL ||
                        message.role == Message.TOOL_OUTPUT ||
                        message.role == Message.DIFF ||
                        message.role == Message.PROCESS;
                边距.bottomMargin = message.processHidden ? 0
                        : (int) ((过程 ? 1 : 10) * context.getResources()
                        .getDisplayMetrics().density);
                边距.topMargin = 0;
            }
            holder.itemView.setLayoutParams(行参数);
        }
        holder.itemView.setVisibility(message.processHidden ? View.GONE :
                View.VISIBLE);
        holder.body.setVisibility(View.VISIBLE);
        if (message.role == Message.PROCESS) {
            holder.title.setText(message.title + "  " +
                    (message.过程展开 ? "▾" : "▸"));
            holder.body.setVisibility(View.GONE);
            for (int 索引 : message.过程索引) {
                if (索引 >= 0 && 索引 < messages.size()) {
                    messages.get(索引).processHidden = true;
                }
            }
            if (holder.timeline != null) {
                holder.timeline.setVisibility(message.过程展开
                        ? View.VISIBLE : View.GONE);
                if (message.过程展开) {
                    填充过程时间线(holder.timeline, message);
                } else {
                    holder.timeline.removeAllViews();
                }
            }
            if (holder.card != null) {
                holder.card.setCardBackgroundColor(surfaceHigh);
                holder.card.setOnClickListener(v -> {
                    int 位置 = holder.getBindingAdapterPosition();
                    if (位置 == RecyclerView.NO_POSITION) {
                        return;
                    }
                    message.过程展开 = !message.过程展开;
                    notifyItemChanged(位置);
                });
            }
            return;
        }
        if (message.role == Message.FILE_SUMMARY) {
            holder.title.setText(message.title + "  " +
                    (message.expanded ? "▾" : "▸"));
            holder.body.setTextIsSelectable(true);
            holder.body.setText(差异文本(message));
            holder.body.setVisibility(message.expanded
                    ? View.VISIBLE : View.GONE);
            if (holder.card != null) {
                holder.card.setCardBackgroundColor(surface);
                holder.card.setOnClickListener(v -> {
                    message.expanded = !message.expanded;
                    int 位置 = holder.getBindingAdapterPosition();
                    if (位置 != RecyclerView.NO_POSITION) {
                        notifyItemChanged(位置);
                    }
                });
            }
            return;
        }
        if (message.role == Message.USER) {
            holder.body.setText(message.content);
            if (holder.attachments != null) {
                holder.attachments.removeAllViews();
                if (message.attachments.isEmpty()) {
                    holder.attachments.setVisibility(View.GONE);
                } else {
                    holder.attachments.setVisibility(View.VISIBLE);
                    int 次要色 = (onPrimaryContainer & 0x00FFFFFF) | 0xB3000000;
                    float density = context.getResources()
                            .getDisplayMetrics().density;
                    for (Message.Attachment 附件 : message.attachments) {
                        View 行 = AttachmentPreview.创建行(context,
                                附件.path, 附件.mime, 附件.name,
                                onPrimaryContainer, 次要色, 附件预览监听);
                        LinearLayout.LayoutParams 参数 =
                                new LinearLayout.LayoutParams(
                                        ViewGroup.LayoutParams.MATCH_PARENT,
                                        ViewGroup.LayoutParams.WRAP_CONTENT);
                        参数.bottomMargin = (int) (2 * density);
                        holder.attachments.addView(行, 参数);
                    }
                }
            }
            if (holder.action != null) {
                holder.action.setOnClickListener(v -> {
                    int 位置 = holder.getBindingAdapterPosition();
                    if (位置 != RecyclerView.NO_POSITION &&
                            请求操作监听 != null) {
                        请求操作监听.onRequestAction(位置, holder.action);
                    }
                });
            }
            boolean 最后一条用户消息 = true;
            for (int 索引 = position + 1; 索引 < messages.size(); 索引++) {
                if (messages.get(索引).role == Message.USER) {
                    最后一条用户消息 = false;
                    break;
                }
            }
            if (holder.regen != null) {
                holder.regen.setVisibility(最后一条用户消息
                        ? View.VISIBLE : View.GONE);
                holder.regen.setOnClickListener(v -> {
                    int 位置 = holder.getBindingAdapterPosition();
                    if (位置 != RecyclerView.NO_POSITION &&
                            重新生成监听 != null) {
                        重新生成监听.onRegenerate(位置);
                    }
                });
            }
            holder.body.setMaxWidth((int) (context.getResources()
                    .getDisplayMetrics().widthPixels * 0.82f));
            holder.body.setPadding((int) (14 * context.getResources()
                            .getDisplayMetrics().density),
                    (int) (10 * context.getResources().getDisplayMetrics().density),
                    (int) (14 * context.getResources().getDisplayMetrics().density),
                    (int) (10 * context.getResources().getDisplayMetrics().density));
            return;
        }
        if (message.role == Message.ASSISTANT) {
            /* 只让正在流式更新的最后一条退化为纯文本；历史消息仍渲染
             * Markdown，避免滚动重绑时格式跳变。 */
            final boolean 流式 = streaming && position == messages.size() - 1;
            if (holder.markdownBody != null) {
                if (流式) {
                    holder.markdownBody.设置纯文本(message.content);
                } else {
                    holder.markdownBody.设置Markdown(message.content);
                }
            }
            if (holder.copy != null) {
                holder.copy.setOnClickListener(v -> 复制消息(message));
            }
            return;
        }
        boolean 可折叠 = message.role == Message.TOOL ||
                message.role == Message.TOOL_OUTPUT ||
                message.role == Message.DIFF ||
                message.role == Message.REASONING;
        String 标题 = message.title;
        if (可折叠) {
            标题 += message.expanded ? "  ▾" : "  ▸";
        }
        holder.title.setText(标题);
        if (message.role == Message.TOOL) {
            holder.body.setText(TextUtils.isEmpty(message.details)
                    ? message.content : message.details);
        } else if (message.role == Message.TOOL_OUTPUT) {
            holder.body.setText(ToolOutputRenderer.渲染(context,
                    message.content));
        } else if (message.role == Message.DIFF) {
            holder.body.setText(差异文本(message));
        } else if (message.role == Message.REASONING && streaming &&
                message.content.length() > 12000) {
            holder.body.setText("…\n" + message.content.substring(
                    message.content.length() - 12000));
        } else {
            holder.body.setText(message.content);
        }
        if (可折叠) {
            holder.body.setTextIsSelectable(false);
            int 折叠行数 = message.role == Message.TOOL ? 3
                    : (message.role == Message.DIFF ? 10
                    : (message.role == Message.REASONING ? 3 : 8));
            holder.body.setMaxLines(message.expanded ? Integer.MAX_VALUE :
                    折叠行数);
            holder.body.setEllipsize(message.expanded ? null :
                    TextUtils.TruncateAt.END);
        }
        if (holder.card != null) {
            holder.card.setCardBackgroundColor(message.role == Message.ERROR
                    ? errorContainer : surface);
            if (可折叠) {
                holder.card.setOnClickListener(v -> {
                    message.expanded = !message.expanded;
                    int 位置 = holder.getBindingAdapterPosition();
                    if (位置 != RecyclerView.NO_POSITION) {
                        notifyItemChanged(位置);
                    }
                });
                holder.card.setOnLongClickListener(v -> {
                    复制消息(message);
                    return true;
                });
            } else {
                holder.card.setOnClickListener(v -> 复制消息(message));
            }
        }
    }

    private void 填充过程时间线(LinearLayout 容器, Message 摘要) {
        容器.removeAllViews();
        List<Message> 工具列表 = new ArrayList<>();
        List<Message> 输出列表 = new ArrayList<>();
        for (int 索引 : 摘要.过程索引) {
            if (索引 < 0 || 索引 >= messages.size()) {
                continue;
            }
            Message 消息 = messages.get(索引);
            if (消息.role == Message.TOOL) {
                工具列表.add(消息);
            } else if (消息.role == Message.TOOL_OUTPUT) {
                输出列表.add(消息);
            }
        }
        Map<Message, Message> 配对 = new IdentityHashMap<>();
        Set<Message> 已配对输出 =
                Collections.newSetFromMap(new IdentityHashMap<>());
        int 配对数量 = Math.min(工具列表.size(), 输出列表.size());
        for (int 索引 = 0; 索引 < 配对数量; 索引++) {
            配对.put(工具列表.get(索引), 输出列表.get(索引));
            已配对输出.add(输出列表.get(索引));
        }

        for (int 索引 : 摘要.过程索引) {
            if (索引 < 0 || 索引 >= messages.size()) {
                continue;
            }
            Message 消息 = messages.get(索引);
            if (消息.role == Message.REASONING) {
                if (TextUtils.isEmpty(消息.content)) {
                    continue;
                }
                添加过程行(容器, 消息, "✦", primary, onSurfaceVariant,
                        "思考", 首行(消息.content), 消息.content, false);
            } else if (消息.role == Message.TOOL) {
                添加工具过程行(容器, 消息, 配对.get(消息));
            } else if (消息.role == Message.TOOL_OUTPUT) {
                if (已配对输出.contains(消息) ||
                        TextUtils.isEmpty(消息.content)) {
                    continue;
                }
                添加过程行(容器, 消息, "⇩", primary, onSurfaceVariant,
                        "工具输出", 首行(消息.content),
                        ToolOutputRenderer.渲染(context, 消息.content), true);
            } else if (消息.role == Message.ASSISTANT) {
                if (TextUtils.isEmpty(消息.content)) {
                    continue;
                }
                添加过程行(容器, 消息, "✎", onSurfaceVariant,
                        onSurfaceVariant, "回复", 首行(消息.content),
                        消息.content, false);
            } else if (消息.role == Message.DIFF) {
                添加过程行(容器, 消息, "±", 0xFFFFB74D, 0xFFFFB74D,
                        消息.title, "", DiffHighlighter.渲染(消息), true);
            }
        }
    }

    private void 添加工具过程行(LinearLayout 容器, Message 工具, Message 输出) {
        SpannableStringBuilder 详情 = new SpannableStringBuilder();
        if (!TextUtils.isEmpty(工具.details)) {
            详情.append("参数\n").append(工具.details);
        }
        if (输出 != null && !TextUtils.isEmpty(输出.content)) {
            if (详情.length() > 0) {
                详情.append("\n\n");
            }
            详情.append("结果\n").append(
                    ToolOutputRenderer.渲染(context, 输出.content));
        }
        if (详情.length() == 0) {
            详情.append("（无输出）");
        }
        String 标题 = TextUtils.isEmpty(工具.title) ? "工具" : 工具.title;
        String 摘要 = 工具.details == null ? "" : 工具.details;
        添加过程行(容器, 工具, "⚙", primary, primary, 标题, 摘要,
                详情, true);
    }

    private void 添加过程行(LinearLayout 容器, Message 来源, String 图标,
                            int 图标色, int 标题色, String 标题,
                            String 摘要, CharSequence 详情, boolean 等宽) {
        float density = context.getResources().getDisplayMetrics().density;
        LinearLayout 行 = new LinearLayout(context);
        行.setOrientation(LinearLayout.VERTICAL);
        行.setPadding(0, (int) (2 * density), 0, (int) (2 * density));

        LinearLayout 头 = new LinearLayout(context);
        头.setOrientation(LinearLayout.HORIZONTAL);
        头.setGravity(Gravity.CENTER_VERTICAL);
        头.setMinimumHeight((int) (26 * density));
        TypedValue 背景 = new TypedValue();
        if (详情.length() > 0 && context.getTheme().resolveAttribute(
                android.R.attr.selectableItemBackground, 背景, true)) {
            头.setBackgroundResource(背景.resourceId);
        }

        TextView 图标视图 = new TextView(context);
        图标视图.setText(图标);
        图标视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        图标视图.setTextColor(图标色);
        图标视图.setGravity(Gravity.CENTER);
        头.addView(图标视图, new LinearLayout.LayoutParams(
                (int) (18 * density), (int) (22 * density)));

        TextView 标题视图 = new TextView(context);
        标题视图.setText(标题);
        标题视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        标题视图.setTypeface(Typeface.DEFAULT_BOLD);
        标题视图.setTextColor(标题色);
        标题视图.setSingleLine(true);
        标题视图.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        标题视图.setMaxWidth((int) (context.getResources()
                .getDisplayMetrics().widthPixels * 0.34f));
        头.addView(标题视图, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView 摘要视图 = new TextView(context);
        摘要视图.setText(摘要 == null ? "" : 摘要);
        摘要视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        摘要视图.setTextColor(onSurfaceVariant);
        摘要视图.setSingleLine(true);
        摘要视图.setEllipsize(TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams 摘要参数 = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        摘要参数.setMarginStart((int) (6 * density));
        头.addView(摘要视图, 摘要参数);
        if (TextUtils.isEmpty(摘要)) {
            摘要视图.setVisibility(View.GONE);
        }

        if (来源.durationMs >= 0) {
            TextView 耗时视图 = new TextView(context);
            耗时视图.setText(TraceEntry.formatDuration(来源.durationMs));
            耗时视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
            耗时视图.setTextColor(onSurfaceVariant);
            耗时视图.setSingleLine(true);
            LinearLayout.LayoutParams 耗时参数 =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            耗时参数.setMarginStart((int) (6 * density));
            头.addView(耗时视图, 耗时参数);
        }

        TextView 箭头 = new TextView(context);
        箭头.setText(来源.expanded ? "▾" : "▸");
        箭头.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
        箭头.setTextColor(onSurfaceVariant);
        箭头.setVisibility(详情.length() > 0 ? View.VISIBLE : View.GONE);
        头.addView(箭头, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        行.addView(头, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView 详情视图 = new TextView(context);
        详情视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        详情视图.setTextColor(onSurface);
        详情视图.setLineSpacing(0, 1.12f);
        详情视图.setPadding((int) (22 * density), (int) (2 * density), 0, 0);
        if (等宽) {
            详情视图.setTypeface(Typeface.MONOSPACE);
            详情视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        }
        详情视图.setText(详情);
        详情视图.setVisibility(来源.expanded && 详情.length() > 0
                ? View.VISIBLE : View.GONE);
        行.addView(详情视图, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        if (详情.length() > 0) {
            头.setOnClickListener(v -> {
                来源.expanded = !来源.expanded;
                详情视图.setVisibility(来源.expanded
                        ? View.VISIBLE : View.GONE);
                箭头.setText(来源.expanded ? "▾" : "▸");
            });
        }
        容器.addView(行, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    private static String 首行(String 文本) {
        if (TextUtils.isEmpty(文本)) {
            return "";
        }
        int 换行 = 文本.indexOf('\n');
        String 行 = 换行 >= 0 ? 文本.substring(0, 换行) : 文本;
        行 = 行.trim();
        if (行.length() > 120) {
            行 = 行.substring(0, 120) + "…";
        }
        return 行;
    }

    private CharSequence 差异文本(Message message) {
        return DiffHighlighter.渲染(message);
    }

    private void 复制消息(Message message) {
        ClipboardManager clipboard = (ClipboardManager) context.getSystemService(
                Context.CLIPBOARD_SERVICE);
        if (clipboard != null) {
            String text = message.content == null ? "" : message.content;
            if (text.isEmpty()) {
                text = message.details;
            }
            clipboard.setPrimaryClip(ClipData.newPlainText("message", text));
            android.widget.Toast.makeText(context, "已复制",
                    android.widget.Toast.LENGTH_SHORT).show();
        }
    }

    @Override
    public int getItemCount() {
        return messages.size() + (statusVisible ? 1 : 0);
    }

    /** 助手正文用单 TextView 渲染，表格在同一条文本里排成网格。 */
    private MarkdownBodyView 创建Markdown正文() {
        MarkdownBodyView body = new MarkdownBodyView(context, markwon);
        body.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        body.setTextColor(onSurface);
        body.setIncludeFontPadding(true);
        body.setLineSpacing(0, 1.18f);
        body.setTextIsSelectable(true);
        float 密度 = context.getResources().getDisplayMetrics().density;
        body.setPadding(0, 0, 0, (int) (8 * 密度));
        return body;
    }

    static final class Holder extends RecyclerView.ViewHolder {
        final MaterialCardView card;
        final TextView title;
        final TextView body;
        final int type;
        ImageButton action;
        ImageButton regen;
        ImageButton copy;
        MarkdownBodyView markdownBody;
        LinearLayout attachments;
        LinearLayout timeline;

        Holder(@NonNull View itemView, MaterialCardView card, TextView title,
               TextView body, int type) {
            super(itemView);
            this.card = card;
            this.title = title;
            this.body = body;
            this.type = type;
        }
    }
}
