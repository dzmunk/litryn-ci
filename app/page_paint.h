#ifndef LITRYN_PAGE_PAINT_H
#define LITRYN_PAGE_PAINT_H
#include "section_units.h"

/* A page's paint and key live in one immutable unit. The table belongs to
 * the output builder. The units use the retention's lasting allocator. */
typedef struct litryn_page_paint_writer
{
    litryn_allocator allocator;
    litryn_section_unit **made;
    size_t pages;
} litryn_page_paint_writer;

bool litryn_page_paint_take(void *user, size_t page, const unsigned char *bytes, size_t length,
                            const unsigned char *key, size_t key_length);
size_t litryn_page_paint_offset(size_t at, const size_t *spans, litryn_section_unit *const *made,
                                size_t pages);

/* Choose a reference, a unit the writer took, or the pair left in the buffers.
 * Advance the key cursor only over bytes still in the key buffer. */
typedef struct litryn_page_paint_input
{
    const unsigned char *svg;
    const size_t *spans;
    const litryn_vector *keys;
    const size_t *key_ends;
    litryn_section_unit **made;
    size_t key_cursor;
} litryn_page_paint_input;

litryn_result litryn_page_paint_keep(litryn_page_paint_input *input, litryn_allocator allocator,
                                     size_t page, bool blank, bool referred,
                                     litryn_section_unit *previous, litryn_section_unit **out);
#endif
