package dev.androidagent;

import android.graphics.Color;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.google.android.material.bottomsheet.BottomSheetDialog;
import com.google.android.material.button.MaterialButton;
import com.google.android.material.color.MaterialColors;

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
        BottomSheetDialog 面板 = new BottomSheetDialog(activity);
        activity.会话面板 = 面板;
        面板.setOnDismissListener(d -> {
            if (activity.会话面板 == 面板) {
                activity.会话面板 = null;
            }
        });
        LinearLayout 内容 = SessionPanelViews.创建历史面板(activity,
                "会话列表", "按工作目录分组；切换、重命名或删除都不会影响其他会话。");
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
        SessionPanelViews.添加面板底部(activity, 内容, "新建会话", () -> {
            面板.dismiss();
            activity.新建会话入口();
        });
        SessionPanelViews.添加面板底部(activity, 内容, "关闭", 面板::dismiss);
        面板.setContentView(SessionPanelViews.滚动包裹(activity, 内容));
        面板.show();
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
        TextView 标题 = new TextView(activity);
        标题.setText(标题文本);
        标题.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY));
        标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        标题.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        标题.setPadding(activity.dp(18), activity.dp(10), 0, activity.dp(2));
        内容.addView(标题);
    }

    private void 添加项目标题(LinearLayout 内容, String 名称, String 路径,
                              boolean 当前) {
        LinearLayout 标题行 = new LinearLayout(activity);
        标题行.setOrientation(LinearLayout.VERTICAL);
        标题行.setPadding(0, activity.dp(16), 0, activity.dp(6));
        TextView 标题 = new TextView(activity);
        标题.setText((当前 ? "● " : "") + 名称);
        标题.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurface,
                Color.WHITE));
        标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        标题.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        标题行.addView(标题);
        TextView 路径视图 = new TextView(activity);
        路径视图.setText(路径);
        路径视图.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY));
        路径视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        路径视图.setSingleLine(true);
        路径视图.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        路径视图.setPadding(0, activity.dp(2), 0, 0);
        标题行.addView(路径视图);
        内容.addView(标题行);
    }

    private void 添加会话行(LinearLayout 内容, UiModels.历史项 项,
                            boolean 可操作, String 项目路径,
                            String 项目名) {
        LinearLayout 行 = new LinearLayout(activity);
        行.setOrientation(LinearLayout.HORIZONTAL);
        行.setGravity(Gravity.CENTER_VERTICAL);
        行.setPadding(activity.dp(18), activity.dp(10),
                activity.dp(4), activity.dp(10));
        LinearLayout 文本区 = new LinearLayout(activity);
        文本区.setOrientation(LinearLayout.VERTICAL);
        TextView 标题 = new TextView(activity);
        boolean 当前 = 可操作 && 项.current;
        标题.setText(当前 ? "● " + 项.标题() : 项.标题());
        标题.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurface,
                Color.WHITE));
        标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        文本区.addView(标题);
        TextView 详情 = new TextView(activity);
        详情.setText(当前 ? "当前会话 · 自动保存" : 项.详情());
        详情.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY));
        详情.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        详情.setPadding(0, activity.dp(3), 0, 0);
        文本区.addView(详情);
        行.addView(文本区, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (!可操作) {
            MaterialButton 切换 = SessionPanelViews.面板按钮(activity, "打开");
            切换.setOnClickListener(v ->
                    activity.确认打开其他项目(项目路径, 项目名, 项));
            LinearLayout.LayoutParams 参数 = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, activity.dp(40));
            行.addView(切换, 参数);
        } else {
            if (!项.current || activity.草稿会话) {
                MaterialButton 打开 = SessionPanelViews.面板按钮(activity,
                        "打开");
                打开.setOnClickListener(v -> activity.确认打开(项));
                LinearLayout.LayoutParams 打开参数 =
                        new LinearLayout.LayoutParams(
                                ViewGroup.LayoutParams.WRAP_CONTENT,
                                activity.dp(40));
                打开参数.setMarginEnd(activity.dp(2));
                行.addView(打开, 打开参数);
            }
            MaterialButton 更多 = SessionPanelViews.面板按钮(activity, "⋯");
            更多.setContentDescription("会话操作");
            更多.setOnClickListener(v -> activity.showSessionActions(项, v));
            行.addView(更多, new LinearLayout.LayoutParams(
                    activity.dp(40), activity.dp(40)));
        }
        内容.addView(行);
        View 分隔线 = new View(activity);
        分隔线.setBackgroundColor(0x1FFFFFFF);
        内容.addView(分隔线, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, activity.dp(1)));
    }
}
