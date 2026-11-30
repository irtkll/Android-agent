#include "agent/config.h"
#include "test_common.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static void 替换(char **目标, const char *值)
{
    free(*目标);
    *目标 = 复制文本(值 ? 值 : "");
}

int main(void)
{
    char *根 = 创建测试临时目录();
    CHECK(根 != NULL);
    char 路径[PATH_MAX];
    CHECK(拼接路径(路径, sizeof(路径), 根, "config.json"));

    ag_config 配置;
    初始化配置(&配置);
    配置默认值(&配置);
    配置产品默认值(&配置);
    替换(&配置.基础地址, "https://example.invalid/v1");
    替换(&配置.模型, "test-model");
    替换(&配置.接口密钥, "secret");
    替换(&配置.提供者名称, "anthropic");
    替换(&配置.代理循环名称, "react");
    替换(&配置.会话名称, "jsonl");
    替换(&配置.工作模式, "plan");
    替换(&配置.思考强度, "high");
    配置.最大令牌 = 1234;
    配置.上下文窗口 = 128000;
    配置.温度 = 0.9;

    ag_error 错误;
    清空错误(&错误);
    CHECK(配置设置插件禁用(&配置, "tools.shell", false, true,
                            &错误) == AG_OK);
    CHECK(配置设置插件禁用(&配置, "ui.composer", true, true,
                            &错误) == AG_OK);
    CHECK(配置插件已禁用(&配置, "tools.shell", false));
    CHECK(配置插件已禁用(&配置, "ui.composer", true));

    CHECK(保存配置(&配置, 路径, &错误) == AG_OK);
    CHECK(文件存在(路径));

    ag_config 已加载;
    初始化配置(&已加载);
    配置默认值(&已加载);
    清空错误(&错误);
    CHECK(加载配置(&已加载, 路径, &错误) == AG_OK);
    CHECK_STR_EQ(已加载.基础地址, "https://example.invalid/v1");
    CHECK_STR_EQ(已加载.模型, "test-model");
    CHECK_STR_EQ(已加载.接口密钥, "secret");
    CHECK_STR_EQ(已加载.提供者名称, "anthropic");
    CHECK_STR_EQ(已加载.代理循环名称, "react");
    CHECK_STR_EQ(已加载.会话名称, "jsonl");
    CHECK_STR_EQ(已加载.工作模式, "plan");
    CHECK_STR_EQ(已加载.思考强度, "high");
    CHECK(已加载.最大令牌 == 1234);
    CHECK(已加载.上下文窗口 == 128000);
    CHECK(已加载.温度 > 0.89 && 已加载.温度 < 0.91);
    CHECK(已加载.模型档案数量 >= 1);
    CHECK(已加载.当前模型档案 && *已加载.当前模型档案);
    CHECK(配置插件已禁用(&已加载, "tools.shell", false));
    CHECK(配置插件已禁用(&已加载, "ui.composer", true));

    CHECK(新增模型档案(&已加载, "备用", &错误) == AG_OK);
    CHECK(已加载.模型档案数量 >= 2);
    CHECK(选择模型档案(&已加载, 1, &错误) == AG_OK);
    替换(&已加载.模型, "alt-model");
    替换(&已加载.思考强度, "medium");
    已加载.上下文窗口 = 64000;
    同步当前模型档案(&已加载);
    CHECK(保存配置(&已加载, 路径, &错误) == AG_OK);

    ag_config 已重载;
    初始化配置(&已重载);
    配置默认值(&已重载);
    清空错误(&错误);
    CHECK(加载配置(&已重载, 路径, &错误) == AG_OK);
    CHECK_STR_EQ(已重载.模型, "alt-model");
    CHECK_STR_EQ(已重载.思考强度, "medium");
    CHECK(已重载.上下文窗口 == 64000);

    ag_config 损坏;
    初始化配置(&损坏);
    配置默认值(&损坏);
    char 坏路径[PATH_MAX];
    CHECK(拼接路径(坏路径, sizeof(坏路径), 根, "bad.json"));
    CHECK(测试写文件(坏路径, "{not json"));
    清空错误(&错误);
    CHECK(加载配置(&损坏, 坏路径, &错误) != AG_OK);
    CHECK(错误.代码 == AG_ERR_INVALID);

    释放配置(&配置);
    释放配置(&已加载);
    释放配置(&已重载);
    释放配置(&损坏);
    递归删除测试目录(根);
    free(根);
    printf("test_config: ok\n");
    return 0;
}
