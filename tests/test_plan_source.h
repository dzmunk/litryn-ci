#ifndef LITRYN_TEST_PLAN_SOURCE_H
#define LITRYN_TEST_PLAN_SOURCE_H

#include "authored_edit.h"

/* Apply the same checked batch the session borrows. Observe a change by the source
 * revision, independently of the disposition the planner reported. */
static litryn_result test_plan_apply(const litryn_authored_text_edit_plan *plan,
                                     litryn_source *source, bool *changed)
{
    const litryn_source_edit *edits = NULL;
    size_t count = 0;
    litryn_result r = litryn_authored_text_edit_plan_batch(plan, source, &edits, &count);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_u64 revision = litryn_source_revision(source);
    r = litryn_source_apply(source, revision, edits, count);
    if (r == LITRYN_OK)
    {
        *changed = litryn_source_revision(source) != revision;
    }
    return r;
}

#endif
