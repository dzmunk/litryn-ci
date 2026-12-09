#ifndef LITRYN_TEXT_LAYOUT_H
#define LITRYN_TEXT_LAYOUT_H
#include "composition_diagnostics.h"
#include "document_config.h"
#include "text_display.h"

/* Complete physical-line route. NULL composition (no composition record) uses
 * fit-first paragraph-wide optimized, start-aligned breaking in optimizer builds
 * and the line composer otherwise; score-only/v2 records add justify, audited
 * automatic hyphenation, Latin expansion/tracking and optical fitting. Missing
 * requested engines publish POLICY/unavailable, never a silent fallback.
 * Explicit metrics/strut/spacing and copied resolved values; no source or VM. */
typedef struct litryn_paragraph_work_budget litryn_paragraph_work_budget;
typedef struct litryn_paragraph_reuse litryn_paragraph_reuse;

#ifdef LITRYN_TEXT_OPTIMIZER
/* Session lifecycle facade; no optimizer/lower owner leaks into the host. */
litryn_result litryn_text_layout_reuse_create(litryn_allocator, litryn_paragraph_reuse **);
void litryn_text_layout_reuse_destroy(litryn_paragraph_reuse *);
/* litryn_paragraph_reuse_identities. */
void litryn_text_layout_reuse_identities(litryn_paragraph_reuse *, litryn_u64 base, litryn_u64 end);
/* See litryn_paragraph_reuse_partner. */
void litryn_text_layout_reuse_partner(litryn_paragraph_reuse *, litryn_paragraph_reuse *);
/* Evaluation limits, not a layout/scoring fallback. Caller may supply tighter bounds. */
/* Cumulative over a publication, and in proportion to what it has to compose. */
void litryn_text_layout_search_budget_init(litryn_paragraph_work_budget *, size_t source_bytes);
#endif

typedef enum litryn_text_layout_phase
{
    LITRYN_TEXT_LAYOUT_ADMISSION,
    LITRYN_TEXT_LAYOUT_SHAPE,
    LITRYN_TEXT_LAYOUT_BREAK,
    LITRYN_TEXT_LAYOUT_COMPOSE,
    LITRYN_TEXT_LAYOUT_GEOMETRY,
    LITRYN_TEXT_LAYOUT_CAPTURE,
    LITRYN_TEXT_LAYOUT_READY,
    LITRYN_TEXT_LAYOUT_POLICY,
    LITRYN_TEXT_LAYOUT_HYPHENATION
} litryn_text_layout_phase;

/* Explicit cold frame-story producer input. Spacing is resolved authored data,
 * independent of the eventual line count; NULL/count zero means zero spacing.
 * No source association or editing permission is inferred by this layout service. */
/* What the composer recorded for one input paragraph, retained for explicit
 * explanation queries: the floor it started from and why that floor rose. */
typedef struct litryn_text_layout_placement
{
    size_t floor, cause;
    unsigned reason; /* Zero when nothing moved it; 1 keep-with-next, 2 orphans, 3 widows. */
} litryn_text_layout_placement;

typedef struct litryn_text_layout_frames
{
    const litryn_publishing *publishing;
    size_t story;
    const litryn_block_layout_spacing *spacing;
    size_t spacing_count;
    /* Optional with spacing, one per paragraph: the part of its before-space a region's top keeps
     * (litryn_paragraph_flow.kept_before), its paragraph box's top inset. NULL: none. */
    const litryn_layout_unit *kept_before;
    /* The story opens a page of its own, a paginate's text (litryn_paragraph_flow.opens_page). */
    bool opens_page;
    /* Optional resolved paragraph policies; NULL/count zero uses the story
     * default. Supplied count must match the materialized paragraph inventory. */
    const bool *line_oriented;
    size_t composer_count;
    /* Optional per-input-paragraph transition: 0 continue, 1 next column,
     * 2 next frame, 3 next page, 4 next left page, 5 next right page in thread
     * order (LANGUAGE_12 §7). NULL/count zero continues.
     * A transition precedes before-spacing and always leaves a finite column;
     * it cannot restart an already overset suffix. */
    const unsigned char *break_before;
    size_t break_count;
    const litryn_publishing_flow_keep *keeps;
    size_t keep_count;
    /* Optional per-input-paragraph start indent, narrowing that paragraph's measure.
     * An indented paragraph must select the line composer: the paragraph-wide
     * uniform search assumes one measure. hanging_ends is nonzero for a list marker,
     * which takes no block extent and ends at that inline position on the baseline
     * of the following paragraph's first line. Both NULL/count zero mean none. */
    const litryn_layout_unit *indents, *hanging_ends;
    size_t indent_count;
    /* Optional with indents, two per input paragraph: its paragraph box's left and right insets
     * (LANGUAGE_12 §6), which its indent already holds with the start indent. The left one moves
     * its lines' start, whatever their direction; the right one only narrows. NULL: none. */
    const litryn_layout_unit *insets;
    /* Optional with indents, two per input paragraph (LANGUAGE_12 §4): its first line's indent,
     * signed, narrowing (or widening) that line alone and moving its start, never before the
     * start edge (indent plus it at least zero), and its end indent, which its indent already
     * holds and which moves a right-to-left paragraph's lines. A marker and a drop cap's
     * paragraph take no first indent. NULL: none. */
    const litryn_layout_unit *line_indents;
    /* Optional, split_count the input paragraphs: each one's lanes (`split`, LANGUAGE_12 §4;
     * zero: none, else 2 to 16) and their gutter, resolved. A split paragraph's thread has columns
     * of one width, wide enough for its lanes, and it has no drop cap and is no list's marker or
     * item and no table cell's paragraph: otherwise the layout is refused there
     * (litryn_text_layout_report.refusal). */
    const unsigned char *split_lanes;
    const litryn_layout_unit *split_gutters;
    size_t split_count;
    /* Optional with keeps, one per input paragraph: its place in a table (LANGUAGE_12 §8), the
     * LITRYN_FLOW_* bits of litryn_paragraph_flow.cells, and on a row's closing paragraph its
     * least height. A cell's measure and start are its paragraphs' indents and insets. NULL:
     * none. */
    const unsigned char *cells;
    const litryn_layout_unit *row_heights;
    /* Optional with cells, one per input paragraph: its row's part of its table, header or
     * footer rows repeated after every break (litryn_paragraph_flow.row_roles). NULL: none. */
    const unsigned char *row_roles;
    /* Optional with cells, one per input paragraph: the rows its cell spans when more than one
     * (`row-span`; zero: one), its own row first (litryn_paragraph_flow.row_spans). NULL: none. */
    const unsigned char *row_spans;
    /* Optional with cells, both or none, one and two per input paragraph: its cell's turn
     * (`rotation`, LANGUAGE_12 §8), quarter turns counter-clockwise, zero for none, and the start
     * and end of the cell's content from its column's left (inside the cell's insets). A turned
     * cell's lines are composed and placed unturned; their glyphs then stand turned about the
     * cell's lines' own block, which keeps its place (litryn_glyph_geometry_request.cell_turns).
     * A quarter-turned cell's measure is learnt from its own text: the widest of its lines set
     * unbroken (litryn_paragraph_flow.cell_measures). NULL: none. */
    const unsigned char *cell_turns;
    const litryn_layout_unit *cell_edges;
    /* Optional, span_count the input paragraphs: the columns each one spans (`span`, LANGUAGE_12
     * §4; zero: none, else 2 to 16, LITRYN_PUBLISHING_SPAN_ALL every column of its frame). A
     * spanning paragraph's thread has frames of as many columns of one width, a gutter apart, and
     * it is not split and is no list's marker or item: otherwise the layout is refused there. In
     * one-column frames a span is its column. */
    const unsigned char *span_columns;
    size_t span_count;
    /* Optional, grid_count the input paragraphs: whether each one stands on the document's
     * baseline grid (`baseline-grid-align`, LANGUAGE_12 §4; the grid is the publishing model's).
     * Without a grid, or without frames, nothing is aligned. */
    const bool *grid_align;
    size_t grid_count;
    /* Optional, anchor_count the input paragraphs: 1 for a paragraph of an object at its column's
     * top, 2 at its bottom (`anchor: top`, `bottom`, LANGUAGE_12 §5), zero otherwise
     * (litryn_paragraph_flow.anchors). Such an object in text with footnotes, a table with header
     * or footer rows, split or spanning paragraphs or the baseline grid, or in frames whose
     * columns balance, is refused there (LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW). NULL: none. */
    const unsigned char *anchors;
    size_t anchor_count;
} litryn_text_layout_frames;

/* Why a split or spanning paragraph (`split`, `span`, LANGUAGE_12 §4) was refused, at its logical
 * start. */
typedef enum litryn_text_layout_refusal
{
    LITRYN_TEXT_LAYOUT_REFUSAL_NONE = 0,
    /* Its thread's columns differ in width, or are too narrow for its lanes and gutters, or it is
     * not set in frames. */
    LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS,
    /* It has a drop cap, or it is a list's marker or item, or a table's cell's paragraph. */
    LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH,
    /* A span in a thread whose frames differ in columns, column width or gutter, or outside
     * frames. */
    LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS,
    /* A span that is split or has a drop cap, or a list's marker or item (also in a spanning
     * table's cell). */
    LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH,
    /* A table's header rows taller than a column at whose top they stand, or its header and
     * footer rows leaving no room in a column it continues in, at its first row
     * (LITRYN_PARAGRAPH_OPTIMIZER_TABLE_ROWS). */
    LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS,
    /* A footnote in text set in no thread of frames, a body with a drop cap, a break, a table,
     * lanes or a span, or marks and bodies that do not pair. */
    LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW,
    /* Text a paginate's growth could not place: a pass with more pages placed no more lines (a
     * keep group or a footnote's first line that no fresh column top holds), at the paragraph
     * holding its first unplaced line (litryn_text_layout_request.refuse_overset). */
    LITRYN_TEXT_LAYOUT_REFUSAL_UNPLACED,
    /* An object at its column's top or bottom (litryn_text_layout_frames.anchors) in text with
     * footnotes, a table with header or footer rows, split or spanning paragraphs or the baseline
     * grid, or in frames whose columns balance, at its first paragraph. */
    LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW,
    /* Text receiving a text wrap (litryn_publishing_wraps) with a table, split or spanning
     * paragraphs or the baseline grid, at the first such paragraph; in a shaped or path frame also
     * with a list, balanced columns, a drop cap or a first line's style, or footnotes, at the
     * first mark (STATUS "Text wrap"). */
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW,
    /* A turned table cell (`rotation`, litryn_text_layout_frames.cell_turns) holding a list, whose
     * hanging marker its lines do not place, at the item; a quarter-turned one (cell_measures) with
     * a footnote's mark, in a spanning table or beside an object at a column's top or bottom, at
     * its paragraph; and, from presentation, one whose lines do not fit across it, at its text. */
    LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN,
    /* A text wrap reaching below the top of a footnote area (its gap included) in its column, which
     * takes no wrap, at the text of the area's first note line (STATUS "Text wrap"). */
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES,
    /* An object at its column's top or bottom moving a line, its own or another, that a text wrap
     * meets where the line was set or where it moves to, at the object (STATUS "Text wrap"). */
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR,
    /* Text receiving a text wrap, in no shaped or path frame (those keep REFUSAL_WRAP_FLOW), with
     * a list, at its first item's text; a drop cap or a first line's style, at the first such
     * paragraph; or in frames whose columns balance, at its first paragraph (STATUS "Text
     * wrap", W5c). */
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST,
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP,
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE,
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE,
    /* A frame whose `vertical-align` is not top holding, in a column, what moving its lines
     * would take off what set them: a text wrap reaching the column, a line on the baseline grid,
     * an object at a column's top or bottom or a spanning paragraph's line; justify also a
     * table's, a split paragraph's or a drop cap's (STATUS "Frame alignment and growth"), at the
     * frame (litryn_text_layout_report.refused_frame). */
    LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN,
    /* A frame's `first-baseline` other than ascent in text a wrap reaches or holding a shaped
     * frame, or with an object at a column's top or bottom, at the story's first frame with one
     * (refused_frame). */
    LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE,
    /* An auto-size frame's measured box reached by a text wrap, or holding an object at its
     * column's bottom (`grow`, STATUS "Frame alignment and growth"), at the frame
     * (refused_frame). */
    LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW
} litryn_text_layout_refusal;

typedef struct litryn_text_layout_request
{
    const litryn_text_itemization *items;
    /* Only immutable native font/backend resources + pure built-in prose policy.
     * Caller owns the cache; arbitrary/effectful callbacks must leave this NULL. */
    litryn_paragraph_reuse *reuse;
    litryn_typesetting_resolve_font_fn resolve_font;
    void *font_user;
    litryn_typesetting_shape_fn shape;
    void *shape_user;
    litryn_line_geometry_font_metrics_fn metrics;
    void *metrics_user;
    litryn_line_geometry_strut_fn strut;
    void *strut_user;
    /* Optional: each face's metrics, which size drop caps (LANGUAGE_12 §4); without them, a cap
     * height of 0.7 em and lines as high as the strut. Drop caps are set only in frames;
     * elsewhere they are refused where they stand. */
    litryn_typesetting_face_metrics_fn face_metrics;
    void *face_metrics_user;
    litryn_typesetting_script_glyphs_fn script_glyphs; /* Optional: prose scripts' glyphs. */
    void *script_glyphs_user;
    /* Optional: maths' face (litryn_typesetting_request.math_face and math_family). */
    litryn_typesetting_math_face_fn math_face;
    void *math_face_user;
    const char *math_family;
    size_t math_family_length;
    litryn_block_layout_spacing_fn spacing;
    void *spacing_user;
    litryn_font_resources *resources;
    litryn_u64 publication, resource_namespace;
    litryn_layout_unit measure, page_extent;
    litryn_text_display_limits limits;
    const litryn_page_box
        *page; /* Optional fixed paper/body geometry; overrides fallback capacities. */
    const litryn_composition_spec *composition; /* Borrowed for this call; NULL is legacy. */
    /* Optional initialized vector of litryn_text_layout_placement, one per input
     * paragraph of a frame layout; unchanged when no paragraph plan exists. */
    litryn_vector *placements;
    litryn_paragraph_work_budget
        *search_budget;    /* Optional cumulative allowance; default bounded. */
    bool reference_search; /* Oracle control only: complete traversal, same selected lines. */
    /* With frames: overset text is refused (UNPLACED), at the paragraph holding its first
     * unplaced line, instead of laid out overset; a paginate's growth asks it of a pass that
     * placed no more lines. */
    bool refuse_overset;
    /* Oracle control: what reuse kept is computed again cold and compared (the shaping a plan
     * store retains: a difference refuses the layout). */
    bool verify_reuse;
    /* Optional synchronous observational notification; cannot mutate/reenter
     * layout. No pointer retained. The core reads no clock or platform state. */
    void (*observe_phase)(void *, litryn_text_layout_phase);
    void *observe_user;
    void (*observe_optimizer)(void *, unsigned, size_t);
    void *observe_optimizer_user;
    /* Optimized policy only, no uniform page/extent or geometry-dependent
     * spacing callback. Exact plan reuse includes finite flow state and
     * resolved strut/spacing dependencies. */
    const litryn_text_layout_frames *frames;
    /* Optional, borrowed for the call: this story's last display, whose pages the new one's are
     * matched to (litryn_text_display_view.matches). Matching needs plan reuse. */
    const litryn_text_display *previous;
    /* Allocates the display's page chunks, which the next display may share: it must outlive
     * every display referencing them. Zero: the layout's allocator, and nothing is shared. */
    litryn_allocator records;
} litryn_text_layout_request;

typedef struct litryn_text_layout_report
{
    litryn_text_display *display;
    litryn_text_layout_phase phase;
    size_t unsupported_item, logical_start, logical_length;
    litryn_typesetting_report shaping;
    litryn_line_compose_report composition;
    size_t selected_lines, adjusted_spaces;
    size_t line_usage_count, provider_calls, total_shaper_calls;
    litryn_composition_line_usage line_usage[LITRYN_COMPOSITION_DIAGNOSTIC_LINES];
    size_t expanded_fragments, tracked_pairs, optical_edges, overfull_lines;
    size_t automatic_candidates, automatic_breaks, unavailable_language_spans;
    size_t optimizer_states, optimizer_edges, optimizer_certified, optimizer_exact;
    size_t search_details[22];
    size_t reuse_hits, reuse_misses, reuse_key_bytes, reuse_compare_bytes, reuse_probes,
        reuse_admitted[4];
    size_t reuse_partner_hits; /* Of reuse_hits, those found in the store's partner. */
    size_t reuse_kept; /* Of reuse_hits, taken at their places unkeyed (equal signatures). */
    /* Paragraphs whose first line's break was chosen this layout (LANGUAGE_12 §4), each shaped
     * as a probe first and then again; an unchanged one keeps its break and takes none. */
    size_t first_line_probes;
    size_t kept_spacing_lines;   /* Justified lines kept from the last search's segments. */
    size_t kept_expansion_lines; /* Expanded lines kept from the last search's segments. */
    size_t copied_paragraphs;    /* Final compositions copied from the story's retained one. */
    litryn_u64 total_overflow;
    bool optimized;
    bool line_oriented; /* Explicit authored story policy, not a typing fallback. */
    size_t search_used[4];
    unsigned search_exhausted; /* 0 none; 1 candidates, 2 states, 3 edges, 4 materializations. */
    bool configured, justified, unavailable_policy;
    bool overset;
    size_t placed_lines;
    size_t last_frame;    /* Graph frame of the last placed line; SIZE_MAX without frames/lines. */
    size_t refused_frame; /* The graph frame a frame refusal locates; SIZE_MAX for none. */
    /* The story's auto-size frame's measured text area (litryn_publishing_flow_view.grown); -1
     * when none of its frames grows. */
    litryn_layout_unit grown;
    size_t matched_pages; /* Pages whose signature equals one of the previous display's. */
    size_t matched_lines; /* Lines elsewhere taken, translated, from the previous display. */
    litryn_text_layout_refusal refusal;
} litryn_text_layout_report;

/* The measure of `n` (2 or more) columns side by side from the first, or with `right` to the last,
 * in every frame of the story's thread: the narrowest (`span`, LANGUAGE_12 §4); text layout's span
 * measure, which a spanning table's columns resolve against (§8). The thread's frames have at
 * least n columns. */
litryn_result litryn_text_layout_span_measure(const litryn_publishing *, size_t story, size_t n,
                                              bool right, litryn_layout_unit *out);

/* Semantic refusal owns phase/location only; operational failure preserves report.
 * All borrowed layout owners die before successful return. */
litryn_result litryn_text_layout(litryn_allocator, const litryn_text_layout_request *,
                                 litryn_text_layout_report *);
#endif
