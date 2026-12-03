package dev.androidagent;

import android.app.Activity;
import android.os.Build;
import android.view.View;
import android.window.OnBackAnimationCallback;
import android.window.OnBackInvokedDispatcher;

/** 让普通 Activity 也有跟手的返回滑动：根视图随返回手势右移，
 *  取消回弹，松手后滑出并 finish。 */
final class 侧滑返回 {
    private 侧滑返回() {
    }

    static void 绑定(Activity activity, View root, Runnable 完成) {
        if (Build.VERSION.SDK_INT < 33) {
            return;
        }
        if (Build.VERSION.SDK_INT >= 34) {
            Api34.绑定(activity, root, 完成);
        } else {
            activity.getOnBackInvokedDispatcher()
                    .registerOnBackInvokedCallback(
                            OnBackInvokedDispatcher.PRIORITY_DEFAULT,
                            完成::run);
        }
    }

    private static final class Api34 {
        static void 绑定(Activity activity, View root, Runnable 完成) {
            OnBackAnimationCallback 回调 = new OnBackAnimationCallback() {
                @Override
                public void onBackStarted(
                        android.window.BackEvent backEvent) {
                    root.animate().cancel();
                    root.setTranslationX(0f);
                }

                @Override
                public void onBackProgressed(
                        android.window.BackEvent backEvent) {
                    float 进度 = Math.max(0f, Math.min(1f,
                            backEvent.getProgress()));
                    root.setTranslationX(进度 * root.getWidth() * 0.92f);
                }

                @Override
                public void onBackCancelled() {
                    root.animate().translationX(0f).setDuration(200).start();
                }

                @Override
                public void onBackInvoked() {
                    root.animate().translationX(root.getWidth())
                            .setDuration(180)
                            .withEndAction(完成)
                            .start();
                }
            };
            activity.getOnBackInvokedDispatcher()
                    .registerOnBackInvokedCallback(
                            OnBackInvokedDispatcher.PRIORITY_DEFAULT, 回调);
        }
    }
}
