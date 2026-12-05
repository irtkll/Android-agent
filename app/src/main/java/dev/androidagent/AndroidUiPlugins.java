package dev.androidagent;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.PowerManager;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.webkit.MimeTypeMap;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.PopupMenu;
import android.widget.HorizontalScrollView;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.NonNull;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.core.graphics.Insets;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.recyclerview.widget.DefaultItemAnimator;
import androidx.recyclerview.widget.LinearLayoutManager;
import androidx.recyclerview.widget.RecyclerView;

import com.google.android.material.appbar.MaterialToolbar;
import com.google.android.material.bottomsheet.BottomSheetDialog;
import com.google.android.material.button.MaterialButton;
import com.google.android.material.card.MaterialCardView;
import com.google.android.material.chip.Chip;
import com.google.android.material.chip.ChipGroup;
import com.google.android.material.color.MaterialColors;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import com.google.android.material.textfield.TextInputEditText;
import com.google.android.material.textfield.TextInputLayout;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.ConcurrentLinkedQueue;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;


final class ThemeUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }
}

final class ShellUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
        NativeAgentActivity a = (NativeAgentActivity) activity;
        int onSurface = UiStyle.正文(a);
        int onSurfaceVariant = UiStyle.次要正文(a);

        MaterialToolbar toolbar = new MaterialToolbar(a);
        toolbar.setTitle("Android Agent");
        toolbar.setTitleTextAppearance(a,
                R.style.TextAppearance_AndroidAgent_ToolbarTitle);
        toolbar.setSubtitleTextAppearance(a,
                R.style.TextAppearance_AndroidAgent_ToolbarSubtitle);
        toolbar.setTitleTextColor(onSurface);
        toolbar.setSubtitleTextColor(onSurfaceVariant);
        toolbar.setLogo(R.drawable.ic_brand_badge);
        toolbar.setLogoDescription("Android Agent");
        toolbar.setContentInsetStartWithNavigation(a.dp(8));
        toolbar.setBackgroundColor(Color.TRANSPARENT);
        toolbar.setElevation(0);
        toolbar.setOnClickListener(v -> a.showProjectMenu());
        设置项目副标题(a, toolbar);
        toolbar.inflateMenu(R.menu.native_toolbar);
        toolbar.getMenu().findItem(R.id.action_sessions).setVisible(
                AndroidUiHost.has("ui.android.sessions"));
        toolbar.getMenu().findItem(R.id.action_jobs).setVisible(
                AndroidUiHost.has("ui.android.jobs"));
        toolbar.getMenu().findItem(R.id.action_trace).setVisible(
                AndroidUiHost.has("ui.android.trace"));
        toolbar.getMenu().findItem(R.id.action_sense).setVisible(
                AndroidUiHost.has("ui.android.sense"));
        toolbar.getMenu().findItem(R.id.action_new_chat).setVisible(
                AndroidUiHost.has("ui.android.chat") ||
                AndroidUiHost.has("ui.android.composer"));
        toolbar.setOnMenuItemClickListener(item -> {
            if (item.getItemId() == R.id.action_sessions) {
                SessionsUiPlugin plugin = (SessionsUiPlugin)
                        AndroidUiHost.get("ui.android.sessions");
                if (plugin != null) {
                    plugin.show(a);
                }
                return true;
            }
            if (item.getItemId() == R.id.action_new_chat) {
                a.新建会话入口();
                return true;
            }
            if (item.getItemId() == R.id.action_jobs) {
                JobsUiPlugin plugin = (JobsUiPlugin)
                        AndroidUiHost.get("ui.android.jobs");
                if (plugin != null) {
                    plugin.show(a);
                }
                return true;
            }
            if (item.getItemId() == R.id.action_trace) {
                TraceUiPlugin plugin = (TraceUiPlugin)
                        AndroidUiHost.get("ui.android.trace");
                if (plugin != null) {
                    plugin.show(a);
                }
                return true;
            }
            if (item.getItemId() == R.id.action_sense) {
                SenseUiPlugin plugin = (SenseUiPlugin)
                        AndroidUiHost.get("ui.android.sense");
                if (plugin != null) {
                    plugin.show(a);
                }
                return true;
            }
            if (item.getItemId() == R.id.action_settings) {
                SettingsUiPlugin plugin = (SettingsUiPlugin)
                        AndroidUiHost.get("ui.android.settings");
                if (plugin != null) {
                    plugin.open(a);
                } else {
                    a.startActivity(new Intent(a,
                            NativeSettingsActivity.class));
                }
                return true;
            }
            return false;
        });
        a.toolbar = toolbar;
        a.更新会话标题();
        host.top().addView(toolbar, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    /** 项目切换入口做成带青玉圆点的副标题，点击标题区域也能换项目。 */
    static void 设置项目副标题(NativeAgentActivity activity,
                           MaterialToolbar toolbar) {
        String 名称 = NativeAgentActivity.truncate(
                activity.当前项目名称(), 22);
        android.text.SpannableString 副标题 =
                new android.text.SpannableString("●  " + 名称 + "   ⌄");
        副标题.setSpan(new android.text.style.ForegroundColorSpan(
                        UiStyle.主色(activity)), 0, 1,
                android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        toolbar.setSubtitle(副标题);
        toolbar.setContentDescription("切换项目 " + activity.当前项目名称());
    }
}

final class ChatUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
        NativeAgentActivity a = (NativeAgentActivity) activity;
        RecyclerView recycler = new RecyclerView(a);
        LinearLayoutManager 布局 = new LinearLayoutManager(a);
        布局.setInitialPrefetchItemCount(4);
        recycler.setLayoutManager(布局);
        /* 流式输出和工具事件很密集，插入/移动动画只会放大掉帧。 */
        recycler.setItemAnimator(null);
        recycler.setHasFixedSize(true);
        recycler.setItemViewCacheSize(24);
        recycler.setClipToPadding(false);
        recycler.setBackgroundColor(Color.TRANSPARENT);
        recycler.setPadding(a.dp(16), a.dp(12), a.dp(16), a.dp(24));
        MessageAdapter adapter = new MessageAdapter(a);
        adapter.setRequestActionListener(a::showRequestActions);
        adapter.setRegenerateListener(a::showRegenerateDialog);
        adapter.setAttachmentPreviewListener((path, mime, name) -> {
            PreviewUiPlugin plugin = (PreviewUiPlugin)
                    AndroidUiHost.get("ui.android.attachment_preview");
            if (plugin != null) {
                plugin.show(a, path, mime, name);
            }
        });
        recycler.setAdapter(adapter);

        FrameLayout 聊天容器 = new FrameLayout(a);
        聊天容器.addView(recycler, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        View 空状态 = 构建空状态(a);
        空状态.setVisibility(View.GONE);
        聊天容器.addView(空状态, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));

        MaterialButton 回到底部 = 回到底部按钮(a);
        回到底部.setVisibility(View.GONE);
        回到底部.setOnClickListener(v -> {
            a.跟随底部 = true;
            a.scrollToBottom();
            回到底部.setVisibility(View.GONE);
        });
        recycler.addOnScrollListener(new RecyclerView.OnScrollListener() {
            @Override
            public void onScrolled(@NonNull RecyclerView 列表, int dx,
                                   int dy) {
                if (dy != 0 && 列表.getScrollState() !=
                        RecyclerView.SCROLL_STATE_IDLE) {
                    a.跟随底部 = !列表.canScrollVertically(1);
                    if (回到底部 != null) {
                        回到底部.setVisibility(a.跟随底部
                                ? View.GONE : View.VISIBLE);
                    }
                }
            }
        });
        recycler.addOnLayoutChangeListener((v, 左, 上, 右, 下,
                                            旧左, 旧上, 旧右, 旧下) -> {
            if (a.跟随底部 && (下 - 上) != (旧下 - 旧上)) {
                a.scrollToBottom();
            }
        });
        FrameLayout.LayoutParams fabParams =
                new FrameLayout.LayoutParams(a.dp(44), a.dp(44));
        fabParams.gravity = Gravity.BOTTOM | Gravity.END;
        fabParams.setMargins(0, 0, a.dp(16), a.dp(16));
        聊天容器.addView(回到底部, fabParams);

        final Runnable 同步空状态 = () -> {
            boolean 空 = adapter.getItemCount() == 0;
            if (!空) {
                空状态.setVisibility(View.GONE);
            } else {
                回到底部.setVisibility(View.GONE);
                if (空状态.getVisibility() != View.VISIBLE) {
                    空状态.setVisibility(View.VISIBLE);
                    UiStyle.入场动画(空状态, 10);
                }
            }
        };
        adapter.registerAdapterDataObserver(
                new RecyclerView.AdapterDataObserver() {
                    @Override
                    public void onChanged() {
                        同步空状态.run();
                    }

                    @Override
                    public void onItemRangeInserted(int 起, int 数) {
                        同步空状态.run();
                    }

                    @Override
                    public void onItemRangeRemoved(int 起, int 数) {
                        同步空状态.run();
                    }

                    @Override
                    public void onItemRangeMoved(int 起, int 到, int 数) {
                        同步空状态.run();
                    }
                });
        a.adapter = adapter;
        a.recycler = recycler;
        a.回到底部 = 回到底部;
        host.content().addView(聊天容器, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        同步空状态.run();
    }

    private static MaterialButton 回到底部按钮(NativeAgentActivity a) {
        MaterialButton 按钮 = new MaterialButton(a);
        按钮.setText("");
        按钮.setAllCaps(false);
        按钮.setIconResource(R.drawable.ic_arrow_down);
        按钮.setIconGravity(
                com.google.android.material.button.MaterialButton
                        .ICON_GRAVITY_TEXT_START);
        按钮.setIconSize(a.dp(20));
        按钮.setIconTint(android.content.res.ColorStateList.valueOf(
                UiStyle.正文(a)));
        按钮.setInsetTop(0);
        按钮.setInsetBottom(0);
        按钮.setMinWidth(0);
        按钮.setMinimumWidth(0);
        按钮.setPadding(0, 0, 0, 0);
        按钮.setCornerRadius(a.dp(22));
        按钮.setBackgroundTintList(android.content.res.ColorStateList.valueOf(
                UiStyle.亮面(a)));
        按钮.setStrokeWidth(a.dp(1));
        按钮.setStrokeColor(android.content.res.ColorStateList.valueOf(
                UiStyle.描边色(a)));
        按钮.setElevation(a.dp(6));
        按钮.setContentDescription("回到底部");
        return 按钮;
    }

    /** 空会话：品牌球 + 一句话说明 + 四个可直接改写的任务建议。 */
    private static View 构建空状态(NativeAgentActivity a) {
        FrameLayout 覆盖 = new FrameLayout(a);
        覆盖.setClipChildren(false);

        View 光晕 = new View(a);
        android.graphics.drawable.GradientDrawable 光 =
                new android.graphics.drawable.GradientDrawable();
        光.setShape(android.graphics.drawable.GradientDrawable.OVAL);
        光.setGradientType(
                android.graphics.drawable.GradientDrawable.RADIAL_GRADIENT);
        光.setGradientRadius(a.dp(132));
        光.setColors(new int[]{0x2E7BEAC5, 0x007BEAC5});
        光晕.setBackground(光);
        FrameLayout.LayoutParams 光参数 = new FrameLayout.LayoutParams(
                a.dp(264), a.dp(264), Gravity.CENTER);
        光参数.topMargin = -a.dp(96);
        覆盖.addView(光晕, 光参数);

        LinearLayout 列 = new LinearLayout(a);
        列.setOrientation(LinearLayout.VERTICAL);
        列.setGravity(Gravity.CENTER_HORIZONTAL);
        列.setPadding(a.dp(26), 0, a.dp(26), 0);
        FrameLayout.LayoutParams 列参数 = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER);
        覆盖.addView(列, 列参数);

        BrandOrb 球 = new BrandOrb(a);
        列.addView(球, new LinearLayout.LayoutParams(a.dp(56), a.dp(56)));

        TextView 标题 = UiStyle.中粗(a, "开始一个新任务", 23f,
                UiStyle.正文(a));
        LinearLayout.LayoutParams 标题参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        标题参数.topMargin = a.dp(18);
        列.addView(标题, 标题参数);

        TextView 说明 = UiStyle.文本(a,
                "描述任务，Agent 会读取项目并交付结果。",
                13f, UiStyle.次要正文(a));
        说明.setGravity(Gravity.CENTER);
        说明.setLineSpacing(a.dp(3), 1f);
        LinearLayout.LayoutParams 说明参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        说明参数.topMargin = a.dp(8);
        列.addView(说明, 说明参数);

        LinearLayout 网格 = new LinearLayout(a);
        网格.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams 网格参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        网格参数.topMargin = a.dp(26);
        列.addView(网格, 网格参数);

        String[][] 建议 = {
                {"了解项目", "先看看当前项目的结构、技术栈和主要入口，"
                        + "说明它是做什么的。"},
                {"运行测试", "运行项目的测试，定位失败原因并修复。"},
                {"解释代码", "解释当前项目里最核心的一段代码，"
                        + "说明关键逻辑。"},
                {"修复构建", "检查当前构建错误，读取报错并修复。"},
        };
        for (int 行 = 0; 行 < 2; 行++) {
            LinearLayout 行视图 = new LinearLayout(a);
            行视图.setOrientation(LinearLayout.HORIZONTAL);
            LinearLayout.LayoutParams 行参数 = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            if (行 > 0) {
                行参数.topMargin = a.dp(10);
            }
            网格.addView(行视图, 行参数);
            for (int 列序 = 0; 列序 < 2; 列序++) {
                int 序 = 行 * 2 + 列序;
                LinearLayout.LayoutParams 单元参数 =
                        new LinearLayout.LayoutParams(0,
                                ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                单元参数.setMarginStart(列序 == 0 ? 0 : a.dp(10));
                行视图.addView(建议卡(a, 建议[序][0], 建议[序][1]),
                        单元参数);
            }
        }

        TextView 附件提示 = UiStyle.文本(a, "支持截图 · 文件 · 语音附件",
                10.5f, UiStyle.次要正文(a));
        附件提示.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams 附件参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        附件参数.topMargin = a.dp(20);
        列.addView(附件提示, 附件参数);
        return 覆盖;
    }

    private static View 建议卡(NativeAgentActivity a, String 标题,
                              String 提示) {
        LinearLayout 卡 = new LinearLayout(a);
        卡.setOrientation(LinearLayout.HORIZONTAL);
        卡.setGravity(Gravity.CENTER_VERTICAL);
        卡.setPadding(a.dp(14), a.dp(13), a.dp(12), a.dp(13));
        卡.setBackground(UiStyle.描边圆角(a, UiStyle.亮面(a),
                UiStyle.描边色(a), 16f, 1f));
        卡.setClickable(true);
        卡.setFocusable(true);
        卡.setForeground(UiStyle.波纹(a));

        TextView 标题视图 = UiStyle.中粗(a, 标题, 12.5f, UiStyle.正文(a));
        卡.addView(标题视图, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView 箭头 = UiStyle.文本(a, "→", 13f, UiStyle.次要正文(a));
        LinearLayout.LayoutParams 箭头参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        箭头参数.setMarginStart(a.dp(4));
        卡.addView(箭头, 箭头参数);

        卡.setOnClickListener(v -> 填入建议(a, 提示));
        return 卡;
    }

    private static void 填入建议(NativeAgentActivity a, String 提示) {
        if (a.input == null) {
            Toast.makeText(a, "输入框不可用", Toast.LENGTH_SHORT).show();
            return;
        }
        a.input.setText(提示);
        a.input.setSelection(提示.length());
        a.input.requestFocus();
        InputMethodManager 输入法 = (InputMethodManager)
                a.getSystemService(Context.INPUT_METHOD_SERVICE);
        if (输入法 != null) {
            输入法.showSoftInput(a.input,
                    InputMethodManager.SHOW_IMPLICIT);
        }
    }
}

final class ComposerUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
        NativeAgentActivity a = (NativeAgentActivity) activity;
        int onSurfaceVariant = UiStyle.次要正文(a);

        LinearLayout composer = (LinearLayout) android.view.LayoutInflater
                .from(a).inflate(R.layout.view_composer, host.bottom(), false);
        MaterialCardView inputCard = composer.findViewById(
                R.id.composer_card);
        MaterialButton 继续生成按钮 = composer.findViewById(
                R.id.composer_continue);
        继续生成按钮.setOnClickListener(v -> a.继续生成());

        HorizontalScrollView 附件滚动 = composer.findViewById(
                R.id.composer_attachment_scroll);
        LinearLayout 附件行 = composer.findViewById(
                R.id.composer_attachment_row);
        ImageButton 附件按钮 = composer.findViewById(R.id.composer_attach);
        附件按钮.setOnClickListener(v -> {
            if (a.文件选择器 != null) {
                a.文件选择器.launch(new String[]{
                        "text/*", "image/*", "application/json"});
            }
        });

        EditText input = composer.findViewById(R.id.composer_input);
        input.setHintTextColor(UiStyle.透明度(onSurfaceVariant, 0.75f));
        input.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_SEND) {
                a.send();
                return true;
            }
            return false;
        });
        input.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start,
                                          int count, int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start,
                                      int before, int count) {
            }

            @Override
            public void afterTextChanged(Editable s) {
                a.更新发送按钮状态();
            }
        });

        MaterialButton sendButton = composer.findViewById(R.id.composer_send);
        sendButton.setAllCaps(false);
        sendButton.setSingleLine(true);
        sendButton.setGravity(Gravity.CENTER);
        sendButton.setOnClickListener(v -> {
            if (a.running && !a.输入有内容()) {
                a.stop();
            } else {
                a.send();
            }
        });

        TextView modelChip = composer.findViewById(R.id.composer_model_chip);
        TextView thinkingChip = composer.findViewById(
                R.id.composer_thinking_chip);
        TextView modeChip = composer.findViewById(R.id.composer_mode_chip);
        样式药丸(modelChip, a);
        样式药丸(thinkingChip, a);
        样式药丸(modeChip, a);
        LinearLayout chipsRow = composer.findViewById(
                R.id.composer_chips_row);
        LinearLayout 用量槽 = composer.findViewById(R.id.composer_usage);

        a.composer = composer;
        a.继续生成按钮 = 继续生成按钮;
        a.附件滚动 = 附件滚动;
        a.附件行 = 附件行;
        a.inputCard = inputCard;
        a.input = input;
        a.sendButton = sendButton;
        a.更新发送按钮状态();
        a.chipsRow = chipsRow;
        a.modelChip = modelChip;
        a.thinkingChip = thinkingChip;
        a.modeChip = modeChip;
        a.用量槽 = 用量槽;
        modelChip.setOnClickListener(v -> a.showModelMenu());
        thinkingChip.setOnClickListener(v -> a.showThinkingMenu());
        modeChip.setOnClickListener(v -> a.showModeMenu());
        host.bottom().addView(composer, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    private static void 样式药丸(TextView 文本, Context c) {
        文本.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        文本.setTextColor(UiStyle.次要正文(c));
        文本.setSingleLine(true);
        文本.setGravity(Gravity.CENTER);
        文本.setPadding(UiStyle.dp(c, 8), UiStyle.dp(c, 4),
                UiStyle.dp(c, 8), UiStyle.dp(c, 4));
        文本.setClickable(true);
        文本.setFocusable(true);
        android.graphics.drawable.GradientDrawable 底 = UiStyle.圆角(c,
                UiStyle.色(c, com.google.android.material.R.attr
                        .colorSurfaceContainer, 0xFF12171D), 99f);
        文本.setBackground(new android.graphics.drawable.RippleDrawable(
                android.content.res.ColorStateList.valueOf(0x26FFFFFF),
                底, null));
    }
}

final class UsageUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
        NativeAgentActivity a = (NativeAgentActivity) activity;
        if (a.用量槽 == null) {
            return;
        }
        UsageRingView ring = new UsageRingView(a);
        a.usageRing = ring;
        LinearLayout.LayoutParams 环参数 = new LinearLayout.LayoutParams(
                a.dp(26), a.dp(26));
        环参数.setMarginStart(a.dp(2));
        a.用量槽.addView(ring, 环参数);

        TextView 用量 = UiStyle.文本(a, "0.0%", 10.5f,
                UiStyle.次要正文(a));
        用量.setSingleLine(true);
        用量.setGravity(Gravity.CENTER);
        用量.setPadding(a.dp(4), a.dp(2), a.dp(4), a.dp(2));
        用量.setText("0.0%");
        用量.setContentDescription("上下文用量");
        LinearLayout.LayoutParams 参数 =
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT);
        参数.setMarginStart(a.dp(2));
        a.用量槽.addView(用量, 参数);
        a.用量槽.setClickable(true);
        a.用量槽.setFocusable(true);
        a.用量槽.setOnClickListener(v -> a.showUsage());
        a.usageText = 用量;
    }
}

final class SessionsUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }

    void show(NativeAgentActivity activity) {
        activity.showConversationList();
    }
}

final class TraceUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }

    void show(NativeAgentActivity activity) {
        if (activity.轨迹面板 != null) {
            activity.轨迹面板.dismiss();
        }
        String 标题 = activity.当前会话标题 == null
                ? "" : activity.当前会话标题.trim();
        if (标题.isEmpty()) {
            标题 = "当前任务";
        }
        activity.轨迹面板 = new TraceSheet(activity, activity.轨迹项,
                标题 + "  ·  " + activity.当前项目名称(),
                activity::showAttachmentPreview);
        activity.轨迹面板.show();
    }
}

final class JobsUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }

    void show(NativeAgentActivity activity) {
        if (activity.后台任务面板 != null &&
                activity.后台任务面板.isShowing()) {
            return;
        }
        activity.后台任务面板 = new JobsSheet(activity);
        activity.后台任务面板.show();
    }
}

final class SenseUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }

    void show(NativeAgentActivity activity) {
        if (activity.感知面板 != null) {
            activity.感知面板.dismiss();
        }
        activity.感知面板 = new SenseSheet(activity);
        activity.感知面板.show();
    }
}

final class PreviewUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }

    void show(NativeAgentActivity activity, String path, String mime,
              String name) {
        File 文件 = activity.解析附件文件(path);
        if (文件 == null) {
            Toast.makeText(activity, "附件不在当前工作区内",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        AttachmentPreview.显示(activity, 文件, mime, name);
    }
}

final class PermissionUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }
}

final class AskUserUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }
}

final class SettingsUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }

    void open(NativeAgentActivity activity) {
        activity.打开设置();
    }
}

final class ProviderSettingsUiPlugin
        implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }
}

final class PluginSettingsUiPlugin
        implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }
}

final class WorkspaceSettingsUiPlugin
        implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }
}

final class DeviceSettingsUiPlugin
        implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
    }
}
