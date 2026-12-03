package dev.androidagent;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.annotation.NonNull;
import androidx.recyclerview.widget.LinearLayoutManager;
import androidx.recyclerview.widget.RecyclerView;

import com.google.android.material.bottomsheet.BottomSheetDialog;

import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * 单文件差异面板：按行交给 RecyclerView 虚拟化，1684 行的 diff 也只会
 * 创建屏幕内的十几行 View，滚动和打开都不再整段铺进一个 TextView。
 */
final class DiffSheet {
    private static final int 上下文 = 0;
    private static final int 新增 = 1;
    private static final int 删除 = 2;
    private static final int 块标题 = 3;
    private static final int 元信息 = 4;

    private static final Pattern 块头 = Pattern.compile(
            "@@ -(\\d+)(?:,\\d+)? \\+(\\d+)(?:,\\d+)? @@");

    private final Context context;
    private final String 路径;
    private final String 差异;
    private BottomSheetDialog dialog;

    DiffSheet(Context context, Message.FileChange 文件) {
        this(context, 文件.path, 文件.diff);
    }

    DiffSheet(Context context, String 路径, String 差异) {
        this.context = context;
        this.路径 = 路径 == null ? "" : 路径;
        this.差异 = 差异 == null ? "" : 差异;
    }

    void show() {
        if (dialog != null && dialog.isShowing()) {
            return;
        }
        float 密度 = context.getResources().getDisplayMetrics().density;
        int onSurface = UiStyle.正文(context);
        int onSurfaceVariant = UiStyle.次要正文(context);
        List<行> 行列表 = 解析(差异);
        int 增加数 = 0;
        int 删除数 = 0;
        int 内容行数 = 0;
        for (行 项 : 行列表) {
            if (项.类型 == 新增) {
                增加数++;
                内容行数++;
            } else if (项.类型 == 删除) {
                删除数++;
                内容行数++;
            } else if (项.类型 == 上下文) {
                内容行数++;
            }
        }

        LinearLayout root = new LinearLayout(context);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.TRANSPARENT);
        root.addView(UiStyle.拖拽条(context));

        LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding((int) (20 * 密度), (int) (8 * 密度),
                (int) (12 * 密度), (int) (4 * 密度));
        root.addView(header, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout titles = new LinearLayout(context);
        titles.setOrientation(LinearLayout.VERTICAL);
        header.addView(titles, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView title = UiStyle.中粗(context, 文件名(路径), 16f, onSurface);
        title.setSingleLine(true);
        title.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        titles.addView(title);

        if (!路径.isEmpty()) {
            TextView sub = UiStyle.文本(context, 路径, 11f, onSurfaceVariant);
            sub.setSingleLine(true);
            sub.setEllipsize(TextUtils.TruncateAt.MIDDLE);
            titles.addView(sub);
        }

        ImageButton copy = UiStyle.图标按钮(context, R.drawable.ic_copy,
                onSurfaceVariant, "复制差异");
        copy.setOnClickListener(v -> 复制(差异));
        header.addView(copy, new LinearLayout.LayoutParams(
                (int) (36 * 密度), (int) (36 * 密度)));

        ImageButton close = UiStyle.图标按钮(context, R.drawable.ic_close,
                onSurfaceVariant, "关闭");
        close.setOnClickListener(v -> dismiss());
        header.addView(close, new LinearLayout.LayoutParams(
                (int) (36 * 密度), (int) (36 * 密度)));

        LinearLayout 统计行 = new LinearLayout(context);
        统计行.setOrientation(LinearLayout.HORIZONTAL);
        统计行.setGravity(Gravity.CENTER_VERTICAL);
        统计行.setPadding((int) (20 * 密度), 0, (int) (20 * 密度),
                (int) (8 * 密度));
        统计行.addView(UiStyle.文本(context, 内容行数 + " 行",
                11f, onSurfaceVariant));
        TextView 增加视图 = UiStyle.文本(context, "+" + 增加数, 11f,
                context.getColor(R.color.chat_diff_add));
        增加视图.setTypeface(Typeface.create("sans-serif-medium",
                Typeface.NORMAL));
        LinearLayout.LayoutParams 增加参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        增加参数.setMarginStart((int) (12 * 密度));
        统计行.addView(增加视图, 增加参数);
        TextView 删除视图 = UiStyle.文本(context, "−" + 删除数, 11f,
                context.getColor(R.color.chat_diff_remove));
        删除视图.setTypeface(Typeface.create("sans-serif-medium",
                Typeface.NORMAL));
        LinearLayout.LayoutParams 删除参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        删除参数.setMarginStart((int) (10 * 密度));
        统计行.addView(删除视图, 删除参数);
        root.addView(统计行);

        FrameLayout container = new FrameLayout(context);
        root.addView(container, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        RecyclerView recycler = new RecyclerView(context);
        recycler.setLayoutManager(new LinearLayoutManager(context));
        recycler.setAdapter(new 适配器(context, 行列表));
        recycler.setItemAnimator(null);
        recycler.setHasFixedSize(true);
        recycler.setItemViewCacheSize(32);
        recycler.setClipToPadding(false);
        recycler.setBackgroundColor(Color.TRANSPARENT);
        recycler.setPadding(0, (int) (2 * 密度), 0, (int) (24 * 密度));
        container.addView(recycler, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));

        if (行列表.isEmpty()) {
            TextView 空 = UiStyle.文本(context, "没有可展示的差异内容",
                    13f, onSurfaceVariant);
            空.setGravity(Gravity.CENTER);
            container.addView(空, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    Gravity.CENTER));
        }

        dialog = new BottomSheetDialog(context);
        dialog.setContentView(root);
        dialog.setOnDismissListener(d -> dialog = null);
        UiStyle.配置整页面板(dialog, context, 0.92f);
        dialog.show();
        面板返回.绑定(dialog);
    }

    void dismiss() {
        if (dialog != null) {
            dialog.dismiss();
            dialog = null;
        }
    }

    private void 复制(String 文本) {
        ClipboardManager 剪贴板 = (ClipboardManager) context.getSystemService(
                Context.CLIPBOARD_SERVICE);
        if (剪贴板 != null) {
            剪贴板.setPrimaryClip(ClipData.newPlainText("diff", 文本));
            Toast.makeText(context, "已复制差异", Toast.LENGTH_SHORT).show();
        }
    }

    private static String 文件名(String 路径) {
        if (路径.isEmpty()) {
            return "文件差异";
        }
        int 斜杠 = 路径.lastIndexOf('/');
        String 名 = 斜杠 >= 0 ? 路径.substring(斜杠 + 1) : 路径;
        return 名.isEmpty() ? 路径 : 名;
    }

    /** 解析 unified diff；只做行拆分，不构造任何 Span，主线程开销可忽略。 */
    static List<行> 解析(String 差异) {
        List<行> 结果 = new ArrayList<>();
        if (差异 == null || 差异.isEmpty()) {
            return 结果;
        }
        int 旧行号 = 0;
        int 新行号 = 0;
        boolean 已进入 = false;
        String[] 原始行 = 差异.split("\n", -1);
        for (String 原始 : 原始行) {
            String 行文本 = 原始.endsWith("\r")
                    ? 原始.substring(0, 原始.length() - 1) : 原始;
            if (行文本.startsWith("diff --git ") ||
                    行文本.startsWith("index ") ||
                    行文本.startsWith("new file mode ") ||
                    行文本.startsWith("deleted file mode ") ||
                    行文本.startsWith("similarity index ") ||
                    行文本.startsWith("rename from ") ||
                    行文本.startsWith("rename to ")) {
                continue;
            }
            if (行文本.startsWith("@@")) {
                Matcher 匹配 = 块头.matcher(行文本);
                if (匹配.find()) {
                    旧行号 = 解析数字(匹配.group(1));
                    新行号 = 解析数字(匹配.group(2));
                }
                已进入 = true;
                结果.add(new 行(块标题, 行文本, 0, 0));
                continue;
            }
            if (!已进入) {
                if (行文本.startsWith("--- ") || 行文本.startsWith("+++ ")) {
                    continue;
                }
                已进入 = true;
            }
            if (行文本.startsWith("\\")) {
                结果.add(new 行(元信息, 行文本, 0, 0));
                continue;
            }
            if (行文本.isEmpty()) {
                结果.add(new 行(上下文, "", 旧行号, 新行号));
                旧行号++;
                新行号++;
                continue;
            }
            char 标记 = 行文本.charAt(0);
            if (标记 == '+') {
                结果.add(new 行(新增, 行文本.substring(1), 0, 新行号));
                新行号++;
            } else if (标记 == '-') {
                结果.add(new 行(删除, 行文本.substring(1), 旧行号, 0));
                旧行号++;
            } else if (标记 == ' ') {
                结果.add(new 行(上下文, 行文本.substring(1), 旧行号,
                        新行号));
                旧行号++;
                新行号++;
            } else {
                结果.add(new 行(元信息, 行文本, 0, 0));
            }
        }
        return 结果;
    }

    private static int 解析数字(String 值) {
        try {
            return Integer.parseInt(值);
        } catch (NumberFormatException 忽略) {
            return 0;
        }
    }

    static final class 行 {
        final int 类型;
        final String 文本;
        final int 旧行号;
        final int 新行号;

        行(int 类型, String 文本, int 旧行号, int 新行号) {
            this.类型 = 类型;
            this.文本 = 文本;
            this.旧行号 = 旧行号;
            this.新行号 = 新行号;
        }
    }

    static final class 适配器 extends RecyclerView.Adapter<适配器.Holder> {
        private final List<行> 行列表;
        private final int onSurface;
        private final int onSurfaceVariant;
        private final int 新增色;
        private final int 删除色;
        private final int 新增背景;
        private final int 删除背景;
        private final int 块背景;
        private final float 密度;

        适配器(Context context, List<行> 行列表) {
            this.行列表 = 行列表;
            密度 = context.getResources().getDisplayMetrics().density;
            onSurface = UiStyle.正文(context);
            onSurfaceVariant = UiStyle.次要正文(context);
            新增色 = context.getColor(R.color.chat_diff_add);
            删除色 = context.getColor(R.color.chat_diff_remove);
            新增背景 = UiStyle.透明度(新增色, 0.10f);
            删除背景 = UiStyle.透明度(删除色, 0.10f);
            块背景 = UiStyle.色(context,
                    com.google.android.material.R.attr
                            .colorSurfaceContainerHigh, 0xFF181E26);
        }

        @NonNull
        @Override
        public Holder onCreateViewHolder(@NonNull ViewGroup parent, int viewType) {
            LinearLayout 行视图 = new LinearLayout(parent.getContext());
            行视图.setOrientation(LinearLayout.HORIZONTAL);
            行视图.setPadding((int) (8 * 密度), (int) (3 * 密度),
                    (int) (12 * 密度), (int) (3 * 密度));

            TextView 行号 = new TextView(parent.getContext());
            行号.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
            行号.setTextColor(onSurfaceVariant);
            行号.setTypeface(Typeface.MONOSPACE);
            行号.setGravity(Gravity.END);
            行号.setIncludeFontPadding(false);
            行号.setPadding(0, (int) 密度, (int) (4 * 密度), 0);
            行视图.addView(行号, new LinearLayout.LayoutParams(
                    (int) (34 * 密度),
                    ViewGroup.LayoutParams.WRAP_CONTENT));

            TextView 前缀 = new TextView(parent.getContext());
            前缀.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
            前缀.setTypeface(Typeface.MONOSPACE);
            前缀.setIncludeFontPadding(false);
            前缀.setGravity(Gravity.CENTER_HORIZONTAL);
            行视图.addView(前缀, new LinearLayout.LayoutParams(
                    (int) (14 * 密度),
                    ViewGroup.LayoutParams.WRAP_CONTENT));

            TextView 内容 = new TextView(parent.getContext());
            内容.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            内容.setTextColor(onSurface);
            内容.setTypeface(Typeface.MONOSPACE);
            内容.setIncludeFontPadding(false);
            内容.setLineSpacing(0, 1.16f);
            行视图.addView(内容, new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            return new Holder(行视图, 行号, 前缀, 内容);
        }

        @Override
        public void onBindViewHolder(@NonNull Holder holder, int position) {
            行 项 = 行列表.get(position);
            if (项.类型 == 块标题 || 项.类型 == 元信息) {
                holder.行号.setVisibility(View.GONE);
                holder.前缀.setVisibility(View.GONE);
                holder.内容.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10f);
                holder.内容.setTextColor(onSurfaceVariant);
                holder.内容.setText(项.文本);
                holder.itemView.setBackgroundColor(
                        项.类型 == 块标题 ? 块背景 : Color.TRANSPARENT);
                return;
            }
            holder.行号.setVisibility(View.VISIBLE);
            holder.前缀.setVisibility(View.VISIBLE);
            int 行号 = 项.类型 == 删除 ? 项.旧行号 : 项.新行号;
            holder.行号.setText(行号 > 0 ? String.valueOf(行号) : "");
            holder.内容.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            holder.内容.setTextColor(onSurface);
            holder.内容.setText(项.文本);
            if (项.类型 == 新增) {
                holder.前缀.setText("+");
                holder.前缀.setTextColor(新增色);
                holder.itemView.setBackgroundColor(新增背景);
            } else if (项.类型 == 删除) {
                holder.前缀.setText("−");
                holder.前缀.setTextColor(删除色);
                holder.itemView.setBackgroundColor(删除背景);
            } else {
                holder.前缀.setText(" ");
                holder.前缀.setTextColor(onSurfaceVariant);
                holder.itemView.setBackgroundColor(Color.TRANSPARENT);
            }
        }

        @Override
        public int getItemCount() {
            return 行列表.size();
        }

        static final class Holder extends RecyclerView.ViewHolder {
            final TextView 行号;
            final TextView 前缀;
            final TextView 内容;

            Holder(@NonNull View itemView, TextView 行号, TextView 前缀,
                   TextView 内容) {
                super(itemView);
                this.行号 = 行号;
                this.前缀 = 前缀;
                this.内容 = 内容;
            }
        }
    }
}
