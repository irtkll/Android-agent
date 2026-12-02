cmake_minimum_required(VERSION 3.24)

project(android_agent LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

set(CMAKE_C_FLAGS_DEBUG "-g -O1" CACHE STRING "" FORCE)
# API 28 的 bionic 不导出 __tls_get_addr；-flto 会让 _Thread_local 从
# emutls 降级成 general-dynamic TLS，链接直接失败。Android 发布版关闭
# LTO，用 -Oz 压缩体积。
set(CMAKE_C_FLAGS_RELEASE "-Oz -DNDEBUG -fomit-frame-pointer" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "-Oz -DNDEBUG -fomit-frame-pointer" CACHE STRING "" FORCE)
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    add_link_options(-Wl,--icf=safe)
endif()

# App JNI 与宿主 frontend 共享的协议/构建 ID。versionCode 变化时 root 模式
# 旧宿主会被拒绝 attach 并重启，避免加载上一版插件。
if(NOT DEFINED AGENT_BUILD_ID)
    set(AGENT_BUILD_ID "0" CACHE STRING
        "Build id shared by App JNI and host frontend")
endif()
add_compile_definitions(AGENT_BUILD_ID="${AGENT_BUILD_ID}")

set(AGENT_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(AGENT_HOST_ROOT "${AGENT_ROOT}/../通用插件宿主"
    CACHE PATH "Path to the generic plugin host project")
if(NOT EXISTS "${AGENT_HOST_ROOT}/CMakeLists.txt")
    message(FATAL_ERROR
        "Generic plugin host not found at ${AGENT_HOST_ROOT}; "
        "set -DAGENT_HOST_ROOT=<path>")
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

set(PLUGIN_HOST_BUILD_EXECUTABLE OFF CACHE BOOL "" FORCE)
set(PLUGIN_HOST_BUILD_TESTS OFF CACHE BOOL "" FORCE)

find_package(Threads REQUIRED)
include(${AGENT_ROOT}/cmake/ThirdParty.cmake)

add_subdirectory(${AGENT_HOST_ROOT} ${CMAKE_BINARY_DIR}/generic-plugin-host)
if(ANDROID AND TARGET plugin_host_support)
    # 宿主静态库默认在 Release 开 LTO；Android API 28 的 bionic 没有
    # __tls_get_addr，且 LTO 产出的 TLS 段只有 4 字节对齐，adbd/exec 会报
    # "TLS segment is underaligned"。Android 侧关闭该库的 LTO。
    set_target_properties(plugin_host_support PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION OFF
        INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)
endif()
add_subdirectory(${AGENT_ROOT}/support ${CMAKE_BINARY_DIR}/agent-support)
add_subdirectory(${AGENT_ROOT}/core ${CMAKE_BINARY_DIR}/agent-core)
add_subdirectory(${AGENT_ROOT}/sdk ${CMAKE_BINARY_DIR}/agent-sdk)
add_subdirectory(${AGENT_ROOT}/plugins ${CMAKE_BINARY_DIR}/agent-plugins)

find_library(android-log log)

# Android 宿主可执行文件：作为 APK 内的独立进程运行，加载外部插件。
# 产物按 native lib 命名（libagent_host_exec.so），由 JNI 侧 fork/exec。
add_executable(agent_host_exec
    ${PLUGIN_HOST_SOURCES}
    ${PLUGIN_HOST_CORE_SOURCES}
    ${PLUGIN_HOST_PLUGIN_SOURCES}
)
target_include_directories(agent_host_exec PRIVATE
    ${PLUGIN_HOST_INCLUDE_DIRS}
)
target_compile_options(agent_host_exec PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_host_exec PRIVATE
    plugin_host_support
    Threads::Threads
    ${CMAKE_DL_LIBS}
    ${android-log}
)
target_link_options(agent_host_exec PRIVATE
    "LINKER:-rpath,$ORIGIN"
    -Wl,--gc-sections)

set_target_properties(agent_host_exec PROPERTIES
    PREFIX "lib"
    SUFFIX ".so"
    OUTPUT_NAME "agent_host_exec"
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
)


# 工具链执行垫片：LD_PRELOAD 到 pkg 安装的命令进程，把 App 数据目录里的
# ELF 交给 linker64、脚本交给系统 sh，并让子进程继承同样的规则。
add_library(agent_execshim SHARED
    ${AGENT_ROOT}/platform/android/exec_shim.c
)
target_compile_options(agent_execshim PRIVATE
    -Wall -Wextra -Wno-unused-parameter -fno-stack-protector
)
target_link_libraries(agent_execshim PRIVATE
    ${CMAKE_DL_LIBS}
)
target_link_options(agent_execshim PRIVATE -Wl,--gc-sections)
set_target_properties(agent_execshim PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "agent_execshim"
    POSITION_INDEPENDENT_CODE ON
)

add_library(agentnative SHARED
    ${AGENT_ROOT}/platform/android/agent_jni.c
)
target_include_directories(agentnative PRIVATE
    ${AGENT_ROOT}/third_party/yyjson/src
)
target_link_libraries(agentnative PRIVATE
    plugin_host_support_client
    yyjson
    Threads::Threads
    ${CMAKE_DL_LIBS}
    ${android-log}
)
target_link_options(agentnative PRIVATE "LINKER:-rpath,$ORIGIN" -Wl,--gc-sections)
set_target_properties(agentnative PROPERTIES C_VISIBILITY_PRESET hidden)
