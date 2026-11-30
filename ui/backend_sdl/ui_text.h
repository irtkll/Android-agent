#ifndef AGENT_UI_TEXT_H
#define AGENT_UI_TEXT_H

#include "ui_font.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct ui_layout {
    size_t *行起点;
    size_t *行长;
    size_t 行数;
    size_t 容量;
    float 高度;
    float 最大宽度;
} ui_layout;

void 初始化布局(ui_layout *布局);
void 释放布局(ui_layout *布局);
bool 构建布局(ui_layout *布局, ui_font *字体, const char *文本,
              size_t 长度, float 最大宽度);

#endif
