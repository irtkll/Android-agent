package dev.androidagent;

import android.app.RemoteInput;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;

import org.json.JSONObject;

/** 配对通知卡里的配对码入口。
 *
 * 用户在系统“使用配对码配对设备”弹窗打开时，下拉通知栏直接输入 6 位码，
 * 不需要切走系统弹窗；配对请求由 App 前台服务/宿主在后台完成。 */
public final class PairingCodeReceiver extends BroadcastReceiver {
    public static final String ACTION_PAIR =
            "dev.androidagent.action.PAIR_CODE";
    public static final String KEY_CODE = "pairing_code";

    @Override
    public void onReceive(Context context, Intent intent) {
        Bundle 结果 = RemoteInput.getResultsFromIntent(intent);
        CharSequence 输入 = 结果 == null ? null
                : 结果.getCharSequence(KEY_CODE);
        if (输入 == null || 输入.length() == 0) {
            输入 = intent.getCharSequenceExtra(KEY_CODE);
        }
        String 配对码 = 输入 == null ? "" : 输入.toString().trim();
        if (!配对码.matches("\\d{6}")) {
            PairingNotification.update(context, "无线调试配对失败",
                    "请输入 6 位数字配对码");
            return;
        }
        Context 应用 = context.getApplicationContext();
        new Thread(() -> {
            if (!AgentRuntimeHost.ensureStarted(应用)) {
                PairingNotification.update(应用, "无线调试配对失败",
                        "宿主未启动");
                return;
            }
            JSONObject 参数 = new JSONObject();
            try {
                参数.put("code", 配对码);
                int 配对端口 = AgentRuntimeHost.配对端口();
                if (配对端口 > 0) {
                    参数.put("pair_port", 配对端口);
                }
            } catch (Exception ignored) {
                PairingNotification.update(应用, "无线调试配对失败",
                        "参数错误");
                return;
            }
            String 原始 = AgentBridge.nativeDeviceTool("device_adb_pair",
                    参数.toString());
            AgentRuntimeHost.清空配对端口();
            boolean 成功 = 原始 != null && 原始.contains("\"status\":0");
            if (!成功) {
                String 原因 = "配对失败";
                if (原始 != null) {
                    try {
                        JSONObject 外壳 = new JSONObject(原始);
                        String 错误 = 外壳.optString("error", "");
                        if (错误.isEmpty()) {
                            错误 = 外壳.optString("text", "");
                        }
                        if (!错误.isEmpty()) {
                            原因 = 错误;
                        }
                    } catch (Exception ignored) {
                    }
                }
                if (原因.contains("pairing service") ||
                        原因.contains("mDNS") ||
                        原因.contains("timeout")) {
                    原因 += "；请到 App 的设置 → 配对卡片，把系统配对弹窗里的 IP:端口 一起填入";
                }
                PairingNotification.update(应用, "无线调试配对失败", 原因);
                return;
            }
            AgentBridge.nativeDeviceTool("device_adb_config",
                    "{\"action\":\"discover\"}");
            AgentBridge.nativeDeviceTool("device_adb_config",
                    "{\"auth\":\"wireless\"}");
            AgentRuntimeHost.preferences(应用).edit()
                    .putString("device_mode", AgentRuntimeHost.DEVICE_WIRELESS)
                    .apply();
            String 后端 = AgentBridge.nativeDeviceTool("device_backend",
                    "{\"mode\":\"adb\"}");
            boolean 已连接 = 后端 != null && 后端.contains("\"status\":0");
            AgentRuntimeHost.setDeviceEnabled(应用, 已连接);
            PairingNotification.update(应用,
                    已连接 ? "无线调试已连接" : "无线调试已配对，但连接失败",
                    已连接 ? "设备控制已开启" : "请在设置中打开设备控制开关重试");
        }, "pair-from-notification").start();
    }
}
