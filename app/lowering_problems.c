#include "lowering_problems.h"
#include "authored_measure.h"
#include <stdlib.h>

litryn_lowering_walk litryn_lowering_problems(const litryn_authored_result *authored)
{
    return (litryn_lowering_walk){.authored = authored,
                                  .left = litryn_authored_result_issue_total(authored),
                                  .node = litryn_authored_handle_null()};
}

bool litryn_lowering_next(litryn_lowering_walk *w, litryn_lowering_problem *out)
{
    for (;;)
    {
        while (w->issue < w->issues)
        {
            litryn_authored_issue issue;
            if (litryn_authored_result_issue(w->authored, w->node, w->issue++, &issue) ==
                    LITRYN_OK &&
                issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING && issue.has_origin)
            {
                *out = (litryn_lowering_problem){issue.origin,
                                                 litryn_publishing_lowering_hint(issue.code)};
                return true;
            }
        }
        litryn_authored_node_info info = {0};
        if (!w->left || !litryn_authored_result_next_node(w->authored, &w->node))
        {
            return false;
        }
        (void)litryn_authored_result_node(w->authored, w->node, &info);
        w->issue = 0;
        w->issues = info.issue_count;
        w->left -= info.issue_count < w->left ? info.issue_count : w->left;
    }
}

/* By file, then place, then kind. */
static int by_place(const void *left, const void *right)
{
    const litryn_lowering_problem *a = left;
    const litryn_lowering_problem *b = right;
    if (a->origin.source_entry != b->origin.source_entry)
    {
        return a->origin.source_entry < b->origin.source_entry ? -1 : 1;
    }
    if (a->origin.start != b->origin.start)
    {
        return a->origin.start < b->origin.start ? -1 : 1;
    }
    return (a->hint > b->hint) - (a->hint < b->hint);
}

litryn_result litryn_lowering_gather(const litryn_authored_result *authored, litryn_vector *out)
{
    litryn_lowering_walk walk = litryn_lowering_problems(authored);
    litryn_result r = LITRYN_OK;
    for (litryn_lowering_problem p; r == LITRYN_OK && litryn_lowering_next(&walk, &p);)
    {
        r = litryn_vector_push(out, &p, sizeof(p));
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_clear(out);
    }
    else if (out->length > 1)
    {
        qsort(out->data, out->length, sizeof(litryn_lowering_problem), by_place);
    }
    return r;
}

bool litryn_lowering_found(const litryn_vector *gathered, litryn_publishing_hint hint,
                           litryn_authored_origin origin)
{
    const litryn_lowering_problem sought = {origin, hint};
    return hint != LITRYN_PUBLISHING_HINT_NONE && gathered->length &&
           bsearch(&sought, gathered->data, gathered->length, sizeof(sought), by_place) != NULL;
}
