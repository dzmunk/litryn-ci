#ifndef LITRYN_AUTHORED_EDIT_CONTEXT_H
#define LITRYN_AUTHORED_EDIT_CONTEXT_H

#include "authored_edit.h"
#include "syntax_internal.h"

/* Current-state queries borrow one unchanged source/syntax/result association.
 * Snapshot lifetime covers every use of returned coordinates and handles.
 * Unless explicitly documented below, outputs are caller-owned values, no
 * temporary allocation escapes, and failure needs no cleanup. Partial value
 * outputs on failure/refusal are not facts a caller may reuse. No publication. */

/* Tiny read/accounting primitive: keep header-spelling and syntax-record loops
 * local across planner translation units. Borrows the checked snapshot. */
static inline size_t litryn_edit_record_start(const litryn_syntax_tree *syntax, size_t entry)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&syntax->records, entry, prefix);
    return prefix[0];
}

litryn_result litryn_edit_leaf_at(const litryn_syntax_tree *syntax, size_t position,
                                  size_t *out_entry, litryn_authored_edit_measurement *measurement);

/* Tiny read/accounting primitive: keep header-spelling and syntax-record loops
 * local across planner translation units. Borrows the checked snapshot. */
static inline litryn_result litryn_edit_source_byte(const litryn_source *source,
                                                    litryn_u64 revision, size_t position,
                                                    unsigned char *out,
                                                    litryn_authored_edit_measurement *measurement)
{
    litryn_result status = litryn_source_copy(source, revision, position, 1, out);
    if (status == LITRYN_OK)
    {
        ++measurement->source_bytes_copied;
        ++measurement->context_bytes_inspected;
    }
    return status;
}

#endif
