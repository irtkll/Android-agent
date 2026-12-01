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
        int surface = MaterialColors.getColor(a,
                com.google.android.material.R.attr.colorSurface,
                Color.BLACK);
        int onSurface = MaterialColors.getColor(a,
                com.google.android.material.R.attr.colorOnSurface,
                Color.WHITE);
        MaterialToolbar toolbar = new MaterialToolbar(a);
        toolbar.setTitle("Android Agent");
        toolbar.setSubtitle(NativeAgentActivity.truncate(a.当前项目名称(), 24));
        toolbar.setTitleTextColor(onSurface);
        toolbar.setSubtitleTextColor(onSurface);
        toolbar.setBackgroundColor(surface);
        toolbar.setElevation(0);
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
        host.top().addView(toolbar, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }
}

final class ChatUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
        NativeAgentActivity a = (NativeAgentActivity) activity;
        RecyclerView recycler = new RecyclerView(a);
        recycler.setLayoutManager(new LinearLayoutManager(a));
        DefaultItemAnimator 动画 = new DefaultItemAnimator();
        动画.setSupportsChangeAnimations(false);
        recycler.setItemAnimator(动画);
        recycler.setClipToPadding(false);
        recycler.setPadding(a.dp(16), a.dp(8), a.dp(16), a.dp(32));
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
        MaterialButton 回到底部 = new MaterialButton(a, null,
                com.google.android.material.R.attr.materialButtonOutlinedStyle);
        回到底部.setText("↓");
        回到底部.setAllCaps(false);
        回到底部.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        回到底部.setInsetTop(0);
        回到底部.setInsetBottom(0);
        回到底部.setMinWidth(0);
        回到底部.setMinimumWidth(0);
        回到底部.setPadding(0, 0, 0, 0);
        回到底部.setCornerRadius(a.dp(22));
        回到底部.setBackgroundTintList(
                android.content.res.ColorStateList.valueOf(
                        MaterialColors.getColor(a,
                                com.google.android.material.R.attr.colorPrimary,
                                Color.WHITE)));
        回到底部.setTextColor(MaterialColors.getColor(a,
                com.google.android.material.R.attr.colorOnPrimary,
                Color.BLACK));
        回到底部.setContentDescription("回到底部");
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
        FrameLayout 聊天容器 = new FrameLayout(a);
        聊天容器.addView(recycler, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        FrameLayout.LayoutParams fabParams =
                new FrameLayout.LayoutParams(a.dp(44), a.dp(44));
        fabParams.gravity = Gravity.BOTTOM | Gravity.END;
        fabParams.setMargins(0, 0, a.dp(16), a.dp(16));
        聊天容器.addView(回到底部, fabParams);
        a.adapter = adapter;
        a.recycler = recycler;
        a.回到底部 = 回到底部;
        host.content().addView(聊天容器, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
    }
}

final class ComposerUiPlugin implements AndroidUiPlugin {
    @Override
    public void attach(Activity activity, AndroidUiHost.Host host) {
        NativeAgentActivity a = (NativeAgentActivity) activity;
        int surface = MaterialColors.getColor(a,
                com.google.android.material.R.attr.colorSurface,
                Color.BLACK);
        int surfaceHigh = MaterialColors.getColor(a,
                com.google.android.material.R.attr.colorSurfaceContainerHigh,
                Color.DKGRAY);
        int onSurface = MaterialColors.getColor(a,
                com.google.android.material.R.attr.colorOnSurface,
                Color.WHITE);
        LinearLayout composer = new LinearLayout(a);
        composer.setOrientation(LinearLayout.VERTICAL);
        composer.setPadding(a.dp(12), a.dp(8), a.dp(12), a.dp(10));
        composer.setBackgroundColor(surface);

        MaterialButton 继续生成按钮 = new MaterialButton(a, null,
                com.google.android.material.R.attr.materialButtonOutlinedStyle);
        继续生成按钮.setText("继续生成");
        继续生成按钮.setAllCaps(false);
        继续生成按钮.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        继续生成按钮.setInsetTop(0);
        继续生成按钮.setInsetBottom(0);
        继续生成按钮.setVisibility(View.GONE);
        继续生成按钮.setOnClickListener(v -> a.继续生成());
        LinearLayout.LayoutParams 继续参数 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, a.dp(36));
        继续参数.bottomMargin = a.dp(6);
        composer.addView(继续生成按钮, 继续参数);

        HorizontalScrollView 附件滚动 = new HorizontalScrollView(a);
        附件滚动.setHorizontalScrollBarEnabled(false);
        LinearLayout 附件行 = new LinearLayout(a);
        附件行.setOrientation(LinearLayout.HORIZONTAL);
        附件行.setGravity(Gravity.CENTER_VERTICAL);
        附件滚动.addView(附件行);
        附件滚动.setVisibility(View.GONE);
        composer.addView(附件滚动, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout inputRow = new LinearLayout(a);
        inputRow.setOrientation(LinearLayout.HORIZONTAL);
        inputRow.setGravity(Gravity.CENTER_VERTICAL);
        ImageButton 附件按钮 = new ImageButton(a, null,
                android.R.attr.borderlessButtonStyle);
        附件按钮.setImageResource(R.drawable.ic_attach);
        附件按钮.setImageTintList(
                android.content.res.ColorStateList.valueOf(
                        MaterialColors.getColor(a,
                                com.google.android.material.R.attr
                                        .colorOnSurfaceVariant,
                                Color.LTGRAY)));
        附件按钮.setBackgroundColor(Color.TRANSPARENT);
        附件按钮.setContentDescription("添加上下文");
        附件按钮.setOnClickListener(v -> {
            if (a.文件选择器 != null) {
                a.文件选择器.launch(new String[]{
                        "text/*", "image/*", "application/json"});
            }
        });
        LinearLayout.LayoutParams 附件按钮参数 =
                new LinearLayout.LayoutParams(a.dp(44), a.dp(44));
        附件按钮参数.setMarginEnd(a.dp(8));
        inputRow.addView(附件按钮, 附件按钮参数);

        MaterialCardView inputCard = new MaterialCardView(a);
        inputCard.setRadius(a.dp(26));
        inputCard.setCardElevation(0);
        inputCard.setStrokeWidth(0);
        inputCard.setCardBackgroundColor(surfaceHigh);
        inputCard.setUseCompatPadding(false);
        EditText input = new EditText(a);
        input.setHint("输入任务…");
        input.setHintTextColor(MaterialColors.getColor(a,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY));
        input.setTextColor(onSurface);
        input.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        input.setBackgroundColor(Color.TRANSPARENT);
        input.setPadding(a.dp(16), a.dp(12), a.dp(16), a.dp(12));
        input.setMaxLines(5);
        input.setMinLines(1);
        input.setInputType(InputType.TYPE_CLASS_TEXT |
                InputType.TYPE_TEXT_FLAG_CAP_SENTENCES |
                InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        input.setImeOptions(EditorInfo.IME_ACTION_SEND);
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
        inputCard.addView(input);
        inputRow.addView(inputCard, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        MaterialButton sendButton = new MaterialButton(a);
        sendButton.setText("发送");
        sendButton.setAllCaps(false);
        sendButton.setSingleLine(true);
        sendButton.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        sendButton.setCornerRadius(a.dp(26));
        sendButton.setInsetTop(0);
        sendButton.setInsetBottom(0);
        sendButton.setPadding(0, 0, 0, 0);
        sendButton.setTextColor(MaterialColors.getColor(a,
                com.google.android.material.R.attr.colorOnPrimary,
                Color.BLACK));
        sendButton.setBackgroundTintList(
                android.content.res.ColorStateList.valueOf(
                        MaterialColors.getColor(a,
                                com.google.android.material.R.attr.colorPrimary,
                                Color.WHITE)));
        sendButton.setOnClickListener(v -> {
            if (a.running && !a.输入有内容()) {
                a.stop();
            } else {
                a.send();
            }
        });
        LinearLayout.LayoutParams sendParams =
                new LinearLayout.LayoutParams(a.dp(76), a.dp(52));
        sendParams.setMarginStart(a.dp(8));
        inputRow.addView(sendButton, sendParams);
        composer.addView(inputRow);

        LinearLayout chipsRow = new LinearLayout(a);
        chipsRow.setOrientation(LinearLayout.HORIZONTAL);
        chipsRow.setGravity(Gravity.CENTER_VERTICAL);
        chipsRow.setPadding(0, a.dp(6), 0, 0);
        ChipGroup chips = new ChipGroup(a);
        chips.setSingleLine(false);
        chips.setChipSpacingHorizontal(a.dp(8));
        chips.setChipSpacingVertical(a.dp(6));
        Chip modelChip = a.chip(surfaceHigh, onSurface);
        Chip thinkingChip = a.chip(surfaceHigh, onSurface);
        Chip modeChip = a.chip(surfaceHigh, onSurface);
        Chip projectChip = a.chip(surfaceHigh, onSurface);
        chips.addView(projectChip);
        chips.addView(modelChip);
        chips.addView(thinkingChip);
        chips.addView(modeChip);
        chipsRow.addView(chips, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        LinearLayout 用量槽 = new LinearLayout(a);
        用量槽.setOrientation(LinearLayout.HORIZONTAL);
        用量槽.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams 用量槽参数 =
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT);
        用量槽参数.setMarginStart(a.dp(8));
        chipsRow.addView(用量槽, 用量槽参数);
        composer.addView(chipsRow);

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
        a.projectChip = projectChip;
        a.用量槽 = 用量槽;
        modelChip.setOnClickListener(v -> a.showModelMenu());
        thinkingChip.setOnClickListener(v -> a.showThinkingMenu());
        modeChip.setOnClickListener(v -> a.showModeMenu());
        projectChip.setOnClickListener(v -> a.showProjectMenu());
        host.bottom().addView(composer, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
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
        ring.setOnClickListener(v -> a.showUsage());
        LinearLayout.LayoutParams 参数 =
                new LinearLayout.LayoutParams(a.dp(44), a.dp(44));
        参数.setMarginStart(a.dp(8));
        参数.setMarginEnd(a.dp(2));
        a.用量槽.addView(ring, 参数);
        a.usageRing = ring;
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
