#ifndef LITRYN_PAGE_LINE_BOXES_H
#define LITRYN_PAGE_LINE_BOXES_H
#include "litryn/allocator.h"
#include "page_box.h"

/* One page's line boxes, a page chunk (PUBLISHING "Proportionate updates"): immutable once built,
 * freed with its last reference. A box in it has page zero, and its order and frame less its
 * page's bases (modular). The display makes it with the page's lines, and the owners that index
 * those lines (the editing index, the inspection) hold it by reference: two pages holding one chunk
 * hold the same boxes but for their bases. Readers go through litryn_page_lines only. */
typedef struct litryn_page_line_boxes litryn_page_line_boxes;

/* A page's lines in an owner: lines [first_line, first_line + count), their boxes its chunk's
 * (NULL with none), each box's order and frame those plus order and frame. */
typedef struct litryn_page_lines
{
    const litryn_page_line_boxes *chunk;
    const litryn_line_box *boxes;
    size_t first_line, count, order, frame;
} litryn_page_lines;

/* Box i of page p's lines, every number global. */
static inline litryn_line_box litryn_page_lines_box(const litryn_page_lines *e, size_t p, size_t i)
{
    litryn_line_box b = e->boxes[i];
    b.page = p;
    b.order += e->order;
    b.frame += e->frame;
    return b;
}

/* The entry of pages[0, count) holding line `line` (one holds it: pages in line order, each from
 * its first_line, an empty one starting where the next does), from page *hint when it or a page
 * just after holds it; *hint is set to its page. Optional `walked` gains each other entry read on
 * the way: none when *hint is the line's page, so a reader that knows its page and keeps its hint
 * walks nothing, while one searching for every line walks more as pages are added (stage_work.h).
 */
const litryn_page_lines *litryn_page_lines_find(const litryn_page_lines *pages, size_t count,
                                                size_t line, size_t *hint, size_t *walked);

/* The bytes a chunk of n boxes takes, SIZE_MAX past size_t. */
size_t litryn_page_line_boxes_bytes(size_t n);
/* A chunk of boxes[0, n) (n at least one), each made relative to the least order and frame among
 * them; *lines receives it with those bases, first_line zero. */
litryn_result litryn_page_line_boxes_make(litryn_allocator, const litryn_line_box *boxes, size_t n,
                                          litryn_page_lines *lines);
/* A chunk of n boxes (n at least one) for its maker to write at *boxes, relative to bases it
 * states, before any other holds it. */
litryn_result litryn_page_line_boxes_create(litryn_allocator, size_t n,
                                            const litryn_page_line_boxes **chunk,
                                            litryn_line_box **boxes);
/* A reference more, or one fewer (the last frees it; NULL: nothing). */
void litryn_page_line_boxes_hold(const litryn_page_line_boxes *);
void litryn_page_line_boxes_drop(const litryn_page_line_boxes *);
size_t litryn_page_line_boxes_count(const litryn_page_line_boxes *);
const litryn_line_box *litryn_page_line_boxes_at(const litryn_page_line_boxes *);
litryn_allocator litryn_page_line_boxes_allocator(const litryn_page_line_boxes *);
#endif
