#ifndef LITRYN_PUBLICATION_ALLOCATION_CHECKS_H
#define LITRYN_PUBLICATION_ALLOCATION_CHECKS_H
/* Included by test_publication_locality.c, whose sessions and texts it reads: a publication that
 * follows an edit, with each of its allocations refused in turn. */
#include "test.h"
#include <stdio.h>

/* Every allocation of a warm publication may fail: nothing leaks, and a retry succeeds. */
static bool allocation_failures_for(const char *text, size_t length)
{
    session t;
    CHECK(session_open(&t, text, length, true, 0));
    size_t at = offset_of(t.s, "Alpha");
    const litryn_editor_source_change change = {at, at, "A", 1};
    litryn_editor_command command = {.sequence = ++t.sequence,
                                     .revision = t.report.revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    size_t sites = 0;
    for (;; ++sites)
    {
        t.memory.fail_on_attempt = t.memory.attempts + 1 + sites;
        const size_t started = t.memory.attempts;
        litryn_live_report report;
        const litryn_result r = litryn_editor_session_prepare(t.s, &report);
        const bool reached = t.memory.attempts >= started + 1 + sites;
        t.memory.fail_on_attempt = 0;
        CHECK(!t.memory.metadata_error);
        if (!reached)
        {
            CHECK(r == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            break;
        }
        CHECK(sites < 100000);
    }
    CHECK(sites > 100);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(t.s, &t.report));
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    printf("PASS warm publication: %zu allocation failures leave no leak and a retry succeeds\n",
           sites);
    return true;
}

static bool allocation_failures(void)
{
    /* The later pages retain paragraphs in both flows. */
    static const char text[] = "\\paginate(a){Alpha.\\footnote{First.}\n\n\\break(page)\n\n"
                               "Stay.\\footnote{Second.}\n\n\\break(page)\n\n"
                               "Last.\\footnote{Third.}}";
    return allocation_failures_for(dependencies, sizeof(dependencies) - 1) &&
           allocation_failures_for(text, sizeof(text) - 1);
}

/* The first table has to draw its changed cell. The second keeps its
 * paint while both publications still exist. Fail every intervening
 * allocation, including placing the collected columns. */
static bool table_paint_allocation_failures(void)
{
    static const char text[] = "\\paginate(a){\\table(stroke:red){\\row{Alpha | Beta}}\n\n"
                               "\\break(page)\n\nStay.\n\n"
                               "\\table(stroke:black){\\row{Head | Note}\\row{Here | There}}}";
    return allocation_failures_for(text, sizeof(text) - 1);
}

#endif
