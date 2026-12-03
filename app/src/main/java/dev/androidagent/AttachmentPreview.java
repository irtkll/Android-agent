package dev.androidagent;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;
import android.util.LruCache;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import com.google.android.material.color.MaterialColors;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

/** 附件缩略图行和图片/文本预览，聊天与轨迹共用。 */
public final class AttachmentPreview {
    public interface 监听 {
        void onPreview(String path, String mime, String name);
    }

    private static final LruCache<String, Bitmap> 缩略图缓存 =
            new LruCache<>(4 * 1024 * 1024) {
                @Override
                protected int sizeOf(String key, Bitmap value) {
                    return value.getByteCount();
                }
            };

    private AttachmentPreview() {
    }

    public static View 创建行(Context context, String path, String mime,
                              String name, int 主色, int 次要色,
                              监听 监听) {
        float density = context.getResources().getDisplayMetrics().density;
        LinearLayout 行 = new LinearLayout(context);
        行.setOrientation(LinearLayout.HORIZONTAL);
        行.setGravity(Gravity.CENTER_VERTICAL);
        行.setPadding((int) (6 * density), (int) (5 * density),
                (int) (6 * density), (int) (5 * density));
        行.setClickable(true);
        行.setFocusable(true);
        TypedValue 背景 = new TypedValue();
        if (context.getTheme().resolveAttribute(
                android.R.attr.selectableItemBackground, 背景, true)) {
            行.setBackgroundResource(背景.resourceId);
        }

        boolean 图片 = 是图片(mime, path);
        View 缩略图;
        if (图片) {
            Bitmap 位图 = 加载缩略图(path, (int) (56 * density));
            if (位图 != null) {
                ImageView 视图 = new ImageView(context);
                视图.setScaleType(ImageView.ScaleType.CENTER_CROP);
                视图.setImageBitmap(位图);
                视图.setBackground(UiStyle.圆角(context,
                        UiStyle.透明度(主色, 0.12f), 10f));
                视图.setClipToOutline(true);
                缩略图 = 视图;
            } else {
                缩略图 = 图标(context, "🖼", 主色);
            }
        } else {
            缩略图 = 图标(context, "📄", 主色);
        }
        if (缩略图 instanceof TextView) {
            缩略图.setBackground(UiStyle.圆角(context,
                    UiStyle.透明度(主色, 0.1f), 10f));
        }
        行.addView(缩略图, new LinearLayout.LayoutParams(
                (int) (42 * density), (int) (42 * density)));

        LinearLayout 文本区 = new LinearLayout(context);
        文本区.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams 文本参数 = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        文本参数.setMarginStart((int) (8 * density));
        行.addView(文本区, 文本参数);

        int 最大文本宽度 = (int) (context.getResources()
                .getDisplayMetrics().widthPixels * 0.52f);
        TextView 标题 = new TextView(context);
        标题.setText(TextUtils.isEmpty(name) ? 文件名(path) : name);
        标题.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        标题.setTextColor(主色);
        标题.setSingleLine(true);
        标题.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        标题.setMaxWidth(最大文本宽度);
        文本区.addView(标题);

        TextView 详情 = new TextView(context);
        File 文件 = new File(path == null ? "" : path);
        StringBuilder 说明 = new StringBuilder();
        if (!TextUtils.isEmpty(mime)) {
            说明.append(mime);
        }
        if (文件.isFile()) {
            if (说明.length() > 0) 说明.append("  ·  ");
            说明.append(格式化大小(文件.length()));
        }
        if (说明.length() == 0) {
            说明.append("附件");
        }
        详情.setText(说明.toString());
        详情.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f);
        详情.setTextColor(次要色);
        详情.setSingleLine(true);
        详情.setMaxWidth(最大文本宽度);
        文本区.addView(详情);

        行.setOnClickListener(v -> {
            if (监听 != null) {
                监听.onPreview(path, mime, name);
            }
        });
        return 行;
    }

    public static void 显示(Context context, File 文件, String mime,
                            String name) {
        if (文件 == null || !文件.isFile()) {
            Toast.makeText(context, "附件不存在或已被删除",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        String 标题 = TextUtils.isEmpty(name) ? 文件.getName() : name;
        if (是图片(mime, 文件.getAbsolutePath())) {
            显示图片(context, 文件, 标题);
        } else {
            显示文本(context, 文件, 标题);
        }
    }

    private static void 显示图片(Context context, File 文件, String 标题) {
        Handler 主线程 = new Handler(Looper.getMainLooper());
        /* 大图解码不能占主线程：4 个 8 MiB 附件滚动/预览时会明显卡顿。 */
        new Thread(() -> {
            Bitmap 位图 = 加载完整图片(文件);
            主线程.post(() -> {
                if (位图 == null) {
                    Toast.makeText(context, "无法解码图片",
                            Toast.LENGTH_SHORT).show();
                    return;
                }
                float density = context.getResources()
                        .getDisplayMetrics().density;
                ImageView 视图 = new ImageView(context);
                视图.setAdjustViewBounds(true);
                视图.setScaleType(ImageView.ScaleType.FIT_CENTER);
                视图.setImageBitmap(位图);
                ScrollView 滚动 = new ScrollView(context);
                滚动.addView(视图, new ViewGroup.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT));
                滚动.setPadding((int) (12 * density), (int) (8 * density),
                        (int) (12 * density), (int) (8 * density));
                new MaterialAlertDialogBuilder(context)
                        .setTitle(标题)
                        .setView(滚动)
                        .setPositiveButton("关闭", null)
                        .show();
            });
        }, "attachment-decode").start();
    }

    private static void 显示文本(Context context, File 文件, String 标题) {
        String 文本 = 读取文本(文件, 128 * 1024);
        if (文本 == null) {
            Toast.makeText(context, "该附件类型不支持预览",
                    Toast.LENGTH_SHORT).show();
            return;
        }
        float density = context.getResources().getDisplayMetrics().density;
        TextView 视图 = new TextView(context);
        视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        视图.setTextColor(MaterialColors.getColor(context,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE));
        视图.setTypeface(Typeface.MONOSPACE);
        视图.setTextIsSelectable(true);
        视图.setLineSpacing(0, 1.2f);
        视图.setText(ToolOutputRenderer.渲染(context, 文本));
        视图.setPadding((int) (12 * density), (int) (8 * density),
                (int) (12 * density), (int) (8 * density));
        ScrollView 滚动 = new ScrollView(context);
        滚动.addView(视图, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        new MaterialAlertDialogBuilder(context)
                .setTitle(标题)
                .setView(滚动)
                .setPositiveButton("关闭", null)
                .show();
    }

    private static TextView 图标(Context context, String 符号, int 颜色) {
        TextView 视图 = new TextView(context);
        视图.setText(符号);
        视图.setTextSize(TypedValue.COMPLEX_UNIT_SP, 26f);
        视图.setTextColor(颜色);
        视图.setGravity(Gravity.CENTER);
        return 视图;
    }

    private static boolean 是图片(String mime, String 路径) {
        if (mime != null && mime.startsWith("image/")) {
            return true;
        }
        String 小写 = 路径 == null ? "" : 路径.toLowerCase(Locale.US);
        return 小写.endsWith(".png") || 小写.endsWith(".jpg") ||
                小写.endsWith(".jpeg") || 小写.endsWith(".gif") ||
                小写.endsWith(".webp") || 小写.endsWith(".bmp");
    }

    private static Bitmap 加载缩略图(String 路径, int 尺寸) {
        File 文件 = new File(路径 == null ? "" : 路径);
        if (!文件.isFile()) {
            return null;
        }
        String 键 = 文件.getAbsolutePath() + "@" + 尺寸;
        Bitmap 缓存 = 缩略图缓存.get(键);
        if (缓存 != null) {
            return 缓存;
        }
        BitmapFactory.Options 选项 = new BitmapFactory.Options();
        选项.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(文件.getAbsolutePath(), 选项);
        int 采样 = 1;
        while (选项.outWidth / 采样 > 尺寸 * 2 ||
                选项.outHeight / 采样 > 尺寸 * 2) {
            采样 *= 2;
        }
        选项.inJustDecodeBounds = false;
        选项.inSampleSize = 采样;
        /* 缩略图不需要 32 位色；RGB_565 把缓存占用减半。淘汰时不主动
         * recycle：缩略图可能仍挂在某个 ImageView 上，回收会造成崩溃；
         * Bitmap 像素内存由 GC 回收。 */
        选项.inPreferredConfig = Bitmap.Config.RGB_565;
        Bitmap 位图 = BitmapFactory.decodeFile(文件.getAbsolutePath(), 选项);
        if (位图 != null) {
            缩略图缓存.put(键, 位图);
        }
        return 位图;
    }

    private static Bitmap 加载完整图片(File 文件) {
        BitmapFactory.Options 选项 = new BitmapFactory.Options();
        选项.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(文件.getAbsolutePath(), 选项);
        int 采样 = 1;
        while (选项.outWidth / 采样 > 1600 ||
                选项.outHeight / 采样 > 1600) {
            采样 *= 2;
        }
        选项.inJustDecodeBounds = false;
        选项.inSampleSize = 采样;
        return BitmapFactory.decodeFile(文件.getAbsolutePath(), 选项);
    }

    private static String 读取文本(File 文件, int 上限) {
        try (InputStream 输入 = new FileInputStream(文件);
             ByteArrayOutputStream 输出 = new ByteArrayOutputStream()) {
            byte[] 缓冲 = new byte[8192];
            int 总数 = 0;
            int 数量;
            while ((数量 = 输入.read(缓冲)) > 0) {
                int 保留 = Math.min(数量, 上限 - 总数);
                输出.write(缓冲, 0, 保留);
                总数 += 保留;
                if (总数 >= 上限) {
                    break;
                }
            }
            byte[] 数据 = 输出.toByteArray();
            for (byte 字节 : 数据) {
                if (字节 == 0) {
                    return null;
                }
            }
            String 文本 = new String(数据, StandardCharsets.UTF_8);
            if (文件.length() > 上限) {
                文本 += "\n…（内容已截断）";
            }
            return 文本;
        } catch (Exception 忽略) {
            return null;
        }
    }

    private static String 文件名(String 路径) {
        if (路径 == null || 路径.isEmpty()) {
            return "附件";
        }
        int 斜杠 = 路径.lastIndexOf('/');
        return 斜杠 >= 0 && 斜杠 + 1 < 路径.length()
                ? 路径.substring(斜杠 + 1) : 路径;
    }

    private static String 格式化大小(long 字节) {
        if (字节 >= 1024 * 1024) {
            return String.format(Locale.US, "%.1f MiB", 字节 / 1048576.0);
        }
        if (字节 >= 1024) {
            return String.format(Locale.US, "%.1f KiB", 字节 / 1024.0);
        }
        return 字节 + " B";
    }
}
