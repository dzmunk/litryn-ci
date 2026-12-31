#ifndef LITRYN_FORWARD_ROWS_H
#define LITRYN_FORWARD_ROWS_H
#include "driver_rows.h"
#include "forward_targets.h"

/* What a row of a capture's targets (litryn_forward_targets.rows) counts beside itself. */
enum litryn_forward_space
{
    LITRYN_FORWARD_ROW_TARGETS = 1,
    LITRYN_FORWARD_ROW_NOTES,  /* The notes whose words begin in it, or go on after another's. */
    LITRYN_FORWARD_ROW_INPUTS, /* The forwarded inputs its chunk's calls declare. */
    LITRYN_FORWARD_ROW_OWN     /* The target its paragraph is itself. */
};

#define LITRYN_FORWARD_ROW_NONE UINT32_MAX

/* What a row's targets are in (litryn_forward_target_group), a flag for each: the text's own words,
 * a forwarded input's or a note's; and whether one is a gap. */
enum litryn_forward_held
{
    LITRYN_FORWARD_ROW_OF_TEXT = 1,
    LITRYN_FORWARD_ROW_OF_INPUT = 2,
    LITRYN_FORWARD_ROW_OF_NOTE = 4,
    LITRYN_FORWARD_ROW_GAPS = 8
};

/* The targets of one chunk and which of them each of its mappings holds, made once and shared by
 * every capture whose view holds the chunk. Nothing in it says where the chunk stands: a target's
 * start counts from the chunk's text, its source positions from the chunk's own
 * (litryn_text_base), and a forwarded input from those declared before the chunk; `paragraph` and
 * the text's own authority are not told. */
typedef struct litryn_forward_row
{
    litryn_allocator allocator;
    size_t references, bytes;
    size_t target_count, mapping_count;
    size_t next;     /* So far past the chunk's source positions the next one's are, modular. */
    bool in_note;    /* Its targets stand in a note, even where an input has its own authority. */
    litryn_u64 held; /* litryn_forward_held. */
    const litryn_forward_target *targets;
    /* LITRYN_FORWARD_ROW_NONE for one that holds none; of a row with no target there are none. */
    const litryn_u32 *mappings;
} litryn_forward_row;

/* A row of `count` targets, their numbers the text's, of the chunk the cursor is at, `inputs`
 * forwarded inputs declared before it, `mapped` the row's target each of its mappings holds. The
 * caller's hold is given up by litryn_forward_row_drop. */
litryn_result litryn_forward_row_make(litryn_allocator, const litryn_text_cursor *at, size_t inputs,
                                      bool in_note, const litryn_forward_target *targets,
                                      size_t count, const litryn_u32 *mapped,
                                      const litryn_forward_row **out);
void litryn_forward_row_drop(const litryn_forward_row *);

/* The stage of a view's rows but for what makes them. */
litryn_row_stage litryn_forward_row_stage(litryn_allocator scratch, litryn_allocator store,
                                          size_t count, bool verify);
#endif
