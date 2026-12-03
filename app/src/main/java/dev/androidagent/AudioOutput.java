package dev.androidagent;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.media.MediaPlayer;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;

/**
 * 手机声音输出：播放提示音或本地音频文件。
 *
 * <p>不走无障碍/adb/root，直接由 App 进程通过 AudioTrack/MediaPlayer 输出；
 * 宿主通过 device.control 的 audio_output 请求进入这里。播放是异步的，工具
 * 调用返回时声音已经开始，不会阻塞等待整段播放完成。</p>
 */
public final class AudioOutput {
    private static final int 采样率 = 22050;
    private static final int 音调最长毫秒 = 10000;
    private static final int 音调最低频率 = 100;
    private static final int 音调最高频率 = 12000;

    private static AudioTrack 音调轨;
    private static Thread 音调线程;
    private static MediaPlayer 播放器;

    private AudioOutput() {
    }

    /** 不是 audio_output 请求时返回 null，交回无障碍/系统处理器。 */
    public static String handleIfOutput(String requestJson) {
        try {
            JSONObject 请求 = new JSONObject(
                    requestJson == null ? "{}" : requestJson);
            if (!"audio_output".equals(请求.optString("op", ""))) {
                return null;
            }
            return handle(请求);
        } catch (Exception 错误) {
            return 错误("invalid_request", String.valueOf(错误.getMessage()));
        }
    }

    private static String handle(JSONObject 请求) {
        String 动作 = 请求.optString("action", "play").trim().toLowerCase();
        if ("stop".equals(动作)) {
            停止全部();
            return 结果("stop", "", false, 0, 0, 0);
        }
        if (!"play".equals(动作)) {
            return 错误("invalid_action",
                    "audio output action must be play or stop");
        }
        Context 上下文 = AgentRuntimeHost.get().applicationContext();
        if (上下文 == null) {
            return 错误("no_context", "App 还没有初始化");
        }
        float 音量 = (float) 限制(请求.optDouble("volume", 0.7), 0, 1);
        String 来源 = 请求.optString("source", "tone").trim().toLowerCase();
        if ("file".equals(来源)) {
            String 路径 = 请求.optString("path", "");
            if (路径.isEmpty()) {
                return 错误("missing_path", "audio source=file requires path");
            }
            File 文件 = new File(路径);
            if (!文件.isFile()) {
                return 错误("missing_file", "audio file not found: " + 路径);
            }
            return 播放文件(文件, 音量);
        }
        if (!"tone".equals(来源)) {
            return 错误("invalid_source", "audio source must be tone or file");
        }
        int 频率 = (int) 限制(请求.optInt("frequency_hz", 880),
                音调最低频率, 音调最高频率);
        int 时长 = (int) 限制(请求.optInt("duration_ms", 400),
                50, 音调最长毫秒);
        return 播放音调(频率, 时长, 音量);
    }

    /* ---------------------------- 提示音 ---------------------------- */

    private static synchronized String 播放音调(int 频率, int 时长毫秒,
                                                 float 音量) {
        停止全部();
        final short[] 样本 = 生成音调(频率, 时长毫秒);
        int 最小缓冲 = AudioTrack.getMinBufferSize(
                采样率, AudioFormat.CHANNEL_OUT_MONO,
                AudioFormat.ENCODING_PCM_16BIT);
        if (最小缓冲 <= 0) {
            最小缓冲 = 样本.length * 2;
        }
        int 缓冲 = Math.max(最小缓冲, 4096);
        AudioTrack 轨道;
        try {
            轨道 = new AudioTrack(
                    new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                            .build(),
                    new AudioFormat.Builder()
                            .setSampleRate(采样率)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                            .build(),
                    缓冲, AudioTrack.MODE_STREAM,
                    AudioManager.AUDIO_SESSION_ID_GENERATE);
        } catch (Throwable 错误) {
            return 错误("audio_unavailable",
                    "cannot create audio output: " + 错误.getMessage());
        }
        if (轨道.getState() != AudioTrack.STATE_INITIALIZED) {
            轨道.release();
            return 错误("audio_unavailable", "audio output is not available");
        }
        轨道.setVolume(音量);
        音调轨 = 轨道;
        Thread 线程 = new Thread(() -> 输出音调(轨道, 样本, 时长毫秒),
                "audio-output-tone");
        音调线程 = 线程;
        线程.start();
        return 结果("play", "tone", true, 时长毫秒, 频率, 音量);
    }

    private static void 输出音调(AudioTrack 轨道, short[] 样本, int 时长毫秒) {
        try {
            轨道.play();
            int 偏移 = 0;
            while (偏移 < 样本.length) {
                int 写出 = 轨道.write(样本, 偏移, 样本.length - 偏移,
                        AudioTrack.WRITE_BLOCKING);
                if (写出 <= 0) {
                    break;
                }
                偏移 += 写出;
            }
            Thread.sleep(时长毫秒);
        } catch (InterruptedException 中断) {
            Thread.currentThread().interrupt();
        } catch (Throwable ignored) {
        } finally {
            synchronized (AudioOutput.class) {
                if (音调轨 == 轨道) {
                    音调轨 = null;
                    音调线程 = null;
                    try {
                        轨道.stop();
                    } catch (Throwable ignored) {
                    }
                    try {
                        轨道.release();
                    } catch (Throwable ignored) {
                    }
                }
            }
        }
    }

    private static short[] 生成音调(int 频率, int 时长毫秒) {
        int 数量 = 采样率 * 时长毫秒 / 1000;
        short[] 样本 = new short[Math.max(1, 数量)];
        double 角步 = 2 * Math.PI * 频率 / 采样率;
        int 淡入淡出 = Math.min(样本.length / 4, 采样率 / 50);
        for (int 索引 = 0; 索引 < 样本.length; 索引++) {
            double 包络 = 1;
            if (淡入淡出 > 0) {
                if (索引 < 淡入淡出) {
                    包络 = (double) 索引 / 淡入淡出;
                } else if (索引 >= 样本.length - 淡入淡出) {
                    包络 = (double) (样本.length - 1 - 索引) / 淡入淡出;
                }
            }
            double 振幅 = 0.45 * 包络 * Math.sin(角步 * 索引);
            样本[索引] = (short) Math.round(
                    振幅 * Short.MAX_VALUE);
        }
        return 样本;
    }

    private static synchronized void 停止音调锁定() {
        AudioTrack 轨道 = 音调轨;
        音调轨 = null;
        音调线程 = null;
        if (轨道 == null) {
            return;
        }
        try {
            轨道.pause();
        } catch (Throwable ignored) {
        }
        try {
            轨道.flush();
        } catch (Throwable ignored) {
        }
        try {
            轨道.stop();
        } catch (Throwable ignored) {
        }
        try {
            轨道.release();
        } catch (Throwable ignored) {
        }
    }

    /* ---------------------------- 文件播放 ---------------------------- */

    private static synchronized String 播放文件(File 文件, float 音量) {
        停止全部();
        MediaPlayer 新播放器 = null;
        try {
            新播放器 = new MediaPlayer();
            新播放器.setAudioAttributes(
                    new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                            .build());
            新播放器.setDataSource(文件.getAbsolutePath());
            新播放器.setVolume(音量, 音量);
            新播放器.prepare();
        } catch (Throwable 错误) {
            if (新播放器 != null) {
                try {
                    新播放器.release();
                } catch (Throwable ignored) {
                }
            }
            return 错误("play_failed",
                    "cannot play audio file: " + 错误.getMessage());
        }
        long 时长 = 0;
        try {
            时长 = 新播放器.getDuration();
        } catch (Throwable ignored) {
        }
        新播放器.setOnCompletionListener(完成 -> {
            synchronized (AudioOutput.class) {
                if (播放器 == 完成) {
                    播放器 = null;
                }
            }
            try {
                完成.release();
            } catch (Throwable ignored) {
            }
        });
        try {
            新播放器.start();
        } catch (Throwable 错误) {
            try {
                新播放器.release();
            } catch (Throwable ignored) {
            }
            return 错误("play_failed",
                    "cannot start audio file: " + 错误.getMessage());
        }
        播放器 = 新播放器;
        return 结果("play", "file", true, (int) 时长, 0, 音量);
    }

    private static synchronized void 停止文件锁定() {
        MediaPlayer 当前 = 播放器;
        播放器 = null;
        if (当前 == null) {
            return;
        }
        try {
            当前.stop();
        } catch (Throwable ignored) {
        }
        try {
            当前.release();
        } catch (Throwable ignored) {
        }
    }

    private static synchronized void 停止全部() {
        停止音调锁定();
        停止文件锁定();
    }

    /* ---------------------------- JSON 回执 ---------------------------- */

    private static String 结果(String 动作, String 来源, boolean 播放中,
                             int 时长毫秒, int 频率, float 音量) {
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", true);
            结果.put("backend", "audio");
            结果.put("action", 动作);
            if (来源 != null && !来源.isEmpty()) {
                结果.put("source", 来源);
            }
            结果.put("playing", 播放中);
            结果.put("duration_ms", 时长毫秒);
            if (频率 > 0) {
                结果.put("frequency_hz", 频率);
            }
            结果.put("volume", Math.round(音量 * 100d) / 100d);
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }

    private static String 错误(String 代码, String 消息) {
        JSONObject 结果 = new JSONObject();
        try {
            结果.put("ok", false);
            结果.put("backend", "audio");
            结果.put("code", 代码);
            结果.put("error", 消息 == null ? 代码 : 消息);
        } catch (JSONException ignored) {
        }
        return 结果.toString();
    }

    private static double 限制(double 值, double 最小, double 最大) {
        return Math.max(最小, Math.min(最大, 值));
    }
}
