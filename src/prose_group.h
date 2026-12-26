#ifndef LITRYN_PROSE_GROUP_H
#define LITRYN_PROSE_GROUP_H

/* Prose written as a literal group (LANGUAGE "Literal text"), `\strong[[…]]`, takes no markup. What
 * changes its text writes the body in braces in the same edit, `\strong{…}`, which shows the same,
 * and is planned on the source so opened (EDITING "Prose in a literal group"). */

#include "litryn/allocator.h"
#include "litryn/source.h"
#include "litryn/vector.h"

#include <stdbool.h>

/* A command's body written as a literal group: [start, end) with its delimiters, and the text it
 * holds, [text, text_end), without the line endings that go with those. */
typedef struct litryn_prose_group
{
    size_t start, text, text_end, end;
    bool lines; /* A block's, whose text may start and end on lines of its own. */
} litryn_prose_group;

/* The edits (litryn_source_edit) that write it in braces, ascending, appended: its delimiters; a
 * backslash before each backslash and brace of the text and before two hyphens that would start a
 * comment; and of the line endings a blank line stands among, the first alone. The bytes they
 * insert are static. INVALID_ARGUMENT for what is no whole group. */
litryn_result litryn_prose_group_open(const litryn_source *source, litryn_u64 revision,
                                      const litryn_prose_group *group, litryn_vector *edits);

/* Whether markup holds a delimiter of a literal group, `[[` or `]]`, without the other: a copy of
 * the header or the closer of a body that is one. */
bool litryn_prose_group_half(const void *markup, size_t length);

#endif
