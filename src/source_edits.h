#ifndef LITRYN_SOURCE_EDITS_H
#define LITRYN_SOURCE_EDITS_H

/* Lists of source edits as one change: ascending and disjoint, their places those of the source
 * before any of them. */

#include "litryn/source.h"
#include "litryn/vector.h"

#include <stdbool.h>

/* Where the place `at` of the source stands once `edits` are made: before what they insert just
 * there. */
size_t litryn_edits_place(const litryn_source_edit *edits, size_t count, size_t at);

/* Where the place `at` of the source that `planned` make stands if `open`, planned on the same
 * source, are made with them: before what `open` insert just there. */
size_t litryn_edits_place_with(const litryn_source_edit *open, size_t open_count,
                               const litryn_source_edit *planned, size_t count, size_t at);

/* The edits `first` and then `second`, whose places are those of the source `first` makes, as
 * edits of the source as it stands: appended to the empty `edits`, what they insert in the empty
 * `bytes`. Each of `first` that `second` takes nothing of is one of them as it is. */
litryn_result litryn_edits_compose(const litryn_source_edit *first, size_t first_count,
                                   const litryn_source_edit *second, size_t second_count,
                                   litryn_vector *edits, litryn_vector *bytes);

/* The edits as one, from the first byte they change to the last: *out, its insert in the empty
 * `bytes`. At least one. */
litryn_result litryn_edits_join(const litryn_source *source, litryn_u64 revision,
                                const litryn_source_edit *edits, size_t count, litryn_vector *bytes,
                                litryn_source_edit *out);

/* One edit, *whole, its insert only measured, grown to stand for `edits` too, made where it leaves
 * the source: all between the first byte and the last that either changes. */
void litryn_edits_span(const litryn_source_edit *edits, size_t count, litryn_source_edit *whole);

/* Whether they leave the source as it is: each writes the bytes it replaces. */
litryn_result litryn_edits_same(const litryn_source *source, litryn_u64 revision,
                                const litryn_source_edit *edits, size_t count, bool *same);

#endif
