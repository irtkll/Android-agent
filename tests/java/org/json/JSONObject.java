package org.json;

/** 测试用最小 org.json 桩：ChatReducer 测试不需要真实解析工具参数。 */
public class JSONObject {
    public JSONObject() {
    }

    public JSONObject(String text) {
    }

    public String optString(String key, String fallback) {
        return fallback;
    }
}
