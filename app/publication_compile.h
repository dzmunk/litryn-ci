#ifndef LITRYN_PUBLICATION_COMPILE_H
#define LITRYN_PUBLICATION_COMPILE_H
#include "native_publication.h"
#include "native_scene_html.h"

/* The one complete-publication route. A frontend (Source, syntax, authored result)
 * goes in; a resolved graph and an immutable publication come out. Interactive and
 * standalone hosts both call this. It needs no journal, history, writer lease,
 * browser or session. Explicit execution: the caller establishes document trust
 * first, exactly as for document_evaluate. */

#define LITRYN_PUBLICATION_FAMILY_FACES 4
/* The family a document's text falls in with no `font-family` anywhere: a host's bundled faces,
 * when the document declares no \\font. A document declaring any uses those alone, so what
 * composes never depends on what else a host happens to hold. */
#define LITRYN_PUBLICATION_BASELINE_FAMILY "Tinos"
/* The family its code is set in with no `font-family` of its own: the release catalogue's, read
 * only for a document with code (litryn_font_catalogue_named). */
#define LITRYN_PUBLICATION_CODE_FAMILY "JetBrains Mono"

/* Shared by every host so a composed publication does not depend on which host ran. */
/* No fixed allowance for a publication (DEVELOPMENT "No artificial limits"): it is bounded by
 * memory, which refuses cleanly when an allocation really fails. */
#define LITRYN_PUBLICATION_STORAGE_BYTES SIZE_MAX
/* Nor for source: an open or edit only must not wrap a size. */
#define LITRYN_PUBLICATION_SOURCE_BYTES (SIZE_MAX - 1)
litryn_evaluated_limits litryn_publication_projection_limits(void);
litryn_raster_limits litryn_publication_resource_limits(void);
/* The problem an image file litryn_raster_image_create refused is (r its result): its JPEG's or
 * PNG's or TIFF's refusal as the graph maps it (litryn_publishing_jpeg_hint, _png_hint,
 * _tiff_hint), the memory problem
 * for the limits or a failed allocation, and NONE for a PDF's or an SVG's, whose readers give
 * their own reasons. */
litryn_publishing_hint litryn_publication_image_hint(litryn_raster_refusal why, litryn_result r);
/* The problem a project's font file is, read when it is opened or supplied, as composition reads
 * it (litryn_font_opentype_refusal): FONT_REFUSED where it holds no OpenType face with outlines,
 * FONT_COLOUR where its glyphs are colour or bitmaps, NONE where it can be used (a declared weight
 * or width outside a variable face's axes is the declaration's, located at composition). */
litryn_result litryn_publication_font_hint(const void *bytes, size_t length,
                                           litryn_publishing_hint *out);
/* The alpha outline a decode traced and its rows, for the bank (litryn_library_bank_supply_image,
 * _outline), where `wrap: outline` reads it; NULL and 0 for a picture with no alpha. Every host
 * that decodes a project's images supplies it with the file. */
const uint32_t *litryn_publication_outline(const litryn_raster_image *, size_t *rows);

/* Exact family from four explicit faces: regular, bold, italic, bold italic. A
 * face that cannot be read reports its index through failed; the bytes are copied
 * into the provider, which the caller destroys. */
litryn_result litryn_publication_fonts(litryn_allocator, const char *family,
                                       const char *const paths[LITRYN_PUBLICATION_FAMILY_FACES],
                                       size_t *failed, litryn_font_opentype **out);

/* A provider of a graph's declared faces, in declaration order, from the bytes its bank located.
 * A face standing in (litryn_publishing_font.stand_in) takes the bytes of `standing`'s face
 * nearest its weight and slant, the release's default family, and yields to a later family of the
 * text's list with a usable face (LANGUAGE "Problems and their stand-ins"); none refuses it. The
 * face that cannot be opened is reported through failed, and why through reason (a file that is no
 * usable font, a colour font, or a weight or width outside a variable face's axis). Identity is
 * caller-issued. */
litryn_result litryn_publication_declared_fonts(litryn_allocator, litryn_u64 identity,
                                                const litryn_publishing_view *,
                                                const litryn_library_bank *,
                                                const litryn_font_opentype *standing,
                                                size_t *failed, litryn_font_opentype_reason *reason,
                                                litryn_font_opentype **out);

/* Optional plan reuse. acquire fills one store per graph story, for the sizing pass
 * or the final pass; the caller owns the stores under its own memory cap. Without
 * reuse, stores stay unused and the route is the independent cold computation. */
typedef struct litryn_publication_stores
{
    void *user;
    litryn_result (*acquire)(void *, const litryn_publishing_view *, bool sizing,
                             litryn_paragraph_reuse **);
    bool reuse;
} litryn_publication_stores;

/* The pages the first pass of a compile set every target on (LANGUAGE §12), with the one measure
 * of each story's text then (PUBLISHING "The first pass's pages"); none while `known` is false.
 * Owned by whoever holds it. */
typedef struct litryn_publication_first_pages
{
    bool known;
    litryn_vector pages;    /* litryn_semantic_page, their texts in `names`. */
    litryn_vector measures; /* litryn_layout_unit, by story. */
    litryn_held_text names;
} litryn_publication_first_pages;

/* Frees what it holds and makes it none; idempotent. */
void litryn_publication_first_pages_release(litryn_publication_first_pages *);

typedef struct litryn_publication_compile_request
{
    litryn_document_request document; /* publishing and story are supplied by this route. */
    const litryn_syntax_tree *syntax;
    litryn_u64 publication;
    litryn_font_opentype *fonts;
    struct litryn_typesetting_harfbuzz_cache *shaping;     /* litryn_live_native_policy.shaping */
    struct litryn_hyphenation_liang_registry *hyphenation; /* ...native_policy.hyphenation */
    litryn_evaluated_limits projection;
    size_t storage_bytes;
    litryn_raster_image *const *resources;
    size_t resource_count;
    litryn_publication_stores stores;
    litryn_story_store *stories; /* Optional retained story results; NULL computes every story. */
    /* Borrowed at entry. Required to try the held first pass and undo it on a miss. */
    const litryn_story_store_mark *checkpoint;
    /* Optional kept shadows and glows; NULL computes every effect (native_scene.h). */
    litryn_effect_cache *effects;
    litryn_publication_reuse pages; /* See litryn_native_publication_request.pages. */
    size_t exact_pages;             /* See litryn_native_publication_request.exact_pages. */
    bool exact_set;                 /* See litryn_native_publication_request.exact_set. */
    size_t exact_from;              /* See litryn_native_publication_request.exact_from. */
    size_t exact_prefix;            /* See litryn_native_publication_request.exact_prefix. */
    size_t asked_from, asked_end;   /* See litryn_text_display_request.asked_from. */
    const size_t *exact_sources;    /* See litryn_native_publication_request.exact_sources. */
    size_t exact_source_count;
    size_t stop_passes;            /* See litryn_native_publication_request.stop_passes. */
    bool paragraph_edits_full;     /* See litryn_live_native_policy.paragraph_edits_full. */
    litryn_stage_work *work;       /* See litryn_live_native_policy.work. */
    litryn_record_ids *ids;        /* See litryn_live_native_policy.ids. */
    litryn_u64 authored_lineage;   /* See litryn_live_native_policy.authored_lineage. */
    litryn_document_change change; /* See litryn_native_publication_request.change. */
    /* Optional: the first pass's pages at `change.since`, every other input of the publication
     * since then the same. A repeated prepare or an edit that moves no line of that pass
     * can start with the second pass. If the hold fails, the compiler runs both. */
    const litryn_publication_first_pages *first_pages;
    /* Optional: the pages every target was set on when the references of the publication at
     * `change.since` settled (its report's settled_pages). Each pass with a table states against
     * them which entries' pages changed, so a realization driven from that publication reads only
     * those pages again (litryn_content_document_context.pages_changed). */
    const litryn_publication_first_pages *settled_pages;
    bool faces_kept;        /* See litryn_native_publication_request.faces_kept. */
    bool queries_elsewhere; /* See litryn_live_native_policy.queries_elsewhere. */
    /* Control: litryn_inspection_limits.part_regions of every story's capture; zero the default. */
    size_t inspection_part_regions;
    const litryn_library_bank *libraries; /* Optional: the bytes each \\use resolves to. */
    /* Optional occurrence counts of the caller's last ready composition. They are tried
     * first and kept only if that complete composition places every line with no spare
     * occurrence, the proof the sizing pass would give; otherwise it is discarded and the
     * ordinary route runs. Adds no outcome: only a cold caller leaves this NULL. */
    const unsigned *expected_counts;
    size_t expected_count;
    /* With them, where each page written in a paginate's text stood (litryn_publishing_
     * occurrences.after). The composition at those counts is kept only if its own layout puts
     * every such page at the same place. */
    const unsigned *expected_after;
    size_t expected_after_count;
    /* With them, what breaks made of the occurrences (litryn_publishing_occurrences.marks): kept
     * only if the composition's own layout gives the same marks. */
    const litryn_publishing_page_mark *expected_marks;
    size_t expected_mark_count;
    /* With them, each auto-size frame's text area (litryn_publishing_occurrences.grown): kept
     * only if each such frame's text takes exactly that area. With no flow, these alone are tried.
     */
    const int64_t *expected_grown;
    size_t expected_grown_count;
    /* With them, where each copy of a use of an artwork holding text written in text stood
     * (litryn_publishing_occurrences.places), when `expected_placed`: kept only if the composition
     * finds the same places. Without them a document with such uses is not speculated on unless
     * its counts or areas are. */
    const litryn_publishing_text_place *expected_places;
    size_t expected_place_count;
    bool expected_placed;
    /* Whether the caller's last ready composition stood objects written in text with a wrap
     * (litryn_native_flow_report.anchor_wraps): the first composition of each settling, beside
     * none, is then kept beside the settled one for the next (LANGUAGE "Text wrap"). Only reuse
     * reads it. */
    bool expected_wraps;
    /* The compile's own, for each composition of a settling; a caller leaves them false
     * (litryn_native_publication_request.wraps_settling, wraps_provisional). */
    bool wraps_settling, wraps_provisional;
    /* The compile's own, while it composes with `counted` (litryn_native_publication_request.
     * graph_counted); a caller leaves it false. */
    bool graph_counted;
    /* The compile's own, for each composition after its first; a caller leaves it NULL. The graph
     * the last one composed with, or NULL: of the same source at other counts, so the next graph
     * takes its text's items and numbers from it. Its holder's until the composition takes it. */
    litryn_publishing **passed;
    /* Optional: this exact source's graph as litryn_publishing_build_libraries gives it with no
     * occurrence counts, already built by the caller. The compile takes its result and zeroes
     * *minimum; NULL builds it. */
    litryn_publishing_report *minimum;
    /* Optional, in its place: this exact source's graph at the occurrences the speculation tries
     * first (litryn_publication_compile_expected), already built by the caller. The compile
     * composes with it, takes its result and zeroes *counted, and builds the minimum graph only
     * when that composition is not kept or a story has calls (LIVE_PUBLISHING "The
     * paragraph-local fast path"). */
    litryn_publishing_report *counted;
} litryn_publication_compile_request;

typedef enum litryn_publication_compile_stage
{
    LITRYN_PUBLICATION_COMPILE_GRAPH,  /* Minimum graph refused; see graph/origin. */
    LITRYN_PUBLICATION_COMPILE_SIZING, /* Continuing stories were being sized. */
    LITRYN_PUBLICATION_COMPILE_PRODUCE,
    LITRYN_PUBLICATION_COMPILE_READY
} litryn_publication_compile_stage;

/* Detached diagnostics, written on every return with valid arguments. */
typedef enum litryn_publication_speculation
{
    LITRYN_PUBLICATION_SPECULATION_NONE,
    LITRYN_PUBLICATION_SPECULATION_EXACT,    /* Expected counts proved exact: no sizing pass. */
    LITRYN_PUBLICATION_SPECULATION_REJECTED, /* Discarded with any estimate's, then sized. */
    /* Expected counts were not exact; the counts their composition implied were: no sizing
     * pass, one more composition. */
    LITRYN_PUBLICATION_SPECULATION_ESTIMATED
} litryn_publication_speculation;

/* An owned copy of pictures (litryn_publishing_pictures), `bytes` holding their spellings. */
typedef struct litryn_publication_pictures
{
    litryn_publishing_picture *items;
    size_t count, length;
    unsigned char *bytes;
    litryn_allocator allocator;
} litryn_publication_pictures;

/* Replaces `kept` with a copy of `pictures` (released first; empty when there are none). */
litryn_result litryn_publication_pictures_copy(litryn_allocator, const litryn_publishing_pictures *,
                                               litryn_publication_pictures *kept);

/* Frees them; idempotent. */
void litryn_publication_pictures_release(litryn_publication_pictures *);

typedef struct litryn_publication_compile_report
{
    litryn_publication_compile_stage stage;
    litryn_publication_speculation speculation;
    /* Compositions of the speculation that stopped once a story's lines were placed, which showed
     * its counts were not exact (litryn_native_publication_request.counts_exact). */
    unsigned speculation_stops;
    /* What a rejected speculation failed with; LITRYN_OK when only its counts were not exact. A
     * publication ready after a failure hides a fault: composing it whole found none. */
    litryn_result speculation_failure;
    litryn_publishing_outcome graph;
    litryn_authored_origin origin;           /* Refused declaration when graph is not READY. */
    litryn_publishing_hint hint;             /* The problem that refusal names, or none. */
    litryn_publishing_dependency dependency; /* Set when graph is DEPENDENCY; texts in `text`. */
    litryn_held_text text;
    size_t semantic_calls; /* Calls run to learn what the document finally holds. */
    /* Sized: some story grows through generated pages, or some frame grows with its text. */
    bool continuing;
    bool sized; /* flow.counts resolved a graph, or settled places or wraps did. */
    /* Compositions run until every page reference read where its target was set (LANGUAGE
     * §12): 1 when the text reads none, at most LITRYN_SEMANTIC_PAGE_PASSES. */
    unsigned page_passes;
    /* Paragraphs whose lines the compositions before the last searched: none when the first one's
     * pages were held. */
    size_t page_pass_searches;
    /* The first pass's pages, the host's to take for the next compile; and whether the request's
     * stood, so that the pass was not composed. */
    litryn_publication_first_pages first_pages;
    bool first_pages_held;
    /* The pages every target was set on when the references settled, the host's to take for the
     * next compile (litryn_publication_compile_request.settled_pages); none when no text read a
     * page. Its measures are none. */
    litryn_publication_first_pages settled_pages;
    /* Each page number read in text of a page whose numbering gives it none, found once the
     * references settle (LITRYN_SEMANTIC_UNLABELLED_PAGE): the first eight, and how many. */
    litryn_semantic_issue unlabelled[8];
    size_t unlabelled_count;
    /* Objects written in text with a wrap whose places did not settle in
     * LITRYN_PUBLISHING_WRAP_PASSES compositions (warning 4061): the last composition is kept;
     * `unsettled` is where the first that moved writes its wrap. */
    bool wraps_unsettled;
    litryn_authored_origin unsettled;
    /* Compositions run until those places held: 1 when nothing in text wraps. */
    unsigned wrap_passes;
    litryn_native_flow_report flow;
    litryn_native_publication_report produced;
    /* What Lua in text made, as the resolved graph drew it (LANGUAGE §5, §9): a host building
     * this revision's graph again draws them too. None when the text made none. */
    litryn_publication_pictures pictures;
} litryn_publication_compile_report;

/* Frees what a compile report owns (its flow counts, pictures and texts); idempotent. */
void litryn_publication_compile_report_release(litryn_publication_compile_report *);

typedef struct litryn_publication_compiled
{
    litryn_publishing *graph; /* Resolved occurrences; binds facts, preflight and proof. */
    litryn_native_publication *publication;
} litryn_publication_compiled;

/* The semantic index this compilation composed with: what reached calls produced when any could
 * produce something, otherwise the graph's own. Refusals, numbers and the outline all read this. */
const litryn_semantic_index *litryn_publication_semantics(const litryn_publication_compiled *);

/* Minimum graph, continuing-story sizing, resolved graph, production and the check
 * of the resolved counts against what was produced. Semantic refusal returns
 * INVALID_ARGUMENT or LIMIT with the report naming the stage. Failure preserves
 * *out. Source, authored and syntax stay alive for the graph's uses below. */
litryn_result litryn_publication_compile(litryn_allocator,
                                         const litryn_publication_compile_request *,
                                         litryn_publication_compiled *out,
                                         litryn_publication_compile_report *);
void litryn_publication_compiled_destroy(litryn_publication_compiled *);

/* The occurrences the speculation composes at first: the caller's last ready composition's
 * counts, written pages' places, marks, grown areas and, when expected_placed, text places, beside
 * no wraps. */
void litryn_publication_compile_expected(const litryn_publication_compile_request *,
                                         litryn_publishing_occurrences *out);

/* A composed scene's low-resolution warnings (LANGUAGE §12): one for each PNG or JPEG file that
 * a placement on a printing page shows at fewer than LITRYN_PUBLISHING_LOW_PPI pixels per inch
 * along an axis, in first-placement order, located at the \image of its lowest placement (a file
 * only a figure shows has a zero-length origin). `lowest[i]`, when given, is warning i's lowest
 * resolution, and `paths[i]` (optional) its file, the graph's, whole. At most `cap` are written;
 * *count is how many there are. */
litryn_result litryn_publication_resolution_warnings(const litryn_native_scene *,
                                                     const litryn_publishing *, litryn_allocator,
                                                     litryn_publishing_warning *warnings,
                                                     uint32_t *lowest, const char **paths,
                                                     size_t cap, size_t *count);

/* Preflight and, when output is non-NULL, proof bytes from the same bound scene.
 * A blocking preflight refuses proof rather than omitting content. pdf exports every
 * page and requires page == SIZE_MAX; otherwise page selects one standalone SVG page.
 * Failure preserves *report and *output. cap narrows the painter's output allowance. */
/* What an output is and where its refusals go. With output, a scene it cannot take refuses
 * (INVALID_ARGUMENT) with the first `cap` located reasons in problems[] and their number in
 * `count`, zero after a proof: for every format a drawn face whose licence lets no output carry its
 * outlines (litryn_native_scene_embedding), and for PDF/X-4 (`x4`, with pdf: OUTPUT
 * "PDF/X-4", a tool setting, made at `time`, seconds since 1970 UTC) also what X-4 cannot take
 * (litryn_native_scene_pdfx). X-4's warnings, which never refuse, go in warnings[] and
 * `warning_count`, also after a proof. */
typedef struct litryn_publication_output
{
    bool x4;
    int64_t time;
    /* The restricted faces the person holds a licence to embed, by their files' SHA-256s
     * (litryn_native_scene_embedding): `licensed_count` digests of 32 bytes. */
    const unsigned char *licensed;
    size_t licensed_count;
    litryn_native_output_problem *problems;
    size_t cap, count;
    litryn_native_pdfx_warning *warnings;
    size_t warning_cap, warning_count;
} litryn_publication_output;

/* `form` NULL is an ordinary PDF or SVG whose refusal records no reasons. uncompressed, with pdf,
 * writes its generated streams without compression (litryn_text_svg_limits.uncompressed), for
 * reading. problems writes a document with problems as it composes, each standing in (LANGUAGE
 * "Problems and their stand-ins"); without it its meaning's issues block it as preflight reports
 * them. */
litryn_result litryn_publication_proof(const litryn_native_scene *, const litryn_source *,
                                       const litryn_authored_result *, const litryn_publishing *,
                                       litryn_allocator, bool pdf, size_t page, size_t cap,
                                       litryn_publication_output *form, bool uncompressed,
                                       bool problems, litryn_native_preflight *report,
                                       litryn_vector *output);
/* The reflowable HTML of the scene (OUTPUT "HTML and EPUB"), preflighted as a proof is: refused
 * (INVALID_ARGUMENT) where the proof is, problems standing in alike; within `limit` bytes. Its
 * report is the caller's, as the proof's; `out` holds nothing on failure. `name` titles a document
 * with no title of its own. */
litryn_result litryn_publication_reflowable(const litryn_native_scene *, const litryn_source *,
                                            const litryn_authored_result *,
                                            const litryn_publishing *, litryn_allocator,
                                            bool problems, const char *name, size_t limit,
                                            litryn_native_preflight *report,
                                            litryn_native_html *out);
#endif
