package dev.androidagent;

import android.app.Activity;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import com.google.android.material.dialog.MaterialAlertDialogBuilder;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * 默认模型档案的加载、编辑和自动保存。
 *
 * Activity 只创建一次 Controller，并负责配置从宿主返回后把 JSON 交给它；
 * 所有字段、档案切换/新建/删除、保存代和密钥标记都在这里维护。
 */
final class ProviderSettingsController {
    interface 状态显示 {
        void 显示(String 文本);
    }

    interface 监听 {
        /** 配置载入或档案切换后，需要刷新依赖配置的其它 section。 */
        void 配置已载入();
    }

    private final Activity 宿主;
    private final ProviderSettingsView 视图;
    private final 状态显示 状态;
    private final 监听 监听;
    private final Handler 主线程 = new Handler(Looper.getMainLooper());
    private final Runnable 自动保存任务 = this::自动保存;
    private final ExecutorService 保存执行器 =
            Executors.newSingleThreadExecutor();

    private final EditText 名称框;
    private final EditText 地址框;
    private final EditText 模型框;
    private final EditText 密钥框;
    private final EditText 窗口框;

    private JSONObject 配置 = new JSONObject();
    private String 档案名 = "";
    private boolean 载入中;
    private boolean 有未保存修改;
    private int 保存代;
    private boolean 密钥已编辑;
    private boolean 配置可用;

    ProviderSettingsController(Activity 宿主, 状态显示 状态, 监听 监听) {
        this.宿主 = 宿主;
        this.状态 = 状态;
        this.监听 = 监听;
        视图 = new ProviderSettingsView(宿主, this::创建字段,
                this::选择档案, this::新建档案, this::删除档案,
                () -> {
                    if (!载入中) {
                        安排自动保存();
                    }
                },
                () -> {
                    if (!载入中) {
                        密钥已编辑 = true;
                    }
                });
        名称框 = 视图.名称框();
        地址框 = 视图.地址框();
        模型框 = 视图.模型框();
        密钥框 = 视图.密钥框();
        窗口框 = 视图.窗口框();
        载入空白();
    }

    ProviderSettingsView 视图() {
        return 视图;
    }

    void 载入空白() {
        配置 = new JSONObject();
        配置可用 = false;
        档案名 = "";
        载入();
    }

    /** 宿主配置返回后调用；JSON 为空或损坏时禁用自动保存。 */
    void 应用配置(String json) {
        配置可用 = json != null;
        try {
            配置 = json == null ? new JSONObject()
                    : new JSONObject(json);
        } catch (JSONException 异常) {
            配置可用 = false;
            配置 = new JSONObject();
        }
        NativeAgentActivity.补全档案思考强度(配置);
        档案名 = 配置.optString("current_profile", "");
        载入();
        if (!配置可用) {
            状态.显示("配置读取失败，已禁用自动保存");
        }
        通知已载入();
    }

    void 保存立即() {
        主线程.removeCallbacks(自动保存任务);
        if (有未保存修改) {
            自动保存();
        }
    }

    void 关闭() {
        主线程.removeCallbacks(自动保存任务);
        保存执行器.shutdown();
    }

    private EditText 创建字段(LinearLayout 父, String 标签, boolean 密码) {
        EditText 输入 = SettingsUiKit.字段(父, 宿主, 标签, "", "",
                密码, false, 15f);
        输入.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count,
                                          int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before,
                                      int count) {
            }

            @Override
            public void afterTextChanged(Editable s) {
                if (!载入中) {
                    安排自动保存();
                }
            }
        });
        return 输入;
    }

    private JSONObject 当前档案() {
        JSONArray 档案数组 = 配置.optJSONArray("profiles");
        if (档案数组 == null) {
            return null;
        }
        for (int 索引 = 0; 索引 < 档案数组.length(); 索引++) {
            JSONObject 项 = 档案数组.optJSONObject(索引);
            if (项 != null && 档案名.equals(项.optString("name"))) {
                return 项;
            }
        }
        return 档案数组.optJSONObject(0);
    }

    private void 载入() {
        载入中 = true;
        JSONObject 档案 = 当前档案();
        if (档案 == null) {
            档案 = new JSONObject();
        }
        if (档案名 == null || 档案名.isEmpty()) {
            档案名 = 档案.optString("name", "默认");
        }
        名称框.setText(档案名);
        String 提供者 = 档案.optString("provider",
                配置.optString("provider", "anthropic"));
        视图.格式组().check("anthropic".equals(提供者)
                ? 视图.Anthropic按钮().getId() : 视图.OpenAI按钮().getId());
        地址框.setText(档案.optString("base_url",
                配置.optString("base_url", "")));
        模型框.setText(档案.optString("model",
                配置.optString("model", "")));
        密钥框.setText(档案.optString("api_key",
                配置.optString("api_key", "")));
        long 窗口 = 档案.optLong("context_window",
                配置.optLong("context_window", 0));
        窗口框.setText(窗口 > 0
                ? String.format(Locale.US, "%d", 窗口) : "0");
        配置.remove("allow_shell");
        载入中 = false;
        有未保存修改 = false;
        密钥已编辑 = false;
        状态.显示("修改会自动保存");
    }

    private void 安排自动保存() {
        if (载入中) {
            return;
        }
        有未保存修改 = true;
        保存代++;
        状态.显示("正在保存…");
        主线程.removeCallbacks(自动保存任务);
        主线程.postDelayed(自动保存任务, 600);
    }

    private void 自动保存() {
        if (载入中 || !有未保存修改) {
            return;
        }
        if (!配置可用) {
            状态.显示("配置读取失败，未保存");
            return;
        }
        long 窗口 = 解析窗口(窗口框.getText().toString());
        if (窗口 < 0) {
            窗口框.setError("格式：1000000、1M 或 128k");
            状态.显示("上下文格式不对");
            return;
        }
        窗口框.setError(null);
        String 名称 = 名称框.getText().toString().trim();
        if (名称.isEmpty()) {
            名称框.setError("档案名称不能为空");
            状态.显示("档案名称不能为空");
            return;
        }
        名称框.setError(null);
        try {
            JSONObject 档案 = 当前档案();
            if (档案 == null) {
                档案 = new JSONObject();
                JSONArray 档案数组 = 配置.optJSONArray("profiles");
                if (档案数组 == null) {
                    档案数组 = new JSONArray();
                    配置.put("profiles", 档案数组);
                }
                档案数组.put(档案);
            }
            String 提供者 = 视图.格式组().getCheckedButtonId() ==
                    视图.Anthropic按钮().getId() ? "anthropic" : "openai";
            String 地址 = 地址框.getText().toString().trim();
            String 模型 = 模型框.getText().toString().trim();
            String 密钥 = 密钥框.getText().toString();
            String 已有密钥 = 档案.optString("api_key",
                    配置.optString("api_key", ""));
            if (!密钥已编辑 && 密钥.isEmpty() && !已有密钥.isEmpty()) {
                密钥 = 已有密钥;
            }
            档案.put("name", 名称);
            档案.put("provider", 提供者);
            档案.put("base_url", 地址);
            档案.put("model", 模型);
            档案.put("api_key", 密钥);
            档案.put("context_window", 窗口);
            JSONObject 思考视图 = new JSONObject(档案.toString());
            思考视图.put("model", 模型);
            思考视图.put("provider", 提供者);
            ThinkingLevel.思考档位 档位 =
                    ThinkingLevel.取思考档位(思考视图);
            String 思考值 = ThinkingLevel.规范化思考值(
                    档位, 档案.optString("reasoning_effort",
                            配置.optString("reasoning_effort", "auto")));
            档案.put("reasoning_effort", 思考值);
            配置.put("current_profile", 名称);
            配置.put("provider", 提供者);
            配置.put("base_url", 地址);
            配置.put("model", 模型);
            配置.put("api_key", 密钥);
            配置.put("context_window", 窗口);
            配置.put("reasoning_effort", 思考值);
            配置.remove("allow_shell");
            final String 配置JSON = 配置.toString();
            final int 代 = 保存代;
            状态.显示("正在保存…");
            if (保存执行器.isShutdown()) {
                return;
            }
            保存执行器.execute(() -> {
                boolean 成功 = AgentBridge.nativeApplyConfig(配置JSON);
                宿主.runOnUiThread(() -> {
                    if (宿主.isFinishing() || 宿主.isDestroyed()) {
                        return;
                    }
                    if (!成功) {
                        状态.显示("保存失败，Agent 可能仍在运行");
                        return;
                    }
                    档案名 = 名称;
                    if (代 == 保存代) {
                        有未保存修改 = false;
                    }
                    状态.显示("已自动保存");
                });
            });
        } catch (JSONException 异常) {
            状态.显示("配置 JSON 无效");
        }
    }

    private void 选择档案() {
        JSONArray 档案数组 = 配置.optJSONArray("profiles");
        if (档案数组 == null || 档案数组.length() == 0) {
            return;
        }
        String[] 名称 = new String[档案数组.length()];
        int 选中 = 0;
        for (int 索引 = 0; 索引 < 档案数组.length(); 索引++) {
            JSONObject 项 = 档案数组.optJSONObject(索引);
            名称[索引] = 项 == null ? "未命名"
                    : 项.optString("name", "未命名");
            if (名称[索引].equals(档案名)) {
                选中 = 索引;
            }
        }
        new MaterialAlertDialogBuilder(宿主)
                .setTitle("切换默认模型档案")
                .setSingleChoiceItems(名称, 选中, (dialog, which) -> {
                    保存立即();
                    档案名 = 名称[which];
                    try {
                        配置.put("current_profile", 档案名);
                    } catch (JSONException ignored) {
                    }
                    载入();
                    有未保存修改 = true;
                    安排自动保存();
                    通知已载入();
                    dialog.dismiss();
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void 新建档案() {
        EditText 输入 = new EditText(宿主);
        输入.setHint("档案名称");
        输入.setSingleLine(true);
        LinearLayout 包裹 = new LinearLayout(宿主);
        包裹.setPadding(SettingsUiKit.dp(宿主, 24), 0,
                SettingsUiKit.dp(宿主, 24), 0);
        包裹.addView(输入, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        new MaterialAlertDialogBuilder(宿主)
                .setTitle("新建模型档案")
                .setView(包裹)
                .setPositiveButton("创建", (dialog, which) -> {
                    String 名称 = 输入.getText().toString().trim();
                    if (名称.isEmpty()) {
                        return;
                    }
                    保存立即();
                    try {
                        JSONObject 来源 = 当前档案();
                        JSONObject 副本 = 来源 == null
                                ? new JSONObject()
                                : new JSONObject(来源.toString());
                        副本.put("name", 名称);
                        JSONArray 档案数组 = 配置.optJSONArray("profiles");
                        if (档案数组 == null) {
                            档案数组 = new JSONArray();
                            配置.put("profiles", 档案数组);
                        }
                        档案数组.put(副本);
                        档案名 = 名称;
                        配置.put("current_profile", 名称);
                        载入();
                        有未保存修改 = true;
                        安排自动保存();
                        通知已载入();
                    } catch (JSONException ignored) {
                    }
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void 删除档案() {
        JSONArray 档案数组 = 配置.optJSONArray("profiles");
        if (档案数组 == null || 档案数组.length() <= 1) {
            Toast.makeText(宿主, "至少保留一个模型档案",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        new MaterialAlertDialogBuilder(宿主)
                .setTitle("删除默认模型档案？")
                .setPositiveButton("删除", (dialog, which) -> {
                    保存立即();
                    JSONArray 剩余 = new JSONArray();
                    for (int 索引 = 0; 索引 < 档案数组.length(); 索引++) {
                        JSONObject 项 = 档案数组.optJSONObject(索引);
                        if (项 != null &&
                                !档案名.equals(项.optString("name"))) {
                            剩余.put(项);
                        }
                    }
                    try {
                        配置.put("profiles", 剩余);
                        档案名 = 剩余.optJSONObject(0)
                                .optString("name", "默认");
                        配置.put("current_profile", 档案名);
                    } catch (JSONException ignored) {
                    }
                    载入();
                    有未保存修改 = true;
                    安排自动保存();
                    通知已载入();
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private static long 解析窗口(String 值) {
        if (值 == null) {
            return 0;
        }
        String 文本 = 值.trim().toLowerCase(Locale.US);
        double 倍数 = 1;
        if (文本.endsWith("k")) {
            倍数 = 1000;
            文本 = 文本.substring(0, 文本.length() - 1);
        } else if (文本.endsWith("m")) {
            倍数 = 1000000;
            文本 = 文本.substring(0, 文本.length() - 1);
        }
        try {
            double 数字 = Double.parseDouble(文本);
            return Math.max(0, (long) (数字 * 倍数 + 0.5));
        } catch (NumberFormatException 异常) {
            return -1;
        }
    }

    private void 通知已载入() {
        if (监听 != null) {
            监听.配置已载入();
        }
    }
}
