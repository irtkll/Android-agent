package dev.androidagent;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/** 思考档位协议解析。档位策略在 C 的 agent/reasoning.h；这里只做缓存和别名规范化。 */
public final class ThinkingLevel {
    public static final class 思考档位 {
        final String[] 标签;
        final String[] 值;
        final String 默认值;
        final Map<String, String> 别名;

        思考档位(String[] 标签, String[] 值, String 默认值,
                 Map<String, String> 别名) {
            this.标签 = 标签;
            this.值 = 值;
            this.默认值 = 默认值;
            this.别名 = 别名;
        }

        String 规范化(String 值) {
            if (值 == null || 值.isEmpty()) {
                return 默认值;
            }
            for (String 候选 : this.值) {
                if (候选.equals(值)) {
                    return 值;
                }
            }
            String 规范 = 别名.get(值);
            return 规范 != null ? 规范 : 默认值;
        }
    }

    private static final Map<String, 思考档位> 缓存 =
            new ConcurrentHashMap<>();

    private ThinkingLevel() {
    }

    private static 思考档位 默认档位() {
        Map<String, String> 别名 = new HashMap<>();
        别名.put("auto", "auto");
        别名.put("none", "auto");
        别名.put("off", "auto");
        别名.put("minimal", "low");
        别名.put("low", "low");
        别名.put("medium", "medium");
        别名.put("high", "high");
        别名.put("max", "high");
        别名.put("xhigh", "high");
        return new 思考档位(
                new String[]{"自动", "低", "中", "高"},
                new String[]{"auto", "low", "medium", "high"},
                "auto", 别名);
    }

    public static 思考档位 取思考档位(JSONObject 档案) {
        String 提供者 = 档案 == null ? "" :
                档案.optString("provider", "openai");
        String 模型 = 档案 == null ? "" : 档案.optString("model", "");
        String 地址 = 档案 == null ? "" : 档案.optString("base_url", "");
        String 键 = 提供者 + "\n" + 模型 + "\n" + 地址;
        思考档位 已缓存 = 缓存.get(键);
        if (已缓存 != null) {
            return 已缓存;
        }
        思考档位 结果 = 默认档位();
        String JSON = AgentBridge.nativeReasoningOptions(提供者, 模型, 地址);
        if (JSON != null) {
            try {
                JSONObject 根 = new JSONObject(JSON);
                JSONArray 选项 = 根.optJSONArray("options");
                if (选项 != null && 选项.length() > 0) {
                    String[] 标签 = new String[选项.length()];
                    String[] 值 = new String[选项.length()];
                    for (int 索引 = 0; 索引 < 选项.length(); 索引++) {
                        JSONObject 项 = 选项.optJSONObject(索引);
                        if (项 == null) {
                            throw new JSONException("bad option");
                        }
                        标签[索引] = 项.optString("label", "");
                        值[索引] = 项.optString("value", "");
                    }
                    Map<String, String> 别名 = new HashMap<>();
                    JSONObject 别名对象 = 根.optJSONObject("aliases");
                    if (别名对象 != null) {
                        java.util.Iterator<String> 键迭代 = 别名对象.keys();
                        while (键迭代.hasNext()) {
                            String 名 = 键迭代.next();
                            别名.put(名, 别名对象.optString(名));
                        }
                    }
                    结果 = new 思考档位(标签, 值,
                            根.optString("default", 值[0]), 别名);
                }
            } catch (JSONException ignored) {
            }
        }
        缓存.putIfAbsent(键, 结果);
        return 缓存.getOrDefault(键, 结果);
    }

    public static String 规范化思考值(思考档位 档位, String 值) {
        return 档位 == null ? "auto" : 档位.规范化(值);
    }
}
