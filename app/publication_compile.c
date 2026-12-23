#include "publication_compile.h"
#include "library.h"
#include "native_policy.h"
#include "platform.h"
#include "preview_policy.h"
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
                                                const litryn_publishing_view *view,
                                                const litryn_library_bank *bank,
                                                const litryn_font_opentype *standing,
                                                size_t *failed, litryn_font_opentype_reason *reason,
                                                litryn_font_opentype **out)
{
    *failed = SIZE_MAX;
    *reason = LITRYN_FONT_OPENTYPE_USABLE;
    /* One face per declaration, sized to them (DEVELOPMENT "No artificial limits"). */
    if (!view->font_count || view->font_count > SIZE_MAX / sizeof(litryn_font_opentype_face))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_font_opentype_face *faces = NULL;
    const litryn_result made =
        litryn_allocate(allocator, view->font_count * sizeof(*faces),
                        _Alignof(litryn_font_opentype_face), (void **)&faces);
    if (made != LITRYN_OK)
    {
        return made;
    }
    for (size_t i = 0; i < view->font_count; ++i)
    {
        const litryn_publishing_font *f = view->fonts + i;
        litryn_library_asset asset;
        litryn_font_resource stood = {0};
        if (f->stand_in != LITRYN_PUBLISHING_HINT_NONE &&
            litryn_font_opentype_nearest_file(standing, f->weight ? f->weight : 400, f->italic,
                                              &stood) == LITRYN_OK)
        {
            asset = (litryn_library_asset){.bytes = stood.bytes, .length = stood.length};
        }
        else if (f->stand_in != LITRYN_PUBLISHING_HINT_NONE ||
                 !litryn_library_bank_asset(bank, f->path, &asset))
        {
            *failed = i;
            litryn_deallocate(allocator, faces, view->font_count * sizeof(*faces),
                              _Alignof(litryn_font_opentype_face));
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        faces[i] = (litryn_font_opentype_face){
            .family = f->family,
            .family_length = f->family_length,
            .weight = f->weight,
            .width = f->width,
            .style = f->italic ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE,
            .stands_in = stood.bytes != NULL,
            .file = {.bytes = asset.bytes,
                     .length = asset.length,
                     .face_index = stood.bytes ? stood.face_index : f->index}};
    }
    const litryn_result r = litryn_font_opentype_create_faces(
        allocator, identity, faces, view->font_count,
        (litryn_font_resource_limits){SIZE_MAX, SIZE_MAX, SIZE_MAX}, out);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* A file that is not a usable font, found by opening each in turn. */
        for (size_t i = 0; i < view->font_count && *failed == SIZE_MAX; ++i)
        {
            litryn_font_opentype *alone = NULL;
            if (litryn_font_opentype_create_faces(
                    allocator, identity, faces + i, 1,
                    (litryn_font_resource_limits){1, SIZE_MAX, SIZE_MAX},
                    &alone) == LITRYN_ERROR_INVALID_ARGUMENT)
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
    }
    litryn_deallocate(allocator, faces, view->font_count * sizeof(*faces),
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

static litryn_result stores_get(const litryn_publication_stores *stores,
                                const litryn_publishing_view *graph, bool sizing,
                                litryn_paragraph_reuse **out)
{
    return stores->acquire ? stores->acquire(stores->user, graph, sizing, out) : LITRYN_OK;
}

/* Size continuing stories on the minimum graph, then replace it with the resolved
 * one. Everything the sizing pass learned stays in the report for the caller. */
static litryn_result
resolve_flow_with(litryn_allocator allocator, const litryn_publication_compile_request *q,
                  litryn_document_request *document, const litryn_publishing_view *graph,
                  litryn_publishing **minimum, litryn_publication_compile_report *report,
                  litryn_paragraph_reuse **stores)
{
    litryn_result r = stores_get(&q->stores, graph, true, stores);
    const litryn_native_publication_request sizing = {
        .document = *document,
        .syntax = q->syntax,
        .publication = q->publication,
        .fonts = q->fonts,
        .shaping = q->shaping,
        .hyphenation = q->hyphenation,
        .projection = q->projection,
        .capture = litryn_native_capture_default_limits(),
        .reuse = q->stores.reuse && graph->story_count ? stores : NULL,
        .reuse_count = q->stores.reuse ? graph->story_count : 0,
        /* Sizing takes each story's kept paragraphs as its evaluation does. */
        .stories = q->stores.reuse ? q->stories : NULL,
        .pages = q->pages,
        .exact_pages = q->exact_pages,
        .exact_set = q->exact_set,
        .exact_from = q->exact_from,
        .exact_prefix = q->exact_prefix,
        .asked_from = q->asked_from,
        .asked_end = q->asked_end,
        .exact_sources = q->exact_sources,
        .exact_source_count = q->exact_source_count,
        .paragraph_edits_full = q->paragraph_edits_full,
        .work = q->work,
        .ids = q->ids,
        .authored_lineage = q->authored_lineage,
        .change = q->change,
        .faces_kept = q->faces_kept};
    if (r == LITRYN_OK)
    {
        r = litryn_native_publication_flow(allocator, &sizing, &report->flow);
    }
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

/* One plan store per story, in storage sized to them (DEVELOPMENT "No artificial limits"). */
static litryn_result stores_create(litryn_allocator allocator, size_t count,
                                   litryn_paragraph_reuse ***out)
{
    *out = NULL;
    if (count > SIZE_MAX / sizeof(**out))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (count)
    {
        const litryn_result r = litryn_allocate(allocator, count * sizeof(**out),
                                                _Alignof(litryn_paragraph_reuse *), (void **)out);
        if (r != LITRYN_OK)
        {
            return r;
        }
        memset(*out, 0, count * sizeof(**out));
    }
    return LITRYN_OK;
}

static void stores_destroy(litryn_allocator allocator, litryn_paragraph_reuse **stores,
                           size_t count)
{
    if (stores)
    {
        litryn_deallocate(allocator, stores, count * sizeof(*stores),
                          _Alignof(litryn_paragraph_reuse *));
    }
}

static litryn_result resolve_flow(litryn_allocator allocator,
                                  const litryn_publication_compile_request *q,
                                  litryn_document_request *document,
                                  const litryn_publishing_view *graph, litryn_publishing **minimum,
                                  litryn_publication_compile_report *report)
{
    litryn_paragraph_reuse **stores = NULL;
    const litryn_result created = stores_create(allocator, graph->story_count, &stores);
    if (created != LITRYN_OK)
    {
        return created;
    }
    const litryn_result r =
        resolve_flow_with(allocator, q, document, graph, minimum, report, stores);
    stores_destroy(allocator, stores, graph->story_count);
    return r;
}

static litryn_result
produce_with(litryn_allocator allocator, const litryn_publication_compile_request *q,
             const litryn_document_request *document, const litryn_publishing_view *graph,
             litryn_document_semantics *semantics, litryn_native_publication **publication,
             litryn_publication_compile_report *report, litryn_paragraph_reuse **stores,
             unsigned *anchors, size_t anchor_count, litryn_native_page_marks *marks,
             bool counts_exact)
{
    const litryn_result r = stores_get(&q->stores, graph, false, stores);
    if (r != LITRYN_OK)
    {
        return r;
    }
    report->stage = LITRYN_PUBLICATION_COMPILE_PRODUCE;
    litryn_native_capture_limits capture = litryn_native_capture_default_limits();
    capture.edit.without_movement = q->queries_elsewhere;
    capture.edit.without_points = q->queries_elsewhere;
    capture.inspection.without_hits = q->queries_elsewhere;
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
                  .edit = capture.edit},
        .storage_bytes = q->storage_bytes,
        .resources = q->resource_count ? q->resources : NULL,
        .resource_count = q->resource_count,
        .reuse = q->stores.reuse && graph->story_count ? stores : NULL,
        .reuse_count = q->stores.reuse ? graph->story_count : 0,
        .stories = q->stores.reuse ? q->stories : NULL,
        .pages = q->pages,
        .exact_pages = q->exact_pages,
        .exact_set = q->exact_set,
        .exact_from = q->exact_from,
        .exact_prefix = q->exact_prefix,
        .asked_from = q->asked_from,
        .asked_end = q->asked_end,
        .exact_sources = q->exact_sources,
        .exact_source_count = q->exact_source_count,
        .stop_passes = q->stop_passes,
        .paragraph_edits_full = q->paragraph_edits_full,
        .work = q->work,
        .ids = q->ids,
        .effects = {.cache = q->stores.reuse ? q->effects : NULL,
                    .verify = q->pages == LITRYN_PUBLICATION_REUSE_VERIFY},
        .authored_lineage = q->authored_lineage,
        .change = q->change,
        .faces_kept = q->faces_kept,
        .graph_counted = q->graph_counted,
        .semantics = semantics,
        .anchors = anchors,
        .anchor_count = anchor_count,
        .marks = marks,
        .wraps_settling = q->wraps_settling,
        .wraps_provisional = q->wraps_provisional,
        .counts_exact = counts_exact,
        .hold_measures = q->first_pages ? q->first_pages->measures.data : NULL,
        .hold_measure_count = q->first_pages ? q->first_pages->measures.length : 0};
    litryn_native_publication_report_release(&report->produced);
    return litryn_native_publication_create(allocator, &request, publication, &report->produced);
}

static litryn_result
produce(litryn_allocator allocator, const litryn_publication_compile_request *q,
        const litryn_document_request *document, const litryn_publishing_view *graph,
        litryn_document_semantics *semantics, litryn_native_publication **publication,
        litryn_publication_compile_report *report, unsigned *anchors, size_t anchor_count,
        litryn_native_page_marks *marks, bool counts_exact)
{
    litryn_paragraph_reuse **stores = NULL;
    const litryn_result created = stores_create(allocator, graph->story_count, &stores);
    if (created != LITRYN_OK)
    {
        return created;
    }
    const litryn_result r =
        produce_with(allocator, q, document, graph, semantics, publication, report, stores, anchors,
                     anchor_count, marks, counts_exact);
    stores_destroy(allocator, stores, graph->story_count);
    return r;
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

/* One composition at the given counts, with `built` when it is the graph at them (borrowed: a
 * kept composition's *out holds it), else a graph built here. Exact: it is *out, its counts the
 * report's. Otherwise nothing of it survives, except an estimate of better counts when one is
 * asked for. */
static litryn_result speculate_at(litryn_allocator allocator,
                                  const litryn_publication_compile_request *q,
                                  const litryn_document_request *minimum,
                                  const litryn_publishing_view *settling,
                                  litryn_document_semantics *semantics, const unsigned *at,
                                  size_t count, litryn_publishing *built, unsigned *estimate,
                                  bool *estimated, litryn_publication_compiled *out,
                                  litryn_publication_compile_report *report, bool *exact)
{
    *exact = false;
    *estimated = false;
    /* Where the last ready composition put the pages written in paginate text: this one must
     * put them there too. A copy is seeded for this composition to overwrite. */
    const size_t places = q->expected_after_count;
    litryn_publishing_occurrences counts;
    litryn_publication_compile_expected(q, &counts);
    counts.counts = at;
    counts.count = count;
    counts.anchor_wraps = settling->anchor_wraps;
    counts.anchor_wrap_count = settling->anchor_wrap_count;
    unsigned *anchors = NULL;
    if (places && litryn_allocate(allocator, places * sizeof(unsigned), _Alignof(unsigned),
                                  (void **)&anchors) != LITRYN_OK)
    {
        return LITRYN_OK; /* No room for the check only loses the speculation. */
    }
    if (places)
    {
        memcpy(anchors, q->expected_after, places * sizeof(unsigned));
    }
    litryn_publishing_report resolved = {.outcome = LITRYN_PUBLISHING_READY, .result = built};
    litryn_result r = built ? LITRYN_OK : flow_graph(allocator, q, minimum, &counts, &resolved);
    litryn_native_publication *publication = NULL;
    litryn_native_flow_report flow = {.failed = SIZE_MAX};
    if (r == LITRYN_OK)
    {
        r = litryn_native_flow_report_counts(&flow, allocator, at, count, places);
    }
    if (r == LITRYN_OK && places)
    {
        memcpy(flow.after, q->expected_after, places * sizeof(unsigned));
    }
    /* Seeded with the expected marks, which each story composed here replaces with its own. */
    if (r == LITRYN_OK)
    {
        r = litryn_native_page_marks_set(&flow.marks, allocator, q->expected_marks,
                                         q->expected_mark_count);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_native_flow_report_grown(&flow, q->expected_grown, q->expected_grown_count);
    }
    if (r == LITRYN_OK && resolved.outcome == LITRYN_PUBLISHING_READY)
    {
        litryn_document_request document = *minimum;
        document.document.publishing = resolved.result;
        litryn_publishing_view view;
        r = litryn_publishing_get(resolved.result, &view);
        if (r == LITRYN_OK)
        {
            r = produce(allocator, q, &document, &view, semantics, &publication, report, anchors,
                        places, &flow.marks, true);
        }
        /* A story whose placed lines showed the counts are not its own stopped there: the
         * estimate is its layout's. */
        const bool stopped = r != LITRYN_OK && report->produced.native.layout.placement_stopped;
        if (stopped)
        {
            ++report->speculation_stops;
            r = LITRYN_OK;
            *estimated = estimate && litryn_native_publication_flow_estimate_stopped(
                                         &view, report->produced.story,
                                         &report->produced.native.layout, estimate);
        }
        *exact = !stopped && r == LITRYN_OK &&
                 litryn_native_publication_flow_exact(publication, &view, &flow) &&
                 litryn_native_publication_text_places_held(publication, &view) &&
                 (!places || !memcmp(anchors, q->expected_after, places * sizeof(unsigned))) &&
                 litryn_native_page_marks_equal(flow.marks.marks, flow.marks.count,
                                                q->expected_marks, q->expected_mark_count);
        *estimated =
            stopped ? *estimated
                    : r == LITRYN_OK && !*exact && estimate &&
                          litryn_native_publication_flow_estimate(publication, &view, estimate);
        /* The places it held are the report's. */
        r = r == LITRYN_OK && *exact
                ? litryn_native_flow_report_places(&flow, allocator, view.places, view.place_count)
                : r;
        *exact = *exact && r == LITRYN_OK;
    }
    if (anchors)
    {
        litryn_deallocate(allocator, anchors, places * sizeof(unsigned), _Alignof(unsigned));
    }
    if (!*exact)
    {
        litryn_native_flow_report_release(&flow);
        litryn_native_publication_destroy(publication);
        if (!built)
        {
            litryn_publishing_report_destroy(&resolved);
        }
        litryn_native_publication_report_release(&report->produced);
        report->produced = (litryn_native_publication_report){0};
        return r;
    }
    litryn_native_flow_report_release(&report->flow);
    report->flow = flow; /* The report now owns its counts. */
    *out = (litryn_publication_compiled){resolved.result, publication};
    return LITRYN_OK;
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

/* An edit rarely changes a flow's page count, so compose once at the last ready counts.
 * The same composition is what the ordinary route would produce after sizing whenever
 * those counts are exact, so success saves the whole sizing reflow. When they are not, the
 * composition says what they would rather be (a story overset by a line, or one page short of
 * its last): composed once more at those, it is accepted by the same check. Any other result is
 * discarded and the ordinary route runs, with nothing from these attempts surviving; except
 * that under verify a failure is the oracle's refusal and is returned in *failed. `graph` is the
 * minimum graph's view, or the view of `built`, the graph at the last ready counts
 * (litryn_publication_compile_expected), which the first attempt then composes with (borrowed: a
 * kept composition's *out holds it). */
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
    /* No room for an estimate only loses the second attempt. */
    unsigned *estimate = NULL;
    if (count && litryn_allocate(allocator, count * sizeof(unsigned), _Alignof(unsigned),
                                 (void **)&estimate) != LITRYN_OK)
    {
        estimate = NULL;
    }
    /* What the retained story results were, put back after an attempt that is discarded: its
     * captures were never published. No room for the mark only loses that. */
    litryn_story_store *store = q->stores.reuse ? q->stories : NULL;
    litryn_story_store_mark *mark = NULL;
    if (store && litryn_story_store_mark_create(store, &mark) != LITRYN_OK)
    {
        mark = NULL;
    }
    bool exact = false, estimated = false, again = false;
    litryn_result r = speculate_at(allocator, q, minimum, graph, semantics, q->expected_counts,
                                   count, built, estimate, &estimated, out, report, &exact);
    if (!exact && mark && litryn_story_store_restore(store, mark) != LITRYN_OK && r == LITRYN_OK)
    {
        r = LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (r == LITRYN_OK && !exact && estimate && estimated && !q->first_pages &&
        memcmp(estimate, q->expected_counts, count * sizeof(unsigned)))
    {
        again = true;
        r = speculate_at(allocator, q, minimum, graph, semantics, estimate, count, NULL, NULL,
                         &estimated, out, report, &exact);
        if (!exact && mark && litryn_story_store_restore(store, mark) != LITRYN_OK &&
            r == LITRYN_OK)
        {
            r = LITRYN_ERROR_OUT_OF_MEMORY;
        }
    }
    litryn_story_store_mark_release(store, mark);
    if (estimate)
    {
        litryn_deallocate(allocator, estimate, count * sizeof(unsigned), _Alignof(unsigned));
    }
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
        again ? LITRYN_PUBLICATION_SPECULATION_ESTIMATED : LITRYN_PUBLICATION_SPECULATION_EXACT;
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
        r = produce(allocator, q, &with, &view, semantics, &again, report, NULL, 0, NULL, false);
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

/* The speculation with the caller's graph at the last ready counts (`built`, borrowed), standing
 * for the minimum graph: true when its composition is kept, as *out. A story with calls reads
 * document semantics collected on the minimum graph, so only a source with none takes it. The
 * caller transfers ownership if *out keeps the graph. Under verify the minimum graph is built as
 * well, and a difference in what the route reads of it is the oracle's refusal in *failed. */
static bool speculate_counted(litryn_allocator allocator,
                              const litryn_publication_compile_request *q,
                              const litryn_document_request *document, litryn_publishing *built,
                              litryn_publication_compiled *out,
                              litryn_publication_compile_report *report, litryn_result *failed)
{
    litryn_publishing_view graph;
    bool kept = litryn_publishing_get(built, &graph) == LITRYN_OK &&
                !litryn_publishing_semantics(built)->calls;
    if (kept && q->pages == LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        litryn_publishing_report minimum = {0};
        const litryn_result r = litryn_preview_graph_composing(
            allocator, document->document.source, document->document.source_id,
            document->document.authored, NULL, q->libraries, !document->untrusted, NULL, &minimum);
        if (r != LITRYN_OK || minimum.outcome != LITRYN_PUBLISHING_READY ||
            !counted_reads_equal(minimum.result, built))
        {
            *failed = r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
            kept = false;
        }
        litryn_publishing_destroy(minimum.result);
    }
    if (kept)
    {
        report->graph = LITRYN_PUBLISHING_READY;
        report->stage = LITRYN_PUBLICATION_COMPILE_SIZING;
        report->continuing = graph.sequence_count != 0 || graph.grown_count != 0;
        litryn_document_request with = *document;
        with.document.publishing = built;
        litryn_publication_compile_request taking = *q;
        taking.graph_counted = true;
        kept = (report->continuing || graph.text_uses) &&
               speculate(allocator, &taking, &with, &graph, NULL, built, out, report, failed);
    }
    if (!kept)
    {
        *report =
            (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX},
                                                .speculation = report->speculation,
                                                .speculation_stops = report->speculation_stops,
                                                .speculation_failure = report->speculation_failure};
    }
    return kept;
}

/* Leaves `graph` to the next composition of this compile (litryn_publication_compile_request
 * .passed), or lets it go where there is none. */
static void pass_graph(const litryn_publication_compile_request *q, litryn_publishing *graph)
{
    if (q->passed && graph)
    {
        litryn_publishing_destroy(*q->passed);
        *q->passed = graph;
    }
    else
    {
        litryn_publishing_destroy(graph);
    }
}

/* Lets a composition go before the next one, all but its graph. */
static void pass_over(const litryn_publication_compile_request *q, litryn_publication_compiled *out)
{
    litryn_publishing *graph = out->graph;
    out->graph = NULL;
    litryn_publication_compiled_destroy(out);
    pass_graph(q, graph);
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
    const bool counted = q->counted && q->counted->result && !wraps;
    litryn_publishing *built = counted ? q->counted->result : NULL;
    if (counted)
    {
        *q->counted = (litryn_publishing_report){0};
        if (speculate_counted(allocator, q, &document, built, out, report, &failed))
        {
            if (out->graph != built)
            {
                litryn_publishing_destroy(built);
            }
            return LITRYN_OK;
        }
        if (q->first_pages)
        {
            pass_graph(q, built);
            return LITRYN_ERROR_LIMIT;
        }
    }
    else if (q->passed)
    {
        built = *q->passed;
        *q->passed = NULL;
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
        r = litryn_document_semantics_collect(allocator, &document, &semantics);
        document.document.semantics = litryn_document_semantics_index(semantics);
        report->semantic_calls = litryn_document_semantics_calls(semantics);
    }
    /* What Lua in text made is drawn as source's visuals are (LANGUAGE §5, §9): the graph is
     * read once more with it, and every graph composing the document after draws it too. Its
     * calls are not run again: what they made is known, so no further reading can change it. */
    document.document.pictures = litryn_document_semantics_pictures(semantics);
    if (r == LITRYN_OK && document.document.pictures)
    {
        litryn_publishing_report drawn = {0};
        r = flow_graph(allocator, q, &document, wraps, &drawn);
        if (r == LITRYN_OK && drawn.outcome != LITRYN_PUBLISHING_READY)
        {
            /* Refused at the call that made the picture. */
            report->graph = drawn.outcome;
            report->origin = drawn.origin;
            report->hint = drawn.hint;
            const litryn_result held = report_dependency(allocator, report, &drawn.dependency);
            report->stage = LITRYN_PUBLICATION_COMPILE_GRAPH;
            litryn_publishing_report_destroy(&drawn);
            litryn_document_semantics_release(semantics);
            litryn_publishing_destroy(graph_owner);
            return held != LITRYN_OK ? held : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK)
        {
            litryn_publishing_destroy(graph_owner);
            graph_owner = drawn.result;
            document.document.publishing = graph_owner;
            r = litryn_publishing_get(graph_owner, &graph);
        }
        r = r == LITRYN_OK ? litryn_publication_pictures_copy(allocator, document.document.pictures,
                                                              &report->pictures)
                           : r;
    }
    /* With the caller's counted graph the speculation has run. */
    if (r == LITRYN_OK && !counted && (report->continuing || graph.text_uses) &&
        speculate(allocator, q, &document, &graph, semantics, NULL, out, report, &failed))
    {
        litryn_document_semantics_release(semantics);
        litryn_publishing_destroy(graph_owner);
        return LITRYN_OK;
    }
    /* A verified speculation that failed is reported only when the complete route composes: a
     * document that route refuses is refused there, located as a cold compile locates it. */
    document.document.publishing = graph_owner;
    if (r == LITRYN_OK && q->first_pages && (report->continuing || graph.text_uses))
    {
        r = LITRYN_ERROR_LIMIT; /* Held only at the last counts (litryn_publication_compile). */
    }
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
        r = produce(allocator, q, &document, &graph, semantics, &publication, report, NULL, 0, NULL,
                    false);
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

/* Objects written in text with a wrap settle (LANGUAGE "Text wrap"): the first composition
 * stands none, so its text goes around none of them, and the result is a function of the source
 * alone; each next one composes beside the boxes the last stood them at, until a composition
 * stands each where the one before did. Past LITRYN_PUBLISHING_WRAP_PASSES the last composition is
 * kept, with a warning at the first object that moved. Text that holds no such object composes
 * once. */
static litryn_result compile_once(litryn_allocator allocator,
                                  const litryn_publication_compile_request *q,
                                  const litryn_semantic_pages *pages,
                                  litryn_publication_compiled *out,
                                  litryn_publication_compile_report *report)
{
    litryn_publication_compile_request pass = *q;
    pass.wraps_settling = q->expected_wraps;
    pass.wraps_provisional = q->expected_wraps;
    litryn_publishing_anchor_wrap *held = NULL;
    size_t held_count = 0;
    litryn_result r = LITRYN_OK;
    for (unsigned n = 1;; ++n)
    {
        const litryn_publishing_occurrences wraps = {.anchor_wraps = held,
                                                     .anchor_wrap_count = held_count};
        r = compose_once(allocator, &pass, pages, n > 1 ? &wraps : NULL, out, report);
        report->wrap_passes = n;
        if (r != LITRYN_OK)
        {
            break;
        }
        const litryn_publishing_anchor_wrap *found = NULL;
        size_t count = 0;
        litryn_native_publication_anchor_wraps(out->publication, &found, &count);
        if (count == held_count && litryn_publishing_anchor_wraps_equal(found, held, count))
        {
            break;
        }
        if (n == LITRYN_PUBLISHING_WRAP_PASSES)
        {
            size_t first = 0;
            while (first < count && first < held_count &&
                   litryn_publishing_anchor_wraps_equal(&found[first], &held[first], 1))
            {
                ++first;
            }
            report->wraps_unsettled = true;
            report->unsettled = first < count ? found[first].wrap.value : held[first].wrap.value;
            break;
        }
        litryn_publishing_anchor_wrap *next = NULL;
        if (count > SIZE_MAX / sizeof(*next))
        {
            r = LITRYN_ERROR_LIMIT;
        }
        else if (count)
        {
            r = litryn_allocate(allocator, count * sizeof(*next),
                                _Alignof(litryn_publishing_anchor_wrap), (void **)&next);
        }
        if (r == LITRYN_OK && count)
        {
            memcpy(next, found, count * sizeof(*next));
        }
        pass_over(q, out);
        litryn_publication_compile_report_release(report);
        if (held)
        {
            litryn_deallocate(allocator, held, held_count * sizeof(*held),
                              _Alignof(litryn_publishing_anchor_wrap));
        }
        held = next;
        held_count = r == LITRYN_OK ? count : 0;
        if (r != LITRYN_OK)
        {
            *report = (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX}};
            break;
        }
        /* Every pass after the first composes beside wraps, and keeps its results as settled. */
        pass.wraps_settling = true;
        pass.wraps_provisional = false;
    }
    if (r == LITRYN_OK && held_count)
    {
        /* The places the kept graph composed beside are the report's: a host building this
         * revision's graph again builds it with them. */
        litryn_publishing_view graph;
        r = litryn_publishing_get(out->graph, &graph);
        r = r == LITRYN_OK ? litryn_native_flow_report_anchor_wraps(&report->flow, allocator,
                                                                    graph.anchor_wraps,
                                                                    graph.anchor_wrap_count)
                           : r;
        report->sized = r == LITRYN_OK; /* As settled places are (settle_places). */
        if (r != LITRYN_OK)
        {
            litryn_publication_compiled_destroy(out);
            litryn_publication_compile_report_release(report);
            *report = (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX}};
        }
    }
    if (held)
    {
        litryn_deallocate(allocator, held, held_count * sizeof(*held),
                          _Alignof(litryn_publishing_anchor_wrap));
    }
    return r;
}

/* The first page reference, in source order, whose value is not where the table sets its target;
 * SIZE_MAX when every one is. */
static size_t unsettled(const litryn_semantic_page *reads, size_t count,
                        const litryn_semantic_pages *table)
{
    size_t first = SIZE_MAX;
    for (size_t k = 0; k < count; ++k)
    {
        if (strcmp(litryn_semantic_page_of(table, reads[k].label), reads[k].page) &&
            (first == SIZE_MAX || reads[k].origin.start < reads[first].origin.start))
        {
            first = k;
        }
    }
    return first;
}

/* Each settled read of a page that was set but has no number, its numbering none (LANGUAGE §7):
 * a located problem standing as `?`. A target set on no page is overset or unplaced, its own
 * problem. */
static void unlabelled(const litryn_semantic_page *reads, size_t count,
                       const litryn_semantic_pages *table,
                       litryn_publication_compile_report *report)
{
    for (size_t k = 0; k < count; ++k)
    {
        if (reads[k].page[0] || !litryn_semantic_page_find(table, reads[k].label))
        {
            continue;
        }
        const size_t room = sizeof(report->unlabelled) / sizeof(report->unlabelled[0]);
        if (report->unlabelled_count < room)
        {
            litryn_semantic_issue *issue = &report->unlabelled[report->unlabelled_count];
            /* A target's id names it, in the publication's reads; a field's key (`#count`,
             * `@offset:story`) is internal. */
            const bool named = reads[k].label[0] != '#' && reads[k].label[0] != '@';
            *issue = (litryn_semantic_issue){.kind = LITRYN_SEMANTIC_UNLABELLED_PAGE,
                                             .origin = reads[k].origin,
                                             .label = named ? reads[k].label : ""};
        }
        ++report->unlabelled_count;
    }
}

void litryn_publication_first_pages_release(litryn_publication_first_pages *x)
{
    if (x)
    {
        litryn_vector_destroy(&x->pages);
        litryn_vector_destroy(&x->measures);
        litryn_held_text_destroy(&x->names);
        *x = (litryn_publication_first_pages){0};
    }
}

/* Keeps the first pass's pages as `out`, its own copies; none when that pass composed beside wraps
 * or there is no room. */
static void first_pages_keep(litryn_allocator allocator, const litryn_publication_compiled *made,
                             const litryn_publishing_view *graph,
                             const litryn_semantic_pages *pages, unsigned wrap_passes,
                             litryn_publication_first_pages *out)
{
    litryn_publication_first_pages_release(out);
    litryn_held_text_init(&out->names, allocator);
    litryn_result r = wrap_passes == 1
                          ? litryn_vector_init(&out->pages, allocator, sizeof(litryn_semantic_page),
                                               _Alignof(litryn_semantic_page))
                          : LITRYN_ERROR_LIMIT;
    r = r == LITRYN_OK ? litryn_vector_init(&out->measures, allocator, sizeof(litryn_layout_unit),
                                            _Alignof(litryn_layout_unit))
                       : r;
    r = r == LITRYN_OK ? litryn_native_publication_flow_measures(
                             made->publication, graph->source_story_count, &out->measures)
                       : r;
    for (size_t i = 0; r == LITRYN_OK && i < pages->count; ++i)
    {
        litryn_semantic_page page = {0};
        r = litryn_held_text_copy(&out->names, pages->items[i].label, &page.label);
        r = r == LITRYN_OK ? litryn_held_text_copy(&out->names, pages->items[i].page, &page.page)
                           : r;
        r = r == LITRYN_OK ? litryn_vector_append(&out->pages, &page, 1) : r;
    }
    out->known = r == LITRYN_OK;
    if (!out->known)
    {
        litryn_publication_first_pages_release(out);
    }
}

static bool first_pages_equal(const litryn_publication_first_pages *x,
                              const litryn_publication_first_pages *y)
{
    const litryn_semantic_page *a = x->pages.data;
    const litryn_semantic_page *b = y->pages.data;
    bool equal = x->known && y->known && x->pages.length == y->pages.length;
    for (size_t i = 0; equal && i < x->pages.length; ++i)
    {
        equal = !strcmp(a[i].label, b[i].label) && !strcmp(a[i].page, b[i].page);
    }
    return equal;
}

/* Verify's check of pages held: the first pass of the same publication compiled cold, with no
 * store, retained story or earlier result, sets them too. It changes nothing the route keeps. */
/* What first_pages_check holds apart from the stack of the compile that calls it, which it calls
 * in turn. */
typedef struct first_pages_cold
{
    litryn_publication_compile_request cold;
    litryn_publication_compiled made;
    litryn_publication_compile_report report;
} first_pages_cold;

static litryn_result first_pages_check(litryn_allocator allocator,
                                       const litryn_publication_compile_request *q,
                                       const litryn_publication_first_pages *held)
{
    first_pages_cold *c = NULL;
    litryn_result r =
        litryn_allocate(allocator, sizeof(*c), _Alignof(first_pages_cold), (void **)&c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(c, 0, sizeof(*c));
    c->cold = (litryn_publication_compile_request){.document = q->document,
                                                   .syntax = q->syntax,
                                                   .publication = q->publication,
                                                   .fonts = q->fonts,
                                                   .shaping = q->shaping,
                                                   .hyphenation = q->hyphenation,
                                                   .projection = q->projection,
                                                   .storage_bytes = q->storage_bytes,
                                                   .resources = q->resources,
                                                   .resource_count = q->resource_count,
                                                   .authored_lineage = q->authored_lineage,
                                                   .faces_kept = q->faces_kept,
                                                   .queries_elsewhere = q->queries_elsewhere,
                                                   .libraries = q->libraries};
    c->report.flow.failed = SIZE_MAX;
    r = litryn_publication_compile(allocator, &c->cold, &c->made, &c->report);
    if (r == LITRYN_OK && !first_pages_equal(held, &c->report.first_pages))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publication_compiled_destroy(&c->made);
    litryn_publication_compile_report_release(&c->report);
    litryn_deallocate(allocator, c, sizeof(*c), _Alignof(first_pages_cold));
    return r;
}

/* Keeps a table as `out`, its own copies; none when there is no room. */
static void settled_keep(litryn_allocator allocator, const litryn_semantic_pages *pages,
                         litryn_publication_first_pages *out)
{
    litryn_publication_first_pages_release(out);
    litryn_held_text_init(&out->names, allocator);
    litryn_result r = litryn_vector_init(&out->pages, allocator, sizeof(litryn_semantic_page),
                                         _Alignof(litryn_semantic_page));
    r = r == LITRYN_OK ? litryn_vector_init(&out->measures, allocator, sizeof(litryn_layout_unit),
                                            _Alignof(litryn_layout_unit))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&out->pages, pages->count) : r;
    for (size_t i = 0; r == LITRYN_OK && i < pages->count; ++i)
    {
        litryn_semantic_page page = {0};
        r = litryn_held_text_copy(&out->names, pages->items[i].label, &page.label);
        r = r == LITRYN_OK ? litryn_held_text_copy(&out->names, pages->items[i].page, &page.page)
                           : r;
        r = r == LITRYN_OK ? litryn_vector_append(&out->pages, &page, 1) : r;
    }
    out->known = r == LITRYN_OK;
    if (!out->known)
    {
        litryn_publication_first_pages_release(out);
    }
}

/* The entry a table's key names (`#e<entry>`), else SIZE_MAX. */
static size_t entry_key(const char *label)
{
    if (label[0] != '#' || label[1] != 'e' || label[2] < '0' || label[2] > '9')
    {
        return SIZE_MAX;
    }
    size_t e = 0;
    for (const char *c = label + 2; *c; ++c)
    {
        if (*c < '0' || *c > '9' || e > (SIZE_MAX - 9) / 10)
        {
            return SIZE_MAX;
        }
        e = e * 10 + (size_t)(*c - '0');
    }
    return e;
}

static int by_size(const void *a, const void *b)
{
    const size_t x = *(const size_t *)a;
    const size_t y = *(const size_t *)b;
    return (x > y) - (x < y);
}

/* States in `document` which entries' pages `pages` sets elsewhere than the settled table of the
 * publication the edit is stated since: one merge of the two tables, both by label. Nothing is
 * stated without a placed table or a settled one, or with no room. */
static void pages_state(const litryn_publication_compile_request *q,
                        const litryn_semantic_pages *pages, litryn_vector *changed,
                        litryn_document_request *document)
{
    document->document.pages_stated = false;
    document->document.pages_changed = NULL;
    document->document.pages_changed_count = 0;
    const litryn_publication_first_pages *was = q->settled_pages;
    if (!was || !was->known || !q->change.stated || !pages->placed)
    {
        return;
    }
    litryn_vector_clear(changed);
    const litryn_semantic_page *a = pages->items;
    const litryn_semantic_page *b = was->pages.data;
    const size_t n = pages->count;
    const size_t m = was->pages.length;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0, j = 0; r == LITRYN_OK && (i < n || j < m);)
    {
        const int order = i == n ? 1 : j == m ? -1 : strcmp(a[i].label, b[j].label);
        const char *label = order <= 0 ? a[i].label : b[j].label;
        const bool differs = order || strcmp(a[i].page, b[j].page);
        const size_t e = differs ? entry_key(label) : SIZE_MAX;
        r = e != SIZE_MAX ? litryn_vector_append(changed, &e, 1) : r;
        i += order <= 0;
        j += order >= 0;
    }
    if (r != LITRYN_OK)
    {
        return;
    }
    /* By entry, each once: the tables order their keys as text. */
    size_t *e = changed->data;
    if (changed->length > 1)
    {
        qsort(e, changed->length, sizeof(*e), by_size);
    }
    size_t kept = 0;
    for (size_t k = 0; k < changed->length; ++k)
    {
        if (!kept || e[kept - 1] != e[k])
        {
            e[kept++] = e[k];
        }
    }
    changed->length = kept;
    document->document.pages_stated = true;
    document->document.pages_changed = changed->data;
    document->document.pages_changed_count = kept;
}

/* Page references settle (LANGUAGE §12): the first composition reads the fixed assumption,
 * never an earlier publication's values, so the result is a function of the source alone; each
 * next one reads where the last set every target, until all read what they were set with. Text
 * that reads no page composes once. Unsettled after four is an error at the first unsettled
 * reference. Kept stories whose reads still hold are reused across passes like across edits. */
litryn_result litryn_publication_compile(litryn_allocator allocator,
                                         const litryn_publication_compile_request *q,
                                         litryn_publication_compiled *out,
                                         litryn_publication_compile_report *report)
{
    if (!q || !out || !report)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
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
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&tables[0]);
        *report = (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX}};
        return r;
    }
    litryn_semantic_pages pages = {0};
    litryn_publishing *passed = NULL;
    litryn_publication_compile_request stopped = *q;
    stopped.passed = &passed;
    size_t searches = 0;
    /* An edit inside one paragraph that moves no line of the first pass leaves the pages it set
     * as they were, so the second is composed with them alone (PUBLISHING "The first pass's
     * pages"). Whether it does shows before anything is placed; then both run, the retained
     * story results as they were. Under verify the pages held must be the ones a cold compile's
     * first pass sets. */
    const litryn_publication_first_pages *holding = NULL;
    litryn_publication_first_pages first_pages = {0};
    litryn_publication_first_pages settled = {0};
    /* The entries whose pages each pass states changed (pages_state). */
    litryn_vector changed;
    litryn_vector_init(&changed, allocator, sizeof(size_t), _Alignof(size_t));
    stopped.first_pages = NULL;
    /* Preparing the same revision again needs the same first-pass pages.
     * Replaying the assumed values can replace plans still used by a
     * retained settled story. Recaptures must meet the usual hold checks. */
    if (q->first_pages && q->first_pages->known && q->change.stated &&
        (q->change.splice_count || q->change.since == q->change.revision) && q->stores.reuse &&
        q->stories && !q->expected_wraps && !q->paragraph_edits_full && q->checkpoint)
    {
        holding = stopped.first_pages = q->first_pages;
        pages = (litryn_semantic_pages){
            .items = holding->pages.data, .count = holding->pages.length, .placed = true};
    }
    for (unsigned pass = holding ? 2 : 1;; ++pass)
    {
        pages_state(q, &pages, &changed, &stopped.document);
        r = compile_once(allocator, &stopped, &pages, out, report);
        /* A story stopped at fewer pages than another's sources asked for (PUBLISHING "Pending
         * pages") composes again with that stop, the stories that hold it kept; past a few such
         * passes every page is exact. */
        while (r == LITRYN_OK && stopped.exact_pages)
        {
            const size_t highest = litryn_native_publication_raised_stop(out->publication);
            if (!highest)
            {
                break;
            }
            pass_over(&stopped, out);
            litryn_publication_compile_report_release(report);
            stopped.exact_pages = ++stopped.stop_passes < 3 ? highest : 0;
            r = compile_once(allocator, &stopped, &pages, out, report);
        }
        if (holding && pass == 2)
        {
            const bool held = r == LITRYN_OK;
            if (held && q->pages == LITRYN_PUBLICATION_REUSE_VERIFY)
            {
                r = first_pages_check(allocator, q, holding);
                if (r != LITRYN_OK)
                {
                    litryn_publication_compiled_destroy(out);
                    break;
                }
            }
            stopped = *q;
            stopped.passed = &passed;
            stopped.first_pages = NULL;
            if (!held)
            {
                pass_over(&stopped, out);
                litryn_publication_compile_report_release(report);
                *report = (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX}};
                r = litryn_story_store_restore(q->stories, q->checkpoint);
                if (r != LITRYN_OK)
                {
                    break;
                }
                holding = NULL;
                pages = (litryn_semantic_pages){0};
                pass = 0;
                continue;
            }
        }
        report->page_passes = pass;
        report->page_pass_searches = searches;
        if (r != LITRYN_OK)
        {
            break;
        }
        const litryn_semantic_page *reads = NULL;
        size_t count = 0;
        litryn_native_publication_page_reads(out->publication, &reads, &count);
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
        if (pass == 1)
        {
            /* Not keeping them only loses the next compile's. */
            first_pages_keep(allocator, out, &graph, &set, report->wrap_passes, &first_pages);
        }
        if (first == SIZE_MAX)
        {
            unlabelled(reads, count, &set, report);
            /* Not keeping them only loses the next compile's statement of pages. */
            settled_keep(allocator, &set, &settled);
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
        pass_over(&stopped, out);
        litryn_publication_compile_report_release(report);
        pages = set;
    }
    report->first_pages = first_pages;
    report->first_pages_held = r == LITRYN_OK && holding;
    report->settled_pages = settled;
    if (r != LITRYN_OK)
    {
        litryn_publication_first_pages_release(&report->settled_pages);
    }
    litryn_publishing_destroy(passed);
    litryn_vector_destroy(&changed);
    litryn_vector_destroy(&tables[0]);
    litryn_vector_destroy(&tables[1]);
    litryn_held_text_destroy(&keys[0]);
    litryn_held_text_destroy(&keys[1]);
    return r;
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
        /* A proof holds pages: a document with none is reported, never given a blank one. Written
         * with its problems, they stand in, the document's meaning's among them. */
        size_t blocked = checked.blocked;
        for (size_t i = 0; problems && i < checked.stories; ++i)
        {
            blocked -= checked.flags[i] == LITRYN_NATIVE_PROOF_SEMANTIC;
        }
        if (blocked || !checked.pages)
        {
            litryn_native_preflight_release(&checked);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Same bounded painter allowances as complete-publication SVG.
         * Caller cap can narrow output, never enlarge the native allowance. */
        litryn_text_svg_limits limits = {SIZE_MAX,  LITRYN_TEXT_SVG_SEGMENTS_UNBOUNDED,
                                         SIZE_MAX,  SIZE_MAX,
                                         SIZE_MAX,  SIZE_MAX,
                                         INT64_MAX, 0,
                                         false,     NULL,
                                         0,         false,
                                         0,         NULL,
                                         0,         false,
                                         false};
        if (cap < limits.output_bytes)
        {
            limits.output_bytes = cap;
        }
        limits.uncompressed = pdf && uncompressed;
        /* Every format refuses a face its licence keeps out of output; PDF/X-4 also what it
         * cannot take; each with every located reason. */
        litryn_publication_output plain = {0};
        litryn_publication_output *f = form ? form : &plain;
        const bool x4 = pdf && f->x4;
        size_t faces = 0;
        f->count = 0;
        r = litryn_native_scene_embedding(scene, graph, allocator, f->licensed, f->licensed_count,
                                          f->problems, f->cap, &faces);
        if (r == LITRYN_OK && x4)
        {
            const size_t room = faces < f->cap ? f->cap - faces : 0;
            r = litryn_native_scene_pdfx(scene, graph, allocator, room ? f->problems + faces : NULL,
                                         room, &f->count, f->warnings, f->warning_cap,
                                         &f->warning_count);
        }
        f->count += faces;
        if (r != LITRYN_OK || f->count)
        {
            litryn_native_preflight_release(&checked);
            return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_text_svg_work work;
        r = x4    ? litryn_native_scene_pdf_x4(scene, allocator, f->time, limits, &bytes, &work)
            : pdf ? litryn_native_scene_pdf(scene, allocator, limits, &bytes, &work)
                  : litryn_native_scene_svg_page(scene, allocator, page, limits, &bytes, &work);
        if (r != LITRYN_OK)
        {
            litryn_vector_destroy(&bytes);
            litryn_native_preflight_release(&checked);
            return r;
        }
        *output = bytes;
    }
    *report = checked; /* The caller now owns its flags. */
    return LITRYN_OK;
}

litryn_result
litryn_publication_reflowable(const litryn_native_scene *scene, const litryn_source *source,
                              const litryn_authored_result *authored,
                              const litryn_publishing *graph, litryn_allocator allocator,
                              bool problems, const char *name, size_t limit,
                              litryn_native_preflight *report, litryn_native_html *out)
{
    litryn_native_preflight checked;
    litryn_result r = litryn_native_scene_preflight(scene, source, authored, graph, &checked);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t blocked = checked.blocked;
    for (size_t i = 0; problems && i < checked.stories; ++i)
    {
        blocked -= checked.flags[i] == LITRYN_NATIVE_PROOF_SEMANTIC;
    }
    /* Only faces whose own licence lets a document embed them go in it (native_scene_fonts.h),
     * so no licence keeps its text out. */
    r = blocked || !checked.pages
            ? LITRYN_ERROR_INVALID_ARGUMENT
            : litryn_native_scene_html(scene, authored, litryn_publishing_semantics(graph),
                                       allocator, name, limit, out);
    if (r != LITRYN_OK)
    {
        litryn_native_preflight_release(&checked);
        return r;
    }
    *report = checked;
    return LITRYN_OK;
}

void litryn_publication_pictures_release(litryn_publication_pictures *p)
{
    if (p && p->items)
    {
        litryn_deallocate(p->allocator, p->items, p->count * sizeof(*p->items),
                          _Alignof(litryn_publishing_picture));
    }
    if (p && p->bytes)
    {
        litryn_deallocate(p->allocator, p->bytes, p->length, 1);
    }
    if (p)
    {
        *p = (litryn_publication_pictures){.allocator = p->allocator};
    }
}

void litryn_publication_compile_report_release(litryn_publication_compile_report *report)
{
    if (report)
    {
        litryn_native_flow_report_release(&report->flow);
        litryn_native_publication_report_release(&report->produced);
        litryn_publication_pictures_release(&report->pictures);
        litryn_publication_first_pages_release(&report->first_pages);
        litryn_publication_first_pages_release(&report->settled_pages);
        litryn_held_text_destroy(&report->text);
        report->dependency = (litryn_publishing_dependency){0};
    }
}

litryn_result litryn_publication_pictures_copy(litryn_allocator allocator,
                                               const litryn_publishing_pictures *pictures,
                                               litryn_publication_pictures *kept)
{
    litryn_publication_pictures_release(kept);
    size_t length = 0;
    for (size_t i = 0; i < pictures->count; ++i)
    {
        if (pictures->items[i].length > SIZE_MAX - length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        length += pictures->items[i].length;
    }
    if (!pictures->count || pictures->count > SIZE_MAX / sizeof(*kept->items))
    {
        return pictures->count ? LITRYN_ERROR_OVERFLOW : LITRYN_OK;
    }
    kept->allocator = allocator;
    litryn_result r = litryn_allocate(allocator, pictures->count * sizeof(*kept->items),
                                      _Alignof(litryn_publishing_picture), (void **)&kept->items);
    kept->count = r == LITRYN_OK ? pictures->count : 0;
    if (r == LITRYN_OK && length)
    {
        r = litryn_allocate(allocator, length, 1, (void **)&kept->bytes);
        kept->length = r == LITRYN_OK ? length : 0;
    }
    if (r != LITRYN_OK)
    {
        litryn_publication_pictures_release(kept);
        return r;
    }
    size_t at = 0;
    for (size_t i = 0; i < pictures->count; ++i)
    {
        kept->items[i] = pictures->items[i];
        kept->items[i].spelling = kept->bytes + at;
        if (pictures->items[i].length)
        {
            memcpy(kept->bytes + at, pictures->items[i].spelling, pictures->items[i].length);
        }
        at += pictures->items[i].length;
    }
    return LITRYN_OK;
}

litryn_result litryn_publication_resolution_warnings(const litryn_native_scene *scene,
                                                     const litryn_publishing *graph,
                                                     litryn_allocator allocator,
                                                     litryn_publishing_warning *warnings,
                                                     uint32_t *lowest, const char **paths,
                                                     size_t cap, size_t *count)
{
    if (!scene || !graph || !count || (cap && !warnings))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *count = 0;
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(graph, &view);
    litryn_vector uses = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_native_scene_image_uses(scene, allocator, &uses);
    }
    const litryn_native_image_use *use = uses.data;
    for (size_t i = 0; r == LITRYN_OK && i < uses.length; ++i)
    {
        uint32_t least = use[i].ppi[0] < use[i].ppi[1] ? use[i].ppi[0] : use[i].ppi[1];
        if (use[i].omitted || least >= LITRYN_PUBLISHING_LOW_PPI)
        {
            continue;
        }
        bool earlier = false; /* One warning a file: at its lowest. */
        for (size_t k = 0; k < i && !earlier; ++k)
        {
            const uint32_t other = use[k].ppi[0] < use[k].ppi[1] ? use[k].ppi[0] : use[k].ppi[1];
            earlier = !use[k].omitted && other < LITRYN_PUBLISHING_LOW_PPI &&
                      !memcmp(use[k].digest, use[i].digest, sizeof(use[i].digest));
        }
        if (earlier)
        {
            continue;
        }
        size_t lowest_use = i;
        for (size_t k = i + 1; k < uses.length; ++k)
        {
            const uint32_t other = use[k].ppi[0] < use[k].ppi[1] ? use[k].ppi[0] : use[k].ppi[1];
            if (!use[k].omitted && other < least &&
                !memcmp(use[k].digest, use[i].digest, sizeof(use[i].digest)))
            {
                least = other;
                lowest_use = k;
            }
        }
        if (*count < cap)
        {
            litryn_publishing_warning *w = &warnings[*count];
            *w = (litryn_publishing_warning){.kind = LITRYN_PUBLISHING_WARNING_LOW_RESOLUTION};
            const char *path = "";
            for (size_t k = 0; k < view.resource_count && !path[0]; ++k)
            {
                if (!memcmp(view.resources[k].digest, use[i].digest, 32) &&
                    !view.resources[k].pdf_page)
                {
                    path = view.resources[k].path;
                }
            }
            /* At the \image of its lowest placement when that is a page tree's, else at the
             * first naming the file. */
            const size_t own = use[lowest_use].source - view.graphic_count;
            if (use[lowest_use].source >= view.graphic_count && own < view.image_count &&
                !memcmp(view.resources[view.images[own].resource].digest, use[i].digest, 32))
            {
                w->origin = view.images[own].file;
            }
            for (size_t k = 0; k < view.image_count && !w->origin.length; ++k)
            {
                if (!memcmp(view.resources[view.images[k].resource].digest, use[i].digest, 32))
                {
                    w->origin = view.images[k].file;
                }
            }
            if (lowest)
            {
                lowest[*count] = least;
            }
            if (paths)
            {
                paths[*count] = path; /* The graph's. */
            }
        }
        ++*count;
    }
    litryn_vector_destroy(&uses);
    return r;
}
