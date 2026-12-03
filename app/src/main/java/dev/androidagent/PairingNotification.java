package dev.androidagent;

import android.Manifest;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Build;

import androidx.core.app.NotificationCompat;
import androidx.core.app.RemoteInput;

/** 独立的“无线调试配对”通知卡：用户下拉通知栏直接输入 6 位配对码，
 * 不需要切走系统“使用配对码配对设备”弹窗。 */
public final class PairingNotification {
    private static final String CHANNEL = "agent_pairing2";
    /* 不能和 AgentNotifications 的完成通知(4102)/授权通知(4103) 冲突。 */
    public static final int ID = 4104;

    private PairingNotification() {
    }

    /** 返回通知是否真的发出；权限/渠道不可用时返回 false，调用方必须
     * 保留 App 内配对卡，不能只跳系统设置。 */
    public static boolean show(Context context) {
        try {
            if (Build.VERSION.SDK_INT >= 33 &&
                    context.checkSelfPermission(
                            Manifest.permission.POST_NOTIFICATIONS) !=
                            PackageManager.PERMISSION_GRANTED) {
                return false;
            }
            NotificationManager 管理 = 管理(context);
            if (管理 == null || !管理.areNotificationsEnabled()) {
                return false;
            }
            if (Build.VERSION.SDK_INT >= 26) {
                NotificationChannel 频道 =
                        管理.getNotificationChannel(CHANNEL);
                if (频道 != null && 频道.getImportance() ==
                        NotificationManager.IMPORTANCE_NONE) {
                    return false;
                }
            }
            Intent 意图 = new Intent(context, PairingCodeReceiver.class);
            意图.setAction(PairingCodeReceiver.ACTION_PAIR);
            int 标志 = PendingIntent.FLAG_UPDATE_CURRENT;
            if (Build.VERSION.SDK_INT >= 31) {
                标志 |= PendingIntent.FLAG_MUTABLE;
            }
            PendingIntent 配对 = PendingIntent.getBroadcast(context, ID,
                    意图, 标志);
            RemoteInput 输入 = new RemoteInput.Builder(
                    PairingCodeReceiver.KEY_CODE)
                    .setLabel("输入系统显示的 6 位配对码")
                    .build();
            NotificationCompat.Action 动作 =
                    new NotificationCompat.Action.Builder(
                            R.drawable.ic_agent_notification,
                            "输入配对码", 配对)
                            .addRemoteInput(输入)
                            .setAllowGeneratedReplies(true)
                            .build();
            Intent 打开 = new Intent(context, NativeAgentActivity.class);
            打开.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK |
                    Intent.FLAG_ACTIVITY_SINGLE_TOP);
            PendingIntent 内容 = PendingIntent.getActivity(context, 0, 打开,
                    PendingIntent.FLAG_UPDATE_CURRENT |
                            PendingIntent.FLAG_IMMUTABLE);
            NotificationCompat.Builder 构建 =
                    new NotificationCompat.Builder(context, CHANNEL)
                            .setSmallIcon(R.drawable.ic_agent_notification)
                            .setContentTitle("无线调试配对")
                            .setContentText("下拉展开通知，输入系统显示的 6 位配对码")
                            .setStyle(new NotificationCompat.BigTextStyle()
                                    .bigText("下拉展开通知，点“输入配对码”，"
                                            + "输入系统“使用配对码配对设备”"
                                            + "弹窗里的 6 位数字。"))
                            .setContentIntent(内容)
                            .addAction(动作)
                            .setOngoing(true)
                            .setOnlyAlertOnce(true)
                            .setPriority(NotificationCompat.PRIORITY_HIGH)
                            .setCategory(NotificationCompat.CATEGORY_SERVICE)
                            .setGroup("dev.androidagent.pairing");
            管理.notify(ID, 构建.build());
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    public static void update(Context context, String 标题, String 正文) {
        try {
            NotificationManager 管理 = 管理(context);
            if (管理 == null) {
                return;
            }
            Intent 打开 = new Intent(context, NativeAgentActivity.class);
            打开.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK |
                    Intent.FLAG_ACTIVITY_SINGLE_TOP);
            PendingIntent 内容 = PendingIntent.getActivity(context, 0, 打开,
                    PendingIntent.FLAG_UPDATE_CURRENT |
                            PendingIntent.FLAG_IMMUTABLE);
            NotificationCompat.Builder 构建 =
                    new NotificationCompat.Builder(context, CHANNEL)
                            .setSmallIcon(R.drawable.ic_agent_notification)
                            .setContentTitle(标题)
                            .setContentText(正文)
                            .setContentIntent(内容)
                            .setAutoCancel(true)
                            .setPriority(NotificationCompat.PRIORITY_HIGH);
            管理.notify(ID, 构建.build());
        } catch (Throwable ignored) {
        }
    }

    public static void cancel(Context context) {
        try {
            NotificationManager 管理 = 管理(context);
            if (管理 != null) {
                管理.cancel(ID);
            }
        } catch (Throwable ignored) {
        }
    }

    private static NotificationManager 管理(Context context) {
        NotificationManager 管理 = (NotificationManager)
                context.getSystemService(Context.NOTIFICATION_SERVICE);
        if (管理 != null && Build.VERSION.SDK_INT >= 26) {
            管理.createNotificationChannel(new NotificationChannel(
                    CHANNEL, "无线调试配对",
                    NotificationManager.IMPORTANCE_HIGH));
        }
        return 管理;
    }
}
