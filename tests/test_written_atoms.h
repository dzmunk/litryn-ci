#ifndef LITRYN_TEST_WRITTEN_ATOMS_H
#define LITRYN_TEST_WRITTEN_ATOMS_H

#include "edit_general_internal.h"

/* Only the bounded name window is needed on the source side when an
 * ordinary letter goes inside a word. Nothing starts a command here. */
static bool word_reads(void)
{
    char word[96];
    memset(word, 'x', sizeof(word));
    fixture f;
    CHECK(build_fixture(&f, word, sizeof(word)));
    litryn_authored_edit_measurement work = {0};
    litryn_general_reads reads = {.records = SIZE_MAX, .bytes = sizeof(word), .work = &work};
    const general_context c = {.allocator = litryn_allocator_system(),
                               .source = f.source,
                               .revision = 1,
                               .syntax = f.syntax,
                               .length = sizeof(word),
                               .reads = &reads};
    litryn_general_edit *plan = NULL;
    const planned_edit edit = {.start = 80, .end = 80, .length = 1};
    bool made = false;
    CHECK(litryn_general_create(c.allocator, c.source, 1, LITRYN_AUTHORED_EDIT_LINE_LF, &plan) ==
              LITRYN_OK &&
          litryn_general_append_typed(plan, "q", 1, false, false, false) == LITRYN_OK &&
          litryn_general_commit(&c, &edit, 1, 81, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                LITRYN_AUTHORED_EDIT_POST_TEXT, plan, &made) == LITRYN_OK &&
          made);
    /* 64 name bytes, a dot, its backslash and the byte before it. */
    CHECK(!reads.limited && work.context_bytes_inspected <= 67);
    char expected[97];
    memset(expected, 'x', sizeof(expected));
    expected[80] = 'q';
    CHECK(litryn_general_edit_post(plan).start == 81 &&
          apply_owned_plan(&f, plan, expected, sizeof(expected), NULL));
    litryn_general_edit_destroy(plan);
    destroy_fixture(&f);
    return true;
}

/* A dot can use the last byte of the name window. A run of backslashes
 * reaching beyond it still decides whether the name begins a command. */
static bool qualified_names(void)
{
    char spelling[70];
    for (size_t slashes = 1; slashes <= 4; ++slashes)
    {
        for (size_t length = 63; length <= 65; ++length)
        {
            memset(spelling, '\\', slashes);
            memset(spelling + slashes, 'x', length);
            const size_t at = slashes + length;
            spelling[at] = '.';
            litryn_source *source = NULL;
            CHECK(litryn_source_create(litryn_allocator_system(), spelling, at + 1, &source) ==
                  LITRYN_OK);
            const general_context c = {.source = source, .revision = 1, .length = at + 1};
            const bool named = slashes % 2 && length <= 64;
            bool dot = false;
            CHECK(litryn_general_bare_command_before(&c, at, NULL) == named);
            CHECK(!litryn_general_bare_command_before(&c, at + 1, NULL));
            CHECK(litryn_general_bare_command_before(&c, at + 1, &dot) == named && (!named || dot));
            litryn_source_destroy(source);
        }
    }
    return true;
}

static bool written_atom_name_ends(void)
{
    CHECK(word_reads() && qualified_names());

    static const struct
    {
        int next, after;
        bool needed;
    } ends[] = {
        {'a', -1, true},   {'Z', -1, true},   {'7', -1, true},    {'(', -1, true},
        {'{', -1, true},   {'[', -1, true},   {'-', -1, true},    {'-', ' ', true},
        {'.', 'x', true},  {'.', 'X', true},  {'.', -1, false},   {'.', ' ', false},
        {'.', '5', false}, {'.', '.', false}, {'.', '\n', false}, {' ', 'a', false},
        {'\n', -1, false}, {'\r', -1, false}, {'}', -1, false},   {'\\', -1, false},
        {',', -1, false},  {')', -1, false},  {-1, -1, false},    {0xc3, -1, false},
    };

    for (size_t i = 0; i < COUNT(ends); ++i)
    {
        CHECK(litryn_edit_name_needs_end(ends[i].next, ends[i].after) == ends[i].needed);
    }

    static const struct
    {
        const char *written;
        int next, after;
        const char *kept;
        size_t mark, moved;
    } rows[] = {
        /* Before the source: a letter, a hyphen or a dot before a letter keeps the end, a space,
         * a line end, a sentence's dot, a brace or the end drop it. */
        {"a\\newline()", 'b', -1, "a\\newline()", 11, 11},
        {"a\\newline()", ' ', -1, "a\\newline", 11, 9},
        {"a\\newline()", '}', -1, "a\\newline", 11, 9},
        {"a\\newline()", -1, -1, "a\\newline", 11, 9},
        {"a\\newline()", '-', -1, "a\\newline()", 11, 11},
        {"a\\newline()", '.', 'x', "a\\newline()", 11, 11},
        {"a\\newline()", '.', ' ', "a\\newline", 11, 9},
        {"a\\newline()", '.', -1, "a\\newline", 11, 9},
        {"a\\newline()", ',', -1, "a\\newline", 11, 9},
        /* Within the bytes: the written text decides. */
        {"a\\newline()b", -1, -1, "a\\newline()b", 11, 11},
        {"a\\newline()\\newline()\\space()b", -1, -1, "a\\newline\\newline\\space()b", 21, 17},
        {"\\blankline()\n\n", 'x', -1, "\\blankline\n\n", 0, 0},
        {"\n\n\\blankline()", '}', -1, "\n\n\\blankline", 2, 2},
        {"a\\newline()-", ' ', -1, "a\\newline()-", 13, 13},
        {"a\\newline().", ' ', -1, "a\\newline.", 13, 11},
        {"a\\newline().x", -1, -1, "a\\newline().x", 13, 13},
        {"a\\newline().", 'x', -1, "a\\newline().", 13, 13},
        {"a\\newline()!", ' ', -1, "a\\newline!", 13, 11},
        {"\\space()", -1, -1, "\\space", 8, 6},
        {"\\tab() ", -1, -1, "\\tab ", 7, 5},
        /* Escaped text is never an atom, nor another command. */
        {"\\\\newline()", -1, -1, "\\\\newline()", 0, 0},
        {"\\\\\\newline()", -1, -1, "\\\\\\newline", 0, 0},
        {"\\strong()", -1, -1, "\\strong()", 9, 9},
        /* A mark inside a dropped end moves to where it was. */
        {"\\newline()", -1, -1, "\\newline", 9, 8},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        const size_t size = strlen(rows[i].written);
        const char tail[2] = {(char)rows[i].next, (char)rows[i].after};
        const size_t retained = rows[i].next < 0 ? 0 : rows[i].after < 0 ? 1 : 2;
        fixture f;
        CHECK(build_fixture(&f, tail, retained));
        const general_context c = {.allocator = litryn_allocator_system(),
                                   .source = f.source,
                                   .revision = 1,
                                   .syntax = f.syntax,
                                   .length = retained};
        litryn_general_edit *plan = NULL;
        CHECK(litryn_general_create(c.allocator, c.source, 1, LITRYN_AUTHORED_EDIT_LINE_LF,
                                    &plan) == LITRYN_OK &&
              litryn_vector_append(&plan->bytes, rows[i].written, size) == LITRYN_OK &&
              litryn_general_written(plan, 0, size) == LITRYN_OK);
        const planned_edit edit = {.length = size};
        bool made = false;
        CHECK(litryn_general_commit(&c, &edit, 1, rows[i].mark, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                    LITRYN_AUTHORED_EDIT_POST_TEXT, plan, &made) == LITRYN_OK &&
              made);
        size_t count;
        const litryn_source_edit *batch;
        CHECK(litryn_general_edit_batch(plan, f.source, &batch, &count) == LITRYN_OK && count == 1);
        CHECK(batch->insert_length == strlen(rows[i].kept) &&
              memcmp(batch->insert, rows[i].kept, batch->insert_length) == 0 &&
              litryn_general_edit_post(plan).start == rows[i].moved);
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
    }
    puts("PASS a written atom ends its name only where text would continue or attach to it");
    return true;
}

#endif
