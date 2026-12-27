#ifndef LITRYN_PAGE_LINE_BOXES_H
#define LITRYN_PAGE_LINE_BOXES_H
#include "litryn/allocator.h"
#include "page_box.h"

/* One page's line boxes, a page chunk (PUBLISHING "Proportionate updates"): immutable once built,
 * freed with its last reference. A box in it has its line's flow (LITRYN_PAGE_FLOWS) for a page,
 * and its order and frame less that flow's bases on its page (modular). A text's display makes it
 * with the page's lines, and the owners that
 * index those lines (the text's inspection and editing index, and a publication's) hold it by
 * reference, each stating the orders and frames of its runs. */
typedef struct litryn_page_line_boxes litryn_page_line_boxes;

/* Lines of one page in one frame and of one of its flows (`flow`), their reading orders following
 * one another: `count` of them from the page's line `first` on, their boxes the chunk's at
 * `boxes`, their orders from `order` on, all in `frame`; `text` is whose they are among the texts
 * of an owner that has several (a publication: litryn_inspection_descriptors.texts), else zero. */
typedef struct litryn_line_run
{
    const litryn_page_line_boxes *chunk;
    const litryn_line_box *boxes;
    size_t first, count, order, frame, text, flow;
} litryn_line_run;

/* A page's lines in an owner: lines [first_line, first_line + count), in run_count runs, each as
 * long as its chunk allows. */
typedef struct litryn_page_lines
{
    const litryn_line_run *runs;
    size_t run_count, first_line, count;
} litryn_page_lines;

/* The lines of an owner's pages, each reading order below their number taken once and each box
 * with an extent: immutable once made (litryn_page_rows_end), freed with its last reference,
 * holding one of its runs' chunks for each. A text's inspection and its editing index hold one
 * between them. Lines are numbered page after page; a page's may be passed over, numbered without
 * being held (litryn_page_rows_pass). */
typedef struct litryn_page_rows
{
    litryn_allocator allocator;
    size_t references, page_count, run_count;
    size_t line_count, held;     /* One more than the last line's number; the lines held. */
    size_t storage;              /* Its bytes and those of its runs' boxes. */
    size_t filled, run_capacity; /* The pages up to the last one with a run; the runs' room. */
    litryn_page_lines *pages;
    litryn_line_run *runs; /* Every page's, in page order. */
} litryn_page_rows;

/* The run holding line i of a page (i below its count). */
static inline const litryn_line_run *litryn_page_lines_run(const litryn_page_lines *e, size_t i)
{
    size_t lo = 0;
    size_t hi = e->run_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (e->runs[mid].first <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return &e->runs[lo];
}

/* Box i of page p's lines, every number global. */
static inline litryn_line_box litryn_page_lines_box(const litryn_page_lines *e, size_t p, size_t i)
{
    const litryn_line_run *r = litryn_page_lines_run(e, i);
    litryn_line_box b = r->boxes[i - r->first];
    b.page = p;
    b.order = r->order + (i - r->first);
    b.frame = r->frame;
    return b;
}

/* Whether lines [i, i + n) of one page and [j, j + n) of another are the same boxes of the same
 * chunks, whatever orders and frames their owners give them. */
bool litryn_page_lines_same_boxes(const litryn_page_lines *, size_t i, const litryn_page_lines *,
                                  size_t j, size_t n);

/* The box of line `line`, found from page *hint when it or a page just after holds it; *hint is
 * set to its page. A line the rows do not hold has none: a box of no extent on page SIZE_MAX.
 * Optional `walked` gains each other page's entry read on
 * the way: none when *hint is the line's page, so a reader that knows its page and keeps its hint
 * walks nothing, while one searching for every line walks more as pages are added (stage_work.h).
 */
litryn_line_box litryn_page_rows_box(const litryn_page_rows *, size_t line, size_t *hint,
                                     size_t *walked);

/* Rows of `pages` pages, none with a line yet and with room for `runs` runs: one reference, the
 * caller's, who gives them their runs in page order and ends them before anything reads them. */
litryn_result litryn_page_rows_create(litryn_allocator, size_t pages, size_t runs,
                                      litryn_page_rows **);
/* Page `page`, the last one with a run or a later one, takes the lines of a run (a chunk's,
 * litryn_page_line_boxes_run, or other rows') after those it has: text `text`'s, its first line's
 * order `order` and its frame `frame`. INVALID_ARGUMENT out of page order or past the room, and for
 * a chunk holding a box without extent. */
litryn_result litryn_page_rows_add(litryn_page_rows *, size_t page, const litryn_line_run *,
                                   size_t text, size_t order, size_t frame);
/* Page `page`, a later one than the last with a run, has `count` lines that are not held here (a
 * pending page's): it stands as a page of none, and the lines after it keep their numbers. */
litryn_result litryn_page_rows_pass(litryn_page_rows *, size_t page, size_t count);
/* The rows are whole. INVALID_ARGUMENT unless each reading order below the number of lines held is
 * taken once. */
litryn_result litryn_page_rows_end(litryn_page_rows *);
/* Whole rows of `count` lines on `pages` pages from their boxes, in page order, each page's in a
 * chunk of its own. */
litryn_result litryn_page_rows_make(litryn_allocator, const litryn_line_box *boxes, size_t count,
                                    size_t pages, litryn_page_rows **);
/* A reference more, or one fewer (the last frees them; NULL: nothing). */
void litryn_page_rows_hold(const litryn_page_rows *);
void litryn_page_rows_drop(const litryn_page_rows *);

/* A chunk of n boxes (n at least one) for its maker to write at *boxes, relative to bases it
 * states, before any other holds it. */
litryn_result litryn_page_line_boxes_create(litryn_allocator, size_t n,
                                            const litryn_page_line_boxes **chunk,
                                            litryn_line_box **boxes);
/* A chunk's number (record_ids.h), its maker's to give before any other holds it: those of one
 * number hold the same boxes. Zero, none, until then. */
void litryn_page_line_boxes_number(const litryn_page_line_boxes *, litryn_u64 number);
litryn_u64 litryn_page_line_boxes_id(const litryn_page_line_boxes *);
/* Which of its chunk's boxes the first line of a run has. */
size_t litryn_line_run_place(const litryn_line_run *);
/* A reference more, or one fewer (the last frees it; NULL: nothing). */
void litryn_page_line_boxes_hold(const litryn_page_line_boxes *);
void litryn_page_line_boxes_drop(const litryn_page_line_boxes *);
/* How many runs its lines are in (litryn_line_run), worked out when first asked for, and run k:
 * its lines, its first one's order and its frame as the chunk holds them. */
size_t litryn_page_line_boxes_runs(const litryn_page_line_boxes *);
litryn_line_run litryn_page_line_boxes_run(const litryn_page_line_boxes *, size_t k);
#endif
