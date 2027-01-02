# 测试只允许两种形态：
#   1. add_agent_unit_test：纯库/单模块测试，不链接宿主编排器，也不执行插件；
#   2. add_agent_process_test：链接宿主进程管理代码，插件只通过 .so 进程加载。
# 不再有 PLUGIN_HOST_INPROCESS_TEST / agent_plugins_static 的白盒插件执行路径。

function(add_agent_unit_test name source)
    add_executable(${name} ${source} ${ARGN})
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    target_include_directories(${name} PRIVATE
        ${PLUGIN_HOST_INCLUDE_DIRS}
        ${AGENT_ROOT}/core/include
        ${AGENT_ROOT}/core/src
        ${AGENT_ROOT}/support/include
        ${AGENT_ROOT}/support/src
        ${AGENT_ROOT}/plugins/builtin
        ${AGENT_ROOT}/third_party/yyjson/src
    )
    target_link_libraries(${name} PRIVATE
        agent_sdk agent_support plugin_host_sdk
        Threads::Threads ${CMAKE_DL_LIBS})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

function(add_agent_process_test name source)
    add_executable(${name} ${source})
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    target_include_directories(${name} PRIVATE
        ${AGENT_ROOT}/core/include
        ${AGENT_ROOT}/core/src
        ${AGENT_ROOT}/support/include
        ${AGENT_ROOT}/plugins/builtin
        ${AGENT_ROOT}/third_party/yyjson/src
    )
    target_link_libraries(${name} PRIVATE
        agent_config_service agent_sdk agent_support plugin_host_sdk
        plugin_host_testkit Threads::Threads ${CMAKE_DL_LIBS} yyjson)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        ENVIRONMENT "PLUGIN_HOST_RUNNER=${PLUGIN_HOST_DIR}/linux-x86_64/bin/plugin_host")
endfunction()

# 进程插件测试用 .so：崩溃插件、无元数据插件、设备控制协议插件。
add_library(agent_test_crash_plugin SHARED crash_plugin.c)
target_include_directories(agent_test_crash_plugin PRIVATE
    ${AGENT_ROOT}/core/include
    ${PLUGIN_HOST_INCLUDE_DIRS}
    ${AGENT_ROOT}/plugins/builtin
    ${AGENT_ROOT}/support/include)
target_link_libraries(agent_test_crash_plugin PRIVATE
    "-Wl,--whole-archive" agent_plugin_client "-Wl,--no-whole-archive"
    agent_plugin_sdk agent_sdk yyjson)
target_link_options(agent_test_crash_plugin PRIVATE -Wl,-Bsymbolic)
set_target_properties(agent_test_crash_plugin PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "agent_test_crash_plugin"
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)

add_library(agent_test_no_metadata_plugin SHARED no_metadata_plugin.c)
target_include_directories(agent_test_no_metadata_plugin PRIVATE
    ${AGENT_ROOT}/core/include
    ${PLUGIN_HOST_INCLUDE_DIRS})
target_link_options(agent_test_no_metadata_plugin PRIVATE -Wl,-Bsymbolic)
set_target_properties(agent_test_no_metadata_plugin PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "agent_test_no_metadata_plugin"
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)

add_library(agent_test_device_control_plugin SHARED device_control_plugin.c)
target_include_directories(agent_test_device_control_plugin PRIVATE
    ${AGENT_ROOT}/core/include
    ${PLUGIN_HOST_INCLUDE_DIRS}
    ${AGENT_ROOT}/plugins/builtin
    ${AGENT_ROOT}/support/include
    ${AGENT_ROOT}/third_party/yyjson/src)
target_link_libraries(agent_test_device_control_plugin PRIVATE
    "-Wl,--whole-archive" agent_plugin_client "-Wl,--no-whole-archive"
    agent_plugin_sdk agent_sdk yyjson)
target_link_options(agent_test_device_control_plugin PRIVATE -Wl,-Bsymbolic)
set_target_properties(agent_test_device_control_plugin PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "agent_test_device_control_plugin"
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)

add_library(agent_test_prompt_probe_plugin SHARED prompt_probe_plugin.c)
target_include_directories(agent_test_prompt_probe_plugin PRIVATE
    ${AGENT_ROOT}/core/include
    ${PLUGIN_HOST_INCLUDE_DIRS}
    ${AGENT_ROOT}/plugins/builtin
    ${AGENT_ROOT}/support/include
    ${AGENT_ROOT}/third_party/yyjson/src)
target_link_libraries(agent_test_prompt_probe_plugin PRIVATE
    "-Wl,--whole-archive" agent_plugin_client "-Wl,--no-whole-archive"
    agent_plugin_sdk agent_sdk yyjson)
target_link_options(agent_test_prompt_probe_plugin PRIVATE -Wl,-Bsymbolic)
set_target_properties(agent_test_prompt_probe_plugin PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "agent_test_prompt_probe_plugin"
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)

if(NOT ANDROID)
    add_library(agent_test_trace_observer_plugin SHARED
        trace_observer_plugin.c)
    target_include_directories(agent_test_trace_observer_plugin PRIVATE
        ${PLUGIN_HOST_INCLUDE_DIRS}
        ${AGENT_ROOT}/support/include)
    target_link_libraries(agent_test_trace_observer_plugin PRIVATE
        "-Wl,--whole-archive" agent_plugin_client "-Wl,--no-whole-archive"
        agent_plugin_sdk agent_sdk yyjson)
    target_link_options(agent_test_trace_observer_plugin PRIVATE -Wl,-Bsymbolic)
    set_target_properties(agent_test_trace_observer_plugin PROPERTIES
        PREFIX "lib"
        OUTPUT_NAME "trace_observer_plugin"
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden)

    add_library(agent_test_trace_producer_plugin SHARED
        trace_producer_plugin.c)
    target_include_directories(agent_test_trace_producer_plugin PRIVATE
        ${PLUGIN_HOST_INCLUDE_DIRS}
        ${AGENT_ROOT}/support/include)
    target_link_libraries(agent_test_trace_producer_plugin PRIVATE
        "-Wl,--whole-archive" agent_plugin_client "-Wl,--no-whole-archive"
        agent_plugin_sdk agent_sdk yyjson)
    target_link_options(agent_test_trace_producer_plugin PRIVATE -Wl,-Bsymbolic)
    set_target_properties(agent_test_trace_producer_plugin PROPERTIES
        PREFIX "lib"
        OUTPUT_NAME "trace_producer_plugin"
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden)

    if(TARGET plugin_host)
        add_test(NAME agent_test_trace_producer
            COMMAND plugin_host
                --plugin $<TARGET_FILE:agent_test_trace_observer_plugin>
                --plugin $<TARGET_FILE:agent_test_trace_producer_plugin>
                --run-seconds 1)
        set_tests_properties(agent_test_trace_producer PROPERTIES
            TIMEOUT 10
            PASS_REGULAR_EXPRESSION "trace-observer-producer")
        add_test(NAME agent_test_trace_host
            COMMAND plugin_host
                --plugin $<TARGET_FILE:agent_test_trace_observer_plugin>
                --plugin $<TARGET_FILE:agent_test_trace_producer_plugin>
                --run-seconds 1)
        set_tests_properties(agent_test_trace_host PROPERTIES
            TIMEOUT 10
            PASS_REGULAR_EXPRESSION "trace-observer-host")
        add_test(NAME agent_test_trace_no_observer
            COMMAND plugin_host
                --plugin $<TARGET_FILE:agent_test_trace_producer_plugin>
                --run-seconds 1)
        set_tests_properties(agent_test_trace_no_observer PROPERTIES
            TIMEOUT 10
            FAIL_REGULAR_EXPRESSION "trace-observer")
    endif()
endif()

# 进程插件集成测试：宿主只启动 runner，插件代码不在测试进程里。
add_agent_process_test(agent_test_process_plugin test_process_plugin.c)
target_include_directories(agent_test_process_plugin PRIVATE
    ${AGENT_ROOT}/core/include
    ${AGENT_ROOT}/plugins/builtin)
target_compile_definitions(agent_test_process_plugin PRIVATE
    AGENT_TEST_CORE_PLUGIN="$<TARGET_FILE:agent_plugin_core>"
    AGENT_TEST_TIME_PLUGIN="$<TARGET_FILE:agent_plugin_tools_time>"
    AGENT_TEST_FS_PLUGIN="$<TARGET_FILE:agent_plugin_tools_fs>"
    AGENT_TEST_CRASH_PLUGIN="$<TARGET_FILE:agent_test_crash_plugin>"
    AGENT_TEST_JOBS_PLUGIN="$<TARGET_FILE:agent_plugin_jobs>")
add_dependencies(agent_test_process_plugin
    agent_plugin_core agent_plugin_tools_time agent_plugin_tools_fs
    agent_test_crash_plugin agent_plugin_jobs)
set_tests_properties(agent_test_process_plugin PROPERTIES TIMEOUT 30)

add_agent_process_test(agent_test_jobs_regression test_jobs_regression.c)
target_include_directories(agent_test_jobs_regression PRIVATE
    ${AGENT_ROOT}/core/include
    ${AGENT_ROOT}/plugins/builtin)
target_compile_definitions(agent_test_jobs_regression PRIVATE
    AGENT_TEST_CORE_PLUGIN="$<TARGET_FILE:agent_plugin_core>"
    AGENT_TEST_JOBS_PLUGIN="$<TARGET_FILE:agent_plugin_jobs>")
add_dependencies(agent_test_jobs_regression
    agent_plugin_core agent_plugin_jobs)
set_tests_properties(agent_test_jobs_regression PROPERTIES TIMEOUT 30)

add_agent_process_test(agent_test_device test_device.c)
target_include_directories(agent_test_device PRIVATE
    ${AGENT_ROOT}/core/include
    ${AGENT_ROOT}/plugins/builtin)
target_compile_definitions(agent_test_device PRIVATE
    AGENT_TEST_CORE_PLUGIN="$<TARGET_FILE:agent_plugin_core>"
    AGENT_TEST_DEVICE_PLUGIN="$<TARGET_FILE:agent_plugin_tools_device>"
    AGENT_TEST_DEVICE_CONTROL_PLUGIN="$<TARGET_FILE:agent_test_device_control_plugin>"
    AGENT_TEST_UIAUTO_JAR="${AGENT_ROOT}/app/src/main/assets/aa-uiauto.jar"
    AGENT_TEST_HOST_RUNNER="$<TARGET_FILE:plugin_host>")
add_dependencies(agent_test_device
    agent_plugin_core agent_plugin_tools_device
    agent_test_device_control_plugin)
set_tests_properties(agent_test_device PROPERTIES TIMEOUT 120)
add_agent_process_test(agent_test_browser test_browser.c)
target_include_directories(agent_test_browser PRIVATE
    ${AGENT_ROOT}/core/include
    ${AGENT_ROOT}/plugins/builtin)
target_compile_definitions(agent_test_browser PRIVATE
    AGENT_TEST_CORE_PLUGIN="$<TARGET_FILE:agent_plugin_core>"
    AGENT_TEST_BROWSER_PLUGIN="$<TARGET_FILE:agent_plugin_tools_browser>"
    AGENT_TEST_FRONTEND_PLUGIN="$<TARGET_FILE:agent_test_device_control_plugin>")
add_dependencies(agent_test_browser
    agent_plugin_core agent_plugin_tools_browser
    agent_test_device_control_plugin)
set_tests_properties(agent_test_browser PROPERTIES TIMEOUT 30)

add_agent_process_test(agent_test_sense test_sense.c)
target_include_directories(agent_test_sense PRIVATE
    ${AGENT_ROOT}/core/include
    ${AGENT_ROOT}/plugins/builtin)
target_compile_definitions(agent_test_sense PRIVATE
    AGENT_TEST_CORE_PLUGIN="$<TARGET_FILE:agent_plugin_core>"
    AGENT_TEST_SENSE_PLUGIN="$<TARGET_FILE:agent_plugin_sense>"
    AGENT_TEST_ACCESS_PLUGIN="$<TARGET_FILE:agent_plugin_access>"
    AGENT_TEST_DEVICE_CONTROL_PLUGIN="$<TARGET_FILE:agent_test_device_control_plugin>"
    AGENT_TEST_PROMPT_PROBE_PLUGIN="$<TARGET_FILE:agent_test_prompt_probe_plugin>")
add_dependencies(agent_test_sense
    agent_plugin_core agent_plugin_sense agent_plugin_access
    agent_test_device_control_plugin agent_test_prompt_probe_plugin)
set_tests_properties(agent_test_sense PROPERTIES TIMEOUT 60)

add_agent_process_test(agent_test_team test_team.c)
target_include_directories(agent_test_team PRIVATE
    ${AGENT_ROOT}/core/include
    ${AGENT_ROOT}/plugins/builtin)
target_compile_definitions(agent_test_team PRIVATE
    AGENT_TEST_CORE_PLUGIN="$<TARGET_FILE:agent_plugin_core>"
    AGENT_TEST_TEAM_PLUGIN="$<TARGET_FILE:agent_plugin_team>"
    AGENT_TEST_PROMPT_PROBE_PLUGIN="$<TARGET_FILE:agent_test_prompt_probe_plugin>")
add_dependencies(agent_test_team agent_plugin_core agent_plugin_team
    agent_test_prompt_probe_plugin)
set_tests_properties(agent_test_team PROPERTIES TIMEOUT 30)

if(NOT ANDROID)
    add_test(NAME agent_test_kernel_boundary
        COMMAND ${AGENT_ROOT}/scripts/检查内核边界.sh)
    add_test(NAME agent_test_unique_host
        COMMAND ${AGENT_ROOT}/scripts/检查唯一宿主.sh)
    add_test(NAME agent_test_chat_reducer
        COMMAND ${AGENT_ROOT}/scripts/test-java.sh)
    if(TARGET agent_plugin_core)
        add_test(NAME agent_test_plugin_manifest
            COMMAND ${AGENT_ROOT}/scripts/检查插件清单.sh
                    ${CMAKE_BINARY_DIR}/agent.plugins.json)
        add_test(NAME agent_test_plugin_settings
            COMMAND python3 -I
                    ${AGENT_ROOT}/tests/检查插件设置.py)
    endif()
    if(TARGET plugin_host)
        add_test(NAME agent_test_plugin_abi_kernel
            COMMAND ${AGENT_ROOT}/scripts/检查插件ABI.sh
                    $<TARGET_FILE:plugin_host>)
    endif()
    if(TARGET plugin_host AND TARGET plugin_host_hello)
        add_test(NAME agent_test_kernel_host
            COMMAND plugin_host --plugin $<TARGET_FILE:plugin_host_hello>
                    --run-seconds 1)
        set_tests_properties(agent_test_kernel_host PROPERTIES
            TIMEOUT 10
            PASS_REGULAR_EXPRESSION "\\[hello\\] applied")
    endif()
    if(TARGET plugin_host AND TARGET agent_plugin_core)
        add_test(NAME agent_test_process_host
            COMMAND plugin_host
                --plugin $<TARGET_FILE:agent_plugin_core>
                --plugin $<TARGET_FILE:agent_plugin_tools_fs>
                --plugin $<TARGET_FILE:agent_plugin_tools_time>
                --plugin $<TARGET_FILE:agent_plugin_tools_ask_user>
                --plugin $<TARGET_FILE:agent_plugin_tools_shell>
                --plugin $<TARGET_FILE:agent_plugin_jobs>
                --plugin $<TARGET_FILE:agent_plugin_skills>
                --plugin $<TARGET_FILE:agent_plugin_mcp>
                --plugin $<TARGET_FILE:agent_plugin_observe>
                --run-seconds 1)
        set_tests_properties(agent_test_process_host PROPERTIES
            TIMEOUT 30
            PASS_REGULAR_EXPRESSION "loaded observe")
    endif()
endif()

# 纯库/单模块测试：不链接宿主编排器，不执行任何插件代码。
add_agent_unit_test(agent_test_util test_util.c)
add_agent_unit_test(agent_test_pkg test_pkg.c
    ${AGENT_ROOT}/plugins/builtin/pkg_net.c
    ${AGENT_ROOT}/plugins/builtin/runtime.c)
target_compile_definitions(agent_test_pkg PRIVATE AGENT_PKG_TEST)
target_link_libraries(agent_test_pkg PRIVATE z)
add_agent_unit_test(agent_test_config test_config_current.c)
# agent.react 完整回合 characterization test：假宿主上下文 + 假 provider/
# session/工具，固定文本、工具、用量和会话消息的当前行为。
add_agent_unit_test(agent_test_agent_turn test_agent_turn.c
    ${AGENT_ROOT}/plugins/builtin/agent_react.c)
target_link_libraries(agent_test_agent_turn PRIVATE
    agent_domain_impl agent_plugin_sdk yyjson)
add_agent_unit_test(agent_test_attachment test_attachment.c
    ${AGENT_ROOT}/plugins/builtin/attachment_data.c)
add_agent_unit_test(agent_test_diff test_diff.c
    ${AGENT_ROOT}/plugins/builtin/diff.c)
add_agent_unit_test(agent_test_sse test_sse.c)
add_agent_unit_test(agent_test_http test_http.c)
add_agent_unit_test(agent_test_https_live test_https_live.c)
add_agent_unit_test(agent_test_usage test_usage.c
    ${AGENT_ROOT}/plugins/builtin/context_usage.c
    ${AGENT_ROOT}/plugins/builtin/attachment_data.c)
add_agent_unit_test(agent_test_reasoning test_reasoning.c)
add_agent_unit_test(agent_test_adb_wireless test_adb_wireless.c
    ${AGENT_ROOT}/plugins/builtin/adb_client.c
    ${AGENT_ROOT}/plugins/builtin/adb_key.c
    ${AGENT_ROOT}/plugins/builtin/adb_pairing.c
    ${AGENT_ROOT}/plugins/builtin/adb_tls.c)
add_agent_unit_test(agent_test_remote_jobs test_remote_jobs.c
    test_plugin_stub.c)
target_include_directories(agent_test_remote_jobs PRIVATE
    ${AGENT_ROOT}/sdk/plugin_client)
target_link_libraries(agent_test_remote_jobs PRIVATE
    agent_remote_codec "-Wl,--start-group" agent_plugin_sdk
    agent_plugin_client "-Wl,--end-group")
add_agent_unit_test(agent_test_remote_config test_remote_config.c
    test_plugin_stub.c)
target_include_directories(agent_test_remote_config PRIVATE
    ${AGENT_ROOT}/sdk/plugin_client)
target_link_libraries(agent_test_remote_config PRIVATE
    agent_remote_codec "-Wl,--start-group" agent_plugin_sdk
    agent_plugin_client "-Wl,--end-group")
add_agent_unit_test(agent_test_openai test_openai.c
    ${AGENT_ROOT}/plugins/builtin/provider_openai.c
    test_plugin_stub.c)
target_link_libraries(agent_test_openai PRIVATE
    "-Wl,--start-group" agent_plugin_sdk agent_plugin_client
    "-Wl,--end-group")
add_agent_unit_test(agent_test_anthropic test_anthropic_mock.c
    ${AGENT_ROOT}/plugins/builtin/provider_anthropic.c
    test_plugin_stub.c)
target_link_libraries(agent_test_anthropic PRIVATE
    "-Wl,--start-group" agent_plugin_sdk agent_plugin_client
    "-Wl,--end-group")
add_agent_unit_test(agent_test_plugin_metadata test_plugin_metadata.c)
target_link_libraries(agent_test_plugin_metadata PRIVATE plugin_host_testkit)
target_compile_definitions(agent_test_plugin_metadata PRIVATE
    AGENT_TEST_METADATA_PLUGIN="$<TARGET_FILE:agent_plugin_tools_time>"
    AGENT_TEST_NO_METADATA_PLUGIN="$<TARGET_FILE:agent_test_no_metadata_plugin>")
add_dependencies(agent_test_plugin_metadata
    agent_plugin_tools_time agent_test_no_metadata_plugin)
add_agent_unit_test(agent_test_ui_diff test_ui_diff.c
    ${AGENT_ROOT}/ui/backend_sdl/ui_diff.c)
target_include_directories(agent_test_ui_diff PRIVATE
    ${AGENT_ROOT}/ui
    ${AGENT_ROOT}/ui/backend_sdl)

add_executable(agent_test_mcp_server test_mcp_server.c)
target_compile_options(agent_test_mcp_server PRIVATE -Wall -Wextra)
