/* 占位翻译单元：agent_host_exec 的真实产物是仓库内预编译的宿主可执行
 * 文件（third_party/plugin_host/android/<abi>/libagent_host_exec.so），
 * CMake 链接完成后由 POST_BUILD 覆盖。这里只需要让 AGP 收集到该 native
 * 目标名，不会运行桩代码。 */
int agent_host_exec_stub_placeholder(void)
{
    return 0;
}
