cmake_minimum_required(VERSION 3.24)

project(AndroidAgent LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(AGENT_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
set(AGENT_HOST_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../通用插件宿主"
    CACHE PATH "Path to the generic plugin host project")
if(NOT EXISTS "${AGENT_HOST_ROOT}/CMakeLists.txt")
    message(FATAL_ERROR
        "Generic plugin host not found at ${AGENT_HOST_ROOT}; "
        "set -DAGENT_HOST_ROOT=<path>")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(AGENT_BUILD_CLI "Build the portable command-line client" ON)
option(AGENT_BUILD_TESTS "Build unit tests" ON)
option(AGENT_BUILD_UI "Build the SDL3 desktop UI" OFF)
option(AGENT_BUILD_MOCK "Build the local mock provider server" ON)
option(AGENT_BUILD_BENCH "Build core benchmarks" ON)
option(AGENT_BUILD_KERNEL "Build the generic plugin host executable" ON)
option(AGENT_BUILD_IPC_PROTO "Build shared-memory/io_uring IPC prototype" OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

if(AGENT_BUILD_TESTS)
    enable_testing()
endif()

option(AGENT_BUILD_HOST_TESTS
    "Build the generic plugin host's own white-box kernel tests" OFF)
set(PLUGIN_HOST_BUILD_EXECUTABLE "${AGENT_BUILD_KERNEL}"
    CACHE BOOL "" FORCE)
# Agent 测试只测 Agent 的纯库/进程插件；宿主自己的内核白盒测试独立构建，
# 避免把 PLUGIN_HOST_INPROCESS_TEST 带进 Agent 测试。
set(PLUGIN_HOST_BUILD_TESTS "${AGENT_BUILD_HOST_TESTS}"
    CACHE BOOL "" FORCE)

find_package(Threads REQUIRED)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/ThirdParty.cmake)

add_subdirectory(${AGENT_HOST_ROOT} ${CMAKE_BINARY_DIR}/generic-plugin-host)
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

# 内核唯一编译目标 plugin_host 由 内核/CMakeLists.txt 定义。
# 宿主 main 不 include CLI/UI/插件；前端和能力都只能作为插件接入。

if(AGENT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
