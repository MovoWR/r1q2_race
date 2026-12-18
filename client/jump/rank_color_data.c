/* Global Jump rank data from Q2PRO Race, commit 5396640e1b7f6f627bc66ce7b459d3d8e3eb69eb. */
#include "rank_color_data.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char name[RANK_COLOR_NAME_LIMIT + 1];
    size_t length;
    unsigned rank;
    bool ascii;
    rank_color_stats_t stats;
} rank_color_player_t;

struct rank_color_table_s {
    size_t count;
    rank_color_player_t players[RANK_COLOR_PLAYER_LIMIT];
};

typedef struct {
    const unsigned char *cursor, *end;
} rank_json_t;

static void SkipSpace(rank_json_t *json)
{
    while (json->cursor < json->end &&
           (*json->cursor == ' ' || *json->cursor == '\t' ||
            *json->cursor == '\r' || *json->cursor == '\n'))
        json->cursor++;
}

static bool Consume(rank_json_t *json, unsigned char c)
{
    SkipSpace(json);
    if (json->cursor == json->end || *json->cursor != c)
        return false;
    json->cursor++;
    return true;
}

static bool Hex4(rank_json_t *json, unsigned *value)
{
    unsigned result = 0;
    if (json->end - json->cursor < 4)
        return false;
    for (unsigned i = 0; i < 4; i++) {
        unsigned c = *json->cursor++;
        if (c >= '0' && c <= '9')
            c -= '0';
        else if (c >= 'a' && c <= 'f')
            c -= 'a' - 10;
        else if (c >= 'A' && c <= 'F')
            c -= 'A' - 10;
        else
            return false;
        result = result * 16 + c;
    }
    *value = result;
    return true;
}

static void StringByte(char *out, size_t capacity, size_t *length, unsigned c)
{
    if (*length < capacity)
        out[*length] = (char)c;
    (*length)++;
}

// Decode escapes and validate UTF-8 even for fields that are not used. A short
// output buffer does not skip validation; callers check the complete length.
static bool String(rank_json_t *json, char *out, size_t capacity, size_t *length)
{
    if (!Consume(json, '"'))
        return false;
    *length = 0;
    while (json->cursor < json->end) {
        unsigned c = *json->cursor++;
        if (c == '"')
            return true;
        if (c < 32)
            return false;
        if (c == '\\') {
            if (json->cursor == json->end)
                return false;
            c = *json->cursor++;
            switch (c) {
            case '"': case '\\': case '/':
                break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u':
                if (!Hex4(json, &c))
                    return false;
                if (c >= 0xd800 && c <= 0xdbff) {
                    unsigned low;
                    if (json->end - json->cursor < 6 ||
                        json->cursor[0] != '\\' || json->cursor[1] != 'u')
                        return false;
                    json->cursor += 2;
                    if (!Hex4(json, &low) || low < 0xdc00 || low > 0xdfff)
                        return false;
                    c = 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
                } else if (c >= 0xdc00 && c <= 0xdfff) {
                    return false;
                }
                if (c >= 0x10000) {
                    StringByte(out, capacity, length, 0xf0 | (c >> 18));
                    StringByte(out, capacity, length, 0x80 | ((c >> 12) & 63));
                    StringByte(out, capacity, length, 0x80 | ((c >> 6) & 63));
                    c = 0x80 | (c & 63);
                } else if (c >= 0x800) {
                    StringByte(out, capacity, length, 0xe0 | (c >> 12));
                    StringByte(out, capacity, length, 0x80 | ((c >> 6) & 63));
                    c = 0x80 | (c & 63);
                } else if (c >= 0x80) {
                    StringByte(out, capacity, length, 0xc0 | (c >> 6));
                    c = 0x80 | (c & 63);
                }
                break;
            default:
                return false;
            }
        } else if (c >= 0x80) {
            unsigned codepoint, bytes, minimum;
            if (c >= 0xc2 && c <= 0xdf) {
                codepoint = c & 31;
                bytes = 1;
                minimum = 0x80;
            } else if (c >= 0xe0 && c <= 0xef) {
                codepoint = c & 15;
                bytes = 2;
                minimum = 0x800;
            } else if (c >= 0xf0 && c <= 0xf4) {
                codepoint = c & 7;
                bytes = 3;
                minimum = 0x10000;
            } else {
                return false;
            }
            StringByte(out, capacity, length, c);
            while (bytes--) {
                if (json->cursor == json->end)
                    return false;
                c = *json->cursor++;
                if ((c & 0xc0) != 0x80)
                    return false;
                codepoint = (codepoint << 6) | (c & 63);
                StringByte(out, capacity, length, c);
            }
            if (codepoint < minimum || codepoint > 0x10ffff ||
                (codepoint >= 0xd800 && codepoint <= 0xdfff))
                return false;
            continue;
        }
        StringByte(out, capacity, length, c);
    }
    return false;
}

static bool Digit(unsigned c)
{
    return c >= '0' && c <= '9';
}

static bool Number(rank_json_t *json)
{
    const unsigned char *p = json->cursor;
    if (p < json->end && *p == '-')
        p++;
    if (p == json->end || !Digit(*p))
        return false;
    if (*p++ != '0')
        while (p < json->end && Digit(*p))
            p++;
    if (p < json->end && *p == '.') {
        if (++p == json->end || !Digit(*p))
            return false;
        while (p < json->end && Digit(*p))
            p++;
    }
    if (p < json->end && (*p == 'e' || *p == 'E')) {
        p++;
        if (p < json->end && (*p == '+' || *p == '-'))
            p++;
        if (p == json->end || !Digit(*p))
            return false;
        while (p < json->end && Digit(*p))
            p++;
    }
    json->cursor = p;
    return true;
}

static bool SkipValue(rank_json_t *json, unsigned depth)
{
    size_t length;
    SkipSpace(json);
    if (depth > 32 || json->cursor == json->end)
        return false;
    unsigned c = *json->cursor;
    if (c == '"')
        return String(json, NULL, 0, &length);
    if (c == '{' || c == '[') {
        unsigned close = c == '{' ? '}' : ']';
        json->cursor++;
        if (Consume(json, (unsigned char)close))
            return true;
        do {
            if (c == '{' && (!String(json, NULL, 0, &length) || !Consume(json, ':')))
                return false;
            if (!SkipValue(json, depth + 1))
                return false;
            if (Consume(json, (unsigned char)close))
                return true;
        } while (Consume(json, ','));
        return false;
    }
    const char *literal = c == 't' ? "true" : c == 'f' ? "false" : c == 'n' ? "null" : NULL;
    if (literal) {
        size_t size = strlen(literal);
        if ((size_t)(json->end - json->cursor) < size || memcmp(json->cursor, literal, size))
            return false;
        json->cursor += size;
        return true;
    }
    return Number(json);
}

static bool StatValue(rank_json_t *json, unsigned *result, bool percentage)
{
    char text[RANK_COLOR_NAME_LIMIT];
    const unsigned char *start;
    size_t length;

    SkipSpace(json);
    if (json->cursor < json->end && *json->cursor == '"') {
        if (!String(json, text, sizeof(text), &length) || length > sizeof(text))
            return false;
        start = (const unsigned char *)text;
        if (percentage && length && start[length - 1] == '%')
            length--;
    } else {
        start = json->cursor;
        if (!Number(json))
            return false;
        length = (size_t)(json->cursor - start);
    }
    if (!length || !Digit(start[0]))
        return false;

    unsigned value = 0, decimals = 0;
    bool fraction = false;
    for (size_t i = 0; i < length; i++) {
        if (percentage && !fraction && start[i] == '.') {
            fraction = true;
            continue;
        }
        if (!Digit(start[i]) || (fraction && ++decimals > 2))
            return false;
        unsigned digit = start[i] - '0';
        if (value > (UINT_MAX - digit) / 10)
            return false;
        value = value * 10 + digit;
    }
    if (fraction && !decimals)
        return false;
    if (percentage) {
        while (decimals++ < 2) {
            if (value > UINT_MAX / 10)
                return false;
            value *= 10;
        }
    }
    *result = value;
    return true;
}

static bool Statistic(rank_json_t *json, const char *key, size_t length,
                      rank_color_stats_t *stats)
{
    const struct {
        const char *name;
        unsigned flag;
        unsigned *value;
    } fields[] = {
        { "score",       RANK_STAT_SCORE,       &stats->score },
        { "score_rank",  RANK_STAT_SCORE_RANK,  &stats->score_rank },
        { "points",      RANK_STAT_POINTS,      &stats->points },
        { "points_rank", RANK_STAT_POINTS_RANK, &stats->points_rank },
        { "maps",        RANK_STAT_MAPS,        &stats->maps },
        { "map_rank",    RANK_STAT_MAP_RANK,    &stats->map_rank },
        { "1st",         RANK_STAT_FIRSTS,      &stats->firsts },
        { "2nd",         RANK_STAT_SECONDS,     &stats->seconds },
        { "3rd",         RANK_STAT_THIRDS,      &stats->thirds }
    };

    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        if (length != strlen(fields[i].name) || memcmp(key, fields[i].name, length))
            continue;
        if ((stats->present & fields[i].flag) ||
            !StatValue(json, fields[i].value, fields[i].flag == RANK_STAT_SCORE))
            return false;
        stats->present |= fields[i].flag;
        return true;
    }
    return SkipValue(json, 1);
}

uint32_t RankColor_ForRank(unsigned rank)
{
    if (!rank) return 0;
    // Native MakeColor ordering: the least significant byte is red.
    if (rank <= 3)  return UINT32_C(0xff00ffff);
    if (rank <= 15) return UINT32_C(0xff008cff);
    if (rank <= 30) return UINT32_C(0xffff00ff);
    if (rank <= 50) return UINT32_C(0xffffaf00);
    if (rank <= 75) return UINT32_C(0xff90ee90);
    return UINT32_C(0xffffffff);
}

static bool Player(rank_json_t *json, rank_color_player_t *player)
{
    bool have_name = false, have_rank = false;
    if (!Consume(json, '{'))
        return false;
    do {
        char key[11];
        size_t length;
        if (!String(json, key, sizeof(key), &length) || !Consume(json, ':'))
            return false;
        if (length == 6 && !memcmp(key, "player", 6)) {
            if (have_name || !String(json, player->name, sizeof(player->name) - 1, &length) ||
                !length || length > RANK_COLOR_NAME_LIMIT)
                return false;
            player->length = length;
            player->name[length] = 0;
            player->ascii = true;
            for (size_t i = 0; i < length; i++) {
                unsigned c = (unsigned char)player->name[i];
                if (c < 32 || c == 127)
                    return false;
                if (c > 126)
                    player->ascii = false;
            }
            have_name = true;
        } else if (length == 4 && !memcmp(key, "Rank", 4)) {
            if (have_rank || !StatValue(json, &player->rank, false) || !player->rank)
                return false;
            have_rank = true;
        } else if (!Statistic(json, key, length, &player->stats)) {
            return false;
        }
        if (Consume(json, '}'))
            return have_name && have_rank;
    } while (Consume(json, ','));
    return false;
}

static int ComparePlayers(const void *a, const void *b)
{
    const rank_color_player_t *player_a = a, *player_b = b;
    if (player_a->rank < player_b->rank)
        return -1;
    if (player_a->rank > player_b->rank)
        return 1;
    return strcmp(player_a->name, player_b->name);
}

rank_color_table_t *RankColor_Parse(const char *text, size_t length)
{
    if (!text || !length || length > RANK_COLOR_JSON_LIMIT)
        return NULL;
    rank_json_t json = { (const unsigned char *)text, (const unsigned char *)text + length };
    if (!Consume(&json, '['))
        return NULL;
    rank_color_table_t *table = calloc(1, sizeof(*table));
    if (!table)
        return NULL;
    if (!Consume(&json, ']')) {
        do {
            if (table->count == RANK_COLOR_PLAYER_LIMIT ||
                !Player(&json, &table->players[table->count]))
                goto fail;
            for (size_t i = 0; i < table->count; i++)
                if (!strcmp(table->players[i].name, table->players[table->count].name))
                    goto fail;
            table->count++;
            if (Consume(&json, ']'))
                break;
            if (!Consume(&json, ','))
                goto fail;
        } while (true);
    }
    SkipSpace(&json);
    if (json.cursor == json.end) {
        qsort(table->players, table->count, sizeof(table->players[0]), ComparePlayers);
        return table;
    }
fail:
    free(table);
    return NULL;
}

void RankColor_Free(rank_color_table_t *table)
{
    free(table);
}

size_t RankColor_Count(const rank_color_table_t *table)
{
    return table ? table->count : 0;
}

bool RankColor_Entry(const rank_color_table_t *table, size_t index, rank_color_entry_t *entry)
{
    if (!table || !entry || index >= table->count)
        return false;
    const rank_color_player_t *player = &table->players[index];
    entry->name = player->name;
    entry->rank = player->rank;
    entry->color = player->ascii ? RankColor_ForRank(player->rank) : 0;
    entry->stats = player->stats;
    return true;
}

static unsigned Fold(unsigned c)
{
    return c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c;
}

static bool NameLength(const char *name, size_t *length)
{
    if (!name)
        return false;
    for (*length = 0; name[*length]; (*length)++) {
        unsigned c = (unsigned char)name[*length] & 127;
        if (*length == RANK_COLOR_NAME_LIMIT || c < 32 || c > 126)
            return false;
    }
    return *length != 0;
}

static bool Prefix(const char *text, const char *prefix);

bool RankColor_ChatName(const char *text, const char *name, size_t *start)
{
    static const struct {
        const char *prefix, *suffix;
        bool private_message;
    } formats[] = {
        { "", ": ", false },
        { "(", "): ", false },
        { "[PM->", ": ", true }
    };
    size_t length, text_length, leading;

    if (!text || !start || !NameLength(name, &length))
        return false;
    leading = *text == 1 || *text == 2;
    text += leading;
    text_length = strlen(text);
    if (text_length && text[text_length - 1] == '\n') {
        text_length--;
        if (text_length && text[text_length - 1] == '\r')
            text_length--;
    }
    for (size_t i = 0; i < text_length; i++)
        if (text[i] == '\n' || text[i] == '\r')
            return false;

    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
        size_t prefix = strlen(formats[i].prefix);
        size_t suffix = strlen(formats[i].suffix);
        size_t j;

        if (text_length < prefix + length + suffix ||
            !Prefix(text, formats[i].prefix))
            continue;
        for (j = 0; j < length; j++)
            if (((unsigned char)text[prefix + j] & 127) !=
                ((unsigned char)name[j] & 127))
                break;
        if (j != length ||
            !Prefix(text + prefix + length, formats[i].suffix))
            continue;
        if (formats[i].private_message &&
            (text_length == prefix + length + suffix ||
             ((unsigned char)text[text_length - 1] & 127) != ']'))
            continue;
        *start = leading + prefix;
        return true;
    }
    return false;
}

bool RankColor_Name(const rank_color_table_t *table, const char *name, uint32_t *color)
{
    size_t length;
    if (!table || !color || !NameLength(name, &length))
        return false;
    for (unsigned pass = 0; pass < 2; pass++) {
        const rank_color_player_t *match = NULL;
        for (size_t i = 0; i < table->count; i++) {
            const rank_color_player_t *player = &table->players[i];
            if (!player->ascii || player->length != length)
                continue;
            size_t j;
            for (j = 0; j < length; j++) {
                unsigned a = (unsigned char)name[j] & 127, b = (unsigned char)player->name[j];
                if (pass ? Fold(a) != Fold(b) : a != b)
                    break;
            }
            if (j != length)
                continue;
            if (match)
                return false;
            match = player;
        }
        if (match) {
            *color = RankColor_ForRank(match->rank);
            return true;
        }
    }
    return false;
}

static bool Field(const rank_color_table_t *table, const char *text, size_t start,
                  size_t width, bool right, rank_color_span_t *span)
{
    for (unsigned pass = 0; pass < 2; pass++) {
        const rank_color_player_t *match = NULL;
        for (size_t i = 0; i < table->count; i++) {
            const rank_color_player_t *player = &table->players[i];
            if (!player->ascii)
                continue;
            size_t padding = right && player->length < width ? width - player->length : 0;
            size_t j;
            for (j = 0; j < width; j++) {
                unsigned actual = (unsigned char)text[start + j] & 127;
                unsigned expected = j < padding || j - padding >= player->length ?
                                    ' ' : (unsigned char)player->name[j - padding];
                if (pass ? Fold(actual) != Fold(expected) : actual != expected)
                    break;
            }
            if (j != width)
                continue;
            // The rendered field cannot distinguish clipped or padded identities.
            if (player->length > width || match)
                return false;
            match = player;
        }
        if (match) {
            span->start = start + (right ? width - match->length : 0);
            span->length = match->length;
            span->color = RankColor_ForRank(match->rank);
            return true;
        }
    }
    return false;
}

static bool Time(const char *text, size_t width)
{
    size_t i = 0;
    while (i < width && text[i] == ' ')
        i++;
    size_t digits = i;
    while (i < width && Digit((unsigned char)text[i]))
        i++;
    if (i == digits || i + 4 > width || text[i++] != '.')
        return false;
    for (digits = 0; digits < 3; digits++)
        if (!Digit((unsigned char)text[i++]))
            return false;
    while (i < width && text[i] == ' ')
        i++;
    return i == width;
}

static bool Date(const char *text)
{
    return Digit((unsigned char)text[0]) && Digit((unsigned char)text[1]) && text[2] == '/' &&
           Digit((unsigned char)text[3]) && Digit((unsigned char)text[4]) && text[5] == '/' &&
           Digit((unsigned char)text[6]) && Digit((unsigned char)text[7]);
}

static bool Prefix(const char *text, const char *prefix)
{
    for (; *prefix; text++, prefix++)
        if (!*text || ((unsigned char)*text & 127) != (unsigned char)*prefix)
            return false;
    return true;
}

static size_t FinishNameStart(const char *text, size_t start)
{
    static const char *const tags[] = { "[WR]", "[#1]", "[PB]", "[TIE]", "[NEW]" };

    for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
        if (!Prefix(text + start, tags[i]))
            continue;
        size_t next = start + strlen(tags[i]);
        if (Prefix(text + next, "[ENTRY]"))
            next += sizeof("[ENTRY]") - 1;
        else if (Prefix(text + next, "[UP ")) {
            size_t digits = next + sizeof("[UP ") - 1;
            size_t end = digits;
            while (Digit((unsigned char)text[end] & 127))
                end++;
            if (end > digits && (text[end] & 127) == ']')
                next = end + 1;
        }
        return (text[next] & 127) == ' ' ? next + 1 : start;
    }
    return start;
}

bool RankColor_MessageName(const char *text, char *name, size_t size, size_t *start)
{
    static const char *const endings[] = { " entered the game", " disconnected" };
    static const char finish[] = " finished in ";
    static const char world_record[] = " has taken the Global WR from ";
    size_t begin, end, boundary = 0, length;
    bool finished = false;

    if (!text || !name || !start)
        return false;
    begin = *text == 1 || *text == 2;
    end = strcspn(text, "\r\n");
    if (text[end] && strcmp(text + end, "\n") && strcmp(text + end, "\r\n"))
        return false;
    for (size_t i = 0; i < sizeof(endings) / sizeof(endings[0]); i++) {
        size_t suffix = strlen(endings[i]);
        if (end > begin + suffix && Prefix(text + end - suffix, endings[i])) {
            boundary = end - suffix;
            break;
        }
    }
    if (!boundary) {
        for (size_t i = begin + 1; i < end; i++) {
            bool is_finish = Prefix(text + i, finish);
            if (is_finish) {
                size_t time = i + sizeof(finish) - 1;
                size_t tail = time;
                while (tail < end && Digit((unsigned char)text[tail]))
                    tail++;
                if (tail == time || end - tail < 5 || !Time(text + time, tail - time + 4))
                    continue;
                tail += 4;
                // Older Jump prints " seconds (" and may send the rest separately.
                if (!Prefix(text + tail, " seconds (") &&
                    (text[tail] != 's' || (tail + 1 < end && text[tail + 1] != ' ')))
                    continue;
            } else if (end - i <= sizeof(world_record) ||
                       !Prefix(text + i, world_record) || (text[end - 1] & 127) != '!') {
                continue;
            }
            if (boundary)
                return false;
            boundary = i;
            finished = is_finish;
        }
    }
    if (finished) {
        begin = FinishNameStart(text, begin);
        if (boundary == begin + 3 && !memcmp(text + begin, "You", 3))
            return false;
    }
    if (boundary <= begin || boundary - begin >= size)
        return false;
    length = boundary - begin;
    memcpy(name, text + begin, length);
    name[length] = 0;
    if (!NameLength(name, &length))
        return false;
    *start = begin;
    return true;
}

bool RankColor_Layout(const rank_color_table_t *table, const char *text,
                      bool next_map, rank_color_span_t *span)
{
    static const char *const prefixes[] = { "Chasing ", " -> ", "Vote by " };
    if (!table || !text || !span || strchr(text, '\n'))
        return false;
    size_t length = strlen(text), start;
    if (next_map) {
        if (length == 47 && text[5] == ' ' && text[38] == ' ' && Time(text + 39, 8))
            return Field(table, text, 22, 16, true, span);
        return false;
    }
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
        if (!Prefix(text, prefixes[i]))
            continue;
        start = strlen(prefixes[i]);
        if (!RankColor_Name(table, text + start, &span->color))
            return false;
        span->start = start;
        span->length = length - start;
        return true;
    }
    if (length < 39 || !(text[0] == ' ' || Digit((unsigned char)text[0])) ||
        !Digit((unsigned char)text[1]) || (text[2] != ' ' && text[2] != 13) ||
        text[3] != ' ' || !Time(text + 21, 9))
        return false;
    if (Date(text + 30) && text[38] == ' ')
        start = 4;
    else if ((text[4] == ' ' || text[4] == '*') && text[30] == ' ' && Date(text + 31))
        start = 5;
    else
        return false;
    return Field(table, text, start, 21 - start, false, span);
}
