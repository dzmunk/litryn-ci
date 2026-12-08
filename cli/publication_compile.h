#ifndef LITRYN_PUBLICATION_COMPILE_H
#define LITRYN_PUBLICATION_COMPILE_H
#include "native_publication.h"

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

/* Shared by every host so a composed publication does not depend on which host ran. */
/* No fixed allowance for a publication (ROADMAP D11): it is bounded by memory, which refuses
 * cleanly when an allocation really fails. */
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
 * The face that cannot be opened is reported through failed. Identity is caller-issued. */
litryn_result litryn_publication_declared_fonts(litryn_allocator, litryn_u64 identity,
                                                const litryn_publishing_view *,
                                                const litryn_library_bank *, size_t *failed,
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

typedef struct litryn_publication_compile_request
{
    litryn_document_request document; /* publishing and story are supplied by this route. */
    const litryn_syntax_tree *syntax;
    litryn_u64 publication;
    litryn_font_opentype *fonts;
    litryn_evaluated_limits projection;
    size_t storage_bytes;
    litryn_raster_image *const *resources;
    size_t resource_count;
    litryn_publication_stores stores;
    litryn_story_store *stories; /* Optional retained story results; NULL computes every story. */
    /* Optional kept shadows and glows; NULL computes every effect (native_scene.h). */
    litryn_effect_cache *effects;
    litryn_publication_reuse pages;       /* See litryn_native_publication_request.pages. */
    litryn_u64 authored_lineage;          /* See litryn_live_native_policy.authored_lineage. */
    bool queries_elsewhere;               /* See litryn_live_native_policy.queries_elsewhere. */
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
    /* Optional: this exact source's graph as litryn_publishing_build_libraries gives it with no
     * occurrence counts, already built by the caller. The compile takes its result and zeroes
     * *minimum; NULL builds it. */
    litryn_publishing_report *minimum;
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

typedef struct litryn_publication_compile_report
{
    litryn_publication_compile_stage stage;
    litryn_publication_speculation speculation;
    litryn_publishing_outcome graph;
    litryn_authored_origin origin;           /* Refused declaration when graph is not READY. */
    litryn_publishing_hint hint;             /* Removed spelling behind that refusal, if any. */
    litryn_publishing_dependency dependency; /* Set when graph is DEPENDENCY. */
    size_t semantic_calls; /* Calls run to learn what the document finally holds. */
    /* Sized: some story grows through generated pages, or some frame grows with its text. */
    bool continuing;
    bool sized; /* flow.counts resolved a graph. */
    /* Compositions run until every page reference read where its target was set (LANGUAGE_12
     * §12): 1 when the text reads none, at most LITRYN_SEMANTIC_PAGE_PASSES. */
    unsigned page_passes;
    litryn_native_flow_report flow;
    litryn_native_publication_report produced;
} litryn_publication_compile_report;

/* Frees what a compile report owns (its flow counts); idempotent. */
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

/* A composed scene's low-resolution warnings (LANGUAGE_12 §12): one for each PNG or JPEG file that
 * a placement on a printing page shows at fewer than LITRYN_PUBLISHING_LOW_PPI pixels per inch
 * along an axis, in first-placement order, located at the \image of its lowest placement (a file
 * only a figure shows has a zero-length origin). `lowest[i]`, when given, is warning i's lowest
 * resolution, and `paths[i]` (optional, LITRYN_PUBLISHING_PATH_BYTES each) its file. At most `cap`
 * are written; *count is how many there are. */
litryn_result litryn_publication_resolution_warnings(const litryn_native_scene *,
                                                     const litryn_publishing *, litryn_allocator,
                                                     litryn_publishing_warning *warnings,
                                                     uint32_t *lowest,
                                                     char (*paths)[LITRYN_PUBLISHING_PATH_BYTES],
                                                     size_t cap, size_t *count);

/* Preflight and, when output is non-NULL, proof bytes from the same bound scene.
 * A blocking preflight refuses proof rather than omitting content. pdf exports every
 * page and requires page == SIZE_MAX; otherwise page selects one standalone SVG page.
 * Failure preserves *report and *output. cap narrows the painter's output allowance. */
/* PDF/X-4 export (LIVE_PUBLISHING "PDF/X-4"), a tool setting: when the file is made (seconds since
 * 1970 UTC), and where its refusals go: with output, a scene X-4 cannot take refuses
 * (INVALID_ARGUMENT) with the first `cap` reasons in problems[] and their number in `count`
 * (litryn_native_scene_pdfx); zero after a proof. Its warnings, which never refuse, likewise in
 * warnings[] and `warning_count`, also after a proof. */
typedef struct litryn_publication_pdfx
{
    int64_t time;
    litryn_native_pdfx_problem *problems;
    size_t cap, count;
    litryn_native_pdfx_warning *warnings;
    size_t warning_cap, warning_count;
} litryn_publication_pdfx;

/* pdfx, with pdf, makes the PDF PDF/X-4; NULL the ordinary PDF. */
litryn_result litryn_publication_proof(const litryn_native_scene *, const litryn_source *,
                                       const litryn_authored_result *, const litryn_publishing *,
                                       litryn_allocator, bool pdf, size_t page, size_t cap,
                                       litryn_publication_pdfx *pdfx,
                                       litryn_native_preflight *report, litryn_vector *output);
#endif
