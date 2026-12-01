package dev.androidagent;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

/**
 * 环境声音感知：只计算强度/起止/粗略类型，不保存、不上传音频。
 * 和视觉一样只提供“有声音/变安静”的摘要，具体内容需要模型另行处理。
 */
public final class AudioSense {
    private static final int 采样率 = 16000;
    private static final int 帧样本 = 1600;
    private static AudioSense 实例;

    private Context 上下文;
    private volatile boolean 运行;
    private Thread 线程;
    private AudioRecord 录音;
    private final short[] 环形 = new short[采样率 * 30];
    private int 环形写;
    private long 环形总数;
    private static final class 声音段 {
        long 开始毫秒;
        long 结束毫秒;
        short[] 样本;
    }
    private final List<声音段> 声音段列表 = new ArrayList<>();
    private long 声音段总样本;

    private AudioSense() {
    }

    public static synchronized boolean 启动(Context context) {
        if (context == null) {
            return false;
        }
        Context 应用 = context.getApplicationContext();
        if (应用.checkSelfPermission(Manifest.permission.RECORD_AUDIO) !=
                PackageManager.PERMISSION_GRANTED) {
            return false;
        }
        if (实例 != null && 实例.运行) {
            return true;
        }
        实例 = new AudioSense();
        实例.上下文 = 应用;
        实例.开始();
        return 实例.运行;
    }

    public static synchronized void 停止() {
        if (实例 == null) {
            return;
        }
        实例.结束();
        实例 = null;
    }

    public static synchronized boolean 运行中() {
        return 实例 != null && 实例.运行;
    }

    /** 导出最近 N 秒为 16 kHz/mono/16-bit WAV；只读环形缓冲，不重置采集。 */
    private void 保存声音段(long 开始毫秒, long 结束毫秒, long 时长毫秒) {
        int 数量 = (int)Math.min(环形.length,
                时长毫秒 * 采样率 / 1000);
        if (数量 <= 0) {
            return;
        }
        short[] 样本 = new short[数量];
        synchronized (this) {
            int 起点 = (环形写 - 数量 + 环形.length) % 环形.length;
            for (int 索引 = 0; 索引 < 数量; 索引++) {
                样本[索引] = 环形[(起点 + 索引) % 环形.length];
            }
            声音段 段 = new 声音段();
            段.结束毫秒 = 结束毫秒;
            段.开始毫秒 = Math.max(开始毫秒,
                    结束毫秒 - 数量 * 1000L / 采样率);
            段.样本 = 样本;
            声音段列表.add(段);
            声音段总样本 += 数量;
            while ((声音段总样本 > 采样率 * 120L ||
                    声音段列表.size() > 64) && !声音段列表.isEmpty()) {
                声音段 旧 = 声音段列表.remove(0);
                声音段总样本 -= 旧.样本.length;
            }
        }
    }

    /** 导出 sinceMs 之后的所有声音段；触摸式语义：上一个请求到当前请求。 */
    public static boolean 导出区间(long sinceMs, File 输出) {
        AudioSense 感知 = 实例;
        if (感知 == null || !感知.运行 || 输出 == null) {
            return false;
        }
        List<short[]> 片段 = new ArrayList<>();
        int 总样本 = 0;
        synchronized (感知) {
            for (声音段 段 : 感知.声音段列表) {
                if (段.结束毫秒 < sinceMs) {
                    continue;
                }
                片段.add(段.样本);
                总样本 += 段.样本.length;
            }
        }
        if (总样本 <= 0) {
            return false;
        }
        short[] 合并 = new short[总样本];
        int 写出 = 0;
        for (short[] 样本 : 片段) {
            System.arraycopy(样本, 0, 合并, 写出, 样本.length);
            写出 += 样本.length;
        }
        return 写Wav(输出, 合并);
    }

    public static boolean 导出最近(int 秒, File 输出) {
        return 导出区间(System.currentTimeMillis() -
                Math.max(1, Math.min(10, 秒)) * 1000L, 输出);
    }

    static boolean 写Wav(File 输出, short[] 样本) {
        int 数量 = 样本.length;
        try (FileOutputStream 文件 = new FileOutputStream(输出)) {
            int 数据字节 = 数量 * 2;
            写小端32(文件, 0x46464952); // RIFF
            写小端32(文件, 36 + 数据字节);
            写小端32(文件, 0x45564157); // WAVE
            写小端32(文件, 0x20746d66); // fmt 
            写小端32(文件, 16);
            写小端16(文件, 1); // PCM
            写小端16(文件, 1); // mono
            写小端32(文件, 采样率);
            写小端32(文件, 采样率 * 2);
            写小端16(文件, 2);
            写小端16(文件, 16);
            写小端32(文件, 0x61746164); // data
            写小端32(文件, 数据字节);
            byte[] 字节 = new byte[数据字节];
            for (int 索引 = 0; 索引 < 数量; 索引++) {
                int 值 = 样本[索引];
                字节[索引 * 2] = (byte)(值 & 0xff);
                字节[索引 * 2 + 1] = (byte)((值 >> 8) & 0xff);
            }
            文件.write(字节);
            return true;
        } catch (IOException 错误) {
            Log.w("AudioSense", "export wav failed", 错误);
            return false;
        }
    }

    private static void 写小端16(FileOutputStream 文件, int 值)
            throws IOException {
        文件.write(值 & 0xff);
        文件.write((值 >> 8) & 0xff);
    }

    private static void 写小端32(FileOutputStream 文件, long 值)
            throws IOException {
        文件.write((int)(值 & 0xff));
        文件.write((int)((值 >> 8) & 0xff));
        文件.write((int)((值 >> 16) & 0xff));
        文件.write((int)((值 >> 24) & 0xff));
    }

    private void 开始() {
        int 最小 = AudioRecord.getMinBufferSize(
                采样率, AudioFormat.CHANNEL_IN_MONO,
                AudioFormat.ENCODING_PCM_16BIT);
        if (最小 <= 0) {
            return;
        }
        int 缓冲 = Math.max(最小 * 2, 帧样本 * 8);
        try {
            录音 = new AudioRecord(MediaRecorder.AudioSource.MIC, 采样率,
                    AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT, 缓冲);
        } catch (Throwable 错误) {
            Log.w("AudioSense", "AudioRecord create failed", 错误);
            录音 = null;
            return;
        }
        if (录音.getState() != AudioRecord.STATE_INITIALIZED) {
            录音.release();
            录音 = null;
            return;
        }
        try {
            录音.startRecording();
        } catch (Throwable 错误) {
            Log.w("AudioSense", "startRecording failed", 错误);
            录音.release();
            录音 = null;
            return;
        }
        运行 = true;
        线程 = new Thread(this::循环, "audio-sense");
        线程.setDaemon(true);
        线程.start();
    }

    private void 结束() {
        运行 = false;
        if (录音 != null) {
            try {
                录音.stop();
            } catch (Throwable ignored) {
            }
            录音.release();
            录音 = null;
        }
        if (线程 != null) {
            线程.interrupt();
            线程 = null;
        }
    }

    private void 循环() {
        short[] 缓冲 = new short[帧样本];
        double 噪声底 = -60;
        long 事件开始 = 0;
        double 峰值 = 0;
        int 过零 = 0;
        int 总样本 = 0;
        while (运行) {
            AudioRecord 当前 = 录音;
            if (当前 == null) {
                break;
            }
            int 数量;
            try {
                数量 = 当前.read(缓冲, 0, 缓冲.length);
            } catch (Throwable 错误) {
                数量 = -1;
            }
            if (数量 <= 0) {
                try {
                    Thread.sleep(20);
                } catch (InterruptedException 中断) {
                    Thread.currentThread().interrupt();
                    break;
                }
                continue;
            }
            double 平方和 = 0;
            int 本帧过零 = 0;
            short 上一个 = 0;
            for (int 索引 = 0; 索引 < 数量; 索引++) {
                short 值 = 缓冲[索引];
                平方和 += (double)值 * 值;
                if (索引 > 0 && ((上一个 < 0 && 值 >= 0) ||
                        (上一个 >= 0 && 值 < 0))) {
                    本帧过零++;
                }
                上一个 = 值;
            }
            synchronized (this) {
                for (int 索引 = 0; 索引 < 数量; 索引++) {
                    环形[环形写] = 缓冲[索引];
                    环形写 = (环形写 + 1) % 环形.length;
                }
                环形总数 += 数量;
            }
            double 均方根 = Math.sqrt(平方和 / Math.max(1, 数量));
            double 分贝 = 20 * Math.log10(Math.max(1, 均方根) / 32768.0);
            long 现在 = System.currentTimeMillis();
            if (分贝 < 噪声底 - 3) {
                噪声底 = 噪声底 * 0.95 + 分贝 * 0.05;
            } else if (分贝 < 噪声底 + 6) {
                噪声底 = 噪声底 * 0.995 + 分贝 * 0.005;
            }
            boolean 有声音 = 分贝 > Math.max(噪声底 + 8, -48);
            if (有声音 && 事件开始 == 0) {
                事件开始 = 现在;
                峰值 = 分贝;
                过零 = 0;
                总样本 = 0;
            }
            if (有声音) {
                峰值 = Math.max(峰值, 分贝);
                过零 += 本帧过零;
                总样本 += 数量;
            } else if (事件开始 != 0) {
                long 时长 = Math.max(0, 现在 - 事件开始);
                if (时长 >= 250 && 总样本 > 0) {
                    double 过零率 = (double)过零 / 总样本;
                    String 类型 = 过零率 > 0.18 ? "noise-like"
                            : (过零率 < 0.08 ? "tonal" : "voice-like");
                    DeviceSense.记录声音("mic", 峰值, 类型, 时长, 现在);
                    保存声音段(事件开始, 现在, 时长);
                }
                事件开始 = 0;
            }
        }
    }
}
