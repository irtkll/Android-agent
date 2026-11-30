#include "diff.h"
#include "test_common.h"

#include <stdlib.h>
#include <string.h>

int main(void)
{
    char *差异 = 生成统一差异("one\ntwo\nthree\n", 14,
                             "one\nchanged\nthree\n", 18,
                             "file.txt", 4096);
    CHECK(差异 != NULL);
    CHECK(strstr(差异, "--- a/file.txt") != NULL);
    CHECK(strstr(差异, "+++ b/file.txt") != NULL);
    CHECK(strstr(差异, "@@") != NULL);
    CHECK(strstr(差异, "-two") != NULL);
    CHECK(strstr(差异, "+changed") != NULL);
    free(差异);

    差异 = 生成统一差异("same\n", 5, "same\n", 5, "file.txt", 4096);
    CHECK(差异 == NULL);

    差异 = 生成统一差异("", 0, "new\n", 4, "new.txt", 4096);
    CHECK(差异 != NULL);
    CHECK(strstr(差异, "+new") != NULL);
    free(差异);

    size_t 增加 = 0;
    size_t 删除 = 0;
    CHECK(统计统一差异行("one\ntwo\nthree\n", 14,
                         "one\nchanged\nthree\n", 18,
                         &增加, &删除));
    CHECK(增加 == 1 && 删除 == 1);

    CHECK(统计统一差异行("same\n", 5, "same\n", 5, &增加, &删除));
    CHECK(增加 == 0 && 删除 == 0);

    CHECK(统计统一差异行("", 0, "new\n", 4, &增加, &删除));
    CHECK(增加 == 1 && 删除 == 0);

    CHECK(统计统一差异行("a\n", 2, "a", 1, &增加, &删除));
    CHECK(增加 == 1 && 删除 == 1);

    CHECK(统计统一差异行("a\nb\n", 4, "a\nc\nb\n", 6,
                         &增加, &删除));
    CHECK(增加 == 1 && 删除 == 0);

    CHECK(统计统一差异行("a\nc\nb\n", 6, "a\nb\n", 4,
                         &增加, &删除));
    CHECK(增加 == 0 && 删除 == 1);

    const size_t 行数 = 60000;
    char *旧大文件 = malloc(行数 * 2);
    char *新大文件 = malloc(行数 * 2 + 2);
    CHECK(旧大文件 != NULL && 新大文件 != NULL);
    if (旧大文件 && 新大文件) {
        for (size_t 索引 = 0; 索引 < 行数; 索引++) {
            旧大文件[索引 * 2] = 'x';
            旧大文件[索引 * 2 + 1] = '\n';
        }
        memcpy(新大文件, 旧大文件, 行数 * 2);
        memcpy(新大文件 + 行数 * 2, "y\n", 2);
        CHECK(统计统一差异行(旧大文件, 行数 * 2,
                             新大文件, 行数 * 2 + 2,
                             &增加, &删除));
        CHECK(增加 == 1 && 删除 == 0);
    }
    free(旧大文件);
    free(新大文件);
    return 0;
}
