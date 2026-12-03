package dev.androidagent;

import android.app.Dialog;
import android.os.Build;
import android.view.View;
import android.view.Window;
import android.window.OnBackAnimationCallback;
import android.window.OnBackInvokedDispatcher;

/** 给 BottomSheetDialog 补上 predictive back：API 34+ 跟手下滑，
 *  API 33 至少保证返回能关闭；没有回调时这些面板只会播放动画而不退出。 */
final class 面板返回 {
    private 面板返回() {
    }

    static void 绑定(Dialog dialog) {
        if (Build.VERSION.SDK_INT < 33) {
            return;
        }
        Window window = dialog.getWindow();
        if (window == null) {
            return;
        }
        View sheet = dialog.findViewById(
                com.google.android.material.R.id.design_bottom_sheet);
        if (Build.VERSION.SDK_INT >= 34 && sheet != null) {
            Api34.绑定(window, dialog, sheet);
        } else {
            Api33.绑定(window, dialog);
        }
    }

    private static final class Api33 {
        static void 绑定(Window window, Dialog dialog) {
            window.getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    OnBackInvokedDispatcher.PRIORITY_DEFAULT, dialog::dismiss);
        }
    }

    private static final class Api34 {
        static void 绑定(Window window, Dialog dialog, View sheet) {
            final float[] 高度 = {0f};
            OnBackAnimationCallback 回调 = new OnBackAnimationCallback() {
                @Override
                public void onBackStarted(
                        android.window.BackEvent backEvent) {
                    sheet.animate().cancel();
                    高度[0] = Math.max(1f, sheet.getHeight());
                }

                @Override
                public void onBackProgressed(
                        android.window.BackEvent backEvent) {
                    float 进度 = Math.max(0f, Math.min(1f,
                            backEvent.getProgress()));
                    sheet.setTranslationY(进度 * 高度[0] * 0.45f);
                }

                @Override
                public void onBackCancelled() {
                    sheet.animate().translationY(0f).setDuration(180).start();
                }

                @Override
                public void onBackInvoked() {
                    sheet.animate().translationY(高度[0])
                            .setDuration(160)
                            .withEndAction(dialog::dismiss)
                            .start();
                }
            };
            window.getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    OnBackInvokedDispatcher.PRIORITY_DEFAULT, 回调);
        }
    }
}
