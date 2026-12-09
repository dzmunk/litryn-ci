#ifndef LITRYN_NATIVE_PRESENTATION_H
#define LITRYN_NATIVE_PRESENTATION_H
#include "document_preview.h"
#include "evaluated_html.h"
#include "font_opentype.h"
#include "font_outline.h"
#include "litryn/vector.h"
#include "native_edit_capture.h"
#include "native_inspection.h"
#include "native_serialization.h"
#include "render_frame.h"
#include "text_layout.h"

/* Per-stage ceilings. A complete-publication producer passes remaining allowances
 * across its children; the ordinary single-story/prose route uses these defaults.
 * Storage caps are stage-local and supplement the caller's shared live allocator. */
typedef struct litryn_native_capture_limits
{
    litryn_text_display_limits display;
    litryn_font_outline_limits outlines;
    litryn_forward_limits targets;
    litryn_native_gap_limits gaps;
    litryn_inspection_limits inspection;
    litryn_native_edit_limits edit;
} litryn_native_capture_limits;

litryn_native_capture_limits litryn_native_capture_default_limits(void);

typedef struct litryn_live_native_policy
{
    litryn_font_opentype *fonts; /* Immutable, initialized once; caller lifetime. */
    /* Optional: the release's maths face (LANGUAGE_12 §7), added after a document's faces when it
     * holds maths; caller lifetime. Without it maths is refused where it stands. */
    litryn_font_resource math_font;
    litryn_layout_unit measure, page_extent;
    /* Paper for uniform prose, borrowed for this call; NULL none. A publishing story
     * has its paper in the graph, so the source never supplies this value. */
    const litryn_page_box *page;
    /* Explicit selected-story presentation; NULL preserves uniform prose.
     * Borrowed original graph for this call. Authored layout, never Writing.
     * Paper and virtual unplaced-story measure derive from the graph, ignoring
     * the uniform measure/page_extent fallbacks. Text authority is story-owned:
     * direct_story requires this graph. */
    const litryn_publishing *publishing;
    size_t story;
    /* Optional, borrowed for the call: the index the story's text reads, evaluated by calls;
     * NULL reads the graph's. Its headings are what the presentation records as placed. */
    const struct litryn_semantic_index *semantics;
    size_t story_retention_bytes; /* Retained story results' bound; zero is the default. */
    litryn_paragraph_reuse *reuse;
    const litryn_native_capture_limits *capture_limits; /* Optional remaining stage ceilings. */
    litryn_paragraph_work_budget *search_budget;        /* Optional shared mutable allowance. */
    litryn_serialization_profile *serialization;        /* Borrowed, opt-in request observation. */
    /* Optional, borrowed for the call: this story's last presentation. Its display's pages are
     * matched to the new ones by signature; with verify_pages, a matched page whose records
     * differ refuses the capture (the independent check behind every page it lets be reused). */
    const struct litryn_native_presentation *previous;
    litryn_allocator retention_allocator; /* Its own bound: exhausting it only reuses less. */
    /* Page chunks of inspection and editing records, which the story's next capture may share
     * instead of copying: it must outlive every presentation that may reference them (a story's
     * own allocator ends with its result). Zero: chunks use the capture's allocator and are never
     * shared. Their bytes are not charged to a story result. */
    litryn_allocator records_allocator;
    int publication_reuse; /* litryn_publication_reuse of complete sections; session owns it. */
    /* The session's authored lineage (litryn_visual_admission.lineage); zero keeps no answers. */
    litryn_u64 authored_lineage;
    bool direct_story;
    bool update_sections; /* Private app render operation. */
    bool reuse_plans;     /* Opt-in immutable product backend; session owns the store. */
    bool flat_snapshot;   /* Snapshot 3 of a publication: same-build control. */
    bool glyph_runs;      /* The editor's paint form: glyph runs, not one `<use>` per glyph. */
    bool layout_only;     /* Capture only: layout report, no frame/outline/inspection/edit. */
    /* Called once with the laid-out display before a layout-only capture releases it, with each
     * paragraph's break before it (litryn_text_layout_frames.break_before; none without). */
    litryn_result (*on_layout)(void *user, const litryn_text_display *display,
                               const unsigned char *breaks, size_t break_count);
    void *on_layout_user;
    /* The host moves no caret and hit-tests nothing on this presentation's indexes (the editor
     * worker: the inspection module does both from the packet), so the arrow and word indexes
     * and the inspection bounding tree are not built. */
    bool queries_elsewhere;
    bool profile_optimizer;
    bool reference_search; /* Oracle control; no product route sets it. */
    bool refuse_overset;   /* litryn_text_layout_request.refuse_overset. */
    bool verify_pages;
} litryn_live_native_policy;

typedef enum litryn_native_phase
{
    LITRYN_NATIVE_SEMANTICS,
    LITRYN_NATIVE_LAYOUT,
    LITRYN_NATIVE_OUTLINES,
    LITRYN_NATIVE_INSPECTION,
    LITRYN_NATIVE_SERIALIZATION,
    LITRYN_NATIVE_READY
} litryn_native_phase;

typedef struct litryn_native_report
{
    litryn_native_phase phase;
    litryn_text_layout_report layout;
    litryn_evaluated_work projection;
    litryn_inspection_work inspection;
    size_t inspection_capture_visits, gap_visits;
    /* Host clock() microseconds (see native_timing.h): semantic preview, shaping, linebreak,
     * discovery, selection/replay, geometry, display capture, outlines, inspection, serialization.
     */
    litryn_u64 cpu_us[10];
    litryn_font_outline_work bounds;
    size_t regions, query_bytes, packet_bytes, svg_bytes;
    bool has_origin;
    litryn_authored_origin origin;
    /* Why layout refused the text there, when a hint names it (a split paragraph's). */
    litryn_publishing_hint hint;
} litryn_native_report;

/* One placed block figure: where layout put its line. Its paint is derived on every
 * composition from the story source; it is never an object in the document graph. */
typedef struct litryn_native_figure
{
    size_t line; /* Local display line of its object paragraph. */
    litryn_quantity_length width, height;
    /* An \\artwork's name, or the SHA-256 of an image's file path (32 bytes). */
    char resource[LITRYN_PUBLISHING_ID_BYTES];
    bool artwork; /* `resource` names an \\artwork. */
    /* An image's group: fit, content-align position (0 to 8) and `clip: bounds`. */
    unsigned fit, align;
    bool clip;
    /* An anchored visual (LANGUAGE_12 §5), no \figure: it takes no figure number, tag or
     * editor figure. */
    bool anchored;
    /* An inline object (`anchor: inline`), in its line's text: its box's left edge, where its
     * cluster starts (paper-local, as its line's inline origin is), its bottom on the baseline. */
    bool in_line;
    litryn_layout_unit inline_start;
    /* An inline object in a turned table cell (`rotation`, LANGUAGE_12 §8): its cluster's turn
     * (litryn_glyph_turn), by which its box, placed unturned on its line as above, stands turned
     * with its line's glyphs (place + axes(p - anchor)); all zero upright. */
    litryn_layout_unit axes[4], place[2], anchor[2];
    /* A margin note (`anchor: outside | inside`): its box's top left, paper-local, in the page
     * margin beside its anchor line. */
    bool margin;
    litryn_layout_unit margin_x, margin_y;
} litryn_native_figure;

/* One run of a story's text that is a link: its result-global logical bytes and where it goes,
 * either an external address (into the presentation's semantic bytes) or a document label. It
 * retains no authored handle, so it outlives the graph that resolved it. */
typedef struct litryn_native_link
{
    size_t tag; /* Its element in the presentation's tags. */
    size_t logical_start, logical_length;
    size_t uri, uri_length;
    char label[LITRYN_SEMANTIC_LABEL_BYTES];
} litryn_native_link;

/* A maths object of the story's text (LANGUAGE_12 §12): its Formula element and its TeX source,
 * semantic_bytes[text, + text_length), which the PDF reads it as. */
typedef struct litryn_native_formula
{
    size_t tag;
    size_t logical_start, logical_length;
    size_t text, text_length;
    bool display; /* An \\equation's: its MathML is display maths. */
} litryn_native_formula;

/* A run of the story's text read under an element of its own (litryn_text_svg_span): a Span in
 * another language than its paragraph's, or a footnote's mark under its Note's Lbl. */
typedef struct litryn_native_span
{
    size_t tag;
    size_t logical_start, logical_length;
} litryn_native_span;

/* The first placed line of what carries a label: where a reference to that label goes. */
typedef struct litryn_native_label
{
    size_t line; /* Local display line. */
    char label[LITRYN_SEMANTIC_LABEL_BYTES];
} litryn_native_label;

/* A heading of the story as placed (LANGUAGE_12 §8, running heads): its rank among the story's
 * entries in the index its text read, and its first line (local display line), never a page or
 * a handle, so a retained result keeps it: the story's key fixes both. */
typedef struct litryn_native_heading
{
    size_t rank, line;
} litryn_native_heading;

/* One structure element of a story, in logical order; offsets index the semantic bytes. Roles are
 * litryn_text_svg_role. Lists and items have no line of their own. */
typedef struct litryn_native_tag
{
    unsigned char role, level;
    size_t parent; /* A tag of this story, or SIZE_MAX for its top level. */
    size_t key;
    size_t alt, alt_length;
    bool has_alt;
    size_t language, language_length;
    bool boxed;
    size_t line; /* Local display line, for a figure's box. */
    litryn_layout_unit box[4];
    unsigned row_span, column_span; /* A table cell's (litryn_text_svg_tag). */
    bool continues; /* A P going on after a block inside its paragraph (litryn_text_svg_tag). */
    size_t title, title_length; /* An H's plain text in semantic_bytes, its bookmark's title. */
} litryn_native_tag;

/* A run of paragraphs sharing one paragraph box (LANGUAGE_12 §6), as layout placed it: its box in
 * the presentation's boxes, its first and last placed lines in composition order (their
 * input_line), and how far its lines with text reach from their columns' left edges, for
 * `box-width: text` (text_left > text_right when none has text). */
typedef struct litryn_native_box_run
{
    size_t box;
    size_t first, last;
    litryn_layout_unit text_left, text_right;
} litryn_native_box_run;

/* One part a table paints (LANGUAGE_12 §8): box `box` of the presentation's boxes at `rect` (left,
 * top, right, bottom on its page), in the column of local display line `line`, the table's first
 * placed line. A table's records are consecutive, in paint order. */
typedef struct litryn_native_table_paint
{
    size_t line, box;
    litryn_layout_unit rect[4];
} litryn_native_table_paint;

/* A line of a table's header or footer rows painted again where the table breaks (LANGUAGE_12
 * §8): display line `line` on page `page`, moved by the offsets, painted just before display line
 * `anchor` (a header row's, above its part's first row) or just after it (`after`: a footer row's,
 * below its part's last row). Paint only: generated, it has no caret, edit or reading order. */
typedef struct litryn_native_table_repeat
{
    size_t line, anchor, page;
    litryn_layout_unit inline_offset, block_offset;
    bool after;
} litryn_native_table_repeat;

/* One paragraph's recorded placement inputs and composer floor, for explanation. */
typedef struct litryn_native_placement
{
    litryn_text_layout_placement composed;
    litryn_publishing_flow_keep keep;
    unsigned char transition;
    bool generated;        /* No authored text mapping: an outline or marker line. */
    size_t source, length; /* First authored bytes this paragraph holds, if any. */
} litryn_native_placement;

typedef struct litryn_native_presentation
{
    litryn_render_frame *frame;
    litryn_native_inspection *inspection;
    litryn_forward_targets edits;
    litryn_visual_answers answers; /* Its Text admissions, for the story's next capture. */
    litryn_native_edit_capture interaction;
    litryn_page_semantics page_semantics; /* Empty without editing capture. */
    size_t reused_records; /* Pages whose regions and cells came from the last presentation. */
    /* Per page: the page of the last presentation, captured for publication record_publication,
     * whose regions and cells this page's are copies of, or SIZE_MAX. Empty when none is. */
    litryn_vector record_pages;
    /* Per line: the line of that presentation whose regions and cells this line's are, each moved
     * alike (both captures passed it on), or SIZE_MAX. Empty when none is. */
    litryn_vector record_lines;
    litryn_u64 record_publication;
    /* Its snapshot chunks as last written (litryn_native_html_story.chunk_bytes): bytes, size_t
     * cumulative ends and bool known per chunk. Filled at capture with the chunks equal to the last
     * presentation's, and whole once a publication has written it. */
    litryn_vector chunk_bytes, chunk_ends, chunk_known;
    litryn_vector source, html;
    litryn_vector figures;        /* litryn_native_figure in line order. */
    litryn_vector placements;     /* litryn_native_placement per input paragraph. */
    litryn_vector links, labels;  /* litryn_native_link, litryn_native_label. */
    litryn_vector formulas;       /* litryn_native_formula in logical order. */
    litryn_vector spans;          /* litryn_native_span in logical order. */
    litryn_vector headings;       /* litryn_native_heading of each placed heading, in order. */
    litryn_vector placed_tables;  /* litryn_native_heading of each table: its first placed line. */
    litryn_vector placed_figures; /* And of each figure, for lists of figures (LANGUAGE_12 §8). */
    litryn_vector semantic_bytes; /* What those records' offsets index. */
    litryn_vector tags;           /* litryn_native_tag in logical order. */
    litryn_vector line_tags;      /* size_t per display line; SIZE_MAX none. */
    /* Paragraph boxes: the boxes its runs draw (litryn_paragraph_box), the runs
     * (litryn_native_box_run) and, per display line, one more than its run or zero. Empty when
     * no paragraph has a box. */
    litryn_vector boxes, box_runs, line_runs;
    /* Tables: their parts' paint (litryn_native_table_paint) and, per display line, one more than
     * the first record of the table it is the first placed line of, or zero. Empty without one. */
    litryn_vector table_paints, line_tables;
    litryn_vector table_repeats; /* litryn_native_table_repeat, by part and line. */
    /* Where they stand, as inspection bands (litryn_inspection_band, in line order): a point
     * there finds the repetition, read-only, and no caret. */
    litryn_vector table_bands;
    litryn_layout_unit table_measure; /* What tables resolve against: the narrowest column. */
    /* What a spanning table resolves against (LANGUAGE_12 §8, `span`): [n] for n columns side by
     * side (2 to 16), [17] all of them, [0] the narrowest column; a span past the frames'
     * columns is all of them, and in frames of one column every span is the column. */
    litryn_layout_unit table_spans[18];
    size_t language, language_length;  /* The story's own, in the semantic bytes. */
    const litryn_font_opentype *fonts; /* Identity for Writing plan reuse. */
    litryn_font_outline_work bounds;
    litryn_text_layout_report layout;
} litryn_native_presentation;

/* Derives paint and semantics inside one checked producer operation, never by
 * cross-wiring two caller publications. Source copy is the exact live association.
 * The original evaluation source must remain alive through this construction.
 * Caller allocator must outlive the returned presentation. */
litryn_result
litryn_native_presentation_create(litryn_allocator, const litryn_document_result *,
                                  const litryn_source *, const litryn_syntax_tree *,
                                  const litryn_authored_result *, litryn_u64 publication,
                                  const litryn_live_native_policy *, litryn_evaluated_limits,
                                  size_t html_cap, const litryn_authored_edit_post_selection *,
                                  litryn_native_presentation *, litryn_native_report *);
/* Scene child construction: same checked producer through inspection/caret capture,
 * with no per-child source copy, packet, SVG or HTML. STORY admission.
 * The caller still owns evaluation/composition budgets across child producers. */
litryn_result
litryn_native_presentation_capture(litryn_allocator, const litryn_document_result *,
                                   const litryn_source *, const litryn_syntax_tree *,
                                   const litryn_authored_result *, litryn_u64 publication,
                                   const litryn_live_native_policy *, litryn_evaluated_limits,
                                   litryn_native_presentation *, litryn_native_report *);
/* Reacquire exact post-edit endpoints in this fresh child. Only the relocation
 * fields change; failure preserves output. Initial selection requires one real
 * direct root/story blank marker. No inferred inverse for generated content. */
litryn_result litryn_native_presentation_relocation(const litryn_native_presentation *,
                                                    const litryn_authored_edit_post_selection *,
                                                    bool initial_marker,
                                                    litryn_native_html_parts *);
void litryn_native_presentation_destroy(litryn_native_presentation *);
#endif
