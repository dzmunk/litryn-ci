#ifndef LITRYN_PARAGRAPH_OPTIMIZER_INTERNAL_H
#define LITRYN_PARAGRAPH_OPTIMIZER_INTERNAL_H
#include "justification_internal.h"
#include "line_compose_internal.h"
#include "litryn/vector.h"
#include "paragraph_optimizer.h"

typedef struct litryn_optimizer_range
{
    size_t start, end;
} litryn_optimizer_range;

/* Optimizer implementations only: shared storage/topology/evaluation/publication.
 * Candidate line/mandatory/authored values are immutable after collection;
 * first_state/state_count are destination search bookkeeping, reset per segment. */
struct litryn_paragraph_optimizer_result
{
    litryn_allocator allocator;
    const litryn_linebreak_result *linebreak;
    const litryn_hyphenation_result *hyphenation;
    litryn_vector paragraphs, lines, plan, fast_lines, expansion_lines, expansion_ranges;
    litryn_line_compose_result *composition;
    litryn_justification_result *justification;
    litryn_font_expansion_result *expansion;
    litryn_tracking_result *tracking;
    litryn_vector tracking_lines;
    litryn_paragraph_balance balance;
    /* With spans: the regions as composition made them, and their bands (view.regions). */
    litryn_vector regions, bands;
    /* With footnotes: each region's area holding note lines (view.areas). */
    litryn_vector areas;
};

typedef struct litryn_optimizer_candidate
{
    litryn_line_plan_line line;
    bool mandatory, terminal, authored;
    /* A break inside inline maths (math_parse.h): TeX's penalty there, squared into its line's
     * demerits; zero for any other break. */
    litryn_u32 penalty;
    size_t first_state, state_count;
    bool preparation_checked;
    litryn_compose_prepared_boundary *prepared;
} litryn_optimizer_candidate;

typedef struct litryn_optimizer_cursor
{
    size_t region;
    litryn_layout_unit used;
    /* Footnotes (litryn_paragraph_flow.note_bodies): the height the region's area takes, its gap
     * included (zero when empty), the next note line to place, and the end of the note lines owed
     * (those of every note whose mark is placed); pending < due is a carry. */
    litryn_layout_unit area;
    size_t pending, due;
    /* Text on both sides of a wrap (STATUS "Text wrap"): an open row, the band [row_top, row_top +
     * row_above + row_below) of the line of its paragraph that opened it in its first stretch,
     * whose stretch row_next (from one) the paragraph's next line may take at its baseline; `used`
     * is the row's bottom. row_next zero: none open (always so between paragraphs). */
    litryn_layout_unit row_top, row_above, row_below;
    size_t row_next;
} litryn_optimizer_cursor;

/* Two cursors place what follows alike. */
static inline bool litryn_optimizer_same_cursor(const litryn_optimizer_cursor *a,
                                                const litryn_optimizer_cursor *b)
{
    return a->region == b->region && a->used == b->used && a->area == b->area &&
           a->pending == b->pending && a->due == b->due && a->row_next == b->row_next &&
           (!a->row_next || (a->row_top == b->row_top && a->row_above == b->row_above &&
                             a->row_below == b->row_below));
}

/* Where a keep group started (litryn_optimizer_build's loop): its first paragraph, the result's
 * line count, the automatic hyphenation candidates collected and the fast selection then, and
 * the cursor. Placing it again rewinds to it. */
typedef struct litryn_optimizer_group
{
    size_t paragraph, line, automatic, selected;
    litryn_optimizer_cursor cursor;
} litryn_optimizer_group;

typedef struct litryn_optimizer_state
{
    size_t predecessor, candidate;
    size_t automatic, discretionaries, lines;
    litryn_u64 score, overflow;
    litryn_paragraph_fitness fitness;
    bool discretionary;
    bool retired; /* Overfull here and on every later break: extend it no further. */
    litryn_compose_prefix *prefix;
    litryn_paragraph_optimizer_line records[2];
    litryn_paragraph_expansion_line expansion_records[2];
    litryn_paragraph_tracking_line tracking_records[2];
    size_t record_count;
    litryn_optimizer_cursor cursor;
    bool fast_records;
    litryn_optimizer_range expansion_range;
    litryn_compose_prepared_boundary *prepared;
    litryn_compose_prepared_use prepared_use;
} litryn_optimizer_state;

typedef struct litryn_optimizer_builder
{
    const litryn_paragraph_optimizer_request *request;
    litryn_paragraph_optimizer_request active_request;
    litryn_paragraph_optimizer_result *result;
    litryn_paragraph_optimizer_report report;
    litryn_linebreak_view breaks;
    litryn_hyphenation_view hyphens;
    litryn_typesetting_view text;
    litryn_line_compose_request composition;
    litryn_compose_evaluator *evaluator;
    litryn_vector candidates, states, reverse, floors;
    litryn_vector floor_reason_store, floor_cause_store;
    litryn_paragraph_keep_reason *floor_reasons; /* NULL without keeps; recorded, not derived. */
    size_t *floor_causes;
    bool interactive;
    litryn_paragraph_interactive_options options;
    litryn_spacing_intrinsic_policy_fn intrinsic;
    void *intrinsic_user;
    struct litryn_optimizer_fast_index *fast;
    litryn_paragraph_reuse *reuse_staging;
    size_t reuse_cost[4];
    /* Of reuse_cost, what the uniform search alone used: a plan reused at another cursor
     * skips that search, replays its breaks through the exact placement and charges it. */
    size_t reuse_search_cost[4];
    /* The entry, plus one, whose plan this paragraph replays at another cursor; zero none. It is
     * one of reuse_replayed_from's entries: the request's store or its partner. */
    size_t reuse_replayed;
    const litryn_paragraph_reuse *reuse_replayed_from;
    /* The final composition's copy map (paragraph to the held composition's, from
     * litryn_optimizer_reuse_composition), kept for the expansion; the build frees it. */
    size_t *kept_map;
    /* The first reuse_front and last reuse_back paragraphs have the signatures of those of the
     * store's last generation's reuse_was (reuse_keep), and so their plan inputs. Regions from
     * reuse_regions_from on equal the last generation's (SIZE_MAX: none known). */
    bool reuse_keep;
    size_t reuse_front, reuse_back, reuse_was, reuse_regions_from;
    size_t paragraph_first_line;
    /* The paragraph's automatic hyphenation candidates, [hyphen_base, + hyphen_count), and
     * whether its candidate lines are collected yet: a kept paragraph's are only when needed
     * (litryn_optimizer_candidates), their charge made where collection would have made it. */
    size_t hyphen_base, hyphen_count, candidates_pending;
    /* A kept paragraph's candidate count, admitted when its plan is taken: reported alike with
     * or without verify, which collects them anyway. */
    size_t candidates_kept;
    bool candidates_ready;
    litryn_layout_unit paragraph_indent;
    /* The paragraph's drop cap (litryn_paragraph_flow.cap_lines): its lines (zero: none), the
     * width it narrows its next lines by, its pitch, where it ends, and where the first break
     * after its word may fall (SIZE_MAX until the search finds it). */
    unsigned cap_lines;
    litryn_layout_unit cap_width, cap_pitch;
    size_t cap_end, cap_bar;
    /* Where the paragraph's first line must end (litryn_paragraph_flow.first_line_ends),
     * SIZE_MAX for anywhere; the narrowest region the caller gave, which a first line's break is
     * chosen at (litryn_paragraph_optimizer_first_lines). */
    size_t first_end;
    litryn_layout_unit narrowest;
    /* A quarter-turned cell's paragraph (litryn_paragraph_flow.cell_measures): its lines end only
     * at its mandatory breaks, every other candidate barred (litryn_optimizer_turn_barred). */
    bool unbroken;
    /* The paragraph's first-line indent (litryn_paragraph_flow.line_indents), signed: its first
     * line, the one from the paragraph's start, takes first_measure, every other line
     * body_measure, both the uniform measure less the paragraph's indents. */
    litryn_layout_unit first_indent, first_measure, body_measure;
    /* The paragraph's lanes (litryn_paragraph_flow.split_lanes; zero: none): then first_measure
     * and body_measure are its lanes' (litryn_paragraph_flow.split_measures). */
    unsigned split_lanes;
    /* With spans (litryn_paragraph_flow.span_columns): the builder's own flow, whose regions,
     * region_starts and balance are the bands made so far and the default continuation past the
     * cursor (result->regions, band_starts, band_balance); the flow's frames as given (`band
     * frames`: first region, columns, extent, page start, balanced), and the given regions. A
     * spanning paragraph's measure is span_measure in every region (zero: none). */
    litryn_paragraph_flow *band_flow;
    litryn_vector band_frames, band_starts, band_balance;
    const litryn_paragraph_region *given_regions;
    litryn_layout_unit span_measure;
    /* The measure the indexed edge facts target: the uniform measure less this
     * paragraph's indent (its first line's for an edge from its start), or the region measure
     * of the edge being evaluated; following_measure, that of a two-line edge's second line. */
    litryn_layout_unit search_measure, following_measure;
    litryn_optimizer_cursor cursor;
    /* Uniform-measure flow: every region (and the virtual suffix) has the same
     * measure, so paragraph-wide breaks do not depend on vertical placement.
     * The fast uniform search selects the breaks; the exact flow search then
     * places exactly that candidate path. forced holds ascending candidate
     * indices; forced_plan the selected lines it must reproduce. */
    bool uniform_flow, forced_capture;
    /* Flow searched through the index with certified vertical metrics: unequal measures, or a
     * story with a drop cap, whose paragraph's lines have their own measures; a uniform story's
     * other paragraphs keep the uniform route. */
    bool indexed_flow;
    /* A flow with a paragraph composed line by line (litryn_optimizer_line_segment), whose
     * candidate lines are measured through the index, certified vertical metrics placing them,
     * in any flow. */
    bool line_flow;
    /* Unequal-measure indexed search: from stable_region on every line, including the
     * virtual suffix, has one measure, so a state's future no longer depends on its
     * line count or cursor. */
    bool has_stable_region;
    size_t stable_region;
    /* A paragraph's window (litryn_optimizer_exact_segment): from its incoming cursor in
     * window_first up to window_limit in window_end, a line's measure is its first region's and
     * it meets no wrap. While its search
     * holds window, states in it merge as in a stable region; window_height is the tallest line
     * evaluated, from which the search proves that its best path is the full search's
     * (window_holds), or is run again without it. */
    bool window;
    size_t window_first, window_end;
    litryn_layout_unit window_limit, window_height;
    /* A paragraph a window cannot hold (litryn_optimizer_exact_segment): `relaxed` merges every
     * state, as a stable region does, for one real complete path; its overflow and score then
     * bound the full search (`bounded`), which admits no state worse than both, since a state's
     * overflow and score only grow along its path. */
    bool relaxed, bounded;
    litryn_u64 bound_overflow, bound_score;
    litryn_vector forced, forced_plan;
    /* Balancing (litryn_optimizer_balance): with flow.balance, each paragraph's incoming cursor
     * as the loop last entered it, and the caller's floors. During a trial the balanced frame's
     * regions [limit_first, limit_end) hold limit_extent, and limit_next is the least extent
     * above it at which a test of theirs that failed would pass (INT64_MAX: none). */
    litryn_vector entries;
    const size_t *caller_floors;
    bool limited;
    /* The cursor's region was filled by cut spacing (litryn_optimizer_flow_spacing), so its use
     * follows the trial extent until the cut stops. */
    bool limit_cut;
    size_t limit_first, limit_end;
    litryn_layout_unit limit_extent, limit_next;
    /* The table row being placed (litryn_paragraph_flow.cells): its top, the furthest its cells
     * have reached, and whether a row of the table being placed reaches past its region's end.
     * The table being placed: the keep group holding its first paragraph and that paragraph, the
     * top of its header or footer rows being placed, its header rows' extent once known (zero
     * none), what its body rows hold back for its footer rows, and whether it continued in
     * another region; the row's first paragraph and first line; table_redo asks for the keep
     * group table_again to be placed again (the table's, holding back table_reserve, or a row's,
     * from its floor). */
    litryn_optimizer_cursor row_top, row_bottom, table_rows_top;
    litryn_optimizer_group table_group, table_again;
    size_t table_first, row_first, row_line;
    /* A quarter-turned cell (litryn_paragraph_flow.cell_measures) being set: its lines stack in
     * the virtual overset suffix from its row's top (turn_top), then stand in the row's region,
     * turn_line its first line; turn_inset is its top inset, its first paragraph's space before. */
    bool turning;
    litryn_optimizer_cursor turn_top;
    size_t turn_line;
    litryn_layout_unit turn_inset;
    litryn_layout_unit table_header, table_reserve;
    bool table_overflow, table_continued, table_redo;
    /* Footnotes (litryn_paragraph_flow.note_bodies): the first paragraph of the notes' bodies (the
     * paragraph count without notes), and the cursor the text's last line left, which their
     * carries go on from. */
    size_t notes_from;
    litryn_optimizer_cursor text_end;
    /* The bodies' lines' heights, in order, and each note's first line among them (note_count + 1
     * entries), known after their phase. */
    litryn_vector note_heights, note_first;
    /* Cells spanning rows (litryn_paragraph_flow.row_spans) whose last row is still to close:
     * each one's end and the rows it still spans, its own row's close counted. */
    litryn_optimizer_cursor span_ends[64];
    unsigned char span_rows[64];
    size_t spans;
    /* While the footnotes' bodies are composed alone, the store this generation saves to; its
     * own is a scratch one (litryn_optimizer_reuse_bodies). */
    struct litryn_paragraph_reuse *reuse_bodies;
    /* With footnotes, the first line of the rows whose notes are placed together when the last
     * spanning cell among them closes (SIZE_MAX: none open). */
    size_t note_rows;
} litryn_optimizer_builder;

typedef struct litryn_optimizer_evaluated
{
    litryn_compose_evaluation composed;
    litryn_justification_line facts[2];
    litryn_paragraph_expansion_line expansion[2];
    litryn_paragraph_tracking_line tracking[2];
    litryn_line_compose_line lines[2];
    size_t count;
    litryn_optimizer_cursor cursor;
    litryn_paragraph_flow_line flow[2];
    bool usable;
    litryn_optimizer_range expansion_range;
    bool fast, compact_prefix;
    litryn_compose_prepared_boundary *prepared;
    litryn_compose_prepared_use prepared_use;
    litryn_paragraph_vertical certified_vertical; /* Valid on a fast single line. */
    /* A single line kept past its composition (flow_evaluate's inline_kept): its composed view is
     * gone, and certified_vertical holds the ordinary vertical callback's value for it. */
    bool vertical_kept;
} litryn_optimizer_evaluated;

typedef litryn_result (*litryn_optimizer_segment_fn)(litryn_optimizer_builder *, size_t, size_t,
                                                     size_t, litryn_optimizer_state *,
                                                     litryn_paragraph_optimizer_paragraph *);
litryn_result litryn_optimizer_build_common(litryn_allocator,
                                            const litryn_paragraph_optimizer_request *,
                                            const litryn_paragraph_interactive_options *, bool,
                                            litryn_optimizer_segment_fn,
                                            litryn_paragraph_optimizer_report *,
                                            size_t *first_lines, litryn_layout_unit *unbroken);
bool litryn_optimizer_cap_barred(litryn_optimizer_builder *, const litryn_optimizer_candidate *,
                                 size_t first, size_t last);
/* An edge from the paragraph's start to a candidate other than its first line's end
 * (litryn_paragraph_flow.first_line_ends). */
bool litryn_optimizer_first_barred(const litryn_optimizer_builder *,
                                   const litryn_optimizer_candidate *, bool from_start);
/* A candidate a quarter-turned cell's paragraph bars: any but a mandatory one (unbroken). */
bool litryn_optimizer_turn_barred(const litryn_optimizer_builder *,
                                  const litryn_optimizer_candidate *);
litryn_result litryn_optimizer_exact_segment(litryn_optimizer_builder *, size_t, size_t, size_t,
                                             litryn_optimizer_state *,
                                             litryn_paragraph_optimizer_paragraph *);
litryn_result litryn_optimizer_line_segment(litryn_optimizer_builder *, size_t, size_t, size_t,
                                            litryn_optimizer_state *,
                                            litryn_paragraph_optimizer_paragraph *);
void litryn_optimizer_clear_states(litryn_optimizer_builder *);
litryn_result litryn_optimizer_charge(litryn_optimizer_builder *, litryn_paragraph_work_kind);
/* Paragraph pi's candidate lines, collected if they are not yet (already charged then). */
litryn_result litryn_optimizer_candidates(litryn_optimizer_builder *, size_t pi);
/* Whether paragraph pi is one the shaping kept, whose plan inputs and candidates are its last. */
bool litryn_optimizer_reuse_kept(const litryn_optimizer_builder *, size_t pi);
litryn_result litryn_optimizer_charge_many(litryn_optimizer_builder *, litryn_paragraph_work_kind,
                                           size_t count);
/* Count of retained prepared selections, and rewind to an earlier count. */
size_t litryn_optimizer_fast_selected(const litryn_optimizer_builder *);
void litryn_optimizer_fast_rewind(litryn_optimizer_builder *, size_t);
/* Whether a cursor stands in the builder's window (builder.window). */
bool litryn_optimizer_windowed(const litryn_optimizer_builder *, const litryn_optimizer_cursor *);
/* Whether input paragraph pi is composed line by line (litryn_paragraph_flow.line_oriented). */
bool litryn_optimizer_line_oriented(const litryn_optimizer_builder *, size_t pi);
litryn_result litryn_optimizer_admit(litryn_optimizer_builder *, litryn_optimizer_candidate *,
                                     const litryn_optimizer_state *);
/* Put one finished destination's states in value order; see "Dynamic program". */
void litryn_optimizer_order_states(litryn_optimizer_builder *, litryn_optimizer_candidate *);
litryn_result litryn_optimizer_evaluate(litryn_optimizer_builder *,
                                        const litryn_optimizer_candidate *, size_t,
                                        const litryn_compose_prefix *, size_t line_ordinal,
                                        litryn_optimizer_evaluated *);
litryn_result litryn_optimizer_evaluate_measure(litryn_optimizer_builder *,
                                                const litryn_optimizer_candidate *, size_t,
                                                const litryn_compose_prefix *, litryn_layout_unit,
                                                litryn_layout_unit, litryn_optimizer_evaluated *);
litryn_result litryn_optimizer_flow_spacing(litryn_optimizer_builder *, litryn_layout_unit);
litryn_result litryn_optimizer_flow_before(litryn_optimizer_builder *, size_t);
/* Past a full region to the next one's top. */
void litryn_optimizer_skip_full(litryn_optimizer_builder *, litryn_optimizer_cursor *);
/* Whether `height` more fits in a region from `used`; always in the virtual overset suffix. */
bool litryn_optimizer_fits(litryn_optimizer_builder *, size_t region, litryn_layout_unit used,
                           litryn_layout_unit height);
/* The first keep rule paragraphs [first, last] break as placed, and the paragraph breaking it. */
litryn_paragraph_keep_reason litryn_optimizer_keep_violation(litryn_optimizer_builder *,
                                                             size_t first, size_t last,
                                                             size_t *cause);
/* Sets a split paragraph's lines [first, end) in its lanes from the cursor, which then stands
 * below them (litryn_paragraph_flow.split_lanes); every fit is tested as litryn_optimizer_fits. */
litryn_result litryn_optimizer_place_lanes(litryn_optimizer_builder *, unsigned lanes, size_t first,
                                           size_t end);
/* Footnotes (litryn_paragraph_flow.note_bodies, paragraph_notes.c). The room a line has in the
 * cursor's region below what it holds and above its area; a line's notes, as [first, end) and
 * what it adds to the area; whether the line waits for an unfinished carry; placing them after
 * the line; the next region, its carried note lines placed first; and, after the paragraph loop,
 * the note lines' places, recomputed from the placed lines by the same rules. */
litryn_result litryn_optimizer_notes_begin(litryn_optimizer_builder *);
litryn_layout_unit litryn_optimizer_room(const litryn_optimizer_builder *,
                                         const litryn_optimizer_cursor *);
bool litryn_optimizer_note_demand(const litryn_optimizer_builder *, const litryn_optimizer_cursor *,
                                  size_t start, size_t end, size_t *first, size_t *last,
                                  litryn_layout_unit *demand);
void litryn_optimizer_note_place(litryn_optimizer_builder *, litryn_optimizer_cursor *,
                                 size_t first, size_t last, litryn_layout_unit demand);
/* The most any region's area holds, its gap included, while lines from `c` up to the logical
 * byte `end` are placed: the lines owed at c and those of every note marked before `end`, with
 * the gap (zero without footnotes, INT64_MAX past the unit's range); c's own region's area may
 * hold c->area more. */
litryn_layout_unit litryn_optimizer_note_bound(const litryn_optimizer_builder *,
                                               const litryn_optimizer_cursor *, size_t end);
void litryn_optimizer_next_region(litryn_optimizer_builder *, litryn_optimizer_cursor *);
litryn_result litryn_optimizer_notes_finish(litryn_optimizer_builder *);
/* Objects at their column's top or bottom (litryn_paragraph_flow.anchors, paragraph_anchors.c):
 * after the paragraph loop, each region's blocks moved to its top or foot and its other lines past
 * them. */
litryn_result litryn_optimizer_anchors_finish(litryn_optimizer_builder *);
/* Whether a wrap's block, or a shaped region's outline, meets the band [top, top + height) of
 * `region` (litryn_paragraph_flow.wraps, .shaped): a line there is set to its stretch. */
bool litryn_optimizer_meets_wrap(const litryn_optimizer_builder *, size_t region,
                                 litryn_layout_unit top, litryn_layout_unit height);
/* The footnotes' bodies composed alone (begin) take and give plans through a scratch store whose
 * entries start at their first paragraph, discarded at the end: an unchanged body is found by
 * its key as in the text's phase. */
litryn_result litryn_optimizer_reuse_bodies(litryn_optimizer_builder *, bool begin);
/* The end of the text lines placed as one from `line` (of `lines`) for their notes: a table row's
 * cells, or a split paragraph's part in one region; else line + 1. */
size_t litryn_optimizer_note_unit(const litryn_optimizer_builder *, size_t line, size_t lines);
/* A band of regions [first, end) closing unbalanced over footnotes: *height raised to each
 * region's text and footnote area, as the text placed so far gives them. */
litryn_result litryn_optimizer_notes_band_height(litryn_optimizer_builder *, size_t first,
                                                 size_t end, litryn_layout_unit *height);
/* After the bodies' phase: their lines' heights, as composed. */
litryn_result litryn_optimizer_notes_heights(litryn_optimizer_builder *);
/* The extent of a region (a balancing trial's for a balanced one). */
litryn_layout_unit litryn_optimizer_region_extent(const litryn_optimizer_builder *, size_t region);
/* Spans (litryn_paragraph_flow.span_columns): makes the first bands, when the flow has spans. */
litryn_result litryn_optimizer_bands_begin(litryn_optimizer_builder *);
/* Before paragraph pi: closes the band holding the cursor when pi is of another span class, and
 * opens the next band for it; *changed when it did. */
litryn_result litryn_optimizer_band_change(litryn_optimizer_builder *, size_t pi, bool *changed);
/* Whether paragraphs pi and pi + 1 are of one span class: a keep group never crosses a change. */
bool litryn_optimizer_same_band(const litryn_optimizer_builder *, size_t pi);
/* Whether a region's top is no column, frame or page top: a span band below another band. */
bool litryn_optimizer_inner_top(const litryn_optimizer_builder *, size_t region);
/* A region's top below its frame's columns' top: a span band's top within its frame, else 0. */
litryn_layout_unit litryn_optimizer_region_origin(const litryn_optimizer_builder *, size_t region);
/* Where line `line` of paragraph `paragraph`, its baseline `above` below its top, stands in a
 * region from `used`: on the baseline grid when it is aligned (litryn_paragraph_flow.grid_align),
 * else at `used`. Never above `used` by more than LITRYN_LAYOUT_GRID_TOLERANCE. */
litryn_result litryn_optimizer_grid_top(const litryn_optimizer_builder *, size_t paragraph,
                                        size_t line, size_t region, litryn_layout_unit used,
                                        litryn_layout_unit above, litryn_layout_unit *top);
/* Balances the band of regions [first, end) holding the cursor, as litryn_optimizer_balance
 * balances a frame; *extent its height then, or zero when it does not balance. */
litryn_result litryn_optimizer_balance_band(litryn_optimizer_builder *, size_t first, size_t end,
                                            litryn_layout_unit *extent);
/* After the paragraph loop: balances the frame holding the last line (litryn_paragraph_flow
 * .balance), or leaves every line where it is. */
litryn_result litryn_optimizer_balance(litryn_optimizer_builder *);
/* Tables (litryn_paragraph_flow.cells): before paragraph pi is placed or its plan looked up, in
 * the keep group given, and once it is complete. Either may set the outcome TABLE_ROWS, and the
 * second table_redo. */
litryn_result litryn_optimizer_table_open(litryn_optimizer_builder *, size_t pi,
                                          const litryn_optimizer_group *);
litryn_result litryn_optimizer_table_close(litryn_optimizer_builder *, size_t pi,
                                           const litryn_optimizer_group *);
litryn_result litryn_optimizer_finish_segment(litryn_optimizer_builder *, size_t,
                                              litryn_optimizer_state *);
/* Every line of this paragraph has one height, so its text cannot change where it goes. */
bool litryn_optimizer_fast_uniform_vertical(const litryn_optimizer_builder *, size_t paragraph);
/* Whether lengthening a line past a break only widens it: false where some text asks for negative
 * fixed letter spacing (LANGUAGE_12 §6), which the line's last letter gives back as it grows. */
bool litryn_optimizer_fast_widening(const litryn_optimizer_builder *);
litryn_result litryn_optimizer_fast_create(litryn_optimizer_builder *);
/* Writes one paragraph's index entries, once, before it first searches. */
litryn_result litryn_optimizer_fast_paragraph(litryn_optimizer_builder *, size_t paragraph);
/* Read-only indexed query: no allocator, callback, composition or bidi work. */
litryn_result litryn_optimizer_fast_facts(litryn_optimizer_builder *,
                                          const litryn_optimizer_candidate *, size_t,
                                          const litryn_compose_prefix *,
                                          litryn_optimizer_evaluated *);
/* Read-only after boundary preparation: optional RIGHT + middle + optional LEFT. */
litryn_result litryn_optimizer_prefix_facts(litryn_optimizer_builder *,
                                            litryn_optimizer_candidate *, size_t, size_t,
                                            litryn_compose_prefix *, litryn_optimizer_evaluated *);
/* Indexed facts for one edge at b->search_measure; out->fast false asks for exact. */
litryn_result litryn_optimizer_fast_edge(litryn_optimizer_builder *, litryn_optimizer_candidate *,
                                         size_t start, size_t segment_start,
                                         litryn_compose_prefix *, litryn_optimizer_evaluated *);
/* The exact vertical of a fast single line from certificates; false when withheld. */
litryn_result litryn_optimizer_certified_vertical(litryn_optimizer_builder *,
                                                  const litryn_optimizer_candidate *, size_t start,
                                                  const litryn_compose_prefix *,
                                                  litryn_optimizer_evaluated *, bool *);
bool litryn_optimizer_same_evaluation_prefix(const litryn_compose_prefix *,
                                             const litryn_compose_prefix *, bool compact);
void litryn_optimizer_fast_destroy(litryn_optimizer_builder *);
litryn_result litryn_optimizer_fast_verify(litryn_optimizer_builder *,
                                           const litryn_justification_view *);
litryn_result litryn_optimizer_fast_select(litryn_optimizer_builder *,
                                           const litryn_optimizer_state *);
litryn_result litryn_optimizer_prepared_verify(litryn_optimizer_builder *);
litryn_result litryn_optimizer_expansion_verify(litryn_optimizer_builder *,
                                                const litryn_font_expansion_view *);
litryn_result litryn_optimizer_tracking_prepare(litryn_optimizer_builder *,
                                                litryn_compose_prepared_boundary *);
litryn_result litryn_optimizer_tracking_verify(litryn_optimizer_builder *,
                                               const litryn_tracking_view *);
litryn_result litryn_optimizer_reuse_begin(litryn_optimizer_builder *);
/* A hit restores the paragraph complete, or, for a plan reused at another cursor under
 * uniform flow, leaves *replay set with forced and forced_plan holding its breaks. */
litryn_result litryn_optimizer_reuse_load(litryn_optimizer_builder *, size_t, bool *, bool *);
/* Under uniform flow the paragraph's breaks do not depend on its cursor (see uniform_flow). */
bool litryn_optimizer_position_free(const litryn_optimizer_builder *, size_t);
litryn_result litryn_optimizer_reuse_save(litryn_optimizer_builder *, size_t,
                                          const litryn_paragraph_optimizer_paragraph *);
litryn_u64 litryn_optimizer_reuse_identity(const litryn_optimizer_builder *, size_t paragraph);
/* The story's retained composition (this store's or its partner's) and, for each input paragraph,
 * its paragraph with the same plan identity or SIZE_MAX; *map (paragraph_count entries, the
 * result's allocator) is the caller's to free when set. None retained: out->previous NULL. */
/* What the composition is allocated with: the store's allocator when a store may retain it, since
 * it then outlives the render (and whatever owns the render's allocator); else the result's. */
litryn_allocator litryn_optimizer_reuse_allocator(const litryn_optimizer_builder *);
/* A stamp for the composition this build makes (litryn_line_compose_request.stamp), or zero. */
litryn_u64 litryn_optimizer_reuse_stamp(litryn_optimizer_builder *);
litryn_result litryn_optimizer_reuse_composition(litryn_optimizer_builder *,
                                                 litryn_line_compose_reuse *out, size_t **map);
/* The held justification's segments for the paragraphs `map` (from reuse_composition) copies,
 * borrowed until the store's next generation; none: out->map NULL. */
void litryn_optimizer_reuse_justification(const litryn_optimizer_builder *, const size_t *map,
                                          litryn_justification_reuse *out);
/* The held expansion's segments for the paragraphs whose justification segment the new
 * justification keeps, borrowed as the justification's; none: out->map NULL. */
void litryn_optimizer_reuse_expansion(const litryn_optimizer_builder *, const size_t *map,
                                      litryn_font_expansion_reuse *out);
/* The final justification's request of this search (composition as given). */
litryn_justification_request litryn_optimizer_spacing_request(const litryn_optimizer_builder *,
                                                              const litryn_line_compose_result *);
void litryn_optimizer_reuse_rewind(litryn_optimizer_builder *, size_t paragraph);
void litryn_optimizer_reuse_verified(litryn_optimizer_builder *, size_t);
/* A complete staged generation keeps what it holds, not its doubled growth. Before adoption, so
 * its failure fails the build and adopts nothing. */
litryn_result litryn_optimizer_reuse_seal(litryn_optimizer_builder *);
void litryn_optimizer_reuse_finish(litryn_optimizer_builder *, bool);
#endif
