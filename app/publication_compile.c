#include "publication_compile.h"
#include "library.h"
#include "native_policy.h"
#include "platform.h"
#include "preview_policy.h"
#include "publication_unset.h"
#include <stdlib.h>
#include <string.h>

litryn_evaluated_limits litryn_publication_projection_limits(void)
{
    return (litryn_evaluated_limits){SIZE_MAX, SIZE_MAX, SIZE_MAX, 1000, SIZE_MAX};
}

litryn_raster_limits litryn_publication_resource_limits(void)
{
    /* No fixed ceiling on an image (DEVELOPMENT "No artificial limits"): decoding is bounded by the
     * memory it really gets, and refuses cleanly when an allocation fails. */
    return (litryn_raster_limits){.encoded_bytes = SIZE_MAX,
                                  .pixels = SIZE_MAX,
                                  .memory_bytes = SIZE_MAX,
                                  .dimension = UINT32_MAX};
}

const uint32_t *litryn_publication_outline(const litryn_raster_image *image, size_t *rows)
{
    const litryn_raster_view view = litryn_raster_image_view(image);
    /* As many rows as the picture shows (litryn_raster_view.outline). */
    *rows = view.outline ? (view.image_colour.orientation >= 5 ? view.width : view.height) : 0;
    return view.outline;
}

litryn_result litryn_publication_font_hint(const void *bytes, size_t length,
                                           litryn_publishing_hint *out)
{
    *out = LITRYN_PUBLISHING_HINT_FONT_REFUSED;
    if (!bytes || !length)
    {
        return LITRYN_OK;
    }
    const litryn_font_resource file = {.bytes = bytes, .length = length};
    litryn_font_opentype_reason reason = LITRYN_FONT_OPENTYPE_UNUSABLE;
    const litryn_result r = litryn_font_opentype_refusal(&file, &reason);
    if (r == LITRYN_ERROR_OUT_OF_MEMORY || r == LITRYN_ERROR_LIMIT)
    {
        return r;
    }
    *out = r != LITRYN_OK                          ? LITRYN_PUBLISHING_HINT_FONT_REFUSED
           : reason == LITRYN_FONT_OPENTYPE_USABLE ? LITRYN_PUBLISHING_HINT_NONE
           : reason == LITRYN_FONT_OPENTYPE_COLOUR ? LITRYN_PUBLISHING_HINT_FONT_COLOUR
                                                   : LITRYN_PUBLISHING_HINT_FONT_REFUSED;
    return LITRYN_OK;
}

litryn_publishing_hint litryn_publication_image_hint(litryn_raster_refusal why, litryn_result r)
{
    if (why.png != LITRYN_PNG_ADMITTED)
    {
        return litryn_publishing_png_hint(why.png);
    }
    if (why.jpeg != LITRYN_JPEG_ADMITTED)
    {
        return litryn_publishing_jpeg_hint(why.jpeg, why.header);
    }
    if (why.tiff != LITRYN_TIFF_ADMITTED)
    {
        return litryn_publishing_tiff_hint(why.tiff);
    }
    if (why.colour != LITRYN_IMAGE_COLOUR_ADMITTED)
    {
        return litryn_publishing_colour_hint(why.colour);
    }
    if (why.pdf != LITRYN_PDF_ADMITTED || why.svg != LITRYN_SVG_ADMITTED)
    {
        return LITRYN_PUBLISHING_HINT_NONE;
    }
    return r == LITRYN_ERROR_LIMIT || r == LITRYN_ERROR_OUT_OF_MEMORY
               ? LITRYN_PUBLISHING_HINT_IMAGE_MEMORY
               : LITRYN_PUBLISHING_HINT_NONE;
}

litryn_result litryn_publication_fonts(litryn_allocator allocator, const char *family,
                                       const char *const paths[LITRYN_PUBLICATION_FAMILY_FACES],
                                       size_t *failed, litryn_font_opentype **out)
{
    litryn_vector files[LITRYN_PUBLICATION_FAMILY_FACES] = {{0}};
    litryn_font_resource resources[LITRYN_PUBLICATION_FAMILY_FACES] = {{0}};
    litryn_result r = LITRYN_OK;
    *failed = SIZE_MAX;
    for (size_t i = 0; r == LITRYN_OK && i < LITRYN_PUBLICATION_FAMILY_FACES; ++i)
    {
        r = litryn_platform_read_file(allocator, paths[i], SIZE_MAX, files + i, NULL);
        if (r != LITRYN_OK)
        {
            *failed = i;
        }
        resources[i] = (litryn_font_resource){.bytes = files[i].data, .length = files[i].length};
    }
    if (r == LITRYN_OK)
    {
        r = litryn_font_opentype_create(
            allocator, 1, family, strlen(family), resources,
            (litryn_font_resource_limits){LITRYN_PUBLICATION_FAMILY_FACES, SIZE_MAX, SIZE_MAX},
            out);
    }
    for (size_t i = 0; i < LITRYN_PUBLICATION_FAMILY_FACES; ++i)
    {
        litryn_vector_destroy(files + i);
    }
    return r;
}

litryn_result litryn_publication_declared_fonts(litryn_allocator allocator, litryn_u64 identity,
                                                const litryn_u32 *numbers,
                                                const litryn_publishing_view *view,
                                                const litryn_library_bank *bank,
                                                const litryn_font_opentype *defaults,
                                                size_t *failed, litryn_font_opentype_reason *reason,
                                                litryn_font_opentype **out)
{
    *failed = SIZE_MAX;
    *reason = LITRYN_FONT_OPENTYPE_USABLE;
    /* One face per declaration, sized to them (DEVELOPMENT "No artificial limits"). */
    const size_t standing = defaults ? litryn_font_opentype_count(defaults) : 0;
    litryn_font_opentype_face *faces = NULL;
    if (!view->font_count || view->font_count > SIZE_MAX / sizeof(*faces) - standing)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t count = view->font_count + standing;
    litryn_result r = litryn_allocate(allocator, count * sizeof(*faces),
                                      _Alignof(litryn_font_opentype_face), (void **)&faces);
    if (r != LITRYN_OK)
    {
        return r;
    }
    for (size_t i = 0; r == LITRYN_OK && i < view->font_count; ++i)
    {
        const litryn_publishing_font *f = view->fonts + i;
        litryn_library_asset asset = {0};
        if (f->stand_in == LITRYN_PUBLISHING_HINT_NONE &&
            !litryn_library_bank_asset(bank, f->path, &asset))
        {
            *failed = i;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        faces[i] = (litryn_font_opentype_face){
            .family = f->family,
            .family_length = f->family_length,
            .weight = f->weight,
            .width = f->width,
            .style = f->italic ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE,
            .file = {.bytes = asset.bytes, .length = asset.length, .face_index = f->index}};
        faces[i].file.number = numbers ? numbers[i] : 0;
    }
    for (size_t i = 0; r == LITRYN_OK && i < standing; ++i)
    {
        r = litryn_font_opentype_face_at(defaults, i, &faces[view->font_count + i]);
        faces[view->font_count + i].file.number *= numbers != NULL;
    }
    r = r == LITRYN_OK ? litryn_font_opentype_create_faces(
                             allocator, identity, faces, count,
                             (litryn_font_resource_limits){SIZE_MAX, SIZE_MAX, SIZE_MAX}, out)
                       : r;
    /* A file that is not a usable font, found by opening each in turn. */
    for (size_t i = 0;
         r == LITRYN_ERROR_INVALID_ARGUMENT && i < view->font_count && *failed == SIZE_MAX; ++i)
    {
        litryn_font_opentype *alone = NULL;
        if (faces[i].file.bytes &&
            litryn_font_opentype_create_faces(allocator, identity, faces + i, 1,
                                              (litryn_font_resource_limits){1, SIZE_MAX, SIZE_MAX},
                                              &alone) == r)
        {
            /* A file that opens alone fails its declared weight or width. */
            *failed = i;
            const litryn_result why = litryn_font_opentype_refusal(&faces[i].file, reason);
            *reason = why != LITRYN_OK                         ? LITRYN_FONT_OPENTYPE_UNUSABLE
                      : *reason == LITRYN_FONT_OPENTYPE_USABLE ? LITRYN_FONT_OPENTYPE_AXIS
                                                               : *reason;
        }
        litryn_font_opentype_destroy(alone);
    }
    litryn_deallocate(allocator, faces, count * sizeof(*faces),
                      _Alignof(litryn_font_opentype_face));
    return r;
}

/* A graph built for the compile: its work, to the request's counts. */
static litryn_result flow_graph(litryn_allocator allocator,
                                const litryn_publication_compile_request *q,
                                const litryn_document_request *document,
                                const litryn_publishing_occurrences *counts,
                                litryn_publishing_report *out)
{
    return litryn_native_flow_graph(
        allocator, document, counts, q->libraries,
        q->paragraph_edits_full ? LITRYN_PUBLICATION_REUSE_OFF : q->pages, q->work, out);
}

/* What sizing asks of a publication: each text's plans, and kept paragraphs as its evaluation takes
 * them. */
static litryn_native_publication_request sizing_request(const litryn_publication_compile_request *q,
                                                        const litryn_document_request *document)
{
    return (litryn_native_publication_request){.document = *document,
                                               .syntax = q->syntax,
                                               .publication = q->publication,
                                               .fonts = q->fonts,
                                               .shaping = q->shaping,
                                               .hyphenation = q->hyphenation,
                                               .projection = q->projection,
                                               .capture = litryn_native_capture_default_limits(),
                                               .stories = q->stories,
                                               .pages = q->pages,
                                               .paragraph_edits_full = q->paragraph_edits_full,
                                               .fault = q->fault,
                                               .work = q->work,
                                               .ids = q->ids,
                                               .change = q->change,
                                               .faces_kept = q->faces_kept};
}

/* Size continuing stories on the minimum graph, then replace it with the resolved
 * one. Everything the sizing pass learned stays in the report for the caller. */
static litryn_result resolve_flow(litryn_allocator allocator,
                                  const litryn_publication_compile_request *q,
                                  litryn_document_request *document,
                                  const litryn_publishing_view *graph, litryn_publishing **minimum,
                                  litryn_publication_compile_report *report)
{
    const litryn_native_publication_request sizing = sizing_request(q, document);
    litryn_result r = litryn_native_publication_flow(allocator, &sizing, &report->flow);
    litryn_publishing_report resolved = {0};
    if (r == LITRYN_OK)
    {
        const litryn_publishing_occurrences counts = {.counts = report->flow.counts,
                                                      .count = report->flow.count,
                                                      .after = report->flow.after,
                                                      .after_count = report->flow.after_count,
                                                      .marks = report->flow.marks.marks,
                                                      .mark_count = report->flow.marks.count,
                                                      .grown = report->flow.grown,
                                                      .grown_count = report->flow.grown_count,
                                                      .places = report->flow.places,
                                                      .place_count = report->flow.place_count,
                                                      .anchor_wraps = graph->anchor_wraps,
                                                      .anchor_wrap_count =
                                                          graph->anchor_wrap_count};
        r = flow_graph(allocator, q, document, &counts, &resolved);
        if (r == LITRYN_OK && resolved.outcome != LITRYN_PUBLISHING_READY)
        {
            r = LITRYN_ERROR_LIMIT; /* The resolved counts did not build a graph. */
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_publishing_report_destroy(&resolved);
        return r;
    }
    litryn_publishing_destroy(*minimum);
    *minimum = resolved.result;
    document->document.publishing = resolved.result;
    litryn_held_text_destroy(&resolved.text);
    report->sized = true;
    return LITRYN_OK;
}

/* The publication on the document's graph; with `held`, only where that is what its flows show,
 * which `flow`, seeded with it, holds then as they do. */
static litryn_result
produce(litryn_allocator allocator, const litryn_publication_compile_request *q,
        const litryn_document_request *document, litryn_document_semantics *semantics,
        litryn_native_publication **publication, litryn_publication_compile_report *report,
        litryn_native_flow_report *flow, const litryn_publishing_occurrences *held)
{
    report->stage = LITRYN_PUBLICATION_COMPILE_PRODUCE;
    litryn_native_capture_limits capture = litryn_native_capture_default_limits();
    const litryn_native_edit_limits edit = capture.edit;
    /* The publication's own index answers for its texts. */
    capture.edit.without_movement = capture.edit.without_points = true;
    capture.inspection.part_regions = q->inspection_part_regions;
    const litryn_native_publication_request request = {
        .document = *document,
        .syntax = q->syntax,
        .publication = q->publication,
        .fonts = q->fonts,
        .shaping = q->shaping,
        .hyphenation = q->hyphenation,
        .projection = q->projection,
        .capture = capture,
        .scene = {.records = SIZE_MAX,
                  .visits = SIZE_MAX,
                  .storage_bytes = SIZE_MAX,
                  .inspection = capture.inspection,
                  .edit = edit,
                  .queries = q->queries},
        .storage_bytes = q->storage_bytes,
        .resources = q->resource_count ? q->resources : NULL,
        .resource_count = q->resource_count,
        .stories = q->stories,
        .pages = q->pages,
        .demand = q->demand,
        .exact_sources = q->exact_sources,
        .exact_source_count = q->exact_source_count,
        .shared = q->shared,
        .stop_passes = q->stop_passes,
        .paragraph_edits_full = q->paragraph_edits_full,
        .fault = q->fault,
        .work = q->work,
        .ids = q->ids,
        .effects = {.cache = q->effects, .verify = q->pages == LITRYN_PUBLICATION_REUSE_VERIFY},
        .change = q->change,
        .faces_kept = q->faces_kept,
        .graph_counted = q->graph_counted,
        .semantics = semantics,
        .anchors = flow ? flow->after : NULL,
        .anchor_count = flow ? flow->after_count : 0,
        .marks = flow ? &flow->marks : NULL,
        .held = held,
        .pages_assumed = q->pages_assumed};
    litryn_native_publication_report_release(&report->produced);
    return litryn_native_publication_create(allocator, &request, publication, &report->produced);
}

void litryn_publication_compile_expected(const litryn_publication_compile_request *q,
                                         litryn_publishing_occurrences *out)
{
    *out = (litryn_publishing_occurrences){.counts = q->expected_counts,
                                           .count = q->expected_count,
                                           .after = q->expected_after,
                                           .after_count = q->expected_after_count,
                                           .marks = q->expected_marks,
                                           .mark_count = q->expected_mark_count,
                                           .grown = q->expected_grown,
                                           .grown_count = q->expected_grown_count,
                                           .places = q->expected_placed ? q->expected_places : NULL,
                                           .place_count =
                                               q->expected_placed ? q->expected_place_count : 0};
}

/* Flows as a composition's placement showed them, owned: their counts, then the places of their
 * written pages, and their marks (litryn_native_flow_report); and the places it set the texts of
 * artworks in text at. */
typedef struct shown_flows
{
    litryn_allocator allocator;
    unsigned *counts;
    size_t count, after_count;
    litryn_native_page_marks marks;
    litryn_publishing_text_place *places;
    size_t place_count;
    litryn_allocator places_allocator;
} shown_flows;

static void shown_flows_release(shown_flows *f)
{
    if (f->counts)
    {
        litryn_deallocate(f->allocator, f->counts, (f->count + f->after_count) * sizeof(unsigned),
                          _Alignof(unsigned));
    }
    if (f->places)
    {
        litryn_deallocate(f->places_allocator, f->places, f->place_count * sizeof(*f->places),
                          _Alignof(litryn_publishing_text_place));
    }
    litryn_native_page_marks_release(&f->marks);
    *f = (shown_flows){0};
}

/* Takes them out of a report. */
static shown_flows shown_flows_take(litryn_native_flow_report *flow)
{
    const shown_flows taken = {.allocator = flow->counts_allocator,
                               .counts = flow->counts,
                               .count = flow->count,
                               .after_count = flow->after_count,
                               .marks = flow->marks,
                               .places = flow->places,
                               .place_count = flow->place_count,
                               .places_allocator = flow->places_allocator};
    flow->places = NULL;
    flow->place_count = 0;
    flow->counts = NULL;
    flow->after = NULL;
    flow->marks = (litryn_native_page_marks){.allocator = flow->counts_allocator};
    return taken;
}

/* `at` with these flows in place of its own, borrowed. */
static void shown_flows_at(const shown_flows *f, litryn_publishing_occurrences *at)
{
    at->counts = f->counts;
    at->count = f->count;
    at->after = f->counts ? f->counts + f->count : NULL;
    at->after_count = f->after_count;
    at->marks = f->marks.marks;
    at->mark_count = f->marks.count;
    at->places = f->places ? f->places : at->places;
    at->place_count = f->places ? f->place_count : at->place_count;
}

/* Whether a composition at `b` would be the one at `a`. */
static bool same_attempt(const litryn_publishing_occurrences *a,
                         const litryn_publishing_occurrences *b)
{
    return litryn_publishing_flows_equal(a, b) && a->place_count == b->place_count &&
           litryn_publishing_text_places_equal(a->places, b->places, a->place_count);
}

/* The sizes `at` has for what frames omit, on its graph, measured again where a text is not the
 * one the last composition set (litryn_native_publication_fits): *fitted, the caller's, NULL where
 * all of them stand. */
static litryn_result refit(litryn_allocator allocator, const litryn_publication_compile_request *q,
                           const litryn_document_request *minimum, litryn_publishing *graph,
                           const litryn_publishing_occurrences *at, int64_t **fitted)
{
    const size_t bytes = at->grown_count * sizeof(**fitted);
    litryn_result r = litryn_allocate(allocator, bytes, _Alignof(int64_t), (void **)fitted);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_document_request document = *minimum;
    document.document.publishing = graph;
    const litryn_native_publication_request sizing = sizing_request(q, &document);
    r = litryn_native_publication_fits(allocator, &sizing, at, *fitted);
    if (r != LITRYN_OK || !memcmp(*fitted, at->grown, bytes))
    {
        litryn_deallocate(allocator, *fitted, bytes, _Alignof(int64_t));
        *fitted = NULL;
    }
    return r;
}

/* One composition with the graph at `at`, `built` when that is it, else one built here, which may
 * be the very graph `minimum` reads. Exact: it is *out, one more holder of its graph, and `at` is
 * the report's. Otherwise nothing of it survives but, *estimated, what its placement showed the
 * flows to be instead, in *shown, which is the caller's. */
static litryn_result
speculate_at(litryn_allocator allocator, const litryn_publication_compile_request *q,
             const litryn_document_request *minimum, litryn_document_semantics *semantics,
             const litryn_publishing_occurrences *at, litryn_publishing *built, shown_flows *shown,
             bool *estimated, litryn_publication_compiled *out,
             litryn_publication_compile_report *report, bool *exact)
{
    *exact = false;
    *estimated = false;
    litryn_publishing_report resolved = {.outcome = LITRYN_PUBLISHING_READY,
                                         .result = built ? litryn_publishing_retain(built) : NULL};
    litryn_result r = built ? LITRYN_OK : flow_graph(allocator, q, minimum, at, &resolved);
    litryn_native_publication *publication = NULL;
    /* Seeded with what the graph is at, which each story composed here replaces with its own. */
    litryn_native_flow_report flow = {.failed = SIZE_MAX};
    r = r == LITRYN_OK ? litryn_native_flow_report_counts(&flow, allocator, at->counts, at->count,
                                                          at->after_count)
                       : r;
    if (r == LITRYN_OK && at->after_count)
    {
        memcpy(flow.after, at->after, at->after_count * sizeof(unsigned));
    }
    r = r == LITRYN_OK
            ? litryn_native_page_marks_set(&flow.marks, allocator, at->marks, at->mark_count)
            : r;
    r = r == LITRYN_OK ? litryn_native_flow_report_grown(&flow, at->grown, at->grown_count) : r;
    if (r == LITRYN_OK && resolved.outcome == LITRYN_PUBLISHING_READY)
    {
        litryn_document_request document = *minimum;
        document.document.publishing = resolved.result;
        litryn_publishing_view view;
        r = litryn_publishing_get(resolved.result, &view);
        if (r == LITRYN_OK)
        {
            r = produce(allocator, q, &document, semantics, &publication, report, &flow, at);
        }
        /* A story whose placed lines show another flow stopped there. */
        if (r != LITRYN_OK && report->produced.native.layout.placement_stopped)
        {
            ++report->speculation_stops;
            r = LITRYN_OK;
            *estimated = litryn_native_publication_flow_estimate_stopped(
                &view, report->produced.story, &report->produced.native.layout, flow.counts);
        }
        else if (r == LITRYN_OK)
        {
            const litryn_publishing_occurrences now = {.counts = flow.counts,
                                                       .count = flow.count,
                                                       .after = flow.after,
                                                       .after_count = flow.after_count,
                                                       .marks = flow.marks.marks,
                                                       .mark_count = flow.marks.count};
            *exact = litryn_native_publication_flow_exact(publication, &view, &flow) &&
                     litryn_native_publication_text_places_held(publication, &view) &&
                     litryn_publishing_flows_equal(&now, at);
            *estimated =
                !*exact && litryn_native_publication_flow_estimate(publication, &view, flow.counts);
            const litryn_publishing_text_place *found = NULL;
            size_t found_count = 0;
            litryn_native_publication_text_places(publication, &found, &found_count);
            r = *estimated ? litryn_native_flow_report_places(&flow, allocator, found, found_count)
                           : r;
            *estimated = *estimated && r == LITRYN_OK;
        }
        /* The places it held are the report's. */
        r = r == LITRYN_OK && *exact
                ? litryn_native_flow_report_places(&flow, allocator, view.places, view.place_count)
                : r;
        *exact = *exact && r == LITRYN_OK;
    }
    if (*exact)
    {
        litryn_native_flow_report_release(&report->flow);
        report->flow = flow; /* The report now owns its counts. */
        *out = (litryn_publication_compiled){resolved.result, publication};
        return LITRYN_OK;
    }
    if (*estimated)
    {
        *shown = shown_flows_take(&flow);
    }
    litryn_native_flow_report_release(&flow);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&resolved);
    litryn_native_publication_report_release(&report->produced);
    report->produced = (litryn_native_publication_report){0};
    return r;
}

/* The pages written in paginate text that the minimum graph holds: each flow it lays out (one
 * with no explicit frame) places all of its own once; at any counts as at the minimum ones. */
static size_t written_pages(const litryn_publishing_view *graph)
{
    size_t written = 0;
    for (size_t t = 0; t < graph->sequence_count; ++t)
    {
        if (graph->sequences[t].minimum)
        {
            written += graph->sequences[t].insertion_count;
        }
    }
    return written;
}

/* The compositions a speculation tries: at what the flows were, then each at what the placement of
 * the one before it showed them to be. A text overset at its last page shows the pages it would
 * take (litryn_native_publication_flow_estimate), too few where a break skips one of them, and only
 * one that has them all what it takes. */
enum
{
    SPECULATIONS = 4
};

/* An edit rarely changes a flow's pages, so compose once at the last ready counts, marks and places
 * of written pages. The same composition is what the ordinary route would produce after sizing
 * whenever those are exact, so success saves the whole sizing reflow. When they are not, its
 * placement says what they would rather be (a page more or one less, another page opened by a
 * break): composed again at those, it is accepted by the same check. Any other result is
 * discarded and the ordinary route runs, with nothing from these attempts surviving; except
 * that under verify a failure is the oracle's refusal and is returned in *failed. `graph` is the
 * minimum graph's view, or the view of `built`, the graph at the last ready counts
 * (litryn_publication_compile_expected), which the first attempt then composes with. */
static bool speculate(litryn_allocator allocator, const litryn_publication_compile_request *q,
                      const litryn_document_request *minimum, const litryn_publishing_view *graph,
                      litryn_document_semantics *semantics, litryn_publishing *built,
                      litryn_publication_compiled *out, litryn_publication_compile_report *report,
                      litryn_result *failed)
{
    const size_t count = graph->sequence_count;
    if (q->expected_count != count || (count && !q->expected_counts) ||
        q->expected_grown_count != graph->grown_count ||
        (graph->grown_count && !q->expected_grown) || (graph->text_uses && !q->expected_placed) ||
        (!count && !graph->grown_count && !graph->text_uses))
    {
        return false;
    }
    /* The last places of pages written in paginate text are tried with the counts; a different
     * number of such pages has no last places to try. */
    if (written_pages(graph) != q->expected_after_count ||
        (q->expected_after_count && !q->expected_after))
    {
        return false;
    }
    litryn_publishing_occurrences at;
    litryn_publication_compile_expected(q, &at);
    at.anchor_wraps = graph->anchor_wraps;
    at.anchor_wrap_count = graph->anchor_wrap_count;
    shown_flows last = {0}; /* What `at` borrows after the first. */
    litryn_result r = LITRYN_OK;
    litryn_publishing_report own = {0}; /* The graph at `at`, where none was given. */
    int64_t *fitted = NULL;
    if (at.grown_count)
    {
        r = built ? LITRYN_OK : flow_graph(allocator, q, minimum, &at, &own);
        litryn_publishing *graph_at = built ? built : own.result;
        r = r == LITRYN_OK && graph_at ? refit(allocator, q, minimum, graph_at, &at, &fitted) : r;
        /* A size that changed makes another graph. */
        built = fitted ? NULL : graph_at;
        at.grown = fitted ? fitted : at.grown;
    }
    bool exact = false;
    unsigned tried = 0;
    for (bool again = r == LITRYN_OK; again;)
    {
        shown_flows shown = {0};
        bool estimated = false;
        r = speculate_at(allocator, q, minimum, semantics, &at, tried ? NULL : built, &shown,
                         &estimated, out, report, &exact);
        ++tried;
        litryn_publishing_occurrences next = at;
        shown_flows_at(&shown, &next);
        again = r == LITRYN_OK && !exact && estimated && tried < SPECULATIONS &&
                !same_attempt(&next, &at);
        shown_flows_release(&last);
        last = shown;
        at = next;
    }
    shown_flows_release(&last);
    if (fitted)
    {
        litryn_deallocate(allocator, fitted, at.grown_count * sizeof(*fitted), _Alignof(int64_t));
    }
    litryn_publishing_report_destroy(&own);
    if (r != LITRYN_OK && q->pages == LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        *failed = r;
    }
    if (!exact)
    {
        report->stage = LITRYN_PUBLICATION_COMPILE_SIZING;
        report->speculation = LITRYN_PUBLICATION_SPECULATION_REJECTED;
        report->speculation_failure = r;
        return false;
    }
    report->sized = true;
    report->speculation =
        tried > 1 ? LITRYN_PUBLICATION_SPECULATION_ESTIMATED : LITRYN_PUBLICATION_SPECULATION_EXACT;
    report->stage = LITRYN_PUBLICATION_COMPILE_READY;
    return true;
}

/* A refusal's file, its texts held by the report whole, in place of any before. */
static litryn_result report_dependency(litryn_allocator allocator,
                                       litryn_publication_compile_report *report,
                                       const litryn_publishing_dependency *from)
{
    litryn_held_text_destroy(&report->text);
    litryn_held_text_init(&report->text, allocator);
    report->dependency = (litryn_publishing_dependency){0};
    return litryn_publishing_dependency_hold(&report->text, from, &report->dependency);
}

/* A use of an artwork holding text written in text shows that text in each copy layout placed
 * (litryn_publishing_text_place): the composition at hand found where, the graph built with
 * those places composes each copy's text as the use's repeated text there, and that composition
 * must find the same places, its object standing where it stood (the text it adds moves no other
 * line). It replaces the graph and publication; the places are the report's. */
static litryn_result
settle_places(litryn_allocator allocator, const litryn_publication_compile_request *q,
              litryn_document_request *document, litryn_publishing **graph_owner,
              litryn_publishing_view *graph, litryn_document_semantics *semantics,
              litryn_native_publication **publication, litryn_publication_compile_report *report)
{
    const litryn_publishing_text_place *found = NULL;
    size_t count = 0;
    litryn_native_publication_text_places(*publication, &found, &count);
    litryn_result r = litryn_native_flow_report_places(&report->flow, allocator, found, count);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_publishing_occurrences at = {.counts = report->flow.counts,
                                              .count = report->flow.count,
                                              .after = report->flow.after,
                                              .after_count = report->flow.after_count,
                                              .marks = report->flow.marks.marks,
                                              .mark_count = report->flow.marks.count,
                                              .grown = report->flow.grown,
                                              .grown_count = report->flow.grown_count,
                                              .places = report->flow.places,
                                              .place_count = report->flow.place_count,
                                              .anchor_wraps = graph->anchor_wraps,
                                              .anchor_wrap_count = graph->anchor_wrap_count};
    litryn_publishing_report placed = {0};
    r = flow_graph(allocator, q, document, &at, &placed);
    if (r == LITRYN_OK && placed.outcome != LITRYN_PUBLISHING_READY)
    {
        /* Refused where the graph with those places refuses, as the minimum graph is. */
        report->graph = placed.outcome;
        report->origin = placed.origin;
        report->hint = placed.hint;
        const litryn_result held = report_dependency(allocator, report, &placed.dependency);
        report->stage = LITRYN_PUBLICATION_COMPILE_GRAPH;
        r = held != LITRYN_OK ? held : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view view;
    r = r == LITRYN_OK ? litryn_publishing_get(placed.result, &view) : r;
    litryn_native_publication *again = NULL;
    if (r == LITRYN_OK)
    {
        litryn_document_request with = *document;
        with.document.publishing = placed.result;
        r = produce(allocator, q, &with, semantics, &again, report, NULL, NULL);
    }
    if (r == LITRYN_OK && !litryn_native_publication_text_places_held(again, &view))
    {
        /* Located at the first use whose copy moved (or the first counted, when one is new). */
        const litryn_publishing_text_place *now = NULL;
        size_t now_count = 0;
        litryn_native_publication_text_places(again, &now, &now_count);
        size_t first = 0;
        while (first < now_count && first < view.place_count &&
               litryn_publishing_text_places_equal(&now[first], &view.places[first], 1))
        {
            ++first;
        }
        const size_t use = first < view.place_count ? view.places[first].placement
                           : first < now_count      ? now[first].placement
                                                    : SIZE_MAX;
        report->graph = LITRYN_PUBLISHING_GEOMETRY;
        report->hint = LITRYN_PUBLISHING_HINT_TEXT_PLACE;
        report->origin = use < view.placement_count ? view.placements[use].artwork_origin
                                                    : (litryn_authored_origin){0};
        report->stage = LITRYN_PUBLICATION_COMPILE_GRAPH;
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r != LITRYN_OK)
    {
        litryn_native_publication_destroy(again);
        litryn_publishing_report_destroy(&placed);
        return r;
    }
    litryn_native_publication_destroy(*publication);
    litryn_publishing_destroy(*graph_owner);
    *publication = again;
    *graph_owner = placed.result;
    document->document.publishing = placed.result;
    litryn_held_text_destroy(&placed.text);
    *graph = view;
    report->sized = true;
    return LITRYN_OK;
}

/* What the document finally holds as `*out`, NULL where its text calls no command
 * (litryn_document_semantics_collect), taken as far as it stands from what this compile's last
 * composition collected, else the caller's last. Verified, it is collected from nothing too. */
static litryn_result collect(litryn_allocator allocator,
                             const litryn_publication_compile_request *q,
                             const litryn_document_request *document,
                             litryn_document_semantics **out)
{
    const litryn_document_semantics *last =
        q->gathered && *q->gathered ? *q->gathered : q->collected;
    last = q->pages == LITRYN_PUBLICATION_REUSE_OFF ? NULL : last;
    litryn_result r = litryn_document_semantics_collect(allocator, document, last, out);
    if (r == LITRYN_OK && last && q->pages == LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        litryn_document_semantics *cold = NULL;
        r = litryn_document_semantics_collect(allocator, document, NULL, &cold);
        const bool same = !*out == !cold && (!cold || litryn_document_semantics_equal(*out, cold));
        litryn_document_semantics_release(cold);
        r = r == LITRYN_OK && !same ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        if (r != LITRYN_OK)
        {
            litryn_document_semantics_release(*out);
            *out = NULL;
        }
    }
    if (*out && q->gathered)
    {
        litryn_document_semantics_release(*q->gathered);
        *q->gathered = litryn_document_semantics_retain(*out);
    }
    return r;
}

/* What the route reads of the minimum graph before it composes, which the graph at any counts
 * gives as well (litryn_publication_compile_request.counted): whether a story with calls needs
 * document semantics, whether a flow continues, the uses of artworks holding text, and the pages
 * written in paginate text. Each is a source's: semantics read the source stories, the counts
 * add pages and their frames, and written_pages counts what the minimum graph places. */
static bool counted_reads_equal(const litryn_publishing *a, const litryn_publishing *b)
{
    litryn_publishing_view x;
    litryn_publishing_view y;
    return litryn_publishing_get(a, &x) == LITRYN_OK && litryn_publishing_get(b, &y) == LITRYN_OK &&
           !litryn_publishing_semantics(a)->calls == !litryn_publishing_semantics(b)->calls &&
           x.sequence_count == y.sequence_count && x.grown_count == y.grown_count &&
           x.text_uses == y.text_uses && x.anchor_wrap_count == y.anchor_wrap_count &&
           written_pages(&x) == written_pages(&y);
}

/* Under verify, what the counted graph `built` stands for: the minimum graph, whose texts' calls
 * make `semantics` as well. A difference is the oracle's refusal. */
static litryn_result counted_verify(litryn_allocator allocator,
                                    const litryn_publication_compile_request *q,
                                    const litryn_document_request *document,
                                    const litryn_publishing *built,
                                    const litryn_document_semantics *semantics)
{
    litryn_publishing_report minimum = {0};
    litryn_document_semantics *cold = NULL;
    litryn_result r = litryn_preview_graph_composing(
        allocator, document->document.source, document->document.source_id,
        document->document.authored, NULL, q->libraries, document->document.book,
        !document->untrusted, document->document.lua_values, NULL, NULL, &minimum);
    bool same = r == LITRYN_OK && minimum.outcome == LITRYN_PUBLISHING_READY &&
                counted_reads_equal(minimum.result, built);
    if (same)
    {
        litryn_document_request with = *document;
        with.document.publishing = minimum.result;
        r = litryn_document_semantics_collect(allocator, &with, NULL, &cold);
        same = !cold == !semantics && (!cold || litryn_document_semantics_equal(cold, semantics));
    }
    litryn_document_semantics_release(cold);
    litryn_publishing_report_destroy(&minimum);
    return r == LITRYN_OK && !same ? LITRYN_ERROR_INVALID_ARGUMENT : r;
}

/* The speculation with the caller's graph at the last ready counts (`built`, borrowed), standing
 * for the minimum graph: true when its composition is kept, as *out, which holds its graph.
 * What its text's calls make is collected on it, the same at any counts. Pictures they draw are
 * read by a graph of their own: none is then tried here, and report->drew says so. Under verify
 * the minimum graph is built as well, and a difference in what the route reads of it is the
 * oracle's refusal in *failed. */
static bool speculate_counted(litryn_allocator allocator,
                              const litryn_publication_compile_request *q,
                              const litryn_document_request *document, litryn_publishing *built,
                              litryn_publication_compiled *out,
                              litryn_publication_compile_report *report, litryn_result *failed)
{
    litryn_publishing_view graph;
    litryn_document_semantics *semantics = NULL;
    litryn_document_request with = *document;
    with.document.publishing = built;
    bool kept = litryn_publishing_get(built, &graph) == LITRYN_OK &&
                collect(allocator, q, &with, &semantics) == LITRYN_OK;
    litryn_document_semantics_read(&with.document, semantics, q->collected);
    const bool drew = with.document.pictures != NULL;
    kept = kept && !drew;
    if (kept && q->pages == LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        *failed = counted_verify(allocator, q, document, built, semantics);
        kept = *failed == LITRYN_OK;
    }
    if (kept)
    {
        report->graph = LITRYN_PUBLISHING_READY;
        report->stage = LITRYN_PUBLICATION_COMPILE_SIZING;
        report->continuing = graph.sequence_count != 0 || graph.grown_count != 0;
        litryn_publication_compile_request taking = *q;
        taking.graph_counted = true;
        kept = (report->continuing || graph.text_uses) &&
               speculate(allocator, &taking, &with, &graph, semantics, built, out, report, failed);
    }
    litryn_document_semantics_release(semantics);
    if (!kept)
    {
        *report =
            (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX},
                                                .drew = drew,
                                                .speculation = report->speculation,
                                                .speculation_stops = report->speculation_stops,
                                                .speculation_failure = report->speculation_failure};
    }
    return kept;
}

/* What a composition leaves the next one of its compile (litryn_publication_compile_request
 * .passed): the graph it composed with, or NULL, and whether that is the one the speculation would
 * build first, at the last ready counts beside no wraps and with no picture a call drew. */
typedef struct litryn_publication_passed
{
    litryn_publishing *graph;
    bool counted;
} litryn_publication_passed;

/* Lets a composition go before the next one, and its report, all but its graph. The control
 * (paragraph_edits_full) builds each composition's own. */
static void pass_over(const litryn_publication_compile_request *q, litryn_publication_compiled *out,
                      litryn_publication_compile_report *report)
{
    litryn_publishing_view graph;
    const bool counted = report->speculation == LITRYN_PUBLICATION_SPECULATION_EXACT &&
                         !report->drew && !q->paragraph_edits_full &&
                         litryn_publishing_get(out->graph, &graph) == LITRYN_OK &&
                         !graph.anchor_wrap_count;
    litryn_publishing_destroy(q->passed->graph);
    *q->passed = (litryn_publication_passed){out->graph, counted};
    out->graph = NULL;
    litryn_publication_compiled_destroy(out);
    litryn_publication_compile_report_release(report);
}

/* One composition of the whole publication with a page table, its text going around the objects
 * in text with a wrap where `wraps` stand them (none on the first): sizing and production read the
 * same values, so a paginate's page count follows the text those values make. */
static litryn_result
compose_once(litryn_allocator allocator, const litryn_publication_compile_request *q,
             const litryn_semantic_pages *pages, const litryn_publishing_occurrences *wraps,
             litryn_publication_compiled *out, litryn_publication_compile_report *report)
{
    *report = (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX}};
    litryn_document_request document = q->document;
    document.document.story = 0;
    document.document.pages = pages;
    litryn_result failed = LITRYN_OK;
    /* The graph the caller built for the first composition, at the counts the speculation tries,
     * else the one the composition before this composed with. */
    litryn_publication_passed left = *q->passed;
    *q->passed = (litryn_publication_passed){0};
    if (q->counted && q->counted->result)
    {
        left = (litryn_publication_passed){q->counted->result, true};
        *q->counted = (litryn_publishing_report){0};
    }
    litryn_publishing *built = left.graph;
    const bool counted = built && left.counted && !wraps;
    if (counted && speculate_counted(allocator, q, &document, built, out, report, &failed))
    {
        litryn_publishing_destroy(built);
        return LITRYN_OK;
    }
    litryn_publishing_report minimum = {0};
    litryn_result r = LITRYN_OK;
    if (q->minimum && q->minimum->result && !wraps)
    {
        minimum = *q->minimum;
        *q->minimum = (litryn_publishing_report){0};
    }
    else
    {
        /* Even a rejected count, or an earlier pass's graph, was built from this authored
         * result. Borrow its items until the minimum graph has taken its own references. */
        litryn_document_request seed = document;
        seed.document.publishing = built;
        seed.document.pictures = NULL;
        r = flow_graph(allocator, q, &seed, wraps, &minimum);
    }
    litryn_publishing_destroy(built);
    if (r != LITRYN_OK)
    {
        return r;
    }
    report->graph = minimum.outcome;
    report->origin = minimum.origin;
    report->hint = minimum.hint;
    if (minimum.outcome != LITRYN_PUBLISHING_READY)
    {
        const litryn_result held = report_dependency(allocator, report, &minimum.dependency);
        litryn_publishing_report_destroy(&minimum);
        return held != LITRYN_OK ? held : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing *graph_owner = minimum.result;
    document.document.publishing = graph_owner;
    litryn_publishing_view graph;
    report->stage = LITRYN_PUBLICATION_COMPILE_SIZING;
    r = litryn_publishing_get(graph_owner, &graph);
    report->continuing = r == LITRYN_OK && (graph.sequence_count != 0 || graph.grown_count != 0);
    /* Before any story composes: each reads numbers and references across all of them. */
    litryn_document_semantics *semantics = NULL;
    if (r == LITRYN_OK)
    {
        r = collect(allocator, q, &document, &semantics);
        litryn_document_semantics_read(&document.document, semantics, q->collected);
        report->drew = document.document.pictures != NULL;
    }
    /* What Lua in text made is drawn as source's visuals are (LANGUAGE §5, §9): the graph is
     * read once more with it, and every graph composing the document after draws it too. Its
     * calls are not run again: what they made is known, so no further reading can change it. */
    if (r == LITRYN_OK && document.document.pictures)
    {
        litryn_publishing_report drawn = {0};
        r = flow_graph(allocator, q, &document, wraps, &drawn);
        if (r == LITRYN_OK)
        {
            litryn_publishing_destroy(graph_owner);
            graph_owner = drawn.result;
            document.document.publishing = graph_owner;
            r = litryn_publishing_get(graph_owner, &graph);
        }
    }
    /* With the caller's counted graph the speculation has run, unless calls drew. */
    if (r == LITRYN_OK && (!counted || report->drew) && (report->continuing || graph.text_uses) &&
        speculate(allocator, q, &document, &graph, semantics, NULL, out, report, &failed))
    {
        litryn_document_semantics_release(semantics);
        litryn_publishing_destroy(graph_owner);
        return LITRYN_OK;
    }
    /* A verified speculation that failed is reported only when the complete route composes: a
     * document that route refuses is refused there, located as a cold compile locates it. */
    document.document.publishing = graph_owner;
    if (r == LITRYN_OK && report->continuing)
    {
        r = resolve_flow(allocator, q, &document, &graph, &graph_owner, report);
        if (r == LITRYN_OK)
        {
            r = litryn_publishing_get(graph_owner, &graph);
        }
    }
    litryn_native_publication *publication = NULL;
    if (r == LITRYN_OK)
    {
        r = produce(allocator, q, &document, semantics, &publication, report, NULL, NULL);
        if (r == LITRYN_OK && graph.text_uses &&
            !litryn_native_publication_text_places_held(publication, &graph))
        {
            r = settle_places(allocator, q, &document, &graph_owner, &graph, semantics,
                              &publication, report);
        }
        if (r == LITRYN_OK && report->continuing)
        {
            r = litryn_native_publication_flow_check(publication, &graph, &report->flow);
        }
        if (r == LITRYN_OK && report->sized)
        {
            /* Production replays the plans sizing searched: the search reported is sizing's. */
            litryn_native_search_work_add(&report->produced.total.layout, &report->flow.search);
        }
    }
    litryn_document_semantics_release(semantics);
    r = r == LITRYN_OK ? failed : r;
    if (r != LITRYN_OK)
    {
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph_owner);
        return r;
    }
    report->stage = LITRYN_PUBLICATION_COMPILE_READY;
    *out = (litryn_publication_compiled){graph_owner, publication};
    return LITRYN_OK;
}

static void wraps_free(litryn_allocator allocator, litryn_publishing_anchor_wrap *wraps,
                       size_t count)
{
    if (wraps)
    {
        litryn_deallocate(allocator, wraps, count * sizeof(*wraps),
                          _Alignof(litryn_publishing_anchor_wrap));
    }
}

/* The places `held` with those `found` after them, each in place of the held one of its object, as
 * *out; what `held` had is released. */
static litryn_result wraps_joined(litryn_allocator allocator, litryn_publishing_anchor_wrap **held,
                                  size_t *held_count, const litryn_publishing_anchor_wrap *found,
                                  size_t count)
{
    litryn_publishing_anchor_wrap *joined = NULL;
    if (count > SIZE_MAX / sizeof(*joined) - *held_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t used = 0;
    for (size_t k = 0; k < *held_count; ++k)
    {
        const litryn_publishing_anchor_wrap *w = &(*held)[k];
        size_t again = 0;
        while (again < count && (found[again].story != w->story || found[again].at != w->at ||
                                 found[again].paragraph != w->paragraph))
        {
            ++again;
        }
        if (again == count)
        {
            (*held)[used++] = *w;
        }
    }
    const size_t room = *held_count;
    litryn_result r = litryn_allocate(allocator, (used + count) * sizeof(*joined),
                                      _Alignof(litryn_publishing_anchor_wrap), (void **)&joined);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (used)
    {
        memcpy(joined, *held, used * sizeof(*joined));
    }
    memcpy(joined + used, found, count * sizeof(*joined));
    wraps_free(allocator, *held, room);
    *held = joined;
    *held_count = used + count;
    return LITRYN_OK;
}

/* The places a kept graph composed beside are the report's: a host building this revision's graph
 * again builds it with them. A failure lets the composition go. */
static litryn_result wraps_report(litryn_allocator allocator, litryn_publication_compiled *made,
                                  litryn_publication_compile_report *report)
{
    litryn_publishing_view graph;
    litryn_result r = litryn_publishing_get(made->graph, &graph);
    r = r == LITRYN_OK ? litryn_native_flow_report_anchor_wraps(
                             &report->flow, allocator, graph.anchor_wraps, graph.anchor_wrap_count)
                       : r;
    report->sized = r == LITRYN_OK; /* As settled places are (settle_places). */
    if (r != LITRYN_OK)
    {
        litryn_publication_compiled_destroy(made);
        litryn_publication_compile_report_release(report);
        *report = (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX}};
    }
    return r;
}

/* Each text stands its own objects with a text wrap as it is set (LANGUAGE "Objects in text"), so
 * the first composition is given none and the result is a function of the source alone. One whose
 * wrap reaches another text's column then stands where that composition stood it, and both texts
 * compose again beside it, until no other is found. Past LITRYN_PUBLISHING_WRAP_PASSES the last
 * composition is kept, with a warning at the first object still found. Text whose wraps reach no
 * other composes once. */
static litryn_result compile_once(litryn_allocator allocator,
                                  const litryn_publication_compile_request *q, unsigned page_pass,
                                  const litryn_semantic_pages *pages,
                                  litryn_publication_compiled *out,
                                  litryn_publication_compile_report *report)
{
    litryn_publishing_anchor_wrap *held = NULL;
    size_t held_count = 0;
    litryn_result r = LITRYN_OK;
    for (unsigned n = 1;; ++n)
    {
        const litryn_publishing_occurrences wraps = {.anchor_wraps = held,
                                                     .anchor_wrap_count = held_count};
        litryn_story_store_compose(q->stories, page_pass, n);
        r = compose_once(allocator, q, pages, n > 1 ? &wraps : NULL, out, report);
        report->wrap_passes = n;
        if (r != LITRYN_OK)
        {
            break;
        }
        litryn_story_store_composed(q->stories);
        const litryn_publishing_anchor_wrap *found = NULL;
        size_t count = 0;
        litryn_native_publication_anchor_wraps(out->publication, &found, &count);
        if (!count)
        {
            break;
        }
        if (n == LITRYN_PUBLISHING_WRAP_PASSES)
        {
            report->wraps_unsettled = true;
            report->unsettled = litryn_text_origin_moved(
                found[0].wrap.value,
                litryn_native_publication_story_moved(out->publication, found[0].story));
            break;
        }
        r = wraps_joined(allocator, &held, &held_count, found, count);
        pass_over(q, out, report);
        if (r != LITRYN_OK)
        {
            *report = (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX}};
            break;
        }
    }
    r = r == LITRYN_OK && held_count ? wraps_report(allocator, out, report) : r;
    wraps_free(allocator, held, held_count);
    return r;
}

/* Whether a text of this composition left a page pending that another's exact sources need
 * (PUBLISHING "Pending pages"): the composition is then let go for one that asks every text for
 * it, which keeps the texts that hold what they are asked for. Past a few such compositions every
 * page is exact. */
static bool shared_pending(litryn_publication_compile_request *q, litryn_publication_compiled *out,
                           litryn_publication_compile_report *report)
{
    if (!q->demand.some || litryn_native_publication_shared_exact(out->publication, q->shared))
    {
        return false;
    }
    pass_over(q, out, report);
    q->demand.some = ++q->stop_passes < 3;
    return true;
}

/* The first page reference, in source order, whose value is not where the table sets its target;
 * SIZE_MAX when every one is. */
static size_t unsettled(const litryn_semantic_page *reads, size_t count,
                        const litryn_semantic_pages *table)
{
    size_t first = SIZE_MAX;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_authored_origin *at = &reads[k].origin;
        const litryn_authored_origin *seen = first == SIZE_MAX ? NULL : &reads[first].origin;
        const bool before =
            !seen || (at->source_entry != seen->source_entry ? at->source_entry < seen->source_entry
                                                             : at->start < seen->start);
        if (before && strcmp(litryn_semantic_page_of(table, reads[k].label), reads[k].page))
        {
            first = k;
        }
    }
    return first;
}

/* Each settled read of a page that was set but has no number, its numbering none (LANGUAGE §7):
 * a located problem standing as `?`. A target set on no page is overset or unplaced, its own
 * problem. */
static litryn_result unlabelled(const litryn_semantic_page *reads, size_t count,
                                const litryn_semantic_pages *table, litryn_vector *out)
{
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        if (reads[k].page[0] || !litryn_semantic_page_find(table, reads[k].label))
        {
            continue;
        }
        /* A target's id names it, in the publication's reads; a field's key (`#count`,
         * `@offset:story`) is internal. */
        const bool named = reads[k].label[0] != '#' && reads[k].label[0] != '@';
        const litryn_semantic_issue issue = {.kind = LITRYN_SEMANTIC_UNLABELLED_PAGE,
                                             .origin = reads[k].origin,
                                             .label = named ? reads[k].label : ""};
        r = litryn_vector_append(out, &issue, 1);
    }
    return r;
}

/* Page references settle (LANGUAGE §12): the first composition reads the fixed assumption,
 * never an earlier publication's values, so the result is a function of the source alone; each
 * next one reads where the last set every target, until all read what they were set with. Text
 * that reads no page composes once; one that reads any at least twice, the first time for where
 * its lines stand alone (pages_assumed), also where they stand as assumed. Unsettled after four is
 * an error at the first unsettled reference. Each pass takes what still stands of what the same
 * pass of the last kept compile left (litryn_story_store_compose), and stories whose reads hold
 * are taken from the pass before. */
static litryn_result compile_settled(litryn_allocator allocator,
                                     const litryn_publication_compile_request *q,
                                     litryn_publication_compiled *out,
                                     litryn_publication_compile_report *report)
{
    litryn_vector tables[2] = {{0}};
    /* Each table's keys, held for as long as the compile reads them. */
    litryn_held_text keys[2];
    litryn_held_text_init(&keys[0], allocator);
    litryn_held_text_init(&keys[1], allocator);
    litryn_result r = litryn_vector_init(&tables[0], allocator, sizeof(litryn_semantic_page),
                                         _Alignof(litryn_semantic_page));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&tables[1], allocator, sizeof(litryn_semantic_page),
                               _Alignof(litryn_semantic_page));
    }
    /* The kept pages the publication shown has exact and those the texts' exact sources need, for
     * every composition the compile makes. */
    litryn_vector shared = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&shared, allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (r == LITRYN_OK && q->demand.some && q->shown)
    {
        r = litryn_native_publication_exact_pages(q->shown, q->demand.kept, &shared);
    }
    /* What Lua gives the options, for every graph the compile builds: the caller's, or its own. */
    litryn_publishing_lua_values *values = q->document.document.lua_values;
    const size_t answered = litryn_publishing_lua_values_count(values);
    if (r == LITRYN_OK && !values && !q->document.untrusted)
    {
        r = litryn_publishing_lua_values_create(allocator, &values);
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&shared);
        litryn_vector_destroy(&tables[0]);
        litryn_vector_destroy(&tables[1]);
        *report = (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX}};
        return r;
    }
    litryn_story_store_abandon(q->stories); /* What a compile not kept left. */
    litryn_semantic_pages pages = {0};
    litryn_publication_passed passed = {0};
    litryn_document_semantics *gathered = NULL;
    litryn_publication_compile_request stopped = *q;
    stopped.document.document.lua_values = values;
    litryn_native_digits digits = {allocator, q->fonts, q->shaping};
    stopped.document.document.digits = litryn_native_label_digits;
    stopped.document.document.digits_user = &digits;
    stopped.passed = &passed;
    stopped.gathered = &gathered;
    stopped.shared = &shared;
    size_t searches = 0;
    for (unsigned pass = 1;; ++pass)
    {
        const litryn_semantic_page *reads = NULL;
        size_t count = 0;
        stopped.pages_assumed = pass == 1;
        do
        {
            r = compile_once(allocator, &stopped, pass, &pages, out, report);
            litryn_native_publication_page_reads(r == LITRYN_OK ? out->publication : NULL, &reads,
                                                 &count);
        } while (r == LITRYN_OK && (pass > 1 || !count) && shared_pending(&stopped, out, report));
        report->page_passes = pass;
        report->page_pass_searches = searches;
        if (r != LITRYN_OK)
        {
            break;
        }
        if (!count)
        {
            break;
        }
        litryn_vector *next = &tables[pass & 1];
        litryn_held_text *next_keys = &keys[pass & 1];
        litryn_publishing_view graph;
        r = litryn_publishing_get(out->graph, &graph);
        if (r == LITRYN_OK)
        {
            r = litryn_native_publication_page_table(out->publication, out->graph, &graph,
                                                     litryn_publication_semantics(out), next,
                                                     next_keys);
        }
        if (r != LITRYN_OK)
        {
            litryn_publication_compiled_destroy(out);
            break;
        }
        const litryn_semantic_pages set = {
            .items = next->data, .count = next->length, .placed = true};
        const size_t first = unsettled(reads, count, &set);
        if (first == SIZE_MAX && pass > 1)
        {
            r = litryn_vector_init(&report->unlabelled, allocator, sizeof(litryn_semantic_issue),
                                   _Alignof(litryn_semantic_issue));
            r = r == LITRYN_OK ? unlabelled(reads, count, &set, &report->unlabelled) : r;
            if (r != LITRYN_OK)
            {
                litryn_publication_compiled_destroy(out);
            }
            break;
        }
        if (pass == LITRYN_SEMANTIC_PAGE_PASSES)
        {
            const litryn_authored_origin at = reads[first].origin;
            litryn_publication_compiled_destroy(out);
            litryn_publication_compile_report_release(report);
            *report =
                (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX},
                                                    .stage = LITRYN_PUBLICATION_COMPILE_GRAPH,
                                                    .graph = LITRYN_PUBLISHING_REFERENCE,
                                                    .origin = at,
                                                    .hint = LITRYN_PUBLISHING_HINT_PAGE_SETTLE,
                                                    .page_passes = pass};
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const size_t searched = report->produced.total.layout.reuse_misses;
        searches = searched > SIZE_MAX - searches ? SIZE_MAX : searches + searched;
        pass_over(&stopped, out, report);
        pages = set;
    }
    if (r != LITRYN_OK)
    {
        litryn_story_store_abandon(q->stories);
    }
    report->lua_runs = litryn_publishing_lua_values_count(values) - answered;
    if (values != q->document.document.lua_values)
    {
        litryn_publishing_lua_values_destroy(values);
    }
    litryn_publishing_destroy(passed.graph);
    litryn_document_semantics_release(gathered);
    litryn_vector_destroy(&shared);
    litryn_vector_destroy(&tables[0]);
    litryn_vector_destroy(&tables[1]);
    litryn_held_text_destroy(&keys[0]);
    litryn_held_text_destroy(&keys[1]);
    return r;
}

/* What says where layout failed, NULL where the compile failed for another reason. */
static const litryn_native_report *failed_at(const litryn_publication_compile_report *report)
{
    const litryn_native_report *at = report->flow.layout_refused ? &report->flow.layout
                                     : report->stage == LITRYN_PUBLICATION_COMPILE_PRODUCE
                                         ? &report->produced.native
                                         : NULL;
    return at && at->unset.length ? at : NULL;
}

/* Text that layout fails at, for whatever cause, stands in as litryn_publication_unset_add finds
 * it, and the document composes again with nothing taken from an earlier composition, until it is
 * set or nothing is left to stand in. */
litryn_result litryn_publication_compile(litryn_allocator allocator,
                                         const litryn_publication_compile_request *q,
                                         litryn_publication_compiled *out,
                                         litryn_publication_compile_report *report)
{
    if (!q || !out || !report)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = compile_settled(allocator, q, out, report);
    if (r == LITRYN_OK || r == LITRYN_ERROR_OUT_OF_MEMORY || !failed_at(report))
    {
        return r;
    }
    litryn_publication_unset unset;
    litryn_result held = litryn_publication_unset_init(&unset, allocator);
    litryn_publication_compile_request again = *q;
    again.document.document.unset = &unset.unset;
    again.stories = NULL;
    again.collected = NULL;
    again.minimum = again.counted = NULL;
    again.expected_counts = NULL;
    again.pages = LITRYN_PUBLICATION_REUSE_OFF;
    while (held == LITRYN_OK && r != LITRYN_OK && r != LITRYN_ERROR_OUT_OF_MEMORY)
    {
        bool more = false;
        const litryn_native_report *at = failed_at(report);
        held = at ? litryn_publication_unset_add(&unset, q->document.document.authored, at, &more)
                  : LITRYN_OK;
        if (held != LITRYN_OK || !more)
        {
            break;
        }
        const size_t runs = report->lua_runs;
        litryn_publication_compile_report_release(report);
        r = compile_settled(allocator, &again, out, report);
        report->lua_runs += runs;
        report->unset = true;
    }
    if (held != LITRYN_OK && r == LITRYN_OK)
    {
        litryn_publication_compiled_destroy(out);
    }
    litryn_publication_unset_destroy(&unset);
    return held != LITRYN_OK ? held : r;
}

const litryn_semantic_index *litryn_publication_semantics(const litryn_publication_compiled *c)
{
    const litryn_semantic_index *evaluated =
        c->publication ? litryn_native_publication_semantics(c->publication) : NULL;
    return evaluated ? evaluated : litryn_publishing_semantics(c->graph);
}

void litryn_publication_compiled_destroy(litryn_publication_compiled *c)
{
    if (c)
    {
        litryn_native_publication_destroy(c->publication);
        litryn_publishing_destroy(c->graph);
        *c = (litryn_publication_compiled){0};
    }
}

/* Whether what the report found keeps the document from output. Written with its problems, they
 * stand in, its meaning's among them. An output holds pages: a document with none is reported,
 * never given a blank one. */
static bool output_blocked(const litryn_native_preflight *report, bool problems)
{
    size_t blocked = report->blocked;
    for (size_t i = 0; problems && i < report->stories; ++i)
    {
        blocked -= report->flags[i] == LITRYN_NATIVE_PROOF_PROBLEM;
    }
    return blocked || !report->pages;
}

/* A scene in which pages [first, first + count) are exact (litryn_publication_output.pages), what
 * it alone tells added to the report. */
static litryn_result output_pages(const litryn_native_scene *scene,
                                  const litryn_publication_output *f,
                                  litryn_native_preflight *report, size_t first, size_t count,
                                  const litryn_native_scene **out)
{
    *out = scene;
    const litryn_result r = f->pages ? f->pages(f->context, first, count, out) : LITRYN_OK;
    return r == LITRYN_OK && *out != scene ? litryn_native_preflight_add(report, *out) : r;
}

/* The end of an output's check: INVALID_ARGUMENT where it or the report found what refuses it. */
static litryn_result output_checked(litryn_publication_output *f,
                                    const litryn_native_preflight *report, bool problems)
{
    const litryn_result r = litryn_native_output_check_end(&f->check);
    return r == LITRYN_OK && (f->check.problems.length || output_blocked(report, problems))
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : r;
}

static litryn_result svg_output(const litryn_native_scene *scene, litryn_allocator a,
                                litryn_publication_output *f, litryn_native_preflight *report,
                                bool problems, size_t page, litryn_text_svg_limits limits,
                                litryn_vector *out)
{
    const litryn_native_scene *exact = NULL;
    litryn_result r = output_pages(scene, f, report, page, 1, &exact);
    r = r == LITRYN_OK ? litryn_native_output_check_pages(&f->check, exact, page, 1) : r;
    r = r == LITRYN_OK ? output_checked(f, report, problems) : r;
    litryn_text_svg_work work;
    return r == LITRYN_OK ? litryn_native_scene_svg_page(exact, a, page, limits, out, &work) : r;
}

/* Every page checked and, while nothing is found that refuses the output, written. */
static litryn_result pdf_output(const litryn_native_scene *scene, const litryn_publishing *graph,
                                litryn_allocator a, litryn_publication_output *f,
                                litryn_native_preflight *report, bool problems,
                                litryn_text_svg_limits limits, litryn_vector *out)
{
    litryn_native_scene_pdf_file *file = NULL;
    litryn_result r = LITRYN_OK;
    if (!f->check.problems.length)
    {
        r = litryn_native_scene_pdf_begin(scene, graph, a, f->x4 ? &f->time : NULL, limits, &file);
    }
    for (size_t at = 0; r == LITRYN_OK && at < report->pages;)
    {
        const size_t count = litryn_native_scene_pages_step(report->pages, at);
        const litryn_native_scene *exact = NULL;
        r = output_pages(scene, f, report, at, count, &exact);
        r = r == LITRYN_OK ? litryn_native_output_check_pages(&f->check, exact, at, count) : r;
        if (r == LITRYN_OK && file && !f->check.problems.length &&
            !output_blocked(report, problems))
        {
            r = litryn_native_scene_pdf_add(file, exact, count);
        }
        at += count;
    }
    r = r == LITRYN_OK ? output_checked(f, report, problems) : r;
    litryn_text_svg_work work;
    r = r == LITRYN_OK ? litryn_native_scene_pdf_end(file, out, &work) : r;
    litryn_native_scene_pdf_destroy(file);
    return r;
}

/* Every page, for what the report says of them alone. */
static litryn_result pages_checked(const litryn_native_scene *scene,
                                   const litryn_publication_output *f,
                                   litryn_native_preflight *report)
{
    litryn_result r = LITRYN_OK;
    for (size_t at = 0; r == LITRYN_OK && at < report->pages;)
    {
        const size_t count = litryn_native_scene_pages_step(report->pages, at);
        const litryn_native_scene *exact = NULL;
        r = output_pages(scene, f, report, at, count, &exact);
        at += count;
    }
    return r;
}

litryn_result
litryn_publication_proof(const litryn_native_scene *scene, const litryn_source *source,
                         const litryn_authored_result *authored, const litryn_publishing *graph,
                         litryn_allocator allocator, bool pdf, size_t page, size_t cap,
                         litryn_publication_output *form, bool uncompressed, bool problems,
                         litryn_native_preflight *report, litryn_vector *output)
{
    litryn_native_preflight checked;
    litryn_result r = litryn_native_scene_preflight(scene, source, authored, graph, &checked);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_vector bytes = {0};
    if (output)
    {
        if (output_blocked(&checked, problems))
        {
            litryn_native_preflight_release(&checked);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Same bounded painter allowances as complete-publication SVG.
         * Caller cap can narrow output, never enlarge the native allowance. */
        litryn_text_svg_limits limits = litryn_text_svg_unlimited();
        if (cap < limits.output_bytes)
        {
            limits.output_bytes = cap;
        }
        limits.uncompressed = pdf && uncompressed;
        litryn_publication_output plain = {0};
        litryn_publication_output *f = form ? form : &plain;
        r = litryn_native_output_check_begin(&f->check, scene, graph, allocator, pdf && f->x4,
                                             f->licensed, f->licensed_count);
        if (r == LITRYN_OK)
        {
            r = pdf ? pdf_output(scene, graph, allocator, f, &checked, problems, limits, &bytes)
                    : svg_output(scene, allocator, f, &checked, problems, page, limits, &bytes);
        }
        if (!form)
        {
            litryn_native_output_check_release(&plain.check);
        }
        if (r != LITRYN_OK)
        {
            litryn_vector_destroy(&bytes);
            litryn_native_preflight_release(&checked);
            return r;
        }
        *output = bytes;
    }
    else if (form && form->pages)
    {
        r = pages_checked(scene, form, &checked);
        if (r != LITRYN_OK)
        {
            litryn_native_preflight_release(&checked);
            return r;
        }
    }
    *report = checked; /* The caller now owns its flags. */
    return LITRYN_OK;
}

/* Every page, its pictures and faces taken while nothing is found that refuses the output, and the
 * files written. */
static litryn_result html_output(const litryn_native_scene *scene,
                                 const litryn_authored_result *authored,
                                 const litryn_publishing *graph, litryn_allocator a,
                                 const litryn_publication_output *f, bool problems,
                                 const char *name, size_t limit, litryn_native_preflight *report,
                                 litryn_native_html *out)
{
    litryn_native_html_writer *html = NULL;
    litryn_result r = litryn_native_html_begin(scene, graph, authored, a, name, limit, &html);
    for (size_t at = 0; r == LITRYN_OK && at < report->pages;)
    {
        const size_t count = litryn_native_scene_pages_step(report->pages, at);
        const litryn_native_scene *exact = NULL;
        r = output_pages(scene, f, report, at, count, &exact);
        r = r == LITRYN_OK && output_blocked(report, problems) ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        r = r == LITRYN_OK ? litryn_native_html_add(html, exact, count) : r;
        at += count;
    }
    r = r == LITRYN_OK ? litryn_native_html_end(html, out) : r;
    litryn_native_html_destroy(html);
    return r;
}

litryn_result litryn_publication_reflowable(
    const litryn_native_scene *scene, const litryn_source *source,
    const litryn_authored_result *authored, const litryn_publishing *graph,
    litryn_allocator allocator, const litryn_publication_output *form, bool problems,
    const char *name, size_t limit, litryn_native_preflight *report, litryn_native_html *out)
{
    litryn_native_preflight checked;
    litryn_result r = litryn_native_scene_preflight(scene, source, authored, graph, &checked);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* Only faces whose own licence lets a document embed them go in it (native_scene_fonts.h),
     * so no licence keeps its text out. */
    const litryn_publication_output plain = {0};
    r = output_blocked(&checked, problems)
            ? LITRYN_ERROR_INVALID_ARGUMENT
            : html_output(scene, authored, graph, allocator, form ? form : &plain, problems, name,
                          limit, &checked, out);
    if (r != LITRYN_OK)
    {
        litryn_native_preflight_release(&checked);
        return r;
    }
    *report = checked;
    return LITRYN_OK;
}

void litryn_publication_compile_report_release(litryn_publication_compile_report *report)
{
    if (report)
    {
        litryn_native_flow_report_release(&report->flow);
        litryn_native_publication_report_release(&report->produced);
        litryn_held_text_destroy(&report->text);
        litryn_vector_destroy(&report->unlabelled);
        report->dependency = (litryn_publishing_dependency){0};
    }
}
