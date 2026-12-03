package dev.androidagent;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

public final class Message {
    public static final int USER = 0;
    public static final int ASSISTANT = 1;
    public static final int REASONING = 2;
    public static final int TOOL = 3;
    public static final int TOOL_OUTPUT = 4;
    public static final int ERROR = 5;
    public static final int DIFF = 6;
    public static final int PROCESS = 7;
    public static final int FILE_SUMMARY = 8;

    public int role;
    public String content = "";
    public String title = "";
    public String details = "";
    /** DIFF 消息对应的文件路径；用于打开独立差异面板。 */
    public String path = "";
    /** DIFF 消息的原始 unified diff（含文件头），供差异面板按行解析。 */
    public String rawDiff = "";
    public boolean error;
    public boolean expanded;
    public boolean processHidden;
    public boolean 过程展开;
    public final List<Integer> 过程索引 = new ArrayList<>();
    public String turnError = "";
    public boolean canContinue;
    public boolean autoRetryable;
    public boolean hasTurnState;
    /** 该消息所属的 Agent 步骤；-1 表示未知（历史消息/用户消息）。 */
    public int step = -1;
    /** 单次工具调用耗时，单位毫秒；-1 表示未知。 */
    public long durationMs = -1;

    public static final class Attachment {
        public final String path;
        public final String mime;
        public final String name;

        public Attachment(String path, String mime, String name) {
            this.path = path;
            this.mime = mime;
            this.name = name == null || name.isEmpty()
                    ? (path == null ? "" : path.substring(
                            path.lastIndexOf('/') + 1))
                    : name;
        }
    }

    public final List<Attachment> attachments = new ArrayList<>();

    public static final class Usage {
        public long input;
        public long output;
        public long cacheRead;
        public long cacheWrite;
        public double cacheRate;
        public boolean cacheValid;
        public boolean estimated;
        public boolean valid;
        public long firstTokenMs;
        public long generationMs;
        public long totalMs;
        public final long[] categories = new long[7];
    }

    /** 该条助手消息所属 Provider 步骤的用量；历史恢复后用于显示该轮统计。 */
    public Usage usage;

    public static final class FileChange {
        public final String path;
        public final int added;
        public final int removed;
        public final String diff;
        public final boolean 已还原;

        public FileChange(String path, int added, int removed) {
            this(path, added, removed, "");
        }

        public FileChange(String path, int added, int removed, String diff) {
            this(path, added, removed, diff, false);
        }

        public FileChange(String path, int added, int removed, String diff,
                          boolean 已还原) {
            this.path = path;
            this.added = added;
            this.removed = removed;
            this.diff = diff == null ? "" : diff;
            this.已还原 = 已还原;
        }
    }
    /** int[] {显示文本起点, 显示文本终点, 1=新增/2=删除} */
    public final List<int[]> 差异高亮 = new ArrayList<>();

    /** FILE_SUMMARY 的结构化文件列表；渲染按需展开每个文件。 */
    public final List<FileChange> changes = new ArrayList<>();

    public Message(int role) {
        this.role = role;
    }

    public static Message user(String text) {
        return user(text, null);
    }

    public static Message user(String text, List<Attachment> 附件) {
        Message message = new Message(USER);
        message.content = text;
        if (附件 != null) {
            message.attachments.addAll(附件);
        }
        return message;
    }

    public static Message assistant(String text) {
        Message message = new Message(ASSISTANT);
        message.content = text;
        return message;
    }

    public static Message reasoning(String text) {
        Message message = new Message(REASONING);
        message.title = "思考";
        message.content = text;
        return message;
    }

    public static Message tool(String name, String args) {
        Message message = new Message(TOOL);
        String 工具 = name == null ? "工具" : name;
        String 摘要 = args == null ? "" : args;
        try {
            org.json.JSONObject 参数 = new org.json.JSONObject(摘要);
            if ("shell_run".equals(工具)) {
                工具 = "Shell 命令";
                String 命令 = 参数.optString("command", "");
                if (!命令.isEmpty()) 摘要 = "$ " + 命令;
            } else if ("fs_read".equals(工具)) {
                工具 = "读取文件";
                摘要 = 参数.optString("path", 摘要);
            } else if ("fs_write".equals(工具)) {
                工具 = "写入文件";
                摘要 = 参数.optString("path", 摘要);
            } else if ("fs_edit".equals(工具) ||
                    "fs_multi_edit".equals(工具)) {
                工具 = "编辑文件";
                摘要 = 参数.optString("path", 摘要);
            } else if ("fs_list".equals(工具)) {
                工具 = "列目录";
                摘要 = 参数.optString("path", 摘要);
            } else if ("fs_search".equals(工具)) {
                工具 = "搜索文件";
                摘要 = 参数.optString("pattern",
                        参数.optString("query", 摘要));
            } else if ("time_now".equals(工具)) {
                工具 = "当前时间";
            }
        } catch (Exception ignored) {
        }
        message.title = 工具;
        message.details = 摘要;
        return message;
    }

    public static Message toolOutput(String result, boolean error) {
        Message message = new Message(TOOL_OUTPUT);
        message.title = error ? "工具输出 · 错误" : "工具输出";
        message.content = result == null ? "" : result;
        message.error = error;
        return message;
    }

    public static Message error(String text) {
        Message message = new Message(ERROR);
        message.title = "错误";
        message.content = text == null ? "" : text;
        message.error = true;
        return message;
    }

    public static Message process(int 步数) {
        return process(步数, 0);
    }

    public static Message process(int 步数, long 耗时毫秒) {
        Message message = new Message(PROCESS);
        message.title = "工作过程 · " + 步数 + " 步";
        if (耗时毫秒 > 0) {
            message.title += String.format(Locale.US, " · %.1fs",
                    耗时毫秒 / 1000.0);
        }
        return message;
    }

    public static Message fileSummary(List<FileChange> 变更) {
        Message message = new Message(FILE_SUMMARY);
        message.expanded = true;
        message.title = "本轮修改 " + 变更.size() + " 个文件";
        message.changes.addAll(变更);
        /* 摘要卡片只展示文件行；每个文件的差异在独立面板里按行虚拟化渲染。
         * 这里不再预先解析所有 diff——大文件会把回合结束时的 UI 拖住。 */
        return message;
    }

    public static Message diff(String path, String diff, boolean created,
                               boolean deleted) {
        Message message = new Message(DIFF);
        message.path = path == null ? "" : path;
        String 原始 = diff == null ? "" : diff;
        message.rawDiff = 原始;
        String 动作 = deleted ? "删除" : (created ? "创建" : "修改");
        /* 只做一次行扫描统计 +/-；不构造格式化文本、不计算行内高亮。
         * 大文件差异在独立面板里按行虚拟化渲染。 */
        int 增加 = 0;
        int 删除 = 0;
        int 预览起点 = 0;
        boolean 找到块 = false;
        int 位置 = 0;
        while (位置 < 原始.length()) {
            int 换行 = 原始.indexOf('\n', 位置);
            int 结束 = 换行 < 0 ? 原始.length() : 换行;
            if (!找到块 && 原始.startsWith("@@", 位置)) {
                找到块 = true;
                预览起点 = 位置;
            }
            if (结束 > 位置) {
                char 首 = 原始.charAt(位置);
                if (首 == '+' && !原始.startsWith("+++", 位置)) {
                    增加++;
                } else if (首 == '-' && !原始.startsWith("---", 位置)) {
                    删除++;
                }
            }
            位置 = 结束 + 1;
        }
        StringBuilder 统计 = new StringBuilder();
        if (增加 > 0) {
            统计.append("  +").append(增加);
        }
        if (删除 > 0) {
            统计.append("  -").append(删除);
        }
        message.title = "文件" + 动作 + " " +
                (path == null ? "" : path) + 统计;
        message.content = 找到块 ? 原始.substring(预览起点) : 原始;
        return message;
    }
}
