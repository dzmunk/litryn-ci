#ifndef LITRYN_TEXT_LAYOUT_H
#define LITRYN_TEXT_LAYOUT_H
#include "composition_diagnostics.h"
#include "document_config.h"
#include "stage_work.h"
#include "text_display.h"

/* Complete physical-line route. NULL composition (no composition record) uses
 * fit-first paragraph-wide optimized, start-aligned breaking in optimizer builds
 * and the line composer otherwise; v2 records add justify, audited
 * automatic hyphenation, Latin expansion/tracking and optical fitting. Missing
 * requested engines publish POLICY/unavailable, never a silent fallback.
 * Explicit metrics/strut/spacing and copied resolved values; no source or VM. */
typedef struct litryn_paragraph_reuse litryn_paragraph_reuse;

#ifdef LITRYN_TEXT_OPTIMIZER
/* Session lifecycle facade; no optimizer owner leaks into the host: litryn_paragraph_reuse_create,
 * _hold, _destroy, _branch, _partner and _renewed. */
litryn_result litryn_text_layout_reuse_create(litryn_allocator, litryn_paragraph_reuse **);
litryn_paragraph_reuse *litryn_text_layout_reuse_hold(litryn_paragraph_reuse *);
void litryn_text_layout_reuse_destroy(litryn_paragraph_reuse *);
litryn_result litryn_text_layout_reuse_branch(const litryn_paragraph_reuse *,
                                              litryn_paragraph_reuse **);
void litryn_text_layout_reuse_partner(litryn_paragraph_reuse *,
                                      const litryn_paragraph_reuse *lender);
bool litryn_text_layout_reuse_renewed(const litryn_paragraph_reuse *);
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
/* Shared with the composition. Look up a move only for an explanation. */
typedef struct litryn_paragraph_reasons litryn_paragraph_reasons;

typedef struct litryn_text_layout_placement
{
    size_t cause;
    unsigned reason; /* Zero when nothing moved it; 1 keep-with-next, 2 orphans, 3 widows,
                      * 4 keep-together. */
} litryn_text_layout_placement;

void litryn_text_layout_reasons_drop(litryn_paragraph_reasons *);
size_t litryn_text_layout_reasons_count(const litryn_paragraph_reasons *);
litryn_text_layout_placement litryn_text_layout_reason_at(const litryn_paragraph_reasons *,
                                                          size_t paragraph);

/* Fold these values by bitwise OR over the input paragraphs to supply
 * frames.features. The bits are private to the layout implementation. */
litryn_u32 litryn_text_layout_features(const litryn_text_paragraph_record *);

typedef struct litryn_text_layout_frames
{
    const litryn_publishing *publishing;
    size_t story;
    litryn_u32 features; /* litryn_text_layout_features over all paragraphs, zero if absent. */
    /* Optional: each input paragraph's layout inputs, input_count of them (the materialized
     * paragraph inventory), or NULL with none, every value then zero. inputs_has states which of
     * them the set has (LITRYN_PARAGRAPH_HAS_*); a row's value the set lacks is not read:
     * - spacing: its before- and after-space, always read with rows;
     * - kept_before (KEPT_BEFORE): the part of its before-space a region's top keeps
     *   (litryn_paragraph_flow.kept_before), its paragraph box's top inset;
     * - line_oriented (COMPOSERS): its resolved composer; without the set's the story default;
     * - break_before (BREAKS): its transition, 0 continue, 1 next column, 2 next frame, 3 next
     *   page, 4 next left page, 5 next right page in thread order (LANGUAGE §7). A transition
     *   precedes before-spacing and always leaves a finite column; it cannot restart an already
     *   overset suffix;
     * - keep (KEEPS): its keep policy;
     * - indent and hanging_end (INDENTS): its start indent, narrowing its measure (an indented
     *   paragraph must select the line composer: the paragraph-wide uniform search assumes one
     *   measure), and for a list marker, which takes no block extent and ends at that inline
     *   position on the baseline of the following paragraph's first line, its end;
     * - insets (INSETS, only with INDENTS): its paragraph box's left and right insets (LANGUAGE
     *   §6), which its indent already holds with the start indent. The left one moves its lines'
     *   start, whatever their direction; the right one only narrows;
     * - line_indents (LINE_INDENTS, only with INDENTS, LANGUAGE §4): its first line's indent,
     *   signed, narrowing (or widening) that line alone and moving its start, never before the
     *   start edge (indent plus it at least zero), and its end indent, which its indent already
     *   holds and which moves a right-to-left paragraph's lines. A marker and a drop cap's
     *   paragraph take no first indent;
     * - split_lanes and split_gutter (SPLITS): its lanes (`split`, LANGUAGE §4; zero: none, else
     *   2 or more) and their gutter, resolved. A split paragraph's thread has columns of one
     *   width, wide enough for its lanes (in a table's cell, its content, cell_edges), and it has
     *   no drop cap and is no list's marker or item and no turned cell's paragraph: otherwise it
     *   is set without lanes (litryn_text_layout_request.stand_ins);
     * - cell, row_height and cell_edges (CELLS, only with KEEPS): its place in a table (LANGUAGE
     *   §8), the LITRYN_FLOW_* bits of litryn_paragraph_flow.cells, on a row's closing paragraph
     *   its least height, and the start and end of the cell's content from its column's left
     *   (inside the cell's insets), which an upright cell's split paragraph takes as its lanes'
     *   area. A cell's measure and start are its paragraphs' indents and insets;
     * - table_spaces (TABLE_SPACES, only with CELLS): the space above the table it opens and
     *   below the one it closes (litryn_paragraph_flow.table_spaces);
     * - row_role (ROW_ROLES, only with CELLS): its row's part of its table, header or footer rows
     *   repeated after every break (litryn_paragraph_flow.row_roles);
     * - row_span (ROW_SPANS, only with CELLS): the rows its cell spans when more than one
     *   (`row-span`; zero: one), its own row first (litryn_paragraph_flow.row_spans);
     * - cell_turn (TURNED_CELL, only with CELLS): its cell's turn (`rotation`, LANGUAGE §8),
     *   quarter turns counter-clockwise, zero for none. A turned cell's lines are composed and
     *   placed unturned; their glyphs then stand turned about the cell's lines' own block, which
     *   keeps its place (litryn_paragraph_record.cell_turn). A quarter-turned cell's measure is
     *   learnt from its own text: the widest of its lines set unbroken
     *   (litryn_paragraph_flow.cell_measures);
     * - span_columns (SPANS): the columns it spans (`span`, LANGUAGE §4; zero: none, else 2 or
     *   more, LITRYN_PUBLISHING_SPAN_ALL every column of its frame). A spanning paragraph's
     *   thread has frames of as many columns of one width, a gutter apart, and it is not split
     *   and is no list's marker or item: otherwise it is set without the span
     *   (litryn_text_layout_request.stand_ins). In one-column frames a span is its column;
     * - grid_align (GRID): whether it stands on the document's baseline grid
     *   (`baseline-grid-align`, LANGUAGE §4; the grid is the publishing model's). Without a grid,
     *   or without frames, nothing is aligned;
     * - anchor (ANCHORS): 1 for a paragraph of an object at its column's top, 2 at its bottom
     *   (`anchor: top`, `bottom`, LANGUAGE §5), zero otherwise (litryn_publishing_flow_edge).
     *   Such an object in text with footnotes, a table with header or footer rows, split or
     *   spanning paragraphs or the baseline grid, or in frames whose columns balance, is refused
     *   there (LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW);
     * - first_floor (FIRST_FLOORS, litryn_paragraph_flow.first_floors; LANGUAGE "Frame
     *   alignment"): the height above its baseline a line at a column's top stands by at the
     *   least, the body text's leading above the baseline, where its frame's `first-baseline` is
     *   ascent; negative for one standing by its own height. Without the set's every line stands
     *   by its own height;
     * - nudges (NUDGES): how far right and down its lines stand from where the flow places them,
     *   which they do not change (a figure's caption moved with its picture by the figure's `x`
     *   and `y`, litryn_paragraph_record.nudges);
     * - object_width and table_side (SIDES): litryn_paragraph_record's. */
    const litryn_paragraph_inputs *paragraph_inputs;
    /* A shared sequence supplies its rows through this reader instead of an array.
     * Each row remains valid for the layout, even after another read. */
    const litryn_paragraph_inputs *(*input_at)(void *user, size_t paragraph);
    void *input_user;
    size_t input_count;
    unsigned inputs_has; /* LITRYN_PARAGRAPH_HAS_* bits: which columns the set has. */
    /* The story opens a page of its own, a paginate's text (litryn_paragraph_flow.opens_page). */
    bool opens_page;
    /* Set as if no text wrap reached it, its wraps' objects drawn all the same (LANGUAGE
     * "Problems and their stand-ins"): text a wrap cannot be set beside stands in so
     * (litryn_text_layout_request.stand_ins). */
    bool wraps_ignored;
} litryn_text_layout_frames;

/* Paragraph `i`'s inputs, all zero where the set has none. */
static inline const litryn_paragraph_inputs *
litryn_text_layout_input(const litryn_text_layout_frames *f, size_t i)
{
    static const litryn_paragraph_inputs none = {0};
    return !f->input_count ? &none
           : f->input_at   ? f->input_at(f->input_user, i)
                           : &f->paragraph_inputs[i];
}

/* An object of a frame layout's text that stands apart from its lines (text_object_place.h), where
 * it stands (litryn_text_layout_request.objects): the paragraph it is or is written in and the byte
 * it stands at there, from the paragraph's start. */
typedef struct litryn_text_layout_object
{
    size_t paragraph, at;
    size_t line; /* Its own line, in composition order (litryn_text_display_source_line). */
    /* The frame it stands in, that one's page and its column there, whatever page its line is on;
     * and its box (left, top, right, bottom) in the frame's own coordinates, its nudge in it. */
    size_t page, frame, column;
    litryn_layout_unit box[4];
    bool left_out; /* A margin note without room there: `box` where it would stand, in its paper. */
    bool fixed;    /* It stands where the graph says (litryn_publishing_anchor_wrap). */
    /* What the text on its page goes around it by, its origins the document's; kind none for a
     * footnote's object, which moves no text, and one left out. */
    litryn_publishing_wrap wrap;
    /* How its text placed it, as that has them. */
    unsigned pile;
    litryn_layout_unit reach;
    size_t group, floor;
} litryn_text_layout_object;

/* Why text could not be set as written, at its logical start: a refusal, or for lanes and spans
 * (`split`, `span`, LANGUAGE §4) the reason a paragraph was set without them
 * (litryn_text_layout_stand_in). */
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
    /* A part of a table that no column from there on has room for below its header rows and above
     * its footer rows, which stands without them, at the row it opens with after any header rows
     * written there (LITRYN_PARAGRAPH_GAVE_ROWS): recorded only, never refused. */
    LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS,
    /* A table's row that no column from there on has room for below the header row written above
     * it, which stands alone: recorded only, never refused. */
    LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_HEADER,
    /* What no column from there on has room for: a keep or a drop cap's lines given up, at its
     * paragraph (LITRYN_PARAGRAPH_GAVE_WAY); a line or a table's row past its column's foot, or
     * over the objects the text goes around, at the first of the paragraphs in a row that have one
     * (LITRYN_PARAGRAPH_GAVE_ROOM); a footnote's lines higher than their column, at their text.
     * Recorded only, a text's first LITRYN_COMPOSITION_DIAGNOSTIC_LINES of each. */
    LITRYN_TEXT_LAYOUT_REFUSAL_COLUMN_ROOM,
    /* A footnote in text set in no thread of frames, a body with a break, lanes or a span, or
     * marks and bodies that do not pair. */
    LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW,
    /* An object at its column's top or bottom (litryn_paragraph_inputs.anchor) in text with
     * footnotes, a table with header or footer rows, split or spanning paragraphs or the baseline
     * grid, or in frames whose columns balance, at its first paragraph; and one there that would
     * move a line a shaped frame or a path narrows. */
    LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW,
    /* Text receiving a text wrap (litryn_publishing_wraps) with a table, split or spanning
     * paragraphs or the baseline grid, at the first such paragraph; in a shaped or path frame also
     * with a list, balanced columns, a drop cap or a first line's style, or footnotes, at the
     * first mark. */
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW,
    /* A turned table cell (`rotation`, litryn_paragraph_inputs.cell_turn) holding a list, whose
     * hanging marker its lines do not place, at the item; a quarter-turned one (cell_measures) with
     * a footnote's mark or a drop cap, in a spanning table or beside an object at a column's top or
     * bottom, at its paragraph; and, from presentation, one whose lines do not fit across it, at
     * its text. */
    LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN,
    /* A text wrap reaching below the top of a footnote area (its gap included) in its column, which
     * takes no wrap, at the text of the area's first note line. The notes stand as if it did not:
     * recorded only, never refused. */
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES,
    /* An object at its column's top or bottom moving a line, its own or another, that a text wrap
     * meets where the line was set or where it moves to, at the object. */
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR,
    /* Text receiving a text wrap, in no shaped or path frame (those keep REFUSAL_WRAP_FLOW), with
     * a list, at its first item's text; a drop cap or a first line's style, at the first such
     * paragraph; or in frames whose columns balance, at its first paragraph. */
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST,
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP,
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE,
    LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE,
    /* A frame whose `vertical-align` is not top holding, in a column, what moving its lines
     * would take off what set them: a text wrap reaching the column, a line on the baseline grid,
     * an object at a column's top or bottom or a spanning paragraph's line; justify also a
     * table's, a split paragraph's or a drop cap's, at the
     * frame (litryn_text_layout_report.refused_frame). */
    LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN,
    /* A frame's `first-baseline` other than ascent in text a wrap reaches or holding a shaped
     * frame, or with an object at a column's top or bottom, at the story's first frame with one
     * (refused_frame). */
    LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE,
    /* An auto-size frame's measured box reached by a text wrap, or holding an object at its
     * column's bottom (`grow`), at the frame
     * (refused_frame). */
    LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW,
    /* A footnote's body holding a table, which is not implemented: its paragraph set plain, as
     * REFUSAL_FOOTNOTE_FLOW's. */
    LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE,
    /* A script nested too deep to be sized exactly, at its text's first item: set at the size and
     * place of the deepest level holding it that is (litryn_typesetting_script_key). */
    LITRYN_TEXT_LAYOUT_REFUSAL_SCRIPT_SIZE,
    /* Text in a font it does not ask for (LANGUAGE "Selection"): characters no font holds, each
     * its face's missing-glyph box; */
    LITRYN_TEXT_LAYOUT_REFUSAL_GLYPHS,
    /* text whose `font-family` list names a family there is not, set in those there are, the list
     * written nowhere (Lua's, or a library's): one that is written is told there; */
    LITRYN_TEXT_LAYOUT_REFUSAL_FAMILY,
    /* and text in a weight, width or style its family has not, set in that family's nearest face.
     */
    LITRYN_TEXT_LAYOUT_REFUSAL_FACE
} litryn_text_layout_refusal;

/* Why a footnote's paragraph with a break before it, or in a table's `cell`, is set plain: the
 * REFUSAL_FOOTNOTE_ it meets, NONE for one with neither. */
litryn_text_layout_refusal litryn_footnote_paragraph_refusal(bool breaks, bool cell);

/* Whether the text of a table's cell turned by `quarters` is set so, not upright
 * (REFUSAL_CELL_TURN): it has no list's marker, nor, turned a quarter, what is `marked` in it: a
 * footnote's mark, a drop cap, an object at its column's edge or a span of columns. */
bool litryn_cell_turns(unsigned quarters, bool marker, bool marked);

/* Text set without what it cannot take (LANGUAGE "Problems and their stand-ins"), at the logical
 * start of the paragraph that could not take it: lanes (REFUSAL_SPLIT_COLUMNS,
 * REFUSAL_SPLIT_PARAGRAPH) or a span (REFUSAL_SPAN_COLUMNS, REFUSAL_SPAN_PARAGRAPH), that paragraph
 * set as a plain one and the rest as it would be with it written so; a footnote's break or span
 * (REFUSAL_FOOTNOTE_FLOW) or table (REFUSAL_FOOTNOTE_TABLE), the note's paragraph set plain; a
 * turned cell (REFUSAL_CELL_TURN) set upright; objects at a column's edge (REFUSAL_ANCHOR_FLOW) at
 * their anchor lines; a part of a table (REFUSAL_TABLE_ROWS, at its first row after any header rows
 * written there) without its header and footer rows, or a row without the header row written above
 * it (REFUSAL_TABLE_HEADER); text past its column's foot or set without a keep
 * (REFUSAL_COLUMN_ROOM); a script too deep to be sized exactly (REFUSAL_SCRIPT_SIZE) at the size of
 * the deepest level holding it that is; notes a text wrap reaches into (REFUSAL_WRAP_NOTES), set as
 * if it did not; a frame's `vertical-align` (REFUSAL_FRAME_ALIGN, at the frame and the first line
 * it holds), its lines at the top; or a text wrap (REFUSAL_WRAP_FLOW outside a shaped or path
 * frame, REFUSAL_WRAP_LIST, _CAP, _FIRST_LINE, _BALANCE, _ANCHOR), the whole text set as if no wrap
 * reached it (litryn_text_layout_frames.wraps_ignored). Text in a font it does not ask for is told
 * where it starts: characters no font holds (REFUSAL_GLYPHS), those next to one another in a
 * paragraph or parted by spaces alone together; and once in a text, where it is first set so, a
 * list (REFUSAL_FAMILY), and a face with what was asked of it (REFUSAL_FACE). */
typedef struct litryn_text_layout_stand_in
{
    litryn_text_layout_refusal refusal;
    size_t logical_start;
    size_t frame; /* The graph's frame a frame's stands in at; zero for any other. */
    /* 1 + the input paragraph whose place tells it (REFUSAL_COLUMN_ROOM): one that starts at
     * logical_start, or where a list's marker does, the text it marks. Zero for a note's line and
     * any other. */
    size_t paragraph;
    size_t logical_length; /* Of text in a font it does not ask for; zero for any other. */
    /* What a document is told of once has a number for all its texts: a list its characters' hash,
     * a face its own with the weight, width and style asked. Zero for any other. */
    litryn_u64 once;
} litryn_text_layout_stand_in;

struct litryn_text_layout_report;

/* Where a frame layout's lines stand, before anything is drawn from them: its columns, which say
 * the lines each holds, and those lines, in composition order. */
typedef struct litryn_text_layout_placed
{
    const struct litryn_publishing_flow_view *flow;
    const struct litryn_line_compose_view *lines;
} litryn_text_layout_placed;

typedef struct litryn_text_layout_request
{
    const litryn_text_itemization *items;
    /* Optional, with `reuse`: the paragraphs whose text, settings or layout inputs (`frames`) may
     * be others than in the text it changed from (litryn_typesetting_request.source). */
    litryn_edit_source text;
    /* Only immutable native font/backend resources + pure built-in prose policy.
     * Caller owns the cache. Its allocator outlives every display and continuation holding
     * its runs, even after the cache is destroyed. Arbitrary/effectful callbacks leave it NULL. */
    litryn_paragraph_reuse *reuse;
    litryn_typesetting_resolve_font_fn resolve_font;
    void *font_user;
    litryn_typesetting_shape_fn shape;
    void *shape_user;
    litryn_line_geometry_font_metrics_fn metrics;
    void *metrics_user;
    litryn_line_geometry_strut_fn strut;
    void *strut_user;
    /* Optional: each face's metrics, which size drop caps (LANGUAGE §4); without them, a cap
     * height of 0.7 em and lines as high as the strut. Drop caps are set only in frames;
     * elsewhere they are refused where they stand. */
    litryn_typesetting_face_metrics_fn face_metrics;
    void *face_metrics_user;
    /* Optional: each face's own optical margin data (OpenType `lfbd` and `rtbd`), which a
     * protruded paragraph's edge glyphs hang by before microtype's amounts (TEXT_COMPOSITION
     * "Optical margin alignment"); asked only where some paragraph protrudes. */
    litryn_typesetting_face_margins_fn face_margins;
    void *face_margins_user;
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
    /* Optional, borrowed: the `protrusion-amounts` table `composition` names by digest
     * (litryn_document_protrusion_tables); a paragraph's own composition's table is its
     * typography's (litryn_typography_protrusion_tables). */
    const litryn_protrusion_tables *protrusion_tables;
    /* Optional, borrowed for the call: the document's hyphenation exceptions, canonical
     * (litryn_publishing_view.hyphenate_exceptions); empty for none. */
    const unsigned char *hyphenate_exceptions;
    size_t hyphenate_exceptions_length;
    /* Optional, the host's across calls: the hyphenation packs, each read the first time a
     * hyphenating paragraph in its language is composed (hyphenation_liang.h); NULL, no language
     * has one. */
    struct litryn_hyphenation_liang_registry *hyphenation;
    /* Optional, initially NULL. Release any returned moves with
     * litryn_text_layout_reasons_drop, even after a later phase fails. */
    litryn_paragraph_reasons **placements;
    /* Optional initialized vector of litryn_text_layout_stand_in, appended as found: each
     * stand-in litryn_text_layout_stand_in names. Without it the first such refusal is
     * returned. */
    litryn_vector *stand_ins;
    /* Optional initialized vector of litryn_text_layout_object: with frames, each object of the
     * text that stands apart from its lines appended, as written. */
    litryn_vector *objects;
    /* Optional: whose lines' places are read on pages left pending (litryn_glyph_geometry_request.
     * places), by input paragraph. Read once the stand-ins above are appended. A pending page none
     * is read on holds no lines (litryn_text_display_page_held). */
    litryn_glyph_geometry_places places;
    bool reference_search; /* Oracle control only: complete traversal, same selected lines. */
    /* Oracle control: what reuse kept is computed again cold and compared (the shaping a plan
     * store retains: a difference refuses the layout). */
    bool verify_reuse;
    /* Optional synchronous observational notification; cannot mutate/reenter
     * layout. No pointer retained. The core reads no clock or platform state. */
    void (*observe_phase)(void *, litryn_text_layout_phase);
    void *observe_user;
    void (*observe_optimizer)(void *, unsigned, size_t);
    void *observe_optimizer_user;
    /* Optional, with frames: told where the lines stand once they are placed in them (the report's
     * overset, body_lines, placed_lines, last_frame and grown set), before anything is drawn from
     * them. *go_on, true at the call, false stops the layout there with no display (the report's
     * placement_stopped): a caller counting pages wants nothing more, nor does one composing at
     * page counts that hold only if the text takes them, of a layout that shows they do not. */
    litryn_result (*placed)(void *, const struct litryn_text_layout_report *,
                            const litryn_text_layout_placed *, bool *go_on);
    void *placed_user;
    /* Optimized policy only, no uniform page/extent or geometry-dependent
     * spacing callback. Exact plan reuse includes finite flow state and
     * resolved strut/spacing dependencies. */
    const litryn_text_layout_frames *frames;
    /* Optional, borrowed for the call: this story's last display, using the same store family
     * and session numbering. Supplies the glyph runs and the pages the new display reads
     * (litryn_text_display_view.page_changes). Matching needs plan reuse. */
    const litryn_text_display *previous;
    /* Allocates the display's page chunks, which the next display may share: it must outlive
     * every display referencing them. Zero: the layout's allocator, and nothing is shared. */
    litryn_allocator records;
    /* Optional additional allocator known to outlive this display. The composition and source
     * index may be held when made with it, independently of the page chunks. */
    litryn_allocator source_records;
    /* Optional: the pages the display captures, every other one left pending
     * (litryn_text_display_request.exact_pages and the fields of these names there); composition
     * and placement are whole. Zero: every page. */
    size_t exact_pages;
    size_t exact_from;
    size_t exact_prefix;
    size_t asked_from, asked_end;
    const size_t *shared;
    size_t shared_count;
    bool exact_given;
    const bool *exact_pending;
    const litryn_text_exact_source *exact_sources;
    size_t exact_source_count;
    bool sources_shared;
    /* With exact_pages and a plan store: when the display stops before the last page, the report
     * holds the layout's continuation (litryn_text_layout_continue). */
    bool keep_continuation;
    litryn_text_moved moved; /* litryn_text_layout_continue: since the layout stopped. */
    /* Optional, borrowed for the call: the session's record ids (litryn_record_ids), which the
     * records the layout makes take their ids from. NULL: every id is zero. */
    litryn_record_ids *ids;
} litryn_text_layout_request;

/* A stopped layout's composition, placement and glyph geometry, with what its display capture
 * read: the same text captured again past the stop needs no other stage (PUBLISHING "Pending
 * pages"). Its storage is the layout's allocator's. */
typedef struct litryn_text_layout_continuation litryn_text_layout_continuation;

/* A line of a paragraph that sets lines beyond its tolerance, its text in the authored fragment
 * where it starts: where the paragraph has one that runs past its measure (`overfull`, warning
 * 4043) the first of those, else the first beyond the tolerance (4040). */
typedef struct litryn_tolerance_line
{
    litryn_authored_origin origin;
    bool overfull;
} litryn_tolerance_line;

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
    /* Lines whose geometry the last layout's gave (litryn_line_geometry_request.previous). */
    size_t geometry_carried_lines;
    size_t protrusion_certified_lines, protrusion_advance_checks;
    /* automatic_candidates: those hyphenation found in the paragraphs it read for this layout.
     * unavailable_language_spans: the spans of hyphenating paragraphs in a language with no
     * patterns, kept paragraphs' too, set unhyphenated; unpatterned_runs the runs they form in
     * their paragraphs where the release has no patterns for the language, the first runs' text
     * at unpatterned_origins (warning 4041), and unloaded_runs and unloaded_origins those where it
     * has them but they could not be had (warning 4042). */
    size_t automatic_candidates, automatic_breaks, unavailable_language_spans;
    size_t unpatterned_runs, unpatterned_origin_count, unloaded_runs, unloaded_origin_count;
    litryn_authored_origin unpatterned_origins[LITRYN_COMPOSITION_DIAGNOSTIC_LINES];
    litryn_authored_origin unloaded_origins[LITRYN_COMPOSITION_DIAGNOSTIC_LINES];
    /* The runs, in their paragraphs, of Han text whose language names no region, set in a
     * collection's regional face by the stated default (LITRYN_TYPESETTING_FACE_REGION_DEFAULT),
     * the first runs' text at regional_origins (warning 4067). */
    size_t regional_runs, regional_origin_count;
    litryn_authored_origin regional_origins[LITRYN_COMPOSITION_DIAGNOSTIC_LINES];
    /* The runs of text in a script whose words a dictionary finds (Thai, Lao, Khmer, Myanmar)
     * that its word list, absent or not to be had, could not divide; for each such script the
     * first run's text, at undivided_origins with its pack stem (warning 4066). */
    size_t undivided_runs, undivided_origin_count;
    litryn_authored_origin undivided_origins[4];
    const char *undivided_packs[4];
    size_t optimizer_states, optimizer_edges, optimizer_certified, optimizer_exact;
    size_t search_details[22];
    size_t reuse_hits, reuse_misses, reuse_key_bytes, reuse_compare_bytes, reuse_probes;
    size_t reuse_partner_hits; /* Of reuse_hits, those found in the store's partner. */
    size_t reuse_kept;         /* Of reuse_hits, those made for the very paragraph. */
    /* Of reuse_hits, plans found elsewhere whose lines were placed as they are. */
    size_t reuse_restacked;
    /* Openings shaped in a first line's style for its break to be chosen (LANGUAGE §4), one more
     * for a paragraph each time the last one was too short; a paragraph whose opening is unchanged
     * keeps its break and takes none. */
    size_t first_line_probes;
    size_t held_selection_lines;
    /* Taken by reference from the last search's composition, justification, glyph scaling and
     * letter spacing (litryn_paragraph_optimizer_report). */
    size_t copied_paragraphs, copied_lines;
    size_t kept_spacing_ranges, kept_spacing_lines;
    size_t kept_expansion_ranges, kept_expansion_lines;
    size_t kept_tracking_ranges, kept_tracking_lines;
    /* How the composition took the local edit (litryn_paragraph_splice), zero when not asked;
     * taken, how many paragraphs it placed or moved, every other one the last layout's as it
     * stood, and how many they were in the last layout. */
    unsigned splice;
    size_t splice_count, splice_was;
    litryn_u64 total_overflow;
    /* Paragraphs setting lines beyond their tolerance (litryn_paragraph_optimizer_paragraph
     * .beyond_tolerance), and a line of each of the first of them. */
    size_t tolerance_paragraphs, tolerance_line_count;
    litryn_tolerance_line tolerance_lines[LITRYN_COMPOSITION_DIAGNOSTIC_LINES];
    /* The first paragraph whose aligned edge changed after four optical
     * fitting passes (4069). Its last composition is retained. */
    litryn_authored_origin unsettled_alignment;
    bool optimized;
    bool line_oriented; /* Explicit authored story policy, not a typing fallback. */
    bool configured, justified, unavailable_policy;
    bool placement_stopped; /* The request's placed said stop. */
    bool overset;
    /* The main text precedes any footnote bodies. Until all body_lines fit, placed_lines
     * counts only main text. After that it includes any notes placed as well. */
    size_t body_lines;
    size_t placed_lines;
    size_t last_frame; /* Graph frame of the last placed line; SIZE_MAX without frames/lines. */
    /* Its paragraphs that no column from where they stand on has room for as they are written
     * (litryn_paragraph_gave), and the columns whose notes stand past their foot. */
    size_t roomless;
    /* Text set around objects: the last graph frame where a line of such a paragraph stands,
     * SIZE_MAX for none. More frames may leave it room beside them. */
    size_t covered_frame;
    size_t refused_frame; /* The graph frame a frame refusal locates; SIZE_MAX for none. */
    /* The story's auto-size frame's measured text area (litryn_publishing_flow_view.grown); -1
     * when none of its frames grows. */
    litryn_layout_unit grown;
    size_t matched_pages; /* Equal page rows in the previous display. */
    size_t matched_lines; /* Lines elsewhere taken, translated, from the previous display. */
    litryn_text_layout_refusal refusal;
    /* Continuing the same layout retains the stamp of its paragraph inputs.
     * Zero on a fresh layout or without stamped inputs. */
    litryn_u64 continued_inputs;
    /* With keep_continuation, the caller's: see litryn_text_layout_continue. NULL otherwise. */
    litryn_text_layout_continuation *continuation;
    /* What each layout stage did with its records over every pass of this layout (stage_work.h):
     * shaping, line breaks, the composer, line geometry, pagination, glyph geometry, display. */
    litryn_stage_work work;
} litryn_text_layout_report;

/* The measure of a span of `asked` columns, or all of a frame with fewer, side by side from the
 * first, or with `right` to the last, in every frame of the story's thread: the narrowest (`span`,
 * LANGUAGE §4), which a spanning table's columns resolve against too (§8). Zero where no frame has
 * two. */
litryn_result litryn_text_layout_span_measure(const litryn_publishing *, size_t story, size_t asked,
                                              bool right, litryn_layout_unit *out);

/* Semantic refusal owns phase/location only; operational failure preserves report.
 * All borrowed layout owners die before successful return. */
litryn_result litryn_text_layout(litryn_allocator, const litryn_text_layout_request *,
                                 litryn_text_layout_report *);
/* Whether request q may continue c: q states the same previous display and frames' story. The
 * caller states the same text and inputs, its graph made from the same source as c's (whose flow
 * then reads it). c holds what its layout kept in its plan store, whatever became of the store. */
bool litryn_text_layout_continuable(const litryn_text_layout_continuation *c,
                                    const litryn_text_layout_request *q);
/* The layout c stopped, captured again with q's stop, verification, records and the borrowed
 * values q states (resources, page, gradients and stop lists): the report c's layout made, its
 * display this capture, its moves shared and stand-ins and objects appended to q's, each with the
 * places it names in the document where q's text now stands (`moved`). c stays the caller's. */
litryn_result litryn_text_layout_continue(litryn_allocator, litryn_text_layout_continuation *c,
                                          const litryn_text_layout_request *q,
                                          litryn_text_layout_report *out);
void litryn_text_layout_continuation_destroy(litryn_text_layout_continuation *);
/* The mapping holding logical byte `at`; mapping_count for none. The cursor is left there. */
size_t litryn_layout_mapping_holding(const litryn_text_itemization_view *, litryn_text_cursor *,
                                     size_t at);
/* Moves the places a layout's report names in its text with it. */
void litryn_text_layout_report_move(litryn_text_layout_report *, litryn_text_moved);
/* The registry's generation (hyphenation_liang.h), 0 for none: a layout result retained across
 * calls is kept only while it is the same, since a retry may supply packs it lacked. */
litryn_u32
litryn_text_layout_hyphenation_generation(const struct litryn_hyphenation_liang_registry *);
#endif
