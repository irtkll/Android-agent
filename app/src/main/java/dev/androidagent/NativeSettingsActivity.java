package dev.androidagent;

import android.content.Intent;
import android.content.res.Configuration;
import android.graphics.Color;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import androidx.appcompat.app.AppCompatActivity;
import androidx.core.graphics.Insets;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;

import com.google.android.material.appbar.MaterialToolbar;
import com.google.android.material.color.MaterialColors;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;

public final class NativeSettingsActivity extends AppCompatActivity {
    private final Handler 主线程 = new Handler(Looper.getMainLooper());
    private ProviderSettingsController providerSettings;
    private BackgroundSettingsController backgroundSettings;
    private SenseSettingsController senseSettings;
    private DeviceSettingsController deviceSettings;
    private PluginSettingsView pluginSettings;
    private WorkspaceSettingsView workspaceSettings;
    private DeclarativeSettingsView 声明设置;
    private volatile String 宿主工作区缓存 = "";
    private ScrollView 滚动区域;
    private View 根视图;
    private LinearLayout 内容区域;
    private TextView 保存状态;

    static final class 工具结果 {
        final JSONObject 数据;
        final String 错误;

        工具结果(JSONObject 数据, String 错误) {
            this.数据 = 数据;
            this.错误 = 错误;
        }
    }

    static JSONObject 参数对象(Object... 键值) {
        JSONObject 对象 = new JSONObject();
        for (int 索引 = 0; 索引 + 1 < 键值.length; 索引 += 2) {
            try {
                对象.put(String.valueOf(键值[索引]), 键值[索引 + 1]);
            } catch (JSONException ignored) {
            }
        }
        return 对象;
    }

    static void 参数对象(JSONObject 对象, Object... 键值) {
        for (int 索引 = 0; 索引 + 1 < 键值.length; 索引 += 2) {
            try {
                对象.put(String.valueOf(键值[索引]), 键值[索引 + 1]);
            } catch (JSONException ignored) {
            }
        }
    }

    private void 记录诊断(String 文本) {
        RunLog.append("device", 文本);
    }

    工具结果 调用设备工具(String 工具, JSONObject 参数) {
        for (int 尝试 = 0; 尝试 < 2; 尝试++) {
            try {
                /* 设置页不能被长工具拖住：状态查询只读缓存，宿主繁忙时
                 * 20 秒内必须返回，否则整页会一直停在“检测中…”。 */
                String 原始 = AgentBridge.nativeDeviceToolTimeout(
                        工具, 参数.toString(), 20);
                if (原始 == null) {
                    return new 工具结果(null,
                            "宿主繁忙或设备工具无响应，请稍后重试");
                }
                JSONObject 外壳 = new JSONObject(原始);
                int 状态 = 外壳.optInt("status", -1);
                String 错误 = 外壳.optString("error", "");
                if (状态 != 0) {
                    记录诊断("tool=" + 工具 + " status=" + 状态 +
                            " error=" + (错误.isEmpty() ? "(empty)" : 错误));
                    if ((状态 == -17 || 状态 == -1) && 尝试 == 0 &&
                            短暂等待()) {
                        continue;
                    }
                    return new 工具结果(null,
                            错误.isEmpty()
                                    ? "工具调用失败（" + 工具 + "，status=" +
                                            状态 + "）"
                                    : 错误);
                }
                String 文本 = 外壳.optString("text", "");
                JSONObject 数据;
                if (文本.isEmpty()) {
                    数据 = new JSONObject();
                } else {
                    try {
                        数据 = new JSONObject(文本);
                    } catch (JSONException 非JSON) {
                        数据 = new JSONObject();
                        数据.put("text", 文本);
                    }
                }
                return new 工具结果(数据, null);
            } catch (Exception 异常) {
                if (尝试 == 0 && 短暂等待()) {
                    continue;
                }
                return new 工具结果(null, 异常.getMessage());
            }
        }
        return new 工具结果(null, "工具调用失败（" + 工具 + "）");
    }

    private static boolean 短暂等待() {
        try {
            Thread.sleep(250);
            return true;
        } catch (InterruptedException 中断) {
            Thread.currentThread().interrupt();
            return false;
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        /* 先用空配置把界面搭出来，nativeConfig 放到后台：宿主忙时它会
         * 等 10 秒，放在主线程会直接 ANR。配置读取完成前禁止自动保存，
         * 否则空配置会覆盖磁盘上的密钥和档案。 */
        buildUi();
        if (保存状态 != null) {
            保存状态.setText("正在加载配置…");
        }
        new Thread(() -> {
            String json = AgentBridge.nativeConfig();
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                providerSettings.应用配置(json);
            });
        }, "settings-config").start();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (deviceSettings != null) {
            deviceSettings.onResume();
        }
        if (backgroundSettings != null) {
            backgroundSettings.onResume();
        }
        /* 先让设置页完成第一帧，再发起 ADB/权限查询；这些查询在宿主忙时
         * 可能占几百毫秒，放在 onResume 同步阶段会让页面显得“卡几秒”。 */
        主线程.postDelayed(() -> {
            if (isFinishing() || isDestroyed()) {
                return;
            }
            if (deviceSettings != null) {
                deviceSettings.刷新ADB();
            }
            if (senseSettings != null) {
                senseSettings.刷新();
            }
        }, 120);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode,
                                    Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (senseSettings != null &&
                senseSettings.处理活动结果(requestCode, resultCode, data)) {
            return;
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode,
                                           String[] permissions,
                                           int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (backgroundSettings != null &&
                backgroundSettings.处理权限结果(requestCode, grantResults)) {
            return;
        }
        if (senseSettings != null &&
                senseSettings.处理权限结果(requestCode, grantResults)) {
            return;
        }
        if (deviceSettings != null &&
                deviceSettings.处理权限结果(requestCode, grantResults)) {
            return;
        }
    }

    void 打开无障碍设置() {
        if (deviceSettings != null) {
            deviceSettings.打开无障碍设置();
        }
    }

    /** 把设置页的各个 section 套成和聊天卡片一致的圆角卡片。 */
    private String 设置工作区路径() {
        String 工作区 = 宿主工作区缓存;
        if (工作区 == null || 工作区.isEmpty()) {
            工作区 = new File(getFilesDir(), "workspace").getAbsolutePath();
        }
        return 工作区;
    }

    /** 宿主工作区以 session.runtime/workspace 为准；config.json 没有这个字段。 */
    private void 刷新设置工作区() {
        new Thread(() -> {
            String JSON = AgentBridge.nativeWorkspaceInfo();
            if (JSON == null) {
                return;
            }
            String 工作区 = "";
            try {
                工作区 = new org.json.JSONObject(JSON).optString("workspace", "");
            } catch (org.json.JSONException ignored) {
            }
            if (工作区.isEmpty()) {
                return;
            }
            String 最终 = 工作区;
            宿主工作区缓存 = 最终;
            主线程.post(() -> {
                if (设置工作区路径().equals(最终)) {
                    if (声明设置 != null) {
                        声明设置.刷新();
                    }
                    if (workspaceSettings != null) {
                        workspaceSettings.设置工作区(最终);
                    }
                }
            });
        }, "settings-workspace").start();
    }

    private int dp(float value) {
        return UiStyle.dp(this, value);
    }

    private void buildUi() {
        int onSurface = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE);
        int onVariant = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY);

        LinearLayout shell = new LinearLayout(this);
        shell.setOrientation(LinearLayout.VERTICAL);
        shell.setBackgroundResource(R.drawable.bg_app);

        MaterialToolbar toolbar = new MaterialToolbar(this);
        toolbar.setTitle("设置");
        toolbar.setTitleTextAppearance(this,
                R.style.TextAppearance_AndroidAgent_ToolbarTitle);
        toolbar.setTitleTextColor(onSurface);
        toolbar.setBackgroundColor(Color.TRANSPARENT);
        toolbar.setNavigationIcon(R.drawable.ic_arrow_back);
        toolbar.setNavigationContentDescription("返回");
        toolbar.setNavigationOnClickListener(v -> 关闭设置());
        toolbar.setMinimumHeight(dp(56));
        shell.addView(toolbar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        滚动区域 = new ScrollView(this);
        滚动区域.setFillViewport(true);
        内容区域 = new LinearLayout(this);
        内容区域.setOrientation(LinearLayout.VERTICAL);
        内容区域.setPadding(dp(16), dp(12), dp(16), dp(32));
        LinearLayout content = 内容区域;
        SettingsSectionCardView providerSection =
                new SettingsSectionCardView(this);
        providerSection.添加到(content);
        SettingsSectionCardView workspaceSection =
                new SettingsSectionCardView(this);
        workspaceSection.添加到(content);
        SettingsSectionCardView pluginSection =
                new SettingsSectionCardView(this);
        pluginSection.添加到(content);
        SettingsSectionCardView 声明设置Section =
                new SettingsSectionCardView(this);
        声明设置Section.添加到(content);
        声明设置 = new DeclarativeSettingsView(this, this::设置工作区路径);
        声明设置Section.内容().addView(声明设置, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        providerSettings = new ProviderSettingsController(this,
                text -> {
                    if (保存状态 != null) {
                        保存状态.setText(text);
                    }
                },
                () -> {
                    刷新设置工作区();
                    if (声明设置 != null) {
                        声明设置.刷新();
                    }
                    刷新插件摘要();
                });
        providerSection.内容().addView(providerSettings.视图(),
                new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        workspaceSettings = new WorkspaceSettingsView(this);
        workspaceSection.内容().addView(workspaceSettings,
                new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        pluginSettings = new PluginSettingsView(this, this::showPluginManager);
        pluginSection.内容().addView(pluginSettings,
                new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        SettingsSectionCardView senseSection =
                new SettingsSectionCardView(this);
        senseSection.添加到(content);
        String[] 类别键 = {"touch", "key", "mouse", "text",
                "interface", "notification", "screen", "visual", "audio",
                "audio_system", "camera", "motion", "environment", "self"};
        String[] 类别名称 = {"屏幕触摸和手势", "物理键盘按键", "鼠标移动和点击",
                "输入法输入文本", "界面窗口和控件", "通知", "屏幕亮灭和旋转",
                "屏幕内容变化（视觉检测）", "环境声音（听觉）",
                "系统声音（听觉，屏幕录制授权）",
                "摄像头（拍照/视觉输入）",
                "运动与姿态传感器（加速度/陀螺仪/步数）",
                "环境传感器（光照/距离/气压/温湿度）",
                "接收本应用自身事件（调试，可能回灌错误）"};
        boolean[] 类别默认 = {true, true, true, true, true, true, true,
                false, false, false, false, false, false, false};
        SenseSettingsView 感知视图 = new SenseSettingsView(this, 类别键,
                类别名称, 类别默认, () -> new SenseSheet(this).show(),
                () -> {
                    if (backgroundSettings != null) {
                        backgroundSettings.打开系统后台设置();
                    }
                }, () -> {
                    if (senseSettings != null) {
                        senseSettings.刷新();
                    }
                });
        senseSection.内容().addView(感知视图,
                new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        senseSettings = new SenseSettingsController(this, 感知视图);

        boolean root模式 = "root".equals(AgentRuntimeHost.mode(this));
        deviceSettings = new DeviceSettingsController(this, () -> {
            if (senseSettings != null) {
                senseSettings.刷新();
            }
        });
        感知视图.高级区域().addView(deviceSettings.视图(),
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));

        BackgroundSettingsView 后台视图 = new BackgroundSettingsView(this,
                root模式,
                "后台模式：" + BackgroundSettingsController.模式名称(this)
                        + "（点击切换）", null, null, null);
        backgroundSettings = new BackgroundSettingsController(this, 后台视图);
        backgroundSettings.绑定视图回调();
        感知视图.高级区域().addView(后台视图,
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));

        providerSection.setVisibility(AndroidUiHost.registered(
                "ui.android.settings.provider") ? View.VISIBLE : View.GONE);
        workspaceSection.setVisibility(AndroidUiHost.registered(
                "ui.android.settings.workspace")
                ? View.VISIBLE : View.GONE);
        pluginSection.setVisibility(AndroidUiHost.registered(
                "ui.android.settings.plugins")
                ? View.VISIBLE : View.GONE);
        声明设置Section.setVisibility(AndroidUiHost.registered(
                "ui.android.settings.plugins")
                ? View.VISIBLE : View.GONE);

        保存状态 = new TextView(this);
        保存状态.setText("修改会自动保存");
        保存状态.setTextColor(onVariant);
        保存状态.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        保存状态.setGravity(Gravity.CENTER);
        保存状态.setPadding(0, dp(18), 0, 0);
        content.addView(保存状态);

        滚动区域.addView(content);
        shell.addView(滚动区域, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        setContentView(shell);
        根视图 = shell;
        侧滑返回.绑定(this, shell, this::关闭设置);
        WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
        ViewCompat.setOnApplyWindowInsetsListener(shell, (view, insets) -> {
            Insets bars = insets.getInsets(WindowInsetsCompat.Type.systemBars());
            Insets ime = insets.getInsets(WindowInsetsCompat.Type.ime());
            view.setPadding(bars.left, bars.top, bars.right,
                    Math.max(bars.bottom, ime.bottom));
            return insets;
        });
        applyResponsiveMetrics();
    }

    private void applyResponsiveMetrics() {
        if (内容区域 == null) {
            return;
        }
        int widthDp = getResources().getConfiguration().screenWidthDp;
        int 最大表单宽度 = 720;
        int 边距 = 16;
        if (widthDp > 最大表单宽度) {
            边距 += (widthDp - 最大表单宽度) / 2;
        }
        内容区域.setPadding(dp(边距), dp(12), dp(边距), dp(32));
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        applyResponsiveMetrics();
    }

    private void 刷新插件摘要() {
        if (pluginSettings != null) {
            pluginSettings.设置摘要("插件开关立即生效，状态由宿主维护");
        }
    }

    private void showPluginManager() {
        new PluginManagerSheet(this, () -> {
            if (senseSettings != null) {
                senseSettings.刷新();
            }
            刷新插件摘要();
            if (保存状态 != null) {
                保存状态.setText("插件设置已立即生效");
            }
        }).show();
    }

    private void 关闭设置() {
        if (providerSettings != null) {
            providerSettings.保存立即();
        }
        if (根视图 != null && 根视图.getTranslationX() == 0f) {
            根视图.animate().translationX(根视图.getWidth())
                    .setDuration(180)
                    .withEndAction(this::finish)
                    .start();
        } else {
            finish();
        }
        overridePendingTransition(0, 0);
    }

    @Override
    protected void onPause() {
        if (providerSettings != null) {
            providerSettings.保存立即();
        }
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (providerSettings != null) {
            providerSettings.关闭();
        }
        super.onDestroy();
    }
}
