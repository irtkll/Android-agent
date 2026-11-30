#include "ui_internal.h"

#include "插件宿主/util.h"

#include <stdlib.h>
#include <string.h>

void 输入框初始化(输入框 *框, const char *初始)
{
    if (!框) {
        return;
    }
    memset(框, 0, sizeof(*框));
    输入框设置(框, 初始 ? 初始 : "");
}

void 输入框销毁(输入框 *框)
{
    if (!框) {
        return;
    }
    free(框->文本);
    memset(框, 0, sizeof(*框));
}

static bool 输入框扩容(输入框 *框, size_t 需要)
{
    if (需要 <= 框->容量) {
        return true;
    }
    size_t 容量 = 框->容量 ? 框->容量 : 64;
    while (容量 < 需要) {
        容量 *= 2;
    }
    char *文本 = 重新分配内存(框->文本, 容量);
    if (!文本) {
        return false;
    }
    框->文本 = 文本;
    框->容量 = 容量;
    return true;
}

void 输入框设置(输入框 *框, const char *文本)
{
    if (!框) {
        return;
    }
    if (!文本) {
        文本 = "";
    }
    size_t 长度 = strlen(文本);
    if (!输入框扩容(框, 长度 + 1)) {
        return;
    }
    memcpy(框->文本, 文本, 长度 + 1);
    框->长度 = 长度;
    框->光标 = 长度;
}

void 输入框插入(输入框 *框, const char *文本)
{
    if (!框 || !文本 || !*文本) {
        return;
    }
    /* 单行输入：换行由上层转为发送动作。 */
    size_t 插入长度 = 0;
    while (文本[插入长度]) {
        if (文本[插入长度] != '\n' && 文本[插入长度] != '\r') {
            插入长度++;
        } else {
            break;
        }
    }
    if (插入长度 == 0) {
        return;
    }
    if (!输入框扩容(框, 框->长度 + 插入长度 + 1)) {
        return;
    }
    memmove(框->文本 + 框->光标 + 插入长度, 框->文本 + 框->光标,
            框->长度 - 框->光标 + 1);
    memcpy(框->文本 + 框->光标, 文本, 插入长度);
    框->长度 += 插入长度;
    框->光标 += 插入长度;
}

bool 输入框退格(输入框 *框)
{
    if (!框 || 框->光标 == 0) {
        return false;
    }
    size_t 之前 = (size_t)UTF8前一个(框->文本, 框->光标);
    memmove(框->文本 + 之前, 框->文本 + 框->光标,
            框->长度 - 框->光标 + 1);
    框->长度 -= 框->光标 - 之前;
    框->光标 = 之前;
    return true;
}

bool 输入框删除(输入框 *框)
{
    if (!框 || 框->光标 >= 框->长度) {
        return false;
    }
    uint32_t 码点 = 0;
    int 步长 = UTF8解码(框->文本 + 框->光标, 框->长度 - 框->光标,
                              &码点);
    if (步长 <= 0) {
        return false;
    }
    memmove(框->文本 + 框->光标, 框->文本 + 框->光标 + 步长,
            框->长度 - 框->光标 - (size_t)步长 + 1);
    框->长度 -= (size_t)步长;
    return true;
}

void 输入框左移(输入框 *框)
{
    if (框 && 框->光标 > 0) {
        框->光标 = (size_t)UTF8前一个(框->文本, 框->光标);
    }
}

void 输入框右移(输入框 *框)
{
    if (!框 || 框->光标 >= 框->长度) {
        return;
    }
    uint32_t 码点 = 0;
    int 步长 = UTF8解码(框->文本 + 框->光标, 框->长度 - 框->光标,
                              &码点);
    if (步长 > 0) {
        框->光标 += (size_t)步长;
    }
}

void 输入框行首(输入框 *框)
{
    if (框) {
        框->光标 = 0;
    }
}

void 输入框行尾(输入框 *框)
{
    if (框) {
        框->光标 = 框->长度;
    }
}

void 输入框粘贴(输入框 *框, const char *文本)
{
    输入框插入(框, 文本 ? 文本 : "");
}
