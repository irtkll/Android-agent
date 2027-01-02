# plugin_host 预编译产物

通用插件宿主是独立闭源项目；AndroidAgent 不包含它的源码，只消费这里的
预编译产物。ABI 版本见 `include/插件宿主/abi.h`（`AG_PLUGIN_ABI_VERSION`）。

## 目录

- `include/插件宿主/`：插件端公开头文件（SDK 契约）。
- `linux-x86_64/lib/libplugin_host_sdk.a`：Linux 插件端 SDK。
- `linux-x86_64/lib/libplugin_host_support_client.a`：Linux libc 模式 support
  客户端静态库。
- `linux-x86_64/lib/libplugin_host_testkit.a`：宿主进程管理/调度/控制面
  预编译静态库（带 `PLUGIN_HOST_TEST` 白盒测试入口，供 `tests/` 进程插件
  集成测试链接）。
- `linux-x86_64/bin/plugin_host`：Linux 桌面宿主可执行文件。
- `android/<abi>/libplugin_host_sdk.a`：Android 插件端 SDK。
- `android/<abi>/libplugin_host_support_client.a`：Android libc 模式 support
  客户端静态库。
- `android/<abi>/libagent_host_exec.so`：Android 宿主可执行文件，由 App
  `fork/exec` 运行；App 的 native 构建把它作为 `libagent_host_exec.so`
  打进 APK。

## 更新方式

宿主项目升级 ABI 后，需要重新构建 SDK、`plugin_host`、
`libplugin_host_testkit` 和 Android 的 `libagent_host_exec.so`（API 28，
x86_64/arm64-v8a），把产物和头文件覆盖到本目录。AndroidAgent 的 CMake
和脚本不读取宿主源码目录。
