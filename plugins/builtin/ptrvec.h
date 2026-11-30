#ifndef AGENT_PTRVEC_H
#define AGENT_PTRVEC_H

/* 插件内部的轻量指针向量：只管理指针数组，不拥有元素。 */

#include "插件宿主/util.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

typedef struct ag_ptrvec {
    void **项目;
    size_t 长度;
    size_t 容量;
} ag_ptrvec;

static inline void 初始化指针向量(ag_ptrvec *列表)
{
    if (!列表) {
        return;
    }
    列表->项目 = NULL;
    列表->长度 = 0;
    列表->容量 = 0;
}

static inline bool 确保指针向量容量(ag_ptrvec *列表, size_t 需要)
{
    if (!列表) {
        return false;
    }
    if (需要 <= 列表->容量) {
        return true;
    }
    size_t 容量 = 列表->容量 ? 列表->容量 : 8;
    while (容量 < 需要) {
        容量 *= 2;
    }
    void **项目 = 重新分配内存(列表->项目, 容量 * sizeof(*项目));
    if (!项目) {
        return false;
    }
    列表->项目 = 项目;
    列表->容量 = 容量;
    return true;
}

static inline bool 压入指针向量(ag_ptrvec *列表, void *项目)
{
    if (!列表 || !确保指针向量容量(列表, 列表->长度 + 1)) {
        return false;
    }
    列表->项目[列表->长度++] = 项目;
    return true;
}

static inline void 释放指针向量(ag_ptrvec *列表)
{
    if (!列表) {
        return;
    }
    free(列表->项目);
    列表->项目 = NULL;
    列表->长度 = 0;
    列表->容量 = 0;
}

#endif
