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

/* The opening that clears the mark of `kind` over text showing it from elsewhere (EDITING
 * "Formatting"), closed by `}`; NULL for a prose script, which is its wrapper's alone. */
const char *litryn_authored_wrapper_cleared(litryn_authored_wrapper_kind kind);

/* The text property that shows the mark of `kind`, with its values, where no wrapper can be
 * written (a \\verbatim's own options); false for a prose script, which no property sets. */
bool litryn_authored_wrapper_property(litryn_authored_wrapper_kind kind, const char **name,
                                      const char **on, const char **off);

#endif
