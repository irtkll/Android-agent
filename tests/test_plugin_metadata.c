#include "test_host_api.h"
#include "插件宿主/util.h"
#include "test_common.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#ifndef AGENT_TEST_METADATA_PLUGIN
#define AGENT_TEST_METADATA_PLUGIN "libagent_plugin_tools_time.so"
#endif
#ifndef AGENT_TEST_NO_METADATA_PLUGIN
#define AGENT_TEST_NO_METADATA_PLUGIN "libagent_test_crash_plugin.so"
#endif

int main(void)
{
    ag_error 错误;
    清空错误(&错误);
    ag_plugin_metadata_v2 元数据;
    CHECK(读取插件元数据(AGENT_TEST_METADATA_PLUGIN, &元数据, &错误) ==
          AG_OK);
    CHECK_STR_EQ(元数据.标识, "tools.time");

    CHECK(读取插件元数据(AGENT_TEST_NO_METADATA_PLUGIN, &元数据, &错误) ==
          AG_ERR_INVALID);

    char *根 = 创建测试临时目录();
    CHECK(根);
    char 文本路径[PATH_MAX];
    CHECK(拼接路径(文本路径, sizeof(文本路径), 根, "not-elf.so"));
    CHECK(测试写文件(文本路径, "not an elf"));
    清空错误(&错误);
    CHECK(读取插件元数据(文本路径, &元数据, &错误) == AG_ERR_INVALID);

    ag_buf 完整;
    初始化缓冲(&完整);
    清空错误(&错误);
    CHECK(文件读取(AGENT_TEST_METADATA_PLUGIN, &完整, 128u * 1024u * 1024u,
                    &错误));
    char 截断路径[PATH_MAX];
    CHECK(拼接路径(截断路径, sizeof(截断路径), 根, "truncated.so"));
    size_t 截断长度 = 完整.长度 < 64 ? 完整.长度 : 64;
    CHECK(原子写文件(截断路径, 完整.数据, 截断长度, &错误));
    释放缓冲(&完整);
    清空错误(&错误);
    CHECK(读取插件元数据(截断路径, &元数据, &错误) == AG_ERR_INVALID);

    递归删除测试目录(根);
    free(根);
    printf("test_plugin_metadata: ok\n");
    return 0;
}
