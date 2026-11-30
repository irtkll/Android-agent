# Agent SDK：数据契约、消息/会话/Agent 句柄、agent.domain/agent.config
# 接口调用助手和纯配置函数。不包含域实现、配置服务或宿主实现。
add_library(agent_sdk STATIC
    src/message.c
    src/config.c
    src/agent_domain_api.c
    src/agent_handle.c
    src/provider.c
    src/reasoning.c
    src/session.c
    src/tools.c
)
target_include_directories(agent_sdk PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${PLUGIN_HOST_INCLUDE_DIRS}
)
target_include_directories(agent_sdk PRIVATE
    ${AGENT_ROOT}/third_party/yyjson/src
)
target_compile_definitions(agent_sdk PUBLIC _GNU_SOURCE)
target_compile_options(agent_sdk PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_sdk PUBLIC
    agent_support
    yyjson
    Threads::Threads
)
if(ANDROID)
    set(AGENT_RELEASE_IPO OFF)
else()
    set(AGENT_RELEASE_IPO ON)
endif()
set_target_properties(agent_sdk PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    INTERPROCEDURAL_OPTIMIZATION_RELEASE ${AGENT_RELEASE_IPO}
)

# Agent 域实现：只链接进 agent.domain 插件模块；能力插件不链接它。
add_library(agent_domain_impl STATIC
    src/agent_domain.c
)
target_include_directories(agent_domain_impl PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${PLUGIN_HOST_INCLUDE_DIRS}
)
target_compile_options(agent_domain_impl PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_domain_impl PUBLIC agent_sdk)
set_target_properties(agent_domain_impl PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    INTERPROCEDURAL_OPTIMIZATION_RELEASE ${AGENT_RELEASE_IPO}
)

# 进程配置服务：只链接进 agent.config 插件模块；能力插件不链接它。
add_library(agent_config_service STATIC
    src/config_service.c
)
target_include_directories(agent_config_service PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${PLUGIN_HOST_INCLUDE_DIRS}
)
target_compile_options(agent_config_service PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_config_service PUBLIC agent_sdk)
set_target_properties(agent_config_service PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    INTERPROCEDURAL_OPTIMIZATION_RELEASE ${AGENT_RELEASE_IPO}
)
