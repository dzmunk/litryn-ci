#ifndef LITRYN_TEST_SESSION_PROBLEMS_H
#define LITRYN_TEST_SESSION_PROBLEMS_H

#include "document_problems.h"
#include "editor_session_internal.h"
#include "test.h"
#include <stdio.h>
#include <string.h>

/* How many problems a session lists of `code` (0 for any) that begin at byte `from` of the file
 * they are in (SIZE_MAX for anywhere) and are about `label` (NULL for whatever). */
static inline size_t problems_told(const litryn_editor_session *s, unsigned code, size_t from,
                                   const char *label)
{
    const litryn_vector *list = NULL;
    CHECK(litryn_live_problems(s->live, &list) == LITRYN_OK);
    const litryn_document_problem *all = list->data;
    size_t told = 0;
    for (size_t i = 0; i < list->length; ++i)
    {
        told += (!code || all[i].code == code) &&
                (from == SIZE_MAX || all[i].origin.start == from) &&
                (!label || !strcmp(all[i].label, label));
    }
    return told;
}

/* Says every problem a session lists, for a test that failed. */
static inline void problems_print(const litryn_editor_session *s)
{
    const litryn_vector *list = NULL;
    CHECK(litryn_live_problems(s->live, &list) == LITRYN_OK);
    const litryn_document_problem *all = list->data;
    for (size_t i = 0; i < list->length; ++i)
    {
        fprintf(stderr, "problem %u at %zu+%zu of file %u (%s)\n", all[i].code, all[i].origin.start,
                all[i].origin.length, all[i].origin.source_entry, all[i].label);
    }
}

/* What follows a problem's text, for the caller to give back. */
static inline void read_note(const litryn_editor_session *s, const litryn_editor_problem *problem,
                             litryn_spelling *note)
{
    litryn_spelling_init(note, litryn_allocator_system());
    CHECK(litryn_editor_session_problem_note(s, problem, note) == LITRYN_OK);
}

/* Whether a prepared session shows its document and lists, warnings aside, one problem: `code`,
 * from byte `from` of its source, with `words` in what follows the code's text; or none without
 * `words`. */
static inline bool one_problem_says(const litryn_editor_session *s,
                                    const litryn_live_report *report, size_t code, size_t from,
                                    const char *words)
{
    if (report->status != LITRYN_OK || report->phase != LITRYN_LIVE_READY)
    {
        fprintf(stderr, "status %d phase %d outcome %d: %.*s\n", (int)report->status,
                (int)report->phase, (int)report->document.outcome,
                (int)report->document.runtime.diagnostic_length, report->document.diagnostic);
        return false;
    }
    litryn_editor_problem listed[16];
    const size_t count = litryn_editor_session_problems_from(s, 0, listed, 16);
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
