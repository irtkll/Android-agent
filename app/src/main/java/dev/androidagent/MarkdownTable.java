package dev.androidagent;

import java.util.ArrayList;
import java.util.List;

/** 把 Markdown 中的 GFM 表格切出来，交给 MarkdownBodyView 用制表符排成网格。
 *
 *  Markwon 的表格是 ReplacementSpan 直接画出来的，单元格文字不在 Spannable
 *  里，长按选中/复制拿不到内容；所以顶层表格独立切分，代码块里的竖线不会
 *  被误判。 */
public final class MarkdownTable {

    public static final int 左对齐 = 0;
    public static final int 居中 = 1;
    public static final int 右对齐 = 2;

    public static final class 表格块 {
        public final List<String> 表头 = new ArrayList<>();
        public final List<Integer> 对齐 = new ArrayList<>();
        public final List<List<String>> 数据行 = new ArrayList<>();
    }

    /** 消息被切成若干段：文本段和表格段交替出现。 */
    public static final class 段 {
        public final String 文本;
        public final 表格块 表格;

        private 段(String 文本, 表格块 表格) {
            this.文本 = 文本;
            this.表格 = 表格;
        }
    }

    private MarkdownTable() {
    }

    public static List<段> 切分(String markdown) {
        final List<段> 结果 = new ArrayList<>();
        if (markdown == null || markdown.isEmpty()) {
            return 结果;
        }
        final String[] 行 = markdown.split("\n", -1);
        final StringBuilder 普通 = new StringBuilder();
        boolean 在代码块 = false;
        for (int 序号 = 0; 序号 < 行.length; 序号++) {
            final String 修剪 = 行[序号].trim();
            if (是围栏(修剪)) {
                在代码块 = !在代码块;
                普通.append(行[序号]).append('\n');
                continue;
            }
            if (!在代码块 && 是表格头(行, 序号)) {
                刷新文本段(结果, 普通);
                序号 = 解析表格(行, 序号, 结果);
                continue;
            }
            普通.append(行[序号]).append('\n');
        }
        刷新文本段(结果, 普通);
        return 结果;
    }

    private static void 刷新文本段(List<段> 结果, StringBuilder 普通) {
        final String 文本 = 普通.toString();
        普通.setLength(0);
        if (!文本.trim().isEmpty()) {
            结果.add(new 段(文本, null));
        }
    }

    private static boolean 是围栏(String 修剪) {
        return 修剪.startsWith("```") || 修剪.startsWith("~~~");
    }

    private static boolean 是表格头(String[] 行, int 序号) {
        if (序号 + 1 >= 行.length || 行[序号].indexOf('|') < 0) {
            return false;
        }
        if (!是分隔行(行[序号 + 1])) {
            return false;
        }
        return 拆分单元格(行[序号]).size() ==
                拆分单元格(行[序号 + 1]).size();
    }

    private static boolean 是分隔行(String 行) {
        final List<String> 格 = 拆分单元格(行);
        if (格.isEmpty()) {
            return false;
        }
        boolean 有横线 = false;
        for (String 文本 : 格) {
            if (文本.isEmpty()) {
                return false;
            }
            for (int 位置 = 0; 位置 < 文本.length(); 位置++) {
                final char 字符 = 文本.charAt(位置);
                if (字符 != '-' && 字符 != ':') {
                    return false;
                }
                if (字符 == '-') {
                    有横线 = true;
                }
            }
        }
        return 有横线;
    }

    /** 解析从 起始 行开始的表格，返回表格最后一行的行号。 */
    private static int 解析表格(String[] 行, int 起始, List<段> 结果) {
        final List<String> 表头 = 拆分单元格(行[起始]);
        final List<String> 分隔 = 拆分单元格(行[起始 + 1]);
        final 表格块 表格 = new 表格块();
        for (int 列 = 0; 列 < 表头.size(); 列++) {
            表格.表头.add(表头.get(列));
            final String 格 = 分隔.get(列);
            if (格.startsWith(":") && 格.endsWith(":")) {
                表格.对齐.add(居中);
            } else if (格.endsWith(":")) {
                表格.对齐.add(右对齐);
            } else {
                表格.对齐.add(左对齐);
            }
        }
        int 序号 = 起始 + 2;
        while (序号 < 行.length) {
            final String 修剪 = 行[序号].trim();
            if (修剪.isEmpty() || 是围栏(修剪) ||
                    修剪.indexOf('|') < 0) {
                break;
            }
            final List<String> 格 = 拆分单元格(行[序号]);
            final List<String> 数据 = new ArrayList<>(表格.表头.size());
            for (int 列 = 0; 列 < 表格.表头.size(); 列++) {
                数据.add(列 < 格.size() ? 格.get(列) : "");
            }
            表格.数据行.add(数据);
            序号++;
        }
        结果.add(new 段(null, 表格));
        return 序号 - 1;
    }

    /** 按未转义的竖线拆分单元格，首尾竖线会被去掉。 */
    private static List<String> 拆分单元格(String 行) {
        String 文本 = 行.trim();
        if (文本.startsWith("|")) {
            文本 = 文本.substring(1);
        }
        if (文本.endsWith("|") && !文本.endsWith("\\|")) {
            文本 = 文本.substring(0, 文本.length() - 1);
        }
        final List<String> 结果 = new ArrayList<>();
        final StringBuilder 当前 = new StringBuilder();
        for (int 位置 = 0; 位置 < 文本.length(); 位置++) {
            final char 字符 = 文本.charAt(位置);
            if (字符 == '\\' && 位置 + 1 < 文本.length() &&
                    文本.charAt(位置 + 1) == '|') {
                当前.append('|');
                位置++;
            } else if (字符 == '|') {
                结果.add(当前.toString().trim());
                当前.setLength(0);
            } else {
                当前.append(字符);
            }
        }
        结果.add(当前.toString().trim());
        return 结果;
    }
}
