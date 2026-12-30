/* Lines and the places in them (src/line_index.h). */
#include "line_index.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static litryn_source *source_of(litryn_allocator allocator, const void *bytes, size_t length)
{
    litryn_source *source = NULL;
    CHECK(litryn_source_create(allocator, bytes, length, &source) == LITRYN_OK);
    return source;
}

/* The places of a text written out by hand: every line's start, and bytes with their characters in
 * UTF-16. */
static void places(void)
{
    /* Line 0 "aé€𝄞b", CRLF; 1 empty, LF; 2 "c", CR; 3 "\xff\xfe!", CR; 4 empty, the text's end. */
    static const char text[] = "a\xc3\xa9\xe2\x82\xac\xf0\x9d\x84\x9e"
                               "b\r\n\nc\r\xff\xfe!\r";
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_source *source = source_of(allocator, text, sizeof(text) - 1);
    litryn_line_index index;
    CHECK(litryn_line_index_create(allocator, source, &index) == LITRYN_OK);
    static const size_t starts[] = {0, 13, 14, 16, 20};
    CHECK(litryn_line_index_count(&index) == 5);
    for (size_t i = 0; i < 5; ++i)
    {
        CHECK(litryn_line_index_start(&index, i) == starts[i]);
    }
    /* Each byte, its line and character, and the byte read back from its place in bytes: inside a
     * character where that begins, and after a CR whose LF follows the end of its line. */
    static const size_t rows[][4] = {
        {0, 0, 0, 0},   {1, 0, 1, 1},   {2, 0, 1, 1},   {3, 0, 2, 3},   {4, 0, 2, 3},
        {5, 0, 2, 3},   {6, 0, 3, 6},   {7, 0, 3, 6},   {9, 0, 3, 6},   {10, 0, 5, 10},
        {11, 0, 6, 11}, {12, 0, 7, 11}, {13, 1, 0, 13}, {14, 2, 0, 14}, {15, 2, 1, 15},
        {16, 3, 0, 16}, {17, 3, 1, 17}, {18, 3, 2, 18}, {19, 3, 3, 19}, {20, 4, 0, 20}};
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        litryn_line_place at = {0};
        CHECK(litryn_line_index_place(&index, source, LITRYN_LINE_UTF16, rows[i][0], &at) ==
              LITRYN_OK);
        CHECK(at.line == rows[i][1] && at.character == rows[i][2]);
        CHECK(litryn_line_index_place(&index, source, LITRYN_LINE_UTF8, rows[i][0], &at) ==
              LITRYN_OK);
        CHECK(at.line == rows[i][1] && at.character == rows[i][0] - starts[at.line]);
        size_t byte = SIZE_MAX;
        CHECK(litryn_line_index_byte(&index, source, LITRYN_LINE_UTF8, at, &byte) == LITRYN_OK);
        CHECK(byte == rows[i][3]);
        size_t line = 0;
        size_t column = 0;
        litryn_line_column(source, rows[i][0], &line, &column);
        CHECK(line == rows[i][1] + 1 && column == rows[i][0] - starts[rows[i][1]] + 1);
    }
    /* Back: a place in the middle of a pair, past a line's end, past the last line. */
    static const size_t back[][3] = {{0, 0, 0},  {0, 3, 6},    {0, 4, 6},  {0, 5, 10}, {0, 6, 11},
                                     {0, 7, 11}, {0, 99, 11},  {1, 0, 13}, {1, 1, 13}, {2, 1, 15},
                                     {2, 2, 15}, {3, 2, 18},   {3, 9, 19}, {4, 0, 20}, {4, 5, 20},
                                     {5, 0, 20}, {5000, 7, 20}};
    for (size_t i = 0; i < sizeof(back) / sizeof(back[0]); ++i)
    {
        size_t byte = SIZE_MAX;
        const litryn_line_place at = {back[i][0], back[i][1]};
        CHECK(litryn_line_index_byte(&index, source, LITRYN_LINE_UTF16, at, &byte) == LITRYN_OK);
        CHECK(byte == back[i][2]);
    }
    litryn_line_index_destroy(&index);
    litryn_source_destroy(source);
    CHECK(state.live_count == 0);
    puts("PASS lines: places worked out by hand, in UTF-16 and in bytes");
}

/* A CR and its LF stand on either side of every place the reading is parted at, and lines are as
 * wide as one part of it, a little more and a little less. */
static void parts(void)
{
    static char text[9000];
    static const size_t widths[] = {2, 7, 1022, 1023, 1024, 1025, 1026};
    for (size_t w = 0; w < sizeof(widths) / sizeof(widths[0]); ++w)
    {
        const size_t width = widths[w];
        for (size_t i = 0; i < sizeof(text); ++i)
        {
            const size_t left = width - i % width;
            text[i] = (char)(left == 2 ? '\r' : left == 1 ? '\n' : 'x');
        }
        litryn_source *source = source_of(litryn_allocator_system(), text, sizeof(text));
        for (size_t i = 0; i < 4 * (sizeof(text) / width); ++i)
        {
            /* A line's first two bytes, its CR and its LF. */
            const size_t in = i % 4 < 2 ? i % 4 : width - 4 + i % 4;
            size_t line = 0;
            size_t column = 0;
            litryn_line_column(source, i / 4 * width + in, &line, &column);
            CHECK(line == i / 4 + 1 && column == in + 1);
        }
        litryn_source_destroy(source);
    }
    puts("PASS lines: a line and column wherever the reading is parted");
}

/* A character of a long line stands across every place the reading is parted at. */
static void long_lines(void)
{
    static char text[9000];
    for (size_t shift = 0; shift < 5; ++shift)
    {
        size_t length = shift;
        memset(text, 'x', shift);
        size_t units = shift;
        for (size_t i = 0; length + 7 <= sizeof(text); ++i)
        {
            static const char *const written[] = {"\xf0\x9d\x84\x9e", "\xe2\x82\xac", "\xc3\xa9",
                                                  "z", "\xe2\x82"};
            static const size_t wide[] = {2, 1, 1, 1, 2};
            memcpy(text + length, written[i % 5], strlen(written[i % 5]));
            length += strlen(written[i % 5]);
            units += wide[i % 5];
        }
        litryn_source *source = source_of(litryn_allocator_system(), text, length);
        litryn_line_index index;
        CHECK(litryn_line_index_create(litryn_allocator_system(), source, &index) == LITRYN_OK);
        litryn_line_place at;
        CHECK(litryn_line_index_place(&index, source, LITRYN_LINE_UTF16, length, &at) == LITRYN_OK);
        CHECK(at.line == 0 && at.character == units);
        size_t byte = 0;
        CHECK(litryn_line_index_byte(&index, source, LITRYN_LINE_UTF16, at, &byte) == LITRYN_OK);
        CHECK(byte == length);
        litryn_line_index_destroy(&index);
        litryn_source_destroy(source);
    }
    puts("PASS lines: a line of any length");
}

static uint32_t next(uint32_t *seed)
{
    *seed = *seed * 1664525u + 1013904223u;
    return *seed >> 8;
}

/* Random edits, a few in each transition, made mostly of what ends a line: after each the index
 * says what one made afresh does. Some allocations fail, and the index then stands as it was. */
static void edits(void)
{
    static const char letters[] = "\r\n\n\ra\xc3\xa9\r\nz";
    uint32_t seed = 7;
    size_t failures = 0;
    for (size_t document = 0; document < 60; ++document)
    {
        test_allocator_state state = {0};
        const litryn_allocator allocator = test_allocator_make(&state);
        char bytes[64];
        const size_t begin = next(&seed) % sizeof(bytes);
        for (size_t i = 0; i < begin; ++i)
        {
            bytes[i] = letters[next(&seed) % (sizeof(letters) - 1)];
        }
        litryn_source *source = source_of(litryn_allocator_system(), bytes, begin);
        litryn_line_index index;
        CHECK(litryn_line_index_create(allocator, source, &index) == LITRYN_OK);
        for (size_t step = 0; step < 200; ++step)
        {
            litryn_source_edit made[3];
            litryn_text_change changes[3];
            size_t count = 0;
            const size_t length = litryn_source_length(source);
            size_t after = length;
            for (size_t at = next(&seed) % (length + 1); count < 3 && at <= length;)
            {
                const size_t room = length - at;
                const size_t gone = room ? next(&seed) % (room < 4 ? room + 1 : 4) : 0;
                const size_t put = next(&seed) % 5;
                const size_t from = next(&seed) % (sizeof(letters) - 1 - 4);
                if (gone || put)
                {
                    made[count] = (litryn_source_edit){at, gone, letters + from, put};
                    changes[count++] = (litryn_text_change){at, gone, put};
                    after = after - gone + put;
                }
                at += gone + next(&seed) % 6 + (gone ? 0 : 1);
            }
            const litryn_u64 revision = litryn_source_revision(source);
            CHECK(litryn_source_apply(source, revision, made, count) == LITRYN_OK);
            if (litryn_source_revision(source) == revision)
            {
                continue;
            }
            const litryn_text_transition t = {revision, revision + 1, length,
                                              after,    changes,      count};
            state.fail_on_attempt = next(&seed) % 4 ? 0 : state.attempts + 1;
            litryn_result r = litryn_line_index_update(&index, source, &t);
            state.fail_on_attempt = 0;
            if (r != LITRYN_OK)
            {
                CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && index.length == length);
                ++failures;
                r = litryn_line_index_update(&index, source, &t);
            }
            CHECK(r == LITRYN_OK);
            litryn_line_index fresh;
            CHECK(litryn_line_index_create(litryn_allocator_system(), source, &fresh) == LITRYN_OK);
            CHECK(index.length == fresh.length &&
                  litryn_line_index_count(&index) == litryn_line_index_count(&fresh));
            for (size_t i = 0; i < litryn_line_index_count(&fresh); ++i)
            {
                CHECK(litryn_line_index_start(&index, i) == litryn_line_index_start(&fresh, i));
            }
            for (size_t at = 0; at <= after; ++at)
            {
                const size_t line = litryn_line_index_line(&index, at);
                CHECK(line == litryn_line_index_line(&fresh, at));
                CHECK(litryn_line_index_start(&index, line) <= at);
                CHECK(line + 1 == litryn_line_index_count(&index) ||
                      litryn_line_index_start(&index, line + 1) > at);
            }
            litryn_line_index_destroy(&fresh);
        }
        litryn_line_index_destroy(&index);
        litryn_source_destroy(source);
        CHECK(state.live_count == 0);
    }
    CHECK(failures > 20);
    puts("PASS lines: an index kept through edits says what one made afresh does");
}

int main(void)
{
    places();
    parts();
    long_lines();
    edits();
    return 0;
}
