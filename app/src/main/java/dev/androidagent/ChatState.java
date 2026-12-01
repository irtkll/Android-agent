package dev.androidagent;

import java.util.ArrayList;
import java.util.List;

/**
 * 聊天渲染的唯一可变状态。Activity 只负责把这些状态映射到 View；
 * 事件如何改变状态由 ChatReducer 决定。
 */
final class ChatState {
    final List<Message> messages = new ArrayList<>();

    /** 当前步骤正在追加的 assistant / reasoning / tool 下标。 */
    int currentAssistant = -1;
    int currentReasoning = -1;
    int currentTool = -1;

    boolean running;
    /** 续写回合：TURN_START 不清掉上一条 assistant 下标。 */
    boolean continuing;
    boolean sawError;
    boolean stepHasBody;
    int turnStartIndex = -1;
    int retryCount;

    long inputTokens;
    long outputTokens;
    long cacheReadTokens;
    long cacheWriteTokens;
    double cacheRate;
    boolean cacheValid;
    double tokensPerSecond;
    long contextWindow;
    final long[] categoryTokens = new long[7];

    void beginTurn(int step) {
        currentAssistant = -1;
        currentReasoning = -1;
        currentTool = -1;
        sawError = false;
        stepHasBody = false;
        running = true;
        turnStartIndex = messages.size();
    }

    int lastAssistantOrToolIndex() {
        int lower = turnStartIndex >= 0 ? turnStartIndex : 0;
        for (int i = messages.size() - 1; i >= lower; i--) {
            int role = messages.get(i).role;
            if (role == Message.ASSISTANT || role == Message.TOOL
                    || role == Message.TOOL_OUTPUT) {
                return i;
            }
        }
        return -1;
    }
}
