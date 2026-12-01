package dev.androidagent;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.provider.Settings;
import android.util.Log;

/**
 * ADB 文本注入广播入口。清单里用 android.permission.DUMP 保护：
 * adb shell（以及 dumpsys）持有该权限，普通第三方应用没有。
 *
 * 只有本 IME 当前是默认输入法时才接受文本，避免它在后台时被别的
 * 应用利用。真正的提交在 AgentImeService 的输入连接上完成。
 */
public final class AgentImeReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        if (intent == null ||
                !AgentImeService.ACTION_INPUT.equals(intent.getAction())) {
            return;
        }
        String 当前输入法 = Settings.Secure.getString(
                context.getContentResolver(),
                Settings.Secure.DEFAULT_INPUT_METHOD);
        if (当前输入法 == null ||
                !当前输入法.contains("dev.androidagent")) {
            Log.i("AgentIme", "receiver ignored, current IME=" + 当前输入法);
            setResultCode(2);
            return;
        }
        Log.i("AgentIme", "receiver accepted");
        AgentImeService.接收(context, intent);
        setResultCode(1);
    }
}
