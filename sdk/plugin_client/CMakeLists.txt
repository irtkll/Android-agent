# 进程插件 SDK：官方 plugin_host_sdk 适配层 + 接口编解码 + host API 客户端。
# 插件 .so 以 --whole-archive 链接 agent_plugin_client，使 host API 符号
# 由插件自己提供，不再依赖父宿主 dlopen 时导出内核符号。

add_library(agent_process_transport STATIC
    transport.c
)
target_include_directories(agent_process_transport PUBLIC
    ${AGENT_ROOT}/core/include
    ${AGENT_ROOT}/support/include
    ${PLUGIN_HOST_INCLUDE_DIRS}
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_options(agent_process_transport PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_process_transport PUBLIC
    agent_support
    plugin_host_sdk
)
set_target_properties(agent_process_transport PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
)

add_library(agent_remote_codec STATIC
    remote_codec.c
)
target_include_directories(agent_remote_codec PUBLIC
    ${AGENT_ROOT}/support/include
    ${PLUGIN_HOST_INCLUDE_DIRS}
    ${AGENT_ROOT}/core/include
    ${AGENT_ROOT}/third_party/yyjson/src
)
target_compile_options(agent_remote_codec PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_remote_codec PUBLIC
    agent_support
    agent_sdk
    yyjson
    Threads::Threads
)
set_target_properties(agent_remote_codec PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
)

add_library(agent_plugin_client STATIC
    process_client.c
)
target_include_directories(agent_plugin_client PUBLIC
    ${AGENT_ROOT}/support/include
    ${PLUGIN_HOST_INCLUDE_DIRS}
    ${AGENT_ROOT}/core/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_options(agent_plugin_client PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_plugin_client PUBLIC
    agent_process_transport
    agent_remote_codec
    agent_sdk
    yyjson
    Threads::Threads
)
set_target_properties(agent_plugin_client PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
)
