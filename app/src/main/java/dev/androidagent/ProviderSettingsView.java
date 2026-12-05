package dev.androidagent;

import android.content.Context;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.google.android.material.button.MaterialButton;
import com.google.android.material.button.MaterialButtonToggleGroup;

/** Provider/模型档案设置 section 的纯 UI 组合。 */
public final class ProviderSettingsView extends LinearLayout {
    public interface 字段工厂 {
        EditText 创建(LinearLayout 父, String 标签, boolean 密码);
    }

    private final EditText 名称;
    private final EditText 地址;
    private final EditText 模型;
    private final EditText 密钥;
    private final EditText 窗口;
    private final MaterialButtonToggleGroup 格式组;
    private final MaterialButton OpenAI;
    private final MaterialButton Anthropic;

    public ProviderSettingsView(Context 上下文, 字段工厂 字段,
                                Runnable 切换, Runnable 新建,
                                Runnable 删除, Runnable 格式变更,
                                Runnable 密钥编辑) {
        super(上下文);
        setOrientation(VERTICAL);
        TextView 标题 = SettingsUiKit.小节标题(this, 上下文,
                "默认模型档案（新会话）");
        标题.setPadding(0, SettingsUiKit.dp(上下文, 10), 0,
                SettingsUiKit.dp(上下文, 6));

        MaterialButton 切换按钮 = SettingsUiKit.按钮(上下文, "切换默认");
        切换按钮.setOnClickListener(v -> 切换.run());
        MaterialButton 新建按钮 = SettingsUiKit.按钮(上下文, "新建");
        新建按钮.setOnClickListener(v -> 新建.run());
        MaterialButton 删除按钮 = SettingsUiKit.按钮(上下文, "删除");
        删除按钮.setOnClickListener(v -> 删除.run());
        SettingsUiKit.操作行(this, 上下文, 切换按钮, 新建按钮, 删除按钮);

        名称 = 字段.创建(this, "档案名称", false);
        地址 = 字段.创建(this, "API 地址", false);

        TextView 格式标题 = SettingsUiKit.小节标题(this, 上下文, "接口格式");
        格式标题.setPadding(0, SettingsUiKit.dp(上下文, 12), 0,
                SettingsUiKit.dp(上下文, 6));
        格式组 = new MaterialButtonToggleGroup(上下文);
        格式组.setSingleSelection(true);
        格式组.setSelectionRequired(true);
        OpenAI = new MaterialButton(上下文, null,
                com.google.android.material.R.attr.materialButtonOutlinedStyle);
        OpenAI.setText("OpenAI 兼容");
        OpenAI.setAllCaps(false);
        OpenAI.setCheckable(true);
        OpenAI.setId(1001);
        Anthropic = new MaterialButton(上下文, null,
                com.google.android.material.R.attr.materialButtonOutlinedStyle);
        Anthropic.setText("Anthropic");
        Anthropic.setAllCaps(false);
        Anthropic.setCheckable(true);
        Anthropic.setId(1002);
        格式组.addView(OpenAI);
        格式组.addView(Anthropic);
        格式组.addOnButtonCheckedListener((group, checkedId, isChecked) -> {
            if (isChecked) {
                格式变更.run();
            }
        });
        addView(格式组);

        模型 = 字段.创建(this, "模型", false);
        密钥 = 字段.创建(this, "API Key", true);
        密钥.addTextChangedListener(new android.text.TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count,
                                          int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before,
                                      int count) {
            }

            @Override
            public void afterTextChanged(android.text.Editable s) {
                密钥编辑.run();
            }
        });
        窗口 = 字段.创建(this, "上下文窗口", false);
    }

    public EditText 名称框() { return 名称; }
    public EditText 地址框() { return 地址; }
    public EditText 模型框() { return 模型; }
    public EditText 密钥框() { return 密钥; }
    public EditText 窗口框() { return 窗口; }
    public MaterialButtonToggleGroup 格式组() { return 格式组; }
    public MaterialButton OpenAI按钮() { return OpenAI; }
    public MaterialButton Anthropic按钮() { return Anthropic; }
}
