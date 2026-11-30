#include "attachment_data.h"
#include "context_usage.h"
#include "test_common.h"

#include <stdlib.h>
#include <string.h>

int main(void)
{
    size_t Base64长度 = 0;
    char *Base64 = 编码Base64("hello", 5, &Base64长度);
    CHECK(Base64);
    CHECK_STR_EQ(Base64, "aGVsbG8=");
    CHECK(Base64长度 == 8);
    free(Base64);

    CHECK(估算文本令牌("hello world", 11) >= 2);
    CHECK(估算文本令牌("你好世界", strlen("你好世界")) >= 4);
    CHECK(估算文本令牌("", 0) == 0);

    ag_message_list 列表;
    初始化消息列表(&列表);
    CHECK(消息列表追加(&列表, AG_ROLE_SYSTEM, "system prompt"));
    CHECK(消息列表追加(&列表, AG_ROLE_USER, "hello"));
    ag_message *助手 = 消息列表追加(&列表, AG_ROLE_ASSISTANT, "answer");
    CHECK(助手);
    CHECK(消息设置推理(助手, "thinking"));
    CHECK(消息添加工具调用(助手, "call_1", "fs_read",
                          "{\"path\":\"a.txt\"}"));
    CHECK(消息列表追加(&列表, AG_ROLE_TOOL, "file contents"));
    CHECK(消息设置工具调用ID(&列表.项目[列表.长度 - 1], "call_1"));

    const ag_tool_spec 工具 = {
        .名称 = "fs_read",
        .描述 = "read a file",
        .参数JSON = "{\"type\":\"object\"}",
    };
    ag_usage 用量;
    初始化用量(&用量);
    估算消息列表用量(&列表, &工具, 1, &用量);
    CHECK(用量.分类估算);
    CHECK(用量.分类令牌[AG_USAGE_SYSTEM] > 0);
    CHECK(用量.分类令牌[AG_USAGE_USER] > 0);
    CHECK(用量.分类令牌[AG_USAGE_ASSISTANT] > 0);
    CHECK(用量.分类令牌[AG_USAGE_TOOL_CALL] > 0);
    CHECK(用量.分类令牌[AG_USAGE_TOOL_RESULT] > 0);
    CHECK(用量.分类令牌[AG_USAGE_REASONING] > 0);
    CHECK(用量.分类令牌[AG_USAGE_TOOL_SCHEMA] > 0);

    用量.输入令牌 = 1000;
    归一化分类令牌(&用量);
    int64_t 总数 = 0;
    for (size_t 索引 = 0; 索引 < AG_USAGE_CATEGORY_COUNT; 索引++) {
        总数 += 用量.分类令牌[索引];
    }
    CHECK(总数 == 1000);

    释放消息列表(&列表);
    printf("test_usage: ok\n");
    return 0;
}
