#ifndef LITRYN_PARAGRAPH_OPTIMIZER_H
#define LITRYN_PARAGRAPH_OPTIMIZER_H
#include "chunk_driver.h"
#include "composition_diagnostics.h"
#include "discretionary_certificate.h"
#include "hyphenation.h"
#include "note_areas.h"
#include "paragraph_record.h"
#include "paragraph_starts.h"
#include "record_ids.h"
#include "shaped_fragment.h"
#include "stage_work.h"
#include "tracking.h"

typedef enum litryn_paragraph_fitness
{
    LITRYN_PARAGRAPH_TIGHT = 0,
    LITRYN_PARAGRAPH_DECENT,
    LITRYN_PARAGRAPH_LOOSE,
    LITRYN_PARAGRAPH_VERY_LOOSE
} litryn_paragraph_fitness;

/* A line against its paragraph's tolerance (docs/PARAGRAPH_OPTIMIZATION.md "Tolerance passes").
 * A justified soft line needs at most the adjustment its ranges give (word spacing, then glyph
 * scaling and letter spacing) to be WITHIN, at most twice that to be WIDENED; a ragged soft line
 * leaves at most its rag zone empty (`hyphenate-zone`, else a quarter of its measure), or twice
 * it. A line that overflows is BEYOND; a ragged last or forced line, and an empty one, WITHIN.
 * The search's first pass takes WITHIN lines only, its second WIDENED ones too, its third any
 * line; a line past WITHIN is set and reported, never refused. */
typedef enum litryn_paragraph_tolerance
{
    LITRYN_PARAGRAPH_WITHIN_TOLERANCE = 0,
    LITRYN_PARAGRAPH_WIDENED_TOLERANCE,
    LITRYN_PARAGRAPH_BEYOND_TOLERANCE
} litryn_paragraph_tolerance;

typedef struct litryn_paragraph_scoring
{
    litryn_u32 line_penalty, authored_discretionary_penalty, automatic_hyphenation_penalty;
    litryn_u64 adjacent_fitness_demerits, double_discretionary_demerits,
        final_discretionary_demerits;
    litryn_u64 font_expansion_badness_demerits; /* Multiplier; zero imposes no aesthetic cost. */
    litryn_u64 tracking_badness_demerits;       /* Independent third-stage multiplier. */
    /* `hyphenate-limit` (LANGUAGE §6): the most consecutive lines that may end in a hyphen
     * before an automatic hyphenation break is barred; zero for any number. A line ending at an
     * authored discretionary break counts in the run and is never barred. */
    litryn_u32 hyphenate_limit;
    /* `hyphenate-zone` (LANGUAGE §6): an automatic hyphenation break ends a line only where
     * the same line ended at the break before its word would leave more than this much of its
     * measure empty; zero for anywhere. */
    litryn_layout_unit hyphenate_zone;
    /* `balance-lines` (LANGUAGE §6), for a ragged paragraph: each line costs
     * LITRYN_PARAGRAPH_BALANCE_DEMERITS more, so the fewest lines win, and its last and forced
     * lines' shortfall is scored as a soft line's, so among those lines the most even win; a line
     * ending at an automatic hyphen costs LITRYN_PARAGRAPH_BALANCE_HYPHEN_DEMERITS more, so it
     * breaks a word only to save a line. */
    bool balance;
    /* `hyphenate-across` (LANGUAGE §6) in a flow: 0 none; 1 no automatic hyphen ends a line whose
     * next line stands in a later region; 2 none where that region starts a page that is not a
     * right page (a page turn). The paragraph is composed again without such a hyphen
     * (PARAGRAPH_OPTIMIZATION "Ragged lines"). */
    unsigned char across;
} litryn_paragraph_scoring;

/* Per line of a balanced paragraph: more than any line's demerits within its tolerance passes. */
#define LITRYN_PARAGRAPH_BALANCE_DEMERITS UINT64_C(4294967296)
/* Per automatic hyphen of a balanced paragraph: more than any evenness gains, less than a line. */
#define LITRYN_PARAGRAPH_BALANCE_HYPHEN_DEMERITS UINT64_C(1073741824)

/* A text's plan store: the generation its last successful build left (the paragraphs' selected
 * plans and what was made from them), and the records the layout keeps beside it. Each is one
 * value no later build changes: a build reads the store's and puts its own in their place, and
 * several stores may hold one. Opt-in only for callbacks whose complete deterministic environment
 * is named by reuse_identity. No lower owner, token, source mapping or interaction identity is
 * retained. */
typedef struct litryn_paragraph_reuse litryn_paragraph_reuse;
litryn_result litryn_paragraph_reuse_create(litryn_allocator, litryn_paragraph_reuse **);
/* The same with explicit bounds per generation: key bytes, and entries and selected lines. */
litryn_result litryn_paragraph_reuse_create_bounded(litryn_allocator, size_t key_bytes,
                                                    size_t entries, litryn_paragraph_reuse **);
/* Another store holding what this one holds now, taken by reference; each goes on alone. The two,
 * and every store branched from either, are one family: they give paragraphs
 * (litryn_paragraph_optimizer_paragraph.identity), compositions and shapings their numbers
 * together, so a number names one of them among all of the family's, and a caller may compare the
 * results of all its stores by them. */
litryn_result litryn_paragraph_reuse_branch(const litryn_paragraph_reuse *,
                                            litryn_paragraph_reuse **);
/* One more reference on the store, which it returns (NULL: none); each destroy drops one, and the
 * last ends it. */
litryn_paragraph_reuse *litryn_paragraph_reuse_hold(litryn_paragraph_reuse *);
void litryn_paragraph_reuse_destroy(litryn_paragraph_reuse *);
/* From now on a search with the store consults, on a miss, the plans `lender`, one of its family,
 * holds now; none with NULL. Keys are exact inputs, so a plan found there is the same plan, and it
 * keeps its identity. */
void litryn_paragraph_reuse_partner(litryn_paragraph_reuse *, const litryn_paragraph_reuse *lender);

/* A record a layout keeps for the next one of its text, opaque to the store: first in its owner's
 * own, made once with the store's allocator, never changed after, and destroyed when the last that
 * holds it drops it. */
typedef struct litryn_paragraph_reuse_record
{
    size_t references;
    void (*destroy)(struct litryn_paragraph_reuse_record *);
} litryn_paragraph_reuse_record;

/* Neither does anything with NULL. */
void litryn_paragraph_reuse_record_hold(litryn_paragraph_reuse_record *);
void litryn_paragraph_reuse_record_drop(litryn_paragraph_reuse_record *);

litryn_allocator litryn_paragraph_reuse_allocator(const litryn_paragraph_reuse *);
/* The text's shaping with the analyses and the paragraph setup made from it, and what the stages
 * after composition made (NULL for none), as the store's last layout left them: the store's while
 * it holds them. Keeping one gives the store the caller's reference, in place of the one it had. */
const litryn_paragraph_reuse_record *litryn_paragraph_reuse_shaping(const litryn_paragraph_reuse *);
const litryn_paragraph_reuse_record *litryn_paragraph_reuse_lines(const litryn_paragraph_reuse *);
void litryn_paragraph_reuse_keep_shaping(litryn_paragraph_reuse *, litryn_paragraph_reuse_record *);
void litryn_paragraph_reuse_keep_lines(litryn_paragraph_reuse *, litryn_paragraph_reuse_record *);

/* A generation for a shaping about to be made (litryn_typesetting_request.first_generation),
 * `least` or above, given to no other of the store's family: a generation names one shaping. */
litryn_u64 litryn_paragraph_reuse_next_generation(litryn_paragraph_reuse *, litryn_u64 least);
/* Whether the store's last build kept less than half of its paragraphs from the shaping of the
 * generation it started from, or the store holds none. */
bool litryn_paragraph_reuse_renewed(const litryn_paragraph_reuse *);
/* The store's last generation plus one: the shaping its lines followed; zero when it holds none. */
litryn_u64 litryn_paragraph_reuse_generation(const litryn_paragraph_reuse *);
/* Whether a search with the store may take a plan, its own or its partner's. */
bool litryn_paragraph_reuse_holds(const litryn_paragraph_reuse *);

/* Test hook: the plan the store's last generation holds for paragraph i (NULL: none), and the
 * references on it, one for each generation holding it. */
const void *litryn_paragraph_reuse_plan(const litryn_paragraph_reuse *, size_t i,
                                        size_t *references);
/* Test hook: the lines that plan holds, shared by every plan of the paragraph restored from them
 * wherever it stands (NULL: no plan), and the references on them. */
const void *litryn_paragraph_reuse_body(const litryn_paragraph_reuse *, size_t i,
                                        size_t *references);

typedef struct litryn_paragraph_region
{
    litryn_layout_unit measure, extent;
} litryn_paragraph_region;

/* Ordered logical regions. Each range starts at start and repeats period
 * samples from first up to the next start or the logical count. A sequence
 * without ranges stores one sample per region. Room and placement identities
 * always use logical positions, even when their column dimensions repeat. */
typedef struct litryn_paragraph_region_range
{
    size_t start, first, period;
} litryn_paragraph_region_range;

typedef struct litryn_paragraph_region_map
{
    const litryn_paragraph_region_range *ranges;
    size_t count;
} litryn_paragraph_region_map;

/* For a position in a validated, nonempty map. */
static inline size_t litryn_paragraph_region_range_at(litryn_paragraph_region_map map, size_t i)
{
    size_t low = 0;
    size_t high = map.count;
    while (high - low > 1)
    {
        const size_t mid = low + (high - low) / 2;
        if (map.ranges[mid].start <= i)
        {
            low = mid;
        }
        else
        {
            high = mid;
        }
    }
    return low;
}

static inline size_t litryn_paragraph_region_slot(litryn_paragraph_region_map map, size_t i)
{
    if (!map.count)
    {
        return i;
    }
    const litryn_paragraph_region_range *r = map.ranges + litryn_paragraph_region_range_at(map, i);
    const size_t offset = i - r->start;
    if (r->period <= 1)
    {
        return r->first;
    }
    return r->first + (offset < r->period ? offset : offset % r->period);
}

/* A line's extents about its baseline, its strut's or its content's where that reaches further;
 * `ascent`, its content's own height above the baseline (its faces' ascent, its objects'
 * heights) without the strut, which a column's first line stands by (first_floors); and `leading`,
 * its strut's whole height, by which that line stands with LITRYN_FLOW_FIRST_LEADING. */
typedef struct litryn_paragraph_vertical
{
    litryn_layout_unit above, below, ascent, leading;
} litryn_paragraph_vertical;

typedef litryn_result (*litryn_paragraph_vertical_fn)(void *, const litryn_line_compose_view *,
                                                      size_t, litryn_paragraph_vertical *);

/* Certified vertical contribution of one line constituent. fragment NULL asks for
 * the floor every line of the paragraph has, including an empty line. Certifying
 * promises that the ordinary vertical callback, for every line of this paragraph
 * at every measure, returns the componentwise maximum of the floor, the values
 * of the line's fragments and, where none of them leads, the floor's `unled`: a
 * paragraph whose text gives its lines their leading by its size has the strut of a
 * line without text there, and each text's leading in its own value, which leads.
 * The values are exact, not bounds: they decide fit.
 * An inline object's run (object) asks with its box's extents as composition
 * rounds them, its height above the baseline and maths' depth below it, which
 * no font sets (litryn_line_compose_run.object_ascent, object_descent). */
typedef struct litryn_paragraph_vertical_intrinsic_request
{
    size_t paragraph;
    const litryn_linebreak_result *linebreak;
    const litryn_shaped_fragment *fragment;
    bool object;
    litryn_paragraph_vertical object_extents;
} litryn_paragraph_vertical_intrinsic_request;

typedef struct litryn_paragraph_vertical_certificate
{
    bool certified;
    bool leads; /* A fragment's: its line takes no `unled`. */
    litryn_paragraph_vertical vertical;
    litryn_paragraph_vertical unled; /* The floor's alone. */
} litryn_paragraph_vertical_certificate;

typedef litryn_result (*litryn_paragraph_vertical_intrinsic_fn)(
    void *, const litryn_paragraph_vertical_intrinsic_request *,
    litryn_paragraph_vertical_certificate *);

/* A paragraph's place in a table (LANGUAGE §8), litryn_paragraph_flow.cells: it opens its cell,
 * which starts at its row's top; it opens its row (and its first cell), whose top is where the
 * cursor stands, past a full region and at the paragraph's floor; it closes its cell; it closes
 * its row, which ends at its tallest cell's end, or row_heights[i] below its top when that is
 * lower; it opens or closes its table. The top two bits are one more than the cell's vertical
 * alignment (1 top, 2 center, 3 bottom), which only placement reads, so every paragraph of a cell
 * is nonzero, one that neither opens nor closes anything too, and a paragraph outside tables zero.
 */
enum
{
    LITRYN_FLOW_CELL_OPENS = 1,
    LITRYN_FLOW_ROW_OPENS = 2,
    LITRYN_FLOW_CELL_CLOSES = 4,
    LITRYN_FLOW_ROW_CLOSES = 8,
    LITRYN_FLOW_TABLE_OPENS = 16,
    LITRYN_FLOW_TABLE_CLOSES = 32,
    LITRYN_FLOW_CELL_ALIGN_SHIFT = 6,
    LITRYN_FLOW_CELL_TOP = 1 << LITRYN_FLOW_CELL_ALIGN_SHIFT
};

/* A row's part of its table (litryn_paragraph_flow.row_roles). */
enum
{
    LITRYN_FLOW_ROW_BODY = 0,
    LITRYN_FLOW_ROW_HEADER = 1,
    LITRYN_FLOW_ROW_FOOTER = 2
};

/* A block a text wrap makes in a region (LANGUAGE §5, litryn_paragraph_flow.wraps), in the
 * region's coordinates: across [top, bottom) it blocks [left, right), anywhere across the region
 * (`wrap-side: both` blocks its middle); `column`: a jump-column block. */
typedef struct litryn_paragraph_wrap
{
    size_t region;
    litryn_layout_unit top, bottom, left, right;
    bool column;
} litryn_paragraph_wrap;

/* How far into its regions text asked for room as it was set: its last region, and how deep there.
 * A block from no higher, or past it, changes none of that text. */
typedef struct litryn_paragraph_depth
{
    size_t region;
    litryn_layout_unit end;
} litryn_paragraph_depth;

/* The lines an object's place is read from: its own, and the first of the paragraph after it (its
 * own for one written in a line, or with no paragraph after it), each by its region and its top
 * there; and for one above its line, in that region, the end of the last line of any extent before
 * it (INT64_MIN: none). */
typedef struct litryn_paragraph_object_lines
{
    size_t region, next_region;
    litryn_layout_unit top, next_top, text_end;
} litryn_paragraph_object_lines;

/* An object of the text that stands apart from its lines, with a text wrap (LANGUAGE "Text wrap"),
 * as the composer places it (litryn_paragraph_flow.objects). */
typedef struct litryn_paragraph_object
{
    /* What names it, ascending as written: the paragraph it is, or in whose lines it is written,
     * and the byte it stands at there, from the paragraph's start. */
    size_t paragraph, at;
    bool in_line; /* Written in a line of text. */
    bool edge;    /* At its column's top or foot: the text goes around it before the others. */
    bool above;   /* Over the line after it, with which it goes on where its region has no room. */
    /* Where it stands: the region its line stood in when it was placed, that region's page, and its
     * box as the flow counts it from the region `stands_region` of that page; `left_out` where it
     * has no place. The flow alone reads the pile it stands in with others (zero: none) and how far
     * that reaches with it. last_page is no less than the page of any object written before it or
     * its own; `blocks` is how many regions its wrap reaches. */
    size_t region, page, last_page, stands_region;
    litryn_layout_unit box[4];
    bool left_out;
    unsigned pile;
    litryn_layout_unit reach;
    size_t blocks;
    /* How it was placed: its keep group's first paragraph and the region that one was moved on to
     * for it (zero: none); the first paragraph set again around it (its group's: none); how far the
     * text up to its group had asked; and the lines it was placed by. */
    size_t group, floor, back;
    litryn_paragraph_depth asked;
    litryn_paragraph_object_lines lines;
} litryn_paragraph_object;

/* The text's own objects with a wrap (litryn_paragraph_flow.objects). Deterministic: a place is a
 * function of the lines it is given and of the piles the objects before it stand in, of which it
 * reads the page, region, pile and reach (and last_page) alone. */
typedef struct litryn_paragraph_objects
{
    void *user;
    /* The first paragraph at or after `from` that is such an object or holds some; SIZE_MAX for
     * none. */
    size_t (*next)(void *user, size_t from);
    /* The first of `paragraph`'s at or past its byte `at`: *object from its name to `above`. */
    bool (*read)(void *user, size_t paragraph, size_t at, litryn_paragraph_object *object);
    /* Where *object stands (its page, stands_region, box, left_out, pile and reach; its region is
     * given), after the `count` objects before it, those of a later line left out; *fits where its
     * box ends within its region; and appended to `blocks`, ascending, a litryn_paragraph_wrap for
     * each region its wrap reaches. */
    litryn_result (*place)(void *user, const litryn_paragraph_object_lines *lines,
                           const litryn_paragraph_object *before, size_t count,
                           litryn_paragraph_object *object, bool *fits, litryn_vector *blocks);
} litryn_paragraph_objects;

/* A step down a shaped frame's region where a line has no room: 1/64 inch. */
#define LITRYN_PARAGRAPH_ROOM_STEP (INT64_C(1) << 26)

/* At most this many stretches a band (each at least a quarter of its region's measure). */
#define LITRYN_PARAGRAPH_STRETCHES 4

/* The room in a shaped frame's region (litryn_paragraph_flow.room): in the region's coordinates
 * (its top and left zero), the stretches a line of `height` from `top` can take, each at least a
 * quarter of the region's measure wide, left to right, as pairs in out[0..2 * *count).
 * Deterministic, for any top and height. */
typedef litryn_result (*litryn_paragraph_room_fn)(
    void *user, size_t region, litryn_layout_unit top, litryn_layout_unit height,
    litryn_layout_unit out[2 * LITRYN_PARAGRAPH_STRETCHES], size_t *count);

/* The paragraph's setup record, valid while the call it was given to runs. */
typedef const litryn_paragraph_setup *(*litryn_paragraph_setup_fn)(void *user, size_t paragraph);

/* Finite region flow for exact candidate selection. All dimensions are positive;
 * optional paragraph spacing is nonnegative and matches the paragraph inventory.
 * The deterministic callback measures the supplied real line, not a source or
 * previous-layout estimate. It must be invariant to physical array ordinals and
 * mutable history. After regions are exhausted, a virtual overset suffix uses the
 * final region's width (or request default for an empty thread). No source is lost.
 * Borrowed only during build. Incompatible with width prefixes. */
typedef struct litryn_paragraph_flow
{
    /* regions, region_starts, balance, first_kinds and first_lengths share
     * the same samples. All other per-region arrays are logical. */
    const litryn_paragraph_region *regions;
    size_t region_count;
    litryn_paragraph_region_map region_map;
    /* Spacing never crosses a region's end: the part that does not fit is cut, and the flow
     * goes on at the next region's top. Before-space is dropped at a region's top (nothing used
     * there yet), except a paragraph's whose transition is 3 (a section: an explicit page break),
     * even one the position already satisfies (LANGUAGE §7). In the virtual overset suffix
     * spacing accumulates. kept_before, optional with spacing (spacing_count entries, each from 0
     * to its before-space), is the part a region top keeps: a paragraph box's top inset.
     * opens_page: the flow starts a page of its own (a paginate's text), so its first region's
     * top keeps the before-space as after an explicit page break. */
    const litryn_paragraph_block_space *spacing;
    size_t spacing_count;
    const litryn_layout_unit *kept_before;
    bool opens_page;
    litryn_paragraph_vertical_fn vertical;
    void *vertical_user;
    /* Optional: lets interactive search over unequal measures use indexed line facts
     * instead of composing a line per pair. Selected lines still meet the callback. */
    litryn_paragraph_vertical_intrinsic_fn vertical_intrinsic;
    /* Optional exact scalar environment for each paragraph, supplementing the
     * global reuse_identity promise. Count must match the input paragraphs;
     * words is a fixed stride (1..512). No struct padding or owner handles.
     * All zero means the global identity alone certifies vertical callbacks. */
    const litryn_u64 *paragraph_identity;
    size_t identity_count, identity_words;
    /* Optional immutable per-paragraph composer choices. Count must equal the
     * input paragraphs; NULL/count zero uses request.line_oriented. The selected
     * value participates in exact reuse, independently of the vertical identity. */
    const bool *line_oriented;
    size_t composer_count;
    /* Optional per-paragraph start indents, subtracted from the region measure for
     * that paragraph's own lines. Count must equal the input paragraphs. */
    const litryn_layout_unit *indents;
    size_t indent_count;
    /* Optional with indents, two per paragraph (LANGUAGE §4): its first line's indent, signed,
     * which narrows (or, negative, widens) that line alone, never past the region's start; and its
     * end indent, which indents[i] already holds. NULL: none. Immutable; enters reuse only
     * through paragraph_identity. */
    const litryn_layout_unit *line_indents;
    /* Optional paragraph-start transitions: 0 continue, 1 next region,
     * 2 next group, 3 next section, 4 and 5 the next section of either parity
     * (a left or a right page). A transition the cursor already satisfies
     * does nothing: nothing used yet in a region that starts what it asks for
     * (any region for 1). In the virtual suffix it is a no-op.
     * region_starts has one byte per sample: bit0 starts a group, bit1 a section,
     * bit2 and bit3 a section of parity 4 or 5 (bit (kind - 2) for kind 2 to 5).
     * NULL marks no group/section starts; absent destinations yield overset.
     * Before-spacing is consumed after the transition. All inputs are immutable
     * and participate in exact reuse. No document/frame semantics inferred here. */
    const unsigned char *break_before;
    size_t break_count;
    const unsigned char *region_starts;
    /* Optional absolute minimum start region per paragraph, resolved by the
     * caller's keep policy. Applied after an explicit transition and before
     * before-spacing; never rewinds the incoming cursor or resets virtual flow.
     * Values 0..region_count, complete paragraph inventory, immutable per build.
     * This is a composition input, not post-layout relocation. */
    const size_t *start_regions;
    size_t start_region_count;
    /* Optional complete paragraph inventory. The deterministic keep policy
     * composes at the current floor, checks the whole with_next chain, then
     * advances that chain's first paragraph to the next region on a violation.
     * Its explicit group/section break also constrains each new start floor.
     * It recomposes at real widths, never redistributes an existing line plan.
     * Constraints are strict on painted finite regions; exhausted groups stay
     * wholly in the virtual overset suffix. */
    const litryn_paragraph_keep *keeps;
    size_t keep_count;
    /* Optional per-paragraph drop caps (LANGUAGE §4), all four or none, count the input
     * paragraphs. A cap cap_lines[i] lines deep (zero: none) stands at the start of the
     * paragraph's first line, which holds it; its next lines up to that count are narrowed by
     * cap_widths[i] (positive). No line breaks inside the cap, which ends cap_ends[i] bytes from
     * the paragraph's start, nor at a discretionary break in its word. Its lines never split across
     * regions, and a paragraph of fewer lines ends cap_pitches[i] (positive) lower per line it
     * lacks. Keeps report a violation as orphans. Immutable; enters reuse only through
     * paragraph_identity. */
    const unsigned char *cap_lines;
    const litryn_layout_unit *cap_widths, *cap_pitches;
    const size_t *cap_ends;
    size_t cap_count;
    /* Optional per-paragraph first lines (LANGUAGE §4), first_line_count entries, the input
     * paragraphs: a paragraph's first line ends at the candidate whose consumed boundary is
     * first_line_ends[i] bytes from the paragraph's start (SIZE_MAX: none), a break shaping chose
     * and styled (litryn_paragraph_optimizer_first_lines). The edge from the paragraph's start goes
     * there alone, overfull or not, and the rest is searched as usual, through the index.
     * Immutable; enters reuse through the shaping's paragraph record. */
    const size_t *first_line_ends;
    size_t first_line_count;
    /* Optional, one byte per sample: the frames whose columns balance (`column-balance`, LANGUAGE
     * §5). Bit 0 marks each column of such a frame, bit 1 its first column. Only the frame holding
     * the text's last line balances, and only with nothing overset: its lines, as selected, are
     * placed again by the rules above with every column of the frame cut to the least extent at
     * which they all stay in it and no line before it moves (litryn_paragraph_optimizer_view
     * .balance). Its columns must share one measure and extent. Never re-breaks and enters no
     * reuse key: plans are kept as composed, then balanced. */
    const unsigned char *balance;
    /* Optional per-paragraph lanes (`split`, LANGUAGE §4), both or none, count the input
     * paragraphs. split_lanes[i] (zero: none, else 2 or more) lanes of split_measures[i] (positive)
     * each stand side by side in one region: the paragraph's lines are measured as in a region of
     * that width in every region (less its indent, its first line less its first indent too), so
     * its breaks do not depend on where it stands. Its lines fill the lanes in order, a
     * lane taking lines while they fit, to the least height that holds them all in the region
     * from the cursor (its band), the cursor going on below the band; lines that do not fit there
     * fill the lanes to the region's end and the rest continue at the next region's top the same
     * way. A lane is no region split: keeps count a region's lines across its lanes. In a table's
     * cell (cells) the lanes are its content's and its band is placed where its lines would be.
     * No split paragraph has a drop cap or is in a quarter-turned cell. Immutable; enters reuse
     * only through paragraph_identity. */
    const unsigned *split_lanes;
    const litryn_layout_unit *split_measures;
    size_t split_count;
    /* Optional per-paragraph table cells (LANGUAGE §8), both or none, count the input
     * paragraphs: LITRYN_FLOW_* bits, zero outside tables, and on a row's closing paragraph its
     * least height (zero none). A row's lines stand in one region: one that does not fit moves,
     * through its keep chain (a row's paragraphs keep with the next), and the cells of a row stand
     * side by side from its top. A row's height counts its cells' last after-space
     * whole: a table whose last row's space does not fit does not fit. A frame whose lines to
     * balance hold a table's is not balanced. Immutable; a cell's place
     * enters reuse through the cursor its paragraphs start from. */
    const unsigned char *cells;
    const litryn_layout_unit *row_heights;
    size_t cell_count;
    /* Optional with cells, two per input paragraph: on the one opening a table the space above it,
     * none at its region's top, and on the one closing it the space below it, both cut at their
     * region's end as any spacing is. NULL: none. */
    const litryn_layout_unit *table_spaces;
    /* Optional with cells, one per input paragraph: its row's part of its table,
     * LITRYN_FLOW_ROW_*; NULL: every row a body row. A table breaks between keep groups of rows:
     * a body row after a body row that opens in another region continues the table there, below
     * its header rows' extent (as they were placed) repeated at the region's top, and every body
     * row ends its footer rows' extent above its region's end, once the table has broken. That
     * extent is learnt as the table closes: the table is then placed again from its keep group.
     * Header rows taller than a region at whose top they stand, or header and footer rows leaving
     * no room in a region the table continues in, end the search (TABLE_ROWS). */
    const unsigned char *row_roles;
    /* Optional with cells, one per input paragraph: the rows its cell spans when more than one
     * (`row-span`, zero: one), from its own row on. Such a cell's end is not its row's: it is the
     * least end of the last row it spans; the rows it spans keep together (keeps). NULL: none. */
    const unsigned *row_spans;
    /* Optional with cells, one per input paragraph: a quarter-turned cell's paragraph's measure
     * (`rotation: 90deg | 270deg`, LANGUAGE §8), positive, zero for every other paragraph:
     * the cell's own, the widest of its lines set unbroken (text layout learns it,
     * litryn_paragraph_optimizer_unbroken_widths). Its lines are measured at it less the
     * paragraph's indents in every region and end only at mandatory breaks. They stack from the
     * row's top unbounded by the region (composed in the virtual overset suffix, then placed in
     * the row's region at those places); no line of it moves the row, but the cell ends its first
     * paragraph's space before (its top inset), its measure and its last paragraph's space after
     * (its bottom inset) below the row's top, as an upright cell's end does, and the next cell
     * starts at the row's top again; spanning rows, that end is the last row's (row_spans). It
     * has no notes (text layout's refusals). NULL: none. */
    const litryn_layout_unit *cell_measures;
    /* Optional per-paragraph spans (`span`, LANGUAGE §4), all three or none, count the input
     * paragraphs: span_columns[i] (0 or 1: none) columns of its frame side by side, from its
     * first or, with span_right[i], to its last, measured span_measures[i] (positive) in every
     * frame. With spans the regions are bands made as composition proceeds
     * (litryn_paragraph_optimizer_view.bands): `regions` gives each frame's columns at their full
     * height, region_starts (required) marks each frame's first column (bit 0) and each page's
     * (bit 1), and every frame has as many columns of one height. A paragraph of another span
     * class than the band holding the cursor closes that band: a band of columns is balanced
     * (the least height at which its lines stay in it, as litryn_paragraph_flow.balance places
     * them), a span band ends below its lines, and the next band opens below it, or at the next
     * frame's top: a span band of one region of its columns, or a band of the frame's columns.
     * A paragraph that goes on past its frame goes on in the next frame's band of its class. A
     * band change ends a keep group: keep-with-next does not reach across it. No split paragraph
     * spans. Immutable; enters reuse only through paragraph_identity. */
    const unsigned *span_columns;
    const bool *span_right;
    const litryn_layout_unit *span_measures;
    size_t span_count;
    /* Optional baseline grid (\document(baseline-grid:), LANGUAGE §4): grid_increment > 0
     * and grid_start >= 0, with grid_align, grid_count the input paragraphs. An aligned
     * paragraph's lines each stand where litryn_layout_grid_place puts them, from the region's
     * grid origin (a frame's columns' top; a span band's, its top within its frame), in every
     * placement: the search, balancing trials and lanes, whose band top is placed by its first
     * line. A table's paragraphs (cells) and the virtual overset suffix are not aligned.
     * grid_tolerance >= 0 is litryn_layout_grid_place's (text layout's
     * LITRYN_LAYOUT_GRID_TOLERANCE). Immutable; enters reuse only through paragraph_identity. */
    litryn_layout_unit grid_increment, grid_start, grid_tolerance;
    const bool *grid_align;
    size_t grid_count;
    /* Optional, with first_count the input paragraphs (`first-baseline`, LANGUAGE §5; LANGUAGE
     * "Frame alignment"): per sample first_kinds (LITRYN_FLOW_FIRST_*; zero, ascent, the line's own
     * height above its baseline) and first_lengths (LITRYN_FLOW_FIRST_LENGTH's baseline offset,
     * zero for the others); per input paragraph two first_metrics: its cap height and its x-height.
     * FIRST_LEADING is the line's own (litryn_paragraph_vertical.leading). A line standing at the
     * top of a region whose grid origin is zero (a frame's column, or a span band at its frame's
     * top), with an extent above its baseline, of no table, split paragraph or object at a column's
     * edge and no drop cap's line after its first, has its baseline that far below the region's
     * top: its top is that offset less its height above the baseline, which may be negative (its
     * ink then rises above the region's top); on the baseline grid the baseline then goes down to
     * its grid line. Every placement asks it as it asks the grid (litryn_optimizer_grid_top). Not
     * with wraps, shaped regions or objects at a column's edge. Immutable; enters reuse through the
     * regions. */
    const unsigned char *first_kinds;
    const litryn_layout_unit *first_lengths, *first_metrics;
    size_t first_count;
    /* Optional, floor_count the input paragraphs (LANGUAGE "Frame alignment"): where first_kinds
     * is NULL or names ascent, a line standing at a region's top as above, on no path (also
     * beside wraps, in shaped regions and with objects at a column's edge, whose move keeps it
     * as it stood), has its baseline the larger of its paragraph's floor, the body text's leading
     * above the baseline, and its content's own ascent below that top
     * (litryn_paragraph_vertical.ascent), when that is less than its own height above the baseline:
     * its own extra leading is dropped there, so it only rises; a negative floor stands its lines
     * by their own height (an object's, a note's). NULL: every line by its own height, as when each
     * floor is at least its paragraph's strut above the baseline. Immutable; enters reuse per
     * paragraph. */
    const litryn_layout_unit *first_floors;
    size_t floor_count;
    /* Optional footnotes (LANGUAGE §8), all or none. note_bodies, count the input paragraphs, is
     * zero for the text's own paragraphs and k + 1 for those of note k's body (its marker
     * included), which are the last paragraphs, notes in order, and are set with no spacing.
     * note_marks (note_count, ascending) is where each note's mark stands in the text, before the
     * bodies, a logical byte offset, the k-th the mark of note k. The bodies compose first, in the
     * virtual suffix at note_measure, which gives their lines' heights; then the text. Each
     * region's footnote area sits at its foot: note_gap above it, then note lines. A line
     * referencing notes fits when, with what the area already holds, the gap (if the area is
     * empty), every line of its notes but the last and the last's first line fit below it; the
     * last's further lines follow while they fit, the rest carried to the next regions, placed
     * there first. A line with notes waits while a carry is unfinished. The view gives each
     * region's area (areas) and the note lines' places in them (litryn_paragraph_flow_line.area).
     * In a balanced frame the areas stand at the balanced extent's foot. A table row's lines place
     * their notes as one (litryn_optimizer_table_close), a split paragraph's part in a region as
     * one (litryn_optimizer_place_lanes); a span band holds no area, its notes carried to the next
     * region. A body's drop cap keeps its lines in one area, and a body's split paragraph its
     * lanes, filled to their least band; a body has no break, table or span. Immutable; enters
     * reuse through the cursors plans start from. */
    const unsigned *note_bodies;
    size_t note_body_count;
    const size_t *note_marks;
    size_t note_count;
    litryn_layout_unit note_gap;
    litryn_layout_unit note_measure; /* The bodies' measure in every region; zero: the regions'. */
    /* Optional, anchor_count the input paragraphs: LITRYN_FLOW_ANCHOR_TOP or _BOTTOM for a
     * paragraph of an object at its column's top or bottom (LANGUAGE §5), its caption's too,
     * zero otherwise. Such a paragraph is composed and placed where it is written, keeping with
     * the line after it, its anchor (the caller's keeps), so the region holding the anchor holds
     * it; then, in each finite region, every maximal run of consecutive lines of one edge, its
     * block, moves: a top block to the region's top, the blocks there stacked in order, a bottom
     * block to its foot, stacked upward in order, each block standing apart from what follows it
     * by its gap: its last paragraph's after-space when its last line ends that paragraph, cut to
     * what the region left below it (the next line's top, or the region's extent), else zero.
     * Every other line of the region moves down by the blocks of the top after it and up by those
     * of the bottom before it, each block counting its lines' extent and its gap, so the lines
     * keep their order and spacing between the blocks. Places only: no line is composed again, and
     * the keys of plans are those of the placement. A table's lines move as any other's, a row's
     * cells together. Refused with footnotes, header or footer rows (repeated at a region's top
     * and foot), lanes, spans, the baseline grid and balance (text layout's); beside a wrap, a
     * move of a line a wrap meets where it was set or where it moves to is refused
     * (LITRYN_PARAGRAPH_OPTIMIZER_ANCHOR_WRAP). Immutable. */
    const unsigned char *anchors;
    size_t anchor_count;
    /* Optional text wrap (LANGUAGE §5): blocks ascending by region. A line
     * in a region holding blocks has the interval the blocks meeting its band, from its top
     * through its own height, leave: one interval, since each reaches an edge. It is composed at
     * that interval's width less its indents; an interval narrower than a quarter of the region's
     * measure is no room, and the line goes down to the lowest bottom of the blocks meeting it,
     * or to the next region when a `column` block meets it. A paragraph whose lines meet no block
     * is set as without one (PARAGRAPH_OPTIMIZATION "Free and beside"); the plan key of one that
     * meets some holds the blocks from its cursor. Footnotes are placed as without a wrap: their
     * areas take none (text layout refuses a block reaching into one). Objects at a region's top or
     * bottom (anchors) move only lines no wrap meets where they were set or where they move to
     * (LITRYN_PARAGRAPH_OPTIMIZER_ANCHOR_WRAP otherwise). Not with tables, lanes, spans, the grid,
     * balance, drop caps or first lines (text layout's refusals). Immutable. */
    const litryn_paragraph_wrap *wraps;
    size_t wrap_count;
    /* Optional: the text's own objects with a wrap. Each is placed once its keep group is, where
     * its line stands, and its blocks join `wraps`: from the first keep group they reach the text
     * is set again around it, and it keeps its place wherever its line goes then. The text goes
     * around one at its column's top or foot before the others: those whose lines are set again, or
     * that read what is, are placed again (PARAGRAPH_OPTIMIZATION "Objects with a wrap"). Not the
     * notes' bodies' own. */
    const litryn_paragraph_objects *objects;
    /* Optional shaped frames (LANGUAGE §5): `shaped`, region_count
     * entries, holds for a region in a shaped frame's column nonzero its outline's identity (its
     * flattened edges and inset in the region's coordinates), which the plan key holds; a line
     * there asks `room` for its interval, which a wrap's blocks narrow further. No interval, or
     * one narrower than a quarter of the region's measure, is no room: the line goes down to the
     * next LITRYN_PARAGRAPH_ROOM_STEP below its top, counted from the region's top. Searched as
     * a wrapped region. Immutable. */
    const litryn_u64 *shaped;
    litryn_paragraph_room_fn room;
    void *room_user;
    /* Optional with `shaped`, region_count entries: a path frame's region, which holds the first
     * line placed in it and no other: that line takes the region whole, so the next goes to the
     * next region; no spacing is set there. NULL: none. */
    const bool *along;
    /* Optional: each paragraph's setup record, read in place of spacing, kept_before, keeps,
     * cap_lines (and the rest of a cap), first_line_ends, paragraph_identity (at most
     * LITRYN_PARAGRAPH_SETUP_WORDS words), first_metrics, first_floors and cell_measures, which
     * are then NULL, their counts and identity_words stating as ever which the flow has. The
     * records are checked where they are made, never here. */
    litryn_paragraph_setup_fn setup_at;
    void *setup_user;
    /* With setup_at, what the composer would find by reading every record: whether a paragraph
     * has a drop cap or a forced first line (setup_indexed) and whether one composes line by line
     * (setup_line_oriented, of composer_count's paragraphs). */
    bool setup_indexed, setup_line_oriented;
    /* With setup_at, which optional arrays the records stand for (LITRYN_FLOW_HAS_*): those whose
     * presence the composer reads, not only their values. */
    unsigned setup_has;
} litryn_paragraph_flow;

static inline size_t litryn_paragraph_region_samples(const litryn_paragraph_flow *f)
{
    if (!f->region_map.count)
    {
        return f->region_count;
    }
    const litryn_paragraph_region_range *last = f->region_map.ranges + f->region_map.count - 1;
    return last->first + last->period;
}

static inline litryn_paragraph_region litryn_paragraph_flow_region(const litryn_paragraph_flow *f,
                                                                   size_t i)
{
    return f->regions[litryn_paragraph_region_slot(f->region_map, i)];
}

static inline unsigned char litryn_paragraph_flow_region_start(const litryn_paragraph_flow *f,
                                                               size_t i)
{
    return f->region_starts ? f->region_starts[litryn_paragraph_region_slot(f->region_map, i)] : 0;
}

static inline unsigned char litryn_paragraph_flow_balance(const litryn_paragraph_flow *f, size_t i)
{
    return f->balance ? f->balance[litryn_paragraph_region_slot(f->region_map, i)] : 0;
}

/* Whether a setup record holds valid values (what the composer otherwise checks in a flow's
 * arrays): non-negative spacing, kept_before within the before-space, a cap of at most ten lines
 * with a positive width and pitch (and no cap all zero), first metrics in [0, 2^52], a first floor
 * at most 2^52; a break of at most 5, an anchor at most
 * LITRYN_FLOW_ANCHOR_BOTTOM; an end indent within the indent and a first one reaching no further
 * back than it, none with a cap; lanes not one, with a positive measure, no cap and no turned
 * cell; a cell's place, row height, spaces and role as cells states; columns spanned not one, and
 * more with a positive measure and no lanes. */
bool litryn_paragraph_setup_check(const litryn_paragraph_setup *setup);

/* A paragraph's flow inputs, read by its ordinal: the composer reads them only through these. */
static inline litryn_paragraph_block_space
litryn_paragraph_flow_spacing(const litryn_paragraph_flow *f, size_t paragraph)
{
    return paragraph >= f->spacing_count ? (litryn_paragraph_block_space){0}
           : f->setup_at                 ? f->setup_at(f->setup_user, paragraph)->space
                                         : f->spacing[paragraph];
}

/* The part of the paragraph's before-space a region's top keeps (kept_before). */
static inline litryn_layout_unit litryn_paragraph_flow_kept_before(const litryn_paragraph_flow *f,
                                                                   size_t paragraph)
{
    return paragraph >= f->spacing_count ? 0
           : f->setup_at                 ? f->setup_at(f->setup_user, paragraph)->kept_before
           : f->kept_before              ? f->kept_before[paragraph]
                                         : 0;
}

static inline litryn_paragraph_keep litryn_paragraph_flow_keep(const litryn_paragraph_flow *f,
                                                               size_t paragraph)
{
    return paragraph >= f->keep_count ? (litryn_paragraph_keep){0}
           : f->setup_at              ? f->setup_at(f->setup_user, paragraph)->keep
                                      : f->keeps[paragraph];
}

/* The first paragraph to place again of a flow whose paragraphs from `at` on may be other than the
 * store's last generation's (past the last: none is): `at`, or an earlier one that reaches a region
 * that is other now, with its keep group before it. Placement checks both before taking a splice.
 */
size_t litryn_paragraph_reuse_start(const litryn_paragraph_reuse *was,
                                    const litryn_paragraph_flow *flow, size_t at, bool linked,
                                    litryn_stage_count *work);

static inline litryn_paragraph_flow_cap litryn_paragraph_flow_cap_at(const litryn_paragraph_flow *f,
                                                                     size_t paragraph)
{
    if (paragraph < f->cap_count && f->setup_at)
    {
        return f->setup_at(f->setup_user, paragraph)->cap;
    }
    if (paragraph >= f->cap_count || !f->cap_lines[paragraph])
    {
        return (litryn_paragraph_flow_cap){0};
    }
    return (litryn_paragraph_flow_cap){.lines = f->cap_lines[paragraph],
                                       .width = f->cap_widths[paragraph],
                                       .pitch = f->cap_pitches[paragraph],
                                       .end = f->cap_ends[paragraph]};
}

/* Where the paragraph's first line ends (first_line_ends): SIZE_MAX for none. */
static inline size_t litryn_paragraph_flow_first_line_end(const litryn_paragraph_flow *f,
                                                          size_t paragraph)
{
    return paragraph >= f->first_line_count ? SIZE_MAX
           : f->setup_at                    ? f->setup_at(f->setup_user, paragraph)->first_line_end
                                            : f->first_line_ends[paragraph];
}

/* The paragraph's identity_words words of paragraph_identity; NULL without them. */
static inline const litryn_u64 *litryn_paragraph_flow_identity(const litryn_paragraph_flow *f,
                                                               size_t paragraph)
{
    return !f->identity_words || paragraph >= f->identity_count ? NULL
           : f->setup_at           ? f->setup_at(f->setup_user, paragraph)->identity
           : f->paragraph_identity ? f->paragraph_identity + paragraph * f->identity_words
                                   : NULL;
}

/* Its leading in em, by which its text's sizes give its lines theirs (litryn_paragraph_setup): NULL
 * where every line has its strut. */
static inline const litryn_quantity_length *
litryn_paragraph_flow_leading(const litryn_paragraph_flow *f, size_t paragraph)
{
    const litryn_paragraph_setup *p = f->setup_at ? f->setup_at(f->setup_user, paragraph) : NULL;
    return p && p->leading.em.numerator ? &p->leading : NULL;
}

/* The paragraph's first-baseline metric `kind` - 1 (first_metrics, LITRYN_FLOW_FIRST_CAP_HEIGHT or
 * _X_HEIGHT): zero for none. */
static inline litryn_layout_unit litryn_paragraph_flow_first_metric(const litryn_paragraph_flow *f,
                                                                    size_t paragraph, size_t kind)
{
    return paragraph >= f->first_count ? 0
           : f->setup_at      ? f->setup_at(f->setup_user, paragraph)->first_metrics[kind - 1]
           : f->first_metrics ? f->first_metrics[2 * paragraph + kind - 1]
                              : 0;
}

/* The paragraph's first floor (first_floors): negative for none. */
static inline litryn_layout_unit litryn_paragraph_flow_first_floor(const litryn_paragraph_flow *f,
                                                                   size_t paragraph)
{
    return paragraph >= f->floor_count ? -1
           : f->setup_at               ? f->setup_at(f->setup_user, paragraph)->first_floor
           : f->first_floors           ? f->first_floors[paragraph]
                                       : -1;
}

/* A quarter-turned cell's measure (cell_measures): zero for none. */
static inline litryn_layout_unit litryn_paragraph_flow_cell_measure(const litryn_paragraph_flow *f,
                                                                    size_t paragraph)
{
    return paragraph >= f->cell_count ? 0
           : f->setup_at              ? f->setup_at(f->setup_user, paragraph)->cell_measure
           : f->cell_measures         ? f->cell_measures[paragraph]
                                      : 0;
}

enum
{
    LITRYN_FLOW_HAS_TABLE_SPACES = 1,
    LITRYN_FLOW_HAS_ROW_ROLES = 2,
    LITRYN_FLOW_HAS_ROW_SPANS = 4
};

/* Whether the flow has optional array `array`, or with setup_at records standing for it. */
#define LITRYN_FLOW_HAS(f, array, bit) \
    ((f)->array != NULL || ((f)->setup_at && ((f)->setup_has & (bit))))

/* A record's field when the flow gives setup_at, else the flow's array's entry: paragraph pi of
 * `count` (none past it: `none`). */
#define LITRYN_FLOW_ENTRY(f, pi, count, field, array, none) \
    ((pi) >= (count) ? (none) \
     : (f)->setup_at ? (f)->setup_at((f)->setup_user, (pi))->field \
     : (f)->array    ? (f)->array[pi] \
                     : (none))

/* Its break before (break_before): zero for none. */
static inline unsigned litryn_paragraph_flow_break(const litryn_paragraph_flow *f, size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->break_count, break_before, break_before, 0);
}

/* Whether it composes line by line (line_oriented); `otherwise` without composer_count. */
static inline bool litryn_paragraph_flow_line_oriented(const litryn_paragraph_flow *f, size_t pi,
                                                       bool otherwise)
{
    return f->composer_count
               ? LITRYN_FLOW_ENTRY(f, pi, f->composer_count, line_oriented, line_oriented, false)
               : otherwise;
}

static inline litryn_layout_unit litryn_paragraph_flow_indent(const litryn_paragraph_flow *f,
                                                              size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->indent_count, indent, indents, 0);
}

/* Its first (k 0) or end (k 1) indent (line_indents): zero for none. */
static inline litryn_layout_unit litryn_paragraph_flow_line_indent(const litryn_paragraph_flow *f,
                                                                   size_t pi, size_t k)
{
    return pi >= f->indent_count ? 0
           : f->setup_at         ? f->setup_at(f->setup_user, pi)->line_indents[k]
           : f->line_indents     ? f->line_indents[2 * pi + k]
                                 : 0;
}

/* The least region it starts in (start_regions): zero for none. Never a setup record's: the keep
 * policy raises the floors as it places, in the composer's own copy of the flow. */
static inline size_t litryn_paragraph_flow_start_region(const litryn_paragraph_flow *f, size_t pi)
{
    return pi < f->start_region_count && f->start_regions ? f->start_regions[pi] : 0;
}

/* Its lanes (split_lanes), zero for none, and their measure (split_measures). */
static inline unsigned litryn_paragraph_flow_lanes(const litryn_paragraph_flow *f, size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->split_count, split_lanes, split_lanes, 0);
}

static inline litryn_layout_unit litryn_paragraph_flow_lane_measure(const litryn_paragraph_flow *f,
                                                                    size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->split_count, split_measure, split_measures, 0);
}

/* Its place in a table (cells), zero for none, its row's least height (row_heights), the space
 * above (k 0) or below (k 1) its table (table_spaces), its row's role (row_roles) and the rows
 * its cell spans (row_spans). */
static inline unsigned char litryn_paragraph_flow_cell(const litryn_paragraph_flow *f, size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->cell_count, cell, cells, 0);
}

static inline litryn_layout_unit litryn_paragraph_flow_row_height(const litryn_paragraph_flow *f,
                                                                  size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->cell_count, row_height, row_heights, 0);
}

static inline litryn_layout_unit litryn_paragraph_flow_table_space(const litryn_paragraph_flow *f,
                                                                   size_t pi, size_t k)
{
    return pi >= f->cell_count ? 0
           : f->setup_at       ? f->setup_at(f->setup_user, pi)->table_spaces[k]
           : f->table_spaces   ? f->table_spaces[2 * pi + k]
                               : 0;
}

static inline unsigned char litryn_paragraph_flow_row_role(const litryn_paragraph_flow *f,
                                                           size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->cell_count, row_role, row_roles, LITRYN_FLOW_ROW_BODY);
}

static inline unsigned litryn_paragraph_flow_row_span(const litryn_paragraph_flow *f, size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->cell_count, row_span, row_spans, 0);
}

/* The columns it spans (span_columns), zero for none, whether from the right (span_right) and
 * its measure (span_measures). */
static inline unsigned litryn_paragraph_flow_span(const litryn_paragraph_flow *f, size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->span_count, span_columns, span_columns, 0);
}

static inline bool litryn_paragraph_flow_span_right(const litryn_paragraph_flow *f, size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->span_count, span_right, span_right, false);
}

static inline litryn_layout_unit litryn_paragraph_flow_span_measure(const litryn_paragraph_flow *f,
                                                                    size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->span_count, span_measure, span_measures, 0);
}

/* Whether it stands on the baseline grid (grid_align). */
static inline bool litryn_paragraph_flow_grid(const litryn_paragraph_flow *f, size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->grid_count, grid_align, grid_align, false);
}

/* Its column edge (anchors): zero for none. */
static inline unsigned char litryn_paragraph_flow_anchor(const litryn_paragraph_flow *f, size_t pi)
{
    return LITRYN_FLOW_ENTRY(f, pi, f->anchor_count, anchor, anchors, 0);
}

/* litryn_paragraph_flow.first_kinds, in `first-baseline`'s order (litryn_publishing_frame). */
enum
{
    LITRYN_FLOW_FIRST_ASCENT,
    LITRYN_FLOW_FIRST_CAP_HEIGHT,
    LITRYN_FLOW_FIRST_X_HEIGHT,
    LITRYN_FLOW_FIRST_LEADING,
    LITRYN_FLOW_FIRST_LENGTH
};

/* litryn_paragraph_flow.anchors. */
enum
{
    LITRYN_FLOW_ANCHOR_TOP = 1,
    LITRYN_FLOW_ANCHOR_BOTTOM = 2
};

/* A region made as composition proceeds (litryn_paragraph_flow.span_columns): `columns` of the
 * `frame`th frame of the flow from its column `first_column`, from `top` below the frame's top;
 * a band of columns has a region per column (columns 1), a span band one region. */
typedef struct litryn_paragraph_band
{
    size_t frame, first_column, columns;
    litryn_layout_unit top;
} litryn_paragraph_band;

/* A balanced frame (litryn_paragraph_flow.balance): its regions [first_region, + region_count)
 * hold the text's last lines within `extent` each, less than their own. region_count zero: none. */
typedef struct litryn_paragraph_balance
{
    size_t first_region, region_count;
    litryn_layout_unit extent;
} litryn_paragraph_balance;

/* How a build took its caller's local edit (litryn_paragraph_optimizer_request.local_edit): not
 * asked; taken, every other paragraph restored as the store's last generation placed it; or the
 * first reason it took every paragraph: no generation holding every other paragraph, a flow whose
 * paragraphs place one another (notes, tables, wraps, lanes, spans, anchors, balance, drop caps,
 * first lines, keeps with the next, a changed region), or the edited paragraph's lines or the
 * cursor it leaves placed differently. */
typedef enum litryn_paragraph_splice
{
    LITRYN_PARAGRAPH_SPLICE_NONE = 0,
    LITRYN_PARAGRAPH_SPLICE_TAKEN,
    LITRYN_PARAGRAPH_SPLICE_STORE,
    LITRYN_PARAGRAPH_SPLICE_FLOW,
    LITRYN_PARAGRAPH_SPLICE_PLACEMENT
} litryn_paragraph_splice;

typedef struct litryn_paragraph_flow_line
{
    size_t region; /* region_count is the virtual overset suffix. */
    litryn_layout_unit block_start, above, below;
    litryn_layout_unit ascent, leading; /* litryn_paragraph_vertical's. */
    size_t lane; /* A split paragraph's lane in its region, from the first (split_lanes); else 0. */
    /* A note line's area (litryn_paragraph_optimizer_view.areas) plus one, block_start then
     * counted from the area's top; zero for every other line and a note line not placed. */
    size_t area;
} litryn_paragraph_flow_line;

typedef struct litryn_paragraph_optimizer_request
{
    const litryn_linebreak_result *linebreak;
    const litryn_hyphenation_result *hyphenation;
    litryn_layout_unit max_inline_advance;
    litryn_typesetting_resolve_font_fn resolve_font;
    void *font_user;
    litryn_typesetting_shape_fn shape;
    void *shape_user;
    litryn_line_discretionary_policy_fn discretionary_policy;
    void *discretionary_user;
    litryn_spacing_policy_fn spacing_policy;
    void *spacing_user;
    /* NULL means zero expansion; tracking may still require an identity child. */
    litryn_font_expansion_policy_fn expansion_policy;
    void *expansion_user;
    litryn_paragraph_scoring scoring;
    /* Complete immutable per-paragraph settings; all four arrays or none.
     * Callbacks still own their certified adjustment data. */
    const litryn_paragraph_scoring *paragraph_scoring;
    const bool *paragraph_start_aligned, *paragraph_fitting;
    /* Optional beside them (NULL is none): each paragraph's justify_last. */
    const bool *paragraph_justify_last;
    size_t settings_count;
    litryn_tracking_policy_fn tracking_policy; /* NULL preserves expansion-only behavior. */
    void *tracking_user;
    /* Each run's desired spacing (LANGUAGE §6) in every line's width; NULL sets none. */
    litryn_desired_fn desired;
    void *desired_user;
    litryn_optical_fitting_fn fitting;
    void *fitting_user;
    /* Explicit caller promise: identical normalized native inputs + these bytes
     * imply identical successful search/callback behavior across calls. Arbitrary
     * mutable callbacks must leave reuse NULL. Equivalence includes relocation of
     * paragraph/global indices and current owner handles; a callback depending on
     * those identities must encode its dependency or withhold reuse. Identity bytes copied, never
     * borrowed after build. The product host uses immutable fonts and versioned pure policies. */
    litryn_paragraph_reuse *reuse;
    /* Optional immutable fallback for paragraph composition identity. This names
     * callback semantics only; effective numeric search settings are above. */
    const litryn_composition_spec *reuse_composition_defaults;
    /* Where `reuse_composition_defaults`'s `protrusion-amounts` table is held, which its keys
     * write whole (litryn_paragraph_input_key). */
    const litryn_protrusion_tables *reuse_protrusion_tables;
    /* With reuse: a paragraph whose plan inputs are taken from the store because its shaping
     * signature is equal has them keyed afresh too and compared, refusing on a difference. The
     * check that the signature holds every input the key reads. */
    bool reuse_verify;
    /* All three spacing flags agree across the inventory. Scoring may still differ. */
    bool uniform_spacing;
    /* With reuse, optional: the stamp of a composition the store held (as the display a capture
     * reads was made from), which the composition keeps a patch from, composed across the builds
     * since (litryn_line_compose_request.reach). */
    litryn_u64 reuse_reach;
    /* With reuse, optional: the caller proved that only input paragraphs [local_paragraph,
     * local_paragraph + local_count) changed since the build the store's last generation made,
     * where that build had [local_paragraph, local_paragraph + local_was) (PUBLISHING "The
     * paragraph-local edit"): every other paragraph's inputs are that build's, those after them
     * at their index moved by the difference. The build then restores them from the store without
     * keying them and composes those paragraphs alone, when the store and the flow allow it
     * (litryn_paragraph_splice). */
    bool local_edit;
    size_t local_paragraph, local_count, local_was;
    /* With reuse and a flow, optional: says in the report (`held`) whether the lines of the input
     * paragraphs `hold_paragraphs` (ascending, `hold_count` of them) stand as the store's last
     * generation set them wherever they are placed: every other paragraph has that generation's
     * plan inputs, the breaks of each of these are its measure's alone, that measure is
     * `hold_measure`, and it has as many lines, each as high above and below its baseline.
     * Placement reads nothing else of a paragraph. */
    bool hold;
    const size_t *hold_paragraphs;
    size_t hold_count;
    litryn_layout_unit hold_measure;
    /* With reuse, optional: the report of the shaping `linebreak` follows. When it was made from
     * the shaping the store's last generation followed, the paragraphs it kept take their plans
     * from that generation by place. Its `front` and `back` count only those whose automatic
     * candidates are that generation's too (litryn_hyphenation_work). */
    const litryn_typesetting_report *shaped;
    const unsigned char *reuse_identity;
    size_t reuse_identity_length;
    /* Optional, borrowed for the call: the session's record ids, from which each paragraph
     * composed takes the making its new lines' origins name (litryn_paragraph_optimizer_line
     * .origin). NULL: no line has an origin. */
    litryn_record_ids *ids;
    /* Synchronous observation only: 0 collect, 1 key, 2 search, 3 replay,
     * 4 finished. Never mutate/reenter a borrowed owner. No core clock. */
    void (*observe_work)(void *, unsigned, size_t);
    void *observe_work_user;
    /* Optional immutable physical-line measures, indexed across the complete
     * result, including forced/display-only continuations. All are positive.
     * Beyond this prefix, max_inline_advance supplies the explicit tail measure.
     * Borrowed during build only; width changes are search dependencies, not
     * post-composition clipping. NULL/count zero preserves uniform behavior. */
    const litryn_layout_unit *line_measures;
    size_t line_measure_count;
    const litryn_paragraph_flow *flow;
    /* Named line-oriented policy: commit the best next admissible candidate
     * under the same typography/scoring, with no future-line lookahead.
     * Exact ties keep the earlier candidate in source order. Terminal display
     * continuations are one indivisible candidate. False selects whole-paragraph
     * search. This is an authored choice, never a budget fallback. */
    bool line_oriented;
    /* Fit-first logical-start composition: no adjustable spacing/expansion/
     * tracking callbacks. Nonterminal shortfall uses fitted measure as the
     * badness denominator; final/forced underfull lines remain unpenalized.
     * Optical logical-start fitting and discretionary hyphens remain active. */
    bool start_aligned;
    /* `full-justify` (LANGUAGE §6): a nonempty last or forced line of a justified paragraph is
     * scored and set as a soft line is, its shortfall stretched within the same ranges. */
    bool justify_last;
} litryn_paragraph_optimizer_request;

/* ORIGINAL slice-invariant identity. Certification promises successful valid
 * ordinary policy with these exact ppm limits for every retained slice. */
typedef struct litryn_font_expansion_intrinsic_request
{
    size_t paragraph;
    const litryn_linebreak_result *linebreak;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_direction shaping_direction;
    litryn_u32 units_per_em, origin_mask;
} litryn_font_expansion_intrinsic_request;

typedef struct litryn_font_expansion_intrinsic_certificate
{
    bool certified;
    litryn_font_expansion_limit limit;
} litryn_font_expansion_intrinsic_certificate;

typedef litryn_result (*litryn_font_expansion_intrinsic_policy_fn)(
    void *, const litryn_font_expansion_intrinsic_request *,
    litryn_font_expansion_intrinsic_certificate *);

/* Invariant physical cluster identity. Deliberately excludes candidate expansion
 * scale/expanded width and all publication ordinals. */
typedef struct litryn_tracking_intrinsic_cluster
{
    const unsigned char *display_utf8;
    size_t display_length, logical_start, logical_length;
    litryn_line_compose_affinity affinity;
    litryn_u32 origin_mask;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_direction shaping_direction, final_direction;
    unsigned char final_level;
    litryn_u32 units_per_em;
    int64_t design_advance;
    litryn_layout_unit natural_advance;
    litryn_u32 left_glyph, right_glyph; /* Its first and last glyphs in visual order. */
} litryn_tracking_intrinsic_cluster;

typedef struct litryn_tracking_intrinsic_request
{
    size_t paragraph;
    const litryn_linebreak_result *linebreak;
    litryn_tracking_intrinsic_cluster left, right;
} litryn_tracking_intrinsic_request;

typedef struct litryn_tracking_intrinsic_certificate
{
    bool certified;
    litryn_tracking_capacity capacity;
} litryn_tracking_intrinsic_certificate;

/* Certification promises successful valid ordinary capacity for this physical
 * pair under EVERY valid candidate expansion scale. Uncertified requires all-zero
 * capacity and routes required pairs to exact evaluation, never zero flexibility. */
typedef litryn_result (*litryn_tracking_intrinsic_policy_fn)(
    void *, const litryn_tracking_intrinsic_request *, litryn_tracking_intrinsic_certificate *);

/* Actual physical edge identities after suffix suppression and proved base-level
 * order and no negative individual glyph advance anywhere in the composed line,
 * including suppressed material. Empty has no edge. The certificate promises ordinary fitting
 * success and these exact allowances for every line with these identities, independent of its
 * interior, measure, ordinal and adjustment distribution. */
typedef struct litryn_fitting_intrinsic_request
{
    size_t paragraph;
    const litryn_linebreak_result *linebreak;
    litryn_tracking_intrinsic_cluster left, right;
    bool empty;
} litryn_fitting_intrinsic_request;

typedef struct litryn_fitting_intrinsic_certificate
{
    bool certified;
    litryn_optical_fitting_allowance allowance;
} litryn_fitting_intrinsic_certificate;

typedef litryn_result (*litryn_fitting_intrinsic_policy_fn)(
    void *, const litryn_fitting_intrinsic_request *, litryn_fitting_intrinsic_certificate *);

typedef struct litryn_paragraph_interactive_options
{
    litryn_spacing_intrinsic_policy_fn spacing_intrinsic;
    void *spacing_intrinsic_user;
    litryn_discretionary_intrinsic_policy_fn discretionary_intrinsic;
    void *discretionary_intrinsic_user;
    litryn_font_expansion_intrinsic_policy_fn expansion_intrinsic;
    void *expansion_intrinsic_user;
    litryn_tracking_intrinsic_policy_fn tracking_intrinsic;
    void *tracking_intrinsic_user;
    litryn_fitting_intrinsic_policy_fn fitting_intrinsic;
    void *fitting_intrinsic_user;
    /* Whether the fitting policy reads its edge clusters' outermost glyphs (a face's own margin
     * data): otherwise they are not read, and stay UINT32_MAX. */
    bool fitting_glyphs;
    /* Separate opt-in for actual reconstructed ORIGINAL-space requests. Same
     * state-specific guarantees, but metrics need not equal original shaping.
     * NULL keeps outgoing reconstruction exact; no old callback is broadened. */
    litryn_spacing_intrinsic_policy_fn reconstructed_spacing_intrinsic;
    void *reconstructed_spacing_intrinsic_user;
    /* Control: visit every pair and compose every unequal-measure line, with neither
     * width retirement nor certified vertical metrics. Selects the same lines. */
    bool complete_traversal;
    /* Test oracle: at each width-retirement decision, compose the lines the exchange rests on
     * exactly, and compose each line the search takes from the index or a compact prefix (fast)
     * exactly too; count (report retirement_oracle_*) where either differs. The search selects
     * the same lines and its report is restored, but the lines the oracle
     * composes may prepare boundaries the search would not have. */
    bool retirement_oracle;
} litryn_paragraph_interactive_options;

typedef struct litryn_paragraph_optimizer_line
{
    litryn_line_plan_line selected;
    litryn_paragraph_fitness fitness;
    litryn_paragraph_tolerance tolerance;
    litryn_u32 badness, break_penalty;
    litryn_u64 line_demerits, cumulative_demerits;
    /* 65536ths of a demerit beyond the whole ones: a start-aligned soft line's shortfall is
     * scored unrounded (litryn_paragraph_ragged_demerits); zero on every other line. */
    litryn_u32 line_demerit_parts, cumulative_demerit_parts;
    /* Overflow uses ordinary final replay,
     * including unadjusted final/forced lines. */
    litryn_u64 overflow, cumulative_overflow;
    litryn_layout_unit final_advance;
    litryn_layout_unit natural_advance, effective_natural_advance, stretch, shrink;
    litryn_layout_unit suppression, residual;
    bool discretionary;
    bool fast_selection; /* Fitting verification in this build only. Cleared on restore. */
    litryn_layout_unit fitting_target, optical_left, optical_right;
    bool optically_fitted, optical_justify;
    litryn_paragraph_flow_line flow; /* All zero when request.flow is NULL. */
    /* Where the line came from (litryn_line_origin; zero making without request.ids): a line the
     * composition keeps as a composition with request.ids made it, its text and breaks unchanged
     * and only moved, keeps its origin; every other line of a paragraph composed takes the
     * paragraph's new making (PARAGRAPH_OPTIMIZATION "Kept lines"). */
    litryn_line_origin origin;
} litryn_paragraph_optimizer_line;

/* Selected fixed-line expansion facts; prior line.residual remains the
 * pre-expansion demand remaining at word-space capacity. post_residual remains
 * after expansion and before tracking. */
typedef struct litryn_paragraph_expansion_line
{
    size_t line;
    litryn_layout_unit stretch, shrink, applied, post_residual;
    litryn_u32 badness;
    litryn_u64 demerits;
} litryn_paragraph_expansion_line;

/* Third-stage selected facts; separate from spacing and expansion residuals. */
typedef struct litryn_paragraph_tracking_line
{
    size_t line;
    litryn_layout_unit stretch, shrink, applied, post_residual;
    litryn_u32 badness;
    litryn_u64 demerits;
} litryn_paragraph_tracking_line;

typedef enum litryn_paragraph_optimizer_mode
{
    LITRYN_PARAGRAPH_EXACT_REFERENCE = 0,
    LITRYN_PARAGRAPH_FAST,
    LITRYN_PARAGRAPH_MIXED_FAST_EXACT,
    LITRYN_PARAGRAPH_EXACT_FALLBACK,
    LITRYN_PARAGRAPH_REUSED_PLAN
} litryn_paragraph_optimizer_mode;

typedef struct litryn_paragraph_interactive_work
{
    size_t paragraphs, candidates, active_states, peak_active_states, state_merges;
    size_t safe_edges, safe_queries, exact_edges, materializations;
    size_t range_queries, space_queries;
    size_t intrinsic_calls; /* Once per eligible original space during indexing. */
    size_t unsuppressed_certificates, suppressed_certificates;
    size_t uncertified_unsuppressed_edges, uncertified_suppressed_edges;
    size_t discretionary_certificate_calls, discretionary_certified, discretionary_uncertified;
    size_t discretionary_certified_unavailable;
    size_t prepared_boundaries, prepared_boundary_refusals, prepared_boundary_retries;
    size_t prepared_reuse_edges, prepared_unavailable_edges;
    size_t prepared_fallback_prefix, prepared_fallback_start, prepared_fallback_spacing;
    size_t prepared_fallback_empty;
    size_t ordinary_discretionary_search_calls, search_resolver_calls, search_shaper_calls;
    size_t selected_certificate_verifications, certificate_mismatches;
    size_t expansion_selected_lines; /* Lines with a saved intrinsic interval at replay. */
    size_t compact_prefix_candidates, compact_prefix_safe_edges, compact_prefix_prepared_edges;
    size_t compact_prefix_fallback_kind, compact_prefix_fallback_spacing;
    size_t compact_prefix_fallback_bidi, compact_prefix_fallback_join;
    size_t compact_prefix_fallback_floor_certificate, compact_prefix_fallback_topology;
    size_t bounded_floor_certificates, prepared_prefix_facts;
    size_t incoming_prefix_range_queries, incoming_prefix_space_queries;
    size_t expansion_fragment_queries, expansion_intrinsic_calls, expansion_patch_queries;
    size_t expansion_policy_calls;
    size_t tracking_cluster_queries, tracking_intrinsic_original_calls;
    size_t tracking_intrinsic_patch_calls, tracking_intrinsic_cross_calls;
    size_t tracking_certified_pairs, tracking_uncertified_pairs;
    size_t tracking_original_range_queries, tracking_patch_internal_queries,
        tracking_cross_pair_queries;
    size_t tracking_fast_edges, tracking_exact_fallback_edges;
    size_t selected_tracking_verifications, tracking_certificate_mismatches,
        final_tracking_policy_calls;
    size_t boundary_index_visits; /* Setup comparisons. */
    size_t fitting_index_clusters, fitting_patch_clusters, fitting_queries;
    size_t fitting_glyph_visits; /* Native setup visits; not an app wire field. */
    size_t fitting_certified, fitting_fallbacks, fitting_byte_visits, fitting_verifications;
    size_t patch_space_visits, patch_space_byte_visits;
    /* An incoming patch's last spaces lending their original certificates (its line keeps text
     * after it). */
    size_t incoming_end_spaces;
    size_t prefix_identity_visits, prefix_identity_queries, prefix_identity_reuses;
    /* Fast lines ending in a prepared LEFT patch suppressed whole (a reconstructed space alone),
     * and lines after an incoming prefix proved original that ends in a space. */
    size_t suppressed_patch_lines, spaced_prefix_lines;
    /* Preparation-local reconstruction counters; no private wire shape change. */
    size_t reconstruction_preparations, reconstruction_reuse_queries, reconstruction_verifications;
    size_t reconstruction_resolver_calls, reconstruction_shaper_calls,
        reconstruction_cluster_visits;
    size_t reconstruction_spacing_calls;
    size_t bound_prunes;
    /* Fit-first width retirement: predecessor groups retired, destination/group
     * pairs those retirements left uninspected, segments restarted in the window of lines, and
     * midpoints whose retirements were withdrawn because no state reached them (a tolerance
     * pass). */
    size_t width_retired_groups, width_skipped_edges, width_restarts, width_unreached_midpoints;
    /* Groups a pass refusing an overfull line parked where every line from them to a later base end
     * overflows, the edges it did not compose from them, and passes that ended with no open start
     * and no state (PARAGRAPH_OPTIMIZATION "Dead starts"). */
    size_t dead_starts, dead_skipped_edges, dead_passes;
    /* States a search took from the paragraph's kept search instead of searching again
     * (PARAGRAPH_OPTIMIZATION "Resumed search"): a checkpoint's frontier it resumed at and the
     * selected states before it, and those of the selection past where it converged. Records of
     * the paragraph's inputs compared with the kept search's to find where they differ (shared
     * chunks are not compared). Grafts: the lines before a loaded frontier searched again from an
     * earlier checkpoint because the selection left that frontier by a state whose line the kept
     * search does not hold. Searches resumed again from further back where a graft could not be
     * made. */
    size_t resumed_states, resume_compared, resume_grafts, resume_restarts;
    /* Lines of a selection taken past a convergence set from the tail's plan, before the last
     * state taken (counted copied with the states). */
    size_t taken_lines;
    /* Searches that converged by one offset, by cost to go and by another state's least
     * completion; checkpoints where a tie refused convergence by cost to go; and the most bytes a
     * kept search's transient edge log and costs held (PARAGRAPH_OPTIMIZATION "Cost to go",
     * "Least completions"). */
    size_t resume_offset_converged, resume_ahead_converged, resume_completion_converged,
        resume_ties, resume_log_bytes;
    /* With retirement_oracle: exchanges composed exactly, those whose joined line is narrower
     * than its parts (failures), decisions whose estimate exceeds the exact gain (overstated),
     * and discharges checked by a line starting in a LEFT patch (patches); fast lines composed
     * exactly (fast_lines) and those whose facts differ (mismatches). Zero otherwise. */
    size_t retirement_oracle_checks, retirement_oracle_failures, retirement_oracle_overstated,
        retirement_oracle_patches, retirement_oracle_fast_lines, retirement_oracle_mismatches;
    /* Unequal-measure edges placed by certified vertical metrics, certificate
     * callback calls, and edges a withheld certificate sent to exact composition. */
    size_t vertical_certified_edges, vertical_certificate_calls, vertical_exact_edges;
    /* Searches of a paragraph set beside what its lines meet that began again: looking further,
     * a line having been tried past the regions looked at, and keeping every path apart, a merged
     * one's place beside footnotes being unknown (PARAGRAPH_OPTIMIZATION "What a paragraph set
     * beside looks at"). */
    size_t looked_again, kept_apart;
    /* Paragraphs searched in full under the bound of a relaxed search's best path, and the states
     * that bound kept out. */
    size_t bounded_paragraphs, bounded_states;
    /* The window of lines (PARAGRAPH_OPTIMIZATION "Window of lines"): starts it closed, and
     * placements it dropped at a break; and those a break held enough others like. */
    size_t line_window_closed_starts, line_window_dropped_states, placements_dropped;
    /* Segments searched first without automatic hyphenation breaks, and those that search
     * selected (PARAGRAPH_OPTIMIZATION "Tolerance passes"). */
    size_t hyphen_free_segments, hyphen_free_selected;
    size_t fast_paragraphs, mixed_paragraphs, exact_fallbacks, replay_lines;
} litryn_paragraph_interactive_work;

typedef enum litryn_paragraph_keep_reason
{
    LITRYN_PARAGRAPH_KEEP_NONE,
    LITRYN_PARAGRAPH_KEEP_WITH_NEXT,
    LITRYN_PARAGRAPH_KEEP_ORPHANS,
    LITRYN_PARAGRAPH_KEEP_WIDOWS,
    LITRYN_PARAGRAPH_KEEP_TOGETHER
} litryn_paragraph_keep_reason;

typedef struct litryn_paragraph_optimizer_paragraph
{
    /* The result's range owns this plan for held selections. */
    const struct litryn_optimizer_plan *plan;
    size_t input_paragraph, first_line, line_count;
    size_t start_region_floor; /* Resolved keep floor before before-spacing. */
    /* Why the group's floor rose, as the composer found it; only on the group's first
     * paragraph. cause is the input paragraph whose constraint failed. */
    litryn_paragraph_keep_reason floor_reason;
    size_t floor_cause;
    /* An `orphans` or `widows` its lines do not keep: a region that holds fewer lines than the
     * rule asks, or a group at its region's top that moving gains nothing (LANGUAGE §6). */
    litryn_paragraph_keep_reason unkept;
    litryn_paragraph_optimizer_mode mode;
    litryn_u64 demerits, overflow;
    litryn_u32 demerit_parts; /* 65536ths beyond demerits (litryn_paragraph_ragged_demerits). */
    size_t automatic_hyphens, authored_discretionaries, discretionaries;
    size_t states, edges, refusals, peak_active_states;
    /* The pass that selected its lines, 1 to 3 ("Tolerance passes": within, widened, any; the
     * latest of its mandatory segments'), zero where it was composed line by line; and how many
     * of its lines are BEYOND tolerance, past even its widened tolerance, which a host reports. */
    unsigned pass;
    size_t beyond_tolerance;
    /* Nonzero when a reuse store records this paragraph: equal identities, in any two results of
     * one store, name paragraphs with exactly equal inputs, breaks and measures, so equal composed
     * lines. Not equal placement: where the lines go is the caller's to compare (a display page's
     * signature holds it). A restored plan keeps the identity of the entry it came from, a replay
     * selecting the entry's breaks keeps it too, anything else gets a new one. Zero equals
     * nothing. */
    litryn_u64 identity;
} litryn_paragraph_optimizer_paragraph;

typedef struct litryn_paragraph_optimizer_work
{
    size_t paragraphs, candidates, states, merged_states, peak_active_states;
    size_t edges, materialized_edges, refused_edges;
    size_t prefix_comparisons, reconstructions, discretionaries, spacing_calls;
    size_t replay_lines;
    /* Paragraphs composed again without a hyphen `hyphenate-across` bars, or back with it. */
    size_t across_recompositions;
    /* Keep groups set again with a widow cut (litryn_optimizer_cut); and the uniform break
     * searches a group set again took from its first placement (PARAGRAPH_OPTIMIZATION "Uniform
     * breaks kept"). */
    size_t widow_cuts, uniform_breaks_kept;
    /* Times a paragraph set free did not stand so, and was set again (PARAGRAPH_OPTIMIZATION "Free
     * and beside"). */
    size_t unfree_paragraphs;
    /* The text's own objects placed (litryn_paragraph_flow.objects), and of those the ones the text
     * was set again around. */
    size_t objects_placed, objects_around;
} litryn_paragraph_optimizer_work;

typedef enum litryn_paragraph_optimizer_outcome
{
    LITRYN_PARAGRAPH_OPTIMIZER_READY = 0,
    LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE,
    LITRYN_PARAGRAPH_OPTIMIZER_REPLAY_REFUSED,
    LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY,
    /* A table's header rows taller than a region at whose top they stand, or its header and
     * footer rows leaving no room for a row in a region it continues in (LANGUAGE §8):
     * `paragraph` is its first. */
    LITRYN_PARAGRAPH_OPTIMIZER_TABLE_ROWS,
    /* An object at its column's top or bottom (litryn_paragraph_flow.anchors) moving a line,
     * its own or another, that a wrap meets where it was set or where it moves to: `paragraph` is
     * the object's first. */
    LITRYN_PARAGRAPH_OPTIMIZER_ANCHOR_WRAP
} litryn_paragraph_optimizer_outcome;

typedef struct litryn_paragraph_optimizer_result litryn_paragraph_optimizer_result;

typedef struct litryn_paragraph_optimizer_report
{
    litryn_paragraph_optimizer_outcome outcome;
    litryn_paragraph_optimizer_result *result;
    size_t paragraph, line_start, boundary;
    litryn_paragraph_splice splice; /* See litryn_paragraph_optimizer_request.local_edit. */
    /* Taken: the first paragraph the build composed or placed, local_paragraph or one before it;
     * how many it placed from there, every later one the last generation's as it stood, its index
     * moved by their difference; and how many paragraphs they were in the last generation. */
    size_t splice_start, splice_count, splice_was;
    size_t splice_lines, splice_lines_was; /* Their lines, and theirs in the last generation. */
    bool held;                             /* See litryn_paragraph_optimizer_request.hold. */
    /* The measure every region of the flow has, none shaped or beside a wrap; else zero. */
    litryn_layout_unit flow_measure;
    litryn_line_compose_outcome composition;
    litryn_line_reconstruct_outcome reconstruction;
    litryn_line_discretionary_outcome discretionary;
    litryn_justification_outcome spacing;
    litryn_paragraph_optimizer_work work;
    litryn_paragraph_interactive_work interactive;
    size_t reuse_hits, reuse_misses, reuse_key_bytes, reuse_compare_bytes, reuse_probes;
    size_t reuse_partner_hits; /* Of reuse_hits, those found in the store's partner. */
    /* Of reuse_hits, plans of paragraphs whose shaping signature equals one at the same place
     * from the front or the back of the store's last generation, taken there without their inputs
     * keyed again or a probe. */
    size_t reuse_kept;
    /* Of reuse_hits, plans found elsewhere whose kept lines were placed where they now stand
     * without their search (litryn_optimizer_reuse_restack). */
    size_t reuse_restacked;
    size_t shared_spacing_ranges, shared_spacing_lines;
    size_t certified_spacing_lines; /* Kept without reading the first composed run. */
    size_t kept_spacing_lines;      /* Justified lines kept from the store's last search. */
    size_t shared_expansion_ranges, shared_expansion_lines;
    size_t held_selection_lines;
    size_t kept_expansion_lines; /* Expanded lines kept from the store's last search. */
    /* Paragraphs whose final composition was copied from the story's retained one. */
    size_t copied_paragraphs;
    size_t balance_trials; /* Extents the balanced frame tried (litryn_paragraph_flow.balance). */
    /* Against the reuse store: paragraphs whose plans were compared with a kept one, and the
     * paragraph and line records restored from held plans (copied). */
    litryn_stage_count counted;
} litryn_paragraph_optimizer_report;

/* Selected paragraphs only. Diagnostic positions are paragraph indices in this
 * result, resolved to current line origins by layout. */
typedef struct litryn_paragraph_totals
{
    litryn_u64 overflow;
    size_t overflow_carries;
    size_t out_of_order; /* Selected paragraphs outside their input slot. */
    size_t automatic_hyphens;
    size_t beyond_tolerance;
    size_t first_beyond[LITRYN_COMPOSITION_DIAGNOSTIC_LINES];
} litryn_paragraph_totals;

typedef struct litryn_paragraph_optimizer_view
{
    const litryn_linebreak_result *linebreak;
    const litryn_hyphenation_result *hyphenation;
    size_t paragraph_count;
    const litryn_paragraph_totals *totals;
    size_t line_count;
    const litryn_line_compose_result *composition;
    const litryn_justification_result *justification;
    const litryn_font_expansion_result *expansion;
    const litryn_paragraph_optimizer_result *result; /* Owner of the selected lines and scores. */
    size_t expansion_line_count;
    const litryn_tracking_result *tracking;
    size_t tracking_line_count;
    /* The balanced frame; its lines' flow records and their paragraphs' floors are balanced. */
    litryn_paragraph_balance balance;
    /* With spans (litryn_paragraph_flow.span_columns), the regions the lines' flow records name,
     * as composition made them: each one's measure and extent, and its band; else NULL. */
    const litryn_paragraph_region *regions;
    const litryn_paragraph_band *bands;
    size_t region_count;
    /* With footnotes, the regions' areas (note_areas.h), area_count of them holding note lines;
     * else NULL. */
    const litryn_driver_sequence *areas;
    size_t area_count;
    /* With the flow's own objects: where each stands, as written, and the flow's blocks with
     * theirs, ascending by region; else NULL. */
    const litryn_paragraph_object *objects;
    size_t object_count;
    const litryn_paragraph_wrap *wraps;
    size_t wrap_count;
} litryn_paragraph_optimizer_view;

/* Selected paragraph in result order, including empty selections. */
litryn_paragraph_optimizer_paragraph
litryn_paragraph_optimizer_paragraph_at(const litryn_paragraph_optimizer_result *r, size_t index);

/* Layout readers need placement and identity, without the optimizer's
 * scores, diagnostics or search statistics. */
typedef struct litryn_paragraph_selection
{
    const struct litryn_optimizer_plan *plan;
    const litryn_optimizer_cursor *start; /* Where its plan stands; NULL without one. */
    size_t input_paragraph, first_line, line_count;
    size_t start_region_floor, floor_cause;
    litryn_paragraph_keep_reason floor_reason;
    litryn_u64 identity;
} litryn_paragraph_selection;

/* Placement and consumed bytes of a selected line. A monotone walk
 * through a result advances within its paragraphs. Start at paragraph zero. */
typedef struct litryn_paragraph_line_reader
{
    const litryn_paragraph_optimizer_result *result;
    size_t paragraph;
    bool current;
    litryn_paragraph_selection selection;
    litryn_driver_reader plans;
    litryn_paragraph_start_reader starts;
    litryn_linebreak_reader breaks;
    litryn_note_area_place area; /* The area of the note line read last. */
} litryn_paragraph_line_reader;

const litryn_paragraph_selection *litryn_paragraph_selection_read(litryn_paragraph_line_reader *,
                                                                  size_t paragraph);

typedef struct litryn_paragraph_line_position
{
    litryn_paragraph_flow_line flow;
    size_t logical_start, consumed_boundary;
} litryn_paragraph_line_position;

litryn_paragraph_line_position litryn_paragraph_position_read(litryn_paragraph_line_reader *,
                                                              size_t);
/* That position's place in the flow alone. */
litryn_paragraph_flow_line litryn_paragraph_flow_read(litryn_paragraph_line_reader *, size_t);
/* A footnote area's first line of a note's text, past the label hanging there: SIZE_MAX for
 * none. */
size_t litryn_paragraph_area_text(litryn_paragraph_line_reader *, const litryn_note_area_place *);

/* A footnote's lines in a result: the text's line that holds its mark, the logical byte `mark`
 * (SIZE_MAX for none), and its body's first line. */
typedef struct litryn_paragraph_note_lines
{
    size_t mark, first_line;
} litryn_paragraph_note_lines;

litryn_paragraph_note_lines litryn_paragraph_note_read(const litryn_paragraph_optimizer_result *,
                                                       size_t note, size_t mark);

/* Of a local edit's build (litryn_paragraph_optimizer_report.splice), where paragraph `paragraph`
 * starts (*from), and the end, at most `limit`, of the paragraphs from it on that keep their plans
 * and stand whole in the region it starts in, where the last of them leaves the cursor (*to);
 * `paragraph` itself where it was placed or goes on into another region. */
size_t litryn_paragraph_held_read(litryn_paragraph_line_reader *, size_t paragraph, size_t limit,
                                  litryn_optimizer_cursor *from, litryn_optimizer_cursor *to);

/* A selected line in this result's story coordinates, within line_count. */
litryn_paragraph_optimizer_line
litryn_paragraph_optimizer_line_at(const litryn_paragraph_optimizer_result *, size_t);

/* Read a score by current line number, within the matching view count.
 * A retained line takes its score from the same plan as its selected break. */
litryn_paragraph_expansion_line
litryn_paragraph_optimizer_expansion_at(const litryn_paragraph_optimizer_result *, size_t);
litryn_paragraph_tracking_line
litryn_paragraph_optimizer_tracking_at(const litryn_paragraph_optimizer_result *, size_t);

/* Oracle: the exact search litryn_paragraph_optimizer_build_interactive is compared with.
 * Owns selected records and ordinary composition/justification/optional expansion/tracking
 * children; borrows hyphenation <= linebreak and their lower chain. No source/CST or tokens
 * survive. Every callback must return identical values for equivalent requests throughout
 * evaluation/replay (interchangeable font tokens may differ). Spacing-policy requests
 * identify a logical line and line-local cluster, not an unpublished global index.
 * Invalid expansion/tracking limits refuse the candidate, just like invalid spacing policy.
 * Tracking alone builds an identity expansion child; both policies NULL build neither.
 * Destroy tracking before expansion, justification and composition.
 * Operational failure preserves *out; no semantic failure publishes partial data. */
litryn_result litryn_paragraph_optimizer_build(litryn_allocator allocator,
                                               const litryn_paragraph_optimizer_request *request,
                                               litryn_paragraph_optimizer_report *out);
/* Options are borrowed only through this operation; NULL disables certificates.
 * Certified discretionary boundaries require a strict pre-splice start, nonempty
 * non-space LEFT display and proved bidi/spacing applicability. Simple prepared
 * RIGHT prefixes may use compact facts; prepared destinations additionally require
 * a bounded-floor certificate and strictly nonempty original middle. Selected transform
 * bytes/ranges/availability must match ordinary policy before normal replay. All other edges remain
 * exact. Proved unchanged-shaping facts plus exact transformed-edge fallback. A non-NULL final
 * spacing policy without intrinsic capacities uses reference traversal. Individual
 * unsuppressed/suppressed certificates enable edge-local fast evaluation; withheld certificates
 * route affected edges to exact ordinary-policy inspection. Exact/transformed spaces never require
 * intrinsic handling. Selected fast ORIGINAL capacities are checked individually on replay. NULL
 * final policy implies zero capacities and needs no intrinsic callback.
 * Expansion uses the same original-range and prepared-patch geometry without
 * candidate composition. Optional expansion certificates index ORIGINAL slice-
 * invariant limits once per run; withheld certificates use ordinary per-slice policy.
 * Selected certified ppm limits are checked individually against ordinary expansion.
 * Tracking requires proved base-level physical adjacency and scale-invariant pair
 * certificates. Without a tracking certificate callback, use reference traversal;
 * withheld individual certificates route affected edges exactly. Original pairs are
 * indexed once, prepared internal pairs once per side, cross pairs at most twice per
 * query. Final ordinary tracking verifies every selected certified pair individually.
 * No tracking search allocation/index/callback work occurs with NULL tracking policy. */
litryn_result litryn_paragraph_optimizer_build_interactive(
    litryn_allocator allocator, const litryn_paragraph_optimizer_request *request,
    const litryn_paragraph_interactive_options *options, litryn_paragraph_optimizer_report *out);
/* First-fit first lines (LANGUAGE §4), composing nothing: for each paragraph i whose ends[i]
 * is LITRYN_PARAGRAPH_FIRST_LINE_ASKED or _HYPHENATED (other values skip it), the consumed
 * boundary of the last candidate, an automatic hyphenation break only when HYPHENATED (where the
 * first-line style keeps the face, litryn_typesetting_paragraph.first_line_face_kept: the prose
 * policy hyphenates within one face, and the word's rest after the first line takes its plain
 * text's face, which this shaping does not hold) and its hyphenate zone does not bar it, an
 * authored discretionary break always, up to its first mandatory break, whose line from the
 * paragraph's start fits its
 * first measure (the narrowest region's measure, so that it fits wherever the paragraph lands, as
 * lanes and spans are measured; a lane's or a span's own; less flow.indents and flow.line_indents)
 * with the justification range's shrink: the search's own evaluation of that edge, scored
 * fit-first, leaves no overflow. The first such candidate when none fits; a drop cap's barred
 * candidates are no breaks. Fit is not monotone in the break (a hyphen, a last letter's
 * protrusion and negative tracking give width back at a line's end), so candidates are tried in
 * order, past every one that fits, until two word ends in a row (neither discretionary nor
 * mandatory) overflow. `request` is the composition's. */
#define LITRYN_PARAGRAPH_FIRST_LINE_ASKED 0u
#define LITRYN_PARAGRAPH_FIRST_LINE_HYPHENATED 1u
litryn_result litryn_paragraph_optimizer_first_lines(
    litryn_allocator allocator, const litryn_paragraph_optimizer_request *request,
    const litryn_paragraph_interactive_options *options, size_t *ends);
/* Unbroken widths (a quarter-turned table cell's measure, LANGUAGE §8), composing nothing:
 * for each paragraph i whose widths[i] is nonzero (zero skips it), the widest of its lines set
 * unbroken, each from its start or a mandatory break to the next mandatory one: the least measure
 * at which the search's own evaluation of that edge leaves no overflow (its effective natural
 * advance, less what fitting's target exceeds the measure by), its first line's with the
 * paragraph's first indent (flow.line_indents) added, never less than one unit. A line 2^46 units
 * (16384 inches) or wider is LITRYN_ERROR_LIMIT. `request` is the composition's. */
litryn_result litryn_paragraph_optimizer_unbroken_widths(
    litryn_allocator allocator, const litryn_paragraph_optimizer_request *request,
    const litryn_paragraph_interactive_options *options, litryn_layout_unit *widths);
void litryn_paragraph_optimizer_destroy(litryn_paragraph_optimizer_result *result);
litryn_result litryn_paragraph_optimizer_get(const litryn_paragraph_optimizer_result *result,
                                             litryn_paragraph_optimizer_view *out);
/* A line's badness from its required change, its capacity and its target width: the exact floor
 * Q16.16 ratio r, then floor(100 r^3) below 10000. A line past that (r at least
 * LITRYN_PARAGRAPH_SATURATION_RATIO / 65536, about 4.6416, or no capacity) is saturated: 10000 at
 * the least demand the cubic saturates at (the capacity times that ratio, rounded up; zero with no
 * capacity), and from there the demand beyond it as a share of the target, scaled so a whole target
 * gives LITRYN_PARAGRAPH_BADNESS_MAX. The band is continuous with the cubic and steep: a line left
 * mostly empty costs many times one barely past its range, so the search spreads a shortfall over
 * lines rather than leaving one line holding a fragment (PARAGRAPH_OPTIMIZATION "Saturated lines").
 * A target of zero or less gives the most. */
#define LITRYN_PARAGRAPH_SATURATION_RATIO UINT64_C(304192)
#define LITRYN_PARAGRAPH_BADNESS_MAX 100000u
litryn_result litryn_paragraph_badness(litryn_u64 required, litryn_u64 capacity,
                                       litryn_layout_unit target, litryn_u32 *out);
/* A demerit's parts in a score: whole demerits and 65536ths of one beyond them. */
#define LITRYN_PARAGRAPH_DEMERIT_PARTS 65536u
/* A start-aligned soft line's demerits, (line_penalty + b)^2 with b = 100 (shortfall/measure)^3
 * kept to a 65536th (no floor to a whole badness): the Q16.16 ratio and each later division
 * rounded up, so any shortfall costs more than none and a larger one never less. Shortfall is in
 * [1, measure]. */
litryn_result litryn_paragraph_ragged_demerits(litryn_u64 shortfall, litryn_u64 measure,
                                               litryn_u32 line_penalty, litryn_u64 *whole,
                                               litryn_u32 *parts);
#endif
