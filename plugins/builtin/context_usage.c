#include "context_usage.h"

#include <string.h>

static bool 是CJK码点(uint32_t 码点)
{
    return (码点 >= 0x2E80 && 码点 <= 0x9FFF) ||
           (码点 >= 0xF900 && 码点 <= 0xFAFF) ||
           (码点 >= 0x3040 && 码点 <= 0x30FF) ||
           (码点 >= 0xAC00 && 码点 <= 0xD7AF);
}

static size_t 解码码点(const unsigned char *输入, size_t 剩余,
                       uint32_t *码点)
{
    if (剩余 == 0) {
        return 0;
    }
    unsigned char 首 = 输入[0];
    if (首 < 0x80) {
        *码点 = 首;
        return 1;
    }
    size_t 长度 = 0;
    uint32_t 值 = 0;
    if ((首 & 0xE0) == 0xC0) {
        长度 = 2;
        值 = 首 & 0x1F;
    } else if ((首 & 0xF0) == 0xE0) {
        长度 = 3;
        值 = 首 & 0x0F;
    } else if ((首 & 0xF8) == 0xF0) {
        长度 = 4;
        值 = 首 & 0x07;
    } else {
        *码点 = 0xFFFD;
        return 1;
    }
    if (长度 > 剩余) {
        *码点 = 0xFFFD;
        return 1;
    }
    for (size_t 索引 = 1; 索引 < 长度; 索引++) {
        if ((输入[索引] & 0xC0) != 0x80) {
            *码点 = 0xFFFD;
            return 1;
        }
        值 = (值 << 6) | (输入[索引] & 0x3F);
    }
    *码点 = 值;
    return 长度;
}

void 初始化用量(ag_usage *用量)
{
    if (用量) {
        memset(用量, 0, sizeof(*用量));
    }
}

int64_t 估算文本令牌(const char *文本, size_t 长度)
{
    if (!文本 || 长度 == 0) {
        return 0;
    }
    size_t ASCII数量 = 0;
    size_t CJK数量 = 0;
    size_t 其他数量 = 0;
    const unsigned char *字节 = (const unsigned char *)文本;
    size_t 位置 = 0;
    while (位置 < 长度) {
        uint32_t 码点 = 0;
        size_t 步长 = 解码码点(字节 + 位置, 长度 - 位置, &码点);
        if (步长 == 0) {
            break;
        }
        if (码点 < 0x80) {
            ASCII数量++;
        } else if (是CJK码点(码点)) {
            CJK数量++;
        } else {
            其他数量++;
        }
        位置 += 步长;
    }
    int64_t 令牌 = (int64_t)CJK数量 + (int64_t)其他数量 +
                   (int64_t)((ASCII数量 + 3) / 4);
    return 令牌 > 0 ? 令牌 : 1;
}

static void 增加分类(ag_usage *用量, ag_usage_category 分类,
                      int64_t 数量)
{
    if (数量 > 0) {
        用量->分类令牌[分类] += 数量;
    }
}

void 估算消息列表用量(const ag_message_list *消息列表,
                       const ag_tool_spec *工具列表, size_t 工具数量,
                       ag_usage *用量)
{
    if (!用量) {
        return;
    }
    for (size_t 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
        用量->分类令牌[索引] = 0;
    }

    if (消息列表) {
        for (size_t 索引 = 0; 索引 < 消息列表->长度; 索引++) {
            const ag_message *消息 = &消息列表->项目[索引];
            if (!消息) {
                continue;
            }
            if (消息->角色 == AG_ROLE_SYSTEM) {
                增加分类(用量, AG_USAGE_SYSTEM,
                         估算文本令牌(消息->内容,
                                     消息->内容 ? strlen(消息->内容) : 0));
            } else if (消息->角色 == AG_ROLE_USER) {
                增加分类(用量, AG_USAGE_USER,
                         估算文本令牌(消息->内容,
                                     消息->内容 ? strlen(消息->内容) : 0));
            } else if (消息->角色 == AG_ROLE_ASSISTANT) {
                增加分类(用量, AG_USAGE_ASSISTANT,
                         估算文本令牌(消息->内容,
                                     消息->内容 ? strlen(消息->内容) : 0));
                增加分类(用量, AG_USAGE_REASONING,
                         估算文本令牌(消息->推理,
                                     消息->推理 ? strlen(消息->推理) : 0));
                for (size_t 调用 = 0; 调用 < 消息->工具调用数量; 调用++) {
                    const ag_tool_call *工具调用 = &消息->工具调用[调用];
                    int64_t 令牌 = 3 +
                        估算文本令牌(工具调用->名称,
                                     工具调用->名称
                                         ? strlen(工具调用->名称) : 0) +
                        估算文本令牌(工具调用->参数,
                                     工具调用->参数
                                         ? strlen(工具调用->参数) : 0);
                    增加分类(用量, AG_USAGE_TOOL_CALL, 令牌);
                }
            } else if (消息->角色 == AG_ROLE_TOOL) {
                int64_t 令牌 =
                    估算文本令牌(消息->内容,
                                 消息->内容 ? strlen(消息->内容) : 0) +
                    估算文本令牌(消息->工具调用标识,
                                 消息->工具调用标识
                                     ? strlen(消息->工具调用标识) : 0);
                增加分类(用量, AG_USAGE_TOOL_RESULT, 令牌);
            }
        }
    }

    for (size_t 索引 = 0; 索引 < 工具数量; 索引++) {
        const ag_tool_spec *规格 = &工具列表[索引];
        if (!规格 || !规格->名称) {
            continue;
        }
        int64_t 令牌 = 6 +
            估算文本令牌(规格->名称, strlen(规格->名称)) +
            估算文本令牌(规格->描述,
                         规格->描述 ? strlen(规格->描述) : 0) +
            估算文本令牌(规格->参数JSON,
                         规格->参数JSON ? strlen(规格->参数JSON) : 0);
        增加分类(用量, AG_USAGE_TOOL_SCHEMA, 令牌);
    }

    用量->分类估算 = true;
    if (用量->输入令牌 > 0) {
        归一化分类令牌(用量);
    }
}

void 归一化分类令牌(ag_usage *用量)
{
    if (!用量 || 用量->输入令牌 <= 0) {
        return;
    }
    int64_t 总数 = 0;
    for (size_t 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
        总数 += 用量->分类令牌[索引];
    }
    if (总数 <= 0) {
        用量->分类令牌[AG_USAGE_SYSTEM] = 用量->输入令牌;
        return;
    }
    int64_t 已分配 = 0;
    size_t 最大索引 = 0;
    for (size_t 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
        if (用量->分类令牌[索引] > 用量->分类令牌[最大索引]) {
            最大索引 = 索引;
        }
        int64_t 换算 =
            (用量->分类令牌[索引] * 用量->输入令牌 + 总数 / 2) / 总数;
        用量->分类令牌[索引] = 换算;
        已分配 += 换算;
    }
    int64_t 差值 = 用量->输入令牌 - 已分配;
    if (差值 != 0) {
        用量->分类令牌[最大索引] += 差值;
        if (用量->分类令牌[最大索引] < 0) {
            用量->分类令牌[最大索引] = 0;
        }
    }
}
