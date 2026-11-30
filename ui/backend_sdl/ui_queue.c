#include "ui_queue.h"

#include "插件宿主/util.h"

#include <stdlib.h>
#include <string.h>

static char *可空复制(const char *文本)
{
    return 文本 ? 复制文本(文本) : NULL;
}

bool 事件队列初始化(ui_queue *队列)
{
    if (!队列) {
        return false;
    }
    memset(队列, 0, sizeof(*队列));
    队列->锁 = SDL_CreateMutex();
    return 队列->锁 != NULL;
}

void 事件释放(ui_event *事件)
{
    if (!事件) {
        return;
    }
    free(事件->文本);
    free(事件->工具名);
    free(事件->参数);
    free(事件->结果);
    memset(事件, 0, sizeof(*事件));
}

void 事件队列销毁(ui_queue *队列)
{
    if (!队列) {
        return;
    }
    if (队列->锁) {
        SDL_LockMutex(队列->锁);
    }
    ui_event *当前 = 队列->头;
    while (当前) {
        ui_event *下一个 = 当前->下一个;
        事件释放(当前);
        free(当前);
        当前 = 下一个;
    }
    队列->头 = NULL;
    队列->尾 = NULL;
    if (队列->锁) {
        SDL_UnlockMutex(队列->锁);
        SDL_DestroyMutex(队列->锁);
        队列->锁 = NULL;
    }
}

static bool 追加文本(ui_event *目标, const char *文本)
{
    if (!文本 || !*文本) {
        return true;
    }
    size_t 旧长 = 目标->文本 ? strlen(目标->文本) : 0;
    size_t 新长 = strlen(文本);
    char *合并 = 重新分配内存(目标->文本, 旧长 + 新长 + 1);
    if (!合并) {
        return false;
    }
    memcpy(合并 + 旧长, 文本, 新长 + 1);
    目标->文本 = 合并;
    return true;
}

bool 事件入队(ui_queue *队列, const ui_event *事件)
{
    if (!队列 || !事件 || !队列->锁) {
        return false;
    }
    SDL_LockMutex(队列->锁);
    bool 可合并 = (事件->类型 == UI_EV_TEXT || 事件->类型 == UI_EV_REASONING) &&
                  队列->尾 && 队列->尾->类型 == 事件->类型 &&
                  事件->工具名 == NULL;
    if (可合并) {
        bool 成功 = 追加文本(队列->尾, 事件->文本);
        SDL_UnlockMutex(队列->锁);
        return 成功;
    }

    ui_event *副本 = calloc(1, sizeof(*副本));
    if (!副本) {
        SDL_UnlockMutex(队列->锁);
        return false;
    }
    副本->类型 = 事件->类型;
    副本->步骤 = 事件->步骤;
    副本->状态码 = 事件->状态码;
    副本->是否错误 = 事件->是否错误;
    副本->用量 = 事件->用量;
    副本->文本 = 可空复制(事件->文本);
    副本->工具名 = 可空复制(事件->工具名);
    副本->参数 = 可空复制(事件->参数);
    副本->结果 = 可空复制(事件->结果);
    if ((事件->文本 && !副本->文本) || (事件->工具名 && !副本->工具名) ||
        (事件->参数 && !副本->参数) || (事件->结果 && !副本->结果)) {
        事件释放(副本);
        free(副本);
        SDL_UnlockMutex(队列->锁);
        return false;
    }
    if (队列->尾) {
        队列->尾->下一个 = 副本;
    } else {
        队列->头 = 副本;
    }
    队列->尾 = 副本;
    SDL_UnlockMutex(队列->锁);
    return true;
}

bool 事件出队(ui_queue *队列, ui_event *事件)
{
    if (!队列 || !事件 || !队列->锁) {
        return false;
    }
    SDL_LockMutex(队列->锁);
    ui_event *头 = 队列->头;
    if (!头) {
        SDL_UnlockMutex(队列->锁);
        return false;
    }
    队列->头 = 头->下一个;
    if (!队列->头) {
        队列->尾 = NULL;
    }
    *事件 = *头;
    事件->下一个 = NULL;
    free(头);
    SDL_UnlockMutex(队列->锁);
    return true;
}
