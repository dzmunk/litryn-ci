#ifndef LITRYN_PAGE_MOVES_H
#define LITRYN_PAGE_MOVES_H
#include "item_moves.h"
#include "native_gap.h"
#include "render_frame.h"

/* Inspection regions and editing cells share one proof of which pages and lines can move from
 * the last capture (PUBLISHING "Moved pages and lines"). Display matches establish appearance.
 * The view and its target rows establish the sources of displayed text. A stretch of retained
 * paragraphs with their rows gives one shift of each kind for the whole stretch. Other lines
 * compare their bytes, mappings and targets to the candidate line's. A line taken from a changed
 * paragraph can need fresh word, sentence and paragraph edges (litryn_reread).
 *
 * A page can move as a unit only from the same page number with a display match, one shift per
 * kind in each flow, and matching gaps and bands. On other pages we prove each line separately.
 * Moves name pages and lines by number in the two displays. They borrow both captures. */

/* A band of a frame column holding paint and no text of the display's (a table's header or footer
 * rows repeated after a break, LANGUAGE §8): from `top` to `bottom` across the column of display
 * line `line`, which it is recorded on. Bands are in line order. */
typedef struct litryn_inspection_band
{
    size_t line;
    litryn_i64 top, bottom;
} litryn_inspection_band;

/* Pages [first, end), each the last display's page of its number, moved: its lines of flow f
 * (LITRYN_PAGE_FLOWS) by flow[f], which knows no kind where no page has such a line. */
typedef struct litryn_page_run
{
    size_t first, end;
    litryn_text_move flow[LITRYN_PAGE_FLOWS];
} litryn_page_run;

/* A line that shows what line `from` of the last display did: its regions and cells are that
 * line's, moved. from SIZE_MAX: not proved, the line is built. */
typedef struct litryn_line_move
{
    size_t from;
    litryn_text_move move;
    litryn_i64 inline_by, block_by;
    /* Its regions in the last inspection, [first, end) of segment `segment` there, once
     * litryn_inspection_lines_built finds that they pass on: SIZE_MAX, they are built. */
    size_t segment, first, end;
} litryn_line_move;

/* Exact lines [first, end) of paragraph `paragraph`, each showing what a line of the last display
 * did, though the paragraph reads otherwise, or in other targets, than that line's, or it stands
 * elsewhere in it. */
typedef struct litryn_reread
{
    size_t paragraph, first, end;
} litryn_reread;

/* An exact page of no run that has lines: its first line's move is `at` among the lines'. */
typedef struct litryn_lone_page
{
    size_t page, at;
} litryn_lone_page;

typedef struct litryn_page_moves
{
    litryn_vector runs;  /* litryn_page_run, ascending and apart. */
    litryn_vector alone; /* litryn_lone_page, ascending. */
    litryn_vector lines; /* litryn_line_move of their lines, page after page. */
    /* litryn_reread: where a word, a sentence or the paragraph's text ends in these lines the text
     * around them tells, and it is to be asked again. Every other line proved moved stands in the
     * same text. */
    litryn_vector reread;
    /* The pages with nothing to build, those in runs and the empty ones the display matched, and
     * the lines proved moved on others. */
    size_t pages, proved;
    litryn_stage_count work; /* Moves made, lines compared by their items, and pages read. */
} litryn_page_moves;

/* One capture: its frame, targets and, in line order, what stands on its lines besides their text
 * (litryn_native_gap_placement and litryn_inspection_band). */
typedef struct litryn_page_moves_side
{
    const litryn_render_frame *frame;
    const litryn_forward_targets *targets;
    const litryn_vector *gaps, *bands;
} litryn_page_moves_side;

/* Each side lends its frame, targets and marks for both calls. Taken
 * identifies the chunks shared by view and target rows. Without it
 * every line needs a comparison of its items. */
typedef struct litryn_page_comparison
{
    litryn_page_moves_side now, last;
    const litryn_evaluated_taken *taken;
} litryn_page_comparison;

/* Begin proves page runs for the table reader. It then supplies now.bands.
 * Finish checks the bands and proves lines outside the runs before any
 * page, line or region can be taken. Always destroy, including on failure. */
litryn_result litryn_page_moves_begin(litryn_allocator, const litryn_page_comparison *,
                                      litryn_page_moves *);
litryn_result litryn_page_moves_finish(const litryn_page_comparison *, litryn_page_moves *);
void litryn_page_moves_destroy(litryn_page_moves *);

/* The run page `page` is in, or the moves of its lines, one after another: NULL for none. *near is
 * where the reader stands, zero before its first read: pages read in order cost a constant. */
const litryn_page_run *litryn_page_moves_run(const litryn_page_moves *, size_t *near, size_t page);
litryn_line_move *litryn_page_moves_lines(const litryn_page_moves *, size_t *near, size_t page);
/* How far the records on the last display's (`was`) line `line` moved to page `page` of the run:
 * NULL for a line that is not on that page's of the last display. The lines of one of a capture's
 * chunks are of one flow, so one line of it tells its move. */
const litryn_text_move *litryn_page_run_move(const litryn_page_run *,
                                             const litryn_text_display_view *was, size_t page,
                                             size_t line);
#endif
