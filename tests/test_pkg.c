#define AGENT_PKG_TEST 1
#include "pkg.c"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* 单元测试设置了线程运行时，不会真的走插件工作区回退；这里只为链接
 * runtime.c 里的 内置工作区 提供一个桩。 */
int 调用插件接口(ag_context 调用者, const char *需求ID, const char *接口标识,
                  ag_plugin_interface_call_fn 调用, void *用户,
                  ag_error *错误)
{
    (void)调用者;
    (void)需求ID;
    (void)接口标识;
    (void)调用;
    (void)用户;
    设置错误(错误, AG_ERR_UNSUPPORTED, "not available in unit test");
    return AG_ERR_UNSUPPORTED;
}

static bool 运行(const char *参数, const char *工作区, ag_buf *输出)
{
    ag_runtime_context 上下文;
    memset(&上下文, 0, sizeof(上下文));
    snprintf(上下文.工作区, sizeof(上下文.工作区), "%s", 工作区);
    ag_error 错误;
    清空错误(&错误);
    if (设置线程运行时(&上下文, &错误) != AG_OK) {
        return false;
    }
    pkg状态 状态;
    memset(&状态, 0, sizeof(状态));
    char 根目录[PATH_MAX];
    snprintf(根目录, sizeof(根目录), "%s/.agent/toolchain", 工作区);
    状态.根目录 = 根目录;
    状态.垫片路径 = (char *)"/tmp/agent-execshim.so";
    ag_tool_exec 执行;
    memset(&执行, 0, sizeof(执行));
    bool 成功 = 运行包命令(参数, &状态, &执行, 输出, &错误);
    清除线程运行时();
    return 成功;
}

static bool 包含(const ag_buf *缓冲, const char *文本)
{
    return 缓冲 && 缓冲->数据 &&
           strstr(缓冲->数据, 文本) != NULL &&
           缓冲->长度 < PKG_输出上限;
}

static bool 测试文件存在(const char *路径)
{
    struct stat 信息;
    return stat(路径, &信息) == 0;
}

int main(void)
{
    char 临时模板[] = "/tmp/agent-pkg-test-XXXXXX";
    char *临时 = mkdtemp(临时模板);
    assert(临时 != NULL);
    char 工作区[PATH_MAX];
    char 包源[PATH_MAX];
    char 归档[PATH_MAX];
    char 仓库文件[PATH_MAX];
    snprintf(工作区, sizeof(工作区), "%s/ws", 临时);
    snprintf(包源, sizeof(包源), "%s/src", 临时);
    snprintf(归档, sizeof(归档), "%s/hello.tar.gz", 临时);
    snprintf(仓库文件, sizeof(仓库文件), "%s/repo.json", 临时);
    assert(创建目录(工作区, NULL));
    assert(创建目录(包源, NULL));
    char 脚本目录[PATH_MAX];
    char 脚本[PATH_MAX];
    snprintf(脚本目录, sizeof(脚本目录), "%s/bin", 包源);
    snprintf(脚本, sizeof(脚本), "%s/hello", 脚本目录);
    assert(创建目录(脚本目录, NULL));
    FILE *文件 = fopen(脚本, "w");
    assert(文件 != NULL);
    fputs("#!/bin/sh\necho hello from pkg\n", 文件);
    fclose(文件);
    chmod(脚本, 0755);
    char 链接目录[PATH_MAX];
    char 链接路径[PATH_MAX];
    snprintf(链接目录, sizeof(链接目录), "%s/lib", 包源);
    snprintf(链接路径, sizeof(链接路径), "%s/tool", 链接目录);
    assert(创建目录(链接目录, NULL));
    /* 包内指向上级目录但仍在包根内的符号链接必须允许。 */
    assert(symlink("../bin/hello", 链接路径) == 0);

    const char *tar = "/bin/tar";
    const char *打包参数[] = {tar, "-czf", 归档, "-C", 包源, "bin", "lib",
                              NULL};
    ag_error 错误;
    清空错误(&错误);
    assert(pkg运行程序(tar, 打包参数, false, NULL, &错误));
    char 摘要[65];
    assert(pkg计算SHA256(归档, 摘要, &错误));

    FILE *仓库 = fopen(仓库文件, "w");
    assert(仓库 != NULL);
    fprintf(仓库,
            "{\"packages\":[{\"name\":\"hello\",\"version\":\"1.0\","
            "\"arch\":\"any\",\"url\":\"file:///nonexistent/pkg.tar.gz\","
            "\"fallback\":\"file://%s\",\"sha256\":\"%s\","
            "\"bin\":[\"bin/hello\"],\"deps\":[],"
            "\"env\":[\"FOO=@{PREFIX}/lib\"],"
            "\"description\":\"test package\"}]}",
            归档, 摘要);
    fclose(仓库);

    ag_buf 输出;
    初始化缓冲(&输出);
    assert(运行("-Sy --repo", 工作区, &输出) == false); /* 需要值 */
    释放缓冲(&输出);
    初始化缓冲(&输出);

    char 同步参数[PATH_MAX + 32];
    snprintf(同步参数, sizeof(同步参数), "-Sy --repo %s", 仓库文件);
    assert(运行(同步参数, 工作区, &输出));
    assert(包含(&输出, "synced 1 packages"));
    释放缓冲(&输出);
    初始化缓冲(&输出);

    assert(运行("-Ss hello", 工作区, &输出));
    assert(包含(&输出, "repo/hello 1.0"));
    释放缓冲(&输出);
    初始化缓冲(&输出);

    assert(运行("-Si hello", 工作区, &输出));
    assert(包含(&输出, "Name            : hello"));
    释放缓冲(&输出);
    初始化缓冲(&输出);

    assert(运行("-S --print hello", 工作区, &输出));
    assert(包含(&输出, "hello-1.0"));
    释放缓冲(&输出);
    初始化缓冲(&输出);

    assert(运行("-S --needed hello", 工作区, &输出));
    assert(包含(&输出, "installed hello 1.0"));
    char 包装[PATH_MAX];
    snprintf(包装, sizeof(包装), "%s/.agent/toolchain/bin/hello", 工作区);
    assert(测试文件存在(包装));
    char 安装链接[PATH_MAX];
    snprintf(安装链接, sizeof(安装链接),
             "%s/.agent/toolchain/pkg/hello-1.0/lib/tool", 工作区);
    struct stat 链接信息;
    assert(lstat(安装链接, &链接信息) == 0 && S_ISLNK(链接信息.st_mode));
    {
        char 包装内容[8192] = {0};
        FILE *包装文件 = fopen(包装, "r");
        assert(包装文件 != NULL);
        size_t 读取数 = fread(包装内容, 1, sizeof(包装内容) - 1,
                              包装文件);
        包装内容[读取数] = '\0';
        fclose(包装文件);
        assert(strstr(包装内容, "export FOO=") != NULL);
        assert(strstr(包装内容, "/lib'") != NULL);
        assert(strstr(包装内容, "@{PREFIX}") == NULL);
        assert(strstr(包装内容, "hello-1.0/lib'") != NULL);
        assert(strstr(包装内容, "export LD_PRELOAD='/tmp/agent-execshim.so'")
               != NULL);
        assert(strstr(包装内容, "AG_EXEC_ROOT=") != NULL);
        assert(strstr(包装内容, "AG_PACKAGE_PREFIX=") != NULL);
    }
    char 已安装文件[PATH_MAX];
    snprintf(已安装文件, sizeof(已安装文件),
             "%s/.agent/toolchain/installed.json", 工作区);
    assert(测试文件存在(已安装文件));
    释放缓冲(&输出);
    初始化缓冲(&输出);

    assert(运行("-Q", 工作区, &输出));
    assert(包含(&输出, "hello 1.0"));
    释放缓冲(&输出);
    初始化缓冲(&输出);

    assert(运行("-Ql hello", 工作区, &输出));
    assert(包含(&输出, "bin/hello"));
    释放缓冲(&输出);
    初始化缓冲(&输出);

    assert(运行("-R hello", 工作区, &输出));
    assert(包含(&输出, "removed hello 1.0"));
    assert(!测试文件存在(包装));
    释放缓冲(&输出);
    初始化缓冲(&输出);

    assert(运行("-Sc", 工作区, &输出));
    释放缓冲(&输出);

    /* 共享前缀包：依赖独立成包，安装时合并到同一个 usr，卸载只删自己的文件。 */
    {
        char 共享工作区[PATH_MAX];
        char 源A[PATH_MAX];
        char 源B[PATH_MAX];
        char 包A[PATH_MAX];
        char 包B[PATH_MAX];
        char 共享仓库[PATH_MAX];
        snprintf(共享工作区, sizeof(共享工作区), "%s/ws-shared", 临时);
        snprintf(源A, sizeof(源A), "%s/shared-a", 临时);
        snprintf(源B, sizeof(源B), "%s/shared-b", 临时);
        snprintf(包A, sizeof(包A), "%s/liba.tar.gz", 临时);
        snprintf(包B, sizeof(包B), "%s/libb.tar.gz", 临时);
        snprintf(共享仓库, sizeof(共享仓库), "%s/repo-shared.json", 临时);
        assert(创建目录(共享工作区, NULL));
        char 库目录[PATH_MAX], 库文件[PATH_MAX];
        snprintf(库目录, sizeof(库目录), "%s/lib", 源A);
        snprintf(库文件, sizeof(库文件), "%s/liba.so", 库目录);
        assert(创建目录(库目录, NULL));
        FILE *库 = fopen(库文件, "w");
        assert(库 != NULL);
        fputs("shared-liba", 库);
        fclose(库);
        const char *包A参数[] = {tar, "-czf", 包A, "-C", 源A, "lib", NULL};
        assert(pkg运行程序(tar, 包A参数, false, NULL, &错误));
        char 摘要A[65];
        assert(pkg计算SHA256(包A, 摘要A, &错误));

        char B目录[PATH_MAX], B脚本[PATH_MAX];
        snprintf(B目录, sizeof(B目录), "%s/bin", 源B);
        snprintf(B脚本, sizeof(B脚本), "%s/b", B目录);
        assert(创建目录(B目录, NULL));
        FILE *B = fopen(B脚本, "w");
        assert(B != NULL);
        fputs("#!/bin/sh\necho shared-b\n", B);
        fclose(B);
        chmod(B脚本, 0755);
        const char *包B参数[] = {tar, "-czf", 包B, "-C", 源B, "bin", NULL};
        assert(pkg运行程序(tar, 包B参数, false, NULL, &错误));
        char 摘要B[65];
        assert(pkg计算SHA256(包B, 摘要B, &错误));

        FILE *共享索引 = fopen(共享仓库, "w");
        assert(共享索引 != NULL);
        fprintf(共享索引,
                "{\"packages\":["
                "{\"name\":\"liba\",\"version\":\"1.0\",\"arch\":\"any\","
                "\"dir\":\"usr\",\"url\":\"file://%s\",\"sha256\":\"%s\","
                "\"bin\":[],\"deps\":[],"
                "\"env\":[\"LD_LIBRARY_PATH=@{PREFIX}/lib\"]},"
                "{\"name\":\"libb\",\"version\":\"1.0\",\"arch\":\"any\","
                "\"dir\":\"usr\",\"url\":\"file://%s\",\"sha256\":\"%s\","
                "\"bin\":[\"bin/b\"],\"deps\":[\"liba\"],"
                "\"env\":[\"LD_LIBRARY_PATH=@{PREFIX}/lib\"]}"
                "]}",
                包A, 摘要A, 包B, 摘要B);
        fclose(共享索引);

        char 共享参数[PATH_MAX + 64];
        snprintf(共享参数, sizeof(共享参数), "-Sy --repo file://%s",
                 共享仓库);
        初始化缓冲(&输出);
        assert(运行(共享参数, 共享工作区, &输出));
        释放缓冲(&输出);

        初始化缓冲(&输出);
        assert(运行("-S --needed libb", 共享工作区, &输出));
        assert(包含(&输出, "installed liba 1.0"));
        assert(包含(&输出, "installed libb 1.0"));
        释放缓冲(&输出);

        char 共享库[PATH_MAX], 共享命令[PATH_MAX], 共享包装[PATH_MAX];
        snprintf(共享库, sizeof(共享库),
                 "%s/.agent/toolchain/usr/lib/liba.so", 共享工作区);
        snprintf(共享命令, sizeof(共享命令),
                 "%s/.agent/toolchain/usr/bin/b", 共享工作区);
        snprintf(共享包装, sizeof(共享包装),
                 "%s/.agent/toolchain/bin/b", 共享工作区);
        assert(测试文件存在(共享库));
        assert(测试文件存在(共享命令));
        assert(测试文件存在(共享包装));
        FILE *共享管道 = popen(共享包装, "r");
        assert(共享管道 != NULL);
        char 共享行[128] = {0};
        assert(fgets(共享行, sizeof(共享行), 共享管道) != NULL);
        assert(pclose(共享管道) == 0);
        assert(strstr(共享行, "shared-b") != NULL);

        初始化缓冲(&输出);
        assert(运行("-Ql libb", 共享工作区, &输出));
        assert(包含(&输出, "usr/bin/b"));
        释放缓冲(&输出);

        初始化缓冲(&输出);
        assert(!运行("-R liba", 共享工作区, &输出));
        assert(包含(&输出, "required by libb"));
        assert(测试文件存在(共享库));
        释放缓冲(&输出);

        初始化缓冲(&输出);
        assert(运行("-R libb", 共享工作区, &输出));
        assert(!测试文件存在(共享命令));
        assert(!测试文件存在(共享包装));
        assert(测试文件存在(共享库));
        释放缓冲(&输出);

        初始化缓冲(&输出);
        assert(运行("-R liba", 共享工作区, &输出));
        assert(!测试文件存在(共享库));
        释放缓冲(&输出);
    }

    /* net_fetch：本地 file:// 路径也要走同一套校验和原子落盘。 */
    {
        ag_tool_output 工具输出;
        memset(&工具输出, 0, sizeof(工具输出));
        ag_error 工具错误信息;
        清空错误(&工具错误信息);
        char 参数[PATH_MAX + 96];
        snprintf(参数, sizeof(参数),
                 "{\"url\":\"file://%s\",\"path\":\"fetched.bin\"}",
                 归档);
        ag_tool_exec 执行;
        memset(&执行, 0, sizeof(执行));
        ag_runtime_context 上下文;
        memset(&上下文, 0, sizeof(上下文));
        snprintf(上下文.工作区, sizeof(上下文.工作区), "%s", 工作区);
        assert(设置线程运行时(&上下文, &工具错误信息) == AG_OK);
        int 结果 = 网络下载工具(NULL, 参数, &工具输出, &执行,
                                  &工具错误信息);
        清除线程运行时();
        assert(结果 == AG_OK);
        assert(!工具输出.是错误);
        assert(工具输出.文本 && strstr(工具输出.文本, "sha256:"));
        释放工具输出(&工具输出);
        char 抓取[PATH_MAX];
        snprintf(抓取, sizeof(抓取), "%s/fetched.bin", 工作区);
        assert(测试文件存在(抓取));
    }

    char 清理命令[PATH_MAX + 16];
    snprintf(清理命令, sizeof(清理命令), "rm -rf '%s'", 临时);
    (void)system(清理命令);

    /* 联网冒烟：AGENT_TEST_LANZOU_URL='https://.../iXXXX#pwd=xxxx'。 */
    const char *蓝奏 = getenv("AGENT_TEST_LANZOU_URL");
    if (蓝奏 && *蓝奏) {
        char 目标文件[PATH_MAX];
        snprintf(目标文件, sizeof(目标文件), "/tmp/agent-lanzou-smoke.bin");
        unlink(目标文件);
        ag_error 下载错误;
        清空错误(&下载错误);
        bool 蓝奏成功 = pkg下载文件(蓝奏, 目标文件, NULL, 0, NULL,
                                    &下载错误);
        if (!蓝奏成功) {
            fprintf(stderr, "lanzou smoke failed: %s\n",
                    下载错误.消息[0] ? 下载错误.消息 : "-");
        }
        assert(蓝奏成功);
        struct stat 信息;
        assert(stat(目标文件, &信息) == 0 && 信息.st_size > 4096);
        unlink(目标文件);
        printf("lanzou smoke ok\n");
    }

    printf("pkg test ok\n");
    return 0;
}
