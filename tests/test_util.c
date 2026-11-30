#include "插件宿主/util.h"
#include "agent/path_safety.h"
#include "test_common.h"

#include <limits.h>
#include <stdint.h>

static int 测试扫描(void)
{
    char 数据[512];
    for (size_t 索引 = 0; 索引 < sizeof(数据); 索引++) {
        数据[索引] = (char)(索引 * 31u + 7u);
    }
    const unsigned char 目标序列[] = {0, 1, '\n', 0x7f, 0xff};
    for (size_t 长度 = 0; 长度 <= 300; 长度++) {
        for (size_t 目标索引 = 0; 目标索引 < AG_ARRAY_LEN(目标序列); 目标索引++) {
            const char *预期值 = memchr(数据, 目标序列[目标索引], 长度);
            size_t 预期位置 = 预期值 ? (size_t)(预期值 - 数据) : 长度;
            size_t 实际位置 = 扫描字节(数据, 长度, 目标序列[目标索引]);
            if (实际位置 != 预期位置) {
                fprintf(stderr, "scan len=%zu needle=%u: got %zu expected %zu\n",
                        长度, 目标序列[目标索引], 实际位置, 预期位置);
                return 1;
            }
        }
    }

    数据[100] = '\n';
    CHECK(扫描字节(数据, 200, '\n') == 100);
    CHECK(扫描字节(数据, 100, '\n') == 100);
    CHECK(扫描字节(数据, 101, '\n') == 100);
    CHECK(扫描字节(数据, 0, '\n') == 0);

    char 短数据[24];
    memset(短数据, 'a', sizeof(短数据));
    短数据[3] = '\n';
    for (size_t 长度 = 1; 长度 <= sizeof(短数据); 长度++) {
        size_t 预期位置 = 长度 > 3 ? 3 : 长度;
        CHECK(扫描字节(短数据, 长度, '\n') == 预期位置);
    }
    return 0;
}

static int 测试UTF8(void)
{
    const char *字符串 = "a中\xF0\x9F\x98\x80z";
    uint32_t 码点 = 0;
    int 数量 = UTF8解码(字符串, strlen(字符串), &码点);
    CHECK(数量 == 1 && 码点 == 'a');
    数量 = UTF8解码(字符串 + 1, strlen(字符串) - 1, &码点);
    CHECK(数量 == 3 && 码点 == 0x4E2D);
    数量 = UTF8解码(字符串 + 4, strlen(字符串) - 4, &码点);
    CHECK(数量 == 4 && 码点 == 0x1F600);
    CHECK(UTF8有效(字符串, strlen(字符串)));
    CHECK(!UTF8有效("\xC0\xAF", 2));
    CHECK(UTF8计数(字符串, strlen(字符串)) == 4);
    CHECK(UTF8前一个(字符串, 4) == 1);
    CHECK(UTF8前一个(字符串, 8) == 4);
    return 0;
}

static int 测试路径(void)
{
    char *根 = 创建测试临时目录();
    CHECK(根);
    char *外部路径 = 创建测试临时目录();
    CHECK(外部路径);

    char *工作区 = realpath(根, NULL);
    char *输出 = realpath(外部路径, NULL);
    CHECK(工作区 && 输出);

    char 子目录[PATH_MAX];
    CHECK(拼接路径(子目录, sizeof(子目录), 工作区, "sub"));
    ag_error 错误;
    清空错误(&错误);
    CHECK(创建目录(子目录, &错误));

    char 文件[PATH_MAX];
    CHECK(拼接路径(文件, sizeof(文件), 子目录, "a.txt"));
    CHECK(测试写文件(文件, "hello"));

    char 解析结果[PATH_MAX];
    CHECK(解析路径(工作区, "sub/a.txt", 解析结果, sizeof(解析结果), &错误));
    char 预期值[PATH_MAX];
    CHECK(realpath(文件, 预期值));
    CHECK_STR_EQ(解析结果, 预期值);

    CHECK(!解析路径(工作区, "../outside", 解析结果, sizeof(解析结果), &错误));
    CHECK(错误.代码 == AG_ERR_PERMISSION);

    char 逃逸路径[PATH_MAX];
    CHECK(拼接路径(逃逸路径, sizeof(逃逸路径), 工作区, "escape"));
    CHECK(symlink(输出, 逃逸路径) == 0);
    char 秘密路径[PATH_MAX];
    CHECK(拼接路径(秘密路径, sizeof(秘密路径), 输出, "secret.txt"));
    CHECK(测试写文件(秘密路径, "secret"));
    CHECK(!解析路径(工作区, "escape/secret.txt", 解析结果, sizeof(解析结果), &错误));

    /* 悬空符号链接：realpath 也返回 ENOENT，必须靠尾部 lstat 拒绝。 */
    char 悬空链接[PATH_MAX];
    char 悬空目标[PATH_MAX];
    CHECK(拼接路径(悬空链接, sizeof(悬空链接), 工作区, "dangling"));
    snprintf(悬空目标, sizeof(悬空目标),
             "/tmp/agent-dangling-target-%d", (int)getpid());
    unlink(悬空目标);
    CHECK(symlink(悬空目标, 悬空链接) == 0);
    CHECK(!解析路径(工作区, "dangling/new.txt", 解析结果,
                    sizeof(解析结果), &错误));

    CHECK(解析路径(工作区, "sub/new.txt", 解析结果, sizeof(解析结果), &错误));
    CHECK(以开头(解析结果, 工作区));

    /* 根目录 "/" 必须放行所有绝对路径。 */
    清空错误(&错误);
    CHECK(解析路径("/", "/tmp", 解析结果, sizeof(解析结果), &错误));
    CHECK_STR_EQ(解析结果, "/tmp");

    /* 超长绝对路径必须拒绝，不能静默截断成另一个路径。 */
    char 超长路径[PATH_MAX + 32];
    memset(超长路径, 'a', sizeof(超长路径) - 1);
    超长路径[0] = '/';
    超长路径[sizeof(超长路径) - 1] = '\0';
    清空错误(&错误);
    CHECK(!解析路径(工作区, 超长路径, 解析结果, sizeof(解析结果), &错误));

    char 目录名[PATH_MAX];
    CHECK(路径目录(目录名, sizeof(目录名), "foo/bar.txt"));
    CHECK_STR_EQ(目录名, "foo");
    CHECK(路径目录(目录名, sizeof(目录名), "bar.txt"));
    CHECK_STR_EQ(目录名, ".");
    CHECK(路径目录(目录名, sizeof(目录名), "/a/b/c"));
    CHECK_STR_EQ(目录名, "/a/b");

    char 拼接结果[PATH_MAX];
    CHECK(拼接路径(拼接结果, sizeof(拼接结果), "/a/b", "c"));
    CHECK_STR_EQ(拼接结果, "/a/b/c");
    CHECK(拼接路径(拼接结果, sizeof(拼接结果), "/a/b/", "c"));
    CHECK_STR_EQ(拼接结果, "/a/b/c");

    free(工作区);
    free(输出);
    递归删除测试目录(根);
    递归删除测试目录(外部路径);
    free(根);
    free(外部路径);
    return 0;
}

int main(void)
{
    if (测试扫描()) return 1;
    if (测试UTF8()) return 1;
    if (测试路径()) return 1;
    printf("test_util: ok\n");
    return 0;
}
