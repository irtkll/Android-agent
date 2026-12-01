package dev.androidagent;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.media.AudioAttributes;
import android.media.RingtoneManager;
import android.os.Build;
import android.provider.Settings;

import androidx.core.app.NotificationCompat;

/** 回合结束提醒。仅在用户不在前台/当前会话时由 AgentRuntimeHost 调用。 */
public final class AgentNotifications {
    /* 渠道 importance 创建后不能原地升级，用 v2 保证老用户也能拿到横幅。 */
    private static final String 完成渠道 = "agent_turn_done_v2";
    private static final int 完成通知 = 4102;
    private static final String 授权渠道 = "agent_permission_v1";
    private static final int 授权通知 = 4103;

    private AgentNotifications() {
    }

    public static void 回合结束(Context context, boolean 出错, String 详情) {
        if (context == null ||
                !AgentRuntimeHost.notificationGranted(context)) {
            return;
        }
        NotificationManager 管理器 = (NotificationManager)
                context.getSystemService(Context.NOTIFICATION_SERVICE);
        if (管理器 == null) {
            return;
        }
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationChannel 渠道 = new NotificationChannel(完成渠道,
                    "回合完成", NotificationManager.IMPORTANCE_HIGH);
            渠道.setDescription("Agent 回复结束或出错时弹出横幅提醒");
            渠道.enableVibration(true);
            渠道.setVibrationPattern(new long[]{0, 250, 180, 250});
            渠道.setShowBadge(true);
            /* 回复正文可能含文件内容/令牌，锁屏只显示通用提示。 */
            渠道.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
            渠道.setSound(RingtoneManager.getDefaultUri(
                            RingtoneManager.TYPE_NOTIFICATION),
                    new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_NOTIFICATION)
                            .build());
            管理器.createNotificationChannel(渠道);
        }
        String 文本 = 详情 == null ? "" : 详情.trim();
        if (文本.isEmpty()) {
            文本 = 出错 ? "这一轮执行失败，点按查看详情" : "这一轮回复已完成";
        }
        if (文本.length() > 320) {
            文本 = 文本.substring(0, 320) + "…";
        }
        Intent 打开 = new Intent(context, NativeAgentActivity.class);
        打开.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK |
                Intent.FLAG_ACTIVITY_SINGLE_TOP);
        PendingIntent 内容 = PendingIntent.getActivity(context, 0, 打开,
                PendingIntent.FLAG_UPDATE_CURRENT |
                        PendingIntent.FLAG_IMMUTABLE);
        NotificationCompat.Builder 构建 = new NotificationCompat.Builder(
                context, 完成渠道)
                .setSmallIcon(R.drawable.ic_agent_notification)
                .setContentTitle(出错 ? "AndroidAgent 出错" : "AndroidAgent 已完成")
                .setContentText(文本)
                .setStyle(new NotificationCompat.BigTextStyle().bigText(文本))
                .setContentIntent(内容)
                .setAutoCancel(true)
                .setPriority(NotificationCompat.PRIORITY_HIGH)
                .setDefaults(NotificationCompat.DEFAULT_ALL)
                .setVisibility(NotificationCompat.VISIBILITY_PRIVATE)
                .setPublicVersion(new NotificationCompat.Builder(
                        context, 完成渠道)
                        .setSmallIcon(R.drawable.ic_agent_notification)
                        .setContentTitle("AndroidAgent 已完成")
                        .setContentText("点按查看详情")
                        .build())
                .setCategory(NotificationCompat.CATEGORY_MESSAGE);
        if (Build.VERSION.SDK_INT >= 26) {
            /* 部分 OEM 会默认关闭横幅；给一个直达渠道设置的入口，App 本身
             * 无法替用户打开系统横幅开关。 */
            Intent 通知设置 = new Intent(
                    Settings.ACTION_CHANNEL_NOTIFICATION_SETTINGS)
                    .putExtra(Settings.EXTRA_APP_PACKAGE,
                            context.getPackageName())
                    .putExtra(Settings.EXTRA_CHANNEL_ID, 完成渠道)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            PendingIntent 设置入口 = PendingIntent.getActivity(
                    context, 1, 通知设置,
                    PendingIntent.FLAG_UPDATE_CURRENT |
                            PendingIntent.FLAG_IMMUTABLE);
            构建.addAction(new NotificationCompat.Action(
                    R.drawable.ic_agent_notification, "开启横幅", 设置入口));
        }
        管理器.notify(完成通知, 构建.build());
    }

    /** App 在后台或锁屏时，工具授权弹窗不可见；用高优先级通知提示用户。 */
    public static void 权限请求(Context context, String 工具) {
        if (context == null ||
                !AgentRuntimeHost.notificationGranted(context)) {
            return;
        }
        NotificationManager 管理器 = (NotificationManager)
                context.getSystemService(Context.NOTIFICATION_SERVICE);
        if (管理器 == null) {
            return;
        }
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationChannel 渠道 = new NotificationChannel(授权渠道,
                    "工具授权", NotificationManager.IMPORTANCE_HIGH);
            渠道.setDescription("后台运行的工具等待授权时弹出横幅");
            渠道.enableVibration(true);
            渠道.setVibrationPattern(new long[]{0, 250, 180, 250});
            渠道.setShowBadge(true);
            渠道.setLockscreenVisibility(Notification.VISIBILITY_PUBLIC);
            渠道.setSound(RingtoneManager.getDefaultUri(
                            RingtoneManager.TYPE_NOTIFICATION),
                    new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_NOTIFICATION)
                            .build());
            管理器.createNotificationChannel(渠道);
        }
        String 名称 = 工具 == null || 工具.trim().isEmpty()
                ? "设备工具" : 工具.trim();
        String 文本 = 名称 + " 正在等待你的授权，点按返回 Agent 处理";
        Intent 打开 = new Intent(context, NativeAgentActivity.class);
        打开.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK |
                Intent.FLAG_ACTIVITY_SINGLE_TOP);
        打开.putExtra("from_permission_notification", true);
        PendingIntent 内容 = PendingIntent.getActivity(context, 2, 打开,
                PendingIntent.FLAG_UPDATE_CURRENT |
                        PendingIntent.FLAG_IMMUTABLE);
        NotificationCompat.Builder 构建 = new NotificationCompat.Builder(
                context, 授权渠道)
                .setSmallIcon(R.drawable.ic_agent_notification)
                .setContentTitle("AndroidAgent 需要授权")
                .setContentText(文本)
                .setStyle(new NotificationCompat.BigTextStyle().bigText(文本))
                .setContentIntent(内容)
                .setAutoCancel(true)
                .setPriority(NotificationCompat.PRIORITY_HIGH)
                .setDefaults(NotificationCompat.DEFAULT_ALL)
                .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
                .setCategory(NotificationCompat.CATEGORY_REMINDER)
                .setOnlyAlertOnce(false);
        管理器.notify(授权通知, 构建.build());
    }

    public static void 清除权限请求(Context context) {
        if (context == null) {
            return;
        }
        NotificationManager 管理器 = (NotificationManager)
                context.getSystemService(Context.NOTIFICATION_SERVICE);
        if (管理器 != null) {
            管理器.cancel(授权通知);
        }
    }
}
