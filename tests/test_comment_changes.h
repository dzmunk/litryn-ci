#ifndef LITRYN_TEST_COMMENT_CHANGES_H
#define LITRYN_TEST_COMMENT_CHANGES_H

/* What edits do to comments (litryn_source_comment_changes), read from the whole text before and
 * after: every text of five characters, with every one and two edits that delete up to two and
 * insert one of a few. */

#include "authored_plan.h"
#include "test.h"
#include <stdio.h>
#include <string.h>

typedef struct comment_changes_seen
{
    litryn_comment_change change[16];
    size_t count;
} comment_changes_seen;

static bool comment_change_seen(void *user, const litryn_comment_change *change)
{
    comment_changes_seen *const seen = user;
    if (seen->count < 16)
    {
        seen->change[seen->count] = *change;
    }
    ++seen->count;
    return true;
}

/* Whether the two hyphens at `at` open a comment. */
static bool comment_opens(const char *text, size_t length, size_t at)
{
    size_t line = at;
    while (line && (text[line - 1] == ' ' || text[line - 1] == '\t'))
    {
        --line;
    }
    return at + 1 < length && text[at] == '-' && text[at + 1] == '-' &&
           (!line || text[line - 1] == '\n') &&
           (at + 2 == length || text[at + 2] == ' ' || text[at + 2] == '\n');
}

/* A byte the edits make: of what one of them inserts, or, `edit` SIZE_MAX, of the text before. */
typedef struct comment_made_byte
{
    size_t edit, at;
} comment_made_byte;

static bool comment_changes_are(const litryn_source *source, const char *text, size_t length,
                                const litryn_source_edit *edits, size_t count)
{
    char made[32];
    comment_made_byte from[32];
    size_t n = 0, old = 0;
    for (size_t i = 0; i <= count; ++i)
    {
        for (; old < (i < count ? edits[i].start : length); ++old)
        {
            made[n] = text[old];
            from[n++] = (comment_made_byte){SIZE_MAX, old};
        }
        for (size_t j = 0; i < count && j < edits[i].insert_length; ++j)
        {
            made[n] = ((const char *)edits[i].insert)[j];
            from[n++] = (comment_made_byte){i, j};
        }
        old += i < count ? edits[i].delete_length : 0;
    }
    comment_changes_seen seen = {.count = 0};
    CHECK(litryn_source_comment_changes(source, 1, edits, count, comment_change_seen, &seen) ==
          LITRYN_OK);
    size_t told = 0;
    bool same = true;
    for (size_t p = 0; p + 1 < n; ++p)
    {
        const bool stood = from[p].edit == SIZE_MAX && from[p + 1].edit == SIZE_MAX &&
                           from[p + 1].at == from[p].at + 1;
        const bool opens = comment_opens(made, n, p);
        if (made[p] == '-' && made[p + 1] == '-' &&
            opens != (stood && comment_opens(text, length, from[p].at)))
        {
            const litryn_comment_change *const c = &seen.change[told];
            same = same && told < seen.count && c->opens == opens &&
                   (from[p].edit == SIZE_MAX ? c->within == SIZE_MAX && c->at == from[p].at
                                             : c->edit == from[p].edit && c->within == from[p].at);
            ++told;
        }
    }
    if (!same || told != seen.count)
    {
        printf("comments: \"%.*s\" to \"%.*s\", %zu edits: %zu told, not %zu\n", (int)length, text,
               (int)n, made, count, seen.count, told);
        return false;
    }
    return true;
}

static bool comment_changes_told_once(void)
{
    /* A stale revision or an invalid last edit makes the entire batch fail before it reports
     * even the first change. The single-answer query leaves the caller's answer alone too. */
    {
        litryn_source *source;
        CHECK(litryn_source_create(litryn_allocator_system(), "-x", 2, &source) == LITRYN_OK);
        const litryn_source_edit batch[] = {{1, 1, "-", 1}, {2, 1, NULL, 0}};
        comment_changes_seen seen = {0};
        bool changed = true;
        CHECK(litryn_source_comment_prefix_hazard(source, 2, batch, 1, &changed) ==
                  LITRYN_ERROR_REVISION_MISMATCH &&
              changed);
        CHECK(litryn_source_comment_changes(source, 1, batch, 2, comment_change_seen, &seen) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !seen.count);
        CHECK(litryn_source_comment_prefix_hazard(source, 1, batch, 2, &changed) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              changed);
        CHECK(litryn_source_comment_prefix_hazard(source, 1, NULL, 0, &changed) == LITRYN_OK &&
              !changed);
        CHECK(litryn_source_comment_prefix_hazard(source, 1, batch, 1, &changed) == LITRYN_OK &&
              changed);
        litryn_source_destroy(source);
    }

    enum
    {
        LENGTH = 5,
        INSERTS = 4,
        EDITS = (LENGTH + 1) * 3 * INSERTS
    };

    static const char characters[] = "- \na";
    static const char *const inserts[INSERTS] = {"", "-", "- ", "\n"};
    litryn_source_edit edits[EDITS];
    size_t edit_count = 0, compared = 0;
    for (size_t start = 0; start <= LENGTH; ++start)
    {
        for (size_t gone = 0; gone < 3 && start + gone <= LENGTH; ++gone)
        {
            for (size_t i = 0; i < INSERTS; ++i)
            {
                if (gone || *inserts[i])
                {
                    edits[edit_count++] =
                        (litryn_source_edit){start, gone, inserts[i], strlen(inserts[i])};
                }
            }
        }
    }
    for (size_t t = 0; t < (size_t)1 << (2 * LENGTH); ++t)
    {
        char text[LENGTH];
        for (size_t i = 0; i < LENGTH; ++i)
        {
            text[i] = characters[t >> (2 * i) & 3];
        }
        litryn_source *source;
        CHECK(litryn_source_create(litryn_allocator_system(), text, LENGTH, &source) == LITRYN_OK);
        for (size_t a = 0; a < edit_count; ++a)
        {
            CHECK(comment_changes_are(source, text, LENGTH, edits + a, 1));
            for (size_t b = a + 1; b < edit_count; ++b)
            {
                const litryn_source_edit both[] = {edits[a], edits[b]};
                if (both[1].start > both[0].start &&
                    both[1].start >= both[0].start + both[0].delete_length)
                {
                    CHECK(comment_changes_are(source, text, LENGTH, both, 2));
                    ++compared;
                }
            }
        }
        litryn_source_destroy(source);
    }
    printf("PASS each comment that edits make or end is told once (%zu pairs of edits)\n",
           compared);
    return true;
}

#endif
