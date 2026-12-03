package dev.androidagent;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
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
import java.util.function.Supplier;

public final class MessageAdapter extends RecyclerView.Adapter<MessageAdapter.Holder> {
    private static final int TYPE_STATUS = 1000;

    private final Context context;
    private final Markwon markwon;
    private final List<Message> messages = new ArrayList<>();
    /* 折叠进“工作过程”的消息不进入 RecyclerView，避免大量 GONE 行参与
     * 测量/绑定；这里保存可见位置到源列表下标的映射。 */
    private final List<Integer> 可见源索引 = new ArrayList<>();
    private boolean statusVisible;
    private String statusText = "";
    private boolean streaming;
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
    private final float 密度;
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

    public void replace(List<Message> items) {
        messages.clear();
        messages.addAll(items);
        statusVisible = false;
        streaming = false;
        重建可见索引();
        notifyDataSetChanged();
    }

    public void clear() {
        messages.clear();
        可见源索引.clear();
        statusVisible = false;
        streaming = false;
        notifyDataSetChanged();
    }

    public void add(Message message) {
        messages.add(message);
        if (!message.processHidden) {
            可见源索引.add(messages.size() - 1);
            notifyItemInserted(可见源索引.size() - 1);
        }
    }

    private void 重建可见索引() {
        可见源索引.clear();
        for (int 索引 = 0; 索引 < messages.size(); 索引++) {
            if (!messages.get(索引).processHidden) {
                可见源索引.add(索引);
            }
        }
    }

    private int 源索引(int 可见位置) {
        if (可见位置 >= 0 && 可见位置 < 可见源索引.size()) {
            return 可见源索引.get(可见位置);
        }
        return -1;
    }

    private int 可见位置(int 源下标) {
        for (int 位置 = 0; 位置 < 可见源索引.size(); 位置++) {
            if (可见源索引.get(位置) == 源下标) {
                return 位置;
            }
        }
        return -1;
    }

    public void update(int index) {
        int 位置 = 可见位置(index);
        if (位置 >= 0) {
            notifyItemChanged(位置);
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
                notifyItemRemoved(可见源索引.size());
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
            notifyItemChanged(可见源索引.size());
        } else {
            notifyItemInserted(可见源索引.size());
        }
    }

    public int size() {
        return messages.size();
    }

    public int totalSize() {
        return 可见源索引.size() + (statusVisible ? 1 : 0);
    }

    public Message get(int index) {
        return messages.get(index);
    }

    @Override
    public int getItemViewType(int position) {
        if (position >= 可见源索引.size()) {
            return TYPE_STATUS;
        }
        return messages.get(源索引(position)).role;
    }

    @NonNull
    @Override
    public Holder onCreateViewHolder(@NonNull ViewGroup parent, int viewType) {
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
            return new Holder(row, null, label, label, TYPE_STATUS);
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

            Holder holder = new Holder(row, card, null, body, viewType);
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
            Holder assistantHolder = new Holder(row, null, null, body, viewType);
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
            Holder 过程Holder = new Holder(row, card, title,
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
            Holder 摘要Holder = new Holder(row, card, title,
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
        return new Holder(row, card, title, body, viewType);
    }

    private MaterialCardView card(float radiusDp, int color) {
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

    private MaterialCardView 用户气泡() {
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

    private ImageButton 小图标(int 图标, String 描述) {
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

    private TextView 徽标文字(String 符号, int 颜色) {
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

    private TextView bodyText(float sp, int color) {
        TextView body = new TextView(context);
        body.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        body.setTextColor(color);
        body.setIncludeFontPadding(true);
        body.setLineSpacing(0, 1.22f);
        body.setTextIsSelectable(true);
        return body;
    }

    @Override
    public void onBindViewHolder(@NonNull Holder holder, int position) {
        if (position >= 可见源索引.size()) {
            holder.title.setText(statusText);
            return;
        }
        int 源下标 = 源索引(position);
        Message message = messages.get(源下标);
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
                        : (int) ((过程 ? 5 : 18) * context.getResources()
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
                    (message.过程展开 ? "⌄" : "›"));
            holder.body.setVisibility(View.GONE);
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
                holder.card.setCardBackgroundColor(container);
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
            int 增加 = 0;
            int 删除 = 0;
            for (Message.FileChange 文件 : message.changes) {
                增加 += 文件.added;
                删除 += 文件.removed;
            }
            holder.title.setText("本轮修改 " + message.changes.size()
                    + " 个文件  " + (message.expanded ? "⌄" : "›"));
            holder.stats.setText(增减文本(增加, 删除));
            if (holder.card != null) {
                holder.card.setCardBackgroundColor(container);
                holder.card.setOnClickListener(v -> {
                    message.expanded = !message.expanded;
                    int 位置 = holder.getBindingAdapterPosition();
                    if (位置 != RecyclerView.NO_POSITION) {
                        notifyItemChanged(位置);
                    }
                });
            }
            if (holder.files != null) {
                if (!message.expanded) {
                    if (holder.files.getChildCount() > 0) {
                        holder.files.removeAllViews();
                    }
                    holder.files.setVisibility(View.GONE);
                } else {
                    holder.files.setVisibility(View.VISIBLE);
                    填充文件摘要(holder.files, message);
                }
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
                    int 次要色 = UiStyle.透明度(userText, 0.7f);
                    float density = context.getResources()
                            .getDisplayMetrics().density;
                    for (Message.Attachment 附件 : message.attachments) {
                        View 行 = AttachmentPreview.创建行(context,
                                附件.path, 附件.mime, 附件.name,
                                userText, 次要色, 附件预览监听);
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
                        请求操作监听.onRequestAction(源索引(位置), holder.action);
                    }
                });
            }
            boolean 最后一条用户消息 = true;
            for (int 索引 = 源下标 + 1; 索引 < messages.size(); 索引++) {
                if (messages.get(索引).role == Message.USER) {
                    最后一条用户消息 = false;
                    break;
                }
            }
            if (holder.actions != null) {
                holder.actions.setVisibility(View.VISIBLE);
            }
            if (holder.regen != null) {
                holder.regen.setVisibility(最后一条用户消息
                        ? View.VISIBLE : View.GONE);
                holder.regen.setOnClickListener(v -> {
                    int 位置 = holder.getBindingAdapterPosition();
                    if (位置 != RecyclerView.NO_POSITION &&
                            重新生成监听 != null) {
                        重新生成监听.onRegenerate(源索引(位置));
                    }
                });
            }
            holder.body.setMaxWidth((int) (context.getResources()
                    .getDisplayMetrics().widthPixels * 0.78f));
            holder.body.setPadding((int) (16 * 密度),
                    (int) (11 * 密度), (int) (16 * 密度),
                    (int) (11 * 密度));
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
                message.role == Message.REASONING;
        String 标题 = message.title;
        if (message.role == Message.DIFF) {
            标题 += "  ›";
        } else if (可折叠) {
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
            holder.body.setText(DiffHighlighter.渲染(message, 12));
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
                    : (message.role == Message.REASONING ? 3 : 8);
            holder.body.setMaxLines(message.expanded ? Integer.MAX_VALUE :
                    折叠行数);
            holder.body.setEllipsize(message.expanded ? null :
                    TextUtils.TruncateAt.END);
        }
        if (message.role == Message.DIFF) {
            /* 差异只展示前 12 行预览，完整内容进虚拟化面板，避免大文件
             * 在滚动重绑时反复测量上万个字。 */
            holder.body.setTextIsSelectable(false);
            holder.body.setMaxLines(12);
            holder.body.setEllipsize(TextUtils.TruncateAt.END);
        }
        if (holder.card != null) {
            holder.card.setCardBackgroundColor(message.role == Message.ERROR
                    ? errorContainer : container);
            if (message.role == Message.DIFF) {
                holder.card.setOnClickListener(v -> 打开差异(message));
                holder.card.setOnLongClickListener(v -> {
                    复制消息(message);
                    return true;
                });
            } else if (可折叠) {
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

    private void 打开差异(Message message) {
        String 差异 = message.rawDiff == null || message.rawDiff.isEmpty()
                ? message.content : message.rawDiff;
        new DiffSheet(context, message.path == null ? "" : message.path,
                差异).show();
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

        int 总步数 = 摘要.过程索引.size();
        int 起始 = Math.max(0, 总步数 - 120);
        if (起始 > 0) {
            float 密度 = context.getResources().getDisplayMetrics().density;
            TextView 省略 = new TextView(context);
            省略.setText("前面还有 " + 起始 + " 步，完整轨迹见轨迹面板");
            省略.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            省略.setTextColor(onSurfaceVariant);
            省略.setPadding(0, (int) (2 * 密度), 0, (int) (4 * 密度));
            容器.addView(省略);
        }
        for (int 序号 = 起始; 序号 < 总步数; 序号++) {
            int 索引 = 摘要.过程索引.get(序号);
            if (索引 < 0 || 索引 >= messages.size()) {
                continue;
            }
            Message 消息 = messages.get(索引);
            if (消息.role == Message.REASONING) {
                if (TextUtils.isEmpty(消息.content)) {
                    continue;
                }
                添加过程行(容器, 消息, "✦", primary, onSurfaceVariant,
                        "思考", 首行(消息.content), true,
                        () -> 消息.content, false);
            } else if (消息.role == Message.TOOL) {
                添加工具过程行(容器, 消息, 配对.get(消息));
            } else if (消息.role == Message.TOOL_OUTPUT) {
                if (已配对输出.contains(消息) ||
                        TextUtils.isEmpty(消息.content)) {
                    continue;
                }
                添加过程行(容器, 消息, "⇩", primary, onSurfaceVariant,
                        "工具输出", 首行(消息.content), true,
                        () -> ToolOutputRenderer.渲染(context, 消息.content),
                        true);
            } else if (消息.role == Message.ASSISTANT) {
                if (TextUtils.isEmpty(消息.content)) {
                    continue;
                }
                添加过程行(容器, 消息, "✎", onSurfaceVariant,
                        onSurfaceVariant, "回复", 首行(消息.content), true,
                        () -> 消息.content, false);
            } else if (消息.role == Message.DIFF) {
                添加差异行(容器, 消息);
            }
        }
    }

    /** 差异行只做入口，完整 diff 打开独立面板。 */
    private void 添加差异行(LinearLayout 容器, Message 差异) {
        float 密度 = context.getResources().getDisplayMetrics().density;
        LinearLayout 行 = new LinearLayout(context);
        行.setOrientation(LinearLayout.HORIZONTAL);
        行.setGravity(Gravity.CENTER_VERTICAL);
        行.setMinimumHeight((int) (28 * 密度));
        行.setPadding(0, (int) 密度, 0, (int) 密度);
        TypedValue 背景 = new TypedValue();
        if (context.getTheme().resolveAttribute(
                android.R.attr.selectableItemBackground, 背景, true)) {
            行.setBackgroundResource(背景.resourceId);
        }

        TextView 图标 = 徽标文字("±", tertiary);
        行.addView(图标, new LinearLayout.LayoutParams(
                (int) (20 * 密度), (int) (20 * 密度)));

        TextView 标题 = new TextView(context);
        标题.setText(差异.title);
        标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        标题.setTypeface(Typeface.create("sans-serif-medium",
                Typeface.NORMAL));
        标题.setTextColor(tertiary);
        标题.setSingleLine(true);
        标题.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        LinearLayout.LayoutParams 标题参数 = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        标题参数.setMarginStart((int) (8 * 密度));
        行.addView(标题, 标题参数);

        if (差异.durationMs >= 0) {
            TextView 耗时 = UiStyle.文本(context,
                    TraceEntry.formatDuration(差异.durationMs), 10f,
                    UiStyle.透明度(onSurfaceVariant, 0.8f));
            耗时.setSingleLine(true);
            LinearLayout.LayoutParams 耗时参数 =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            耗时参数.setMarginStart((int) (6 * 密度));
            行.addView(耗时, 耗时参数);
        }

        TextView 箭头 = UiStyle.文本(context, "›", 12f, onSurfaceVariant);
        LinearLayout.LayoutParams 箭头参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        箭头参数.setMarginStart((int) (4 * 密度));
        行.addView(箭头, 箭头参数);

        行.setOnClickListener(v -> 打开差异(差异));
        容器.addView(行, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    private void 添加工具过程行(LinearLayout 容器, Message 工具, Message 输出) {        boolean 有详情 = !TextUtils.isEmpty(工具.details) ||
                (输出 != null && !TextUtils.isEmpty(输出.content));
        String 标题 = TextUtils.isEmpty(工具.title) ? "工具" : 工具.title;
        String 摘要 = 工具.details == null ? "" : 工具.details;
        添加过程行(容器, 工具, "⚙", primary, primary, 标题, 摘要,
                有详情, () -> {
                    SpannableStringBuilder 详情 = new SpannableStringBuilder();
                    if (!TextUtils.isEmpty(工具.details)) {
                        详情.append("参数\n").append(工具.details);
                    }
                    if (输出 != null && !TextUtils.isEmpty(输出.content)) {
                        if (详情.length() > 0) {
                            详情.append("\n\n");
                        }
                        详情.append("结果\n").append(
                                ToolOutputRenderer.渲染(context,
                                        输出.content));
                    }
                    return 详情.length() > 0 ? 详情 : "（无输出）";
                }, true);
    }

    private void 添加过程行(LinearLayout 容器, Message 来源, String 图标,
                            int 图标色, int 标题色, String 标题,
                            String 摘要, boolean 有详情,
                            Supplier<CharSequence> 详情供应, boolean 等宽) {
        float density = context.getResources().getDisplayMetrics().density;
        LinearLayout 行 = new LinearLayout(context);
        行.setOrientation(LinearLayout.VERTICAL);
        行.setPadding(0, (int) (1 * density), 0, (int) (1 * density));

        LinearLayout 头 = new LinearLayout(context);
        头.setOrientation(LinearLayout.HORIZONTAL);
        头.setGravity(Gravity.CENTER_VERTICAL);
        头.setMinimumHeight((int) (28 * density));
        TypedValue 背景 = new TypedValue();
        if (有详情 && context.getTheme().resolveAttribute(
                android.R.attr.selectableItemBackground, 背景, true)) {
            头.setBackgroundResource(背景.resourceId);
        }

        TextView 图标视图 = new TextView(context);
        图标视图.setText(图标);
        图标视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 9.5f);
        图标视图.setTextColor(图标色);
        图标视图.setIncludeFontPadding(false);
        圆形徽标(图标视图, 图标色);
        头.addView(图标视图, new LinearLayout.LayoutParams(
                (int) (20 * density), (int) (20 * density)));

        TextView 标题视图 = new TextView(context);
        标题视图.setText(标题);
        标题视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        标题视图.setTypeface(Typeface.create("sans-serif-medium",
                Typeface.NORMAL));
        标题视图.setTextColor(标题色);
        标题视图.setSingleLine(true);
        标题视图.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        标题视图.setMaxWidth((int) (context.getResources()
                .getDisplayMetrics().widthPixels * 0.38f));
        LinearLayout.LayoutParams 标题参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        标题参数.setMarginStart((int) (8 * density));
        头.addView(标题视图, 标题参数);

        TextView 摘要视图 = new TextView(context);
        摘要视图.setText(摘要 == null ? "" : 摘要);
        摘要视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        摘要视图.setTextColor(onSurfaceVariant);
        摘要视图.setSingleLine(true);
        摘要视图.setEllipsize(TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams 摘要参数 = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        摘要参数.setMarginStart((int) (7 * density));
        头.addView(摘要视图, 摘要参数);
        if (TextUtils.isEmpty(摘要)) {
            摘要视图.setVisibility(View.GONE);
        }

        if (来源.durationMs >= 0) {
            TextView 耗时视图 = new TextView(context);
            耗时视图.setText(TraceEntry.formatDuration(来源.durationMs));
            耗时视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
            耗时视图.setTextColor(UiStyle.透明度(onSurfaceVariant, 0.8f));
            耗时视图.setSingleLine(true);
            LinearLayout.LayoutParams 耗时参数 =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            耗时参数.setMarginStart((int) (6 * density));
            头.addView(耗时视图, 耗时参数);
        }

        TextView 箭头 = new TextView(context);
        箭头.setText(来源.expanded ? "⌄" : "›");
        箭头.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        箭头.setTextColor(onSurfaceVariant);
        箭头.setVisibility(有详情 ? View.VISIBLE : View.GONE);
        LinearLayout.LayoutParams 箭头参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        箭头参数.setMarginStart((int) (4 * density));
        头.addView(箭头, 箭头参数);

        行.addView(头, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView 详情视图 = new TextView(context);
        详情视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        详情视图.setTextColor(等宽 ? onSurface : onSurfaceVariant);
        详情视图.setLineSpacing(0, 1.18f);
        LinearLayout.LayoutParams 详情参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        详情参数.topMargin = (int) (2 * density);
        详情参数.bottomMargin = (int) (4 * density);
        if (等宽) {
            详情视图.setTypeface(Typeface.MONOSPACE);
            详情视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            详情视图.setBackground(UiStyle.描边圆角(context, codeSurface,
                    UiStyle.透明度(outline, 0.7f), 10f, 1f));
            详情视图.setPadding((int) (10 * density),
                    (int) (8 * density), (int) (10 * density),
                    (int) (8 * density));
        } else {
            详情视图.setPadding((int) (28 * density), 0, 0, 0);
        }
        if (来源.expanded && 有详情) {
            详情视图.setText(详情供应.get());
        }
        详情视图.setVisibility(来源.expanded && 有详情
                ? View.VISIBLE : View.GONE);
        行.addView(详情视图, 详情参数);

        if (有详情) {
            头.setOnClickListener(v -> {
                来源.expanded = !来源.expanded;
                if (来源.expanded && 详情视图.length() == 0) {
                    详情视图.setText(详情供应.get());
                }
                详情视图.setVisibility(来源.expanded
                        ? View.VISIBLE : View.GONE);
                箭头.setText(来源.expanded ? "⌄" : "›");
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


    private void 圆形徽标(TextView 视图, int 颜色) {
        GradientDrawable 背景 = new GradientDrawable();
        背景.setShape(GradientDrawable.OVAL);
        背景.setColor(UiStyle.透明度(颜色, 0.14f));
        视图.setBackground(背景);
        视图.setGravity(Gravity.CENTER);
    }

    private void 代码背景(TextView 视图) {
        视图.setBackground(UiStyle.描边圆角(context, codeSurface,
                UiStyle.透明度(outline, 0.8f), 10f, 1f));
        视图.setPadding((int) (10 * 密度), (int) (8 * 密度),
                (int) (10 * 密度), (int) (8 * 密度));
    }

    private CharSequence 增减文本(int 增加, int 删除) {
        SpannableStringBuilder 文本 = new SpannableStringBuilder();
        if (增加 > 0) {
            int 起点 = 文本.length();
            文本.append("+").append(String.valueOf(增加));
            文本.setSpan(new android.text.style.ForegroundColorSpan(
                            context.getColor(R.color.chat_diff_add)),
                    起点, 文本.length(),
                    android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        if (删除 > 0) {
            if (文本.length() > 0) {
                文本.append("  ");
            }
            int 起点 = 文本.length();
            文本.append("-").append(String.valueOf(删除));
            文本.setSpan(new android.text.style.ForegroundColorSpan(
                            context.getColor(R.color.chat_diff_remove)),
                    起点, 文本.length(),
                    android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        return 文本;
    }

    /** 本轮修改：只列文件行；完整差异进独立面板按行虚拟化，避免大文件卡顿。 */
    private void 填充文件摘要(LinearLayout 容器, Message 摘要) {
        容器.removeAllViews();
        float density = context.getResources().getDisplayMetrics().density;
        for (int 序号 = 0; 序号 < 摘要.changes.size(); 序号++) {
            Message.FileChange 文件 = 摘要.changes.get(序号);
            LinearLayout 行 = new LinearLayout(context);
            行.setOrientation(LinearLayout.HORIZONTAL);
            行.setGravity(Gravity.CENTER_VERTICAL);
            行.setMinimumHeight((int) (42 * density));
            行.setPadding((int) (2 * density), (int) (4 * density),
                    (int) (2 * density), (int) (4 * density));
            行.setClickable(true);
            行.setFocusable(true);
            TypedValue 背景 = new TypedValue();
            if (context.getTheme().resolveAttribute(
                    android.R.attr.selectableItemBackground, 背景, true)) {
                行.setBackgroundResource(背景.resourceId);
            }

            TextView 路径 = new TextView(context);
            路径.setText(文件.path);
            路径.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            路径.setTypeface(Typeface.MONOSPACE);
            路径.setTextColor(onSurface);
            路径.setSingleLine(true);
            路径.setEllipsize(TextUtils.TruncateAt.MIDDLE);
            行.addView(路径, new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            if (文件.已还原) {
                TextView 还原 = UiStyle.文本(context, "已还原", 9.5f,
                        onSurfaceVariant);
                还原.setPadding((int) (6 * density), (int) (2 * density),
                        (int) (6 * density), (int) (2 * density));
                还原.setBackground(UiStyle.圆角(context,
                        UiStyle.透明度(onSurfaceVariant, 0.12f), 99f));
                LinearLayout.LayoutParams 还原参数 =
                        new LinearLayout.LayoutParams(
                                ViewGroup.LayoutParams.WRAP_CONTENT,
                                ViewGroup.LayoutParams.WRAP_CONTENT);
                还原参数.setMarginStart((int) (8 * density));
                行.addView(还原, 还原参数);
            }

            TextView 统计 = new TextView(context);
            统计.setText(增减文本(文件.added, 文件.removed));
            统计.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            统计.setIncludeFontPadding(false);
            LinearLayout.LayoutParams 统计参数 =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            统计参数.setMarginStart((int) (10 * density));
            行.addView(统计, 统计参数);

            TextView 箭头 = UiStyle.文本(context, "›", 14f, onSurfaceVariant);
            LinearLayout.LayoutParams 箭头参数 =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            箭头参数.setMarginStart((int) (6 * density));
            行.addView(箭头, 箭头参数);

            行.setOnClickListener(v -> {
                if (文件.diff.isEmpty()) {
                    android.widget.Toast.makeText(context, "该文件没有保存差异",
                            android.widget.Toast.LENGTH_SHORT).show();
                    return;
                }
                new DiffSheet(context, 文件).show();
            });
            容器.addView(行, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));

            if (序号 + 1 < 摘要.changes.size()) {
                View 分隔 = new View(context);
                分隔.setBackgroundColor(UiStyle.透明度(
                        UiStyle.描边色(context), 0.6f));
                容器.addView(分隔, new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        Math.max(1, (int) density)));
            }
        }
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
        return 可见源索引.size() + (statusVisible ? 1 : 0);
    }

    /** 助手正文用单 TextView 渲染，表格在同一条文本里排成网格。 */
    private MarkdownBodyView 创建Markdown正文() {
        MarkdownBodyView body = new MarkdownBodyView(context, markwon);
        body.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        body.setTextColor(onSurface);
        body.setIncludeFontPadding(true);
        body.setLineSpacing(0, 1.24f);
        body.setTextIsSelectable(true);
        body.setPadding(0, 0, 0, (int) (6 * 密度));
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
        LinearLayout actions;
        LinearLayout timeline;
        LinearLayout files;
        TextView stats;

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
