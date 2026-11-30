package dev.androidagent;

/** 纯 JVM 的 ChatReducer 事件回放测试；不依赖 Android。 */
public final class ChatReducerTest {
    private ChatReducerTest() {
    }

    public static void main(String[] args) {
        textToolText();
        reasoningStepDuration();
        usageAttachesToMessage();
        errorAndDiff();
        System.out.println("ChatReducerTest: ok");
    }

    private static void textToolText() {
        ChatState state = new ChatState();
        apply(state, ChatEvent.turnStart(0));
        apply(state, ChatEvent.text(0, "a"));
        apply(state, ChatEvent.toolStart(0, "c1", "echo", "{}"));
        apply(state, ChatEvent.toolEnd(0, "c1", "hello", false, 12));
        apply(state, ChatEvent.turnStart(1));
        apply(state, ChatEvent.text(1, "b"));
        apply(state, ChatEvent.stepEnd(1, 50));
        apply(state, ChatEvent.done());

        check(state.messages.size() == 4, "text/tool/text 消息数");
        check(state.messages.get(0).role == Message.ASSISTANT, "assistant");
        check("a".equals(state.messages.get(0).content), "assistant 内容");
        check(state.messages.get(1).role == Message.TOOL, "tool");
        check(state.messages.get(2).role == Message.TOOL_OUTPUT, "tool output");
        check("hello".equals(state.messages.get(2).content), "tool 结果");
        check(state.messages.get(2).step == 0, "tool step");
        check(state.messages.get(3).role == Message.ASSISTANT, "第二段 assistant");
        check("b".equals(state.messages.get(3).content), "第二段内容");
        check(state.messages.get(3).durationMs == 50, "step 耗时");
        check(state.currentAssistant == 3, "currentAssistant");
        check(!state.running, "done 后 running=false");
    }

    private static void reasoningStepDuration() {
        ChatState state = new ChatState();
        apply(state, ChatEvent.turnStart(0));
        apply(state, ChatEvent.reasoning(0, "r"));
        apply(state, ChatEvent.text(0, "t"));
        apply(state, ChatEvent.stepEnd(0, 30));

        check(state.messages.size() == 2, "reasoning 消息数");
        check(state.messages.get(0).role == Message.REASONING, "reasoning");
        check("r".equals(state.messages.get(0).content), "reasoning 内容");
        check(state.messages.get(0).durationMs == 30, "reasoning 耗时");
        check(state.messages.get(1).role == Message.ASSISTANT, "assistant");
        check("t".equals(state.messages.get(1).content), "assistant 内容");
    }

    private static void usageAttachesToMessage() {
        ChatState state = new ChatState();
        apply(state, ChatEvent.turnStart(0));
        apply(state, ChatEvent.text(0, "x"));
        ChatEvent usage = ChatEvent.usage(0);
        usage.input = 64;
        usage.output = 8;
        usage.cacheRead = 16;
        usage.cacheWrite = 4;
        usage.cacheRate = 25;
        usage.cacheValid = true;
        usage.generationMs = 50;
        usage.contextWindow = 1000;
        usage.categories[0] = 1;
        apply(state, usage);

        check(state.inputTokens == 64, "input tokens");
        check(state.outputTokens == 8, "output tokens");
        check(state.cacheRate == 25, "cache rate");
        check(state.contextWindow == 1000, "context window");
        check(state.tokensPerSecond == 160.0, "tokens/s");
        Message message = state.messages.get(0);
        check(message.usage != null, "usage 挂到消息");
        check(message.usage.input == 64, "usage input");
        check(message.usage.categories[0] == 1, "usage categories");
    }

    private static void errorAndDiff() {
        ChatState state = new ChatState();
        apply(state, ChatEvent.turnStart(0));
        apply(state, ChatEvent.error("boom"));
        check(state.sawError, "sawError");
        check(state.messages.get(state.messages.size() - 1).role
                == Message.ERROR, "error 消息");

        apply(state, ChatEvent.fileDiff("a.txt", "-a\n+b\n", false, false));
        check(state.messages.get(state.messages.size() - 1).role
                == Message.DIFF, "diff 消息");

        apply(state, ChatEvent.turnStart(1));
        apply(state, ChatEvent.stepEnd(1, 0));
        check(!state.sawError, "新步骤清 sawError");
    }

    private static void apply(ChatState state, ChatEvent event) {
        ChatReducer.apply(state, event);
    }

    private static void check(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }
}
