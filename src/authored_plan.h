#ifndef LITRYN_AUTHORED_PLAN_H
#define LITRYN_AUTHORED_PLAN_H

#include "authored_selection.h"
#include "litryn/authored.h"
#include "litryn/change.h"

/* Shared results and operation-local counts of checks on the authored document. */
typedef enum litryn_authored_edit_disposition
{
    LITRYN_AUTHORED_EDIT_PREPARED,
    LITRYN_AUTHORED_EDIT_NOOP,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED
} litryn_authored_edit_disposition;

typedef enum litryn_authored_edit_capability
{
    LITRYN_AUTHORED_EDIT_CAPABLE = 0,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA,
    /* A command gives the text its format and holds more than it, and is not parted there. */
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_SHARED_FORMAT,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_CREATION_BOUNDARY
} litryn_authored_edit_capability;

/* Closed set of authored inline wrappers; no property/style resolution. */
typedef enum litryn_authored_wrapper_kind
{
    LITRYN_AUTHORED_WRAPPER_STRONG = 0,
    LITRYN_AUTHORED_WRAPPER_EMPHASIS,
    LITRYN_AUTHORED_WRAPPER_STRIKE,
    LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT, /* `^{…}`, LANGUAGE §12. */
    LITRYN_AUTHORED_WRAPPER_SUBSCRIPT,   /* `_{…}`. */
    LITRYN_AUTHORED_WRAPPER_UNDERLINE    /* `\\underline{…}`, LANGUAGE "Prose and formatting". */
} litryn_authored_wrapper_kind;

typedef enum litryn_authored_edit_wrapper_state
{
    LITRYN_AUTHORED_EDIT_WRAPPER_OFF = 0,
    LITRYN_AUTHORED_EDIT_WRAPPER_ON
} litryn_authored_edit_wrapper_state;

typedef struct litryn_authored_edit_measurement
{
    size_t text_fragments_inspected;
    size_t authored_records_inspected;
    size_t context_bytes_inspected;
    size_t syntax_records_inspected;
    size_t source_bytes_copied;
} litryn_authored_edit_measurement;

/* Whether sorted, disjoint edits would create or erase a line-prefix comment opener.
 * Source editing keeps the bytes the user writes. */
litryn_result litryn_source_comment_prefix_hazard(const litryn_source *source, litryn_u64 revision,
                                                  const litryn_source_edit *edits, size_t count,
                                                  bool *out);

#endif
