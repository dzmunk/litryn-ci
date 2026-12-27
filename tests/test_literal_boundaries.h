#ifndef LITRYN_TEST_LITERAL_BOUNDARIES_H
#define LITRYN_TEST_LITERAL_BOUNDARIES_H

#include "test.h"
#include "utf8.h"

/* Count the planner's queries for a single character and for a whole run of bytes with no text. */
static size_t character_reads;
static size_t run_reads;

#define litryn_utf8_text_at(bytes, size) (++character_reads, litryn_utf8_text_at((bytes), (size)))
#define litryn_utf8_no_text_at(bytes, size) (++run_reads, litryn_utf8_no_text_at((bytes), (size)))
#include "../src/authored_edit_text.c"
#undef litryn_utf8_text_at
#undef litryn_utf8_no_text_at

/* Walk the characters as shown, including one stand-in for each run of bytes that is no text.
 * Ask about every byte with each possible division into two independently decoded fragments. */
static void literal_boundaries(void)
{
    unsigned char bytes[] = "A\0\1é\xff\x80€\xc2\x80😀\x80\xf0\x9f\xc2\x85\177B";
    const size_t n = sizeof(bytes) - 1;
    const size_t start = 17;
    litryn_authored_text_fragment pieces[2] = {{.kind = LITRYN_AUTHORED_TEXT_LITERAL_BYTES},
                                               {.kind = LITRYN_AUTHORED_TEXT_LITERAL_BYTES}};
    litryn_edit_text_context text = {
        .fragments = pieces, .fragment_count = 2, .bytes = bytes, .start = start, .end = start + n};
    for (size_t split = 1; split < n; ++split)
    {
        bool stop[sizeof(bytes)] = {true};
        for (size_t i = 0; i < 2; ++i)
        {
            size_t at = i ? split : 0;
            const size_t end = i ? n : split;
            pieces[i].origin = (litryn_authored_origin){.start = start + at, .length = end - at};
            while (at < end)
            {
                const unsigned char *shown;
                size_t count;
                const size_t step = litryn_utf8_shown_at(bytes + at, end - at, &shown, &count);
                CHECK(step && step <= end - at);
                at += step;
                stop[at] = true;
            }
        }
        for (size_t a = 0; a < n; ++a)
        {
            for (size_t b = a + 1; b <= n; ++b)
            {
                const litryn_authored_edit_selection range = {
                    .start = start + a,
                    .length = b - a,
                    .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                    .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
                CHECK(selection_valid(&text, range) == (stop[a] && stop[b]));
            }
        }
    }
}

/* A caret near the end of one long literal. Neither the text before it nor a stand-in's entire
 * run is part of deciding that boundary. */
static void literal_reads(void)
{
    static unsigned char bytes[65536];
    const size_t n = sizeof(bytes);
    litryn_authored_text_fragment piece = {.kind = LITRYN_AUTHORED_TEXT_LITERAL_BYTES,
                                           .origin = {.start = 0, .length = n}};
    const litryn_edit_text_context text = {
        .fragments = &piece, .fragment_count = 1, .bytes = bytes, .start = 0, .end = n};
    const litryn_authored_edit_selection caret = {.start = n - 1,
                                                  .start_affinity =
                                                      LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                  .end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
    bool bounded = true;
    for (size_t i = 0; i < 2; ++i)
    {
        memset(bytes, i ? 0x80 : 'a', n);
        character_reads = run_reads = 0;
        CHECK(selection_valid(&text, caret) == (i == 0));
        if (character_reads > 5 || run_reads)
        {
            fprintf(stderr, "literal %s, %zu character queries, %zu run queries\n",
                    i ? "without text" : "with text", character_reads, run_reads);
            bounded = false;
        }
    }
    CHECK(bounded);
}

#endif
