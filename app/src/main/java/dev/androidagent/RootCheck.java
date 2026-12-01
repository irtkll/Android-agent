package dev.androidagent;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.util.concurrent.TimeUnit;

/** 从 App 进程本身检测 KSU/su 授权；不能用 run-as 的结果代替。 */
public final class RootCheck {
    private RootCheck() {
    }

    public static boolean available() {
        Process 进程 = null;
        try {
            进程 = new ProcessBuilder("/system/bin/su", "-c", "id")
                    .redirectErrorStream(true)
                    .start();
            if (!进程.waitFor(2500, TimeUnit.MILLISECONDS)) {
                进程.destroyForcibly();
                return false;
            }
            BufferedReader 读取 = new BufferedReader(
                    new InputStreamReader(进程.getInputStream()));
            String 行 = 读取.readLine();
            return 行 != null && 行.contains("uid=0");
        } catch (Throwable ignored) {
            return false;
        } finally {
            if (进程 != null && 进程.isAlive()) {
                进程.destroyForcibly();
            }
        }
    }
}
