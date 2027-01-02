#ifndef PLUGIN_HOST_EXPORT_H
#define PLUGIN_HOST_EXPORT_H

/* 插件 .so 导出符号的可见性。宿主本身不导出插件 API；这个宏只用于
 * ag_plugin_metadata 和进程插件入口。 */
#if defined(__GNUC__) || defined(__clang__)
#define AG_PLUGIN_API __attribute__((visibility("default")))
#elif defined(_WIN32)
#define AG_PLUGIN_API __declspec(dllexport)
#else
#define AG_PLUGIN_API
#endif

#endif
