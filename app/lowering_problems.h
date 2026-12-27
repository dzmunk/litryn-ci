#ifndef LITRYN_LOWERING_PROBLEMS_H
#define LITRYN_LOWERING_PROBLEMS_H
#include "litryn/authored.h"
#include "litryn/vector.h"
#include "publishing.h"
#include <stdbool.h>
#include <stddef.h>

/* One problem lowering located in a document's text, standing in where it is (LANGUAGE "Problems
 * and their stand-ins"): what `litryn compile` prints and the editor's Problems list shows. */
typedef struct litryn_lowering_problem
{
    litryn_authored_origin origin;
    litryn_publishing_hint hint;
} litryn_lowering_problem;

/* A walk of them in the order of their nodes. It ends with the last issue the result has, so a
 * document without one reads no node. Borrows the result. */
typedef struct litryn_lowering_walk
{
    const litryn_authored_result *authored;
    size_t left; /* Issues of nodes not reached yet. */
    litryn_authored_handle node;
    size_t issue, issues; /* The next one of `node`, and how many it has. */
} litryn_lowering_walk;

litryn_lowering_walk litryn_lowering_problems(const litryn_authored_result *);
/* The next one, or false after the last. */
bool litryn_lowering_next(litryn_lowering_walk *, litryn_lowering_problem *out);

/* Puts every one into `out` (empty, of litryn_lowering_problem), by the file, place and kind of
 * each, as litryn_lowering_found searches them; a failure leaves it empty. */
litryn_result litryn_lowering_gather(const litryn_authored_result *, litryn_vector *out);
/* Whether lowering located a problem `hint` where `origin` starts, by halving: a later stage that
 * meets it there says nothing new. Never for the hint NONE. */
bool litryn_lowering_found(const litryn_vector *gathered, litryn_publishing_hint hint,
                           litryn_authored_origin origin);
#endif
