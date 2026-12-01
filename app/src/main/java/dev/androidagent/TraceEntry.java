package dev.androidagent;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.Locale;

/** 一次运行轨迹中的单个节点：用户回合、模型响应、工具调用或错误。 */
public final class TraceEntry {
    public static final int TURN = 0;
    public static final int MODEL = 1;
    public static final int TOOL = 2;
    public static final int ERROR = 3;

    public int type;
    public int step;
    public int turn;
    public int modelIndex;
    public String callId = "";
    public String name = "";
    public String content = "";
    public String reasoning = "";
    public String arguments = "";
    public String result = "";
    public String usageJson = "";
    public final JSONArray toolCalls = new JSONArray();
    public final JSONArray attachments = new JSONArray();
    public boolean expanded;
    public boolean rawMode;
    public boolean error;
    public boolean pending;

    public long firstTokenMs;
    public long prepareMs;
    public long transmitMs;
    public long generationMs;
    public long totalMs;
    public long inputTokens;
    public long outputTokens;
    public long cacheRead;
    public long cacheWrite;
    public long durationMs;
    /** 从步骤开始到模型响应结束的墙钟耗时；工具执行是独立卡片，不计入。 */
    public long stepMs;
    public double cacheRate;
    public boolean cacheValid;
    public boolean metricsValid;

    private TraceEntry(int type) {
        this.type = type;
    }

    public static TraceEntry turn(int turn, String prompt) {
        TraceEntry entry = new TraceEntry(TURN);
        entry.turn = turn;
        entry.content = prompt == null ? "" : prompt;
        return entry;
    }

    public static TraceEntry model(int modelIndex, int step, int turn) {
        TraceEntry entry = new TraceEntry(MODEL);
        entry.modelIndex = modelIndex;
        entry.step = step;
        entry.turn = turn;
        return entry;
    }

    public static TraceEntry tool(int step, String callId, String name,
                                  String arguments) {
        TraceEntry entry = new TraceEntry(TOOL);
        entry.step = step;
        entry.callId = callId == null ? "" : callId;
        entry.name = name == null || name.isEmpty() ? "工具" : name;
        entry.arguments = arguments == null ? "{}" : arguments;
        entry.pending = true;
        return entry;
    }

    public static TraceEntry error(String text) {
        TraceEntry entry = new TraceEntry(ERROR);
        entry.content = text == null ? "" : text;
        entry.error = true;
        return entry;
    }

    public boolean hasMetrics() {
        return metricsValid && (firstTokenMs > 0 || prepareMs > 0 ||
                transmitMs > 0 || generationMs > 0 || totalMs > 0 ||
                inputTokens > 0 || outputTokens > 0);
    }

    public double tokensPerSecond() {
        if (generationMs <= 0 || outputTokens <= 0) {
            return 0;
        }
        return outputTokens * 1000.0 / generationMs;
    }

    /** 该卡片的实际总耗时：模型卡片不含工具，工具卡片就是工具执行时间。 */
    public long cardDuration() {
        if (type == TOOL) {
            return durationMs;
        }
        if (type != MODEL) {
            return 0;
        }
        if (stepMs > 0) {
            return stepMs;
        }
        long 合计 = prepareMs + totalMs;
        if (合计 <= 0) {
            合计 = transmitMs + firstTokenMs + generationMs;
        }
        if (合计 <= 0) {
            合计 = generationMs;
        }
        return 合计;
    }

    public String metricsText() {
        if (!hasMetrics()) {
            return pending ? "等待模型用量…" : "用量不可用";
        }
        StringBuilder 文本 = new StringBuilder();
        if (prepareMs > 0) {
            文本.append("准备 ").append(formatDuration(prepareMs));
        }
        if (transmitMs > 0) {
            if (文本.length() > 0) 文本.append("  ·  ");
            文本.append("传输 ").append(formatDuration(transmitMs));
        }
        if (firstTokenMs > 0) {
            if (文本.length() > 0) 文本.append("  ·  ");
            文本.append("首 Token ").append(formatDuration(firstTokenMs));
        }
        if (generationMs > 0) {
            if (文本.length() > 0) 文本.append("  ·  ");
            文本.append("生成 ").append(formatDuration(generationMs));
        }
        long 已用 = prepareMs + transmitMs + firstTokenMs + generationMs;
        long 其他 = cardDuration() - 已用;
        if (其他 > 0) {
            if (文本.length() > 0) 文本.append("  ·  ");
            文本.append("其他 ").append(formatDuration(其他));
        }
        double 速度 = tokensPerSecond();
        if (速度 > 0) {
            if (文本.length() > 0) 文本.append("  ·  ");
            文本.append(String.format(Locale.US, "%.1f tok/s", 速度));
        }
        return 文本.toString();
    }

    public String tokenText() {
        StringBuilder 文本 = new StringBuilder();
        if (inputTokens > 0) {
            文本.append("输入 ").append(compactNumber(inputTokens));
        }
        if (outputTokens > 0) {
            if (文本.length() > 0) 文本.append("  ·  ");
            文本.append("输出 ").append(compactNumber(outputTokens));
        }
        if (cacheValid) {
            if (文本.length() > 0) 文本.append("  ·  ");
            文本.append(String.format(Locale.US, "缓存 %.1f%%", cacheRate));
        }
        return 文本.toString();
    }

    public void 添加工具调用(String callId, String name, String arguments) {
        try {
            String 标识 = callId == null ? "" : callId;
            if (!标识.isEmpty()) {
                for (int 索引 = 0; 索引 < toolCalls.length(); 索引++) {
                    JSONObject 已有 = toolCalls.optJSONObject(索引);
                    if (已有 != null &&
                            标识.equals(已有.optString("id", ""))) {
                        return;
                    }
                }
            }
            JSONObject 调用 = new JSONObject();
            调用.put("id", 标识);
            调用.put("name", name == null ? "" : name);
            String 参数 = arguments == null || arguments.isEmpty()
                    ? "{}" : arguments;
            try {
                调用.put("arguments", new JSONObject(参数));
            } catch (JSONException 忽略) {
                调用.put("arguments", 参数);
            }
            toolCalls.put(调用);
        } catch (JSONException 忽略) {
        }
    }

    public void 添加附件(String path, String mime, String name) {
        try {
            String 路径 = path == null ? "" : path;
            String 名称 = name == null || name.isEmpty()
                    ? 文件名(路径) : name;
            for (int 索引 = 0; 索引 < attachments.length(); 索引++) {
                JSONObject 已有 = attachments.optJSONObject(索引);
                if (已有 != null &&
                        路径.equals(已有.optString("path", ""))) {
                    return;
                }
            }
            JSONObject 附件 = new JSONObject();
            附件.put("path", 路径);
            附件.put("mime", mime == null ? "" : mime);
            附件.put("name", 名称);
            attachments.put(附件);
        } catch (JSONException 忽略) {
        }
    }

    public String 附件摘要() {
        StringBuilder 摘要 = new StringBuilder();
        for (int 索引 = 0; 索引 < attachments.length(); 索引++) {
            JSONObject 附件 = attachments.optJSONObject(索引);
            if (附件 == null) {
                continue;
            }
            String 名称 = 附件.optString("name", "");
            if (名称.isEmpty()) {
                名称 = 文件名(附件.optString("path", ""));
            }
            if (摘要.length() > 0) {
                摘要.append("、");
            }
            摘要.append(名称);
        }
        return 摘要.toString();
    }

    private static String 文件名(String 路径) {
        if (路径 == null || 路径.isEmpty()) {
            return "附件";
        }
        int 斜杠 = 路径.lastIndexOf('/');
        return 斜杠 >= 0 && 斜杠 + 1 < 路径.length()
                ? 路径.substring(斜杠 + 1) : 路径;
    }

    public String 工具调用摘要() {
        StringBuilder 摘要 = new StringBuilder();
        for (int 索引 = 0; 索引 < toolCalls.length(); 索引++) {
            JSONObject 调用 = toolCalls.optJSONObject(索引);
            if (调用 == null) {
                continue;
            }
            if (摘要.length() > 0) {
                摘要.append("、");
            }
            摘要.append(调用.optString("name", "工具"));
        }
        return 摘要.toString();
    }

    /** 该条轨迹的完整原始数据：模型含正文、推理、工具调用和完整 usage；工具含参数、结果和执行元信息。 */
    public String 原始数据() {
        try {
            JSONObject 根 = new JSONObject();
            if (type == MODEL) {
                根.put("type", "assistant");
                根.put("turn", turn);
                根.put("step", step);
                根.put("model_index", modelIndex);
                if (!content.isEmpty()) {
                    根.put("content", content);
                }
                if (!reasoning.isEmpty()) {
                    根.put("reasoning", reasoning);
                }
                if (toolCalls.length() > 0) {
                    根.put("tool_calls", toolCalls);
                }
                if (usageJson != null && !usageJson.isEmpty()) {
                    根.put("usage", new JSONObject(usageJson));
                }
            } else if (type == TOOL) {
                根.put("type", "tool");
                根.put("name", name);
                根.put("call_id", callId);
                根.put("duration_ms", durationMs);
                根.put("error", error);
                根.put("pending", pending);
                if (!arguments.isEmpty()) {
                    try {
                        根.put("arguments", new JSONObject(arguments));
                    } catch (JSONException 忽略) {
                        根.put("arguments", arguments);
                    }
                }
                根.put("result", result);
            } else if (type == TURN) {
                根.put("type", "user");
                根.put("turn", turn);
                根.put("content", content);
                if (attachments.length() > 0) {
                    根.put("attachments", attachments);
                }
            } else {
                根.put("type", "error");
                根.put("content", content);
            }
            return 根.toString(2);
        } catch (JSONException 忽略) {
            return content;
        }
    }

    public static String formatDuration(long ms) {
        if (ms < 0) {
            return "未知";
        }
        if (ms == 0) {
            return "<1 ms";
        }
        if (ms < 1000) {
            return ms + " ms";
        }
        double 秒 = ms / 1000.0;
        if (秒 < 60.0) {
            return String.format(Locale.US, "%.2f s", 秒);
        }
        long 总秒 = Math.round(秒);
        return String.format(Locale.US, "%d:%02d", 总秒 / 60, 总秒 % 60);
    }

    public static String compactNumber(long 数值) {
        if (数值 >= 1_000_000) {
            return String.format(Locale.US, "%.1fM", 数值 / 1_000_000.0);
        }
        if (数值 >= 1000) {
            return String.format(Locale.US, "%.1fk", 数值 / 1000.0);
        }
        return Long.toString(数值);
    }
}
