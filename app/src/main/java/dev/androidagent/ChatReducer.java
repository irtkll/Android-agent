package dev.androidagent;

/**
 * 纯函数式聊天状态转移。不触碰 View、Handler 或 Android API，便于回放测试。
 *
 * 这里固定的是“事件如何变成消息”的语义；Activity 仍负责节流刷新、滚动、
 * 状态栏文案等纯展示副作用。
 */
final class ChatReducer {
    private ChatReducer() {
    }

    static void apply(ChatState state, ChatEvent event) {
        if (state == null || event == null) {
            return;
        }
        switch (event.type) {
            case ChatEvent.TURN_START:
                if (!state.continuing) {
                    state.currentAssistant = -1;
                }
                state.currentReasoning = -1;
                state.currentTool = -1;
                state.sawError = false;
                state.stepHasBody = false;
                state.running = true;
                state.turnStartIndex = state.messages.size();
                break;

            case ChatEvent.TEXT:
                if (event.text.isEmpty()) {
                    break;
                }
                ensureAssistant(state, event.step);
                state.messages.get(state.currentAssistant).content += event.text;
                state.stepHasBody = true;
                break;

            case ChatEvent.REASONING:
                if (event.text.isEmpty()) {
                    break;
                }
                if (state.currentReasoning < 0
                        || state.currentReasoning >= state.messages.size()) {
                    Message message = Message.reasoning("");
                    message.step = event.step;
                    state.messages.add(message);
                    state.currentReasoning = state.messages.size() - 1;
                }
                state.messages.get(state.currentReasoning).content += event.text;
                state.stepHasBody = true;
                break;

            case ChatEvent.TOOL_START: {
                Message message = Message.tool(event.tool, event.args);
                message.step = event.step;
                state.messages.add(message);
                state.currentTool = state.messages.size() - 1;
                break;
            }

            case ChatEvent.TOOL_END: {
                if (state.currentTool >= 0
                        && state.currentTool < state.messages.size()) {
                    state.messages.get(state.currentTool).durationMs =
                            event.durationMs;
                }
                Message output = Message.toolOutput(event.result, event.error);
                output.step = event.step;
                state.messages.add(output);
                state.currentTool = -1;
                break;
            }

            case ChatEvent.ERROR:
                state.sawError = true;
                state.messages.add(Message.error(event.text));
                break;

            case ChatEvent.USAGE:
                applyUsage(state, event);
                break;

            case ChatEvent.STEP_END:
                applyStepDuration(state, event.step, event.durationMs);
                break;

            case ChatEvent.FILE_DIFF:
                if (!event.diff.isEmpty()) {
                    state.messages.add(Message.diff(
                            event.path, event.diff, event.created,
                            event.deleted));
                }
                break;

            case ChatEvent.RETRY:
                state.retryCount++;
                break;

            case ChatEvent.DONE:
                state.running = false;
                break;

            case ChatEvent.CANCELLED:
            default:
                break;
        }
    }

    private static void ensureAssistant(ChatState state, int step) {
        if (state.currentAssistant >= 0
                && state.currentAssistant < state.messages.size()) {
            return;
        }
        Message message = Message.assistant("");
        message.step = step;
        state.messages.add(message);
        state.currentAssistant = state.messages.size() - 1;
    }

    private static void applyUsage(ChatState state, ChatEvent event) {
        state.inputTokens = event.input;
        state.outputTokens = event.output;
        state.cacheReadTokens = event.cacheRead;
        state.cacheWriteTokens = event.cacheWrite;
        state.cacheRate = event.cacheValid ? event.cacheRate : 0;
        state.cacheValid = event.cacheValid;
        if (event.contextWindow > 0) {
            state.contextWindow = event.contextWindow;
        }
        state.tokensPerSecond = event.generationMs > 0 && event.output > 0
                ? event.output * 1000.0 / event.generationMs : 0;
        for (int i = 0;
             i < state.categoryTokens.length && i < event.categories.length;
             i++) {
            state.categoryTokens[i] = event.categories[i];
        }

        Message.Usage usage = new Message.Usage();
        usage.input = event.input;
        usage.output = event.output;
        usage.cacheRead = event.cacheRead;
        usage.cacheWrite = event.cacheWrite;
        usage.cacheRate = event.cacheRate;
        usage.cacheValid = event.cacheValid;
        usage.estimated = event.estimated;
        usage.firstTokenMs = event.firstTokenMs;
        usage.generationMs = event.generationMs;
        usage.totalMs = event.totalMs;
        usage.valid = true;
        System.arraycopy(event.categories, 0, usage.categories, 0,
                Math.min(event.categories.length, usage.categories.length));

        int index = state.lastAssistantOrToolIndex();
        if (index >= 0) {
            state.messages.get(index).usage = usage;
        }
    }

    private static void applyStepDuration(ChatState state, int step,
                                          long durationMs) {
        if (durationMs <= 0) {
            return;
        }
        int lower = state.turnStartIndex >= 0 ? state.turnStartIndex : 0;
        int reasoning = -1;
        int assistant = -1;
        for (int i = lower; i < state.messages.size(); i++) {
            Message message = state.messages.get(i);
            if (message.step != step) {
                continue;
            }
            if (message.role == Message.REASONING && reasoning < 0) {
                reasoning = i;
            } else if (message.role == Message.ASSISTANT && assistant < 0) {
                assistant = i;
            }
        }
        int target = reasoning >= 0 ? reasoning : assistant;
        if (target >= 0) {
            state.messages.get(target).durationMs = durationMs;
        }
    }
}
