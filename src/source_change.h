#ifndef LITRYN_SOURCE_CHANGE_H
#define LITRYN_SOURCE_CHANGE_H

/* A change of the source as a command plans it: its edits, the bytes they write and the lines that
 * go in or out with them. It holds nothing of the plans its parts came from. */

#include "litryn/authored.h"
#include "litryn/source.h"
#include "litryn/syntax.h"
#include "litryn/vector.h"
#include "source_form.h"
#include <stdbool.h>

typedef struct litryn_source_change
{
    litryn_vector edits; /* litryn_source_edit, */
    litryn_vector moved; /* and litryn_form_lines, ascending: what both write is NULL until it is
                          * finished, */
    litryn_vector edits_at, moved_at; /* and stands from here on (size_t, one each) */
    litryn_vector bytes;              /* in these. */
    litryn_vector lines; /* What keeps what stands beside the edits reading as it did. */
} litryn_source_change;

/* An empty change; destroy it whatever the result. */
litryn_result litryn_source_change_init(litryn_allocator, litryn_source_change *out);
void litryn_source_change_destroy(litryn_source_change *);

/* `edit` after those before it, wherever it stands: what it inserts is copied, */
litryn_result litryn_source_change_add(litryn_source_change *, litryn_source_edit edit);

/* or stands in the change's bytes already, from `at` on. */
litryn_result litryn_source_change_add_written(litryn_source_change *, litryn_source_edit edit,
                                               size_t at);

/* [start, end) replaced by `text`, behind the edits before it: what the last of them took of it is
 * left out, and it is one with that where they touch. */
litryn_result litryn_source_change_put(litryn_source_change *, size_t start, size_t end,
                                       const void *text, size_t length);

/* `lines` move, behind those before: what they are to start with is copied. */
litryn_result litryn_source_change_move(litryn_source_change *, litryn_form_lines lines);

/* The edits in the source's order, those of one place in the order they came in: an insertion and
 * the next one there are one, as an edit starts past the one before it. */
void litryn_source_change_order(litryn_source_change *);

/* The edits in the source's order complete: what they insert, what they leave beside them reading
 * as it did (litryn_general_edit_lines), and the lines that move with them. */
litryn_result litryn_source_change_finish(litryn_source_change *, litryn_allocator,
                                          const litryn_source *, litryn_u64 revision,
                                          const litryn_syntax_tree *,
                                          const litryn_authored_result *);

#endif
