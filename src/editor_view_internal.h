#ifndef LITRYN_EDITOR_VIEW_INTERNAL_H
#define LITRYN_EDITOR_VIEW_INTERNAL_H

#include "editor_view.h"
#include "litryn/vector.h"

typedef struct litryn_editor_view_store litryn_editor_view_store;

/* A NULL store selects the independent canonical flat-vector backend. */
struct litryn_editor_view
{
    litryn_allocator allocator;
    const litryn_authored_result *result;
    const litryn_source *source_identity; /* Comparison token, never dereferenced. */
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t source_length;
    litryn_vector blocks;
    litryn_vector runs;
    litryn_vector recovery;
    litryn_editor_view_store *store;
    litryn_editor_view_measurement measurement;
};

/* Canonical read-only projection of an already rejected owner. Never changes
 * profile capability or creates caret targets. */
litryn_result litryn_editor_view_recover(litryn_editor_view *view, const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         litryn_authored_handle owner);

#endif
