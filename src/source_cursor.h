#ifndef LITRYN_SOURCE_CURSOR_H
#define LITRYN_SOURCE_CURSOR_H

#include "litryn/source.h"

#define LITRYN_SOURCE_MAX_HEIGHT 16u
typedef size_t litryn_source_node_id;

/* Operation-local ordered cursor. Copying it is a cheap save/restore operation;
 * it is invalid after source mutation/compaction and is never an anchor. */
typedef struct litryn_source_cursor
{
    const litryn_source *source;
    litryn_source_node_id path[LITRYN_SOURCE_MAX_HEIGHT];
    /* Each level's child index: below LITRYN_SOURCE_INTERNAL_CAPACITY, so a byte holds it and a
     * cursor copy stays small (the parser copies one at each lookahead). */
    unsigned char child[LITRYN_SOURCE_MAX_HEIGHT];
    size_t depth;
    litryn_source_node_id leaf;
    size_t piece;
    size_t piece_offset;
    size_t position;
} litryn_source_cursor;

litryn_result litryn_source_cursor_seek(const litryn_source *source, size_t position,
                                        litryn_source_cursor *out_cursor);
bool litryn_source_cursor_span(const litryn_source_cursor *cursor, const unsigned char **out_bytes,
                               size_t *out_length);
void litryn_source_cursor_advance(litryn_source_cursor *cursor, size_t length);

#endif
