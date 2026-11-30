#ifndef AGENT_TEST_COMMON_H
#define AGENT_TEST_COMMON_H

#include "agent/kernel.h"
#include "agent/config_service.h"
#include "agent/util_compat.h"
#include "插件宿主/util.h"

#include <errno.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* 纯库/单模块测试的公共断言；进程插件测试通过宿主管理器加载 .so，
 * 不再在测试进程里注册或启用插件。 */

#define CHECK(条件)                                                          \
    do {                                                                     \
        if (!(条件)) {                                                       \
            fprintf(stderr, "CHECK failed at %s:%d: %s\n", __FILE__,        \
                    __LINE__, #条件);                                        \
            return 1;                                                        \
        }                                                                    \
    } while (0)

#define CHECK_STR_EQ(左, 右)                                                   \
    do {                                                                     \
        const char *左值 = (左);                                                \
        const char *右值 = (右);                                                \
        if (!左值 || !右值 || strcmp(左值, 右值) != 0) {                             \
            fprintf(stderr, "CHECK_STR_EQ failed at %s:%d: '%s' != '%s'\n",  \
                    __FILE__, __LINE__, 左值 ? 左值 : "(null)",                  \
                    右值 ? 右值 : "(null)");                                     \
            return 1;                                                        \
        }                                                                    \
    } while (0)

static inline char *创建测试临时目录(void)
{
    /* 放在 /tmp，不要在仓库根目录留 agent-test-* 临时目录。 */
    char 模板[] = "/tmp/agent-test-XXXXXX";
    char *目录 = mkdtemp(模板);
    return 目录 ? 复制文本(目录) : NULL;
}

static inline int 递归删除回调(const char *路径, const struct stat *状态信息, int 标志,
                           struct FTW *遍历信息)
{
    (void)状态信息;
    (void)标志;
    (void)遍历信息;
    remove(路径);
    return 0;
}

static inline void 递归删除测试目录(const char *路径)
{
    if (路径) {
        nftw(路径, 递归删除回调, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static inline bool 测试写文件(const char *路径, const char *文本)
{
    ag_error 错误;
    清空错误(&错误);
    return 原子写文件(路径, 文本, strlen(文本), &错误);
}

#endif
