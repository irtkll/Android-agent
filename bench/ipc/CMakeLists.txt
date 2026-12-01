cmake_minimum_required(VERSION 3.24)

# 既可以作为独立原型工程构建，也可以由顶层 AGENT_BUILD_IPC_PROTO=ON 引入。
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ipc_proto LANGUAGES C)
    set(CMAKE_C_STANDARD 23)
    set(CMAKE_C_STANDARD_REQUIRED ON)
    set(CMAKE_C_EXTENSIONS OFF)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)
find_library(URING_LIB uring)

add_executable(ipc_proto
    ipc_proto.c
    ipc_ring.c
    ipc_uring.c
)
target_compile_definitions(ipc_proto PRIVATE _GNU_SOURCE)
target_compile_options(ipc_proto PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(ipc_proto PRIVATE Threads::Threads)
if(URING_LIB)
    target_compile_definitions(ipc_proto PRIVATE HAVE_LIBURING=1)
    target_link_libraries(ipc_proto PRIVATE ${URING_LIB})
else()
    target_compile_definitions(ipc_proto PRIVATE HAVE_LIBURING=0)
endif()

add_executable(ipc_android_probe android_probe.c)
target_compile_definitions(ipc_android_probe PRIVATE _GNU_SOURCE)
target_compile_options(ipc_android_probe PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
