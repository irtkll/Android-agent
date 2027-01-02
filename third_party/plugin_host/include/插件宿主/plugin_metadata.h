#ifndef PLUGIN_HOST_PLUGIN_METADATA_H
#define PLUGIN_HOST_PLUGIN_METADATA_H

#include "插件宿主/export.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 插件 .so 的固定 ELF 元数据。宿主扫描目录/注册时直接读它，不 dlopen。
 * 结构必须是固定大小纯数据，不能含指针/重定位。
 *
 * v2 在标识之外带上名称/版本/描述和依赖列表，宿主因此可以在 spawn 前
 * 构图、按依赖边预建共享内存；运行期进程描述符只做 ABI/一致性校验。
 * 列表用换行分隔，和进程协议里的列表编码一致。 */
#define AG_PLUGIN_METADATA_MAGIC "AGPLGM01"
#define AG_PLUGIN_METADATA_MAGIC_BYTES {'A','G','P','L','G','M','0','1'}
#define AG_PLUGIN_METADATA_VERSION 2u
#define AG_PLUGIN_METADATA_SYMBOL "ag_plugin_metadata"
#define AG_PLUGIN_METADATA_ID_MAX 128u
#define AG_PLUGIN_METADATA_NAME_MAX 128u
#define AG_PLUGIN_METADATA_VERSION_MAX 64u
#define AG_PLUGIN_METADATA_DESC_MAX 256u
#define AG_PLUGIN_METADATA_LIST_MAX 1024u

typedef struct ag_plugin_metadata_v2 {
    char 魔术[8];
    uint32_t 版本;
    uint32_t 结构大小;
    char 标识[AG_PLUGIN_METADATA_ID_MAX];
    char 名称[AG_PLUGIN_METADATA_NAME_MAX];
    char 版本文本[AG_PLUGIN_METADATA_VERSION_MAX];
    char 描述[AG_PLUGIN_METADATA_DESC_MAX];
    char 依赖文本[AG_PLUGIN_METADATA_LIST_MAX];
    char 可选依赖文本[AG_PLUGIN_METADATA_LIST_MAX];
    char 提供文本[AG_PLUGIN_METADATA_LIST_MAX];
    char 平替文本[AG_PLUGIN_METADATA_LIST_MAX];
} ag_plugin_metadata_v2;

_Static_assert(sizeof(ag_plugin_metadata_v2) == 4688,
               "plugin metadata layout changed");

#define AG_PLUGIN_METADATA_FULL(插件标识, 插件名称, 插件版本, 插件描述, \
                                依赖, 可选依赖, 提供, 平替) \
    AG_PLUGIN_API __attribute__((used)) \
    const ag_plugin_metadata_v2 ag_plugin_metadata = { \
        .魔术 = AG_PLUGIN_METADATA_MAGIC_BYTES, \
        .版本 = AG_PLUGIN_METADATA_VERSION, \
        .结构大小 = (uint32_t)sizeof(ag_plugin_metadata_v2), \
        .标识 = 插件标识, \
        .名称 = 插件名称, \
        .版本文本 = 插件版本, \
        .描述 = 插件描述, \
        .依赖文本 = 依赖, \
        .可选依赖文本 = 可选依赖, \
        .提供文本 = 提供, \
        .平替文本 = 平替, \
    };

#define AG_PLUGIN_METADATA(插件标识) \
    AG_PLUGIN_METADATA_FULL(插件标识, "", "", "", "", "", "", "")

#ifdef __cplusplus
}
#endif

#endif
