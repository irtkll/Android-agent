package dev.androidagent;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.hardware.input.InputManager;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.InputDevice;
import android.view.WindowManager;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.Locale;
import java.util.Set;

/**
 * 传感器与输入设备感知：把加速度、陀螺仪、旋转矢量、光照、距离、气压、
 * 温湿度、步数、心率等传感器采样成低频状态和少量语义事件，同时枚举
 * 已连接的键盘/鼠标/手柄/触控笔等输入设备。
 *
 * <p>不是把原始 100 Hz 采样塞给模型，而是先在本机做低速滤波和状态判断：
 * 静止/移动/晃动、屏幕朝上/朝下/竖直、倾斜角、朝向、光照等级、靠近/远离、
 * 拿起点亮等。数值快照随 sense_state 一起返回，事件写入 DeviceSense 的
 * 事件环，由 device.sense 插件汇总成系统提示和 device_sensors 工具输出。</p>
 */
public final class SensorSense implements SensorEventListener {
    public interface 事件回调 {
        void 记录(String 类型, String 文本, long 时间毫秒);
    }

    private static final float 重力滤波系数 = 0.85f;
    private static final float 静止阈值 = 0.18f;       // m/s^2
    private static final float 静止角速度阈值 = 12f;    // deg/s
    private static final float 晃动阈值 = 18f;         // m/s^2
    private static final long 晃动间隔毫秒 = 2000;
    private static final long 拿起间隔毫秒 = 5000;
    private static final long 翻转间隔毫秒 = 1200;
    private static final long 光照间隔毫秒 = 4000;
    private static final long 步数事件间隔 = 50;
    private static final long 环境事件间隔毫秒 = 30000;

    private static SensorSense 实例;

    private final Object 锁 = new Object();
    private Context 应用;
    private SensorManager 管理器;
    private InputManager 输入管理器;
    private HandlerThread 线程;
    private Handler 处理器;
    private 事件回调 回调;
    private volatile boolean 运行;

    private volatile boolean 运动启用;
    private volatile boolean 环境启用;

    private Sensor 加速度传感器;
    private Sensor 陀螺仪传感器;
    private Sensor 磁场传感器;
    private Sensor 旋转矢量传感器;
    private Sensor 光线传感器;
    private Sensor 距离传感器;
    private Sensor 气压传感器;
    private Sensor 温度传感器;
    private Sensor 湿度传感器;
    private Sensor 心率传感器;
    private Sensor 步数传感器;
    private Sensor 显著运动传感器;
    private Sensor 静止检测传感器;
    private Sensor 运动检测传感器;
    private final Set<String> 可用传感器 = new LinkedHashSet<>();

    private boolean 有加速度;
    private boolean 有重力;
    private boolean 有陀螺仪;
    private boolean 有旋转;
    private boolean 有光线;
    private boolean 有距离;
    private boolean 有气压;
    private boolean 有温度;
    private boolean 有湿度;
    private boolean 有步数;
    private boolean 有心率;

    private float 重力x;
    private float 重力y;
    private float 重力z = 9.80665f;
    private float 线性幅值;
    private float 角速度幅值;       // deg/s
    private float 光线lux;
    private float 距离厘米;
    private boolean 距离近;
    private float 气压hpa;
    private float 环境温度c;
    private float 湿度pct;
    private int 心率bpm;
    private long 步数总数;
    private long 上次步数值;
    private float 倾斜度;
    private float 方位角 = -1;

    private String 运动状态 = "unknown";
    private String 姿态 = "unknown";
    private long 静止起始;
    private long 上次晃动;
    private long 上次拿起;
    private long 上次翻转;
    private long 上次光照事件;
    private long 上次气压事件;
    private long 上次温度事件;
    private long 上次湿度事件;
    private int 光照等级 = -1;

    private boolean 输入监听已注册;
    private InputManager.InputDeviceListener 输入监听;
    private final ArrayList<待发事件> 待发 = new ArrayList<>();
    private final float[] 旋转矩阵 = new float[9];
    private final float[] 旋转方向 = new float[3];

    private static final class 待发事件 {
        final String 类型;
        final String 文本;
        final long 时间毫秒;

        待发事件(String 类型, String 文本, long 时间毫秒) {
            this.类型 = 类型;
            this.文本 = 文本;
            this.时间毫秒 = 时间毫秒;
        }
    }

    private SensorSense() {
    }

    public static synchronized SensorSense 获取() {
        if (实例 == null) {
            实例 = new SensorSense();
        }
        return 实例;
    }

    /** 由 DeviceSense 在设备感知开始配置时调用；重复调用无副作用。 */
    public static void 启动(Context context, boolean 运动, boolean 环境,
                          事件回调 回调) {
        if (context == null) {
            return;
        }
        SensorSense 感知 = 获取();
        synchronized (感知.锁) {
            感知.应用 = context.getApplicationContext();
            感知.回调 = 回调;
            boolean 需要注册 = !感知.运行 ||
                    感知.运动启用 != 运动 || 感知.环境启用 != 环境;
            if (!感知.运行) {
                感知.初始化锁定();
                感知.运行 = true;
            }
            感知.运动启用 = 运动;
            感知.环境启用 = 环境;
            if (需要注册) {
                感知.重新注册锁定();
            }
        }
    }

    /** 设备感知类别变化时调用，只重配监听，不重建线程。 */
    public static void 配置(boolean 运动, boolean 环境) {
        SensorSense 感知 = 实例;
        if (感知 == null) {
            return;
        }
        synchronized (感知.锁) {
            if (感知.运动启用 == 运动 && 感知.环境启用 == 环境) {
                return;
            }
            感知.运动启用 = 运动;
            感知.环境启用 = 环境;
            感知.重新注册锁定();
        }
    }

    /** 设备感知停止时注销采样，保留线程和输入设备监听。 */
    public static void 暂停() {
        SensorSense 感知 = 实例;
        if (感知 == null) {
            return;
        }
        synchronized (感知.锁) {
            感知.运动启用 = false;
            感知.环境启用 = false;
            if (感知.管理器 != null) {
                感知.管理器.unregisterListener(感知);
            }
        }
    }

    public static boolean 运行中() {
        SensorSense 感知 = 实例;
        return 感知 != null && 感知.运行;
    }

    public static JSONObject 状态() {
        SensorSense 感知 = 实例;
        if (感知 == null || !感知.运行) {
            return null;
        }
        synchronized (感知.锁) {
            return 感知.构建状态锁定();
        }
    }

    public static JSONArray 输入设备() {
        SensorSense 感知 = 实例;
        if (感知 == null || !感知.运行) {
            return new JSONArray();
        }
        return 感知.构建输入设备();
    }

    public static int 传感器数量() {
        SensorSense 感知 = 实例;
        if (感知 == null) {
            return 0;
        }
        synchronized (感知.锁) {
            return 感知.可用传感器.size();
        }
    }

    /* ------------------------------------------------------------------ */
    /* 初始化与注册                                                        */
    /* ------------------------------------------------------------------ */

    private void 初始化锁定() {
        管理器 = (SensorManager) 应用.getSystemService(Context.SENSOR_SERVICE);
        输入管理器 = (InputManager) 应用.getSystemService(
                Context.INPUT_SERVICE);
        线程 = new HandlerThread("device-sensors");
        线程.start();
        处理器 = new Handler(线程.getLooper());
        收集传感器();
        注册输入监听锁定();
    }

    private void 收集传感器() {
        可用传感器.clear();
        if (管理器 == null) {
            return;
        }
        加速度传感器 = 注册名称("accelerometer",
                Sensor.TYPE_ACCELEROMETER);
        陀螺仪传感器 = 注册名称("gyroscope", Sensor.TYPE_GYROSCOPE);
        磁场传感器 = 注册名称("magnetometer", Sensor.TYPE_MAGNETIC_FIELD);
        旋转矢量传感器 = 注册名称("rotation vector",
                Sensor.TYPE_ROTATION_VECTOR);
        光线传感器 = 注册名称("light", Sensor.TYPE_LIGHT);
        距离传感器 = 注册名称("proximity", Sensor.TYPE_PROXIMITY);
        气压传感器 = 注册名称("pressure", Sensor.TYPE_PRESSURE);
        温度传感器 = 注册名称("temperature",
                Sensor.TYPE_AMBIENT_TEMPERATURE);
        湿度传感器 = 注册名称("humidity",
                Sensor.TYPE_RELATIVE_HUMIDITY);
        心率传感器 = 注册名称("heart rate", Sensor.TYPE_HEART_RATE);
        步数传感器 = 注册名称("step counter", Sensor.TYPE_STEP_COUNTER);
        显著运动传感器 = 注册名称("significant motion",
                Sensor.TYPE_SIGNIFICANT_MOTION);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            静止检测传感器 = 注册名称("stationary detect",
                    Sensor.TYPE_STATIONARY_DETECT);
            运动检测传感器 = 注册名称("motion detect",
                    Sensor.TYPE_MOTION_DETECT);
        }
    }

    private Sensor 注册名称(String 名称, int 类型) {
        Sensor 传感器 = 管理器.getDefaultSensor(类型);
        if (传感器 != null) {
            可用传感器.add(名称);
        }
        return 传感器;
    }

    private void 重新注册锁定() {
        if (管理器 == null || 处理器 == null) {
            return;
        }
        管理器.unregisterListener(this);
        if (运动启用) {
            注册传感器(加速度传感器, SensorManager.SENSOR_DELAY_NORMAL);
            注册传感器(陀螺仪传感器, SensorManager.SENSOR_DELAY_NORMAL);
            /* 方位角由旋转矢量提供；磁力计不再单独采样，省一份高频回调。 */
            注册传感器(旋转矢量传感器,
                    SensorManager.SENSOR_DELAY_NORMAL);
            if (步数传感器 != null && 有活动识别权限()) {
                注册传感器(步数传感器, SensorManager.SENSOR_DELAY_NORMAL);
            }
            if (显著运动传感器 != null) {
                管理器.registerListener(this, 显著运动传感器,
                        SensorManager.SENSOR_DELAY_NORMAL, 处理器);
            }
            注册传感器(静止检测传感器, SensorManager.SENSOR_DELAY_NORMAL);
            注册传感器(运动检测传感器, SensorManager.SENSOR_DELAY_NORMAL);
        }
        if (环境启用) {
            注册传感器(光线传感器, SensorManager.SENSOR_DELAY_NORMAL);
            注册传感器(距离传感器, SensorManager.SENSOR_DELAY_NORMAL);
            注册传感器(气压传感器, SensorManager.SENSOR_DELAY_NORMAL);
            注册传感器(温度传感器, SensorManager.SENSOR_DELAY_NORMAL);
            注册传感器(湿度传感器, SensorManager.SENSOR_DELAY_NORMAL);
            if (心率传感器 != null && 有心率权限()) {
                注册传感器(心率传感器, SensorManager.SENSOR_DELAY_NORMAL);
            }
        }
    }

    private void 注册传感器(Sensor 传感器, int 延迟) {
        if (传感器 != null) {
            管理器.registerListener(this, 传感器, 延迟, 处理器);
        }
    }

    private boolean 有活动识别权限() {
        return 应用 != null && 应用.checkSelfPermission(
                Manifest.permission.ACTIVITY_RECOGNITION)
                == PackageManager.PERMISSION_GRANTED;
    }

    private boolean 有心率权限() {
        return 应用 != null && 应用.checkSelfPermission(
                Manifest.permission.BODY_SENSORS)
                == PackageManager.PERMISSION_GRANTED;
    }

    private void 注册输入监听锁定() {
        if (输入管理器 == null || 输入监听已注册) {
            return;
        }
        输入监听 = new InputManager.InputDeviceListener() {
            @Override
            public void onInputDeviceAdded(int 设备号) {
                输入变化("connected", 设备号);
            }

            @Override
            public void onInputDeviceRemoved(int 设备号) {
                输入变化("disconnected", 设备号);
            }

            @Override
            public void onInputDeviceChanged(int 设备号) {
                输入变化("changed", 设备号);
            }
        };
        try {
            输入管理器.registerInputDeviceListener(输入监听, 处理器);
            输入监听已注册 = true;
        } catch (Throwable ignored) {
        }
    }

    private void 输入变化(String 动作, int 设备号) {
        String 文本;
        InputDevice 设备 = 输入管理器 == null
                ? null : 输入管理器.getInputDevice(设备号);
        if (设备 != null) {
            String 名称 = 设备.getName();
            文本 = "input device " + 动作 + ": " +
                    (名称 == null || 名称.isEmpty()
                            ? "#" + 设备号 : 名称) +
                    " (" + 分类(设备) + ")";
        } else {
            文本 = "input device " + 动作 + ": #" + 设备号;
        }
        直接发出("input", 文本, System.currentTimeMillis());
    }

    /* ------------------------------------------------------------------ */
    /* 传感器回调                                                          */
    /* ------------------------------------------------------------------ */

    @Override
    public void onSensorChanged(SensorEvent 事件) {
        if (事件 == null || 事件.sensor == null) {
            return;
        }
        long 现在 = System.currentTimeMillis();
        ArrayList<待发事件> 输出事件;
        synchronized (锁) {
            switch (事件.sensor.getType()) {
                case Sensor.TYPE_ACCELEROMETER:
                    处理加速度(事件, 现在);
                    break;
                case Sensor.TYPE_GYROSCOPE:
                    处理陀螺仪(事件);
                    break;
                case Sensor.TYPE_ROTATION_VECTOR:
                    处理旋转矢量(事件);
                    break;
                case Sensor.TYPE_LIGHT:
                    处理光照(事件, 现在);
                    break;
                case Sensor.TYPE_PROXIMITY:
                    处理距离(事件, 现在);
                    break;
                case Sensor.TYPE_PRESSURE:
                    处理气压(事件, 现在);
                    break;
                case Sensor.TYPE_AMBIENT_TEMPERATURE:
                    处理温度(事件, 现在);
                    break;
                case Sensor.TYPE_RELATIVE_HUMIDITY:
                    处理湿度(事件, 现在);
                    break;
                case Sensor.TYPE_HEART_RATE:
                    if (事件.values.length > 0 && 事件.values[0] > 0) {
                        心率bpm = Math.round(事件.values[0]);
                        有心率 = true;
                    }
                    break;
                case Sensor.TYPE_STEP_COUNTER:
                    处理步数(事件, 现在);
                    break;
                case Sensor.TYPE_SIGNIFICANT_MOTION:
                    发出("motion", "significant motion detected", 现在);
                    重新注册一次性(显著运动传感器);
                    break;
                case Sensor.TYPE_STATIONARY_DETECT:
                    发出("motion", "device became stationary", 现在);
                    重新注册一次性(静止检测传感器);
                    break;
                case Sensor.TYPE_MOTION_DETECT:
                    发出("motion", "device started moving", 现在);
                    重新注册一次性(运动检测传感器);
                    break;
                default:
                    break;
            }
            if (待发.isEmpty()) {
                输出事件 = null;
            } else {
                输出事件 = new ArrayList<>(待发);
                待发.clear();
            }
        }
        事件回调 当前 = 回调;
        if (当前 == null || 输出事件 == null) {
            return;
        }
        for (待发事件 项 : 输出事件) {
            当前.记录(项.类型, 项.文本, 项.时间毫秒);
        }
    }

    private void 重新注册一次性(Sensor 传感器) {
        if (传感器 != null && 管理器 != null && 处理器 != null &&
                (运动启用 || 环境启用)) {
            try {
                管理器.registerListener(this, 传感器,
                        SensorManager.SENSOR_DELAY_NORMAL, 处理器);
            } catch (Throwable ignored) {
            }
        }
    }

    private void 处理加速度(SensorEvent 事件, long 现在) {
        float ax = 事件.values[0];
        float ay = 事件.values[1];
        float az = 事件.values[2];
        if (!有加速度) {
            重力x = ax;
            重力y = ay;
            重力z = az;
            有加速度 = true;
            有重力 = true;
        } else {
            重力x = 重力滤波系数 * 重力x + (1 - 重力滤波系数) * ax;
            重力y = 重力滤波系数 * 重力y + (1 - 重力滤波系数) * ay;
            重力z = 重力滤波系数 * 重力z + (1 - 重力滤波系数) * az;
        }
        float lx = ax - 重力x;
        float ly = ay - 重力y;
        float lz = az - 重力z;
        线性幅值 = 线性幅值 * 0.6f +
                (float) Math.sqrt(lx * lx + ly * ly + lz * lz) * 0.4f;
        更新姿态(现在);
        更新运动(现在);
    }

    private void 处理陀螺仪(SensorEvent 事件) {
        float gx = 事件.values[0];
        float gy = 事件.values[1];
        float gz = 事件.values[2];
        角速度幅值 = (float) Math.sqrt(gx * gx + gy * gy + gz * gz)
                * 57.2957795f;
        有陀螺仪 = true;
    }

    private void 处理旋转矢量(SensorEvent 事件) {
        try {
            SensorManager.getRotationMatrixFromVector(旋转矩阵, 事件.values);
            SensorManager.getOrientation(旋转矩阵, 旋转方向);
            方位角 = (float) ((Math.toDegrees(旋转方向[0]) + 360) % 360);
            有旋转 = true;
        } catch (Throwable ignored) {
        }
    }

    private void 处理光照(SensorEvent 事件, long 现在) {
        if (事件.values.length == 0) {
            return;
        }
        光线lux = 事件.values[0];
        有光线 = true;
        int 等级;
        if (光线lux < 10) {
            等级 = 0;
        } else if (光线lux < 200) {
            等级 = 1;
        } else if (光线lux < 2000) {
            等级 = 2;
        } else if (光线lux < 20000) {
            等级 = 3;
        } else {
            等级 = 4;
        }
        if (光照等级 < 0) {
            光照等级 = 等级;
            return;
        }
        if (等级 != 光照等级 && 现在 - 上次光照事件 >= 光照间隔毫秒) {
            光照等级 = 等级;
            上次光照事件 = 现在;
            String[] 标签 = {"dark", "dim", "indoor", "bright", "daylight"};
            发出("sensor", String.format(Locale.US,
                    "light %s (%.0f lx)", 标签[等级], 光线lux), 现在);
        }
    }

    private void 处理距离(SensorEvent 事件, long 现在) {
        if (事件.values.length == 0) {
            return;
        }
        float 值 = 事件.values[0];
        float 最大 = 距离传感器 == null ? 5f
                : 距离传感器.getMaximumRange();
        boolean 新近 = 值 < 5f || (最大 > 0 && 值 < 最大 * 0.5f);
        距离厘米 = 值;
        有距离 = true;
        if (距离近 != 新近) {
            距离近 = 新近;
            发出("sensor", String.format(Locale.US,
                    "proximity %s (%.0f cm)", 新近 ? "near" : "far", 值),
                    现在);
        }
    }

    private void 处理气压(SensorEvent 事件, long 现在) {
        if (事件.values.length == 0) {
            return;
        }
        float 值 = 事件.values[0];
        boolean 首次 = !有气压;
        气压hpa = 值;
        有气压 = true;
        if (首次) {
            上次气压值 = 值;
            上次气压事件 = 现在;
            return;
        }
        if (Math.abs(值 - 上次气压值) >= 2.5f &&
                现在 - 上次气压事件 >= 环境事件间隔毫秒) {
            上次气压值 = 值;
            上次气压事件 = 现在;
            发出("sensor", String.format(Locale.US,
                    "pressure %.1f hPa", 值), 现在);
        } else if (现在 - 上次气压事件 >= 环境事件间隔毫秒 * 4) {
            上次气压值 = 值;
            上次气压事件 = 现在;
        }
    }

    private void 处理温度(SensorEvent 事件, long 现在) {
        if (事件.values.length == 0) {
            return;
        }
        float 值 = 事件.values[0];
        boolean 首次 = !有温度;
        环境温度c = 值;
        有温度 = true;
        if (首次) {
            上次温度值 = 值;
            上次温度事件 = 现在;
            return;
        }
        if (Math.abs(值 - 上次温度值) >= 1.5f &&
                现在 - 上次温度事件 >= 环境事件间隔毫秒) {
            上次温度值 = 值;
            上次温度事件 = 现在;
            发出("sensor", String.format(Locale.US,
                    "temperature %.1f C", 值), 现在);
        }
    }

    private void 处理湿度(SensorEvent 事件, long 现在) {
        if (事件.values.length == 0) {
            return;
        }
        float 值 = 事件.values[0];
        boolean 首次 = !有湿度;
        湿度pct = 值;
        有湿度 = true;
        if (首次) {
            上次湿度值 = 值;
            上次湿度事件 = 现在;
            return;
        }
        if (Math.abs(值 - 上次湿度值) >= 6f &&
                现在 - 上次湿度事件 >= 环境事件间隔毫秒) {
            上次湿度值 = 值;
            上次湿度事件 = 现在;
            发出("sensor", String.format(Locale.US,
                    "humidity %.0f%%", 值), 现在);
        }
    }

    private void 处理步数(SensorEvent 事件, long 现在) {
        if (事件.values.length == 0) {
            return;
        }
        long 总数 = (long) 事件.values[0];
        if (!有步数) {
            有步数 = true;
            步数总数 = 总数;
            上次步数值 = 总数;
            return;
        }
        if (总数 < 步数总数) {
            /* 重启后 step counter 会归零。 */
            步数总数 = 总数;
            上次步数值 = 总数;
            return;
        }
        步数总数 = 总数;
        long 增量 = 总数 - 上次步数值;
        if (增量 >= 步数事件间隔) {
            上次步数值 = 总数;
            发出("sensor", String.format(Locale.US,
                    "steps %d (+%d)", 总数, 增量), 现在);
        }
    }

    private void 更新姿态(long 现在) {
        float 模 = (float) Math.sqrt(重力x * 重力x + 重力y * 重力y +
                重力z * 重力z);
        if (模 < 1f) {
            return;
        }
        float nx = 重力x / 模;
        float ny = 重力y / 模;
        float nz = 重力z / 模;
        倾斜度 = (float) (Math.acos(Math.min(1f, Math.abs(nz)))
                * 57.2957795f);
        String 新姿态;
        if (nz > 0.72f) {
            新姿态 = "screen up";
        } else if (nz < -0.72f) {
            新姿态 = "screen down";
        } else if (Math.abs(ny) > 0.6f) {
            新姿态 = ny > 0 ? "upright" : "upright upside-down";
        } else {
            新姿态 = "tilted";
        }
        String 旧姿态 = 姿态;
        姿态 = 新姿态;
        if ((("screen up".equals(旧姿态) && "screen down".equals(新姿态)) ||
                ("screen down".equals(旧姿态) && "screen up".equals(新姿态)))
                && 现在 - 上次翻转 >= 翻转间隔毫秒) {
            上次翻转 = 现在;
            发出("motion", "device flipped " +
                    ("screen up".equals(新姿态) ? "face up" : "face down"),
                    现在);
        }
    }

    private void 更新运动(long 现在) {
        float 线 = 线性幅值;
        if (线 > 晃动阈值 && 现在 - 上次晃动 >= 晃动间隔毫秒) {
            上次晃动 = 现在;
            发出("motion", String.format(Locale.US,
                    "shaken (peak %.1f g)", 线 / 9.80665f), 现在);
        }
        if (线 < 静止阈值 && 角速度幅值 < 静止角速度阈值) {
            if (!"still".equals(运动状态)) {
                运动状态 = "still";
                静止起始 = 现在;
            }
        } else {
            if ("still".equals(运动状态) &&
                    静止起始 > 0 &&
                    现在 - 静止起始 >= 2000 &&
                    现在 - 上次拿起 >= 拿起间隔毫秒) {
                上次拿起 = 现在;
                发出("motion", String.format(Locale.US,
                        "picked up after %.1fs still (motion %.1f m/s²)",
                        (现在 - 静止起始) / 1000.0, 线), 现在);
            }
            运动状态 = 线 > 25f || 角速度幅值 > 150f
                    ? "active" : "moving";
        }
    }

    private void 发出(String 类型, String 文本, long 现在) {
        待发.add(new 待发事件(类型, 文本, 现在));
    }

    private void 直接发出(String 类型, String 文本, long 现在) {
        事件回调 当前 = 回调;
        if (当前 != null) {
            当前.记录(类型, 文本, 现在);
        }
    }

    /* ------------------------------------------------------------------ */
    /* 快照                                                                */
    /* ------------------------------------------------------------------ */

    private JSONObject 构建状态锁定() {
        JSONObject 状态 = new JSONObject();
        try {
            状态.put("available", true);
            状态.put("motion_enabled", 运动启用);
            状态.put("environment_enabled", 环境启用);
            状态.put("motion", 运动状态);
            状态.put("posture", 姿态);
            状态.put("orientation", 屏幕朝向());
            状态.put("tilt_deg", 保留小数(倾斜度, 10));
            if (有加速度) {
                状态.put("accel_g",
                        保留小数(线性幅值 / 9.80665f, 100));
            }
            if (有陀螺仪) {
                状态.put("gyro_dps", 保留小数(角速度幅值, 10));
            }
            if (有旋转) {
                状态.put("heading_deg", 保留小数(方位角, 1));
            }
            if (有光线) {
                状态.put("light_lux", 保留小数(光线lux, 1));
            }
            if (有距离) {
                状态.put("proximity_cm", 保留小数(距离厘米, 1));
                状态.put("proximity", 距离近 ? "near" : "far");
            }
            if (有气压) {
                状态.put("pressure_hpa", 保留小数(气压hpa, 10));
            }
            if (有温度) {
                状态.put("ambient_c", 保留小数(环境温度c, 10));
            }
            if (有湿度) {
                状态.put("humidity_pct", 保留小数(湿度pct, 1));
            }
            if (有步数) {
                状态.put("steps_total", 步数总数);
            }
            状态.put("steps_available", 有步数);
            if (有心率) {
                状态.put("heart_bpm", 心率bpm);
            }
            JSONArray 清单 = new JSONArray();
            for (String 名称 : 可用传感器) {
                清单.put(名称);
            }
            状态.put("sensors", 清单);
        } catch (JSONException ignored) {
        }
        return 状态;
    }

    private String 屏幕朝向() {
        if (应用 == null) {
            return "unknown";
        }
        try {
            WindowManager 窗口 = (WindowManager) 应用.getSystemService(
                    Context.WINDOW_SERVICE);
            if (窗口 == null || 窗口.getDefaultDisplay() == null) {
                return "unknown";
            }
            switch (窗口.getDefaultDisplay().getRotation()) {
                case android.view.Surface.ROTATION_90:
                    return "landscape";
                case android.view.Surface.ROTATION_180:
                    return "reverse portrait";
                case android.view.Surface.ROTATION_270:
                    return "reverse landscape";
                default:
                    return "portrait";
            }
        } catch (Throwable ignored) {
            return "unknown";
        }
    }

    private JSONArray 构建输入设备() {
        JSONArray 数组 = new JSONArray();
        InputManager 管理器实例 = 输入管理器;
        if (管理器实例 == null) {
            return 数组;
        }
        try {
            for (int 设备号 : 管理器实例.getInputDeviceIds()) {
                InputDevice 设备 = 管理器实例.getInputDevice(设备号);
                if (设备 == null) {
                    continue;
                }
                String 名称 = 设备.getName();
                if (名称 == null || 名称.isEmpty()) {
                    continue;
                }
                JSONObject 项 = new JSONObject();
                项.put("id", 设备号);
                项.put("name", 名称);
                项.put("kind", 分类(设备));
                项.put("virtual", 设备.isVirtual());
                int 键盘 = 设备.getKeyboardType();
                if (键盘 == InputDevice.KEYBOARD_TYPE_ALPHABETIC) {
                    项.put("keyboard", "alphabetic");
                } else if (键盘 == InputDevice.KEYBOARD_TYPE_NON_ALPHABETIC) {
                    项.put("keyboard", "numeric");
                }
                数组.put(项);
            }
        } catch (Throwable ignored) {
        }
        return 数组;
    }

    private static String 分类(InputDevice 设备) {
        int 来源 = 设备.getSources();
        /* SOURCE_* 是组合掩码（含 SOURCE_CLASS_*），必须整掩码相等；
         * 用 != 0 会把键盘(0x101)误判成手柄(0x401)。 */
        if ((来源 & InputDevice.SOURCE_GAMEPAD) ==
                InputDevice.SOURCE_GAMEPAD) {
            return "gamepad";
        }
        if ((来源 & InputDevice.SOURCE_JOYSTICK) ==
                InputDevice.SOURCE_JOYSTICK) {
            return "joystick";
        }
        if ((来源 & InputDevice.SOURCE_STYLUS) ==
                InputDevice.SOURCE_STYLUS) {
            return "stylus";
        }
        if ((来源 & InputDevice.SOURCE_MOUSE) ==
                InputDevice.SOURCE_MOUSE) {
            return "mouse";
        }
        if ((来源 & InputDevice.SOURCE_TOUCHPAD) ==
                InputDevice.SOURCE_TOUCHPAD) {
            return "touchpad";
        }
        if ((来源 & InputDevice.SOURCE_TOUCHSCREEN) ==
                InputDevice.SOURCE_TOUCHSCREEN) {
            return "touchscreen";
        }
        if ((来源 & InputDevice.SOURCE_DPAD) ==
                InputDevice.SOURCE_DPAD) {
            return "dpad";
        }
        if ((来源 & InputDevice.SOURCE_TRACKBALL) ==
                InputDevice.SOURCE_TRACKBALL) {
            return "trackball";
        }
        if ((来源 & InputDevice.SOURCE_KEYBOARD) ==
                InputDevice.SOURCE_KEYBOARD) {
            return "keyboard";
        }
        if ((来源 & InputDevice.SOURCE_ROTARY_ENCODER) ==
                InputDevice.SOURCE_ROTARY_ENCODER) {
            return "rotary";
        }
        return 设备.isVirtual() ? "virtual" : "other";
    }

    private static double 保留小数(double 值, double 倍数) {
        return Math.round(值 * 倍数) / 倍数;
    }

    /* 气压/温度/湿度的上一次事件值。 */
    private float 上次气压值;
    private float 上次温度值;
    private float 上次湿度值;

    @Override
    public void onAccuracyChanged(Sensor 传感器, int 精度) {
    }
}
