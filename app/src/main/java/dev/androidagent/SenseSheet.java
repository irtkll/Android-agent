package dev.androidagent;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import com.google.android.material.bottomsheet.BottomSheetBehavior;
import com.google.android.material.bottomsheet.BottomSheetDialog;
import com.google.android.material.color.MaterialColors;

import org.json.JSONObject;

/** 设备感知面板：实时展示 device.sense 最近采集到的事件和状态。 */
public final class SenseSheet {
    private final Context context;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final LinearLayout root;
    private final TextView 内容;
    private final TextView 状态;
    private final ScrollView 滚动;
    private BottomSheetDialog dialog;
    private boolean 刷新中;
    private final Runnable 刷新任务 = this::刷新;

    public SenseSheet(Context context) {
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

        LinearLayout root = new LinearLayout(context);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(surface);
        this.root = root;

        LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding((int) (20 * density), (int) (16 * density),
                (int) (20 * density), (int) (4 * density));
        root.addView(header, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout titles = new LinearLayout(context);
        titles.setOrientation(LinearLayout.VERTICAL);
        header.addView(titles, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView title = new TextView(context);
        title.setText("设备感知");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f);
        title.setTextColor(onSurface);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        titles.addView(title);

        TextView subtitle = new TextView(context);
        subtitle.setText("device.sense · 最近采集到的事件");
        subtitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        subtitle.setTextColor(onSurfaceVariant);
        titles.addView(subtitle);

        TextView refresh = new TextView(context);
        refresh.setText("刷新");
        refresh.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        refresh.setTextColor(primary);
        refresh.setPadding((int) (12 * density), (int) (8 * density), 0,
                (int) (8 * density));
        refresh.setOnClickListener(v -> 刷新());
        header.addView(refresh);

        TextView close = new TextView(context);
        close.setText("关闭");
        close.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        close.setTextColor(primary);
        close.setPadding((int) (12 * density), (int) (8 * density), 0,
                (int) (8 * density));
        close.setOnClickListener(v -> dismiss());
        header.addView(close);

        状态 = new TextView(context);
        状态.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        状态.setTextColor(onSurfaceVariant);
        状态.setLineSpacing(0, 1.2f);
        状态.setPadding((int) (20 * density), (int) (2 * density),
                (int) (20 * density), (int) (8 * density));
        root.addView(状态, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        FrameLayout container = new FrameLayout(context);
        root.addView(container, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        滚动 = new ScrollView(context);
        滚动.setFillViewport(true);
        内容 = new TextView(context);
        内容.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        内容.setTextColor(onSurface);
        内容.setTypeface(Typeface.MONOSPACE);
        内容.setLineSpacing(0, 1.25f);
        内容.setTextIsSelectable(true);
        内容.setPadding((int) (16 * density), (int) (4 * density),
                (int) (16 * density), (int) (24 * density));
        滚动.addView(内容, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        container.addView(滚动, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));

        内容.setText("正在读取设备感知事件…");
        状态.setText("每 2.5 秒自动刷新；数据来自 device.sense 插件。");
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
            ViewGroup.LayoutParams params = sheet.getLayoutParams();
            params.height = (int) (context.getResources()
                    .getDisplayMetrics().heightPixels * 0.85f);
            sheet.setLayoutParams(params);
            BottomSheetBehavior<FrameLayout> behavior =
                    BottomSheetBehavior.from(sheet);
            behavior.setHideable(false);
            behavior.setDraggable(false);
            behavior.setState(BottomSheetBehavior.STATE_EXPANDED);
            behavior.setSkipCollapsed(true);
            sheet.setPadding(0, 0, 0, 0);
        });
        dialog.setOnDismissListener(d -> {
            main.removeCallbacks(刷新任务);
            dialog = null;
        });
        dialog.show();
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
        if (!AgentRuntimeHost.senseEnabled(context)) {
            内容.setText("设备感知未开启。\n请在 设置 → 设备感知 打开总开关。");
            状态.setText("关闭状态下不采集，也不读取事件。");
            return;
        }
        刷新中 = true;
        main.removeCallbacks(刷新任务);
        new Thread(() -> {
            String 文本 = "";
            String 错误 = "";
            try {
                String 原始 = AgentBridge.nativeDeviceTool("device_activity",
                        "{\"limit\":50}");
                if (原始 == null) {
                    错误 = "宿主没有返回结果";
                } else {
                    JSONObject 外壳 = new JSONObject(原始);
                    int 结果 = 外壳.optInt("status", -1);
                    if (结果 != 0) {
                        错误 = 外壳.optString("error", "设备感知不可用");
                        if (错误.isEmpty()) {
                            错误 = "设备感知不可用";
                        }
                    } else {
                        文本 = 外壳.optString("text", "");
                    }
                }
            } catch (Throwable 异常) {
                错误 = 异常.getMessage() == null
                        ? "设备感知读取失败" : 异常.getMessage();
            }
            final String 本次文本 = 文本;
            final String 本次错误 = 错误;
            main.post(() -> {
                刷新中 = false;
                if (!isShowing()) {
                    return;
                }
                if (本次错误.isEmpty()) {
                    内容.setText(本次文本.isEmpty()
                            ? "暂无感知事件。" : 本次文本);
                    状态.setText("每 2.5 秒自动刷新；数据来自 device.sense 插件。");
                } else {
                    内容.setText("读取失败：\n" + 本次错误);
                    状态.setText("无法连接 device.sense，请检查插件是否启用。");
                }
                滚动.post(() -> 滚动.fullScroll(View.FOCUS_DOWN));
                main.postDelayed(刷新任务, 2500);
            });
        }, "sense-sheet").start();
    }
}
