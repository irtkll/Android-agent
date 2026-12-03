package dev.androidagent;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Size;
import android.view.Surface;
import android.view.WindowManager;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.util.Collections;
import java.util.Comparator;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * 摄像头数据获取：按需拍一张 JPEG，供设备感知工具读取/附加给模型。
 *
 * <p>使用 Camera2 单独开一次相机会话，拍完立即关闭，不做预览、不持续占用
 * 摄像头。需要 CAMERA 权限；设备感知总开关和“摄像头”类别由 DeviceSense
 * 在进入这里之前检查。</p>
 */
public final class CameraSense {
    private static final long 默认超时毫秒 = 12000;
    private static final long 最长保留毫秒 = 10 * 60 * 1000L;
    private static final int 最多保留文件 = 24;

    private CameraSense() {
    }

    public static boolean 已授权(Context context) {
        return context != null && context.checkSelfPermission(
                Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED;
    }

    public static boolean 有摄像头(Context context) {
        return context != null && context.getPackageManager()
                .hasSystemFeature(PackageManager.FEATURE_CAMERA_ANY);
    }

    /** 处理 {"op":"sense_camera","lens":"back|front","max_dim":1280}。 */
    public static String handle(JSONObject 请求) {
        Context 上下文 = AgentRuntimeHost.get().applicationContext();
        if (上下文 == null) {
            return 错误("no_context", "App 还没有初始化");
        }
        if (!有摄像头(上下文)) {
            return 错误("camera_unavailable", "这台设备没有可用摄像头");
        }
        if (!已授权(上下文)) {
            return 错误("camera_permission_denied",
                    "缺少相机权限；请在 AndroidAgent 设置里打开“摄像头”类别"
                    + "并授予相机权限");
        }
        String 镜头 = 请求.optString("lens", "back");
        int 最大边长 = (int) 限制(请求.optInt("max_dim", 1280), 320, 4096);
        long 超时毫秒 = 限制(请求.optLong("timeout_ms", 默认超时毫秒),
                2000, 30000);
        try {
            return 拍摄(上下文, 镜头, 最大边长, 超时毫秒);
        } catch (Throwable 错误) {
            return 错误("camera_error",
                    String.valueOf(错误.getMessage()));
        }
    }

    private static String 拍摄(Context 上下文, String 镜头, int 最大边长,
                              long 超时毫秒) throws Exception {
        CameraManager 管理器 = (CameraManager) 上下文.getSystemService(
                Context.CAMERA_SERVICE);
        if (管理器 == null) {
            return 错误("camera_unavailable", "CameraManager 不可用");
        }
        String 相机标识 = 选择相机(管理器, 镜头);
        if (相机标识 == null) {
            return 错误("camera_unavailable", "找不到 " + 镜头 + " 摄像头");
        }
        CameraCharacteristics 特征 = 管理器.getCameraCharacteristics(相机标识);
        Integer 朝向值 = 特征.get(CameraCharacteristics.LENS_FACING);
        String 实际镜头 = 朝向值 != null &&
                朝向值 == CameraCharacteristics.LENS_FACING_FRONT
                ? "front" : "back";
        StreamConfigurationMap 映射 = 特征.get(
                CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
        Size 尺寸 = 选择尺寸(映射 == null ? null
                        : 映射.getOutputSizes(ImageFormat.JPEG),
                最大边长);
        if (尺寸 == null) {
            return 错误("camera_unavailable", "摄像头没有 JPEG 输出尺寸");
        }
        File 文件 = 新文件(上下文);
        if (文件 == null) {
            return 错误("camera_error", "无法创建摄像头输出目录");
        }

        HandlerThread 线程 = new HandlerThread("camera-sense");
        线程.start();
        Handler 处理器 = new Handler(线程.getLooper());
        ImageReader 读取器 = ImageReader.newInstance(尺寸.getWidth(),
                尺寸.getHeight(), ImageFormat.JPEG, 2);
        final CountDownLatch 完成 = new CountDownLatch(1);
        final CameraDevice[] 设备 = new CameraDevice[1];
        final CameraCaptureSession[] 会话 = new CameraCaptureSession[1];
        final String[] 失败 = new String[1];
        final int[] 结果尺寸 = {尺寸.getWidth(), 尺寸.getHeight()};
        final long[] 字节数 = {0};
        final int 方向 = 计算方向(上下文, 特征);

        读取器.setOnImageAvailableListener(reader -> {
            Image 图像 = null;
            try {
                图像 = reader.acquireNextImage();
                if (图像 == null) {
                    return;
                }
                ByteBuffer 缓冲 = 图像.getPlanes()[0].getBuffer();
                byte[] 数据 = new byte[缓冲.remaining()];
                缓冲.get(数据);
                try (FileOutputStream 输出 = new FileOutputStream(文件)) {
                    输出.write(数据);
                }
                字节数[0] = 数据.length;
                结果尺寸[0] = 图像.getWidth();
                结果尺寸[1] = 图像.getHeight();
            } catch (Throwable 错误) {
                失败[0] = "cannot save camera frame: " + 错误.getMessage();
                文件.delete();
            } finally {
                if (图像 != null) {
                    图像.close();
                }
                完成.countDown();
            }
        }, 处理器);

        try {
            管理器.openCamera(相机标识, new CameraDevice.StateCallback() {
                @Override
                public void onOpened(CameraDevice 相机) {
                    设备[0] = 相机;
                    try {
                        相机.createCaptureSession(
                                Collections.singletonList(
                                        读取器.getSurface()),
                                new CameraCaptureSession.StateCallback() {
                                    @Override
                                    public void onConfigured(
                                            CameraCaptureSession 会话对象) {
                                        会话[0] = 会话对象;
                                        try {
                                            CaptureRequest.Builder 构建 =
                                                    相机.createCaptureRequest(
                                                            CameraDevice
                                                                    .TEMPLATE_STILL_CAPTURE);
                                            构建.addTarget(读取器.getSurface());
                                            try {
                                                构建.set(CaptureRequest
                                                                .CONTROL_AF_MODE,
                                                        CaptureRequest
                                                                .CONTROL_AF_MODE_CONTINUOUS_PICTURE);
                                            } catch (Throwable ignored) {
                                            }
                                            try {
                                                构建.set(CaptureRequest
                                                                .JPEG_QUALITY,
                                                        (byte) 90);
                                            } catch (Throwable ignored) {
                                            }
                                            构建.set(CaptureRequest
                                                            .JPEG_ORIENTATION,
                                                    方向);
                                            会话对象.capture(构建.build(),
                                                    new CameraCaptureSession
                                                            .CaptureCallback() {
                                                        @Override
                                                        public void onCaptureFailed(
                                                                CameraCaptureSession
                                                                        session,
                                                                CaptureRequest
                                                                        request,
                                                                android.hardware.camera2.CaptureFailure
                                                                        failure) {
                                                            失败[0] = "camera capture failed";
                                                            完成.countDown();
                                                        }
                                                    }, 处理器);
                                        } catch (Throwable 错误) {
                                            失败[0] = "cannot start capture: " +
                                                    错误.getMessage();
                                            完成.countDown();
                                        }
                                    }

                                    @Override
                                    public void onConfigureFailed(
                                            CameraCaptureSession 会话对象) {
                                        失败[0] = "camera session configuration failed";
                                        完成.countDown();
                                    }
                                }, 处理器);
                    } catch (Throwable 错误) {
                        失败[0] = "cannot create camera session: " +
                                错误.getMessage();
                        完成.countDown();
                    }
                }

                @Override
                public void onDisconnected(CameraDevice 相机) {
                    相机.close();
                    if (设备[0] == 相机) {
                        设备[0] = null;
                    }
                    失败[0] = "camera disconnected";
                    完成.countDown();
                }

                @Override
                public void onError(CameraDevice 相机, int 代码) {
                    相机.close();
                    if (设备[0] == 相机) {
                        设备[0] = null;
                    }
                    失败[0] = "camera open failed (" + 代码 + ")";
                    完成.countDown();
                }
            }, 处理器);

            if (!完成.await(超时毫秒, TimeUnit.MILLISECONDS)) {
                失败[0] = "camera capture timed out";
                文件.delete();
            }
        } finally {
            if (会话[0] != null) {
                try {
                    会话[0].close();
                } catch (Throwable ignored) {
                }
            }
            if (设备[0] != null) {
                try {
                    设备[0].close();
                } catch (Throwable ignored) {
                }
            }
            try {
                读取器.close();
            } catch (Throwable ignored) {
            }
            线程.quitSafely();
            try {
                线程.join(1000);
            } catch (InterruptedException 中断) {
                Thread.currentThread().interrupt();
            }
        }

        if (失败[0] != null) {
            文件.delete();
            return 错误(失败[0].contains("timed out")
                            ? "camera_timeout" : "camera_error",
                    失败[0]);
        }
        if (!文件.isFile() || 文件.length() <= 0) {
            return 错误("camera_error", "摄像头没有返回画面");
        }
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", true);
            结果.put("backend", "camera");
            结果.put("path", 文件.getAbsolutePath());
            结果.put("mime", "image/jpeg");
            结果.put("lens", 实际镜头);
            结果.put("width", 结果尺寸[0]);
            结果.put("height", 结果尺寸[1]);
            结果.put("bytes", 字节数[0] > 0 ? 字节数[0] : 文件.length());
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }

    private static String 选择相机(CameraManager 管理器, String 镜头)
            throws Exception {
        int 目标 = "front".equalsIgnoreCase(镜头)
                ? CameraCharacteristics.LENS_FACING_FRONT
                : CameraCharacteristics.LENS_FACING_BACK;
        String 备用 = null;
        for (String 标识 : 管理器.getCameraIdList()) {
            CameraCharacteristics 特征 = 管理器.getCameraCharacteristics(标识);
            Integer 朝向 = 特征.get(CameraCharacteristics.LENS_FACING);
            if (朝向 != null && 朝向 == 目标) {
                return 标识;
            }
            if (备用 == null) {
                备用 = 标识;
            }
        }
        return 备用;
    }

    private static Size 选择尺寸(Size[] 候选, int 最大边长) {
        if (候选 == null || 候选.length == 0) {
            return null;
        }
        Size 最佳 = null;
        for (Size 尺寸 : 候选) {
            int 长边 = Math.max(尺寸.getWidth(), 尺寸.getHeight());
            if (长边 > 最大边长) {
                continue;
            }
            if (最佳 == null ||
                    长边 > Math.max(最佳.getWidth(), 最佳.getHeight())) {
                最佳 = 尺寸;
            }
        }
        if (最佳 != null) {
            return 最佳;
        }
        for (Size 尺寸 : 候选) {
            int 长边 = Math.max(尺寸.getWidth(), 尺寸.getHeight());
            if (最佳 == null ||
                    长边 < Math.max(最佳.getWidth(), 最佳.getHeight())) {
                最佳 = 尺寸;
            }
        }
        return 最佳;
    }

    private static int 计算方向(Context 上下文,
                              CameraCharacteristics 特征) {
        Integer 传感器值 = 特征.get(CameraCharacteristics.SENSOR_ORIENTATION);
        int 传感器 = 传感器值 == null ? 90 : 传感器值;
        Integer 朝向 = 特征.get(CameraCharacteristics.LENS_FACING);
        boolean 前置 = 朝向 != null &&
                朝向 == CameraCharacteristics.LENS_FACING_FRONT;
        int 屏幕 = 0;
        WindowManager 窗口 = (WindowManager) 上下文.getSystemService(
                Context.WINDOW_SERVICE);
        if (窗口 != null && 窗口.getDefaultDisplay() != null) {
            switch (窗口.getDefaultDisplay().getRotation()) {
                case Surface.ROTATION_90:
                    屏幕 = 90;
                    break;
                case Surface.ROTATION_180:
                    屏幕 = 180;
                    break;
                case Surface.ROTATION_270:
                    屏幕 = 270;
                    break;
                default:
                    屏幕 = 0;
                    break;
            }
        }
        return (传感器 + (前置 ? -屏幕 : 屏幕) + 360) % 360;
    }

    private static File 新文件(Context 上下文) {
        File 目录 = new File(new File(上下文.getFilesDir(), "workspace"),
                "sense-camera");
        if (!目录.exists() && !目录.mkdirs()) {
            return null;
        }
        清理旧文件(目录);
        return new File(目录, "camera-" + System.currentTimeMillis() + ".jpg");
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
            } else if (项.getName().startsWith("camera-")) {
                保留++;
            }
        }
        if (保留 <= 最多保留文件) {
            return;
        }
        java.util.Arrays.sort(文件, Comparator.comparingLong(File::lastModified));
        int 删除数 = 保留 - 最多保留文件;
        for (File 项 : 文件) {
            if (删除数 <= 0) {
                break;
            }
            if (项.isFile() && 项.getName().startsWith("camera-")) {
                项.delete();
                删除数--;
            }
        }
    }

    private static String 错误(String 代码, String 消息) {
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", false);
            结果.put("backend", "camera");
            结果.put("code", 代码);
            结果.put("error", 消息 == null ? 代码 : 消息);
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }

    private static long 限制(long 值, long 最小, long 最大) {
        return Math.max(最小, Math.min(最大, 值));
    }
}
