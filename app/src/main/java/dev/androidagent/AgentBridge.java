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
        copyExecShim(context, filesDir);
        copySkills(context, filesDir);
        File target = new File(filesDir, "plugins.json");
        try (java.io.InputStream in =
                     context.getAssets().open("agent.plugins.json")) {
            ByteArrayOutputStream buffer = new ByteArrayOutputStream();
            byte[] chunk = new byte[8192];
            int count;
            while ((count = in.read(chunk)) > 0) {
                buffer.write(chunk, 0, count);
            }
            String nativeDir = context.getApplicationInfo().nativeLibraryDir;
            String text = buffer.toString(StandardCharsets.UTF_8.name())
                    .replace("@{FILES_DIR}", filesDir)
                    .replace("@{NATIVE_LIB_DIR}",
                             nativeDir != null ? nativeDir : "");
            try (FileOutputStream out = new FileOutputStream(target)) {
                out.write(text.getBytes(StandardCharsets.UTF_8));
            }
        } catch (IOException error) {
            Log.e("AgentBridge", "cannot copy plugin manifest", error);
        }
    }

    /** 把 APK asset 里的全局技能复制到 <filesDir>/skills。工作区 skills/
     *  同名文件优先，因此每次启动覆盖全局副本是安全的。 */
    private static void copySkills(Context context, String filesDir) {
        try {
            copyAssetTree(context.getAssets(), "skills",
                    new File(filesDir, "skills"));
        } catch (IOException error) {
            Log.e("AgentBridge", "cannot copy global skills", error);
        }
    }

    private static void copyAssetTree(android.content.res.AssetManager assets,
                                      String path, File target)
            throws IOException {
        String[] children = assets.list(path);
        if (children == null || children.length == 0) {
            File parent = target.getParentFile();
            if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
                throw new IOException("cannot create " + parent);
            }
            try (java.io.InputStream in = assets.open(path);
                 FileOutputStream out = new FileOutputStream(target)) {
                byte[] chunk = new byte[8192];
                int count;
                while ((count = in.read(chunk)) > 0) {
                    out.write(chunk, 0, count);
                }
            }
            return;
        }
        if (!target.isDirectory() && !target.mkdirs() && !target.isDirectory()) {
            throw new IOException("cannot create " + target);
        }
        for (String child : children) {
            copyAssetTree(assets, path + "/" + child,
                    new File(target, child));
        }
    }

    /** 把执行垫片复制到稳定的私有路径。APK 更新后 nativeLibraryDir 会变，
     *  工具链包装脚本里写死的 LD_PRELOAD 不能指向 /data/app/...。 */
    private static void copyExecShim(Context context, String filesDir) {
        File source = new File(context.getApplicationInfo().nativeLibraryDir,
                "libagent_execshim.so");
        File directory = new File(filesDir, "execshim");
        File target = new File(directory, "libagent_execshim.so");
        if (!source.isFile()) {
            return;
        }
        if (target.isFile() && target.length() == source.length()) {
            return;
        }
        if (!directory.isDirectory() && !directory.mkdirs()) {
            Log.e("AgentBridge", "cannot create execshim directory");
            return;
        }
        File temp = new File(directory, "libagent_execshim.so.tmp");
        try (java.io.InputStream in = new java.io.FileInputStream(source);
             FileOutputStream out = new FileOutputStream(temp)) {
            byte[] chunk = new byte[8192];
            int count;
            while ((count = in.read(chunk)) > 0) {
                out.write(chunk, 0, count);
            }
        } catch (IOException error) {
            temp.delete();
            Log.e("AgentBridge", "cannot copy exec shim", error);
            return;
        }
        if (!temp.renameTo(target)) {
            temp.delete();
            Log.e("AgentBridge", "cannot replace exec shim");
            return;
        }
        if (!target.setExecutable(true, true)) {
            Log.w("AgentBridge", "cannot chmod exec shim");
        }
    }

    public static native boolean nativeInit(String filesDir, Listener listener,
                                             boolean rootMode);
    public static native void nativeSetRunLogPath(String path);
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
    public static native String nativePluginConfig(String id,
                                                   String configJson);
    public static native String nativePluginConfigGet(String id);
    public static native String nativeSessionModel(String id);
    public static native boolean nativeSetSessionModel(String id,
                                                       String profile,
                                                       String reasoningEffort);
    public static native boolean nativeApplyConfig(String json);
    public static native String nativeCommand(String name, String args);
    public static native String nativeDeviceTool(String tool, String args);
    /** 同 nativeDeviceTool，但限制宿主等待时间；设置页状态查询用它避免卡死。 */
    public static native String nativeDeviceToolTimeout(String tool,
                                                        String args,
                                                        int timeoutSec);
    public static native boolean nativeInitialized();
    public static native boolean nativePidAlive(long pid);
    public static native String nativeList(String kind);
    public static native String nativeWorkspaceSessions(String path);
    public static native boolean nativeOpenSession(String id);
    public static native boolean nativeDeleteSession(String id);
    public static native boolean nativeRenameSession(String id, String title);
    public static native String nativeCurrentSession();
    public static native String nativeJobs();
    public static native String nativeToolTasks();
    public static native String nativeJobOutput(String id, long offset);
    public static native boolean nativeJobKill(String id);
    public static native boolean nativeDropLastTurn(String 跳过内容);
    public static native void nativeShutdown();
}
