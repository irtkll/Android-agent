package dev.androidagent;

import android.app.Dialog;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.os.Build;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import androidx.core.graphics.Insets;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;

import com.google.android.material.card.MaterialCardView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;

/** 会话列表面板：读取/分组/渲染，动作仍由 Activity 执行。 */
final class SessionListController {
    private final NativeAgentActivity activity;

    SessionListController(NativeAgentActivity activity) {
        this.activity = activity;
    }

    void showConversationList() {
        if (activity.命令执行中) {
            return;
        }
        final String 当前路径 = activity.当前项目路径();
        final String 当前名称 = activity.当前项目名称();
        final String 当前ID = activity.当前会话ID;
        final String 当前指纹 = activity.当前会话指纹;
        final String 当前标题 = activity.当前会话标题;
        activity.命令执行中 = true;
        /* nativeList/nativeWorkspaceSessions 最长 30 秒，不能占主线程。 */
        activity.命令执行器.execute(() -> {
            List<UiModels.历史项> 会话 = activity.读取历史项("sessions");
            if (会话.isEmpty()) {
                会话 = activity.读取工作区会话(当前路径, true);
            }
            List<UiModels.历史项> 分支 = activity.读取历史项("branches");
            JSONArray 项目列表 = activity.读取项目列表();
            if (项目列表 == null) {
                项目列表 = new JSONArray();
            }
            Set<String> 已见路径 = new LinkedHashSet<>();
            已见路径.add(当前路径);
            List<UiModels.项目会话组> 项目组 = new ArrayList<>();
            for (int 索引 = 0; 索引 < 项目列表.length(); 索引++) {
                JSONObject 项 = 项目列表.optJSONObject(索引);
                if (项 == null) {
                    continue;
                }
                String 路径 = 项.optString("path", "");
                if (路径.isEmpty() || !已见路径.add(路径)) {
                    continue;
                }
                String 名称 = NativeAgentActivity.清理项目名称(
                        项.optString("name", ""));
                if (名称.isEmpty()) {
                    名称 = activity.项目名称(路径);
                }
                List<UiModels.历史项> 项目会话 =
                        activity.读取工作区会话(路径, false);
                if (项目会话.isEmpty()) {
                    continue;
                }
                项目组.add(new UiModels.项目会话组(路径, 名称, 项目会话));
            }
            final List<UiModels.历史项> 会话结果 = 会话;
            final List<UiModels.历史项> 分支结果 = 分支;
            final List<UiModels.项目会话组> 项目组结果 = 项目组;
            activity.main.post(() -> {
                if (activity.isFinishing() || activity.isDestroyed()) {
                    return;
                }
                activity.命令执行中 = false;
                显示会话列表(会话结果, 分支结果, 项目组结果, 当前路径,
                        当前名称, 当前ID, 当前指纹, 当前标题);
            });
        });
    }

    private void 显示会话列表(List<UiModels.历史项> 会话,
                              List<UiModels.历史项> 分支,
                              List<UiModels.项目会话组> 项目组,
                              String 当前路径, String 当前名称,
                              String 当前ID, String 当前指纹,
                              String 当前标题) {
        Dialog 面板 = new Dialog(activity, R.style.AndroidAgentSideSheet);
        activity.会话面板 = 面板;
        面板.setCanceledOnTouchOutside(true);
        面板.setOnDismissListener(d -> {
            if (activity.会话面板 == 面板) {
                activity.会话面板 = null;
            }
        });
        LinearLayout 内容 = SessionPanelViews.创建历史列表(activity);
        boolean 列表含当前 = false;
        for (int 索引 = 0; 索引 < 会话.size(); 索引++) {
            UiModels.历史项 项 = 会话.get(索引);
            if (!当前ID.isEmpty() && 当前ID.equals(项.id)) {
                列表含当前 = true;
                会话.set(索引, 标记当前会话(项));
            }
        }
        添加项目标题(内容, 当前名称, 当前路径, true);
        if (!会话.isEmpty() || !当前ID.isEmpty()) {
            添加分组标题(内容, "会话" + (会话.isEmpty() ? "" : " · " + 会话.size()));
        }
        for (UiModels.历史项 项 : 会话) {
            添加会话行(内容, 项, true, 当前路径, 当前名称);
        }
        if (!列表含当前 && !当前ID.isEmpty()) {
            UiModels.历史项 当前项 = new UiModels.历史项(当前ID, "session", "",
                    0, true, 当前ID, -1, 当前指纹, 当前标题, true);
            添加会话行(内容, 当前项, true, 当前路径, 当前名称);
        }

        if (!分支.isEmpty()) {
            添加分组标题(内容, "分支 · " + 分支.size());
        }
        for (UiModels.历史项 项 : 分支) {
            SessionPanelViews.添加历史行(activity, 内容, 项, "切换", () -> {
                面板.dismiss();
                activity.确认切换(项);
            });
        }

        for (UiModels.项目会话组 组 : 项目组) {
            添加项目标题(内容, 组.名称, 组.路径, false);
            添加分组标题(内容, "会话 · " + 组.会话.size());
            for (UiModels.历史项 会话项 : 组.会话) {
                添加会话行(内容, 会话项, false, 组.路径, 组.名称);
            }
        }

        if (当前ID.isEmpty() && 会话.isEmpty() &&
                分支.isEmpty() && 项目组.isEmpty()) {
            内容.addView(SessionPanelViews.空列表提示(activity,
                    "还没有历史会话"));
        }
        ScrollView 滚动 = SessionPanelViews.滚动包裹(activity, 内容);
        LinearLayout 抽屉 = new LinearLayout(activity);
        抽屉.setOrientation(LinearLayout.VERTICAL);
        抽屉.setBackground(UiStyle.右侧圆角(activity,
                UiStyle.色(activity, com.google.android.material.R.attr
                        .colorSurfaceContainerLow, 0xFF0E1217), 28f));
        抽屉.addView(UiStyle.面板头部(activity, "会话",
                "按项目分组；切换不会中断其他会话。", 面板::dismiss),
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));
        抽屉.addView(滚动, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        LinearLayout 底栏 = new LinearLayout(activity);
        底栏.setOrientation(LinearLayout.VERTICAL);
        View 分隔 = new View(activity);
        分隔.setBackgroundColor(UiStyle.透明度(UiStyle.描边色(activity),
                0.6f));
        底栏.addView(分隔, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1,
                activity.dp(1))));
        SessionPanelViews.添加面板底部(activity, 底栏, "新建会话", () -> {
            面板.dismiss();
            activity.新建会话入口();
        });
        底栏.addView(new View(activity), new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, activity.dp(8)));
        抽屉.addView(底栏, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        面板.setContentView(抽屉);
        面板.show();
        Window 窗口 = 面板.getWindow();
        if (窗口 != null) {
            WindowCompat.setDecorFitsSystemWindows(窗口, false);
            窗口.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            窗口.setGravity(Gravity.START);
            窗口.setDimAmount(0.55f);
            窗口.setStatusBarColor(Color.TRANSPARENT);
            窗口.setNavigationBarColor(Color.TRANSPARENT);
            if (Build.VERSION.SDK_INT >= 29) {
                窗口.setNavigationBarContrastEnforced(false);
            }
            窗口.setWindowAnimations(R.style.AndroidAgentSideSheetAnimation);
            ViewCompat.setOnApplyWindowInsetsListener(抽屉,
                    (view, insets) -> {
                        Insets 系统栏 = insets.getInsets(
                                WindowInsetsCompat.Type.systemBars());
                        view.setPadding(0, 系统栏.top, 0, 系统栏.bottom);
                        return insets;
                    });
            int 宽度 = Math.min((int) (activity.getResources()
                            .getDisplayMetrics().widthPixels * 0.88f),
                    activity.dp(400));
            窗口.setLayout(宽度, ViewGroup.LayoutParams.MATCH_PARENT);
        }
    }

    private UiModels.历史项 标记当前会话(UiModels.历史项 项) {
        if (项 == null || 项.current) {
            return 项;
        }
        return new UiModels.历史项(项.id, 项.kind, 项.createdAt, 项.files,
                项.session, 项.sessionId, 项.turns, 项.fingerprint, 项.title,
                true);
    }

    private void 添加分组标题(LinearLayout 内容, String 标题文本) {
        TextView 标题 = UiStyle.标签(activity, 标题文本,
                UiStyle.次要正文(activity));
        标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        标题.setPadding(activity.dp(20), activity.dp(12), 0,
                activity.dp(2));
        内容.addView(标题);
    }

    private void 添加项目标题(LinearLayout 内容, String 名称, String 路径,
                              boolean 当前) {
        LinearLayout 标题行 = new LinearLayout(activity);
        标题行.setOrientation(LinearLayout.VERTICAL);
        标题行.setPadding(activity.dp(20), activity.dp(16),
                activity.dp(20), activity.dp(4));
        LinearLayout 名称行 = new LinearLayout(activity);
        名称行.setOrientation(LinearLayout.HORIZONTAL);
        名称行.setGravity(Gravity.CENTER_VERTICAL);
        TextView 标题 = UiStyle.中粗(activity, 名称, 15f,
                UiStyle.正文(activity));
        标题.setSingleLine(true);
        标题.setEllipsize(TextUtils.TruncateAt.END);
        名称行.addView(标题, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (当前) {
            TextView 徽标 = UiStyle.文本(activity, "当前", 10.5f,
                    UiStyle.主色(activity));
            徽标.setPadding(activity.dp(8), activity.dp(3),
                    activity.dp(8), activity.dp(3));
            徽标.setBackground(UiStyle.圆角(activity,
                    UiStyle.透明度(UiStyle.主色(activity), 0.14f), 99f));
            LinearLayout.LayoutParams 徽标参数 =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            徽标参数.setMarginStart(activity.dp(8));
            名称行.addView(徽标, 徽标参数);
        }
        标题行.addView(名称行);
        TextView 路径视图 = UiStyle.文本(activity, 路径, 11f,
                UiStyle.次要正文(activity));
        路径视图.setSingleLine(true);
        路径视图.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        路径视图.setPadding(0, activity.dp(3), 0, 0);
        标题行.addView(路径视图);
        内容.addView(标题行);
    }

    private void 添加会话行(LinearLayout 内容, UiModels.历史项 项,
                            boolean 可操作, String 项目路径,
                            String 项目名) {
        boolean 当前 = 可操作 && 项.current;
        MaterialCardView 卡片 = new MaterialCardView(activity);
        卡片.setRadius(activity.dp(16));
        卡片.setCardElevation(0);
        卡片.setCardBackgroundColor(当前
                ? activity.getColor(R.color.chat_user_bubble)
                : UiStyle.色(activity, com.google.android.material.R.attr
                        .colorSurfaceContainer, 0xFF12171D));
        if (当前) {
            卡片.setStrokeWidth(activity.dp(1));
            卡片.setStrokeColor(activity.getColor(
                    R.color.chat_user_stroke));
        } else {
            卡片.setStrokeWidth(0);
        }
        卡片.setUseCompatPadding(false);

        LinearLayout 行 = new LinearLayout(activity);
        行.setOrientation(LinearLayout.HORIZONTAL);
        行.setGravity(Gravity.CENTER_VERTICAL);
        行.setPadding(activity.dp(14), activity.dp(10),
                activity.dp(10), activity.dp(10));
        卡片.addView(行);

        LinearLayout 文本区 = new LinearLayout(activity);
        文本区.setOrientation(LinearLayout.VERTICAL);
        LinearLayout 标题行 = new LinearLayout(activity);
        标题行.setOrientation(LinearLayout.HORIZONTAL);
        标题行.setGravity(Gravity.CENTER_VERTICAL);
        TextView 标题 = UiStyle.中粗(activity, 项.标题(), 14f,
                UiStyle.正文(activity));
        标题.setSingleLine(true);
        标题.setEllipsize(TextUtils.TruncateAt.END);
        标题行.addView(标题, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (当前) {
            TextView 徽标 = UiStyle.文本(activity, "当前", 9.5f,
                    UiStyle.主色(activity));
            徽标.setPadding(activity.dp(6), activity.dp(2),
                    activity.dp(6), activity.dp(2));
            徽标.setBackground(UiStyle.圆角(activity,
                    UiStyle.透明度(UiStyle.主色(activity), 0.14f), 99f));
            LinearLayout.LayoutParams 徽标参数 =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            徽标参数.setMarginStart(activity.dp(6));
            标题行.addView(徽标, 徽标参数);
        }
        文本区.addView(标题行);
        TextView 详情 = UiStyle.文本(activity,
                当前 ? "自动保存 · 后台可继续" : 项.详情(), 11.5f,
                当前 ? UiStyle.主色(activity) : UiStyle.次要正文(activity));
        详情.setPadding(0, activity.dp(3), 0, 0);
        文本区.addView(详情);
        行.addView(文本区, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        boolean 可打开 = !可操作 || !当前 || activity.草稿会话;
        if (可打开) {
            卡片.setClickable(true);
            卡片.setFocusable(true);
            卡片.setRippleColor(android.content.res.ColorStateList.valueOf(
                    0x1FFFFFFF));
            卡片.setOnClickListener(v -> {
                if (!可操作) {
                    activity.确认打开其他项目(项目路径, 项目名, 项);
                } else {
                    activity.确认打开(项);
                }
            });
        } else if (当前) {
            卡片.setClickable(true);
            卡片.setFocusable(true);
            卡片.setRippleColor(android.content.res.ColorStateList.valueOf(
                    0x1FFFFFFF));
            卡片.setOnClickListener(v -> activity.关闭会话面板());
        }
        if (!可操作) {
            TextView 箭头 = UiStyle.文本(activity, "›", 15f,
                    UiStyle.次要正文(activity));
            LinearLayout.LayoutParams 箭头参数 =
                    new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            箭头参数.setMarginStart(activity.dp(8));
            行.addView(箭头, 箭头参数);
        } else {
            android.widget.ImageButton 更多 = UiStyle.图标按钮(activity,
                    R.drawable.ic_more, UiStyle.次要正文(activity),
                    "会话操作");
            更多.setOnClickListener(v -> activity.showSessionActions(项, v));
            LinearLayout.LayoutParams 更多参数 =
                    new LinearLayout.LayoutParams(activity.dp(34),
                            activity.dp(34));
            更多参数.setMarginStart(activity.dp(2));
            行.addView(更多, 更多参数);
        }

        LinearLayout.LayoutParams 参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        参数.setMargins(activity.dp(12), activity.dp(3),
                activity.dp(12), activity.dp(3));
        内容.addView(卡片, 参数);
    }
}
