cmake_minimum_required(VERSION 3.24)

project(AndroidAgent LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(AGENT_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
set(PLUGIN_HOST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/plugin_host"
    CACHE PATH "Prebuilt generic plugin host (SDK headers + binaries)")
set(PLUGIN_HOST_INCLUDE_DIRS "${PLUGIN_HOST_DIR}/include")
if(NOT EXISTS "${PLUGIN_HOST_INCLUDE_DIRS}/插件宿主/plugin_sdk.h")
    message(FATAL_ERROR
        "Prebuilt plugin host SDK not found at ${PLUGIN_HOST_DIR}")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(AGENT_BUILD_CLI "Build the portable command-line client" ON)
option(AGENT_BUILD_TESTS "Build unit tests" ON)
option(AGENT_BUILD_UI "Build the SDL3 desktop UI" OFF)
option(AGENT_BUILD_MOCK "Build the local mock provider server" ON)
option(AGENT_BUILD_BENCH "Build core benchmarks" ON)
option(AGENT_BUILD_IPC_PROTO "Build shared-memory/io_uring IPC prototype" OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

if(AGENT_BUILD_TESTS)
    enable_testing()
endif()

find_package(Threads REQUIRED)

# 通用插件宿主是闭源独立项目：本仓库只消费预编译 SDK 静态库、plugin_host
# 和测试用 testkit，不再 add_subdirectory 宿主源码。
if(ANDROID)
    message(FATAL_ERROR "AndroidAgent root CMake is desktop-only")
endif()
if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    message(FATAL_ERROR "Prebuilt plugin host currently ships linux-x86_64 only")
endif()
add_library(plugin_host_sdk STATIC IMPORTED GLOBAL)
set_target_properties(plugin_host_sdk PROPERTIES
    IMPORTED_LOCATION "${PLUGIN_HOST_DIR}/linux-x86_64/lib/libplugin_host_sdk.a"
    INTERFACE_INCLUDE_DIRECTORIES "${PLUGIN_HOST_INCLUDE_DIRS}"
    INTERFACE_COMPILE_DEFINITIONS "_GNU_SOURCE")
add_library(plugin_host_support_client STATIC IMPORTED GLOBAL)
set_target_properties(plugin_host_support_client PROPERTIES
    IMPORTED_LOCATION "${PLUGIN_HOST_DIR}/linux-x86_64/lib/libplugin_host_support_client.a"
    INTERFACE_INCLUDE_DIRECTORIES "${PLUGIN_HOST_INCLUDE_DIRS}"
    INTERFACE_COMPILE_DEFINITIONS "_GNU_SOURCE"
    INTERFACE_LINK_LIBRARIES "Threads::Threads")
add_library(plugin_host_testkit STATIC IMPORTED GLOBAL)
set_target_properties(plugin_host_testkit PROPERTIES
    IMPORTED_LOCATION "${PLUGIN_HOST_DIR}/linux-x86_64/lib/libplugin_host_testkit.a"
    INTERFACE_INCLUDE_DIRECTORIES "${PLUGIN_HOST_INCLUDE_DIRS}"
    INTERFACE_COMPILE_DEFINITIONS "_GNU_SOURCE;PLUGIN_HOST_TEST"
    INTERFACE_LINK_LIBRARIES "Threads::Threads;${CMAKE_DL_LIBS}")
add_executable(plugin_host IMPORTED GLOBAL)
set_target_properties(plugin_host PROPERTIES
    IMPORTED_LOCATION "${PLUGIN_HOST_DIR}/linux-x86_64/bin/plugin_host")

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/ThirdParty.cmake)

add_subdirectory(support)
add_subdirectory(core)
add_subdirectory(sdk)
add_subdirectory(plugins)

if(AGENT_BUILD_IPC_PROTO)
    add_subdirectory(bench/ipc)
endif()

if(AGENT_BUILD_MOCK AND NOT ANDROID)
    add_subdirectory(tools/mockserver)
endif()

if(AGENT_BUILD_BENCH AND NOT ANDROID)
    add_subdirectory(bench)
endif()

if(AGENT_BUILD_UI)
    set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/third_party/freetype
                     ${CMAKE_BINARY_DIR}/freetype
                     EXCLUDE_FROM_ALL)
    if(NOT TARGET Freetype::Freetype)
        add_library(Freetype::Freetype ALIAS freetype)
    endif()
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    set(SDL_X11 OFF CACHE BOOL "" FORCE)
    set(SDL_WAYLAND ON CACHE BOOL "" FORCE)
    set(SDL_WAYLAND_LIBDECOR ON CACHE BOOL "" FORCE)
    set(SDL_KMSDRM OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL
                     ${CMAKE_BINARY_DIR}/SDL
                     EXCLUDE_FROM_ALL)
    add_subdirectory(ui)
endif()

if(AGENT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
