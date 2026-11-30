#ifndef AGENT_UI_DIFF_H
#define AGENT_UI_DIFF_H

#include "ui_plugin.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Convert a raw unified diff into a compact display form with path and stats.
 * The returned text owns no spans; *高亮 receives a separately allocated array
 * of byte ranges in the returned text.
 */
char *生成差异显示(const char *统一差异, ui_text_span **高亮,
                   size_t *高亮数量);

#ifdef __cplusplus
}
#endif

#endif
