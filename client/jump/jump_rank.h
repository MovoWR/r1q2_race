#ifndef R1Q2_JUMP_RANK_H
#define R1Q2_JUMP_RANK_H

#include "rank_color_data.h"

void CL_JumpRankInit (void);
void CL_JumpRankRun (void);
void CL_JumpRankBeforeConnect (void);
void CL_JumpRankShutdown (void);

bool CL_JumpRankColors (void);
bool CL_JumpRankName (const char *name, uint32_t *color);
bool CL_JumpRankLayout (const char *text, bool next_map, rank_color_span_t *span);
bool CL_JumpRankMessage (const char *text, rank_color_span_t *span);
bool CL_JumpRankChat (const char *text, rank_color_span_t *span);

#endif
