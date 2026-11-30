#include "ui_diff.h"

#include "test_common.h"

#include <stdlib.h>
#include <string.h>

int main(void)
{
    const char *原始 =
        "--- a/file.txt\n"
        "+++ b/file.txt\n"
        "@@ -1 +1 @@\n"
        "-hello from android agxnt\n"
        "+hello from android agent\n";
    ui_text_span *高亮 = NULL;
    size_t 高亮数量 = 0;
    char *显示 = 生成差异显示(原始, &高亮, &高亮数量);
    CHECK(显示 != NULL);
    CHECK(strstr(显示, "file.txt  +1 -1") != NULL);
    CHECK(strstr(显示, "--- a/") == NULL);
    CHECK(strstr(显示, "@@") == NULL);
    CHECK(strstr(显示, "- hello from android agxnt") != NULL);
    CHECK(strstr(显示, "+ hello from android agent") != NULL);
    CHECK(高亮 != NULL);
    CHECK(高亮数量 >= 2);
    bool 有新增片段 = false;
    bool 有删除片段 = false;
    for (size_t 索引 = 0; 索引 < 高亮数量; 索引++) {
        if (高亮[索引].类型 == 1 && 高亮[索引].长度 == 1) {
            有新增片段 = true;
        }
        if (高亮[索引].类型 == 2 && 高亮[索引].长度 == 1) {
            有删除片段 = true;
        }
    }
    CHECK(有新增片段);
    CHECK(有删除片段);
    free(高亮);
    free(显示);
    return 0;
}
