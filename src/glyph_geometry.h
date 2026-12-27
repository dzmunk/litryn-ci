#ifndef LITRYN_GLYPH_GEOMETRY_H
#define LITRYN_GLYPH_GEOMETRY_H
#include "chunk_driver.h"
#include "edit_map.h"
#include "glyph_run.h"
#include "pagination.h"
#include "paragraph_record.h"
#include "stage_work.h"

/* Private immutable page-local Q31.32-inch geometry: +x right, +y down.
 * No drawing, clipping, ink bounds, resource tokens or policy callbacks. */
enum
{
    LITRYN_GLYPH_PLACEMENT_BY_SIDE = 32
};

typedef struct litryn_glyph_geometry_line litryn_glyph_geometry_line;
typedef struct litryn_glyph_geometry_page litryn_glyph_geometry_page;
typedef struct litryn_glyph_geometry_view litryn_glyph_geometry_view;
/* Called for each page once its lines are placed, before its clusters: the page record has its
 * lines and cluster counts, and the lines all but their glyphs. Naming a page of an earlier
 * result whose records are equal to this one's (previous_lines, its lines) leaves this page's
 * clusters and glyphs unwritten: its lines take their glyph counts from previous_lines, and the
 * caller writes the records (litryn_glyph_geometry_view.reused). SIZE_MAX builds the page. */
typedef litryn_result (*litryn_glyph_geometry_reuse_fn)(
    void *user, size_t page, const litryn_glyph_geometry_page *, const litryn_glyph_geometry_line *,
    size_t *previous_page, const litryn_glyph_geometry_line **previous_lines);

/* Lines standing one after another: `count` lines from line `line` of a geometry, on page `page`
 * in column `column` of its flow, in frame `frame` (both zero without one), are the composition's
 * from `composition`, of the page's flow `flow` (LITRYN_PAGE_FLOWS). */
typedef struct litryn_glyph_placed_range
{
    size_t composition, line, count, page, column, frame;
    unsigned flow;
} litryn_glyph_placed_range;

/* Called for each page before its lines are placed, with what it holds: its `count` ranges
 * (litryn_glyph_geometry_view.placed), and its record's counts (line_count, cluster_count,
 * block_extent, blank, overfull; first_line its first line's number). Naming an earlier result's
 * lines for the page (*previous, line_count of them, each the line placed from the same input line)
 * takes them in place of placing these: each keeps its placement and advances, its numbers this
 * result's (input and composition line, paragraph, logical start, page). A page whose clusters and
 * glyphs that result's page *previous_page holds (SIZE_MAX: none) takes them as reuse does, and
 * reuse is not asked. NULL places the page and asks reuse. */
typedef litryn_result (*litryn_glyph_geometry_take_fn)(void *user, size_t page,
                                                       const litryn_glyph_geometry_page *,
                                                       const litryn_glyph_placed_range *ranges,
                                                       size_t count, size_t *previous_page,
                                                       const litryn_glyph_geometry_line **previous);

/* Called with a page's record and its lines (NULL for one whose lines are not placed): see
 * litryn_glyph_geometry_request.took and defer. */
typedef litryn_result (*litryn_glyph_geometry_page_fn)(void *user, size_t page,
                                                       const litryn_glyph_geometry_page *,
                                                       const litryn_glyph_geometry_line *);

/* Called once every page is placed, before any page's reuse but take's is asked (the view names
 * a page take named an earlier page for in `reused`) and before any page's clusters and glyphs
 * are written: pages [0, *pages) are built but those it marks in `pending` (page_count flags, all
 * clear on entry), and every later one is left pending (litryn_glyph_geometry_view.built_pages). */
typedef litryn_result (*litryn_glyph_geometry_stop_fn)(void *user,
                                                       const litryn_glyph_geometry_view *decided,
                                                       size_t *pages, bool *pending);

/* Which lines are read for their places beside the built pages': pages left pending are placed too
 * where they hold one. */
typedef struct litryn_glyph_geometry_places
{
    /* Given a paragraph a built page holds a line of: paragraphs [*first, *end), it among them,
     * whose lines' places are read with that line's (all of a box or a table reaching the page), or
     * none, *first == *end. */
    litryn_result (*together)(void *user, size_t paragraph, size_t *first, size_t *end);
    /* The first paragraph at or after `from` whose lines' places are read wherever they stand,
     * SIZE_MAX for none. */
    litryn_result (*anywhere)(void *user, size_t from, size_t *paragraph);
    void *user;
} litryn_glyph_geometry_places;

typedef struct litryn_glyph_geometry_request
{
    const litryn_pagination_result *pagination;
    bool logical_start; /* Opt-in: use native Paragraph base direction. */
    /* Alternative to uniform pagination; every attempted width must match. */
    const litryn_publishing_flow_result *flow;
    /* Optional: each input paragraph's record (litryn_paragraph_record), of which glyph geometry
     * reads indents and turned cells where record_has states the records have them
     * (LITRYN_PARAGRAPH_HAS_*), and the rest by value; NULL: none.
     * - Indents: lines keep their narrowed measure; only their inline origin moves. The start
     *   edge is left for left-to-right paragraphs; right-to-left lines end at the narrowed
     *   measure. A left-to-right line moves by its indent less the right inset, a right-to-left
     *   one by the left inset, a hanging marker by the left inset too. The first line's indent
     *   (signed, LANGUAGE §4) narrows that line and moves a left-to-right one's start; the end
     *   indent, which the indent holds, moves a right-to-left paragraph's lines.
     * - Cells (LANGUAGE §8, litryn_paragraph_setup.cell): a row's cells stand side by side,
     *   each opening at its row's top; a cell's lines stand beside the rows it spans past one:
     *   the rows after them start below its lines.
     * - Cell turns (with cells): a turned cell's lines are placed unturned; then the block they
     *   make, from its first line's start to its last line's end and between its cell's edges,
     *   is turned half about its centre: each glyph's origin (x, y) stands at
     *   (start + end - x, top + bottom - y), turned to (-1, 0). A quarter-turned cell's lines are
     *   measured at its cell measure (its block is that long; zero but for quarter turns),
     *   stacked from its first line's top t: with u = x - start and v = y - t, a glyph a quarter
     *   turn counter-clockwise stands at (start + v, t + measure - u), turned to (0, -1), its
     *   first line at the cell's left; three quarters, at (end - v, t + u), turned to (0, 1), its
     *   first line at the right. Its lines are turned (litryn_glyph_geometry_line.turned) and
     *   carry that measure (turn_measure).
     * - Anchors: nonzero for an object at its column's top or bottom
     *   (litryn_paragraph_setup.anchor), moved there by the flow, which checks its place:
     *   its lines stand out of their order, and every other line of its column still runs down
     *   in order.
     * - Nudges and side offsets: its lines' blocks, baselines, origins, glyphs and carets all
     *   move; what the flow placed is as without them. */
    litryn_paragraph_record_fn record_at;
    void *record_user;
    unsigned record_has;
    /* Optional per-input-paragraph placement of unjustified lines in its two low bits: 0 start,
     * 1 center, 2 end. Bits 2 to 4 hold 1 + the placement of a paragraph's only line
     * (a caption's, LANGUAGE §8), also 3 outside and 4 inside; zero for none. BY_SIDE swaps start
     * and end on a left page, except where that single-line override applies. */
    const unsigned char *placements;
    size_t placement_count;
    /* With record_at, the first cap_count input paragraphs' drop caps (LANGUAGE §4, their
     * records' setup.cap; zero: none), left-to-right only: a cap's lines after its first are
     * narrowed by its width and start after it; its glyphs stand at its first line's start edge
     * whatever the placement, on the baseline its lines less one pitch below. */
    size_t cap_count;
    litryn_glyph_geometry_reuse_fn reuse; /* Optional. */
    /* Optional, with reuse, and asked only of a flow with no path or turned cell. */
    litryn_glyph_geometry_take_fn take;
    /* Optional, with take: told in page order, where reuse would be asked, of each page take named
     * lines for (and verify_take is clear). */
    litryn_glyph_geometry_page_fn took;
    /* Optional, with reuse: told in page order, where reuse would be asked, of each page left
     * pending, whatever take named for it. Its reuse is not asked then: litryn_glyph_geometry_
     * complete asks `late` (as reuse) when it builds it. Without defer every page's reuse is asked
     * in order. With take and defer a pending page's lines are not placed either
     * (litryn_glyph_geometry_view.unplaced). */
    litryn_glyph_geometry_page_fn defer;
    litryn_glyph_geometry_reuse_fn late;
    /* Optional: the lines read on pages whose lines are not placed, which are placed for them; the
     * last page's lines are too where lines after them are placed nowhere (overset). */
    litryn_glyph_geometry_places places;
    void *reuse_user;
    /* With take: each page taken is placed too and every line compared with the one taken; a
     * difference refuses. Reuse is then asked as for a page placed. */
    bool verify_take;
    /* Optional: where pages stop being built. */
    litryn_glyph_geometry_stop_fn stop;
    void *stop_user;
    /* Optional, borrowed: the session's record ids, which a glyph run made of lines without an
     * origin takes its id from (litryn_record_ids), as does a run made again in place of one held
     * with records. NULL: those runs' ids are zero. */
    litryn_record_ids *ids;
    /* The glyph runs (PUBLISHING "Run records and page views"): a sequence of the chunk driver's
     * (chunk_driver.h) over the composition's lines, wherever they stand: one chunk for each run of
     * the composition's origins (litryn_line_origin) whose lines are upright and placed, or all
     * placed nowhere, known by the run's id, and one for each further stretch of lines of one
     * paragraph, up to LITRYN_GLYPH_RUN_LINES of them, known by zero; its counts are lines. A
     * chunk holds its run when a line of it stands on a page built and taken from no earlier
     * page, and none else. `runs` (optional, borrowed) is the sequence
     * of an earlier result of this story whose composition the request's composition was made
     * from: each chunk of it the composition still holds whole and nothing names again is taken
     * with its run, by reference, wherever its lines stand now. `changed_lines` made some of that
     * composition's lines into others, possibly none, and every line outside its runs is as it
     * was: where nothing is known of them, one run makes all. NULL runs: every chunk is made. */
    const litryn_driver_sequence *runs;
    litryn_edit_index changed_lines;
    /* Where runs and their sequence are made: allocators that outlive every result holding them.
     * Invalid: the build's. */
    litryn_allocator run_allocator;
    /* The oracle: every run taken is made again and compared with it; a difference refuses. */
    bool verify_runs;
} litryn_glyph_geometry_request;

struct litryn_glyph_geometry_page
{
    size_t input_page, first_line, line_count, first_cluster, cluster_count, first_glyph,
        glyph_count;
    litryn_layout_unit block_extent;
    bool blank, overfull;
};

struct litryn_glyph_geometry_line
{
    size_t input_line, composition_line, page, paragraph;
    size_t logical_start, logical_length; /* Exact composed interval, including empty hard lines. */
    litryn_layout_unit block_start, baseline, block_end;
    litryn_layout_unit logical_inline_advance, optical_inline_advance;
    litryn_layout_unit inline_origin; /* Positional; advances remain origin-independent. */
    litryn_layout_unit left_protrusion, right_protrusion;
    /* Which amounts set each edge's hang (TEXT_COMPOSITION "Optical margin alignment"). */
    litryn_margin_protrusion_source left_source, right_source;
    size_t first_cluster, cluster_count, first_glyph, glyph_count;
    /* Set on a path frame's line, bent onto the path, and on a turned
     * table cell's line (litryn_paragraph_record.cell_turn): its glyphs stand turned
     * (litryn_glyph_geometry_view.turns); its clusters' intervals and its block extents stay
     * those of the line unturned, which no caret or region may read. */
    bool turned;
    /* Which of its page's flows it is of (LITRYN_PAGE_FLOWS). */
    unsigned char flow;
    /* A quarter-turned table cell's line: its cell's measure (litryn_paragraph_setup
     * .cell_measure), the length of the block its lines turn in; zero on every other line. */
    litryn_layout_unit turn_measure;
    /* Its paragraph's base direction is right to left: its start edge is the right one. */
    bool right_to_left;
    /* How far right and down it stands from the place the flow gave it
     * (litryn_paragraph_record.nudges), already in its origin, block and baseline: its
     * place in its column is those less this. Includes a table moved to the opposite edge. */
    litryn_layout_unit nudge[2];
};

/* Whether two lines are equal, field by field. */
static inline bool litryn_glyph_geometry_line_equal(const litryn_glyph_geometry_line *x,
                                                    const litryn_glyph_geometry_line *y)
{
    return x->input_line == y->input_line && x->composition_line == y->composition_line &&
           x->page == y->page && x->paragraph == y->paragraph &&
           x->logical_start == y->logical_start && x->logical_length == y->logical_length &&
           x->block_start == y->block_start && x->baseline == y->baseline &&
           x->block_end == y->block_end && x->logical_inline_advance == y->logical_inline_advance &&
           x->optical_inline_advance == y->optical_inline_advance &&
           x->inline_origin == y->inline_origin && x->left_protrusion == y->left_protrusion &&
           x->right_protrusion == y->right_protrusion && x->left_source == y->left_source &&
           x->right_source == y->right_source && x->first_cluster == y->first_cluster &&
           x->cluster_count == y->cluster_count && x->first_glyph == y->first_glyph &&
           x->glyph_count == y->glyph_count && x->turned == y->turned && x->flow == y->flow &&
           x->turn_measure == y->turn_measure && x->right_to_left == y->right_to_left &&
           x->nudge[0] == y->nudge[0] && x->nudge[1] == y->nudge[1];
}

typedef struct litryn_glyph_geometry_work
{
    size_t pages, lines, visual_clusters, effective_clusters, suppressed_clusters,
        empty_display_clusters;
    size_t measurement_fragments, expanded_fragments, glyphs, suppressed_glyphs;
    size_t spacing_adjustments, expansion_adjustments, tracking_adjustments, backtracking_clusters;
    size_t reused_pages;
    /* The driver's walks of the runs: runs made (with records or without), taken by reference,
     * and backdated (made equal to one held); runs made again with records once their lines
     * stand on a page built (a second walk); the walks whose change was found over every line
     * instead of the composition's patch, a line of the flow being turned; and the walks made
     * whole because theirs gave no sequence standing for the lines (which never happens but on
     * a defect). */
    size_t runs_made, runs_taken, runs_backdated, runs_named, runs_rederived, runs_redone;
    /* Lines built in a run made again that the composition kept as a line it had
     * (litryn_line_origin.kept_making) but whose line the last result cannot name, its run
     * having been continued over a break: given no line of the last result. */
    size_t kept_lines_unnamed;
    /* Cursor starts in the walks of the pages whose lines need run records. */
    size_t run_seeks;
    size_t taken_pages; /* Taken by the request's take, their lines not placed. */
    size_t peak_clusters_per_line, peak_glyphs_per_line;
    /* Lines placed (made) and pages taken or reused (copied). */
    litryn_stage_count counted;
} litryn_glyph_geometry_work;
typedef struct litryn_glyph_geometry_result litryn_glyph_geometry_result;

typedef struct litryn_glyph_geometry_report
{
    litryn_glyph_geometry_result *result;
    litryn_glyph_geometry_work work;
} litryn_glyph_geometry_report;

/* How a turned line holding no cluster stands (an empty paragraph or an empty hard line, on a path
 * or in a turned table cell): its turn there, anchored at its inline origin. */
typedef struct litryn_glyph_line_turn
{
    size_t line;
    litryn_glyph_turn turn;
} litryn_glyph_line_turn;

/* A glyph run as a geometry holds it: the run and the source cluster and glyph its records count
 * from here (litryn_glyph_run_place), which a run taken from an earlier result holds anew. */
typedef struct litryn_glyph_run_use
{
    litryn_glyph_run *run;
    size_t source_cluster, source_glyph;
} litryn_glyph_run_use;

/* Where a built line's records are held (litryn_glyph_geometry_view.line_runs). */
typedef struct litryn_glyph_line_run
{
    litryn_u32 run, line;
} litryn_glyph_line_run;

/* The range of `count` holding composition line `line`, or with `placed` display line `line`,
 * found by halving; `order` their indexes in composition order, NULL for the ranges' own. NULL
 * where none holds it. */
static inline const litryn_glyph_placed_range *
litryn_glyph_placed_find(const litryn_glyph_placed_range *ranges, const size_t *order, size_t count,
                         size_t line, bool placed)
{
    size_t lo = 0;
    size_t hi = count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_glyph_placed_range *r = &ranges[order && !placed ? order[mid] : mid];
        if ((placed ? r->line : r->composition) <= line)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo == count)
    {
        return NULL;
    }
    const litryn_glyph_placed_range *r = &ranges[order && !placed ? order[lo] : lo];
    return line - (placed ? r->line : r->composition) < r->count ? r : NULL;
}

struct litryn_glyph_geometry_view
{
    const litryn_pagination_result *pagination;
    const litryn_publishing_flow_result *flow;
    const litryn_block_layout_result *layout; /* Borrowed common lower owner. */
    const litryn_glyph_geometry_page *pages;
    size_t page_count;
    const litryn_glyph_geometry_line *lines;
    size_t line_count;
    /* Where the composition's lines stand: a range for each column (or uniform page) holding
     * lines, in line order, and in placed_order their indexes in composition order (NULL where
     * the two orders are the same). The composition's first line_count lines are each in one
     * range; the lines after them are placed nowhere (overset). */
    const litryn_glyph_placed_range *placed;
    const size_t *placed_order;
    size_t placed_count;
    /* Clusters and glyphs are numbered through the whole story (cluster_count and glyph_count,
     * and every record's ordinals), but held only for the lines built, in glyph runs
     * (glyph_run.h): a built line's records are line line_runs[line].line of run
     * runs[line_runs[line].run] (litryn_glyph_geometry_cluster_at, _glyph_at, _turn_at). A line
     * on a page taken from an earlier result (reused) or pending holds none: its run is
     * UINT32_MAX. Each run is the lines of one paragraph, consecutive in the composition. */
    size_t cluster_count;
    size_t glyph_count;
    const litryn_glyph_run_use *runs;
    size_t run_count;
    const litryn_glyph_line_run *line_runs;
    /* With a reuse callback, per page: the earlier page it named, or SIZE_MAX. Such a page's
     * clusters and glyphs are unwritten. NULL without one. */
    const size_t *reused;
    /* With the request's runs, per line: the previous result's composition line at the
     * corresponding origin, or SIZE_MAX. Unless runs_taken, this is only a
     * candidate for the display to compare. NULL without a previous result. */
    const size_t *taken_lines;
    /* Beside taken_lines, per line: whether the run it took was the last result's run itself,
     * taken whole by reference (its origin, and so its line's records, unchanged). */
    const bool *runs_taken;
    /* A line may be turned (litryn_glyph_geometry_line.turned): its glyphs' runs hold their
     * turns (litryn_glyph_geometry_turn_at). A turned glyph's origin is already where it
     * stands. */
    bool turned;
    /* Each turned line holding no cluster, in line order. */
    const litryn_glyph_line_turn *empty_turns;
    size_t empty_turn_count;
    /* The pages built (litryn_glyph_geometry_request.stop): those before built_pages that
     * `pending` does not mark (NULL: none is marked). Every other page is pending: its lines and
     * clusters are numbered, but it holds no records, its lines have no glyphs (glyph_count 0),
     * and it names no earlier page or line; litryn_glyph_geometry_complete builds it, taking what
     * it was decided to take from an earlier result. */
    size_t built_pages;
    const bool *pending;
    /* Per page, whether its lines are not placed: a pending page's, whose record and ranges
     * (`placed`) say all that is known of them, until it is built, a run with a line on a built
     * page reaches it or a line of it is read (litryn_glyph_geometry_request.places). NULL: every
     * page's lines are placed. */
    const bool *unplaced;
};

/* Whether page p's lines are placed (litryn_glyph_geometry_view.unplaced). */
static inline bool litryn_glyph_geometry_page_placed(const litryn_glyph_geometry_view *v, size_t p)
{
    return !v->unplaced || !v->unplaced[p];
}

/* Line `line` of a geometry view, on a page whose lines are placed, every number of it the view's
 * (read lines only through this and the functions after it). */
static inline litryn_glyph_geometry_line
litryn_glyph_geometry_line_at(const litryn_glyph_geometry_view *v, size_t line)
{
    return v->lines[line];
}

/* The range composition line `line` stands in, NULL for one placed nowhere (overset). */
static inline const litryn_glyph_placed_range *
litryn_glyph_geometry_placed(const litryn_glyph_geometry_view *v, size_t line)
{
    return litryn_glyph_placed_find(v->placed, v->placed_order, v->placed_count, line, false);
}

/* The line placed from composition line `line`, SIZE_MAX for one placed nowhere (overset). */
static inline size_t litryn_glyph_geometry_composed_line(const litryn_glyph_geometry_view *v,
                                                         size_t line)
{
    const litryn_glyph_placed_range *r = litryn_glyph_geometry_placed(v, line);
    return r ? r->line + (line - r->composition) : SIZE_MAX;
}

/* Where line `line`'s records are held: its run, UINT32_MAX for none, and its line there. */
static inline litryn_glyph_line_run
litryn_glyph_geometry_line_run(const litryn_glyph_geometry_view *v, size_t line)
{
    return v->line_runs[line];
}

/* Whether page p of a geometry view is built (litryn_glyph_geometry_view.built_pages). */
static inline bool litryn_glyph_geometry_built(const litryn_glyph_geometry_view *v, size_t p)
{
    return p < v->built_pages && (!v->pending || !v->pending[p]);
}

/* Where built line `line`'s records stand: in its run, at its line there. */
static inline litryn_glyph_run_place
litryn_glyph_geometry_place(const litryn_glyph_geometry_view *v, size_t line)
{
    const litryn_glyph_geometry_line *l = &v->lines[line];
    const litryn_glyph_line_run at = v->line_runs[line];
    const litryn_glyph_run_use *use = at.run != UINT32_MAX ? &v->runs[at.run] : NULL;
    return (litryn_glyph_run_place){.page = l->page,
                                    .line = line,
                                    .first_cluster = l->first_cluster,
                                    .first_glyph = l->first_glyph,
                                    .inline_origin = l->inline_origin,
                                    .baseline = l->baseline,
                                    .source_cluster = use ? use->source_cluster : 0,
                                    .source_glyph = use ? use->source_glyph : 0};
}

/* A built line's records, to read in turn: its run, its line there and where it stands. */
typedef struct litryn_glyph_geometry_records
{
    const litryn_glyph_run *run;
    size_t line;
    litryn_glyph_run_place place;
} litryn_glyph_geometry_records;

static inline litryn_glyph_geometry_records
litryn_glyph_geometry_records_of(const litryn_glyph_geometry_view *v, size_t line)
{
    const litryn_glyph_line_run at = v->line_runs[line];
    return (litryn_glyph_geometry_records){
        .run = v->runs[at.run].run, .line = at.line, .place = litryn_glyph_geometry_place(v, line)};
}

/* A built line's cluster numbered `cluster` (of the line), whole. */
static inline litryn_glyph_geometry_cluster
litryn_glyph_geometry_cluster_at(const litryn_glyph_geometry_view *v, size_t line, size_t cluster)
{
    const litryn_glyph_line_run at = v->line_runs[line];
    return litryn_glyph_run_cluster_at(v->runs[at.run].run, at.line,
                                       cluster - v->lines[line].first_cluster,
                                       litryn_glyph_geometry_place(v, line));
}

/* A built line's glyph numbered `glyph` (of the line), whole. */
static inline litryn_glyph_geometry_glyph
litryn_glyph_geometry_glyph_at(const litryn_glyph_geometry_view *v, size_t line, size_t glyph)
{
    const litryn_glyph_line_run at = v->line_runs[line];
    return litryn_glyph_run_glyph_at(v->runs[at.run].run, at.line,
                                     glyph - v->lines[line].first_glyph,
                                     litryn_glyph_geometry_place(v, line));
}

/* A built line's glyph numbered `glyph`'s turn: zero for an upright glyph. */
static inline litryn_glyph_turn litryn_glyph_geometry_turn_at(const litryn_glyph_geometry_view *v,
                                                              size_t line, size_t glyph)
{
    const litryn_glyph_line_run at = v->line_runs[line];
    return litryn_glyph_run_turn_at(v->runs[at.run].run, at.line,
                                    glyph - v->lines[line].first_glyph);
}

/* Borrows the complete pagination chain. Owns its geometry and a reference to each of its glyph
 * runs; the records it builds are packed into runs once their pages are filled. All failures
 * preserve report. Suppressed clusters retain provenance but emit no glyphs. Exact cumulative
 * fragment transforms preserve rounding; additive deltas are never scaled.
 * Exactly one of pagination/flow is required. Flow emits its placed prefix in
 * authored page order, then frame z/ID and column order; composition identities
 * remain source-order identities. Overset emits no geometry. Coordinates already
 * include frame translation. Destroy before the selected placement owner.
 * No callback or lower-result mutation occurs. */
litryn_result litryn_glyph_geometry_build(litryn_allocator, const litryn_glyph_geometry_request *,
                                          litryn_glyph_geometry_report *);
/* Builds the pending pages of a result before `pages` but those `kept` marks (optional,
 * page_count flags), which stay pending (built_pages becomes the larger of the two, at most
 * page_count), as its build would have, taking what it decided to take, and numbers the later
 * built pages' glyphs after them: the request is the build's, its inputs the same ones, its
 * callbacks unread. A failure leaves the result as it was. */
litryn_result litryn_glyph_geometry_complete(const litryn_glyph_geometry_request *,
                                             litryn_glyph_geometry_result *, size_t pages,
                                             const bool *kept);
void litryn_glyph_geometry_destroy(litryn_glyph_geometry_result *);
/* The result's runs (litryn_glyph_geometry_request.runs), held by the result: a later build of the
 * story takes from them; hold them to keep them past the result. */
const litryn_driver_sequence *litryn_glyph_geometry_runs(const litryn_glyph_geometry_result *);
litryn_result litryn_glyph_geometry_get(const litryn_glyph_geometry_result *,
                                        litryn_glyph_geometry_view *);
/* A path frame's line's paragraph box: an outline `in` (MOVE,
 * LINE, CUBIC and CLOSE segments) drawn on the line unbent, bent onto its path as the line's glyphs
 * are (`bend`), appended to `out` (of litryn_path_segment). A point (x, y) stands at P + axes(0,
 * y - anchor): P the path's place at path-start + (x - left) (path-end - (x - left) read backwards,
 * before its start or past its end its first or last chord followed on), axes those the path's
 * effect gives there, `anchor` the line's anchor line; so a cluster's midpoint stands where its
 * glyphs' anchor does. At a vertex between two chords a point stands at the mean, toward negative
 * infinity, of its images by the chord either side (litryn_turn_mean), so the bent outline neither
 * gaps nor overlaps there; a straight segment is cut at every vertex it crosses, the point there
 * on the segment (truncated toward zero) and so placed. A curve's points are each placed: exact
 * while the curve lies along one chord. */
litryn_result litryn_glyph_geometry_path_outline(const litryn_publishing_path *path,
                                                 const litryn_path_chord *chords, size_t count,
                                                 int64_t left, int64_t anchor,
                                                 const litryn_path_segment *in, size_t in_count,
                                                 litryn_vector *out);
#endif
