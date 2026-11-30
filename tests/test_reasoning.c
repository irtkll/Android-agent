#include "agent/reasoning.h"
#include "test_common.h"

#include <string.h>

int main(void)
{
    const ag_reasoning_profile *档位 =
        选择思考档位("openai", "deepseek-chat", NULL);
    CHECK(档位);
    CHECK_STR_EQ(档位->默认值, "high");
    CHECK(档位->数量 == 4);
    CHECK_STR_EQ(规范化思考强度(档位, NULL), "high");
    CHECK_STR_EQ(规范化思考强度(档位, "max"), "max");
    CHECK_STR_EQ(规范化思考强度(档位, "medium"), "high");
    CHECK_STR_EQ(规范化思考强度(档位, "off"), "none");

    档位 = 选择思考档位("anthropic", "claude-sonnet-4", NULL);
    CHECK_STR_EQ(档位->默认值, "off");
    CHECK_STR_EQ(规范化思考强度(档位, "minimal"), "low");
    CHECK_STR_EQ(规范化思考强度(档位, "none"), "off");
    CHECK_STR_EQ(规范化思考强度(档位, "high"), "high");

    档位 = 选择思考档位("openai", "gpt-5", NULL);
    CHECK_STR_EQ(档位->默认值, "medium");
    CHECK_STR_EQ(规范化思考强度(档位, "auto"), "medium");
    CHECK_STR_EQ(规范化思考强度(档位, "max"), "high");

    档位 = 选择思考档位("openai", "gpt-4.1", NULL);
    CHECK_STR_EQ(档位->默认值, "auto");
    CHECK_STR_EQ(规范化思考强度(档位, "none"), "auto");
    CHECK_STR_EQ(规范化思考强度(档位, "bogus"), "auto");

    /* 基础地址命中 DeepSeek 兼容端点时优先于通用模型名。 */
    档位 = 选择思考档位("openai", "custom-model",
                        "https://api.deepseek.com/v1");
    CHECK_STR_EQ(档位->默认值, "high");

    printf("test_reasoning: ok\n");
    return 0;
}
