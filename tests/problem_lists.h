/* The problems two sessions list, compared. */
#ifndef LITRYN_TEST_PROBLEM_LISTS_H
#define LITRYN_TEST_PROBLEM_LISTS_H

#include "editor_session.h"
#include "test.h"
#include <stdio.h>
#include <string.h>

static inline bool same_problem(const litryn_editor_problem *x, const litryn_editor_problem *y)
{
    return x->from == y->from && x->to == y->to && x->code == y->code && x->stands == y->stands &&
           x->command == y->command && x->marked == y->marked &&
           (!x->marked || (x->page == y->page && x->frame == y->frame &&
                           !memcmp(x->box, y->box, sizeof(x->box)))) &&
           !strcmp(x->said ? x->said : "", y->said ? y->said : "");
}

/* The problems a session lists, as it tells them (litryn_editor_problem). */
static inline litryn_vector problems_listed(const litryn_editor_session *s)
{
    litryn_vector all;
    CHECK(litryn_vector_init(&all, test_allocator_filled(false), sizeof(litryn_editor_problem),
                             _Alignof(litryn_editor_problem)) == LITRYN_OK);
    litryn_editor_problem some[16];
    const size_t room = sizeof(some) / sizeof(some[0]);
    size_t held = room;
    while (held == room)
    {
        held = litryn_editor_session_problems_from(s, all.length, some, room);
        CHECK(!held || litryn_vector_append(&all, some, held) == LITRYN_OK);
    }
    return all;
}

/* Whether both list the same problems in one order, each at its place, with its mark and its words;
 * the first that differs is printed. */
static inline bool same_problems(const litryn_editor_session *a, const litryn_editor_session *b)
{
    litryn_vector listed[2] = {problems_listed(a), problems_listed(b)};
    const litryn_editor_problem *const x = listed[0].data;
    const litryn_editor_problem *const y = listed[1].data;
    size_t i = 0;
    while (i < listed[0].length && i < listed[1].length && same_problem(&x[i], &y[i]))
    {
        ++i;
    }
    const bool same = i == listed[0].length && i == listed[1].length;
    for (size_t k = 0; !same && k < 2; ++k)
    {
        const litryn_editor_problem *const p = k ? y + i : x + i;
        const char *const whose = k ? "a new session's" : "its";
        if (i < listed[k].length)
        {
            fprintf(stderr, "%s problem %zu of %zu: %zu at %zu to %zu, page %zu, \"%s\"\n", whose,
                    i, listed[k].length, p->code, p->from, p->to, p->marked ? p->page + 1 : 0,
                    p->said ? p->said : "");
        }
        else
        {
            fprintf(stderr, "%s problems: %zu\n", whose, i);
        }
    }
    litryn_vector_destroy(&listed[0]);
    litryn_vector_destroy(&listed[1]);
    return same;
}

#endif
