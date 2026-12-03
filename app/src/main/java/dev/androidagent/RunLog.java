package dev.androidagent;

import android.content.Context;
import android.content.pm.PackageInfo;
import android.os.Build;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * 一次软件运行一份日志：App 进程启动时新建文件，App 和宿主都追加到它。
 * 文件名包含设备名和启动时间，导出时按运行日志多选。
 */
public final class RunLog {
    private static final Object 锁 = new Object();
    private static final SimpleDateFormat 文件时间 =
            new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US);
    private static final SimpleDateFormat 行时间 =
            new SimpleDateFormat("MM-dd HH:mm:ss.SSS", Locale.US);

    private static File 当前文件;
    private static String 当前路径 = "";

    private RunLog() {
    }

    public static synchronized void ensureStarted(Context context) {
        if (当前文件 != null || context == null) {
            return;
        }
        File 目录 = new File(context.getFilesDir(), "logs");
        if (!目录.isDirectory() && !目录.mkdirs()) {
            return;
        }
        String 设备 = 设备标签();
        File 文件 = new File(目录, "AndroidAgent-" + 设备 + "-" +
                文件时间.format(new Date()) + ".log");
        当前文件 = 文件;
        当前路径 = 文件.getAbsolutePath();
        写头部(context, 文件);
    }

    public static String currentPath() {
        synchronized (锁) {
            return 当前路径;
        }
    }

    public static File currentFile() {
        synchronized (锁) {
            return 当前文件;
        }
    }

    public static void append(String 标签, String 文本) {
        synchronized (锁) {
            if (当前文件 == null) {
                return;
            }
            String 行 = 行时间.format(new Date()) + " [" + 标签 + "] " +
                    (文本 == null ? "" : 文本) + "\n";
            try (FileOutputStream 输出 =
                         new FileOutputStream(当前文件, true)) {
                输出.write(行.getBytes(StandardCharsets.UTF_8));
            } catch (Throwable ignored) {
            }
        }
    }

    public static List<File> list(Context context) {
        File 目录 = new File(context.getFilesDir(), "logs");
        File[] 文件 = 目录.listFiles((目录项, 名称) ->
                名称.endsWith(".log"));
        List<File> 结果 = new ArrayList<>();
        if (文件 != null) {
            结果.addAll(Arrays.asList(文件));
        }
        结果.sort(Comparator.comparingLong(File::lastModified).reversed());
        return 结果;
    }

    public static String describe(File 文件) {
        long 大小 = 文件.length();
        String 大小文本 = 大小 < 1024
                ? 大小 + " B"
                : (大小 < 1024 * 1024
                        ? String.format(Locale.US, "%.1f KB", 大小 / 1024.0)
                        : String.format(Locale.US, "%.1f MB",
                                大小 / (1024.0 * 1024.0)));
        return 文件.getName() + " · " + 大小文本;
    }

    private static void 写头部(Context context, File 文件) {
        String 版本 = "";
        long 版本号 = 0;
        try {
            PackageInfo 信息 = context.getPackageManager()
                    .getPackageInfo(context.getPackageName(), 0);
            版本 = 信息.versionName == null ? "" : 信息.versionName;
            版本号 = Build.VERSION.SDK_INT >= 28
                    ? 信息.getLongVersionCode() : 信息.versionCode;
        } catch (Throwable ignored) {
        }
        append("run", "===== AndroidAgent run start =====");
        append("run", "version=" + 版本 + " (" + 版本号 + ")");
        append("run", "device=" + Build.MANUFACTURER + " " + Build.MODEL);
        append("run", "android=" + Build.VERSION.RELEASE + " sdk=" +
                Build.VERSION.SDK_INT);
        append("run", "pid=" + android.os.Process.myPid());
    }

    private static String 设备标签() {
        String 原始 = (Build.MANUFACTURER + "-" + Build.MODEL).trim();
        StringBuilder 结果 = new StringBuilder(原始.length());
        for (int 索引 = 0; 索引 < 原始.length(); 索引++) {
            char 字符 = 原始.charAt(索引);
            if ((字符 >= 'a' && 字符 <= 'z') ||
                    (字符 >= 'A' && 字符 <= 'Z') ||
                    (字符 >= '0' && 字符 <= '9') ||
                    字符 == '.' || 字符 == '_' || 字符 == '-') {
                结果.append(字符);
            } else {
                结果.append('_');
            }
        }
        return 结果.length() == 0 ? "device" : 结果.toString();
    }
}
