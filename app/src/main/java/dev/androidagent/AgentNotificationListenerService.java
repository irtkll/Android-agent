package dev.androidagent;

import android.app.Notification;
import android.os.Bundle;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;

/**
 * 通知监听：把系统通知转成设备感知事件。用户需要在“通知使用权”里打开
 * 本服务；没有授权时无障碍通知事件仍可提供部分内容。
 */
public final class AgentNotificationListenerService
        extends NotificationListenerService {

    @Override
    public void onListenerConnected() {
        super.onListenerConnected();
        DeviceSense.ensureStarted(getApplicationContext());
        DeviceSense.setNotificationsConnected(true);
    }

    @Override
    public void onListenerDisconnected() {
        DeviceSense.setNotificationsConnected(false);
        super.onListenerDisconnected();
    }

    private boolean 应接收(String 包名) {
        return !getPackageName().equals(包名) ||
                AgentRuntimeHost.senseCategory(this, "self", false);
    }

    @Override
    public void onNotificationPosted(StatusBarNotification 通知) {
        if (通知 == null || 通知.getNotification() == null ||
                !应接收(通知.getPackageName())) {
            return;
        }
        Notification 内容 = 通知.getNotification();
        Bundle 附加 = 内容.extras;
        String 标题 = "";
        String 正文 = "";
        if (附加 != null) {
            CharSequence 标题值 = 附加.getCharSequence(Notification.EXTRA_TITLE);
            CharSequence 正文值 = 附加.getCharSequence(Notification.EXTRA_TEXT);
            if (正文值 == null || 正文值.length() == 0) {
                正文值 = 附加.getCharSequence(Notification.EXTRA_BIG_TEXT);
            }
            if (正文值 == null || 正文值.length() == 0) {
                CharSequence[] 行 =
                        附加.getCharSequenceArray(Notification.EXTRA_TEXT_LINES);
                if (行 != null && 行.length > 0) {
                    正文值 = 行[0];
                }
            }
            if (标题值 != null) {
                标题 = 标题值.toString();
            }
            if (正文值 != null) {
                正文 = 正文值.toString();
            }
        }
        DeviceSense.记录通知(通知.getPackageName(), 标题, 正文,
                System.currentTimeMillis());
    }

    @Override
    public void onNotificationRemoved(StatusBarNotification 通知) {
        if (通知 == null || !应接收(通知.getPackageName())) {
            return;
        }
        DeviceSense.记录通知(通知.getPackageName(), "", "notification removed",
                System.currentTimeMillis());
    }
}
