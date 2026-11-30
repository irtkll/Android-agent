#include "插件宿主/util.h"
#include "sse.h"
#include "test_common.h"

#include <stdlib.h>

typedef struct events {
    char **项目;
    size_t 数量;
    size_t 容量;
} events;

static void 事件回调(void *用户, char *数据, size_t 长度)
{
    events *ev = (events *)用户;
    if (ev->数量 == ev->容量) {
        size_t 容量 = ev->容量 ? ev->容量 * 2 : 8;
        char **项目 = 重新分配内存(ev->项目, 容量 * sizeof(char *));
        if (!项目) {
            return;
        }
        ev->项目 = 项目;
        ev->容量 = 容量;
    }
    ev->项目[ev->数量++] = 复制文本长度(数据, 长度);
}

int main(void)
{
    ag_sse SSE;
    初始化SSE(&SSE);
    events ev = {0};
    const char *片段列表[] = {
        "data: {\"a\":",
        "1}\n\n",
        "data: hello\n",
        "data: world\n\n",
        ": comment\n\n",
        "event: x\n",
        "data: [DONE]",
        "\n\n",
    };
    for (size_t 索引 = 0; 索引 < AG_ARRAY_LEN(片段列表); 索引++) {
        CHECK(SSE输入(&SSE, 片段列表[索引], strlen(片段列表[索引]), 事件回调, &ev));
    }
    CHECK(ev.数量 == 3);
    CHECK_STR_EQ(ev.项目[0], "{\"a\":1}");
    CHECK_STR_EQ(ev.项目[1], "hello\nworld");
    CHECK_STR_EQ(ev.项目[2], "[DONE]");

    for (size_t 索引 = 0; 索引 < ev.数量; 索引++) {
        free(ev.项目[索引]);
    }
    free(ev.项目);
    释放SSE(&SSE);
    printf("test_sse: ok\n");
    return 0;
}
