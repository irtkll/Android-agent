include_guard(GLOBAL)

set(AGENT_ROOT ${CMAKE_CURRENT_LIST_DIR}/..)

if(NOT TARGET yyjson)
    if(ANDROID)
        # APK 里只保留一份 yyjson，避免每个插件静态复制。
        add_library(yyjson SHARED
            ${AGENT_ROOT}/third_party/yyjson/src/yyjson.c
        )
    else()
        add_library(yyjson STATIC
            ${AGENT_ROOT}/third_party/yyjson/src/yyjson.c
        )
    endif()
    target_include_directories(yyjson PUBLIC
        ${AGENT_ROOT}/third_party/yyjson/src
    )
    target_compile_options(yyjson PRIVATE -O3)
    set_target_properties(yyjson PROPERTIES
        POSITION_INDEPENDENT_CODE ON)
    if(NOT ANDROID)
        set_target_properties(yyjson PROPERTIES C_VISIBILITY_PRESET hidden)
    endif()
endif()

if(NOT TARGET mbedtls)
    set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
    if(ANDROID)
        set(USE_SHARED_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
        set(USE_STATIC_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
    else()
        set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
        set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
    endif()
    add_subdirectory(${AGENT_ROOT}/third_party/mbedtls
                     ${CMAKE_BINARY_DIR}/mbedtls
                     EXCLUDE_FROM_ALL)
    foreach(_tls_target mbedtls mbedx509 mbedcrypto)
        if(TARGET ${_tls_target})
            target_compile_options(${_tls_target} PRIVATE -O3)
            if(ANDROID)
                target_link_options(${_tls_target} PRIVATE
                    "LINKER:-rpath,$ORIGIN")
            endif()
        endif()
    endforeach()
endif()
