#ifndef LITRYN_AUTHORED_WRAPPER_H
#define LITRYN_AUTHORED_WRAPPER_H

#include "authored_plan.h"
#include "litryn/syntax.h"

typedef struct litryn_authored_wrapper_facts
{
    const unsigned char *opening;
    size_t opening_length;
    litryn_syntax_kind syntax_kind;
} litryn_authored_wrapper_facts;

/* Closed grammar spellings shared by planners and proof validation. */
bool litryn_authored_wrapper_description(litryn_authored_wrapper_kind kind,
                                         litryn_authored_wrapper_facts *out_facts);

#endif
