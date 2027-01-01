#ifndef LITRYN_PARAGRAPH_STARTS_H
#define LITRYN_PARAGRAPH_STARTS_H
#include "chunk_driver.h"
#include "layout_unit.h"
#include "litryn/vector.h"

/* Where the paragraphs of a generation start. A plan says what its paragraph adds to the cursor it
 * starts from and never where it stands, so a start follows from an earlier one and the plans
 * between. A generation keeps the first start of each run of paragraphs that start in one region,
 * each where the one before it ended: a sequence of runs beside its sequence of plans. An edit that
 * moves every later paragraph changes a start a region and no plan. A run counts the note lines
 * that its paragraphs' marks add, so that a note with more lines changes no later start either. A
 * region holds few paragraphs, so any start is found by the run that holds it and the few steps
 * before it there. The first run starts where the text does: one of no paragraph where the first of
 * them starts elsewhere, a table's row that went on. */

typedef struct litryn_optimizer_cursor
{
    /* A region at or past the region count is the virtual overset suffix. */
    size_t region;
    litryn_layout_unit used;
    /* Footnotes (litryn_paragraph_flow.notes): the height the region's area takes, its gap
     * included (zero when empty), the next note line to place, and the end of the note lines owed
     * (those of every note whose mark is placed: all of them in the notes' bodies); pending < due
     * is a carry. */
    litryn_layout_unit area;
    size_t pending, due;
    /* The rest of a note `held` back until the column may end below its text
     * (litryn_optimizer_note_place): it follows from `foot`, the end of the text's last line there
     * (zero with none held). `run`: with footnotes, the lines of the paragraph being set that stand
     * in the region (zero between paragraphs). */
    bool held;
    litryn_layout_unit foot;
    size_t run;
    /* Text on both sides of a wrap: an open row, the band [row_top, row_top +
     * row_above + row_below) of the line of its paragraph that opened it in its first stretch,
     * whose stretch row_next (from one) the paragraph's next line may take at its baseline; `used`
     * is the row's bottom. row_next zero: none open (always so between paragraphs). */
    litryn_layout_unit row_top, row_above, row_below;
    size_t row_next;
    /* With footnotes, what the last region it left had taken, and through that the ones before
     * (litryn_optimizer_exit), plus one, as the build goes on; zero for a cursor that says where it
     * stands and no more. No part of its place. */
    size_t exit;
} litryn_optimizer_cursor;

/* Two cursors stand in one place and owe as many note lines, whatever those are numbered. */
static inline bool litryn_optimizer_same_place(const litryn_optimizer_cursor *a,
                                               const litryn_optimizer_cursor *b)
{
    return a->region == b->region && a->used == b->used && a->area == b->area &&
           a->due - a->pending == b->due - b->pending && a->held == b->held && a->foot == b->foot &&
           a->run == b->run && a->row_next == b->row_next &&
           (!a->row_next || (a->row_top == b->row_top && a->row_above == b->row_above &&
                             a->row_below == b->row_below));
}

/* Two cursors place what follows alike. */
static inline bool litryn_optimizer_same_cursor(const litryn_optimizer_cursor *a,
                                                const litryn_optimizer_cursor *b)
{
    return a->due == b->due && litryn_optimizer_same_place(a, b);
}

/* The cursor where its note lines are numbered `by` further on (modular), in another build. */
static inline litryn_optimizer_cursor
litryn_optimizer_cursor_renumbered(const litryn_optimizer_cursor *at, size_t by)
{
    litryn_optimizer_cursor c = *at;
    c.pending += by;
    c.due += by;
    c.exit = 0;
    return c;
}

/* What a paragraph adds to the cursor it starts from: the regions it goes on by; in the region it
 * started in, the height it took there and of the note area, and in a later one, where it left that
 * region; the note lines it placed and those it owes or holds back. The same wherever in a region
 * the paragraph stands, so that a plan holds it and no cursor. */
static inline litryn_optimizer_cursor
litryn_optimizer_cursor_step(const litryn_optimizer_cursor *from, const litryn_optimizer_cursor *to)
{
    const bool stays = to->region == from->region;
    return (litryn_optimizer_cursor){.region = to->region - from->region,
                                     .used = to->used - (stays ? from->used : 0),
                                     .area = to->area - (stays ? from->area : 0),
                                     .pending = to->pending - from->pending,
                                     .due = to->due - from->due,
                                     .held = to->held,
                                     .foot = to->held && stays ? to->foot - from->used : to->foot};
}

static inline litryn_optimizer_cursor
litryn_optimizer_cursor_after(const litryn_optimizer_cursor *from,
                              const litryn_optimizer_cursor *step)
{
    return (litryn_optimizer_cursor){.region = from->region + step->region,
                                     .used = step->used + (step->region ? 0 : from->used),
                                     .area = step->area + (step->region ? 0 : from->area),
                                     .pending = from->pending + step->pending,
                                     .due = from->due + step->due,
                                     .held = step->held,
                                     .foot = step->held && !step->region ? step->foot + from->used
                                                                         : step->foot};
}

/* What a plans sequence counts: one chunk a paragraph, its record the paragraph's plan. */
enum
{
    LITRYN_PLAN_LINES,
    LITRYN_PLAN_HYPHENS,
    LITRYN_PLAN_BEYOND,
    LITRYN_PLAN_NOTES /* The notes marked in it. */
};

/* What a starts sequence counts: one chunk a run, handed the start of its first paragraph but for
 * the number of the first note line not due there, which is the sum of the counts before it. */
enum
{
    LITRYN_STARTS_PARAGRAPHS,
    LITRYN_STARTS_NOTE_LINES
};

struct litryn_optimizer_plan;
/* What a plan's paragraph adds to its start. */
const litryn_optimizer_cursor *litryn_optimizer_plan_step(const struct litryn_optimizer_plan *);

/* Only the first paragraph of a keep group explains a move. Its cause
 * travels with the group, as a distance from that paragraph. */
typedef struct litryn_paragraph_move
{
    size_t distance;
    unsigned reason; /* litryn_paragraph_keep_reason, zero without a move. */
} litryn_paragraph_move;

/* For an isolated query. A sequential reader gets the same fact with the start. */
litryn_paragraph_move litryn_paragraph_move_at(const litryn_driver_sequence *starts, size_t i);

/* A run being found: its first paragraph and where that starts. */
typedef struct litryn_paragraph_start
{
    size_t paragraph;
    litryn_optimizer_cursor at;
    litryn_paragraph_move move;
} litryn_paragraph_start;

/* Runs found by naming paragraphs in order. */
typedef struct litryn_paragraph_start_runs
{
    litryn_vector runs;
    litryn_optimizer_cursor end; /* Where the last paragraph named ended. */
} litryn_paragraph_start_runs;

litryn_result litryn_paragraph_start_runs_init(litryn_paragraph_start_runs *, litryn_allocator);
/* Paragraphs from `paragraph` on, one or more that start in one region one after another, the
 * first at `at` and the last ending at `end`: they go on with the last run where they start in its
 * region at its end. A moved group always opens a run to keep its reason. */
litryn_result litryn_paragraph_start_note(litryn_paragraph_start_runs *, size_t paragraph,
                                          const litryn_optimizer_cursor *at,
                                          const litryn_optimizer_cursor *end,
                                          litryn_paragraph_move move);

/* The runs of `paragraphs` paragraphs, all of them named, as a sequence. */
litryn_result litryn_paragraph_starts_build(litryn_allocator, const litryn_paragraph_start_runs *,
                                            size_t paragraphs, litryn_driver_sequence **out);

/* Runs [first, end) of a sequence of starts replaced by `count` of those found, one or more, from
 * the `from`th on, which reach up to paragraph `past`, where the note lines before `due` are due.
 */
typedef struct litryn_paragraph_start_splice
{
    size_t first, end, from, count, past, due;
} litryn_paragraph_start_splice;

/* The sequence `last` with the parts `splices` name replaced, `count` of them, ascending with a run
 * or more left between two; with none it is `last`. Under `cold`, the runs found from nothing, it
 * is compared with them. */
litryn_result litryn_paragraph_starts_splice(litryn_allocator scratch,
                                             const litryn_driver_sequence *last,
                                             const litryn_paragraph_start_splice *splices,
                                             size_t count, const litryn_paragraph_start_runs *found,
                                             const litryn_driver_sequence *cold,
                                             litryn_driver_sequence **out);

/* The first paragraph that ends in `region` or past it, which the next one starts in: where none
 * does, the last that starts before it. Each run read adds to *steps. */
size_t litryn_paragraph_start_reaching(const litryn_driver_sequence *starts, size_t region,
                                       size_t *steps);

/* Reads starts in either direction: the next paragraph's takes one step. Start it at zero. It
 * borrows both sequences until reset. */
typedef struct litryn_paragraph_start_reader
{
    const litryn_driver_sequence *starts;
    litryn_driver_reader runs, plans;
    size_t paragraph, end; /* The paragraph read last, and the end of its run. */
    litryn_optimizer_cursor at;
    litryn_paragraph_move move;
} litryn_paragraph_start_reader;

/* Where paragraph i of a generation starts; at its count, where the last one ended. The reader's
 * `end` is then the end of the paragraphs, i among them, that start in its region one after
 * another. */
const litryn_optimizer_cursor *litryn_paragraph_start_read(litryn_paragraph_start_reader *,
                                                           const litryn_driver_sequence *starts,
                                                           const litryn_driver_sequence *plans,
                                                           size_t i);
#endif
