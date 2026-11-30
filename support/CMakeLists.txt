# 插件侧/前端进程的 support 副本：宿主 support 默认走内核内存池，
# 插件进程不属于内核，必须用 libc，避免跨进程分配器误释放。
get_target_property(PLUGIN_HOST_SUPPORT_SOURCES
                    plugin_host_support SOURCES)
add_library(plugin_host_support_client STATIC
    ${PLUGIN_HOST_SUPPORT_SOURCES}
)
target_include_directories(plugin_host_support_client PUBLIC
    ${PLUGIN_HOST_INCLUDE_DIRS}
)
target_compile_definitions(plugin_host_support_client PUBLIC _GNU_SOURCE)
target_compile_definitions(plugin_host_support_client PRIVATE
    PLUGIN_HOST_TEST_CLIENT_LIBC
)
target_compile_options(plugin_host_support_client PRIVATE
    -Wall -Wextra -Wno-unused-parameter -Wno-unused-function
)
target_link_libraries(plugin_host_support_client PUBLIC Threads::Threads)
if(ANDROID)
    # API 28 bionic 不导出 __tls_get_addr；LTO 会把 _Thread_local 降级成
    # general-dynamic TLS 导致链接失败。Android 发布版关闭 LTO。
    set(AGENT_RELEASE_IPO OFF)
else()
    set(AGENT_RELEASE_IPO ON)
endif()
set_target_properties(plugin_host_support_client PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    INTERPROCEDURAL_OPTIMIZATION_RELEASE ${AGENT_RELEASE_IPO}
)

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
