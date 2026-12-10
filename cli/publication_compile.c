#include "publication_compile.h"
#include "library.h"
#include "native_policy.h"
#include "preview_policy.h"
#include <string.h>

litryn_evaluated_limits litryn_publication_projection_limits(void)
{
    return (litryn_evaluated_limits){SIZE_MAX, SIZE_MAX, SIZE_MAX, 1000, SIZE_MAX, 4000000, 1000};
}

litryn_raster_limits litryn_publication_resource_limits(void)
{
    /* No fixed ceiling on an image (ROADMAP D11): decoding is bounded by the memory it really
     * gets, and refuses cleanly when an allocation fails. */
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
        struct stat metadata;
        r = litryn_native_read_file(allocator, paths[i], SIZE_MAX, files + i, &metadata);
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
                                                const litryn_library_bank *bank, size_t *failed,
                                                litryn_font_opentype **out)
{
    *failed = SIZE_MAX;
    /* One face per declaration, sized to them (ROADMAP D11). */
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
        if (!litryn_library_bank_asset(bank, f->path, &asset))
        {
            *failed = i;
            litryn_deallocate(allocator, faces, view->font_count * sizeof(*faces),
                              _Alignof(litryn_font_opentype_face));
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        faces[i] = (litryn_font_opentype_face){
            .family = f->family,
            .family_length = f->family_length,
            .weight = f->bold ? LITRYN_TYPOGRAPHY_BOLD : LITRYN_TYPOGRAPHY_NORMAL_WEIGHT,
            .style = f->italic ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE,
            .file = {.bytes = asset.bytes, .length = asset.length}};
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
                *failed = i;
            }
            litryn_font_opentype_destroy(alone);
        }
    }
    litryn_deallocate(allocator, faces, view->font_count * sizeof(*faces),
                      _Alignof(litryn_font_opentype_face));
    return r;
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
        .projection = q->projection,
        .capture = litryn_native_capture_default_limits(),
        .reuse = q->stores.reuse && graph->story_count ? stores : NULL,
        .reuse_count = q->stores.reuse ? graph->story_count : 0,
        /* Sizing takes each story's kept paragraphs as its evaluation does. */
        .stories = q->stores.reuse ? q->stories : NULL,
        .pages = q->pages,
        .authored_lineage = q->authored_lineage};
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
                                                      .grown_count = report->flow.grown_count};
        r = litryn_preview_graph_composing(
            allocator, document->document.source, document->document.source_id,
            document->document.authored, &counts, q->libraries, !document->untrusted, &resolved);
        if (r == LITRYN_OK && resolved.outcome != LITRYN_PUBLISHING_READY)
        {
            r = LITRYN_ERROR_LIMIT; /* The resolved counts did not build a graph. */
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_publishing_destroy(resolved.result);
        return r;
    }
    litryn_publishing_destroy(*minimum);
    *minimum = resolved.result;
    document->document.publishing = resolved.result;
    report->sized = true;
    return LITRYN_OK;
}

/* One plan store per story, in storage sized to them (ROADMAP D11). */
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
             unsigned *anchors, size_t anchor_count, litryn_native_page_marks *marks)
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
    const litryn_native_publication_request request = {
        .document = *document,
        .syntax = q->syntax,
        .publication = q->publication,
        .fonts = q->fonts,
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
        .effects = {.cache = q->stores.reuse ? q->effects : NULL,
                    .verify = q->pages == LITRYN_PUBLICATION_REUSE_VERIFY},
        .authored_lineage = q->authored_lineage,
        .semantics = semantics,
        .anchors = anchors,
        .anchor_count = anchor_count,
        .marks = marks};
    return litryn_native_publication_create(allocator, &request, publication, &report->produced);
}

static litryn_result
produce(litryn_allocator allocator, const litryn_publication_compile_request *q,
        const litryn_document_request *document, const litryn_publishing_view *graph,
        litryn_document_semantics *semantics, litryn_native_publication **publication,
        litryn_publication_compile_report *report, unsigned *anchors, size_t anchor_count,
        litryn_native_page_marks *marks)
{
    litryn_paragraph_reuse **stores = NULL;
    const litryn_result created = stores_create(allocator, graph->story_count, &stores);
    if (created != LITRYN_OK)
    {
        return created;
    }
    const litryn_result r = produce_with(allocator, q, document, graph, semantics, publication,
                                         report, stores, anchors, anchor_count, marks);
    stores_destroy(allocator, stores, graph->story_count);
    return r;
}

/* One composition at the given counts. Exact: it is *out, its counts the report's. Otherwise
 * nothing of it survives, except an estimate of better counts when one is asked for. */
static litryn_result speculate_at(litryn_allocator allocator,
                                  const litryn_publication_compile_request *q,
                                  const litryn_document_request *minimum,
                                  litryn_document_semantics *semantics, const unsigned *at,
                                  size_t count, unsigned *estimate, bool *estimated,
                                  litryn_publication_compiled *out,
                                  litryn_publication_compile_report *report, bool *exact)
{
    *exact = false;
    *estimated = false;
    /* Where the last ready composition put the pages written in paginate text: this one must
     * put them there too. A copy is seeded for this composition to overwrite. */
    const size_t places = q->expected_after_count;
    const litryn_publishing_occurrences counts = {.counts = at,
                                                  .count = count,
                                                  .after = q->expected_after,
                                                  .after_count = places,
                                                  .marks = q->expected_marks,
                                                  .mark_count = q->expected_mark_count,
                                                  .grown = q->expected_grown,
                                                  .grown_count = q->expected_grown_count};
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
    litryn_publishing_report resolved = {0};
    litryn_result r = litryn_preview_graph_composing(
        allocator, minimum->document.source, minimum->document.source_id,
        minimum->document.authored, &counts, q->libraries, !minimum->untrusted, &resolved);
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
                        places, &flow.marks);
        }
        *exact = r == LITRYN_OK &&
                 litryn_native_publication_flow_exact(publication, &view, &flow) &&
                 (!places || !memcmp(anchors, q->expected_after, places * sizeof(unsigned))) &&
                 litryn_native_page_marks_equal(flow.marks.marks, flow.marks.count,
                                                q->expected_marks, q->expected_mark_count);
        *estimated = r == LITRYN_OK && !*exact && estimate &&
                     litryn_native_publication_flow_estimate(publication, &view, estimate);
    }
    if (anchors)
    {
        litryn_deallocate(allocator, anchors, places * sizeof(unsigned), _Alignof(unsigned));
    }
    if (!*exact)
    {
        litryn_native_flow_report_release(&flow);
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(resolved.result);
        report->produced = (litryn_native_publication_report){0};
        return r;
    }
    litryn_native_flow_report_release(&report->flow);
    report->flow = flow; /* The report now owns its counts. */
    *out = (litryn_publication_compiled){resolved.result, publication};
    return LITRYN_OK;
}

/* An edit rarely changes a flow's page count, so compose once at the last ready counts.
 * The same composition is what the ordinary route would produce after sizing whenever
 * those counts are exact, so success saves the whole sizing reflow. When they are not, the
 * composition says what they would rather be (a story overset by a line, or one page short of
 * its last): composed once more at those, it is accepted by the same check. Any other result is
 * discarded and the ordinary route runs, with nothing from these attempts surviving; except
 * that under verify a failure is the oracle's refusal and is returned in *failed. */
static bool speculate(litryn_allocator allocator, const litryn_publication_compile_request *q,
                      const litryn_document_request *minimum, const litryn_publishing_view *graph,
                      litryn_document_semantics *semantics, litryn_publication_compiled *out,
                      litryn_publication_compile_report *report, litryn_result *failed)
{
    const size_t count = graph->sequence_count;
    if (q->expected_count != count || (count && !q->expected_counts) ||
        q->expected_grown_count != graph->grown_count ||
        (graph->grown_count && !q->expected_grown) || (!count && !graph->grown_count))
    {
        return false;
    }
    /* The last places of pages written in paginate text are tried with the counts; a different
     * number of such pages has no last places to try. */
    size_t written = 0;
    for (size_t at = 0; at < graph->page_count; ++at)
    {
        written += graph->pages[at].inserted != 0;
    }
    if (written != q->expected_after_count || (written && !q->expected_after))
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
    litryn_result r = speculate_at(allocator, q, minimum, semantics, q->expected_counts, count,
                                   estimate, &estimated, out, report, &exact);
    if (!exact && mark && litryn_story_store_restore(store, mark) != LITRYN_OK && r == LITRYN_OK)
    {
        r = LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (r == LITRYN_OK && !exact && estimated &&
        memcmp(estimate, q->expected_counts, count * sizeof(unsigned)))
    {
        again = true;
        r = speculate_at(allocator, q, minimum, semantics, estimate, count, NULL, &estimated, out,
                         report, &exact);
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
        return false;
    }
    report->sized = true;
    report->speculation =
        again ? LITRYN_PUBLICATION_SPECULATION_ESTIMATED : LITRYN_PUBLICATION_SPECULATION_EXACT;
    report->stage = LITRYN_PUBLICATION_COMPILE_READY;
    return true;
}

/* One composition of the whole publication with a page table: sizing and production read the
 * same values, so a paginate's page count follows the text those values make. */
static litryn_result compile_once(litryn_allocator allocator,
                                  const litryn_publication_compile_request *q,
                                  const litryn_semantic_pages *pages,
                                  litryn_publication_compiled *out,
                                  litryn_publication_compile_report *report)
{
    *report = (litryn_publication_compile_report){.flow = {.failed = SIZE_MAX}};
    litryn_document_request document = q->document;
    document.document.story = 0;
    document.document.pages = pages;
    litryn_publishing_report minimum = {0};
    litryn_result r = LITRYN_OK;
    if (q->minimum && q->minimum->result)
    {
        minimum = *q->minimum;
        *q->minimum = (litryn_publishing_report){0};
    }
    else
    {
        r = litryn_preview_graph_composing(allocator, document.document.source,
                                           document.document.source_id, document.document.authored,
                                           NULL, q->libraries, !document.untrusted, &minimum);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    report->graph = minimum.outcome;
    report->origin = minimum.origin;
    report->hint = minimum.hint;
    report->dependency = minimum.dependency;
    if (minimum.outcome != LITRYN_PUBLISHING_READY)
    {
        litryn_publishing_destroy(minimum.result);
        return LITRYN_ERROR_INVALID_ARGUMENT;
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
    litryn_result failed = LITRYN_OK;
    if (r == LITRYN_OK && report->continuing &&
        speculate(allocator, q, &document, &graph, semantics, out, report, &failed))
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
        r = produce(allocator, q, &document, &graph, semantics, &publication, report, NULL, 0,
                    NULL);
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

/* Page references settle (LANGUAGE_12 §12): the first composition reads the fixed assumption,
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
    for (unsigned pass = 1;; ++pass)
    {
        r = compile_once(allocator, q, &pages, out, report);
        report->page_passes = pass;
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
        litryn_publishing_view graph;
        r = litryn_publishing_get(out->graph, &graph);
        if (r == LITRYN_OK)
        {
            r = litryn_native_publication_page_table(out->publication, &graph,
                                                     litryn_publication_semantics(out), next);
        }
        if (r != LITRYN_OK)
        {
            litryn_publication_compiled_destroy(out);
            break;
        }
        const litryn_semantic_pages set = {
            .items = next->data, .count = next->length, .placed = true};
        const size_t first = unsettled(reads, count, &set);
        if (first == SIZE_MAX)
        {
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
        litryn_publication_compiled_destroy(out);
        litryn_publication_compile_report_release(report);
        pages = set;
    }
    litryn_vector_destroy(&tables[0]);
    litryn_vector_destroy(&tables[1]);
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

litryn_result litryn_publication_proof(const litryn_native_scene *scene,
                                       const litryn_source *source,
                                       const litryn_authored_result *authored,
                                       const litryn_publishing *graph, litryn_allocator allocator,
                                       bool pdf, size_t page, size_t cap,
                                       litryn_publication_pdfx *pdfx,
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
        /* A proof holds pages: a document with none is reported, never given a blank one. */
        if (checked.blocked || !checked.pages)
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
                                         0,         NULL};
        if (cap < limits.output_bytes)
        {
            limits.output_bytes = cap;
        }
        if (pdf && pdfx)
        {
            /* PDF/X-4 refuses, with every located reason, what it cannot take. */
            r = litryn_native_scene_pdfx(scene, graph, allocator, pdfx->problems, pdfx->cap,
                                         &pdfx->count, pdfx->warnings, pdfx->warning_cap,
                                         &pdfx->warning_count);
            if (r != LITRYN_OK || pdfx->count)
            {
                litryn_native_preflight_release(&checked);
                return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        litryn_text_svg_work work;
        r = pdf && pdfx
                ? litryn_native_scene_pdf_x4(scene, allocator, pdfx->time, limits, &bytes, &work)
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

void litryn_publication_compile_report_release(litryn_publication_compile_report *report)
{
    if (report)
    {
        litryn_native_flow_report_release(&report->flow);
    }
}

litryn_result litryn_publication_resolution_warnings(
    const litryn_native_scene *scene, const litryn_publishing *graph, litryn_allocator allocator,
    litryn_publishing_warning *warnings, uint32_t *lowest,
    char (*paths)[LITRYN_PUBLISHING_PATH_BYTES], size_t cap, size_t *count)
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
                memcpy(paths[*count], path, strlen(path) + 1);
            }
        }
        ++*count;
    }
    litryn_vector_destroy(&uses);
    return r;
}
