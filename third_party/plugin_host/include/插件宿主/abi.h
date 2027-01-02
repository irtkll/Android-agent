#ifndef PLUGIN_HOST_ABI_H
#define PLUGIN_HOST_ABI_H

#include <stdint.h>

/* 插件 ABI、共享区几何和线格式都按 64 位目标设计；不支持 32 位构建。 */
#if !defined(UINTPTR_MAX) || UINTPTR_MAX != UINT64_MAX
#error "plugin host requires a 64-bit target"
#endif

/* 插件 ABI 版本。它同时约束：
 *   - 进程代理内部描述符（ag_plugin_v2）；
 *   - 进程插件描述符（进程描述符.ABI版本）；
 *   - 宿主与插件子进程之间的共享内存、队列和消息布局；
 *   - 方法转发的紧凑调用头线格式。
 * 任一契约或线格式变化都必须递增此值。 */
#define AG_PLUGIN_ABI_VERSION 50u

#endif
