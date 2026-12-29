#ifndef LITRYN_TEST_SESSION_PROBLEMS_H
#define LITRYN_TEST_SESSION_PROBLEMS_H

#include "editor_session.h"
#include "test.h"
#include <stdio.h>
#include <string.h>

/* What follows a problem's text, for the caller to give back. */
static void read_note(const litryn_editor_session *s, const litryn_editor_problem *problem,
                      litryn_spelling *note)
{
    litryn_spelling_init(note, litryn_allocator_system());
    CHECK(litryn_editor_session_problem_note(s, problem, note) == LITRYN_OK);
}

/* Whether a prepared session shows its document and lists, warnings aside, one problem: `code`,
 * from byte `from` of its source, with `words` in what follows the code's text; or none without
 * `words`. */
static bool one_problem_says(const litryn_editor_session *s, const litryn_live_report *report,
                             size_t code, size_t from, const char *words)
{
    if (report->status != LITRYN_OK || report->phase != LITRYN_LIVE_READY)
    {
        fprintf(stderr, "status %d phase %d outcome %d: %.*s\n", (int)report->status,
                (int)report->phase, (int)report->document.outcome,
                (int)report->document.runtime.diagnostic_length, report->document.diagnostic);
        return false;
    }
    litryn_editor_problem listed[16];
    const size_t count = litryn_editor_session_problems_from(s, report, 0, listed, 16);
    size_t told = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (listed[i].code >= LITRYN_PUBLISHING_WARNING_BASE)
        {
            continue;
        }
        litryn_spelling note;
        read_note(s, &listed[i], &note);
        const bool expected = !told++ && words && listed[i].code == code &&
                              listed[i].from == from && strstr(note.bytes, words);
        if (!expected)
        {
            fprintf(stderr, "problem %zu from %zu says \"%s\", expected %zu from %zu: \"%s\"\n",
                    listed[i].code, listed[i].from, note.bytes, code, from, words ? words : "none");
        }
        litryn_spelling_destroy(&note);
        if (!expected)
        {
            return false;
        }
    }
    return told == (words != NULL);
}

#endif
