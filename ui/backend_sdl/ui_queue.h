#ifndef AGENT_UI_QUEUE_H
#define AGENT_UI_QUEUE_H

#include "agent/agent.h"

#include <SDL3/SDL.h>

#include <stdbool.h>

typedef enum ui_event_type {
    UI_EV_TURN_START = 0,
    UI_EV_TEXT,
    UI_EV_REASONING,
    UI_EV_TOOL_START,
    UI_EV_TOOL_END,
    UI_EV_ERROR,
    UI_EV_CANCELLED,
    UI_EV_TURN_DONE,
    UI_EV_PERMISSION,
    UI_EV_FILE_DIFF,
    UI_EV_USAGE,
} ui_event_type;

typedef struct ui_event {
    ui_event_type 类型;
    int 步骤;
    int 状态码;
    char *文本;
    char *工具名;
    char *参数;
    char *结果;
    ag_usage 用量;
    bool 是否错误;
    struct ui_event *下一个;
} ui_event;

typedef struct ui_queue {
    SDL_Mutex *锁;
    ui_event *头;
    ui_event *尾;
} ui_queue;

bool 事件队列初始化(ui_queue *队列);
void 事件队列销毁(ui_queue *队列);
bool 事件入队(ui_queue *队列, const ui_event *事件);
bool 事件出队(ui_queue *队列, ui_event *事件);
void 事件释放(ui_event *事件);

#endif
