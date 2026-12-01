package dev.androidagent;

import android.content.Context;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;

public final class AgentBridge {
    public interface Listener {
        void onEvent(String json);
        String onPermission(String sessionId, String tool, String args);
        String onAskUser(String sessionId, String question, String placeholder,
                         String optionsJson, boolean multiple);
    }

    static {
        System.loadLibrary("agentnative");
    }

    private static volatile Context appContext;

    private AgentBridge() {
    }

    public static void setContext(Context context) {
        appContext = context.getApplicationContext();
    }

    /** 把 APK 内的单一插件清单复制到 filesDir，宿主不再硬编码插件列表。
     *  @{FILES_DIR} 换成 App 私有 files 目录，让 tools.pkg 使用全局
     *  toolchain 而不是每个工作区一份。 */
    public static void copyPluginManifest(String filesDir) {
        Context context = appContext;
        if (context == null || filesDir == null) {
            return;
        }
        File target = new File(filesDir, "plugins.json");
        try (java.io.InputStream in =
                     context.getAssets().open("agent.plugins.json")) {
            ByteArrayOutputStream buffer = new ByteArrayOutputStream();
            byte[] chunk = new byte[8192];
            int count;
            while ((count = in.read(chunk)) > 0) {
                buffer.write(chunk, 0, count);
            }
            String text = buffer.toString(StandardCharsets.UTF_8.name())
                    .replace("@{FILES_DIR}", filesDir);
            try (FileOutputStream out = new FileOutputStream(target)) {
                out.write(text.getBytes(StandardCharsets.UTF_8));
            }
        } catch (IOException error) {
            Log.e("AgentBridge", "cannot copy plugin manifest", error);
        }
    }

    public static native boolean nativeInit(String filesDir, Listener listener,
                                             boolean rootMode);
    public static native void nativePump();
    public static native boolean nativeSend(String text);
    public static native boolean nativeBusy();
    public static native boolean nativeSessionRunning(String id);
    public static native boolean nativeSetWorkspace(String path);
    public static native String nativeWorkspaceInfo();
    public static native boolean nativeSendWithAttachments(String text,
                                                             String attachmentsJson);
    public static native void nativeCancel();
    public static native boolean nativeNewChat();
    public static native String nativeHistory();
    public static native String nativeConfig();
    public static native String nativeReasoningOptions(String provider,
                                                       String model,
                                                       String baseUrl);
    public static native String nativePlugins();
    public static native boolean nativeSetPluginEnabled(String id,
                                                        boolean enabled);
    public static native String nativePluginSetEnabledResult(String id,
                                                             boolean enabled);
    public static native String nativeSessionModel(String id);
    public static native boolean nativeSetSessionModel(String id,
                                                       String profile,
                                                       String reasoningEffort);
    public static native boolean nativeApplyConfig(String json);
    public static native String nativeCommand(String name, String args);
    public static native String nativeDeviceTool(String tool, String args);
    public static native boolean nativeInitialized();
    public static native boolean nativePidAlive(long pid);
    public static native String nativeList(String kind);
    public static native String nativeWorkspaceSessions(String path);
    public static native boolean nativeOpenSession(String id);
    public static native boolean nativeDeleteSession(String id);
    public static native boolean nativeRenameSession(String id, String title);
    public static native String nativeCurrentSession();
    public static native String nativeJobs();
    public static native String nativeJobOutput(String id, long offset);
    public static native boolean nativeJobKill(String id);
    public static native boolean nativeDropLastTurn(String 跳过内容);
    public static native void nativeShutdown();
}
