package dev.androidagent;

import android.app.Activity;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.ViewGroup;
import android.widget.FrameLayout;

import java.util.LinkedHashMap;
import java.util.Map;

/**
 * Java 侧只负责按 C 内核启用结果实例化 UI 渲染器。
 * 它不解析插件依赖、不判断平替冲突，也不维护启用状态。
 */
public final class AndroidUiHost {
    public static final class Host {
        private final Activity activity;
        private final FrameLayout top;
        private final FrameLayout content;
        private final FrameLayout bottom;
        private final FrameLayout overlay;

        Host(Activity activity, FrameLayout top, FrameLayout content,
             FrameLayout bottom, FrameLayout overlay) {
            this.activity = activity;
            this.top = top;
            this.content = content;
            this.bottom = bottom;
            this.overlay = overlay;
        }

        public Activity activity() {
            return activity;
        }

        public FrameLayout top() {
            return top;
        }

        public FrameLayout content() {
            return content;
        }

        public FrameLayout bottom() {
            return bottom;
        }

        public FrameLayout overlay() {
            return overlay;
        }

        public int dp(float value) {
            return (int) (value * activity.getResources()
                    .getDisplayMetrics().density + 0.5f);
        }
    }

    private static final class Definition {
        final String id;
        final String className;
        final String slot;

        Definition(String id, String className, String slot) {
            this.id = id;
            this.className = className;
            this.slot = slot;
        }
    }

    private static final Map<String, Definition> DEFINITIONS =
            new LinkedHashMap<>();
    private static final Map<String, AndroidUiPlugin> INSTANCES =
            new LinkedHashMap<>();
    private static Activity mountedActivity;
    private static Host mountedHost;

    private AndroidUiHost() {
    }

    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    public static synchronized void register(String id, String className,
                                             String slot) {
        if (id == null || id.isEmpty() || className == null ||
                className.isEmpty()) {
            return;
        }
        /* nativeInit 可能在后台线程调用；创建 View 必须在主线程。 */
        if (Looper.myLooper() != Looper.getMainLooper()) {
            MAIN.post(() -> register(id, className, slot));
            return;
        }
        DEFINITIONS.put(id, new Definition(id, className, slot));
        if (mountedActivity != null && mountedHost != null &&
                !INSTANCES.containsKey(id)) {
            attach(DEFINITIONS.get(id));
        }
    }

    public static synchronized void unregister(String id) {
        if (id == null) {
            return;
        }
        if (Looper.myLooper() != Looper.getMainLooper()) {
            MAIN.post(() -> unregister(id));
            return;
        }
        AndroidUiPlugin plugin = INSTANCES.remove(id);
        if (plugin != null) {
            try {
                plugin.detach();
            } catch (Throwable error) {
                Log.w("AndroidUiHost", "detach " + id, error);
            }
        }
        DEFINITIONS.remove(id);
    }

    public static synchronized void mount(Activity activity, Host host) {
        detachAllLocked();
        mountedActivity = activity;
        mountedHost = host;
        for (Definition definition : DEFINITIONS.values()) {
            attach(definition);
        }
    }

    public static synchronized void detachAll() {
        detachAllLocked();
        mountedActivity = null;
        mountedHost = null;
    }

    private static void detachAllLocked() {
        for (Map.Entry<String, AndroidUiPlugin> entry : INSTANCES.entrySet()) {
            try {
                entry.getValue().detach();
            } catch (Throwable error) {
                Log.w("AndroidUiHost", "detach " + entry.getKey(), error);
            }
        }
        INSTANCES.clear();
    }

    private static void attach(Definition definition) {
        if (definition == null || mountedActivity == null ||
                mountedHost == null) {
            return;
        }
        AndroidUiPlugin previous = INSTANCES.remove(definition.id);
        if (previous != null) {
            try {
                previous.detach();
            } catch (Throwable error) {
                Log.w("AndroidUiHost", "detach " + definition.id, error);
            }
        }
        try {
            Class<?> type = Class.forName(definition.className);
            Object value = type.getDeclaredConstructor().newInstance();
            if (!(value instanceof AndroidUiPlugin)) {
                Log.e("AndroidUiHost", definition.className +
                        " does not implement AndroidUiPlugin");
                return;
            }
            AndroidUiPlugin plugin = (AndroidUiPlugin) value;
            plugin.attach(mountedActivity, mountedHost);
            INSTANCES.put(definition.id, plugin);
            Log.d("AndroidUiHost", "attached " + definition.id);
        } catch (Throwable error) {
            Log.e("AndroidUiHost", "attach " + definition.id, error);
        }
    }

    public static synchronized boolean has(String id) {
        return INSTANCES.containsKey(id);
    }

    public static synchronized boolean registered(String id) {
        return DEFINITIONS.containsKey(id);
    }

    public static synchronized AndroidUiPlugin get(String id) {
        return INSTANCES.get(id);
    }
}
