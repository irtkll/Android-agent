package dev.androidagent;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;
import android.util.Log;

import androidx.core.app.NotificationCompat;
import androidx.core.content.ContextCompat;

/** App 主进程里的前台服务：常驻通知 + partial WakeLock，保护 App 进程及
 * 其 fork 出的宿主子进程。 */
public final class AgentForegroundService extends Service {
    private static final String CHANNEL = "agent_background";
    private static final int NOTIFICATION_ID = 4101;
    public static volatile boolean running;
    private PowerManager.WakeLock wakeLock;

    public static boolean start(Context context) {
        if (!AgentRuntimeHost.notificationGranted(context)) {
            Log.w("AgentForegroundService",
                    "start refused: POST_NOTIFICATIONS not granted");
            return false;
        }
        try {
            ContextCompat.startForegroundService(context,
                    new Intent(context, AgentForegroundService.class));
            return true;
        } catch (Throwable error) {
            Log.e("AgentForegroundService", "start failed", error);
            return false;
        }
    }

    public static void stop(Context context) {
        context.stopService(new Intent(context, AgentForegroundService.class));
    }

    /** 开始一轮 Agent 前调用：即使后台开关没开，也要让当前进程在前台
     * 服务保护下完成这一轮，避免切到别的 App 后被系统冻结。 */
    public static boolean 确保运行(Context context) {
        if (running) {
            return true;
        }
        return start(context);
    }

    @Override
    public void onCreate() {
        super.onCreate();
        createChannel();
        try {
            startForegroundCompat(buildNotification());
        } catch (Throwable error) {
            Log.e("AgentForegroundService", "startForeground failed", error);
            running = false;
            stopSelf();
            return;
        }
        running = true;
        try {
            PowerManager power = (PowerManager) getSystemService(
                    Context.POWER_SERVICE);
            if (power != null) {
                wakeLock = power.newWakeLock(
                        PowerManager.PARTIAL_WAKE_LOCK,
                        "AndroidAgent::background");
                wakeLock.acquire();
            }
        } catch (Throwable ignored) {
        }
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        try {
            startForegroundCompat(buildNotification());
        } catch (Throwable error) {
            Log.e("AgentForegroundService", "startForeground failed", error);
            running = false;
            stopSelf();
            return START_NOT_STICKY;
        }
        running = true;
        return START_NOT_STICKY;
    }

    @Override
    public void onDestroy() {
        running = false;
        if (wakeLock != null) {
            try {
                if (wakeLock.isHeld()) {
                    wakeLock.release();
                }
            } catch (Throwable ignored) {
            }
            wakeLock = null;
        }
        stopForeground(STOP_FOREGROUND_REMOVE);
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    private void startForegroundCompat(Notification notification) {
        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(NOTIFICATION_ID, notification,
                    ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        } else {
            startForeground(NOTIFICATION_ID, notification);
        }
    }

    private Notification buildNotification() {
        Intent open = new Intent(this, NativeAgentActivity.class);
        open.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK |
                Intent.FLAG_ACTIVITY_SINGLE_TOP);
        PendingIntent content = PendingIntent.getActivity(this, 0, open,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        return new NotificationCompat.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_agent_notification)
                .setContentTitle("AndroidAgent 正在后台运行")
                .setContentText("Agent 任务在后台继续；点按打开界面")
                .setContentIntent(content)
                .setOngoing(true)
                .setPriority(NotificationCompat.PRIORITY_LOW)
                .setCategory(NotificationCompat.CATEGORY_SERVICE)
                .build();
    }

    private void createChannel() {
        if (Build.VERSION.SDK_INT < 26) {
            return;
        }
        NotificationManager manager = (NotificationManager)
                getSystemService(Context.NOTIFICATION_SERVICE);
        if (manager == null) {
            return;
        }
        NotificationChannel channel = new NotificationChannel(CHANNEL,
                "后台任务", NotificationManager.IMPORTANCE_LOW);
        channel.setDescription("Agent 后台运行时显示");
        manager.createNotificationChannel(channel);
    }
}
