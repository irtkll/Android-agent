#include "attachment_data.h"
#include "test_common.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
    char *工作区 = 创建测试临时目录();
    char *另一目录 = 创建测试临时目录();
    CHECK(工作区);
    CHECK(另一目录);

    char 附件目录[PATH_MAX];
    CHECK(snprintf(附件目录, sizeof(附件目录), "%s/.agent/attachments",
                   工作区) < (int)sizeof(附件目录));
    ag_error 错误;
    清空错误(&错误);
    CHECK(创建目录(附件目录, &错误));

    char 相对路径[PATH_MAX];
    char 绝对路径[PATH_MAX];
    CHECK(snprintf(相对路径, sizeof(相对路径),
                   ".agent/attachments/note.txt") <
          (int)sizeof(相对路径));
    CHECK(snprintf(绝对路径, sizeof(绝对路径), "%s/%s", 工作区,
                   相对路径) < (int)sizeof(绝对路径));
    CHECK(测试写文件(绝对路径, "hello attachment\nsecond line\n"));

    ag_attachment 相对附件 = {
        .路径 = 相对路径,
        .MIME = "text/plain",
    };
    ag_buf 文本;
    初始化缓冲(&文本);
    CHECK(读取附件文本(工作区, &相对附件, &文本, 1024));
    CHECK_STR_EQ(文本.数据, "hello attachment\nsecond line\n");
    释放缓冲(&文本);

    char 绝对另一目录[PATH_MAX];
    CHECK(realpath(另一目录, 绝对另一目录) != NULL);
    char 外部文件[PATH_MAX];
    CHECK(snprintf(外部文件, sizeof(外部文件), "%s/outside.txt",
                   绝对另一目录) < (int)sizeof(外部文件));
    CHECK(测试写文件(外部文件, "outside workspace"));
    ag_attachment 绝对附件 = {
        .路径 = 外部文件,
        .MIME = "text/plain",
    };
    初始化缓冲(&文本);
    CHECK(读取附件文本("/nonexistent", &绝对附件, &文本, 1024));
    CHECK_STR_EQ(文本.数据, "outside workspace");
    释放缓冲(&文本);

    char *Base64 = NULL;
    size_t Base64长度 = 0;
    CHECK(读取附件Base64("/nonexistent", &绝对附件, &Base64,
                         &Base64长度));
    CHECK(Base64);
    CHECK(Base64长度 > 0);
    free(Base64);

    const char 二进制[] = {'a', '\0', 'b'};
    清空错误(&错误);
    CHECK(原子写文件(外部文件, 二进制, sizeof(二进制), &错误));
    初始化缓冲(&文本);
    CHECK(!读取附件文本("/nonexistent", &绝对附件, &文本, 1024));
    释放缓冲(&文本);

    递归删除测试目录(工作区);
    递归删除测试目录(另一目录);
    free(工作区);
    free(另一目录);
    return 0;
}
