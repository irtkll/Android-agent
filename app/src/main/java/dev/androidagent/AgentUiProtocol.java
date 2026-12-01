package dev.androidagent;

/** App 与宿主/Java UI 共享的保留字和模式标签。 */
final class AgentUiProtocol {
    private AgentUiProtocol() {
    }

    static final String[] MODE_LABELS = {
            "自主", "仅修改工作区", "完全访问", "计划", "确认"};
    static final String[] MODE_VALUES = {
            "auto", "workspace", "full", "plan", "confirm"};
    static final String 继续文本 =
            "继续上一条回复，从断开处继续，不要重复已输出的内容。";
    static final String 截图标记 = "\u0001AGENT_SCREENSHOT";
    static final String 音频标记 = "\u0001AGENT_AUDIO";
    /** 后端保留字：不追加用户消息，直接把上一条未完成 assistant 续写。 */
    static final String 继续标记 = "\u0001AGENT_CONTINUE";
}
