#ifndef LITRYN_NATIVE_PRESENTATION_H
#define LITRYN_NATIVE_PRESENTATION_H
#include "chunk_driver.h"
#include "document_preview.h"
#include "evaluated_html.h"
#include "font_opentype.h"
#include "font_outline.h"
#include "litryn/vector.h"
#include "native_edit_capture.h"
#include "native_inspection.h"
#include "native_serialization.h"
#include "publishing_text.h"
#include "render_frame.h"
#include "source_text.h"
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

struct litryn_native_layout_inputs; /* native_layout_inputs.h */

typedef struct litryn_live_native_policy
{
    litryn_font_opentype *fonts; /* Immutable, initialized once; caller lifetime. */
    /* Optional: the release's maths face (LANGUAGE §7), added after a document's faces when it
     * holds maths; caller lifetime. Without it maths is refused where it stands. */
    litryn_font_resource math_font;
    /* Optional: called while math_font is empty and a document holding maths needs it, so a
     * host reads (a browser fetches) the face on first use; it fills math_font or leaves it
     * empty. */
    void (*load_math_font)(void *user);
    void *load_math_font_user;
    /* Optional: the release's font catalogue (font_catalogue.h), one slot a catalogue face, empty
     * until loaded; caller lifetime. Each family a document names joins its faces, after them, once
     * all the family's faces are loaded (docs/LANGUAGE.md "Font catalogue"). */
    litryn_font_resource *catalogue;
    /* Optional: called while a family a document names has empty slots, so a host reads (a
     * browser fetches) its files on first use; it fills that family's slots or leaves them empty.
     */
    void (*load_catalogue)(void *user, size_t family);
    void *load_catalogue_user;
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
    /* With publishing, borrowed for the call: where the story stands in it. It is composed on its
     * own pages alone (litryn_publishing_text_view), so every page and frame the capture is asked
     * for, tells `placed` and `on_layout`, reports or records is the text's own number. */
    const litryn_text_stand *stand;
    /* Optional, borrowed for the call: the index the story's text reads, evaluated by calls;
     * NULL reads the graph's. Its headings are what the presentation records as placed. */
    const struct litryn_semantic_index *semantics;
    size_t story_retention_bytes; /* Retained story results' bound; zero is the default. */
    litryn_paragraph_reuse *reuse;
    /* Optional, the caller's for every call: HarfBuzz buffers and each font's kerning facts
     * (typesetting_harfbuzz.h). NULL makes them for each layout. Answers never depend on it. */
    struct litryn_typesetting_harfbuzz_cache *shaping;
    /* Optional, the host's across calls: the hyphenation packs, read on first use
     * (hyphenation_liang.h); NULL, no language has any. */
    struct litryn_hyphenation_liang_registry *hyphenation;
    /* Optional remaining stage ceilings. A session takes only its inspection's part_regions. */
    const litryn_native_capture_limits *capture_limits;
    litryn_serialization_profile *serialization; /* Borrowed, opt-in request observation. */
    /* Borrowed, opt-in request observation: each stage's counted work (stage_work.h) is added to
     * it, a capture's layout and its own, whatever the outcome. NULL counts nothing. */
    litryn_stage_work *work;
    /* Borrowed: the session's record ids (litryn_record_ids), which the records a capture makes
     * take their ids from. NULL: every id is zero, as for a cold computation. */
    litryn_record_ids *ids;
    /* Optional, borrowed for the call: this story's last presentation, stopped or whole, whose
     * composition is the one the reuse store holds. Its display's pages are matched to the new
     * ones by signature (a pending page offers nothing); with verify_pages, a matched page whose
     * records differ refuses the capture (the independent check behind every page it lets be
     * reused). The evaluated view, editing targets, page semantics and snapshot chunks take their
     * records from it too. */
    const struct litryn_native_presentation *previous;
    /* The capture's number, its host's own: one names one presentation among all whose records it
     * compares (litryn_native_presentation.capture). Zero for none: nothing is then said to be the
     * same as in it. */
    litryn_u64 capture;
    litryn_allocator retention_allocator; /* Its own bound: exhausting it only reuses less. */
    /* Page chunks of inspection and editing records, which the story's next capture may share
     * instead of copying: it must outlive every presentation that may reference them (a story's
     * own allocator ends with its result). Zero: chunks use the capture's allocator and are never
     * shared. Their bytes are not charged to a story result. */
    litryn_allocator records_allocator;
    /* The allocator of the story's itemization chunks, when known to outlive the display.
     * Composition lines and the text they were made from can be held even when page records
     * cannot be shared. */
    litryn_allocator source_records;
    /* The session's authored lineage (litryn_visual_admission.lineage); zero keeps no answers. */
    litryn_u64 authored_lineage;
    /* Optional, with publishing: told where the story's lines stand before anything is drawn from
     * them (litryn_text_layout_request.placed), with its paragraphs' layout inputs. When it stops
     * the layout there the capture fails, its report's layout the stopped one's
     * (placement_stopped). */
    litryn_result (*placed)(void *user, const litryn_text_layout_report *,
                            const litryn_text_layout_placed *, struct litryn_native_layout_inputs *,
                            bool *go_on);
    void *placed_user;
    litryn_layout_unit hold_measure;
    /* A capture's exact pages, a set, every other page pending (PUBLISHING "Pending pages",
     * litryn_text_display_request.exact_pages and the fields of these names there): composition and
     * placement stay whole, while display, capture and inspection stop at the last line of the last
     * exact page. Zero: every page. A presentation that serializes itself captures every page. */
    size_t exact_pages;
    size_t exact_from;
    size_t exact_prefix;
    size_t asked_from, asked_end;
    const size_t *shared;
    size_t shared_count;
    /* Rechecking a retained story against its paint: its exact pages given, not decided,
     * borrowed for this capture only (litryn_text_display_request.exact_given). */
    bool exact_given;
    const bool *exact_pending;
    /* Optional, with exact_pages, borrowed for the call: byte offsets of the session's Source whose
     * pages are exact too (litryn_text_display_request.exact_sources). */
    const size_t *exact_sources;
    size_t exact_source_count;
    /* Optional: the layout continuation of a capture of this story with the same inputs, stopped
     * before the pages this one wants (litryn_native_presentation.continuation), borrowed for
     * the call. When the layout request may continue it, the capture continues it instead of
     * laying the text out again. Its display reads `previous`, the one its capture read. */
    litryn_text_layout_continuation *continuation;
    int publication_reuse; /* litryn_publication_reuse of complete sections; session owns it. */
    bool direct_story;
    bool update_sections; /* Private app render operation. */
    bool reuse_plans;     /* Opt-in immutable product backend; session owns the store. */
    bool flat_snapshot;   /* Snapshot 3 of a publication: same-build control. */
    /* A complete publication's output in one buffer, not by reference: same-build control. */
    bool one_buffer;
    bool glyph_runs; /* The editor's paint form: glyph runs, not one `<use>` per glyph. */
    /* Retained packet bytes kept between outputs, not made again from records when next needed
     * (litryn_native_publication_release_units): the same-build control. */
    bool keep_retained;
    /* With publishing, optional: the capture is of use only where it changes no line's place in
     * any composition of the story that reads other page values (PUBLISHING "The first pass's
     * pages"): one plain paragraph's records changed since `previous`, no target in it, and its
     * lines stand as they did at `hold_measure` (litryn_text_layout_request.hold). Otherwise it
     * fails as a stopped one does, before layout or once its lines are chosen. */
    bool hold_lines;
    /* The host moves no caret and hit-tests nothing on this presentation's indexes (the editor
     * worker: the inspection module does both from the packet; `litryn compile`: files alone are
     * made of them), so the arrow and word indexes and the inspection bounding tree are not
     * built. */
    bool queries_elsewhere;
    bool profile_optimizer;
    bool reference_search; /* Oracle control; no product route sets it. */
    bool verify_pages;
    /* The same-build control of the paragraph-local fast path (LITRYN_PARAGRAPH_EDITS=full): no
     * capture takes an edit as one paragraph's (litryn_paragraph_edit_outcome). */
    bool paragraph_edits_full;
    /* With exact_sources: the publication holds other texts
     * (litryn_text_display_request.sources_shared). */
    bool sources_shared;
    /* A stopped capture keeps its layout's continuation (litryn_native_presentation
     * .continuation), for a caller that holds it for the captures past its stop. */
    bool keep_continuation;
} litryn_live_native_policy;

/* The transition supplied to the capture, for reporting only. */
typedef enum litryn_paragraph_edit_outcome
{
    LITRYN_PARAGRAPH_EDIT_NONE,      /* No last capture of the story, or the control. */
    LITRYN_PARAGRAPH_EDIT_TAKEN,     /* Driven paragraphs kept the lines in place. */
    LITRYN_PARAGRAPH_EDIT_REBUILT,   /* The evaluated view was built afresh. */
    LITRYN_PARAGRAPH_EDIT_UNMAPPED,  /* No paragraph ranges from the driver. */
    LITRYN_PARAGRAPH_EDIT_UNCHANGED, /* No changed paragraph. */
    LITRYN_PARAGRAPH_EDIT_READS,     /* An input read by the story changed. */
    LITRYN_PARAGRAPH_EDIT_LINES,     /* Lines moved or their count changed. */
    LITRYN_PARAGRAPH_EDIT_PLACEMENT, /* The page count changed at equal line count. */
    LITRYN_PARAGRAPH_EDIT_OUTCOMES
} litryn_paragraph_edit_outcome;

/* The stages that reused records from the previous capture: each counted in the
 * snapshot's paragraphEdits after the splices, a bit of litryn_native_presentation.taken. */
typedef enum litryn_paragraph_stage
{
    LITRYN_PARAGRAPH_STAGE_TARGETS, /* Every other paragraph's editing targets taken. */
    LITRYN_PARAGRAPH_STAGE_PAGES,   /* A page's item signature was reused. */
    LITRYN_PARAGRAPH_STAGE_DISPLAY, /* A page's display signature taken unsigned. */
    /* The story's realization made by the driver from its last one (litryn_document_driven). */
    LITRYN_PARAGRAPH_STAGE_REALIZATION,
    /* The story's evaluated view taken but for the chunks made again (litryn_evaluated_report). */
    LITRYN_PARAGRAPH_STAGE_VIEW,
    /* The story's semantic lists made from the last capture's but for the paragraphs read again
     * (collect_semantics). */
    LITRYN_PARAGRAPH_STAGE_SEMANTICS,
    LITRYN_PARAGRAPH_STAGES
} litryn_paragraph_stage;

typedef enum litryn_native_phase
{
    LITRYN_NATIVE_SEMANTICS,
    LITRYN_NATIVE_LAYOUT,
    LITRYN_NATIVE_OUTLINES,
    LITRYN_NATIVE_INSPECTION,
    LITRYN_NATIVE_SERIALIZATION,
    LITRYN_NATIVE_READY
} litryn_native_phase;

/* Why a capture asked to leave pages pending captured every page instead (PUBLISHING "Pending
 * pages"): an exact page's output would read what the stop left out. */
typedef enum litryn_native_stop_refusal
{
    LITRYN_NATIVE_STOP_TAKEN = 0,
    /* A table's footer rows repeated on an exact page stand on a pending one. */
    LITRYN_NATIVE_STOP_REPEATED_ROWS,
    LITRYN_NATIVE_STOP_CAUSES
} litryn_native_stop_refusal;

typedef struct litryn_native_report
{
    litryn_native_phase phase;
    litryn_text_layout_report layout;
    litryn_evaluated_work projection;
    litryn_inspection_work inspection;
    size_t inspection_capture_visits, gap_visits;
    size_t edge_targets; /* litryn_native_edit_capture.edge_targets. */
    /* CPU microseconds of the worker's thread (litryn_native_cpu_now): semantic preview, shaping,
     * linebreak,
     * discovery, selection/replay, geometry, display capture, outlines, inspection, serialization.
     */
    litryn_u64 cpu_us[10];
    /* Its layout was a stopped capture's continued (litryn_live_native_policy.continuation). */
    bool layout_continued;
    litryn_font_outline_work bounds;
    size_t regions, query_bytes, packet_bytes, svg_bytes;
    size_t kept_units; /* Packet units serialization took from a retained publication's. */
    bool has_origin;
    litryn_authored_origin origin;
    /* Why layout refused the text there, when a hint names it (a split paragraph's). */
    litryn_publishing_hint hint;
    size_t stops_refused[LITRYN_NATIVE_STOP_CAUSES]; /* By cause; [0] unused. */
} litryn_native_report;

/* One placed figure or object of a story's text: where its line stands, or where it does apart from
 * its lines. Its paint is derived on every composition from the story source; it is never an object
 * in the document graph. */
typedef struct litryn_native_figure
{
    /* Local display line of its object's paragraph, or of the text its object is written in;
     * SIZE_MAX for one that stands apart whose line is on no page. */
    size_t line;
    size_t paragraph; /* That paragraph. */
    size_t ordinal;   /* How many figures before it take a number (not `anchored`). */
    litryn_quantity_length width, height;
    /* With `artwork` an \\artwork's name (or a drawn picture's key), held in its presentation's
     * names; else the SHA-256 of an image's file path in `digest`. */
    const char *resource;
    unsigned char digest[32];
    bool artwork;
    /* Its own options size it (litryn_text_paragraph.object_sized). */
    bool sized;
    /* An image's group: fit, content-align position (0 to 8) and `clip: bounds`. */
    unsigned fit, align;
    bool clip;
    /* An anchored visual (LANGUAGE §5), no \figure: it takes no figure number, tag or
     * editor figure. */
    bool anchored;
    /* An inline object (`anchor: inline`), in its line's text: its box's left edge, where its
     * cluster starts (paper-local, as its line's inline origin is), its bottom on the baseline.
     * `unplaced` on a pending page, whose lines have no clusters: listed for its number alone. */
    bool in_line, unplaced;
    litryn_layout_unit inline_start;
    /* An inline object in a turned table cell (`rotation`, LANGUAGE §8): its cluster's turn
     * (litryn_glyph_turn), by which its box, placed unturned on its line as above, stands turned
     * with its line's glyphs (place + axes(p - anchor)); all zero upright. */
    litryn_layout_unit axes[4], place[2], anchor[2];
    /* Its `x` and `y` (LANGUAGE §5), for one that stands in its lines: painted this far right and
     * down from the place above, which layout gave it without them; zero when unwritten. */
    litryn_layout_unit nudge[2];
    /* An object that stands apart from its lines (litryn_text_layout_object): its box's top left,
     * its nudge in it, in frame `frame`'s own coordinates on page `page`, whatever page its line
     * is on, both its text's numbers. `displaced` when that line is on no exact page or in another
     * frame than this one: its box is then `page_box` (left, top, right, bottom) as page `page`
     * shows it. */
    bool apart, displaced;
    litryn_text_page page;
    litryn_text_frame frame;
    litryn_layout_unit left, top, page_box[4];
    bool free; /* `anchor: free`. */
    /* A call made it (LANGUAGE §9): no source writes it, so the editor chooses it and changes
     * nothing of it (litryn_text_svg_scope.made). */
    bool made;
    /* An object in its line's text, in its line or in a margin beside it: its first logical byte,
     * where its Figure (an `alt:`) is read (litryn_text_svg_graphic.in_text). */
    bool in_text;
    size_t logical;
} litryn_native_figure;

/* One run of a story's text that is a link: its result-global logical bytes and where it goes,
 * either an external address (into the presentation's semantic bytes) or a document label. It
 * retains no authored handle, so it outlives the graph that resolved it. */
typedef struct litryn_native_link
{
    size_t tag; /* Its element in the presentation's tags. */
    size_t logical_start, logical_length;
    size_t uri, uri_length;
    const char *label; /* In its presentation's names; "" for an address. */
} litryn_native_link;

/* A maths object of the story's text (LANGUAGE §12): its Formula element and its TeX source,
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
    size_t line;       /* Local display line. */
    const char *label; /* In its presentation's names. */
} litryn_native_label;

/* A heading of the story as placed (LANGUAGE §8, running heads): its rank among the story's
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
    size_t parent; /* A tag of this story, or SIZE_MAX for its top level. */
    size_t key;
    size_t alt, alt_length;
    size_t language, language_length;
    /* For a figure's box: its local display line, in whose coordinates the box is, or under
     * `page_box` its text's own page, as whose the box is. */
    size_t line;
    litryn_layout_unit box[4];
    unsigned row_span, column_span; /* A table cell's (litryn_text_svg_tag). */
    size_t title, title_length;     /* An H's plain text in semantic_bytes, its bookmark's title. */
    bool continues; /* A P going on after a block inside its paragraph (litryn_text_svg_tag). */
    unsigned char role, level;
    bool has_alt;
    bool boxed, page_box;
    bool logical_key; /* Its key is where its text starts, not an order among its siblings. */
} litryn_native_tag;

/* A run of paragraphs sharing one paragraph box (LANGUAGE §6), as layout placed it: its box in
 * the presentation's boxes, its first and last placed lines in composition order (their
 * input_line), and how far its lines with text reach from their columns' left edges, for
 * `box-width: text` (text_left > text_right when none has text). */
typedef struct litryn_native_box_run
{
    size_t box;
    size_t first, last;
    litryn_layout_unit text_left, text_right;
    /* In a table's cell: its content's edges from its column's left edge, which the box spans in
     * place of the column; both zero outside tables. */
    litryn_layout_unit cell_left, cell_right;
} litryn_native_box_run;

/* One part a table paints (LANGUAGE §8): box `box` of the presentation's boxes at `rect` (left,
 * top, right, bottom on its page), in the column of local display line `line`, the table's first
 * placed line. A table's records are consecutive, in paint order. A rule's part spans its gradient
 * over `span`, the whole table's box (LANGUAGE §5); all zero for any other part. */
typedef struct litryn_native_table_paint
{
    size_t line, box;
    litryn_layout_unit rect[4], span[4];
} litryn_native_table_paint;

/* A line of a table's header or footer rows painted again where the table breaks (LANGUAGE
 * §8): display line `line` on page `page`, moved by the offsets, painted just before display line
 * `anchor` (a header row's, above its part's first row) or just after it (`after`: a footer row's,
 * below its part's last row). Paint only: generated, it has no caret, edit or reading order. */
typedef struct litryn_native_table_repeat
{
    size_t line, anchor;
    litryn_text_page page;
    litryn_layout_unit inline_offset, block_offset;
    bool after;
} litryn_native_table_repeat;

/* One paragraph's recorded placement inputs and composer floor, for explanation. */
typedef struct litryn_native_placement
{
    litryn_text_layout_placement composed;
    litryn_paragraph_keep keep;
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
    litryn_paragraph_edit_outcome paragraph_edit; /* How this capture took its edit. */
    unsigned taken; /* Bit k: stage k (litryn_paragraph_stage) took the last capture's. */
    /* Its capture's number (litryn_live_native_policy.capture), and that of the presentation it was
     * captured beside (litryn_live_native_policy.previous), whose pages and lines the two lists
     * below and its display's matches name; zero without one. */
    litryn_u64 capture, record_capture;
    /* Per page: the page of that presentation whose regions and cells this page's are copies of, or
     * SIZE_MAX. Empty when none is. */
    litryn_vector record_pages;
    /* Per line of its other pages: the line of that presentation whose regions and cells this
     * line's are, each moved alike, or SIZE_MAX. Empty when none is. */
    litryn_vector record_lines;
    /* Its snapshot chunks as last written (litryn_native_html_story.chunk_units): a unit per
     * chunk, NULL where unknown, each held. Filled at capture with the last presentation's units of
     * equal chunks, and whole once a publication has written it; made in `records`. */
    litryn_vector chunk_units;
    litryn_allocator records;
    /* Its snapshot context units as last written (litryn_native_html_story.context_units): the
     * first context of each (litryn_snapshot_context_firsts) and its unit, NULL where unknown, each
     * held. Filled at capture with the last presentation's units that write the same bytes, and
     * whole once a publication has written them; made in `records`. */
    litryn_vector context_firsts;
    litryn_vector context_units;
    /* Only a completed write can serve as the next capture's predecessor.
     * target_runs relates mapping targets to previous_write alone. */
    litryn_snapshot_written *previous_write, *written;
    litryn_vector target_runs;
    const litryn_source_text *source; /* Held once serialized. */
    litryn_vector html;
    /* litryn_publishing_problem: each paragraph set without lanes or a span it could not take,
     * where its text is written (LANGUAGE "Problems and their stand-ins"), marked on a page and a
     * frame as its text numbers them. */
    litryn_vector stand_ins;
    litryn_vector figures; /* litryn_native_figure in line order. */
    /* litryn_text_layout_object as written: where layout stood each object that stands apart from
     * its lines, and what the text on its page goes around it by. */
    litryn_vector objects;
    /* Per input paragraph, as its layout read it: its composer floor
     * (litryn_text_layout_placement); its keep and break before are its layout inputs'
     * (litryn_native_placements_get). */
    litryn_vector placed_composed;
    /* Its semantic lists' window (native_semantics.c): the records of the paragraphs being read,
     * empty once sealed in semantic_chunks; with no chunks, the
     * story's whole lists. Read them through litryn_native_semantics_lists. */
    litryn_vector links;          /* litryn_native_link. */
    litryn_vector formulas;       /* litryn_native_formula in logical order. */
    litryn_vector spans;          /* litryn_native_span in logical order. */
    litryn_vector semantic_bytes; /* What those records' offsets index. */
    litryn_vector tags;           /* litryn_native_tag in logical order. */
    /* Per paragraph its own tag (size_t, SIZE_MAX none) and the labels it carries (two strings in
     * names, "" for none), and the footnotes' Notes in the order their marks are read. */
    litryn_vector paragraph_tags, paragraph_labels, semantic_notes;
    /* The lists as the chunk driver holds them (chunk_driver.h): paragraph i's records are chunk
     * i of the realization's, counted in tags, links, spans, formulas, bytes and Notes, with what
     * it hands the next paragraph and its records, numbered relative to it. NULL when the
     * realization declares no chunks. */
    litryn_driver_sequence *semantic_chunks;
    litryn_vector labels;         /* litryn_native_label: each label's first placed line. */
    litryn_held_text names;       /* Labels and its figures' artworks, held whole. */
    litryn_vector headings;       /* litryn_native_heading of each placed heading, in order. */
    litryn_vector placed_tables;  /* litryn_native_heading of each table: its first placed line. */
    litryn_vector placed_figures; /* And of each figure, for lists of figures (LANGUAGE §8). */
    /* What each paragraph places, in paragraph order (native_page_targets.c), which the lists
     * above are put together from and a later capture keeps for the paragraphs it does not make
     * again; and the kinds they were read for. */
    litryn_vector placed_items;
    unsigned placed_forms;
    size_t semantic_paragraphs; /* How many paragraphs those lists were read from, not taken. */
    /* Paragraph boxes: the boxes its runs draw (litryn_paragraph_box), the runs
     * (litryn_native_box_run) and, per display line, one more than its run or zero (also on a page
     * whose lines are not placed, litryn_text_display_page_held: only the runs with a line on
     * another are kept). Empty when no paragraph has a box. A line standing apart from the boxes
     * (an object at its column's top or bottom, a margin note) is true in line_apart: a run's part
     * passes over it. */
    litryn_vector boxes, box_runs, line_runs, line_apart;
    /* The lists its boxes name (litryn_paragraph_box_translate), its own, so a retained
     * presentation's boxes outlive the typography that read them. */
    litryn_stop_table stops;
    /* Tables: their parts' paint (litryn_native_table_paint) and, per display line, one more than
     * the first record of the table it is the first placed line of, or zero. Empty without one. A
     * table with a line on a page whose lines are not placed has none. */
    litryn_vector table_paints, line_tables;
    litryn_vector table_repeats; /* litryn_native_table_repeat, by part and line. */
    /* Set when this capture, asked to stop, cannot: it is then made again whole. */
    litryn_native_stop_refusal stop_refused;
    /* A capture that stopped before its last page with a plan store: its layout's continuation
     * (litryn_text_layout_continue), for a capture of the same inputs past the stop. Its storage
     * is the capture's allocator's. NULL otherwise. */
    litryn_text_layout_continuation *continuation;
    /* Its layout continued a stopped capture's (litryn_live_native_policy.continuation). */
    bool layout_continued;
    /* Where they stand, as inspection bands (litryn_inspection_band, in line order): a point
     * there finds the repetition, read-only, and no caret. */
    litryn_vector table_bands;
    litryn_layout_unit table_measure; /* What tables resolve against: the narrowest column. */
    bool table_unequal;               /* Whether its columns are of more than one measure. */
    /* What a spanning table resolves against (LANGUAGE §8, `span`), litryn_layout_unit: [n] for
     * n columns side by side, the last all of the thread's columns, [0] the narrowest column; a
     * span past the frames' columns is all of them, and in frames of one column (one entry)
     * every span is the column. */
    litryn_vector table_spans;
    /* Its story's layout inputs per input paragraph (native_layout_inputs.c), for the story's next
     * capture: an edit of one range of paragraphs makes only the range's and its neighbours'
     * again. NULL without a publishing story. */
    struct litryn_native_layout_inputs *inputs;
    size_t language, language_length;  /* The story's own, in the semantic bytes. */
    const litryn_font_opentype *fonts; /* Identity for Writing plan reuse. */
    litryn_font_outline_work bounds;
    litryn_text_layout_report layout;
} litryn_native_presentation;

/* The publication's page and frame that display line `line` of a text standing at `stand` is set
 * on; SIZE_MAX for none. */
static inline size_t litryn_native_line_page(const litryn_text_display_view *d,
                                             const litryn_text_stand *stand, size_t line)
{
    return litryn_text_stand_page(stand,
                                  (litryn_text_page){litryn_text_display_line_page(d, line)});
}

static inline size_t litryn_native_line_frame(const litryn_text_display_view *d,
                                              const litryn_text_stand *stand, size_t line)
{
    return litryn_text_stand_frame(stand,
                                   (litryn_text_frame){litryn_text_display_line_frame(d, line)});
}

/* A presentation's placements, made when explained and never kept per capture: each paragraph's
 * from its layout's records and its view's paragraphs, whose mappings place its authored bytes. */
typedef struct litryn_native_placements
{
    const litryn_native_presentation *presentation;
    litryn_text_itemization_view items;
    size_t count; /* Zero: none. */
} litryn_native_placements;

litryn_result litryn_native_placements_get(const litryn_native_presentation *,
                                           litryn_native_placements *out);
/* Paragraph i's (below the count). */
litryn_native_placement litryn_native_placement_at(const litryn_native_placements *, size_t i);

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
                                                    bool initial_marker, bool verify,
                                                    litryn_stage_work *work,
                                                    litryn_native_html_parts *);
void litryn_native_presentation_destroy(litryn_native_presentation *);
#endif
