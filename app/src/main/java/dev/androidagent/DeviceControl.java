package dev.androidagent;

/** 宿主 device 请求进入 Java 实现层的唯一入口。 */
public final class DeviceControl {
    private DeviceControl() {
    }

    public static String handle(String requestJson) {
        String virtual = VirtualScreen.handleIfVirtual(requestJson);
        if (virtual != null) {
            return virtual;
        }
        String output = AudioOutput.handleIfOutput(requestJson);
        if (output != null) {
            return output;
        }
        String system = SystemActions.handleIfSystem(requestJson);
        if (system != null) {
            return system;
        }
        return DeviceAccessibilityService.handleRequest(
                requestJson, DeviceAccessibilityService.getInstance());
    }
}
