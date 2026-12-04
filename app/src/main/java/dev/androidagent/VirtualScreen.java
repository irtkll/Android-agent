package dev.androidagent;

import android.app.ActivityOptions;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.net.Uri;
import android.os.Handler;
import android.os.HandlerThread;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.Comparator;

/**
 * 虚拟屏幕：由 App 自己创建并持有一个独立 VirtualDisplay，把模型要用的应用
 * 启动在里面，用户继续使用物理屏幕。
 *
 * <p>关键点：模拟副屏（overlay_display_devices）归系统所有，普通 App/root
 * 用 am start --display 会被 SafeActivityOptions 拒绝；只有 VirtualDisplay
 * 的所有者 UID 才能把 Activity 启动进去。因此这里由 App 进程创建 display，
 * 并用 ActivityOptions.setLaunchDisplayId 启动目标应用。画面通过
 * ImageReader 直接取帧，输入由 tools.device 的 ADB 后端用
 * `input -d <display_id>` 注入。</p>
 */
public final class VirtualScreen {
    private static final int 默认宽 = 720;
    private static final int 默认高 = 1600;
    private static final int 默认密度 = 320;
    private static final long 帧间隔毫秒 = 150;
    private static final long 最长保留毫秒 = 10 * 60 * 1000L;
    private static final int 最多保留文件 = 24;

    private static final VirtualScreen 实例 = new VirtualScreen();

    private final Object 锁 = new Object();
    private Context 应用;
    private HandlerThread 线程;
    private Handler 处理器;
    private VirtualDisplay 显示;
    private ImageReader 读取器;
    private Bitmap 最新位图;
    private long 最后帧时刻;
    private long 上次复制时刻;
    private int 宽 = 默认宽;
    private int 高 = 默认高;
    private int 密度 = 默认密度;
    private int 显示号 = -1;
    private boolean 公共;
    private boolean 关闭中;
    private String 名称 = "AndroidAgent virtual screen";
    private String 最后错误 = "";

    private VirtualScreen() {
    }

    /** 不是 virtual_screen 请求时返回 null，交回其他处理器。 */
    public static String handleIfVirtual(String requestJson) {
        try {
            JSONObject 请求 = new JSONObject(
                    requestJson == null ? "{}" : requestJson);
            if (!"virtual_screen".equals(请求.optString("op", ""))) {
                return null;
            }
            return 处理(请求).toString();
        } catch (Exception 错误) {
            return 错误("invalid_request", String.valueOf(错误.getMessage()))
                    .toString();
        }
    }

    private static JSONObject 处理(JSONObject 请求) {
        String 动作 = 请求.optString("action", "state");
        VirtualScreen 屏幕 = 实例;
        switch (动作) {
            case "create":
            case "open":
                return 屏幕.创建(请求);
            case "launch":
                return 屏幕.启动应用(请求);
            case "screenshot":
            case "capture":
                return 屏幕.截图(请求);
            case "close":
            case "destroy":
                return 屏幕.关闭();
            case "state":
                return 屏幕.状态();
            default:
                return 错误("invalid_action",
                        "virtual screen action must be create, launch, "
                        + "screenshot, close, or state");
        }
    }

    private JSONObject 创建(JSONObject 请求) {
        Context 上下文 = AgentRuntimeHost.get().applicationContext();
        if (上下文 == null) {
            return 错误("no_context", "App 还没有初始化");
        }
        synchronized (锁) {
            应用 = 上下文;
            if (显示 != null) {
                return 状态锁定();
            }
            宽 = 限制(请求.optInt("width", 默认宽), 320, 2400);
            高 = 限制(请求.optInt("height", 默认高), 320, 3200);
            密度 = 限制(请求.optInt("density", 默认密度), 120, 640);
            公共 = 请求.optBoolean("public", true);
            try {
                初始化线程锁定();
                关闭中 = false;
                读取器 = ImageReader.newInstance(宽, 高,
                        PixelFormat.RGBA_8888, 2);
                读取器.setOnImageAvailableListener(
                        this::处理图像, 处理器);
                DisplayManager 管理器 = (DisplayManager) 应用.getSystemService(
                        Context.DISPLAY_SERVICE);
                if (管理器 == null) {
                    return 错误("display_unavailable",
                            "DisplayManager 不可用");
                }
                /* 1<<6 是隐藏的 VIRTUAL_DISPLAY_FLAG_SUPPORTS_TOUCH；让
                 * system_server 把该屏幕当作可触摸的独立显示。 */
                int 标志 = DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY
                        | (1 << 6);
                if (公共) {
                    标志 |= DisplayManager.VIRTUAL_DISPLAY_FLAG_PUBLIC;
                }
                显示 = 管理器.createVirtualDisplay(名称, 宽, 高, 密度,
                        读取器.getSurface(), 标志, null, 处理器);
                if (显示 == null || 显示.getDisplay() == null) {
                    释放锁定();
                    return 错误("display_failed", "无法创建虚拟屏幕");
                }
                显示号 = 显示.getDisplay().getDisplayId();
                最后错误 = "";
                return 状态锁定();
            } catch (Throwable 错误) {
                释放锁定();
                最后错误 = String.valueOf(错误.getMessage());
                return 错误("display_failed", 最后错误);
            }
        }
    }

    private JSONObject 启动应用(JSONObject 请求) {
        synchronized (锁) {
            if (显示 == null || 应用 == null || 显示号 < 0) {
                return 错误("display_not_created",
                        "create the virtual screen first");
            }
        }
        Context 上下文 = 应用;
        String 包名 = 请求.optString("package", "");
        String 活动 = 请求.optString("activity", "");
        String 地址 = 请求.optString("uri", "");
        if (包名.equals(应用.getPackageName())) {
            /* 把 Agent 自己搬到虚拟屏，关闭虚拟屏时会把当前会话的 Activity
             * 一起销毁；控制目标永远不应该是宿主 App 本身。 */
            return 错误("invalid_target",
                    "cannot launch the Agent itself on the virtual screen");
        }
        if (包名.isEmpty() && 地址.isEmpty() && 活动.isEmpty()) {
            return 错误("missing_target",
                    "launch requires package, activity, or uri");
        }
        try {
            Intent 意图;
            if (!地址.isEmpty()) {
                意图 = new Intent(Intent.ACTION_VIEW, Uri.parse(地址));
                if (!包名.isEmpty()) {
                    意图.setPackage(包名);
                }
            } else if (!活动.isEmpty() && !包名.isEmpty()) {
                意图 = new Intent();
                意图.setClassName(包名, 活动);
            } else {
                意图 = 上下文.getPackageManager()
                        .getLaunchIntentForPackage(包名);
                if (意图 == null) {
                    return 错误("package_not_found",
                            "no launcher activity for " + 包名);
                }
            }
            意图.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                    | Intent.FLAG_ACTIVITY_MULTIPLE_TASK);
            ActivityOptions 选项 = ActivityOptions.makeBasic();
            选项.setLaunchDisplayId(显示号);
            上下文.startActivity(意图, 选项.toBundle());
            JSONObject 结果 = 状态锁定();
            try {
                结果.put("launched", 包名.isEmpty() ? 地址 : 包名);
            } catch (JSONException ignored) {
            }
            return 结果;
        } catch (Throwable 错误) {
            synchronized (锁) {
                最后错误 = String.valueOf(错误.getMessage());
            }
            return 错误("launch_failed", 最后错误);
        }
    }

    private JSONObject 截图(JSONObject 请求) {
        int 等待毫秒 = 限制(请求.optInt("wait_ms", 1200), 0, 10000);
        Bitmap 位图;
        int 帧宽;
        int 帧高;
        long 年龄;
        synchronized (锁) {
            if (显示 == null) {
                return 错误("display_not_created",
                        "create the virtual screen first");
            }
        }
        long 截止 = System.currentTimeMillis() + 等待毫秒;
        for (;;) {
            synchronized (锁) {
                if (最新位图 != null) {
                    位图 = 最新位图.copy(Bitmap.Config.ARGB_8888, false);
                    帧宽 = 最新位图.getWidth();
                    帧高 = 最新位图.getHeight();
                    年龄 = System.currentTimeMillis() - 最后帧时刻;
                    break;
                }
            }
            if (System.currentTimeMillis() >= 截止) {
                return 错误("no_frame",
                        "the virtual screen has not produced a frame yet");
            }
            try {
                Thread.sleep(50);
            } catch (InterruptedException 中断) {
                Thread.currentThread().interrupt();
                return 错误("cancelled", "screenshot interrupted");
            }
        }
        File 文件 = 新文件();
        if (文件 == null) {
            位图.recycle();
            return 错误("io_error", "无法创建虚拟屏幕截图目录");
        }
        try (FileOutputStream 输出 = new FileOutputStream(文件)) {
            int 质量 = 限制(请求.optInt("quality", 85), 40, 100);
            if (!位图.compress(Bitmap.CompressFormat.JPEG, 质量, 输出)) {
                文件.delete();
                return 错误("encode_failed", "JPEG 编码失败");
            }
        } catch (Throwable 错误) {
            文件.delete();
            return 错误("io_error", String.valueOf(错误.getMessage()));
        } finally {
            位图.recycle();
        }
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", true);
            结果.put("display_id", 显示号);
            结果.put("path", 文件.getAbsolutePath());
            结果.put("mime", "image/jpeg");
            结果.put("width", 帧宽);
            结果.put("height", 帧高);
            结果.put("bytes", 文件.length());
            结果.put("age_ms", 年龄);
        } catch (JSONException ignored) {
        }
        return 结果;
    }

    private JSONObject 关闭() {
        synchronized (锁) {
            释放锁定();
            return 成功();
        }
    }

    private JSONObject 状态() {
        synchronized (锁) {
            return 状态锁定();
        }
    }

    private JSONObject 状态锁定() {
        JSONObject 结果 = new JSONObject();
        try {
            boolean 已创建 = 显示 != null;
            结果.put("ok", true);
            结果.put("created", 已创建);
            if (已创建) {
                结果.put("display_id", 显示号);
                结果.put("width", 宽);
                结果.put("height", 高);
                结果.put("density", 密度);
                结果.put("public", 公共);
                结果.put("has_frame", 最新位图 != null);
                if (最新位图 != null) {
                    结果.put("last_frame_ms",
                            Math.max(0, System.currentTimeMillis() - 最后帧时刻));
                }
            }
            if (!最后错误.isEmpty()) {
                结果.put("last_error", 最后错误);
            }
        } catch (JSONException ignored) {
        }
        return 结果;
    }

    /* ------------------------------------------------------------------ */
    /* 帧与生命周期                                                        */
    /* ------------------------------------------------------------------ */

    private void 初始化线程锁定() {
        if (线程 != null) {
            return;
        }
        线程 = new HandlerThread("virtual-screen");
        线程.start();
        处理器 = new Handler(线程.getLooper());
    }

    private void 处理图像(ImageReader 读取器) {
        Image 图像 = null;
        try {
            图像 = 读取器.acquireLatestImage();
            if (图像 == null) {
                return;
            }
            long 现在 = System.currentTimeMillis();
            if (现在 - 上次复制时刻 < 帧间隔毫秒) {
                return;
            }
            synchronized (锁) {
                /* 释放虚拟屏会 close ImageReader；如果回调已经拿到 Image，
                 * 它的 ByteBuffer 在 close 后可能失效，直接 copy 会 SIGSEGV。
                 * 复制过程放在同一把锁里，close 必须等这一帧复制完。 */
                if (关闭中 || 显示 == null || this.读取器 != 读取器) {
                    return;
                }
                Image.Plane[] 平面数组 = 图像.getPlanes();
                if (平面数组 == null || 平面数组.length == 0) {
                    return;
                }
                Image.Plane 平面 = 平面数组[0];
                if (平面.getPixelStride() != 4) {
                    最后错误 = "unexpected pixel stride " +
                            平面.getPixelStride();
                    return;
                }
                int 行步长 = 平面.getRowStride();
                if (行步长 <= 0 || 行步长 % 4 != 0 ||
                        行步长 < 宽 * 4) {
                    最后错误 = "invalid image row stride " + 行步长;
                    return;
                }
                ByteBuffer 缓冲 = 平面.getBuffer();
                if (缓冲 == null) {
                    return;
                }
                long 需要 = (long) 行步长 * 高;
                if (需要 > Integer.MAX_VALUE ||
                        缓冲.capacity() < 需要) {
                    最后错误 = "image buffer is smaller than the frame";
                    return;
                }
                缓冲.rewind();
                if (缓冲.remaining() < 需要) {
                    最后错误 = "image buffer is incomplete";
                    return;
                }
                int 带边宽 = 行步长 / 4;
                Bitmap 带边 = Bitmap.createBitmap(
                        带边宽, 高, Bitmap.Config.ARGB_8888);
                带边.copyPixelsFromBuffer(缓冲);
                Bitmap 裁剪;
                if (带边宽 == 宽) {
                    裁剪 = 带边;
                } else {
                    裁剪 = Bitmap.createBitmap(带边, 0, 0, 宽, 高);
                    带边.recycle();
                }
                if (最新位图 != null) {
                    最新位图.recycle();
                }
                最新位图 = 裁剪;
                最后帧时刻 = 现在;
                上次复制时刻 = 现在;
            }
        } catch (Throwable 错误) {
            synchronized (锁) {
                最后错误 = String.valueOf(错误.getMessage());
            }
        } finally {
            if (图像 != null) {
                图像.close();
            }
        }
    }

    private void 释放锁定() {
        关闭中 = true;
        if (读取器 != null) {
            try {
                读取器.setOnImageAvailableListener(null, null);
                读取器.close();
            } catch (Throwable ignored) {
            }
            读取器 = null;
        }
        if (显示 != null) {
            try {
                显示.release();
            } catch (Throwable ignored) {
            }
            显示 = null;
        }
        if (最新位图 != null) {
            最新位图.recycle();
            最新位图 = null;
        }
        显示号 = -1;
        公共 = false;
    }

    private File 新文件() {
        if (应用 == null) {
            return null;
        }
        File 目录 = new File(new File(应用.getFilesDir(), "workspace"),
                "virtual-screen");
        if (!目录.exists() && !目录.mkdirs()) {
            return null;
        }
        清理旧文件(目录);
        return new File(目录,
                "vs-" + System.currentTimeMillis() + ".jpg");
    }

    private static void 清理旧文件(File 目录) {
        File[] 文件 = 目录.listFiles();
        if (文件 == null || 文件.length == 0) {
            return;
        }
        long 截止 = System.currentTimeMillis() - 最长保留毫秒;
        int 保留 = 0;
        for (File 项 : 文件) {
            if (项.lastModified() < 截止) {
                项.delete();
            } else if (项.getName().startsWith("vs-")) {
                保留++;
            }
        }
        if (保留 <= 最多保留文件) {
            return;
        }
        Arrays.sort(文件, Comparator.comparingLong(File::lastModified));
        int 删除数 = 保留 - 最多保留文件;
        for (File 项 : 文件) {
            if (删除数 <= 0) {
                break;
            }
            if (项.isFile() && 项.getName().startsWith("vs-")) {
                项.delete();
                删除数--;
            }
        }
    }

    private static JSONObject 成功() {
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", true);
        } catch (JSONException ignored) {
        }
        return 结果;
    }

    private static JSONObject 错误(String 代码, String 消息) {
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", false);
            结果.put("code", 代码);
            结果.put("error", 消息 == null ? 代码 : 消息);
        } catch (JSONException ignored) {
        }
        return 结果;
    }

    private static int 限制(int 值, int 最小, int 最大) {
        return Math.max(最小, Math.min(最大, 值));
    }
}
