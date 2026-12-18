/* Global Jump rank data from Q2PRO Race, commit 5396640e1b7f6f627bc66ce7b459d3d8e3eb69eb. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RANK_COLOR_JSON_LIMIT (1024 * 1024)
#define RANK_COLOR_PLAYER_LIMIT 1000
#define RANK_COLOR_NAME_LIMIT 256

typedef struct rank_color_table_s rank_color_table_t;

enum {
    RANK_STAT_SCORE       = 1U << 0,
    RANK_STAT_SCORE_RANK  = 1U << 1,
    RANK_STAT_POINTS      = 1U << 2,
    RANK_STAT_POINTS_RANK = 1U << 3,
    RANK_STAT_MAPS        = 1U << 4,
    RANK_STAT_MAP_RANK    = 1U << 5,
    RANK_STAT_FIRSTS      = 1U << 6,
    RANK_STAT_SECONDS     = 1U << 7,
    RANK_STAT_THIRDS      = 1U << 8
};

typedef struct {
    unsigned present;
    unsigned score; // Percentage in hundredths: 51.68% is 5168.
    unsigned score_rank;
    unsigned points;
    unsigned points_rank;
    unsigned maps;
    unsigned map_rank;
    unsigned firsts, seconds, thirds;
} rank_color_stats_t;

typedef struct {
    const char *name;
    unsigned rank;
    uint32_t color; // Zero preserves high-bit glyphs in the console.
    rank_color_stats_t stats;
} rank_color_entry_t;

typedef struct {
    size_t start, length;
    uint32_t color;
} rank_color_span_t;

rank_color_table_t *RankColor_Parse(const char *json, size_t length);
void RankColor_Free(rank_color_table_t *table);
size_t RankColor_Count(const rank_color_table_t *table);
// Entries are sorted by rank and then name; name remains owned by the table.
bool RankColor_Entry(const rank_color_table_t *table, size_t index, rank_color_entry_t *entry);
uint32_t RankColor_ForRank(unsigned rank);
bool RankColor_Name(const rank_color_table_t *table, const char *name, uint32_t *color);
// Recognizes a complete sender name in public, team or received private chat.
bool RankColor_ChatName(const char *text, const char *name, size_t *start);
bool RankColor_MessageName(const char *text, char *name, size_t size, size_t *start);

// next_map must only be set for the recognized next-map stat/configstring pair.
bool RankColor_Layout(const rank_color_table_t *table, const char *text,
                      bool next_map, rank_color_span_t *span);
