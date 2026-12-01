package dev.androidagent;

import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.drawable.BitmapDrawable;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.view.View;
import android.webkit.MimeTypeMap;
import android.widget.Toast;

import com.google.android.material.chip.Chip;
import com.google.android.material.color.MaterialColors;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;

/** 输入框附件：读取、保存到工作区、刷新附件条。 */
final class AttachmentController {
    private final NativeAgentActivity activity;

    AttachmentController(NativeAgentActivity activity) {
        this.activity = activity;
    }

    void 导入附件(List<Uri> uris) {
        if (uris == null || uris.isEmpty()) {
            return;
        }
        for (Uri uri : uris) {
            if (activity.附件列表.size() >= 4) {
                Toast.makeText(activity, "一次最多添加 4 个附件",
                        Toast.LENGTH_SHORT).show();
                break;
            }
            activity.命令执行器.execute(() -> {
                UiModels.附件 项 = 读取附件(uri);
                if (项 != null) {
                    activity.main.post(() -> {
                        if (activity.附件列表.size() < 4) {
                            activity.附件列表.add(项);
                            刷新附件栏();
                            activity.刷新重生成附件行();
                        }
                    });
                }
            });
        }
    }

    UiModels.附件 读取附件(Uri uri) {
        try {
            String MIME = activity.getContentResolver().getType(uri);
            if (MIME == null || MIME.isEmpty()) {
                MIME = "application/octet-stream";
            }
            String 名称 = null;
            try (Cursor 游标 = activity.getContentResolver().query(uri, null,
                    null, null, null)) {
                if (游标 != null && 游标.moveToFirst()) {
                    int 列 = 游标.getColumnIndex(
                            OpenableColumns.DISPLAY_NAME);
                    if (列 >= 0) {
                        名称 = 游标.getString(列);
                    }
                }
            }
            if (名称 == null || 名称.isEmpty()) {
                名称 = uri.getLastPathSegment();
            }
            if (名称 == null || 名称.isEmpty()) {
                名称 = "附件";
            }
            String 扩展 = MimeTypeMap.getSingleton()
                    .getExtensionFromMimeType(MIME);
            if (扩展 == null || 扩展.isEmpty()) {
                int 点 = 名称.lastIndexOf('.');
                扩展 = 点 >= 0 && 点 + 1 < 名称.length()
                        ? 名称.substring(点 + 1) : "bin";
            }
            扩展 = 扩展.replaceAll("[^A-Za-z0-9]", "");
            if (扩展.isEmpty()) {
                扩展 = "bin";
            }
            InputStream 输入 = activity.getContentResolver().openInputStream(uri);
            if (输入 == null) {
                return null;
            }
            ByteArrayOutputStream 输出 = new ByteArrayOutputStream();
            byte[] 缓冲 = new byte[8192];
            int 数量;
            int 总数 = 0;
            while ((数量 = 输入.read(缓冲)) > 0) {
                总数 += 数量;
                if (总数 > 8 * 1024 * 1024) {
                    输入.close();
                    Toast.makeText(activity, "单个附件不能超过 8 MiB",
                            Toast.LENGTH_SHORT).show();
                    return null;
                }
                输出.write(缓冲, 0, 数量);
            }
            输入.close();
            byte[] 数据 = 输出.toByteArray();
            File 目录 = new File(activity.getFilesDir(),
                    "workspace/.agent/attachments");
            if (!目录.exists() && !目录.mkdirs()) {
                return null;
            }
            String 文件名 = "ctx-" + System.currentTimeMillis() + "-" +
                    Math.abs(uri.hashCode() % 1000) + "." + 扩展;
            File 目标 = new File(目录, 文件名);
            try (FileOutputStream 文件 = new FileOutputStream(目标)) {
                文件.write(数据);
            }
            Bitmap 缩略图 = null;
            if (MIME.startsWith("image/")) {
                BitmapFactory.Options 选项 = new BitmapFactory.Options();
                选项.inJustDecodeBounds = true;
                BitmapFactory.decodeByteArray(数据, 0, 数据.length, 选项);
                int 采样 = 1;
                while (选项.outWidth / 采样 > 96 ||
                        选项.outHeight / 采样 > 96) {
                    采样 *= 2;
                }
                选项.inJustDecodeBounds = false;
                选项.inSampleSize = 采样;
                Bitmap 原图 = BitmapFactory.decodeByteArray(数据, 0, 数据.length,
                        选项);
                if (原图 != null) {
                    缩略图 = Bitmap.createScaledBitmap(原图, 48, 48, true);
                    if (缩略图 != 原图) {
                        原图.recycle();
                    }
                }
            }
            return new UiModels.附件(目标.getAbsolutePath(), 名称, MIME, 缩略图);
        } catch (Exception e) {
            activity.main.post(() -> Toast.makeText(activity, "读取附件失败",
                    Toast.LENGTH_SHORT).show());
            return null;
        }
    }

    void 刷新附件栏() {
        if (activity.附件行 == null || activity.附件滚动 == null) {
            return;
        }
        activity.附件行.removeAllViews();
        if (activity.附件列表.isEmpty()) {
            activity.附件滚动.setVisibility(View.GONE);
            activity.更新发送按钮状态();
            return;
        }
        activity.附件滚动.setVisibility(View.VISIBLE);
        int 表面 = MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorSurfaceContainerHigh,
                android.graphics.Color.DKGRAY);
        int 主文本 = MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurface,
                android.graphics.Color.WHITE);
        for (UiModels.附件 项 : new ArrayList<>(activity.附件列表)) {
            Chip 标签 = activity.chip(表面, 主文本);
            标签.setText(项.名称);
            标签.setCloseIconVisible(true);
            标签.setEnsureMinTouchTargetSize(false);
            if (项.缩略图 != null) {
                标签.setChipIcon(new BitmapDrawable(
                        activity.getResources(), 项.缩略图));
                标签.setChipIconVisible(true);
            }
            标签.setOnCloseIconClickListener(v -> {
                activity.附件列表.remove(项);
                刷新附件栏();
            });
            activity.附件行.addView(标签);
        }
        activity.更新发送按钮状态();
    }
}
