package dev.androidagent;

/**
 * Agent 事件的纯数据表示。Activity 负责把宿主 JSON 解析成这个对象；
 * ChatReducer 只依赖它，方便在普通 JVM 里做事件回放测试。
 */
final class ChatEvent {
    static final int TURN_START = 0;
    static final int TEXT = 1;
    static final int REASONING = 2;
    static final int TOOL_START = 3;
    static final int TOOL_END = 4;
    static final int USAGE = 5;
    static final int ERROR = 6;
    static final int DONE = 7;
    static final int CANCELLED = 8;
    static final int STEP_END = 9;
    static final int RETRY = 10;
    static final int FILE_DIFF = 11;
    static final int RESTORED = 12;

    int type;
    int step;
    String text = "";
    String tool = "";
    String args = "";
    String result = "";
    String callId = "";
    String path = "";
    String diff = "";
    boolean error;
    boolean created;
    boolean deleted;
    long durationMs = -1;

    long input;
    long output;
    long cacheRead;
    long cacheWrite;
    double cacheRate;
    boolean cacheValid;
    boolean estimated;
    long firstTokenMs;
    long generationMs;
    long totalMs;
    long contextWindow;
    long[] categories = new long[7];

    static ChatEvent turnStart(int step) {
        ChatEvent event = new ChatEvent();
        event.type = TURN_START;
        event.step = step;
        return event;
    }

    static ChatEvent text(int step, String text) {
        ChatEvent event = new ChatEvent();
        event.type = TEXT;
        event.step = step;
        event.text = text == null ? "" : text;
        return event;
    }

    static ChatEvent reasoning(int step, String text) {
        ChatEvent event = new ChatEvent();
        event.type = REASONING;
        event.step = step;
        event.text = text == null ? "" : text;
        return event;
    }

    static ChatEvent toolStart(int step, String callId, String tool,
                               String args) {
        ChatEvent event = new ChatEvent();
        event.type = TOOL_START;
        event.step = step;
        event.callId = callId == null ? "" : callId;
        event.tool = tool == null ? "" : tool;
        event.args = args == null ? "" : args;
        return event;
    }

    static ChatEvent toolEnd(int step, String callId, String result,
                             boolean error, long durationMs) {
        ChatEvent event = new ChatEvent();
        event.type = TOOL_END;
        event.step = step;
        event.callId = callId == null ? "" : callId;
        event.result = result == null ? "" : result;
        event.error = error;
        event.durationMs = durationMs;
        return event;
    }

    static ChatEvent usage(int step) {
        ChatEvent event = new ChatEvent();
        event.type = USAGE;
        event.step = step;
        return event;
    }

    static ChatEvent error(String text) {
        ChatEvent event = new ChatEvent();
        event.type = ERROR;
        event.text = text == null ? "" : text;
        event.error = true;
        return event;
    }

    static ChatEvent done() {
        ChatEvent event = new ChatEvent();
        event.type = DONE;
        return event;
    }

    static ChatEvent cancelled() {
        ChatEvent event = new ChatEvent();
        event.type = CANCELLED;
        return event;
    }

    static ChatEvent stepEnd(int step, long durationMs) {
        ChatEvent event = new ChatEvent();
        event.type = STEP_END;
        event.step = step;
        event.durationMs = durationMs;
        return event;
    }

    static ChatEvent fileDiff(String path, String diff, boolean created,
                              boolean deleted) {
        ChatEvent event = new ChatEvent();
        event.type = FILE_DIFF;
        event.path = path == null ? "" : path;
        event.diff = diff == null ? "" : diff;
        event.created = created;
        event.deleted = deleted;
        return event;
    }
}
