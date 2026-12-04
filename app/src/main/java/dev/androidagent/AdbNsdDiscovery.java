package dev.androidagent;

import android.content.Context;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.net.InetAddress;

/**
 * 用 Android 标准 NsdManager 发现无线调试的 _adb-tls-connect._tcp。
 * Shizuku 同样使用 NsdManager；自写 mDNS 在部分 ROM 上会超时。
 */
public final class AdbNsdDiscovery {
    public interface 回调 {
        void 发现(int 端口);
    }

    private static final String 连接服务类型 = "_adb-tls-connect._tcp";
    public static final String 配对服务类型 = "_adb-tls-pairing._tcp";
    private final NsdManager 管理器;
    private final Handler 主线程 = new Handler(Looper.getMainLooper());
    private final int 超时毫秒;
    private 回调 回调函数;
    private NsdManager.DiscoveryListener 监听;
    private boolean 运行中;
    private final java.util.Set<Integer> 已回调 =
            java.util.Collections.synchronizedSet(new java.util.HashSet<>());
    private final Runnable 超时任务 = this::停止;

    public AdbNsdDiscovery(Context context) {
        this(context, 20000);
    }

    public AdbNsdDiscovery(Context context, int 超时毫秒) {
        管理器 = (NsdManager) context.getApplicationContext()
                .getSystemService(Context.NSD_SERVICE);
        this.超时毫秒 = 超时毫秒 > 0 ? 超时毫秒 : 20000;
    }

    public synchronized void 开始(Context context, 回调 回调) {
        开始(context, 连接服务类型, 回调);
    }

    /** 服务类型可指定：连接用 _adb-tls-connect，配对用 _adb-tls-pairing。 */
    public synchronized void 开始(Context context, String 类型, 回调 回调) {
        if (Build.VERSION.SDK_INT < 30 || 管理器 == null || 回调 == null ||
                类型 == null || 类型.isEmpty()) {
            return;
        }
        if (运行中) {
            return;
        }
        运行中 = true;
        已回调.clear();
        回调函数 = 回调;
        监听 = new NsdManager.DiscoveryListener() {
            @Override
            public void onDiscoveryStarted(String 类型) {
                Log.i("AdbNsdDiscovery", "discovery started");
            }

            @Override
            public void onStartDiscoveryFailed(String 类型, int 错误码) {
                Log.w("AdbNsdDiscovery", "start failed " + 错误码);
                停止();
            }

            @Override
            public void onStopDiscoveryFailed(String 类型, int 错误码) {
                Log.w("AdbNsdDiscovery", "stop failed " + 错误码);
            }

            @Override
            public void onDiscoveryStopped(String 类型) {
                Log.i("AdbNsdDiscovery", "discovery stopped");
            }

            @Override
            public void onServiceFound(NsdServiceInfo 服务) {
                if (服务 == null) {
                    return;
                }
                try {
                    管理器.resolveService(服务,
                            new NsdManager.ResolveListener() {
                        @Override
                        public void onResolveFailed(NsdServiceInfo 信息,
                                                    int 错误码) {
                            Log.w("AdbNsdDiscovery",
                                    "resolve failed " + 错误码);
                        }

                        @Override
                        public void onServiceResolved(NsdServiceInfo 信息) {
                            if (信息 == null) {
                                return;
                            }
                            InetAddress 地址 = 信息.getHost();
                            int 端口 = 信息.getPort();
                            if (端口 <= 0 || 端口 > 65535 || 地址 == null) {
                                return;
                            }
                            String 主机 = 地址.getHostAddress();
                            if (主机 == null || 主机.isEmpty()) {
                                主机 = "127.0.0.1";
                            }
                            if (!已回调.add(端口)) {
                                return;
                            }
                            Log.i("AdbNsdDiscovery", "found " +
                                    主机 + ":" + 端口);
                            回调 目标 = 回调函数;
                            主线程.post(() -> {
                                if (目标 != null) {
                                    目标.发现(端口);
                                }
                            });
                        }
                    });
                } catch (Throwable 错误) {
                    Log.w("AdbNsdDiscovery", "resolve threw", 错误);
                }
            }

            @Override
            public void onServiceLost(NsdServiceInfo 服务) {
            }
        };
        try {
            管理器.discoverServices(类型,
                    NsdManager.PROTOCOL_DNS_SD, 监听);
            主线程.postDelayed(超时任务, 超时毫秒);
        } catch (Throwable 错误) {
            Log.w("AdbNsdDiscovery", "discover threw", 错误);
            停止();
        }
    }

    public synchronized void 停止() {
        主线程.removeCallbacks(超时任务);
        if (监听 != null) {
            try {
                管理器.stopServiceDiscovery(监听);
            } catch (Throwable ignored) {
            }
            监听 = null;
        }
        运行中 = false;
        回调函数 = null;
    }
}
