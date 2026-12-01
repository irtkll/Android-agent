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

    private static final class 差异行 {
        char 类型;
        int 内容起点;
        String 内容;
    }

    private static int 公共前缀(String 左, String 右) {
        int 上限 = Math.min(左.length(), 右.length());
        int 位置 = 0;
        while (位置 < 上限 && 左.charAt(位置) == 右.charAt(位置)) {
            位置++;
        }
        if (位置 > 0 && 位置 < 左.length() &&
                Character.isLowSurrogate(左.charAt(位置))) {
            位置--;
        }
        return 位置;
    }

    private static int 公共后缀(String 左, String 右) {
        int 上限 = Math.min(左.length(), 右.length());
        int 位置 = 0;
        while (位置 < 上限 &&
                左.charAt(左.length() - 1 - 位置) ==
                        右.charAt(右.length() - 1 - 位置)) {
            位置++;
        }
        if (位置 > 0 && 位置 < 左.length() &&
                Character.isHighSurrogate(左.charAt(左.length() - 位置))) {
            位置--;
        }
        return 位置;
    }

    private static void 计算行内高亮(差异行 旧行, 差异行 新行,
                                      List<int[]> 高亮) {
        int 前缀 = 公共前缀(旧行.内容, 新行.内容);
        int 后缀 = 公共后缀(旧行.内容, 新行.内容);
        int 最大 = Math.max(旧行.内容.length(), 新行.内容.length());
        if (最大 < 4 || 前缀 + 后缀 < 4 ||
                (前缀 + 后缀) * 2 < 最大) {
            return;
        }
        int 旧长 = 旧行.内容.length() - 前缀 - 后缀;
        int 新长 = 新行.内容.length() - 前缀 - 后缀;
        if (旧长 > 0) {
            高亮.add(new int[]{旧行.内容起点 + 前缀,
                    旧行.内容起点 + 前缀 + 旧长, 2});
        }
        if (新长 > 0) {
            高亮.add(new int[]{新行.内容起点 + 前缀,
                    新行.内容起点 + 前缀 + 新长, 1});
        }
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
        StringBuilder 正文 = new StringBuilder();
        for (FileChange 文件 : 变更) {
            正文.append(文件.path).append("  +").append(文件.added)
                    .append(" -").append(文件.removed);
            if (文件.已还原) {
                正文.append("  净变化 0（本轮内已还原）");
            }
            正文.append('\n');
            if (!文件.diff.isEmpty()) {
                if (文件.已还原) {
                    正文.append("本轮内修改记录：\n");
                }
                Message 差异 = diff(文件.path, 文件.diff, false, false);
                int 起点 = 正文.length();
                正文.append(差异.content).append('\n');
                for (int[] 区间 : 差异.差异高亮) {
                    if (区间.length >= 3) {
                        message.差异高亮.add(new int[]{
                                起点 + 区间[0], 起点 + 区间[1], 区间[2]});
                    }
                }
            }
        }
        message.content = 正文.toString();
        return message;
    }

    public static Message diff(String path, String diff, boolean created,
                               boolean deleted) {
        Message message = new Message(DIFF);
        String 动作 = deleted ? "删除" : (created ? "创建" : "修改");
        int 增加 = 0;
        int 删除 = 0;
        StringBuilder 显示 = new StringBuilder();
        List<差异行> 行列表 = new ArrayList<>();
        boolean 已进入 = false;
        int 块数 = 0;
        int 旧行号 = 0;
        int 新行号 = 0;
        java.util.regex.Pattern 块头 = java.util.regex.Pattern.compile(
                "@@ -(\\d+)(?:,\\d+)? \\+(\\d+)(?:,\\d+)? @@");
        String[] 行 = (diff == null ? "" : diff).split("\n", -1);
        for (String 当前 : 行) {
            if (当前.startsWith("+++ ")) {
                已进入 = true;
                continue;
            }
            if (!已进入 || 当前.startsWith("--- ")) {
                continue;
            }
            if (当前.startsWith("@@")) {
                if (块数++ > 0) {
                    显示.append("⋯\n");
                }
                java.util.regex.Matcher 匹配 = 块头.matcher(当前);
                if (匹配.find()) {
                    旧行号 = Integer.parseInt(匹配.group(1));
                    新行号 = Integer.parseInt(匹配.group(2));
                }
                continue;
            }
            char 类型;
            String 内容;
            if (当前.startsWith("+")) {
                类型 = '+';
                内容 = 当前.substring(1);
                增加++;
            } else if (当前.startsWith("-")) {
                类型 = '-';
                内容 = 当前.substring(1);
                删除++;
            } else if (当前.startsWith(" ")) {
                类型 = ' ';
                内容 = 当前.substring(1);
            } else {
                continue;
            }
            String 旧列 = 类型 == '+'
                    ? "    " : String.format(Locale.US, "%4d", 旧行号);
            String 新列 = 类型 == '-'
                    ? "    " : String.format(Locale.US, "%4d", 新行号);
            String 行前缀 = (类型 == ' ' ? "  " : 类型 + " ") +
                    旧列 + " " + 新列 + " │ ";
            int 显示起点 = 显示.length();
            显示.append(行前缀).append(内容).append('\n');
            差异行 记录 = new 差异行();
            记录.类型 = 类型;
            记录.内容 = 内容;
            记录.内容起点 = 显示起点 + 行前缀.length();
            行列表.add(记录);
            if (类型 != '+') {
                旧行号++;
            }
            if (类型 != '-') {
                新行号++;
            }
        }
        for (int 索引 = 0; 索引 < 行列表.size(); ) {
            if (行列表.get(索引).类型 != '-') {
                索引++;
                continue;
            }
            int 删除起 = 索引;
            while (索引 < 行列表.size() &&
                    行列表.get(索引).类型 == '-') {
                索引++;
            }
            int 删除数 = 索引 - 删除起;
            int 增加起 = 索引;
            while (索引 < 行列表.size() &&
                    行列表.get(索引).类型 == '+') {
                索引++;
            }
            int 增加数 = 索引 - 增加起;
            int 配对 = Math.min(删除数, 增加数);
            for (int 序号 = 0; 序号 < 配对; 序号++) {
                计算行内高亮(行列表.get(删除起 + 序号),
                        行列表.get(增加起 + 序号), message.差异高亮);
            }
        }
        message.title = "文件" + 动作 + " " +
                (path == null ? "" : path) +
                "  +" + 增加 + " -" + 删除;
        message.content = 显示.toString();
        return message;
    }
}
