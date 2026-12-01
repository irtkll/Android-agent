package dev.androidagent;

import android.app.Activity;

/** Android 原生 UI 的渲染契约。插件发现、依赖、冲突和启用状态由 C 内核管理。 */
public interface AndroidUiPlugin {
    void attach(Activity activity, AndroidUiHost.Host host);

    default void detach() {
    }
}
