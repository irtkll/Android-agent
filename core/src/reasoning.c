#include "agent/reasoning.h"

#include <ctype.h>
#include <stdbool.h>
#include <string.h>

static const ag_reasoning_option DeepSeek选项[] = {
    {"关闭", "none"},
    {"低", "low"},
    {"高", "high"},
    {"最大", "max"},
};

static const ag_reasoning_option Anthropic选项[] = {
    {"关闭", "off"},
    {"低", "low"},
    {"中", "medium"},
    {"高", "high"},
};

static const ag_reasoning_option 推理模型选项[] = {
    {"最小", "minimal"},
    {"低", "low"},
    {"中", "medium"},
    {"高", "high"},
};

static const ag_reasoning_option 默认选项[] = {
    {"自动", "auto"},
    {"低", "low"},
    {"中", "medium"},
    {"高", "high"},
};

static const ag_reasoning_profile DeepSeek档位 = {
    .默认值 = "high",
    .选项 = DeepSeek选项,
    .数量 = sizeof(DeepSeek选项) / sizeof(DeepSeek选项[0]),
};

static const ag_reasoning_profile Anthropic档位 = {
    .默认值 = "off",
    .选项 = Anthropic选项,
    .数量 = sizeof(Anthropic选项) / sizeof(Anthropic选项[0]),
};

static const ag_reasoning_profile 推理模型档位 = {
    .默认值 = "medium",
    .选项 = 推理模型选项,
    .数量 = sizeof(推理模型选项) / sizeof(推理模型选项[0]),
};

static const ag_reasoning_profile 默认档位 = {
    .默认值 = "auto",
    .选项 = 默认选项,
    .数量 = sizeof(默认选项) / sizeof(默认选项[0]),
};

static bool 包含忽略大小写(const char *文本, const char *片段)
{
    if (!文本 || !片段 || !*片段) {
        return false;
    }
    size_t 片段长度 = strlen(片段);
    for (const char *游标 = 文本; *游标; 游标++) {
        size_t 索引 = 0;
        while (索引 < 片段长度 && 游标[索引] &&
               tolower((unsigned char)游标[索引]) ==
                   tolower((unsigned char)片段[索引])) {
            索引++;
        }
        if (索引 == 片段长度) {
            return true;
        }
    }
    return false;
}

const ag_reasoning_profile *选择思考档位(const char *提供者,
                                          const char *模型,
                                          const char *基础地址)
{
    if (包含忽略大小写(模型, "deepseek") ||
        包含忽略大小写(基础地址, "deepseek")) {
        return &DeepSeek档位;
    }
    if (包含忽略大小写(提供者, "anthropic") ||
        包含忽略大小写(模型, "claude")) {
        return &Anthropic档位;
    }
    if (包含忽略大小写(模型, "gpt-5") ||
        包含忽略大小写(模型, "o1") ||
        包含忽略大小写(模型, "o3") ||
        包含忽略大小写(模型, "o4")) {
        return &推理模型档位;
    }
    return &默认档位;
}

static bool 档位包含(const ag_reasoning_profile *档位, const char *值)
{
    if (!档位 || !值) {
        return false;
    }
    for (size_t 索引 = 0; 索引 < 档位->数量; 索引++) {
        if (strcmp(档位->选项[索引].值, 值) == 0) {
            return true;
        }
    }
    return false;
}

const char *规范化思考强度(const ag_reasoning_profile *档位, const char *值)
{
    if (!档位) {
        return "auto";
    }
    if (!值 || !*值) {
        return 档位->默认值;
    }
    if (档位包含(档位, 值)) {
        return 值;
    }
    if (strcmp(值, "auto") == 0) {
        return 档位->默认值;
    }
    if (strcmp(值, "medium") == 0) {
        return 档位包含(档位, "high") ? "high" : 档位->默认值;
    }
    if (strcmp(值, "minimal") == 0 || strcmp(值, "low") == 0) {
        return 档位包含(档位, "low") ? "low" : 档位->默认值;
    }
    if (strcmp(值, "max") == 0 || strcmp(值, "xhigh") == 0) {
        return 档位包含(档位, "high") ? "high" : 档位->默认值;
    }
    if (strcmp(值, "none") == 0 || strcmp(值, "off") == 0) {
        if (档位包含(档位, "none")) {
            return "none";
        }
        if (档位包含(档位, "off")) {
            return "off";
        }
    }
    return 档位->默认值;
}
