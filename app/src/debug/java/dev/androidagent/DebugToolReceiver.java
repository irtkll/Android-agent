package dev.androidagent;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.util.Log;

/**
 * 仅调试包存在：通过广播在后台调用一个设备工具。
 *
 * <p>无线调试配对要求系统的“使用配对码配对设备”弹窗保持在前台；如果先启动
 * Activity，Settings 会暂停并关闭配对端口。测试脚本用这个接收器在不切走
 * Settings 的情况下调用 {@code device_adb_pair}。release 包没有这个类。
 */
public final class DebugToolReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        String tool = intent.getStringExtra("tool");
        String args = intent.getStringExtra("args");
        if (tool == null || tool.isEmpty()) {
            return;
        }
        final PendingResult pending = goAsync();
        new Thread(() -> {
            try {
                if (!AgentBridge.nativeInitialized()) {
                    AgentRuntimeHost.ensureStarted(context);
                }
                String result = AgentBridge.nativeDeviceTool(tool, args);
                Log.i("AndroidAgentDeviceProbe",
                        result == null ? "null" : result);
            } catch (Throwable error) {
                Log.e("AndroidAgentDeviceProbe", "debug tool failed", error);
            } finally {
                pending.finish();
            }
        }, "debug-tool").start();
    }
}
