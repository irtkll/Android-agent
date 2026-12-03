package dev.androidagent;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import com.google.android.material.bottomsheet.BottomSheetBehavior;
import com.google.android.material.bottomsheet.BottomSheetDialog;
import com.google.android.material.card.MaterialCardView;
import com.google.android.material.color.MaterialColors;

import org.json.JSONArray;
import org.json.JSONObject;

import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** 后台任务面板：轮询 jobs 服务，显示状态、增量输出和终止入口。 */
public final class JobsSheet {
    private final Context context;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ExecutorService 执行器 = Executors.newSingleThreadExecutor();
    private final Set<String> 展开任务 = new HashSet<>();
    private final Map<String, String> 任务输出 = new HashMap<>();
    private final LinearLayout root;
    private final LinearLayout 列表;
    private final TextView 统计;
    private final TextView 空状态;
    private final ScrollView 滚动;
    private BottomSheetDialog dialog;
    private boolean 刷新中;
    private final Runnable 刷新任务 = this::刷新;

    public JobsSheet(Context context) {
        this.context = context;
        float density = context.getResources().getDisplayMetrics().density;
        int surface = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorSurface, Color.BLACK);
        int onSurface = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE);
        int onSurfaceVariant = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY);
        int primary = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorPrimary, Color.WHITE);

        root = new LinearLayout(context);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.TRANSPARENT);
        root.addView(UiStyle.拖拽条(context));

        LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.VERTICAL);
        header.setPadding((int) (20 * density), (int) (8 * density),
                (int) (12 * density), (int) (2 * density));
        root.addView(header, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout 标题行 = new LinearLayout(context);
        标题行.setOrientation(LinearLayout.HORIZONTAL);
        标题行.setGravity(Gravity.CENTER_VERTICAL);
        header.addView(标题行);

        LinearLayout titles = new LinearLayout(context);
        titles.setOrientation(LinearLayout.VERTICAL);
        标题行.addView(titles, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView title = UiStyle.中粗(context, "后台任务", 19f, onSurface);
        titles.addView(title);

        TextView subtitle = UiStyle.文本(context,
                "shell_run background=true", 12f, onSurfaceVariant);
        titles.addView(subtitle);

        android.widget.ImageButton refresh = UiStyle.图标按钮(context,
                R.drawable.ic_refresh, onSurfaceVariant, "刷新");
        refresh.setOnClickListener(v -> 刷新());
        标题行.addView(refresh, new LinearLayout.LayoutParams(
                (int) (36 * density), (int) (36 * density)));

        android.widget.ImageButton close = UiStyle.图标按钮(context,
                R.drawable.ic_close, onSurfaceVariant, "关闭");
        close.setOnClickListener(v -> dismiss());
        标题行.addView(close, new LinearLayout.LayoutParams(
                (int) (36 * density), (int) (36 * density)));

        统计 = UiStyle.文本(context, "", 11.5f, onSurfaceVariant);
        统计.setPadding((int) (20 * density), (int) (4 * density),
                (int) (20 * density), (int) (6 * density));
        root.addView(统计, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        FrameLayout container = new FrameLayout(context);
        root.addView(container, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        滚动 = new ScrollView(context);
        滚动.setFillViewport(true);
        列表 = new LinearLayout(context);
        列表.setOrientation(LinearLayout.VERTICAL);
        列表.setPadding((int) (16 * density), (int) (2 * density),
                (int) (16 * density), (int) (20 * density));
        滚动.addView(列表, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        container.addView(滚动, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));

        空状态 = new TextView(context);
        空状态.setText("还没有后台任务。\n让模型用 shell_run background=true 启动。");
        空状态.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        空状态.setTextColor(onSurfaceVariant);
        空状态.setGravity(Gravity.CENTER);
        空状态.setLineSpacing(0, 1.3f);
        空状态.setPadding((int) (32 * density), 0, (int) (32 * density), 0);
        container.addView(空状态, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.CENTER));
    }

    public void show() {
        if (isShowing()) {
            return;
        }
        dialog = new BottomSheetDialog(context);
        dialog.setContentView(root);
        if (dialog.getWindow() != null) {
            dialog.getWindow().setDimAmount(0.6f);
        }
        dialog.setOnShowListener(v -> {
            FrameLayout sheet = dialog.findViewById(
                    com.google.android.material.R.id.design_bottom_sheet);
            if (sheet == null) {
                return;
            }
            ViewGroup.LayoutParams params = sheet.getLayoutParams();
            params.height = (int) (context.getResources()
                    .getDisplayMetrics().heightPixels * 0.85f);
            sheet.setLayoutParams(params);
            BottomSheetBehavior<FrameLayout> behavior =
                    BottomSheetBehavior.from(sheet);
            behavior.setHideable(true);
            behavior.setDraggable(false);
            behavior.setState(BottomSheetBehavior.STATE_EXPANDED);
            behavior.setSkipCollapsed(true);
            UiStyle.样式面板(sheet, context);
        });
        dialog.setOnDismissListener(d -> {
            main.removeCallbacks(刷新任务);
            执行器.shutdownNow();
            dialog = null;
        });
        dialog.show();
        面板返回.绑定(dialog);
        刷新();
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

    private void 刷新() {
        if (刷新中 || !isShowing()) {
            return;
        }
        刷新中 = true;
        main.removeCallbacks(刷新任务);
        List<String> 展开 = new ArrayList<>(展开任务);
        执行器.execute(() -> {
            String JSON = "[]";
            Map<String, String> 输出 = new HashMap<>();
            try {
                String 当前 = AgentBridge.nativeJobs();
                if (当前 != null && !当前.isEmpty()) {
                    JSON = 当前;
                }
                for (String 标识 : 展开) {
                    String 文本 = AgentBridge.nativeJobOutput(标识, 0);
                    if (文本 != null) {
                        输出.put(标识, 文本);
                    }
                }
            } catch (Throwable 忽略) {
            }
            final String 任务JSON = JSON;
            final Map<String, String> 本次输出 = 输出;
            main.post(() -> {
                刷新中 = false;
                if (!isShowing()) {
                    return;
                }
                渲染(任务JSON, 本次输出);
                main.postDelayed(刷新任务, 2000);
            });
        });
    }

    private void 渲染(String JSON, Map<String, String> 输出) {
        int 滚动位置 = 滚动.getScrollY();
        列表.removeAllViews();
        任务输出.clear();
        任务输出.putAll(输出);
        JSONArray 数组 = null;
        try {
            数组 = new JSONArray(JSON == null || JSON.isEmpty() ? "[]" : JSON);
        } catch (Exception 忽略) {
        }
        int 数量 = 数组 == null ? 0 : 数组.length();
        int 运行中 = 0;
        for (int 索引 = 0; 索引 < 数量; 索引++) {
            JSONObject 任务 = 数组.optJSONObject(索引);
            if (任务 == null) {
                continue;
            }
            if (任务.optBoolean("running", false)) {
                运行中++;
            }
            列表.addView(构建任务(任务));
        }
        统计.setText(数量 == 0
                ? "暂无任务"
                : 数量 + " 个任务" + (运行中 > 0 ? "  ·  " + 运行中 + " 个运行中" : ""));
        空状态.setVisibility(数量 == 0 ? View.VISIBLE : View.GONE);
        滚动.setVisibility(数量 == 0 ? View.GONE : View.VISIBLE);
        滚动.post(() -> 滚动.scrollTo(0, 滚动位置));
    }

    private View 构建任务(JSONObject 任务) {
        float density = context.getResources().getDisplayMetrics().density;
        int 卡片色 = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorSurfaceContainer,
                0xFF12171D);
        int onSurface = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE);
        int onSurfaceVariant = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY);
        int primary = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorPrimary, Color.WHITE);
        int error = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorError, Color.RED);
        int 成功色 = context.getColor(R.color.chat_diff_add);
        int 警告色 = MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorTertiary, 0xFFF4C77B);

        String 标识 = 任务.optString("id", "");
        boolean 运行中 = 任务.optBoolean("running", false);
        boolean 已取消 = 任务.optBoolean("cancelled", false);
        boolean 已完成 = 任务.optBoolean("completed", false);
        int 退出码 = 任务.optInt("exit_code", -1);
        String 状态;
        int 状态色;
        if (运行中) {
            状态 = "运行中";
            状态色 = 警告色;
        } else if (已取消) {
            状态 = "已取消";
            状态色 = 警告色;
        } else if (已完成 && 退出码 == 0) {
            状态 = "完成";
            状态色 = 成功色;
        } else if (已完成) {
            状态 = "失败";
            状态色 = error;
        } else {
            状态 = "未知";
            状态色 = onSurfaceVariant;
        }

        MaterialCardView card = new MaterialCardView(context);
        card.setRadius(16 * density);
        card.setCardElevation(0);
        card.setStrokeWidth(0);
        card.setUseCompatPadding(false);
        card.setPreventCornerOverlap(false);
        card.setContentPadding(0, 0, 0, 0);
        card.setCardBackgroundColor(卡片色);
        LinearLayout content = new LinearLayout(context);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding((int) (14 * density), (int) (10 * density),
                (int) (14 * density), (int) (10 * density));
        card.addView(content);

        LinearLayout 头 = new LinearLayout(context);
        头.setOrientation(LinearLayout.HORIZONTAL);
        头.setGravity(Gravity.CENTER_VERTICAL);
        content.addView(头);

        TextView 状态视图 = new TextView(context);
        状态视图.setText(状态);
        状态视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        状态视图.setTypeface(Typeface.create("sans-serif-medium",
                Typeface.NORMAL));
        状态视图.setTextColor(状态色);
        状态视图.setPadding((int) (8 * density), (int) (3 * density),
                (int) (8 * density), (int) (3 * density));
        状态视图.setBackground(UiStyle.圆角(context,
                UiStyle.透明度(状态色, 0.14f), 99f));
        头.addView(状态视图, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView 标题 = new TextView(context);
        String 命令 = 任务.optString("command", "");
        int 换行 = 命令.indexOf('\n');
        if (换行 >= 0) {
            命令 = 命令.substring(0, 换行);
        }
        标题.setText(TextUtils.isEmpty(命令) ? "（无命令）" : 命令);
        标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        标题.setTextColor(onSurface);
        标题.setSingleLine(true);
        标题.setEllipsize(TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams 标题参数 = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        标题参数.setMarginStart((int) (8 * density));
        头.addView(标题, 标题参数);

        long 开始 = 任务.optLong("started_ms", 0);
        long 结束 = 任务.optLong("ended_ms", 0);
        long 时长 = 任务.optLong("duration_ms", 0);
        if (时长 <= 0 && 开始 > 0) {
            时长 = (结束 > 0 ? 结束 : System.currentTimeMillis()) - 开始;
        }
        TextView 时耗 = new TextView(context);
        时耗.setText(TraceEntry.formatDuration(Math.max(0, 时长)));
        时耗.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        时耗.setTextColor(onSurfaceVariant);
        头.addView(时耗);

        TextView 详情 = new TextView(context);
        String 详情文本 = 标识;
        if (退出码 >= 0) {
            详情文本 += "  ·  exit " + 退出码;
        }
        if (开始 > 0) {
            详情文本 += "  ·  " + new SimpleDateFormat(
                    "MM-dd HH:mm:ss", Locale.US).format(new Date(开始));
        }
        详情.setText(详情文本);
        详情.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        详情.setTextColor(onSurfaceVariant);
        详情.setPadding(0, (int) (3 * density), 0, 0);
        content.addView(详情);

        boolean 展开 = 展开任务.contains(标识);
        LinearLayout 操作 = new LinearLayout(context);
        操作.setOrientation(LinearLayout.HORIZONTAL);
        操作.setPadding(0, (int) (4 * density), 0, 0);
        content.addView(操作);

        TextView 输出按钮 = 动作按钮(展开 ? "收起" : "输出", primary);
        输出按钮.setOnClickListener(v -> {
            if (展开任务.contains(标识)) {
                展开任务.remove(标识);
            } else {
                展开任务.add(标识);
            }
            刷新();
        });
        操作.addView(输出按钮);

        if (运行中) {
            TextView 终止按钮 = 动作按钮("终止", error);
            终止按钮.setOnClickListener(v -> {
                执行器.execute(() -> {
                    boolean 成功 = AgentBridge.nativeJobKill(标识);
                    main.post(() -> {
                        Toast.makeText(context, 成功
                                ? "已终止后台任务" : "终止失败",
                                Toast.LENGTH_SHORT).show();
                        刷新();
                    });
                });
            });
            操作.addView(终止按钮);
        }

        if (展开) {
            TextView 输出视图 = new TextView(context);
            输出视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            输出视图.setTextColor(onSurface);
            输出视图.setTypeface(Typeface.MONOSPACE);
            输出视图.setLineSpacing(0, 1.2f);
            输出视图.setBackground(UiStyle.描边圆角(context,
                    context.getColor(R.color.chat_code_surface),
                    UiStyle.透明度(onSurfaceVariant, 0.2f), 10f, 1f));
            输出视图.setPadding((int) (10 * density), (int) (8 * density),
                    (int) (10 * density), (int) (8 * density));
            LinearLayout.LayoutParams 输出参数 =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.MATCH_PARENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            输出参数.topMargin = (int) (4 * density);
            String 原始 = 任务输出.get(标识);
            String 文本 = "加载输出…";
            if (原始 != null) {
                try {
                    JSONObject 输出对象 = new JSONObject(原始);
                    if (输出对象.has("error")) {
                        文本 = "读取失败：" + 输出对象.optString("error");
                    } else {
                        文本 = 输出对象.optString("output", "");
                        if (文本.isEmpty()) {
                            文本 = "（暂无输出）";
                        } else {
                            文本 = ToolOutputRenderer.渲染(context, 文本)
                                    .toString();
                        }
                    }
                } catch (Exception 忽略) {
                }
            }
            输出视图.setText(文本);
            输出视图.setMaxLines(80);
            输出视图.setEllipsize(TextUtils.TruncateAt.END);
            content.addView(输出视图, 输出参数);
        }

        LinearLayout.LayoutParams 卡片参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        卡片参数.bottomMargin = (int) (8 * density);
        card.setLayoutParams(卡片参数);
        return card;
    }

    private TextView 动作按钮(String 文本, int 颜色) {
        float density = context.getResources().getDisplayMetrics().density;
        TextView 按钮 = new TextView(context);
        按钮.setText(文本);
        按钮.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        按钮.setTextColor(颜色);
        按钮.setPadding((int) (8 * density), (int) (5 * density),
                (int) (8 * density), (int) (5 * density));
        TypedValue 背景 = new TypedValue();
        if (context.getTheme().resolveAttribute(
                android.R.attr.selectableItemBackground, 背景, true)) {
            按钮.setBackgroundResource(背景.resourceId);
        }
        按钮.setClickable(true);
        LinearLayout.LayoutParams 参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        参数.setMarginEnd((int) (4 * density));
        按钮.setLayoutParams(参数);
        return 按钮;
    }
}
