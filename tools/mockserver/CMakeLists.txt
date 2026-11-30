add_executable(agent-mock-server main.c)
target_compile_options(agent-mock-server PRIVATE -Wall -Wextra -Wno-unused-parameter)
