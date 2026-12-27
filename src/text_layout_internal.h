#ifndef LITRYN_TEXT_LAYOUT_INTERNAL_H
#define LITRYN_TEXT_LAYOUT_INTERNAL_H
#include "composition_policy.h"
#include "driver_rows.h"
#include "text_layout.h"

litryn_result litryn_layout_face_spaces(litryn_allocator a, const litryn_text_layout_request *q,
                                        const litryn_typesetting_view *shaped,
                                        litryn_prose_face_space **out, size_t *count,
                                        size_t *capacity);
litryn_result litryn_layout_face_margins(litryn_allocator a, const litryn_text_layout_request *q,
                                         const litryn_typesetting_view *shaped,
                                         litryn_prose_face_margins **out, size_t *count,
                                         size_t *capacity);

litryn_result litryn_layout_first_footnote(const litryn_text_layout_request *q, size_t *out);

static inline bool spine_fitting(const litryn_composition_spec *p)
{
    return p->protrusion && (p->placement == LITRYN_COMPOSITION_PLACE_INSIDE ||
                             p->placement == LITRYN_COMPOSITION_PLACE_OUTSIDE);
}

/* A paragraph's `hyphenate-limit` (LANGUAGE §6): its own, else 3, InDesign's; 0 for none. */
static inline litryn_u32 paragraph_hyphen_limit(const litryn_publishing_paragraph *d)
{
    return (d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_LIMIT)) ? d->hyphenate_limit : 3;
}

enum
{
    LITRYN_LAYOUT_INHERITED = 1u,
    LITRYN_LAYOUT_SCOPED = 1u << 1,
    LITRYN_LAYOUT_HYPHEN_SCOPE = 1u << 2,
    LITRYN_LAYOUT_FITTING = 1u << 3,
    LITRYN_LAYOUT_JUSTIFY = 1u << 4,
    LITRYN_LAYOUT_HYPHENATE = 1u << 5,
    LITRYN_LAYOUT_SCALES = 1u << 6,
    LITRYN_LAYOUT_SPACES = 1u << 7,
    LITRYN_LAYOUT_DESIRED = 1u << 8,
    LITRYN_LAYOUT_LETTERS = 1u << 9,
    LITRYN_LAYOUT_PROTRUSION = 1u << 10,
    LITRYN_LAYOUT_FIRST_LINE = 1u << 11,
    LITRYN_LAYOUT_CAP = 1u << 12,
    LITRYN_LAYOUT_PLACEMENT = 1u << 13,
    LITRYN_LAYOUT_INVALID = 1u << 14,
    LITRYN_LAYOUT_WORD_RULES = 1u << 15
};

void litryn_layout_regional_origins(const litryn_text_itemization_view *,
                                    const litryn_typesetting_view *, litryn_text_layout_report *);
litryn_authored_origin litryn_layout_text_origin(const litryn_text_itemization_view *, size_t start,
                                                 size_t end);
#ifdef LITRYN_TEXT_OPTIMIZER
litryn_result litryn_layout_display_signer(
    litryn_allocator a, const litryn_text_layout_request *q,
    const litryn_paragraph_optimizer_report *optimized, const litryn_line_compose_view *composed,
    const litryn_publishing_flow_result *flow, const litryn_pagination_result *pages,
    litryn_u64 plan_was, litryn_text_display_local *local, litryn_paragraph_line_reader *reader,
    litryn_text_display_request *dq, litryn_text_display_signer **signer);
litryn_result litryn_layout_paragraph_diagnostics(const litryn_text_layout_request *q,
                                                  const litryn_text_itemization_view *items,
                                                  const litryn_paragraph_optimizer_view *view,
                                                  const litryn_hyphenation_report *hyphens,
                                                  litryn_text_layout_report *r);
#endif

/* A paragraph whose aligned edge can affect fitting takes its page sides
 * from the last placement, by line start in that paragraph. Only changes
 * from the preceding line's side need to be recorded. */
typedef struct optical_edge
{
    size_t paragraph, start;
    bool left;
} optical_edge;

typedef struct optical_pages
{
    litryn_vector changes;
    unsigned pass;
    bool retry;
} optical_pages;

/* Immutable per-operation resolution. Native callbacks consume the exact
 * paragraph policy; they never infer paragraph identity from a font/style key. */
typedef struct composition_context
{
    litryn_text_itemization_view items;
    const litryn_composition_spec *defaults;
    const optical_pages *optical;
    /* With drop caps (LANGUAGE §4), the shaping: a cap's letters take no glyph scaling,
     * letter spacing or protrusion, so its next lines stand exactly after it. */
    bool caps;
    litryn_typesetting_view shaped;
    /* Letter spacing's basis: each shaped face's own space (litryn_prose_tracking). */
    const litryn_prose_face_space *faces;
    size_t face_count;
    /* Protrusion's font data: each shaped face's own margin glyphs, only faces with some. */
    const litryn_prose_face_margins *margins;
    size_t margin_count;
    /* Where the compositions' `protrusion-amounts` tables are held: the typography's and the
     * request's (litryn_text_layout_request.protrusion_tables). */
    const litryn_protrusion_tables *tables[2];
    /* Each paragraph's inputs (litryn_text_layout_frames.paragraph_inputs), whose first-line
     * indents it reads, indent_count of them, zero without line indents: an indented first line's
     * opening cluster hangs nowhere. */
    const litryn_text_layout_frames *inputs;
    size_t indent_count;
    /* Each paragraph's record (litryn_frame_setup) through cap_record, NULL without caps, whose
     * drop cap's lines after its first stand beside it and hang nothing at its side (cap_count of
     * them). */
    litryn_paragraph_record_fn cap_record;
    void *cap_user;
    size_t cap_count;
} composition_context;

/* A paragraph's drop cap: its runs, [*first, *end), empty without one. */
static inline void cap_runs(const composition_context *c, size_t pi, size_t *first, size_t *end)
{
    *first = *end = 0;
    if (!c->caps || pi >= c->shaped.paragraph_count)
    {
        return;
    }
    const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(&c->shaped, pi);
    const litryn_typesetting_paragraph *p = &p_shaped;
    for (size_t r = p->first_run; r < p->first_run + p->run_count; ++r)
    {
        if (litryn_typesetting_run_at(&c->shaped, r).record->drop_cap)
        {
            *first = *end ? *first : r;
            *end = r + 1;
        }
        else if (*end)
        {
            return;
        }
    }
}

/* Whether a fragment of a paragraph, by its key and face, is its drop cap's: a cap's size is its
 * own, which no other text of its paragraph has in practice; if one did, it too would not scale. */
static inline bool cap_fragment(const composition_context *c, size_t pi,
                                const litryn_typesetting_key *k, litryn_typesetting_face face)
{
    size_t first;
    size_t end;
    cap_runs(c, pi, &first, &end);
    for (size_t r = first; r < end; ++r)
    {
        const litryn_typesetting_key *x = &litryn_typesetting_run_at(&c->shaped, r).record->key;
        if (litryn_typesetting_run_at(&c->shaped, r).record->face.value == face.value &&
            x->family.offset == k->family.offset && x->family.length == k->family.length &&
            x->language.offset == k->language.offset && x->language.length == k->language.length &&
            x->weight == k->weight && x->width == k->width && x->style == k->style &&
            litryn_typesetting_same_features(x, k) && litryn_typesetting_same_tracking(x, k) &&
            litryn_typesetting_same_position(x, k) && litryn_typesetting_same_transform(x, k) &&
            x->size.absolute.numerator == k->size.absolute.numerator &&
            x->size.absolute.denominator == k->size.absolute.denominator &&
            x->size.em.numerator == k->size.em.numerator)
        {
            return true;
        }
    }
    return false;
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* Shared paragraph setup and the frame-wide inputs its maker read. */
typedef struct paragraph_set
{
    litryn_rows rows;
    litryn_u64 generation;
    /* In the shaping store only. The original edits from the common input
     * base are needed when layout takes several passes before publication. */
    litryn_u64 inputs, from;
    const litryn_edit_range *edits;
    size_t edit_count;
    /* What the rows read that no paragraph gives them: the story's columns and the document's
     * baseline grid, whether its text uses them or not. */
    litryn_layout_unit narrowest;
    litryn_quantity_length grid, grid_start;
    size_t columns; /* Its first frame's. */
    bool even, first, regions, identities;
} paragraph_set;

enum setup_flags
{
    SETUP_INVALID = 1u,
    SETUP_INDEXED = 2u,
    SETUP_LINE = 4u,
    SETUP_TURNED = 8u,
    SETUP_CAP = 16u,
    SETUP_FIRST = 32u,
    SETUP_ANCHOR = 64u,
    SETUP_LANE_PARAGRAPH = 128u,
    SETUP_LANE_COLUMNS = 256u,
    SETUP_WRAP = 512u,
    SETUP_SPAN = 1024u,
    SETUP_NOTE_SPAN = 2048u,
    SETUP_QUARTER = 4096u,
    SETUP_WITH_NEXT = 8192u,
    SETUP_FLOOR = 16384u
};

typedef struct frame_composition
{
    litryn_allocator allocator;
    const litryn_text_layout_request *request;
    const litryn_linebreak_result *linebreak;
    litryn_paragraph_flow flow;
    size_t region_samples;
    size_t paragraphs, storage;
    bool line_oriented;
    bool *start_aligned, *fitting, *justify_last;
    litryn_paragraph_scoring *scoring;
    size_t settings_count;
    size_t caps; /* Paragraphs with a drop cap; its arrays are the flow's cap_*. */
    const composition_context *context; /* Its drop caps' runs (cap_fragment). */
    /* What is refused, and the paragraph where. */
    litryn_text_layout_refusal refusal;
    size_t split_paragraph;
    /* With a footnote's refusal (3090) that stands in, the end of the paragraphs from
     * split_paragraph set without their break, table or span; else split_paragraph. */
    size_t stand_end;
    /* With spans, the flow's span arrays (span_count each), and the plan's regions as composition
     * made them (region_total). */
    litryn_publishing_flow_region *regions;
    size_t region_total;
    /* With footnotes, the paragraph whose mark is the first (where a refusal is located), and the
     * plan's areas as composition made them (area_count). */
    size_t first_mark;
    litryn_publishing_flow_area *areas;
    size_t area_count;
    size_t note_paragraph; /* Their bodies' first paragraph, and its first line. */
    size_t note_line;
    /* Text wrap: the flow's blocks (wrap_count), and one column's as the graph gives them, room
     * for the most any column has (wrap_read_count). */
    litryn_paragraph_wrap *wraps;
    litryn_publishing_wrap_block *wrap_read;
    size_t wrap_read_count;
    /* Shaped frames (the flow's shaped and room): every shaped frame's outline as straight rings
     * (outline_rings), and for each region its rings, inset and column box (rooms, region_count
     * of them; count zero for a region of a rectangular frame). */
    litryn_vector outline_rings;
    /* Outline wraps (litryn_publishing_wrap_outlines): their records, their rings in
     * outline_rings; a region's in rooms[region].wrap_first, wrap_count. */
    litryn_vector wrap_outlines;

    struct room_region
    {
        size_t first, count;
        litryn_layout_unit inset, left, top, right;
        bool along; /* A path frame's: its whole measure. */
        size_t wrap_first, wrap_count;
    } *rooms;

    /* For text with an object whose wrap it is set around, the thread's frames as runs, `count`
     * frames from `frame`, one a page from `page`, each `columns` regions from `region` on;
     * runs_back where a run's first page is before the last one's end. */
    struct frame_run
    {
        size_t region, frame, page, count, columns;
    } *runs;

    size_t run_count;
    bool runs_back;
    /* Those of its objects that stand where the graph says (litryn_publishing_anchor_wrap), as
     * written: the composer places none of them. */
    const litryn_publishing_anchor_wrap **fixed;
    size_t fixed_count;
    size_t *floors; /* One a paragraph (flow.start_regions), where one of them gives any. */
    /* The objects the composer places as it sets the text around them (the flow's `objects`), and
     * the litryn_text_part_flags of the paragraphs that are or hold some. */
    litryn_paragraph_objects composed_objects;
    unsigned object_parts;
    /* What the text holds that no line beside a wrap takes yet, at this paragraph: its objects are
     * then placed once it is set, and refused only where one's wrap reaches it. */
    litryn_text_layout_refusal object_refusal;
    size_t object_refused;

    litryn_u64 *shaped;
    bool *along; /* litryn_paragraph_flow.along. */

    /* With spanning paragraphs (frame_spans): whether the story has a frame (spans_framed), and
     * its frames' columns are not all one width and gutter where some frame has several
     * (spans_uneven); the columns of the thread's first frame when paragraphs span them, else
     * zero. */
    bool spans_framed, spans_uneven;
    size_t span_frame_columns;
    /* With quarter-turned cells, each paragraph's cell measure as learnt (litryn_learn_turned),
     * zero for every other paragraph, which its record's cell_measure takes. */
    litryn_layout_unit *measures;
    /* With a frame's first-baseline, the flow's first_*:
     * the frame's kind and length per region, and each paragraph's record its three metrics
     * (first_framed: the first such frame of the story, where a refusal is located). */
    unsigned char *first_kinds;
    litryn_layout_unit *first_lengths;
    size_t first_framed;
    /* Only the input setup travels with shaping. Widths derived from
     * those rows belong to this layout's composition and geometry. */
    paragraph_set set;
    litryn_driver_sequence *measured;
    litryn_driver_reader reader;
    litryn_vector changes; /* The setup's edits, or the plans', in the last numbering. */
    bool patched;
    bool edges; /* Whether some paragraph is an object's at its column's edge (anchor). */
    unsigned record_has;
    /* The composer's flow (litryn_frame_records): `flow` reading each paragraph's setup in
     * the shared sequence. */
    litryn_paragraph_flow composed;
} frame_composition;

/* The selected lines as the flow reads them, mostly in order, and the lines [first, end) of a split
 * paragraph read last that stand in one column, from `top` to `bottom` below its top. */
typedef struct litryn_frame_lines
{
    litryn_paragraph_line_reader reader;
    size_t first, end;
    litryn_layout_unit top, bottom;
} litryn_frame_lines;

/* Where the composer put the selected lines, in the flow's columns: what a flow reads its lines by,
 * so it lives as long as they are read (litryn_publishing_flow_rebind). */
typedef struct litryn_frame_selection
{
    litryn_frame_lines *lines;
    size_t thread, areas;
    litryn_layout_unit note_gap;
    size_t line_count;
    const litryn_paragraph_flow *flow;      /* What composition placed them in. */
    const litryn_paragraph_region *regions; /* With spans, those composition made; else NULL. */
    frame_composition *frames; /* Whose records say which lines are markers or in lanes; NULL for
                                  none. */
} litryn_frame_selection;

/* What tells whether lines can be moved from where they were set
 * (litryn_publishing_flow_plan.clear_at, may_move): read as the flow is built. */
typedef struct litryn_frame_alignment
{
    const litryn_frame_selection *selection;
    const litryn_text_layout_frames *input;
    frame_composition *frames;
    const litryn_paragraph_optimizer_view *selected;
} litryn_frame_alignment;

litryn_result litryn_layout_flow_plan(frame_composition *frames,
                                      const litryn_text_layout_request *q,
                                      const litryn_paragraph_optimizer_view *selected,
                                      litryn_frame_lines *lines, litryn_frame_selection *selection,
                                      const litryn_frame_alignment *alignment,
                                      litryn_publishing_flow_plan *plan);
/* What the flow of the plan leaves to tell of its frames: an auto-size one that cannot take its
 * measured box is refused, and one whose lines stayed at the top, its `vertical-align` left out,
 * stands in, or is refused where nothing does. */
litryn_result litryn_layout_flow_moved(const litryn_frame_alignment *,
                                       const litryn_text_layout_request *,
                                       const litryn_publishing_flow_view *,
                                       litryn_text_layout_report *);

/* What text set without what it cannot take leaves of the request (LANGUAGE "Problems and their
 * stand-ins"): the request with its frames' paragraph inputs copied (count of them), in storage
 * this layout owns, each such paragraph's lanes, span, break or table cleared, and its wraps
 * ignored once a wrap could not be set. */
typedef struct standing_request
{
    litryn_text_layout_request request;
    litryn_text_layout_frames frames;
    litryn_paragraph_inputs *rows;
    size_t count;
} standing_request;

/* With `objects`, the frames' runs too. */
litryn_result litryn_frame_columns(frame_composition *f, const litryn_publishing_view *model,
                                   bool turns, bool objects);
litryn_result litryn_frame_fixed_objects(frame_composition *f, const litryn_publishing_view *model);
/* The composer places the text's objects with a wrap, `parts` its litryn_text_part_flags. */
void litryn_frame_place_objects(frame_composition *f, unsigned parts);

/* Objects whose wraps the text could not be set around: whether one reaches a text whose
 * object_refusal says so, and the first paragraph of a footnote with one that does (SIZE_MAX:
 * none). */
typedef struct litryn_frame_reached
{
    bool refused;
    size_t note;
} litryn_frame_reached;

/* Where each of the text's objects that stand apart from its lines stands, now `flow` places those,
 * each a litryn_text_layout_object appended to `out`, as written; NULL where none is asked for. */
litryn_result litryn_frame_laid_objects(const frame_composition *f,
                                        const litryn_paragraph_optimizer_view *selected,
                                        const litryn_publishing_flow_result *flow,
                                        litryn_vector *out, litryn_frame_reached *reached);
litryn_result litryn_frame_prepare_rooms(frame_composition *f, const litryn_publishing_view *model);
litryn_result litryn_frame_room(void *user, size_t region, litryn_layout_unit top,
                                litryn_layout_unit height,
                                litryn_layout_unit out[2 * LITRYN_PARAGRAPH_STRETCHES],
                                size_t *count);
litryn_result litryn_frame_allocate(frame_composition *f, size_t count, size_t size,
                                    size_t alignment, void **out);
bool litryn_footnote_refusal(litryn_text_layout_refusal refusal);
bool litryn_stands_in(const litryn_text_layout_request *q, const frame_composition *f);
litryn_result litryn_stand_in(litryn_allocator a, standing_request *standing,
                              const litryn_text_layout_request **q, const frame_composition *f,
                              size_t logical_start);
void litryn_standing_destroy(litryn_allocator a, standing_request *standing);
void litryn_frame_destroy(frame_composition *f);
litryn_result litryn_frame_strut(void *user, const litryn_line_geometry_strut_request *q,
                                 litryn_line_geometry_strut *out);
litryn_result litryn_paragraph_set_build(frame_composition *f,
                                         const litryn_typesetting_report *shape,
                                         const litryn_typesetting_view *view,
                                         const litryn_text_itemization_view *items,
                                         const litryn_publishing_view *model,
                                         const paragraph_set *last, litryn_stage_count *work);
/* Whether the paragraphs whose plans may have other inputs than the last layout's are known: they
 * are the frames' changes then. */
litryn_result litryn_frame_plan_change(frame_composition *f, const paragraph_set *last,
                                       const litryn_typesetting_report *shape, litryn_u64 plan_was,
                                       bool *stated);
litryn_line_geometry_strut litryn_frame_strut_at(frame_composition *f, size_t i);
litryn_result litryn_frame_spacing(void *user, const litryn_block_layout_spacing_request *q,
                                   litryn_block_layout_spacing *out);
litryn_result litryn_frame_notes(frame_composition *f, const litryn_typesetting_view *shaped,
                                 litryn_layout_unit narrowest);
litryn_result litryn_frame_notes_plan(frame_composition *f,
                                      const litryn_paragraph_optimizer_view *selected);
litryn_result litryn_frame_setup(frame_composition *f, const litryn_linebreak_result *breaks,
                                 const litryn_typesetting_report *shape, const paragraph_set *last,
                                 litryn_stage_count *work);
const litryn_paragraph_record *litryn_frame_record_at(void *user, size_t paragraph);
litryn_result litryn_frame_records(frame_composition *f);
litryn_result litryn_learn_turned(frame_composition *f, const litryn_paragraph_optimizer_request *q,
                                  const litryn_paragraph_interactive_options *options,
                                  litryn_stage_count *work);
#endif
#endif
