package dev.androidagent;

/** 宿主 device 请求进入 Java 无障碍服务的唯一入口。 */
public final class DeviceControl {
    private DeviceControl() {
    }

    public static String handle(String requestJson) {
        return DeviceAccessibilityService.handleRequest(
                requestJson, DeviceAccessibilityService.getInstance());
    }
}
