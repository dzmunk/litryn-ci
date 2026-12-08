#ifndef LITRYN_EDITOR_RANGE_H
#define LITRYN_EDITOR_RANGE_H
#include "editor_delete.h"

typedef enum litryn_editor_range_operation
{
    LITRYN_EDITOR_RANGE_CERTIFY,
    LITRYN_EDITOR_RANGE_DELETE,
    LITRYN_EDITOR_RANGE_REPLACE
} litryn_editor_range_operation;

typedef struct litryn_editor_range_measurement
{
    litryn_editor_delete_pass_measurement boundaries, surviving, replacement;
    size_t state_bytes;
} litryn_editor_range_measurement;

/* Shared source Unicode certification, independent of EditorView or native geometry.
 * All outputs are preserved on operational failure. */
litryn_result litryn_editor_range_certify(const litryn_source *, litryn_u64,
                                          const litryn_authored_result *, litryn_authored_handle,
                                          const litryn_authored_format_range *, bool document_range,
                                          litryn_editor_range_operation, const void *, size_t,
                                          litryn_authored_edit_capability *,
                                          litryn_editor_range_measurement *);
#endif
