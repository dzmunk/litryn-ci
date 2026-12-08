#ifndef LITRYN_TEST_GRAPH_PROBLEMS_H
#define LITRYN_TEST_GRAPH_PROBLEMS_H

#include "publishing.h"

/* A graph built with problems standing in (LANGUAGE "Problems and their stand-ins") reported as
 * its first problem's refusal, for cases that check each problem and where it stands: the graph
 * is destroyed and the report holds that problem's outcome, origin and hint. */
static void graph_first_problem(litryn_publishing_report *r)
{
    litryn_publishing_view view;
    if (r->result && litryn_publishing_get(r->result, &view) == LITRYN_OK && view.problem_count)
    {
        const litryn_publishing_problem first = view.problems[0];
        /* A file's problem names the file, as the refusal of a build with none standing in did. */
        const litryn_publishing_dependency missing =
            first.outcome == LITRYN_PUBLISHING_DEPENDENCY && view.missing_count
                ? view.missing[0]
                : (litryn_publishing_dependency){0};
        litryn_publishing_destroy(r->result);
        *r = (litryn_publishing_report){.outcome = first.outcome,
                                        .origin = first.origin,
                                        .hint = first.hint,
                                        .dependency = missing};
    }
}

#endif
