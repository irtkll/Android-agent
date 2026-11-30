# UI slot 宿主与内置 UI slot 插件。
#
# SDL 窗口/事件循环已迁移为独立的 frontend.desktop 进程；本目录只保留
# 不依赖 SDL/Android 的 UI slot 宿主与插件实现，供测试和未来的前端进程
# 复用。旧 ui_app.c / ui_backend_sdl.c 组合根已删除，不再创建插件运行时。

add_library(agent_ui_host STATIC
    ui_plugin.c
)
target_include_directories(agent_ui_host PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_options(agent_ui_host PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_ui_host PUBLIC
    agent_sdk
    ${CMAKE_DL_LIBS}
)

add_library(agent_ui_plugins STATIC
    ../plugins/ui/plugin_catalog.c
    ../plugins/ui/catalog.c
    ../plugins/ui/provider_settings.c
    ../plugins/ui/plugin_settings.c
    ../plugins/ui/workspace_settings.c
    ../plugins/ui/chat_renderer.c
    ../plugins/ui/composer_context.c
    ../plugins/ui/composer_prompt.c
    ../plugins/ui/composer_copy.c
    ../plugins/ui/composer_panel.c
    ../plugins/ui/permission_notes.c
    ../plugins/ui/permission_panel.c
)
target_include_directories(agent_ui_plugins PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../plugins/ui
)
target_compile_options(agent_ui_plugins PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)
target_link_libraries(agent_ui_plugins PUBLIC
    agent_ui_host
    agent_sdk
)

set_target_properties(agent_ui_host agent_ui_plugins PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
)
