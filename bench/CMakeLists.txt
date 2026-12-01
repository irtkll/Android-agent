add_executable(agent-bench bench_core.c)
target_include_directories(agent-bench PRIVATE
    ${AGENT_ROOT}/core/include
    ${AGENT_ROOT}/core/src
    ${AGENT_ROOT}/third_party/yyjson/src
)
target_compile_options(agent-bench PRIVATE -O3 -DNDEBUG -Wall -Wextra)
target_link_libraries(agent-bench PRIVATE agent_sdk agent_support plugin_host_sdk)
set_target_properties(agent-bench PROPERTIES INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
