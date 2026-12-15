#ifndef LITRYN_AUTHORED_SELECTION_H
#define LITRYN_AUTHORED_SELECTION_H

#include "litryn/source_id.h"

/* Value coordinates only: mapping a caret does not grant source-edit permission. */
typedef enum litryn_authored_edit_affinity
{
    LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
    LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
} litryn_authored_edit_affinity;

typedef struct litryn_authored_edit_selection
{
    size_t start;
    size_t length;
    litryn_authored_edit_affinity start_affinity;
    litryn_authored_edit_affinity end_affinity;
} litryn_authored_edit_selection;

typedef struct litryn_authored_edit_caret
{
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t position;
    litryn_authored_edit_affinity affinity;
} litryn_authored_edit_caret;

/* A normalized current/new source range. This is result-local command output,
 * not a directed selection, semantic identity, or persistent anchor. */
typedef enum litryn_authored_edit_post_kind
{
    LITRYN_AUTHORED_EDIT_POST_TEXT = 0,
    LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START,
    LITRYN_AUTHORED_EDIT_POST_BLANKLINE,
    /* Where Undo or Redo leaves the caret (EDITING "Undo and Redo"): the stop at the restored
     * text's end, or with none there the nearest stop to it. */
    LITRYN_AUTHORED_EDIT_POST_RESTORED
} litryn_authored_edit_post_kind;

typedef enum litryn_authored_selection_role
{
    LITRYN_AUTHORED_SELECTION_TEXT = 0,
    LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK,
    LITRYN_AUTHORED_SELECTION_AFTER_BLOCK,
    LITRYN_AUTHORED_SELECTION_EMPTY_BLOCK
} litryn_authored_selection_role;

typedef struct litryn_authored_edit_post_selection
{
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t start;
    size_t length;
    litryn_authored_edit_affinity start_affinity;
    litryn_authored_edit_affinity end_affinity;
    litryn_authored_edit_post_kind kind;
    /* Independently typed endpoints; structural coverage need not have bytes. */
    litryn_authored_selection_role roles[2];
    /* RESTORED: [start, start + length) is the restored text, with these whitespace bytes
     * before and after it (EDITING "Undo and Redo"). */
    size_t space_before, space_after;
    /* RESTORED: the command whose text stands inside it (`\strong{…}`, `\list{\item{…}}`) directly
     * after it and that whitespace, its end; and the one directly before them, its start. Each is
     * the place itself with none there. */
    size_t command_end, command_start;
    /* Delete's caret from within a line, left at that line's soft wrap: it keeps the line's end
     * rather than the next line's start while the wrap stays there (EDITING "Keyboard navigation").
     */
    bool upstream;
} litryn_authored_edit_post_selection;

#endif
