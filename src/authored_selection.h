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

typedef struct litryn_authored_edit_post_selection
{
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t start;
    size_t length;
    /* The spaces and tabs before `start` on its line; and after it, where nothing else stands on
     * that line, the ones there and the line ending. */
    size_t indent, ending;
    litryn_authored_edit_affinity start_affinity;
    litryn_authored_edit_affinity end_affinity;
    /* What the caret, or a range's start, stands on; and what a range's end does. */
    litryn_authored_edit_post_kind kind;
    litryn_authored_edit_post_kind end_kind;
    /* RESTORED, and the place of a `selected` one that has no stop: the restored text
     * [restored_start, restored_start + restored_length), with these whitespace bytes before and
     * after it (EDITING "Undo and Redo"). */
    size_t restored_start, restored_length, space_before, space_after;
    /* With it: the command whose text stands inside it (`\strong{…}`, `\list{\item{…}}`) directly
     * after it and that whitespace, its end; and the one directly before them, its start. Each is
     * the place itself with none there. */
    size_t command_end, command_start;
    /* Delete's caret from within a line, left at that line's soft wrap: it keeps the line's end
     * rather than the next line's start while the wrap stays there (EDITING "Keyboard navigation").
     */
    bool upstream;
    /* The caret of a deletion, with nothing typed before it, or of pasted source: where its place
     * has no stop it takes the one beside that. */
    bool beside;
    /* The place Undo or Redo returns to, as it was beside its step (EDITING "Undo and Redo"): the
     * view follows it, and where it has no stop now the caret is the restored text's. */
    bool selected;
    /* A range whose moving end is its start. */
    bool backward;
} litryn_authored_edit_post_selection;

#endif
