# 插件侧/前端进程的 support 客户端库由通用插件宿主以 libc 模式预编译提供
# （third_party/plugin_host），这里不再重编宿主 support 源码。
# agent_support 自身只包含 Agent 专用 HTTP/SSE/路径沙箱。
if(ANDROID)
    set(AGENT_RELEASE_IPO OFF)
else()
    set(AGENT_RELEASE_IPO ON)
endif()
add_library(agent_support STATIC
    src/path_safety.c
    src/http.c
    src/sse.c
)

target_include_directories(agent_support PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_definitions(agent_support PUBLIC _GNU_SOURCE)
target_compile_options(agent_support PRIVATE
    -Wall -Wextra -Wno-unused-parameter -Wno-unused-function
)
target_link_libraries(agent_support PUBLIC
    plugin_host_support_client
    Threads::Threads
    mbedtls
    mbedx509
    mbedcrypto
)

set_target_properties(agent_support PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    INTERPROCEDURAL_OPTIMIZATION_RELEASE ${AGENT_RELEASE_IPO}
)
