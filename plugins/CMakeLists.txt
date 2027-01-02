# 能力插件：每个目标一个独立 .so，导出一个 ag_plugin_descriptor。
# 宿主只加载这些模块，不链接它们；插件内部实现多少能力与宿主无关。

# 插件 SDK：插件/UI 共享的纯辅助实现（线程运行时、token 估算、diff、Base64）。
add_library(agent_plugin_sdk STATIC
    builtin/runtime.c
    builtin/context_usage.c
    builtin/attachment_data.c
    builtin/diff.c
)
target_include_directories(agent_plugin_sdk PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/builtin
    ${AGENT_ROOT}/core/include
    ${PLUGIN_HOST_INCLUDE_DIRS}
    ${AGENT_ROOT}/support/include
    ${AGENT_ROOT}/third_party/yyjson/src
)
target_compile_options(agent_plugin_sdk PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_plugin_sdk PUBLIC
    agent_sdk agent_support yyjson Threads::Threads
)
if(ANDROID)
    set(AGENT_RELEASE_IPO OFF)
else()
    set(AGENT_RELEASE_IPO ON)
endif()
set_target_properties(agent_plugin_sdk PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    INTERPROCEDURAL_OPTIMIZATION_RELEASE ${AGENT_RELEASE_IPO}
)

function(join_metadata_list output)
    set(value "")
    foreach(item IN LISTS ARGN)
        if(value STREQUAL "")
            set(value "${item}")
        else()
            string(APPEND value "\\n${item}")
        endif()
    endforeach()
    set(${output} "${value}" PARENT_SCOPE)
endfunction()

function(add_agent_plugin target_name source_file descriptor_var plugin_id)
    set(options)
    set(oneValueArgs NAME VERSION DESCRIPTION)
    set(multiValueArgs DEPS OPTIONAL_DEPS PROVIDES REPLACES)
    cmake_parse_arguments(PLUGIN "${options}" "${oneValueArgs}"
        "${multiValueArgs}" ${ARGN})
    if(NOT PLUGIN_NAME)
        set(PLUGIN_NAME "${plugin_id}")
    endif()
    if(NOT PLUGIN_VERSION)
        set(PLUGIN_VERSION "1.0.0")
    endif()
    if(NOT PLUGIN_DESCRIPTION)
        set(PLUGIN_DESCRIPTION "")
    endif()
    join_metadata_list(meta_deps ${PLUGIN_DEPS})
    join_metadata_list(meta_optional ${PLUGIN_OPTIONAL_DEPS})
    join_metadata_list(meta_provides ${PLUGIN_PROVIDES})
    join_metadata_list(meta_replaces ${PLUGIN_REPLACES})
    set(descriptor_file
        ${CMAKE_CURRENT_BINARY_DIR}/${target_name}_descriptor.c)
    file(WRITE ${descriptor_file}
        "#include \"agent/plugin.h\"\n#include \"插件宿主/plugin_metadata.h\"\nextern const ag_plugin_v2 ${descriptor_var};\nconst ag_plugin_v2 *ag_plugin_descriptor(void) { return &${descriptor_var}; }\nAG_PLUGIN_METADATA_FULL(\"${plugin_id}\", \"${PLUGIN_NAME}\", \"${PLUGIN_VERSION}\", \"${PLUGIN_DESCRIPTION}\", \"${meta_deps}\", \"${meta_optional}\", \"${meta_provides}\", \"${meta_replaces}\")\n")
    add_library(${target_name} SHARED ${source_file}
        ${PLUGIN_UNPARSED_ARGUMENTS} ${descriptor_file})
    target_include_directories(${target_name} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/builtin
        ${AGENT_ROOT}/core/include
        ${PLUGIN_HOST_INCLUDE_DIRS}
        ${AGENT_ROOT}/support/include
        ${AGENT_ROOT}/third_party/yyjson/src
    )
    target_compile_options(${target_name} PRIVATE
        -Wall -Wextra -Wno-unused-parameter
    )
    target_link_libraries(${target_name} PRIVATE
        agent_plugin_sdk agent_support yyjson Threads::Threads
        ${CMAKE_DL_LIBS}
    )
    target_link_options(${target_name} PRIVATE
        -Wl,--undefined=ag_plugin_metadata
        -Wl,--exclude-libs,libyyjson.a
        -Wl,--exclude-libs,libmbedtls.a
        -Wl,--exclude-libs,libmbedx509.a
        -Wl,--exclude-libs,libmbedcrypto.a
        -Wl,--exclude-libs,libeverest.a
        -Wl,--exclude-libs,libp256m.a)
    if(ANDROID)
        target_link_options(${target_name} PRIVATE
            "LINKER:-rpath,$ORIGIN"
            -Wl,--unresolved-symbols=ignore-all)
    endif()
    set_target_properties(${target_name} PROPERTIES
        PREFIX "lib"
        OUTPUT_NAME "${target_name}"
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden
    )
endfunction()

# agent.core：一个聚合 .so / 一个子进程。内部组合所有 Agent 组件；
# 它不链接 plugin_client，而是自带上下文 shim 和通用传输服务端。
set(AGENT_CORE_PLUGIN_SOURCES
    builtin/agent_config.c
    builtin/agent_domain_plugin.c
    builtin/workspace.c
    builtin/prompt_default.c
    builtin/session_memory.c
    builtin/session_file.c
    builtin/context_recall.c
    builtin/provider_openai.c
    builtin/provider_anthropic.c
    builtin/agent_react.c
    builtin/command_core.c
    builtin/checkpoint.c
    builtin/session_runtime.c
)
set(AGENT_CORE_DESCRIPTOR ${CMAKE_CURRENT_BINARY_DIR}/agent_plugin_core_descriptor.c)
join_metadata_list(core_optional
    mcp agent.team runtime-tools jobs skills user-input)
join_metadata_list(core_provides
    agent.config agent.domain workspace prompt.default session.memory
    session.jsonl session.runtime provider.openai provider.anthropic
    agent.react command.core checkpoints context.recall)
file(WRITE ${AGENT_CORE_DESCRIPTOR}
    "#include \"agent/plugin.h\"\n#include \"插件宿主/plugin_metadata.h\"\nextern const ag_plugin_v2 ag_plugin_agent_core;\nconst ag_plugin_v2 *ag_plugin_descriptor(void) { return &ag_plugin_agent_core; }\nAG_PLUGIN_METADATA_FULL(\"agent.core\", \"Agent core\", \"1.0.0\", \"Aggregate Agent domain: config, workspace, prompts, sessions, providers, loop, commands, checkpoints.\", \"\", \"${core_optional}\", \"${core_provides}\", \"\")\n")
add_library(agent_plugin_core SHARED
    builtin/agent_core.c
    ${AGENT_CORE_PLUGIN_SOURCES}
    ${AGENT_ROOT}/core/src/agent_domain.c
    ${AGENT_ROOT}/core/src/config_service.c
    ${AGENT_CORE_DESCRIPTOR}
)
target_include_directories(agent_plugin_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/builtin
    ${AGENT_ROOT}/core/include
    ${AGENT_ROOT}/core/src
    ${PLUGIN_HOST_INCLUDE_DIRS}
    ${AGENT_ROOT}/support/include
    ${AGENT_ROOT}/sdk/plugin_client
    ${AGENT_ROOT}/third_party/yyjson/src
)
target_compile_options(agent_plugin_core PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_plugin_core PRIVATE
    agent_domain_impl
    agent_config_service
    agent_remote_codec
    agent_process_transport
    agent_sdk
    agent_plugin_sdk
    agent_support
    yyjson
    Threads::Threads
    ${CMAKE_DL_LIBS}
)
target_link_options(agent_plugin_core PRIVATE
    -Wl,--undefined=ag_plugin_metadata
    -Wl,--exclude-libs,libyyjson.a
    -Wl,--exclude-libs,libmbedtls.a
    -Wl,--exclude-libs,libmbedx509.a
    -Wl,--exclude-libs,libmbedcrypto.a
    -Wl,--exclude-libs,libeverest.a
    -Wl,--exclude-libs,libp256m.a)
if(ANDROID)
    target_link_options(agent_plugin_core PRIVATE "LINKER:-rpath,$ORIGIN")
endif()
set_target_properties(agent_plugin_core PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "agent_plugin_core"
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
)

add_agent_plugin(agent_plugin_tools_fs builtin/fs.c ag_plugin_fs "tools.fs"
    NAME "File tools"
    DESCRIPTION "Read, write, and search workspace files."
    DEPS workspace agent.domain agent.config)
add_agent_plugin(agent_plugin_tools_time builtin/time.c ag_plugin_time "tools.time"
    NAME "Time tools"
    DESCRIPTION "Current time and timezone tools."
    DEPS agent.domain agent.config)
add_agent_plugin(agent_plugin_tools_ask_user builtin/ask_user.c ag_plugin_ask_user "tools.ask_user"
    NAME "Ask user tool"
    DESCRIPTION "Ask the user a question."
    DEPS agent.domain agent.config
    OPTIONAL_DEPS frontend.android frontend.desktop)
add_agent_plugin(agent_plugin_tools_shell builtin/shell.c ag_plugin_shell "tools.shell"
    NAME "Shell tool"
    DESCRIPTION "Run shell commands in the workspace."
    DEPS workspace agent.domain agent.config
    OPTIONAL_DEPS jobs session.runtime)
add_agent_plugin(agent_plugin_tools_device builtin/device.c ag_plugin_device "tools.device"
    NAME "Device control tools"
    DESCRIPTION "Android device control, UI, ADB, and raw input."
    builtin/adb_client.c builtin/adb_key.c builtin/adb_tls.c builtin/adb_pairing.c
    DEPS workspace agent.domain agent.config
    OPTIONAL_DEPS frontend.android)
add_agent_plugin(agent_plugin_tools_browser builtin/browser.c ag_plugin_browser "tools.browser"
    NAME "Browser control"
    DESCRIPTION "DOM-level control of the Android system WebView."
    DEPS agent.domain agent.config
    OPTIONAL_DEPS frontend.android)
add_agent_plugin(agent_plugin_tools_pkg builtin/pkg.c ag_plugin_pkg "tools.pkg"
    NAME "Package manager"
    DESCRIPTION "On-demand toolchain downloads, SHA-256 verification, and yay-style pkg commands."
    builtin/pkg_net.c
    DEPS workspace agent.domain agent.config)
# Lanzou 分享页和 API 会返回 gzip HTML/JSON；NDK sysroot 与桌面都有 libz。
target_link_libraries(agent_plugin_tools_pkg PRIVATE z)

# ADB UiAutomation 助手的最后一条部署兜底：run-as 和外部私有目录都不可读
# 时，用内嵌 base64 通过 shell 写 /data/local/tmp。头文件由构建生成，
# 不进入源码树，JAR 更新时会自动重建。
set(AGENT_UIAUTO_JAR ${AGENT_ROOT}/app/src/main/assets/aa-uiauto.jar)
if(EXISTS ${AGENT_UIAUTO_JAR})
    set(AGENT_UIAUTO_HEADER
        ${CMAKE_CURRENT_BINARY_DIR}/uiauto_jar_data.h)
    add_custom_command(
        OUTPUT ${AGENT_UIAUTO_HEADER}
        COMMAND sh ${AGENT_ROOT}/scripts/gen-uiauto-data.sh
                ${AGENT_UIAUTO_JAR} ${AGENT_UIAUTO_HEADER}
        DEPENDS ${AGENT_UIAUTO_JAR}
                ${AGENT_ROOT}/scripts/gen-uiauto-data.sh
        COMMENT "Generating embedded uiauto helper fallback")
    target_sources(agent_plugin_tools_device PRIVATE
        ${AGENT_UIAUTO_HEADER})
    target_include_directories(agent_plugin_tools_device PRIVATE
        ${CMAKE_CURRENT_BINARY_DIR})
endif()
add_agent_plugin(agent_plugin_runtime_background builtin/background.c ag_plugin_background "runtime.background"
    NAME "Background runtime"
    DESCRIPTION "Keep the Android host running in the background."
    DEPS agent.domain workspace
    OPTIONAL_DEPS frontend.android tools.device)
add_agent_plugin(agent_plugin_jobs builtin/jobs.c ag_plugin_jobs "jobs"
    NAME "Background jobs"
    DESCRIPTION "Background shell jobs and output."
    DEPS agent.domain agent.config)
add_agent_plugin(agent_plugin_skills builtin/skills.c ag_plugin_skills "skills"
    NAME "Skills"
    DESCRIPTION "Workspace skills."
    DEPS workspace agent.domain agent.config)
add_agent_plugin(agent_plugin_mcp builtin/mcp.c ag_plugin_mcp "mcp"
    NAME "MCP servers"
    DESCRIPTION "MCP server tools."
    DEPS workspace agent.domain agent.config
    OPTIONAL_DEPS session.runtime)
add_agent_plugin(agent_plugin_team builtin/team.c ag_plugin_team "agent.team"
    NAME "Team"
    DESCRIPTION "Multi-agent team identities, messages, tasks, roles, and governance primitives."
    DEPS agent.domain workspace agent.config session.runtime)
add_agent_plugin(agent_plugin_observe builtin/observe.c ag_plugin_observe "observe"
    NAME "Observability"
    DESCRIPTION "Trace observer and workspace file events."
    DEPS workspace agent.domain agent.config
    OPTIONAL_DEPS session.runtime)
add_agent_plugin(agent_plugin_sense builtin/sense.c ag_plugin_sense "device.sense"
    NAME "Device sensing"
    DESCRIPTION "Touch, key, mouse, notification, window, and screen activity."
    DEPS agent.domain
    OPTIONAL_DEPS frontend.android tools.device device.access)
add_agent_plugin(agent_plugin_access builtin/access.c ag_plugin_access "device.access"
    NAME "Device permissions"
    DESCRIPTION "Unified device permission status and settings."
    DEPS agent.domain
    OPTIONAL_DEPS frontend.android tools.device)

# 插件侧 host API 由 SDK 提供；插件源码只依赖 host API，不复制 client 实现。
foreach(plugin_target
        agent_plugin_tools_fs agent_plugin_tools_time
        agent_plugin_tools_ask_user agent_plugin_tools_shell
        agent_plugin_tools_device agent_plugin_tools_pkg
        agent_plugin_tools_browser
        agent_plugin_runtime_background
        agent_plugin_jobs agent_plugin_skills agent_plugin_mcp agent_plugin_team
        agent_plugin_observe agent_plugin_sense agent_plugin_access)
    target_link_libraries(${plugin_target} PRIVATE
        "-Wl,--whole-archive" agent_plugin_client "-Wl,--no-whole-archive"
        agent_plugin_sdk agent_sdk yyjson)
    target_link_options(${plugin_target} PRIVATE -Wl,-Bsymbolic)
endforeach()

if(ANDROID)
    add_agent_plugin(agent_plugin_frontend_android
        ${AGENT_ROOT}/platform/android/frontend_android.c
        ag_plugin_frontend_android "frontend.android"
        ${AGENT_ROOT}/platform/android/frontend_ui_catalog.c
        ${AGENT_ROOT}/platform/android/frontend_jobs.c
        ${AGENT_ROOT}/platform/android/frontend_checkpoints.c
        ${AGENT_ROOT}/platform/android/frontend_runtime.c
        ${AGENT_ROOT}/platform/android/frontend_sessions.c
        ${AGENT_ROOT}/platform/android/frontend_config.c
        ${AGENT_ROOT}/platform/android/frontend_command.c
        ${AGENT_ROOT}/platform/android/frontend_plugins.c
        ${AGENT_ROOT}/platform/android/frontend_workspace.c
        ${AGENT_ROOT}/platform/android/frontend_protocol.c
        ${AGENT_ROOT}/platform/android/frontend_device.c
        ${AGENT_ROOT}/platform/android/frontend_browser.c
        ${AGENT_ROOT}/platform/android/frontend_dispatch.c
        NAME "Android frontend"
        DESCRIPTION "Android app IPC frontend."
        DEPS agent.config agent.domain workspace session.runtime
        OPTIONAL_DEPS jobs checkpoints
        PROVIDES host.android)
    target_link_libraries(agent_plugin_frontend_android PRIVATE
        "-Wl,--whole-archive" agent_plugin_client "-Wl,--no-whole-archive"
        agent_plugin_sdk agent_sdk yyjson)
    target_link_options(agent_plugin_frontend_android PRIVATE -Wl,-Bsymbolic)
else()
    add_agent_plugin(agent_plugin_frontend_desktop
        ${AGENT_ROOT}/platform/android/frontend_android.c
        ag_plugin_frontend_desktop "frontend.desktop"
        ${AGENT_ROOT}/platform/android/frontend_ui_catalog.c
        ${AGENT_ROOT}/platform/android/frontend_jobs.c
        ${AGENT_ROOT}/platform/android/frontend_checkpoints.c
        ${AGENT_ROOT}/platform/android/frontend_runtime.c
        ${AGENT_ROOT}/platform/android/frontend_sessions.c
        ${AGENT_ROOT}/platform/android/frontend_config.c
        ${AGENT_ROOT}/platform/android/frontend_command.c
        ${AGENT_ROOT}/platform/android/frontend_plugins.c
        ${AGENT_ROOT}/platform/android/frontend_workspace.c
        ${AGENT_ROOT}/platform/android/frontend_protocol.c
        ${AGENT_ROOT}/platform/android/frontend_device.c
        ${AGENT_ROOT}/platform/android/frontend_browser.c
        ${AGENT_ROOT}/platform/android/frontend_dispatch.c
        NAME "Desktop frontend"
        DESCRIPTION "Desktop host IPC frontend."
        DEPS agent.config agent.domain workspace session.runtime
        OPTIONAL_DEPS jobs checkpoints
        PROVIDES host.android)
    target_compile_definitions(agent_plugin_frontend_desktop PRIVATE
        AGENT_FRONTEND_ID="frontend.desktop"
        AGENT_FRONTEND_SYMBOL=ag_plugin_frontend_desktop
        AGENT_FRONTEND_NAME="Desktop frontend")
    target_link_libraries(agent_plugin_frontend_desktop PRIVATE
        "-Wl,--whole-archive" agent_plugin_client "-Wl,--no-whole-archive"
        agent_plugin_sdk agent_sdk yyjson)
    target_link_options(agent_plugin_frontend_desktop PRIVATE -Wl,-Bsymbolic)
endif()

if(NOT ANDROID)
    add_library(plugin_host_hello SHARED
        example/hello.c
    )
    target_include_directories(plugin_host_hello PRIVATE
        ${PLUGIN_HOST_INCLUDE_DIRS}
        ${AGENT_ROOT}/support/include
    )
    target_compile_options(plugin_host_hello PRIVATE
        -Wall -Wextra -Wno-unused-parameter
    )
    target_link_libraries(plugin_host_hello PRIVATE
        "-Wl,--whole-archive" agent_plugin_client "-Wl,--no-whole-archive"
        agent_plugin_sdk)
    target_link_options(plugin_host_hello PRIVATE
        -Wl,-Bsymbolic
        -Wl,--undefined=ag_plugin_metadata)
    set_target_properties(plugin_host_hello PROPERTIES
        PREFIX "lib"
        OUTPUT_NAME "plugin_host_hello"
        POSITION_INDEPENDENT_CODE ON
    )

    add_library(agent_plugin_echo SHARED
        example/echo.c
    )
    target_include_directories(agent_plugin_echo PRIVATE
        ${PLUGIN_HOST_INCLUDE_DIRS}
        ${AGENT_ROOT}/core/include
        ${AGENT_ROOT}/support/include
        ${AGENT_ROOT}/third_party/yyjson/src
    )
    target_compile_options(agent_plugin_echo PRIVATE
        -Wall -Wextra -Wno-unused-parameter
    )
    target_link_libraries(agent_plugin_echo PRIVATE
        "-Wl,--whole-archive" agent_plugin_client "-Wl,--no-whole-archive"
        agent_plugin_sdk yyjson)
    target_link_options(agent_plugin_echo PRIVATE -Wl,-Bsymbolic
        -Wl,--undefined=ag_plugin_metadata)
    set_target_properties(agent_plugin_echo PROPERTIES
        PREFIX "lib"
        OUTPUT_NAME "agent_plugin_echo"
        POSITION_INDEPENDENT_CODE ON
    )
endif()

# 桌面 manifest 必须跟随实际构建目录，不能写死 ../build/lib；否则
# build-release / 任意临时构建目录都会静默加载 build/ 下的旧插件。
if(NOT ANDROID)
    set(AGENT_PLUGIN_LIB_DIR "${CMAKE_BINARY_DIR}/lib")
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/agent.plugins.json.in
        ${CMAKE_BINARY_DIR}/agent.plugins.json
        @ONLY)
endif()
