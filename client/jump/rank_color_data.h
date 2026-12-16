/* Global Jump rank data from Q2PRO Race, commit 5396640e1b7f6f627bc66ce7b459d3d8e3eb69eb. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RANK_COLOR_JSON_LIMIT (1024 * 1024)
#define RANK_COLOR_PLAYER_LIMIT 1000
#define RANK_COLOR_NAME_LIMIT 256

typedef struct rank_color_table_s rank_color_table_t;

typedef struct {
    size_t start, length;
    uint32_t color;
} rank_color_span_t;

rank_color_table_t *RankColor_Parse(const char *json, size_t length);
void RankColor_Free(rank_color_table_t *table);
size_t RankColor_Count(const rank_color_table_t *table);
bool RankColor_Name(const rank_color_table_t *table, const char *name, uint32_t *color);
// Recognizes a complete sender name in public, team or received private chat.
bool RankColor_ChatName(const char *text, const char *name, size_t *start);
bool RankColor_MessageName(const char *text, char *name, size_t size, size_t *start);

// next_map must only be set for the recognized next-map stat/configstring pair.
bool RankColor_Layout(const rank_color_table_t *table, const char *text,
                      bool next_map, rank_color_span_t *span);
