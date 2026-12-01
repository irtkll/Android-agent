package dev.androidagent;

import android.content.Context;
import android.graphics.Color;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import androidx.recyclerview.widget.LinearLayoutManager;
import androidx.recyclerview.widget.RecyclerView;

import com.google.android.material.bottomsheet.BottomSheetBehavior;
import com.google.android.material.bottomsheet.BottomSheetDialog;
import com.google.android.material.color.MaterialColors;

import java.util.List;

/** 运行轨迹面板：按时间顺序展示用户回合、模型响应和工具调用。 */
public final class TraceSheet {
    private final Context context;
    private final List<TraceEntry> entries;
    private final String subtitle;
    private final TraceAdapter adapter;
    private final TextView stats;
    private final TextView empty;
    private final RecyclerView recycler;
    private final LinearLayout root;
    private BottomSheetDialog dialog;

    public TraceSheet(Context context, List<TraceEntry> entries,
                      String subtitle, AttachmentPreview.监听 预览监听) {
        this.context = context;
        this.entries = entries;
        this.subtitle = subtitle == null ? "" : subtitle;
        adapter = new TraceAdapter(context, entries, 预览监听);

        int surface = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorSurface, Color.BLACK);
        int onSurface = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE);
        int onSurfaceVariant = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY);
        float density = context.getResources().getDisplayMetrics().density;

        root = new LinearLayout(context);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(surface);

        LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding((int) (20 * density), (int) (16 * density),
                (int) (20 * density), (int) (6 * density));
        root.addView(header, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout titles = new LinearLayout(context);
        titles.setOrientation(LinearLayout.VERTICAL);
        header.addView(titles, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView title = new TextView(context);
        title.setText("运行轨迹");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f);
        title.setTextColor(onSurface);
        title.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        titles.addView(title);

        TextView sub = new TextView(context);
        sub.setText(subtitle);
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        sub.setTextColor(onSurfaceVariant);
        sub.setSingleLine(true);
        sub.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        sub.setPadding(0, (int) (2 * density), 0, 0);
        titles.addView(sub);

        TextView close = new TextView(context);
        close.setText("关闭");
        close.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        close.setTextColor(MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorPrimary, Color.WHITE));
        close.setPadding((int) (12 * density), (int) (8 * density), 0,
                (int) (8 * density));
        close.setOnClickListener(v -> dismiss());
        header.addView(close);

        stats = new TextView(context);
        stats.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        stats.setTextColor(onSurfaceVariant);
        stats.setLineSpacing(0, 1.2f);
        stats.setPadding((int) (20 * density), (int) (3 * density),
                (int) (20 * density), (int) (6 * density));
        root.addView(stats, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        FrameLayout container = new FrameLayout(context);
        root.addView(container, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        recycler = new RecyclerView(context);
        recycler.setLayoutManager(new LinearLayoutManager(context));
        recycler.setAdapter(adapter);
        recycler.setClipToPadding(false);
        recycler.setPadding((int) (16 * density), (int) (2 * density),
                (int) (16 * density), (int) (20 * density));
        recycler.setItemAnimator(null);
        container.addView(recycler, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));

        empty = new TextView(context);
        empty.setText("还没有可展示的轨迹。\n发送一条消息后，模型响应和工具调用会记录在这里。");
        empty.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        empty.setTextColor(onSurfaceVariant);
        empty.setGravity(Gravity.CENTER);
        empty.setLineSpacing(0, 1.3f);
        empty.setPadding((int) (32 * density), 0, (int) (32 * density), 0);
        container.addView(empty, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.CENTER));

        updateSummary();
    }

    public void show() {
        if (isShowing()) {
            return;
        }
        dialog = new BottomSheetDialog(context);
        dialog.setContentView(root);
        dialog.setOnShowListener(v -> {
            FrameLayout sheet = dialog.findViewById(
                    com.google.android.material.R.id.design_bottom_sheet);
            if (sheet == null) {
                return;
            }
            float density = context.getResources()
                    .getDisplayMetrics().density;
            ViewGroup.LayoutParams params = sheet.getLayoutParams();
            params.height = (int) (context.getResources()
                    .getDisplayMetrics().heightPixels * 0.9f);
            sheet.setLayoutParams(params);
            BottomSheetBehavior<FrameLayout> behavior =
                    BottomSheetBehavior.from(sheet);
            behavior.setHideable(false);
            behavior.setDraggable(false);
            behavior.setState(BottomSheetBehavior.STATE_EXPANDED);
            behavior.setSkipCollapsed(true);
            View parent = (View) sheet.getParent();
            if (parent != null) {
                parent.setBackgroundColor(sheet.getContext().getResources()
                        .getColor(android.R.color.transparent));
            }
            sheet.setPadding(0, 0, 0, 0);
        });
        dialog.show();
    }

    public boolean isShowing() {
        return dialog != null && dialog.isShowing();
    }

    public void dismiss() {
        if (dialog != null) {
            dialog.dismiss();
            dialog = null;
        }
    }

    public void refresh() {
        adapter.notifyDataSetChanged();
        updateSummary();
    }

    private void updateSummary() {
        int models = 0;
        int tools = 0;
        long firstTotal = 0;
        int firstCount = 0;
        long transmitTotal = 0;
        int transmitCount = 0;
        long totalTotal = 0;
        int totalCount = 0;
        for (TraceEntry entry : entries) {
            if (entry.type == TraceEntry.MODEL) {
                models++;
                if (entry.hasMetrics() && entry.firstTokenMs > 0) {
                    firstTotal += entry.firstTokenMs;
                    firstCount++;
                }
                if (entry.hasMetrics() && entry.transmitMs > 0) {
                    transmitTotal += entry.transmitMs;
                    transmitCount++;
                }
                long 卡片耗时 = entry.cardDuration();
                if (卡片耗时 > 0) {
                    totalTotal += 卡片耗时;
                    totalCount++;
                }
            } else if (entry.type == TraceEntry.TOOL) {
                tools++;
            }
        }
        StringBuilder 文本 = new StringBuilder();
        文本.append(models).append(" 个模型响应  ·  ")
                .append(tools).append(" 次工具调用");
        if (firstCount > 0) {
            文本.append("\n首 Token 平均 ")
                    .append(TraceEntry.formatDuration(firstTotal / firstCount))
                    .append("（共 ").append(firstCount).append(" 次）");
            文本.append("  ·  传输平均 ")
                    .append(TraceEntry.formatDuration(
                            transmitCount > 0 ? transmitTotal / transmitCount : 0));
            文本.append("  ·  总耗时平均 ")
                    .append(TraceEntry.formatDuration(
                            totalCount > 0 ? totalTotal / totalCount : 0));
        } else {
            文本.append("\n首 Token 计时数据尚未返回");
        }
        stats.setText(文本.toString());
        empty.setVisibility(entries.isEmpty() ? View.VISIBLE : View.GONE);
        recycler.setVisibility(entries.isEmpty() ? View.GONE : View.VISIBLE);
    }
}
