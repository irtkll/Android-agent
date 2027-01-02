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
set(PLUGIN_HOST_DIR "${AGENT_ROOT}/third_party/plugin_host"
    CACHE PATH "Prebuilt generic plugin host (SDK headers + binaries)")
set(PLUGIN_HOST_INCLUDE_DIRS "${PLUGIN_HOST_DIR}/include")
if(NOT EXISTS "${PLUGIN_HOST_INCLUDE_DIRS}/插件宿主/plugin_sdk.h")
    message(FATAL_ERROR
        "Prebuilt plugin host SDK not found at ${PLUGIN_HOST_DIR}")
endif()
if(NOT ANDROID_ABI)
    message(FATAL_ERROR "ANDROID_ABI is required")
endif()
set(PLUGIN_HOST_ANDROID_DIR "${PLUGIN_HOST_DIR}/android/${ANDROID_ABI}")
if(NOT EXISTS "${PLUGIN_HOST_ANDROID_DIR}/libplugin_host_sdk.a")
    message(FATAL_ERROR
        "Prebuilt plugin host for ${ANDROID_ABI} not found at ${PLUGIN_HOST_ANDROID_DIR}")
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

find_package(Threads REQUIRED)
include(${AGENT_ROOT}/cmake/ThirdParty.cmake)

# 通用插件宿主是闭源独立项目：只消费仓库内预编译的 Android 宿主可执行
# 文件、插件端 SDK 和 support 客户端静态库，不再编译宿主源码。
add_library(plugin_host_sdk STATIC IMPORTED GLOBAL)
set_target_properties(plugin_host_sdk PROPERTIES
    IMPORTED_LOCATION "${PLUGIN_HOST_ANDROID_DIR}/libplugin_host_sdk.a"
    INTERFACE_INCLUDE_DIRECTORIES "${PLUGIN_HOST_INCLUDE_DIRS}"
    INTERFACE_COMPILE_DEFINITIONS "_GNU_SOURCE")
add_library(plugin_host_support_client STATIC IMPORTED GLOBAL)
set_target_properties(plugin_host_support_client PROPERTIES
    IMPORTED_LOCATION "${PLUGIN_HOST_ANDROID_DIR}/libplugin_host_support_client.a"
    INTERFACE_INCLUDE_DIRECTORIES "${PLUGIN_HOST_INCLUDE_DIRS}"
    INTERFACE_COMPILE_DEFINITIONS "_GNU_SOURCE"
    INTERFACE_LINK_LIBRARIES "Threads::Threads")
# 预编译的 Android 宿主可执行文件：AGP 只收集由 CMake add_executable/
# add_library 生成的 native 产物，IMPORTED 库不会被收集进 APK。用一个
# 空桩库占住 agent_host_exec 目标名，链接完成后用仓库内预编译的
# libagent_host_exec.so 覆盖产物，随 APK 的 lib/<abi>/ 一起打包。
add_library(agent_host_exec SHARED host_exec_stub.c)
target_link_options(agent_host_exec PRIVATE -Wl,--gc-sections)
set_target_properties(agent_host_exec PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "agent_host_exec"
    POSITION_INDEPENDENT_CODE ON
)
add_custom_command(TARGET agent_host_exec POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy
            "${PLUGIN_HOST_ANDROID_DIR}/libagent_host_exec.so"
            "$<TARGET_FILE:agent_host_exec>"
    COMMENT "Installing prebuilt libagent_host_exec.so over stub target")

add_subdirectory(${AGENT_ROOT}/support ${CMAKE_BINARY_DIR}/agent-support)
add_subdirectory(${AGENT_ROOT}/core ${CMAKE_BINARY_DIR}/agent-core)
add_subdirectory(${AGENT_ROOT}/sdk ${CMAKE_BINARY_DIR}/agent-sdk)
add_subdirectory(${AGENT_ROOT}/plugins ${CMAKE_BINARY_DIR}/agent-plugins)

find_library(android-log log)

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
