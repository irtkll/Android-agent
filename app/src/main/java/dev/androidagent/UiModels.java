package dev.androidagent;

import android.graphics.Bitmap;

import java.util.List;

/** Activity 的纯 UI 数据模型；不持有 Activity/View 引用。 */
final class UiModels {
    private UiModels() {
    }

    static final class 停止后消息 {
        String text;
        String 附件JSON;
        boolean 有附件;
        List<Message.Attachment> 附件;
        int 用户索引 = -1;
    }

    static final class 附件 {
        final String 相对路径;
        final String 名称;
        final String MIME;
        final Bitmap 缩略图;

        附件(String 相对路径, String 名称, String MIME, Bitmap 缩略图) {
            this.相对路径 = 相对路径;
            this.名称 = 名称;
            this.MIME = MIME;
            this.缩略图 = 缩略图;
        }
    }

    static final class 项目会话组 {
        final String 路径;
        final String 名称;
        final List<历史项> 会话;

        项目会话组(String 路径, String 名称, List<历史项> 会话) {
            this.路径 = 路径;
            this.名称 = 名称;
            this.会话 = 会话;
        }
    }

    static final class 历史项 {
        final String id;
        final String kind;
        final String createdAt;
        final long files;
        final boolean session;
        final String sessionId;
        final long turns;
        final String fingerprint;
        final String title;
        final boolean current;

        历史项(String id, String kind, String createdAt, long files,
               boolean session, String sessionId, long turns,
               String fingerprint, String title,
               boolean current) {
            this.id = id;
            this.kind = kind;
            this.createdAt = createdAt;
            this.files = files;
            this.session = session;
            this.sessionId = sessionId == null ? "" : sessionId;
            this.turns = turns;
            this.fingerprint = fingerprint;
            this.title = title == null ? "" : title;
            this.current = current;
        }

        String 标题() {
            String 类型;
            if (current && title.isEmpty()) {
                return "当前会话";
            }
            if ("session".equals(kind)) {
                if (!title.isEmpty()) {
                    return 单行标题(title);
                }
                String 时间 = 显示时间(createdAt);
                return 时间.isEmpty() ? "历史对话" : "对话 · " + 时间;
            }
            if ("branch".equals(kind)) {
                类型 = "分支 " + id;
            } else if ("manual".equals(kind)) {
                类型 = "手动检查点 " + id;
            } else {
                类型 = "自动检查点";
            }
            String 时间 = 显示时间(createdAt);
            return 时间.isEmpty() ? 类型 : 类型 + " · " + 时间;
        }

        String 详情() {
            if ("session".equals(kind)) {
                return "自动保存的完整会话";
            }
            return files + " 个文件" +
                    (session ? " · 含会话" : " · 仅工作区");
        }

        @Override
        public String toString() {
            return 标题();
        }
    }

    static String 单行标题(String 文本) {
        String 结果 = 文本 == null ? "" : 文本
                .replace('\n', ' ').replace('\r', ' ').trim();
        if (结果.length() > 80) {
            结果 = 结果.substring(0, 79) + "…";
        }
        return 结果;
    }

    static String 显示时间(String iso) {
        if (iso == null || iso.length() < 19) {
            return iso == null ? "" : iso;
        }
        return iso.substring(5, 10).replace("-", "/") + " " +
                iso.substring(11, 19);
    }
}
