package dev.androidagent;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.Map;

/**
 * 导出诊断日志：设备控制/配对状态、adb_wireless.json、激活日志和宿主日志尾部。
 *
 * <p>不包含模型 Provider 配置或 API Key；adb 私钥也不会写入。导出的文件可能
 * 包含应用包名、窗口标题和本机路径，发送给他人前请自行检查。</p>
 */
public final class DiagnosticsExport {
    private static final int 尾部字节 = 256 * 1024;
    private static final int 总上限 = 1024 * 1024;

    private DiagnosticsExport() {
    }

    public static File export(Context context) {
        if (context == null) {
            return null;
        }
        try {
            File 目录 = context.getExternalFilesDir("diagnostics");
            if (目录 == null) {
                目录 = new File(context.getFilesDir(), "diagnostics");
            }
            if (!目录.exists() && !目录.mkdirs()) {
                return null;
            }
            String 时间 = new SimpleDateFormat("yyyyMMdd-HHmmss",
                    Locale.US).format(new Date());
            File 文件 = new File(目录, "androidagent-diag-" + 时间 + ".txt");
            StringBuilder 文本 = new StringBuilder(128 * 1024);
            写头部(context, 文本);
            追加文件(文本, new File(context.getFilesDir(), "adb_wireless.json"),
                    "adb_wireless.json", 尾部字节);
            追加文件(文本,
                    new File(context.getFilesDir(), "device_diagnostics.log"),
                    "device_diagnostics.log", 尾部字节);
            追加文件(文本, new File(context.getFilesDir(), "host.log"),
                    "host.log (tail)", 尾部字节);
            追加文件(文本, new File(context.getFilesDir(), "host.log.prev"),
                    "host.log.prev (tail)", 尾部字节);
            追加偏好(context, 文本);
            if (文本.length() > 总上限) {
                文本.setLength(总上限);
                文本.append("\n... truncated at 1 MiB ...\n");
            }
            try (FileOutputStream 输出 = new FileOutputStream(文件)) {
                输出.write(文本.toString().getBytes(StandardCharsets.UTF_8));
            }
            return 文件;
        } catch (Throwable 错误) {
            Log.w("AndroidAgentDiagnostics", "export failed", 错误);
            return null;
        }
    }

    private static void 写头部(Context context, StringBuilder 文本) {
        String 版本 = "";
        long 版本号 = 0;
        try {
            android.content.pm.PackageInfo 信息 = context.getPackageManager()
                    .getPackageInfo(context.getPackageName(), 0);
            版本 = 信息.versionName == null ? "" : 信息.versionName;
            版本号 = Build.VERSION.SDK_INT >= 28 ? 信息.getLongVersionCode()
                                                : 信息.versionCode;
        } catch (Throwable ignored) {
        }
        文本.append("AndroidAgent diagnostics\n");
        文本.append("time=").append(new SimpleDateFormat(
                "yyyy-MM-dd HH:mm:ss", Locale.US).format(new Date())).append('\n');
        文本.append("version=").append(版本)
                .append(" (").append(版本号).append(")\n");
        文本.append("device=").append(Build.MANUFACTURER).append(' ')
                .append(Build.MODEL).append('\n');
        文本.append("android=").append(Build.VERSION.RELEASE)
                .append(" sdk=").append(Build.VERSION.SDK_INT).append('\n');
        文本.append("device_mode=").append(AgentRuntimeHost.deviceMode(context))
                .append(" enabled=").append(AgentRuntimeHost.deviceEnabled(context))
                .append('\n');
        文本.append("note=may contain package names, window titles and paths; "
                + "no model API keys or adb private key are included\n\n");
    }

    private static void 追加文件(StringBuilder 文本, File 文件, String 标题,
                              int 上限) {
        if (文件 == null || !文件.isFile()) {
            return;
        }
        文本.append("==== ").append(标题).append(" ====\n");
        try (RandomAccessFile 读取 = new RandomAccessFile(文件, "r")) {
            long 长度 = 读取.length();
            long 起点 = Math.max(0, 长度 - 上限);
            读取.seek(起点);
            byte[] 缓冲 = new byte[(int) (长度 - 起点)];
            读取.readFully(缓冲);
            String 内容 = new String(缓冲, StandardCharsets.UTF_8);
            if (起点 > 0) {
                文本.append("... last ").append(缓冲.length)
                        .append(" bytes ...\n");
            }
            文本.append(脱敏(内容)).append('\n');
        } catch (Throwable 错误) {
            文本.append("(read failed: ").append(错误.getMessage())
                    .append(")\n");
        }
    }

    private static void 追加偏好(Context context, StringBuilder 文本) {
        文本.append("==== agent_background.xml (values redacted) ====\n");
        try {
            SharedPreferences 偏好 = AgentRuntimeHost.preferences(context);
            for (Map.Entry<String, ?> 项 : 偏好.getAll().entrySet()) {
                String 键 = 项.getKey();
                Object 值 = 项.getValue();
                if (值 instanceof String && 敏感键(键)) {
                    文本.append(键).append("=***\n");
                } else {
                    文本.append(键).append('=').append(String.valueOf(值))
                            .append('\n');
                }
            }
        } catch (Throwable 错误) {
            文本.append("(read failed: ").append(错误.getMessage())
                    .append(")\n");
        }
        文本.append('\n');
    }

    private static boolean 敏感键(String 键) {
        String 小写 = 键 == null ? "" : 键.toLowerCase(Locale.ROOT);
        return 小写.contains("key") || 小写.contains("token") ||
                小写.contains("secret") || 小写.contains("password") ||
                小写.contains("authorization");
    }

    private static String 脱敏(String 内容) {
        if (内容 == null) {
            return "";
        }
        StringBuilder 结果 = new StringBuilder(内容.length());
        for (String 行 : 内容.split("\n", -1)) {
            String 小写 = 行.toLowerCase(Locale.ROOT);
            if (小写.contains("\"api_key\"") || 小写.contains("\"token\"") ||
                小写.contains("\"secret\"") || 小写.contains("\"password\"") ||
                小写.contains("authorization")) {
                结果.append("(redacted sensitive line)\n");
            } else {
                结果.append(行).append('\n');
            }
        }
        return 结果.toString();
    }
}
