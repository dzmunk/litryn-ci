#include "authored_update.h"
#include "deflate.h"
#include "document_fixture.h"
#include "document_preview.h"
#include "font_opentype.h"
#include "font_outline.h"
#include "integer_ratio.h"
#include "native_inspection_packet.h"
#include "render_frame.h"
#include "story_document.h"
#include "syntax_evidence.h"
#include "test_inspection_read.h"
#include "test_native_highlight.h"
#include "text_bytes.h"
#include "text_layout.h"
#include "text_svg.h"
#include "typesetting_harfbuzz.h"
#include "utf8.h"
#ifdef LITRYN_TEST_EDITOR
#include "edit_region_checks.h"
#include "live_session.h"
#include "native_presentation.h"
#include "packet_number_checks.h"
#include "story_fixture.h"
#endif
#include <fenv.h>
#include <inttypes.h>
#include <locale.h>
#include <math.h>

#ifdef LITRYN_TEST_EDITOR
static litryn_result whole_edit(litryn_live_session *session, litryn_live_edit_target id,
                                const void *bytes, size_t length, litryn_live_update *update)
{
    litryn_live_snapshot snap;
    litryn_result r = litryn_live_snapshot_get(session, false, &snap);
    if (r != LITRYN_OK)
        return r;
    litryn_native_edit_view d;
    r = litryn_native_edit_get(snap.interaction, &d);
    if (r != LITRYN_OK)
        return r;
    size_t start = SIZE_MAX;
    size_t end = 0;
    id.anchor = SIZE_MAX;
    id.focus = SIZE_MAX;
    for (size_t i = 0; i < d.count * 2; ++i)
    {
        if (test_cell(snap.interaction, i / 2).suppressed)
            continue;
        litryn_native_edit_stop stop;
        r = litryn_native_edit_stop_get(snap.interaction, d.identity, i, &stop);
        if (r != LITRYN_OK)
            return r;
        if (stop.target != id.target)
            continue;
        if (!stop.after && stop.logical < start)
        {
            start = stop.logical;
            id.anchor = i;
        }
        if (stop.after && stop.logical >= end)
        {
            end = stop.logical;
            id.focus = i;
        }
    }
    return litryn_live_edit(session, id, LITRYN_LIVE_EDIT_REPLACE_RANGE, bytes, length, update);
}
#endif

#include "test_native_fonts.h"

static litryn_result font_metrics(void *u, const litryn_line_geometry_font_metrics_request *q,
                                  litryn_line_geometry_font_metrics *out)
{
    return litryn_font_opentype_metrics(u, q, out);
}

static litryn_result fixed_strut(void *u, const litryn_line_geometry_strut_request *q,
                                 litryn_line_geometry_strut *out)
{
    (void)u;
    (void)q;
    *out = (litryn_line_geometry_strut){.above_baseline = LITRYN_LAYOUT_ONE_INCH / 8,
                                        .below_baseline = LITRYN_LAYOUT_ONE_INCH / 24};
    return LITRYN_OK;
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* A strut half as tall again as fixed_strut's. */
static litryn_result taller_strut(void *u, const litryn_line_geometry_strut_request *q,
                                  litryn_line_geometry_strut *out)
{
    (void)u;
    (void)q;
    *out = (litryn_line_geometry_strut){.above_baseline = LITRYN_LAYOUT_ONE_INCH * 3 / 16,
                                        .below_baseline = LITRYN_LAYOUT_ONE_INCH / 16};
    return LITRYN_OK;
}
#endif

/* Page-relative diagnostic bases: the smallest line, cluster and logical start
 * among the draws of the page containing draw i. */
static void page_bases(const litryn_text_display_view *view, size_t i, size_t bases[3])
{
    bases[0] = bases[1] = bases[2] = SIZE_MAX;
    for (size_t p = 0; p < view->page_count; ++p)
    {
        const litryn_glyph_geometry_page held = litryn_text_display_page_at(view, p), *page = &held;
        if (i < page->first_glyph || i - page->first_glyph >= page->glyph_count)
            continue;
        for (size_t j = page->first_glyph; j < page->first_glyph + page->glyph_count; ++j)
        {
            const litryn_text_draw g_record = litryn_text_display_draw_at(view, j);
            const litryn_glyph_geometry_glyph *g = &g_record.geometry;
            const size_t start = litryn_text_display_cluster_at(view, g->cluster).logical_start;
            bases[0] = g->line < bases[0] ? g->line : bases[0];
            bases[1] = g->cluster < bases[1] ? g->cluster : bases[1];
            bases[2] = start < bases[2] ? start : bases[2];
        }
    }
}

/* Read each exact page record by record. Every cluster and draw names its own line,
 * and the page holds exactly as many as its lines. */
static bool exact_pages_name_their_lines(const litryn_text_display_view *v, size_t *exact)
{
    *exact = 0;
    for (size_t page = 0; page < v->page_count; ++page)
    {
        if (!litryn_text_display_page_exact(v, page))
        {
            continue;
        }
        ++*exact;
        const litryn_glyph_geometry_page e = litryn_text_display_page_at(v, page);
        const litryn_text_display_page_records *r = litryn_text_display_records_at(v, page);
        size_t clusters = 0;
        size_t glyphs = 0;
        for (size_t i = e.first_line; i < e.first_line + e.line_count; ++i)
        {
            const litryn_glyph_geometry_line line = litryn_text_display_line_at(v, i);
            CHECK(line.first_cluster == r->first_cluster + clusters &&
                  line.first_glyph == r->first_draw + glyphs);
            for (size_t k = 0; k < line.cluster_count; ++k)
            {
                CHECK(litryn_text_display_page_cluster(r, clusters + k).geometry.line == i);
            }
            for (size_t k = 0; k < line.glyph_count; ++k)
            {
                CHECK(litryn_text_display_page_draw(r, glyphs + k).geometry.line == i);
            }
            clusters += line.cluster_count;
            glyphs += line.glyph_count;
        }
        CHECK(clusters == r->cluster_count && glyphs == r->draw_count);
    }
    return true;
}

/* Independent serialization oracle: expected fields come from the detached
 * display, not the painter or the JavaScript tuple decoder. Scan once in order. */
static bool svg_metadata(const litryn_vector *html, const litryn_text_display_view *view)
{
    const char marker[] = "data-draw=\"";
    const unsigned char *bytes = html->data;
    size_t at = 0;
    for (size_t i = 0; i < view->draw_count; ++i)
    {
        while (at + sizeof(marker) - 1 <= html->length &&
               memcmp(bytes + at, marker, sizeof(marker) - 1))
            ++at;
        CHECK(at + sizeof(marker) - 1 <= html->length);
        at += sizeof(marker) - 1;
        const litryn_text_draw d_record = litryn_text_display_draw_at(view, i);
        const litryn_text_draw *d = &d_record;
        const litryn_glyph_geometry_glyph *g = &d->geometry;
        const litryn_text_display_cluster c_record =
            litryn_text_display_cluster_at(view, g->cluster);
        const litryn_text_display_cluster *c = &c_record;
        size_t bases[3];
        page_bases(view, i, bases);
        char expected[512];
        const int n =
            snprintf(expected, sizeof(expected),
                     "3 %zu %" PRIu64 " %" PRIu32 " %" PRId64 " %" PRId64 " %" PRId64 " %" PRIu64
                     " %" PRIu64 " %" PRIu32 " %" PRIu64 " %" PRIu64 " %zu %zu %zu\"",
                     g->line - bases[0], g->face.value, g->glyph, g->inline_origin, g->block_origin,
                     litryn_text_display_style_at(view, d->style).materialized_size,
                     litryn_text_display_style_at(view, d->style).size.absolute.numerator,
                     litryn_text_display_style_at(view, d->style).size.absolute.denominator,
                     litryn_text_display_style_at(view, d->style).units_per_em,
                     g->horizontal_scale_numerator, g->horizontal_scale_denominator,
                     g->cluster - bases[1], c->logical_start - bases[2], (size_t)c->logical_length);
        CHECK(n > 0 && (size_t)n < sizeof(expected) && (size_t)n <= html->length - at);
        CHECK(!memcmp(bytes + at, expected, (size_t)n));
        at += (size_t)n;
    }
    for (; at + sizeof(marker) - 1 <= html->length; ++at)
        CHECK(memcmp(bytes + at, marker, sizeof(marker) - 1));
    return true;
}

static litryn_text_svg_limits svg_limits(void)
{
    return (litryn_text_svg_limits){.outlines = 10000,
                                    .segments = 1000000,
                                    .output_bytes = 16000000,
                                    .font_bytes = 4000000,
                                    .faces = 4,
                                    .storage_bytes = 48000000,
                                    .provider_work = 10000000};
}

static litryn_text_layout_request layout_input(const litryn_text_itemization *items,
                                               litryn_font_opentype *fonts,
                                               litryn_typesetting_harfbuzz_context *hb)
{
    return (litryn_text_layout_request){
        .items = items,
        .resolve_font = litryn_font_opentype_resolve,
        .font_user = fonts,
        .shape = litryn_typesetting_harfbuzz_shape,
        .shape_user = hb,
        .metrics = font_metrics,
        .metrics_user = fonts,
        .face_metrics = litryn_font_opentype_face_metrics,
        .face_metrics_user = fonts,
        .strut = fixed_strut,
        .resources = litryn_font_opentype_resources(fonts),
        .hyphenation = TEST_HYPHENATION,
        .publication = UINT64_MAX,
        .resource_namespace = UINT64_MAX,
        .measure = LITRYN_LAYOUT_ONE_INCH * 5,
        .page_extent = LITRYN_LAYOUT_ONE_INCH * 7,
        .limits = {10000, 10000, 100000, 100000, 100000, 4000000, 64000000}};
}

static bool incremental_roundtrip(fixture *f, const char *text)
{
    const char *word = strstr(text, "Opening");
    CHECK(word);
    const size_t offset = (size_t)(word - text);
    const size_t length = strlen(text);
    litryn_authored_result *initial;
    litryn_authored_sidecar *sidecar;
    litryn_allocator a = litryn_allocator_system();
    CHECK(litryn_authored_update_initialize(a, f->source, f->syntax, source_id, &initial, &sidecar,
                                            NULL) == LITRYN_OK);
    litryn_authored_result_destroy(f->authored);
    f->authored = initial;
    for (unsigned i = 0; i < 2; ++i)
    {
        const litryn_u64 revision = litryn_source_revision(f->source);
        const litryn_source_edit edit = {offset, 1, i ? "O" : "o", 1};
        const litryn_text_change change = {offset, 1, 1};
        const litryn_text_transition transition = {revision, revision + 1, length,
                                                   length,   &change,      1};
        CHECK(litryn_source_apply(f->source, revision, &edit, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK);
        litryn_syntax_evidence *evidence;
        CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                                  &evidence) == LITRYN_OK);
        litryn_authored_result *next;
        litryn_authored_sidecar *next_sidecar;
        CHECK(litryn_authored_update(f->authored, sidecar, f->source, f->syntax, source_id,
                                     &transition, evidence, &next, &next_sidecar,
                                     NULL) == LITRYN_OK);
        litryn_syntax_evidence_destroy(evidence);
        litryn_authored_sidecar_destroy(sidecar);
        litryn_authored_result_destroy(f->authored);
        sidecar = next_sidecar;
        f->authored = next;
    }
    litryn_authored_sidecar_destroy(sidecar);
    CHECK(litryn_source_revision(f->source) == 3);
    return true;
}

static bool make_frame(const char *text, unsigned mode, litryn_font_opentype *fonts,
                       litryn_render_frame **frame, size_t *callbacks)
{
    fixture f;
    CHECK(create(&f, text, mode == 3 ? 2 : mode));
    if (mode == 4)
        CHECK(incremental_roundtrip(&f, text));
    if (mode == 3)
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
    litryn_publishing_report graph;
    litryn_document_report document;
    CHECK(text_document(&f, text, &graph, &document));
    litryn_evaluated_report semantic;
    CHECK(
        litryn_document_preview(litryn_allocator_system(), document.result, NULL, UINT64_MAX,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &semantic) == LITRYN_OK &&
        semantic.view);
    litryn_typesetting_harfbuzz_context hb = {.allocator = litryn_allocator_system()};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_text_layout_report layout;
    CHECK(litryn_text_layout(litryn_allocator_system(), &q, &layout) == LITRYN_OK &&
          layout.display);
    CHECK(litryn_render_frame_create(litryn_allocator_system(), layout.display, semantic.view,
                                     q.items, true, frame) == LITRYN_OK);
    *callbacks = document.work.callbacks;
    litryn_document_destroy(document.result);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return true;
}

/* The lines a capture of the frame builds, and their draws' outlines, as a presentation has them.
 */
static litryn_result lines_bounded(litryn_allocator a, const litryn_render_frame *frame,
                                   const litryn_inspection_reuse *reuse, litryn_vector *lines,
                                   litryn_vector *outlines, litryn_font_outline_work *work)
{
    size_t visits = 0;
    litryn_result r =
        litryn_inspection_lines_built(a, litryn_render_frame_display(frame), reuse, lines, &visits);
    if (r == LITRYN_OK)
    {
        r = litryn_font_outline_bounds(
            a, litryn_render_frame_display(frame), lines,
            (litryn_font_outline_limits){10000, 1000000, 16000000, 10000000}, outlines, work);
        if (r != LITRYN_OK)
        {
            litryn_vector_destroy(lines);
        }
    }
    return r;
}

static litryn_result
frame_inspection(litryn_allocator a, litryn_record_store records, const litryn_render_frame *frame,
                 const litryn_forward_targets *targets, litryn_native_gaps *gaps,
                 const litryn_inspection_reuse *reuse, litryn_inspection_limits limits,
                 litryn_native_inspection **out)
{
    litryn_vector lines = {0};
    litryn_vector outlines = {0};
    litryn_font_outline_work work = {0};
    litryn_result r = lines_bounded(a, frame, reuse, &lines, &outlines, &work);
    if (r == LITRYN_OK)
    {
        r = litryn_inspection_capture_bands(a, records, frame, &lines, &outlines, targets, gaps,
                                            reuse, NULL, limits, out, NULL);
        litryn_vector_destroy(&outlines);
        litryn_vector_destroy(&lines);
    }
    return r;
}

static bool inspect_frame(const litryn_render_frame *frame)
{
    test_allocator_state a = {0};
    litryn_vector lines = {0};
    litryn_vector outlines = {0};
    litryn_font_outline_work calls = {0};
    CHECK(lines_bounded(test_allocator_make(&a), frame, NULL, &lines, &outlines, &calls) ==
              LITRYN_OK &&
          calls.calls == 51);
    for (size_t axis = 0; axis < 4; ++axis)
        for (size_t delta = 0; delta < 3; ++delta)
        {
            litryn_font_outline_limits limit = {10000, 1000000, 16000000, 10000000};
            if (axis == 0)
                limit.unique_glyphs = calls.calls - 1 + delta;
            if (axis == 1)
                limit.segments = calls.segments - 1 + delta;
            if (axis == 2)
                limit.storage_bytes = calls.storage_bytes - 1 + delta;
            if (axis == 3)
                limit.provider_work = calls.provider_work - 1 + (litryn_i64)delta;
            litryn_vector retry = outlines;
            litryn_font_outline_work measured = calls;
            litryn_result status = litryn_font_outline_bounds(test_allocator_make(&a),
                                                              litryn_render_frame_display(frame),
                                                              &lines, limit, &retry, &measured);
            CHECK(status == (delta ? LITRYN_OK : LITRYN_ERROR_LIMIT));
            if (delta)
                litryn_vector_destroy(&retry);
            else
                CHECK(retry.data == outlines.data && measured.calls == calls.calls);
        }
    litryn_native_inspection *v = NULL;
    litryn_inspection_limits limits = {200000, 32000000, 1000000, 1000, 10000, false, false, 0};
    CHECK(litryn_inspection_capture_bands(test_allocator_make(&a), (litryn_record_store){0}, frame,
                                          &lines, &outlines, NULL, NULL, NULL, NULL, limits, &v,
                                          NULL) == LITRYN_OK);
    /* A list that leaves a line out, or names one twice, is refused. */
    {
        litryn_native_inspection *refused = NULL;
        litryn_font_outline_work none = calls;
        litryn_vector retry = {0};
        --lines.length;
        CHECK(litryn_inspection_capture_bands(
                  test_allocator_make(&a), (litryn_record_store){0}, frame, &lines, &outlines, NULL,
                  NULL, NULL, NULL, limits, &refused, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        ++lines.length;
        litryn_inspection_line *last = (litryn_inspection_line *)lines.data + lines.length - 1;
        const litryn_inspection_line held = *last;
        last->line = 0;
        CHECK(lines.length > 1 &&
              litryn_font_outline_bounds(
                  test_allocator_make(&a), litryn_render_frame_display(frame), &lines,
                  (litryn_font_outline_limits){10000, 1000000, 16000000, 10000000}, &retry,
                  &none) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !refused && !retry.data);
        *last = held;
    }
    litryn_vector_destroy(&outlines);
    litryn_vector_destroy(&lines);
    litryn_inspection_view d;
    litryn_inspection_work work;
    CHECK(litryn_native_inspection_get(v, &d, &work) == LITRYN_OK && d.component_count == 5 &&
          d.region_count > 100);
    size_t scratch[1000];
    size_t targets[1000];
    litryn_inspection_hit hit;
    for (size_t i = 0; i < d.region_count; ++i)
    {
        const litryn_inspection_region r = test_region(v, i);
        if (r.kind != LITRYN_INSPECTION_CELL || r.line != 1)
            continue;
        CHECK(litryn_native_inspection_hit(v, d.identity, r.page, r.left + (r.right - r.left) / 2,
                                           r.top + (r.bottom - r.top) / 2,
                                           (litryn_inspection_scratch){scratch, 1000}, targets,
                                           1000, &hit) == LITRYN_OK);
        CHECK(!hit.ordinary && hit.count == 1 && targets[0] == 0);
    }
    /* \omit shows nothing; the two \b stand in \twice, which shows a slash between them. */
    size_t count;
    size_t visits;
    CHECK(litryn_native_inspection_coverage(v, d.identity, 4, 5, 0, d.pages,
                                            (litryn_inspection_scratch){scratch, 1000}, targets,
                                            1000, &count, &visits) == LITRYN_OK &&
          count == 0);
    CHECK(litryn_native_inspection_coverage(v, d.identity, 2, 3, 0, d.pages,
                                            (litryn_inspection_scratch){scratch, 1000}, targets,
                                            1000, &count, &visits) == LITRYN_OK &&
          count == 2);
    size_t first = targets[0];
    CHECK(litryn_native_inspection_coverage(v, d.identity, 3, 4, 0, d.pages,
                                            (litryn_inspection_scratch){scratch, 1000}, targets,
                                            1000, &count, &visits) == LITRYN_OK &&
          count == 2 && targets[0] != first);
    CHECK(litryn_native_inspection_coverage(v, d.identity, 1, 4, 0, d.pages,
                                            (litryn_inspection_scratch){scratch, 1000}, targets,
                                            1000, &count, &visits) == LITRYN_OK &&
          count > 4 && targets[0] == first);
    CHECK(litryn_native_inspection_page_components(v, d.identity, 0,
                                                   (litryn_inspection_scratch){scratch, 1000},
                                                   targets, 1000, &count, &visits) == LITRYN_OK &&
          count == 4 && targets[0] == 0 && targets[3] == 3);
    litryn_vector packet = {0};
    CHECK(litryn_native_inspection_encode(test_allocator_make(&a), v, NULL, 16000000, &packet) ==
          LITRYN_OK);
    litryn_native_inspection *copy = NULL;
    CHECK(litryn_native_inspection_decode(test_allocator_make(&a), packet.data, packet.length,
                                          16000000, limits, &copy, NULL) == LITRYN_OK);
    litryn_vector_destroy(&packet);
    litryn_native_inspection_destroy(v);
    CHECK(litryn_native_inspection_coverage(copy, d.identity, 0, 1, 0, d.pages,
                                            (litryn_inspection_scratch){scratch, 1000}, targets,
                                            1000, &count, &visits) == LITRYN_OK &&
          count > 40);
    litryn_native_inspection_destroy(copy);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

static bool main_example(const char *text)
{
    const char *expected[] = {"Opening paragraph.", "Note: First paragraph.",
                              "Second paragraph.",  "X / X",
                              "Before after.",      "An italic closing paragraph."};
    for (unsigned mode = 0; mode < 5; ++mode)
    {
        test_allocator_state allocator = {0};
        litryn_font_opentype *fonts = NULL;
        CHECK(open_fonts(&allocator, &fonts, false));
        litryn_render_frame *frame = NULL;
        size_t callbacks;
        CHECK(make_frame(text, mode, fonts, &frame, &callbacks));
        litryn_font_opentype_destroy(fonts);
        litryn_text_display_view d;
        litryn_evaluated_snapshot s;
        CHECK(litryn_text_display_get(litryn_render_frame_display(frame), &d) == LITRYN_OK);
        CHECK(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s) == LITRYN_OK);
        CHECK(s.paragraph_count == 6 && s.call_count == 4 && s.component_count == 5 &&
              callbacks == 4);
        for (size_t i = 0; i < 6; ++i)
            CHECK(
                litryn_text_paragraph_get(&s.records, i).logical_length == strlen(expected[i]) &&
                !memcmp(text_at(&s.records, litryn_text_paragraph_get(&s.records, i).logical_start),
                        expected[i], strlen(expected[i])));
        for (size_t i = 0; i < s.item_count; ++i)
        {
            const litryn_typography_values *v =
                litryn_evaluated_context(
                    &s, litryn_evaluated_item_at(&s, &(litryn_text_cursor){0}, i).context)
                    ->values;
            CHECK(v->language.length == 5 &&
                  !memcmp(litryn_evaluated_text(&s, v->language), "en-gb", 5));
            CHECK(v->font_family.length == 5 &&
                  !memcmp(litryn_evaluated_text(&s, v->font_family), "Tinos", 5));
        }
        CHECK(d.line_count == 6 && d.page_count == 1 && d.draw_count == 103);
        size_t sizes = 0;
        size_t italic = 0;
        litryn_u32 xglyph = 0;
        for (size_t i = 0; i < d.draw_count; ++i)
        {
            const litryn_text_draw g_record = litryn_text_display_draw_at(&d, i);
            const litryn_text_draw *g = &g_record;
            const litryn_text_draw_style style_record = litryn_text_display_style_at(&d, g->style);
            const litryn_text_draw_style *style = &style_record;
            size_t paragraph = litryn_text_display_line_paragraph(&d, g->geometry.line);
            if (paragraph == 1 || paragraph == 2)
                CHECK(g->geometry.face.value == 2 && style->size.absolute.numerator == 1 &&
                      style->size.absolute.denominator == 6);
            if (paragraph == 5)
            {
                CHECK(g->geometry.face.value == 3);
                ++italic;
            }
            if (paragraph == 3 && g->geometry.face.value == 2)
            {
                CHECK(style->size.absolute.denominator == 18 ||
                      style->size.absolute.denominator == 9);
                CHECK(style->size.absolute.numerator == 5);
                if (xglyph)
                    CHECK(xglyph == g->geometry.glyph);
                xglyph = g->geometry.glyph;
                ++sizes;
            }
        }
        CHECK(sizes == 2 && italic > 10);
        CHECK(inspect_frame(frame));
        test_allocator_state a = {0};
        litryn_vector html = {0};
        litryn_text_svg_work work;
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                               litryn_render_frame_display(frame), svg_limits(),
                                               &html, &work, NULL, NULL) == LITRYN_OK);
        CHECK(svg_metadata(&html, &d));
        CHECK(work.glyphs == 103 && work.outlines == 51 && work.empty_outlines == 3 &&
              work.segments > 1000);
        size_t attempts = a.attempts;
        litryn_vector_destroy(&html);
        if (mode == 0)
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                a.fail_on_attempt = a.attempts + fail;
                litryn_vector sentinel = {.length = 123};
                litryn_text_svg_work ws = {.glyphs = 456};
                CHECK(litryn_text_svg_fragment_observe(
                          test_allocator_make(&a), litryn_render_frame_display(frame), svg_limits(),
                          &sentinel, &ws, NULL, NULL) == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(sentinel.length == 123 && ws.glyphs == 456 && !a.live_count &&
                      !a.metadata_error);
                a.fail_on_attempt = 0;
                CHECK(litryn_text_svg_fragment_observe(
                          test_allocator_make(&a), litryn_render_frame_display(frame), svg_limits(),
                          &html, &work, NULL, NULL) == LITRYN_OK &&
                      work.glyphs == 103);
                litryn_vector_destroy(&html);
            }
        litryn_text_svg_limits limits = svg_limits();
        limits.outlines = work.outlines - 1;
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                               litryn_render_frame_display(frame), limits, &html,
                                               &work, NULL, NULL) == LITRYN_ERROR_LIMIT);
        limits.outlines++;
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                               litryn_render_frame_display(frame), limits, &html,
                                               &work, NULL, NULL) == LITRYN_OK);
        litryn_vector_destroy(&html);
        limits.output_bytes = work.bytes - 1;
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                               litryn_render_frame_display(frame), limits, &html,
                                               &work, NULL, NULL) == LITRYN_ERROR_LIMIT);
        limits.output_bytes++;
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                               litryn_render_frame_display(frame), limits, &html,
                                               &work, NULL, NULL) == LITRYN_OK);
        litryn_vector_destroy(&html);
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                               litryn_render_frame_display(frame), svg_limits(),
                                               &html, &work, NULL, NULL) == LITRYN_OK);
        litryn_vector_destroy(&html);
        const size_t segments = work.segments;
        const size_t peak = work.peak_bytes;
        const int64_t provider_work = work.provider_work;
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            limits = svg_limits();
            if (axis == 0)
                limits.segments = segments - 1;
            if (axis == 1)
                limits.storage_bytes = peak - 1;
            if (axis == 2)
                limits.provider_work = provider_work - 1;
            CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                                   litryn_render_frame_display(frame), limits,
                                                   &html, &work, NULL, NULL) == LITRYN_ERROR_LIMIT);
            if (axis == 0)
                ++limits.segments;
            if (axis == 1)
                ++limits.storage_bytes;
            if (axis == 2)
                ++limits.provider_work;
            CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                                   litryn_render_frame_display(frame), limits,
                                                   &html, &work, NULL, NULL) == LITRYN_OK);
            litryn_vector_destroy(&html);
        }
        CHECK(!a.live_count && !a.metadata_error);
        printf(
            "native paint detached mode=%u glyphs=%zu outlines=%zu segments=%zu provider=%" PRId64
            " bytes=%zu peak=%zu allocations=%zu\n",
            mode, work.glyphs, work.outlines, work.segments, work.provider_work, work.bytes,
            work.peak_bytes, attempts);
        litryn_render_frame_destroy(frame);
        CHECK(!allocator.live_count && !allocator.metadata_error);
    }
    return true;
}

/* Independent of HarfBuzz: OS/2 yStrikeoutSize (offset 26) and
 * yStrikeoutPosition (offset 28), big-endian int16 design units. */
static bool os2_strikeout(const char *path, long *size, long *position, unsigned *upem)
{
    litryn_vector font;
    CHECK(read_fixture(path, &font));
    const unsigned char *b = font.data;
    CHECK(font.length >= 12);
    const size_t tables = (size_t)b[4] << 8 | b[5];
    bool os2 = false, head = false;
    for (size_t i = 0; i < tables; ++i)
    {
        const unsigned char *r = b + 12 + i * 16;
        CHECK((size_t)(r - b) + 16 <= font.length);
        const size_t at = (size_t)r[8] << 24 | (size_t)r[9] << 16 | (size_t)r[10] << 8 | r[11];
        if (!memcmp(r, "OS/2", 4))
        {
            CHECK(at + 30 <= font.length);
            *size = (int16_t)(b[at + 26] << 8 | b[at + 27]);
            *position = (int16_t)(b[at + 28] << 8 | b[at + 29]);
            os2 = true;
        }
        if (!memcmp(r, "head", 4))
        {
            CHECK(at + 20 <= font.length);
            *upem = (unsigned)(b[at + 18] << 8 | b[at + 19]);
            head = true;
        }
    }
    litryn_vector_destroy(&font);
    return os2 && head && *size > 0 && *upem;
}

static bool rule_tuple(const litryn_vector *html, long long values[7])
{
    static const char marker[] = "<path data-rule=\"";
    const char *bytes = html->data;
    for (size_t i = 0; i + sizeof(marker) - 1 <= html->length; ++i)
        if (!memcmp(bytes + i, marker, sizeof(marker) - 1))
            return sscanf(bytes + i + sizeof(marker) - 1, "%lld %lld %lld %lld %lld %lld %lld",
                          &values[0], &values[1], &values[2], &values[3], &values[4], &values[5],
                          &values[6]) == 7;
    return false;
}

static bool strike_paint(void)
{
    long size = 0, position = 0;
    unsigned upem = 0;
    CHECK(os2_strikeout(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf", &size,
                        &position, &upem));
#define STRIKE_DOCUMENT \
    "\\style(basic, font-family: \"Tinos\", font-size: 12pt)\n\\document(style: basic)\n\n"
    const char *sources[] = {STRIKE_DOCUMENT "A \\strike{bc d} e", STRIKE_DOCUMENT "A bc d e",
                             STRIKE_DOCUMENT "e\\strike{\xcc\x81} f"};
#undef STRIKE_DOCUMENT
    litryn_render_frame *frames[3] = {NULL, NULL, NULL};
    test_allocator_state allocators[3] = {0};
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_font_opentype *fonts = NULL;
        size_t callbacks;
        CHECK(open_fonts(&allocators[i], &fonts, false));
        CHECK(make_frame(sources[i], 0, fonts, &frames[i], &callbacks));
        litryn_font_opentype_destroy(fonts);
    }
    litryn_text_display_view struck, plain, partial;
    CHECK(litryn_text_display_get(litryn_render_frame_display(frames[0]), &struck) == LITRYN_OK);
    CHECK(litryn_text_display_get(litryn_render_frame_display(frames[1]), &plain) == LITRYN_OK);
    CHECK(litryn_text_display_get(litryn_render_frame_display(frames[2]), &partial) == LITRYN_OK);
    /* A grapheme is struck only when all of its bytes are. */
    CHECK(plain.rule_count == 0 && partial.rule_count == 0 && struck.rule_count == 1);
    CHECK(struck.draw_count == plain.draw_count);
    /* The paint includes the rule even though every glyph is the same. A
     * later line may take these records only with the same decoration. */
    const litryn_text_display_page_records *marked = litryn_text_display_records_at(&struck, 0);
    const litryn_text_display_page_records *bare = litryn_text_display_records_at(&plain, 0);
    CHECK(marked->piece_count == 1 && bare->piece_count == 1);
    CHECK(!litryn_run_line_equal(marked->pieces[0].run, marked->pieces[0].first,
                                 bare->pieces[0].run, bare->pieces[0].first));
    CHECK(!litryn_run_record_equal(marked->pieces[0].run, bare->pieces[0].run));
    for (size_t i = 0; i < struck.draw_count; ++i)
    {
        const litryn_text_draw x = litryn_text_display_draw_at(&struck, i);
        const litryn_text_draw y = litryn_text_display_draw_at(&plain, i);
        CHECK(test_draws_equal(&x, &y));
    }
    const litryn_text_rule r = litryn_text_display_rule_at(&struck, 0);
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(&struck, r.line);
    size_t first = SIZE_MAX, last = SIZE_MAX;
    for (size_t i = 0; i < struck.cluster_count; ++i)
    {
        const litryn_text_display_cluster c_record = litryn_text_display_cluster_at(&struck, i);
        const litryn_text_display_cluster *c = &c_record;
        if (c->logical_start == 2)
            first = i;
        if (c->logical_start == 5)
            last = i;
    }
    CHECK(first != SIZE_MAX && last != SIZE_MAX);
    CHECK(r.inline_start == litryn_text_display_cluster_at(&struck, first).geometry.inline_start &&
          r.inline_end == litryn_text_display_cluster_at(&struck, last).geometry.inline_end &&
          r.baseline == line.baseline && r.units_per_em == upem &&
          r.face.value == litryn_text_display_draw_at(&struck, 0).geometry.face.value);
    test_allocator_state a = {0};
    litryn_vector html = {0};
    litryn_text_svg_work work;
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                           litryn_render_frame_display(frames[0]), svg_limits(),
                                           &html, &work, NULL, NULL) == LITRYN_OK &&
          work.rules == 1);
    long long t[7];
    CHECK(rule_tuple(&html, t));
    const long long scale = r.materialized_size;
    long long rise = position * scale / (long long)upem;
    if (position * scale % (long long)upem && position * scale < 0)
        --rise;
    long long thickness = size * scale / (long long)upem;
    if (size * scale % (long long)upem)
        ++thickness;
    CHECK(t[0] == 1 && (size_t)t[1] == r.line && (litryn_u64)t[2] == r.face.value &&
          t[3] == r.inline_start && t[4] == r.baseline - rise && t[5] == r.inline_end &&
          t[6] == t[4] + thickness);
    litryn_vector_destroy(&html);
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                           litryn_render_frame_display(frames[1]), svg_limits(),
                                           &html, &work, NULL, NULL) == LITRYN_OK &&
          work.rules == 0);
    litryn_vector_destroy(&html);
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_render_frame_destroy(frames[i]);
        CHECK(!allocators[i].live_count && !allocators[i].metadata_error);
    }
    /* Rule capture is staged with the display: every failure leaves nothing live. */
    fixture f;
    CHECK(create(&f, sources[0], 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    test_allocator_state fonts_allocator = {0};
    test_allocator_state m = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fonts_allocator, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&m)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_text_layout_report first_layout;
    CHECK(litryn_text_layout(test_allocator_make(&m), &q, &first_layout) == LITRYN_OK &&
          first_layout.display);
    const size_t attempts = m.attempts;
    const size_t live = m.live_count;
    for (size_t i = 1; i <= attempts; ++i)
    {
        m.fail_on_attempt = m.attempts + i;
        litryn_text_layout_report failed = {0};
        CHECK(litryn_text_layout(test_allocator_make(&m), &q, &failed) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              !failed.display && m.live_count == live && !m.metadata_error);
        m.fail_on_attempt = 0;
    }
    litryn_text_display_destroy(first_layout.display);
    litryn_font_opentype_destroy(fonts);
    litryn_document_destroy(document.result);
    destroy(&f);
    CHECK(!m.live_count && !m.metadata_error);
    printf("PASS strike paint: OS/2 stroke size=%ld position=%ld upem=%u, unchanged draws, "
           "allocation sites=%zu\n",
           size, position, upem, attempts);
    return true;
}

/* A line under text is cut where a letter's outline meets it, and each letter's is read once,
 * however often it stands there and on however many lines. */
static bool underline_reads(void)
{
#define WORDS "gag gag gag gag gag gag gag gag "
#define UNDERLINE_DOCUMENT(words) \
    "\\style(basic, font-family: \"Tinos\", font-size: 12pt)\n\\document(style: basic)\n\n" \
    "\\underline{" words "gag}"
    static const char *const sources[] = {
        UNDERLINE_DOCUMENT(""), UNDERLINE_DOCUMENT(WORDS WORDS WORDS WORDS WORDS WORDS WORDS)};
#undef UNDERLINE_DOCUMENT
#undef WORDS
    size_t rules[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        test_allocator_state a = {0};
        litryn_font_opentype *fonts = NULL;
        litryn_render_frame *frame = NULL;
        size_t callbacks;
        CHECK(open_fonts(&a, &fonts, false));
        CHECK(make_frame(sources[i], 0, fonts, &frame, &callbacks));
        litryn_font_opentype_destroy(fonts);
        litryn_vector html = {0};
        litryn_text_svg_work work;
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                               litryn_render_frame_display(frame), svg_limits(),
                                               &html, &work, NULL, NULL) == LITRYN_OK);
        rules[i] = work.rules;
        /* g and a, and the space between two words. */
        CHECK(work.crossings == 2 + i);
        litryn_vector_destroy(&html);
        litryn_render_frame_destroy(frame);
        CHECK(!a.live_count && !a.metadata_error);
    }
    CHECK(rules[0] == 1 && rules[1] > 2);
    printf("PASS a line under text reads each letter's outline once: %zu lines\n", rules[1]);
    return true;
}

static bool seams(unsigned variant, bool shared)
{
    test_allocator_state a = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&a, &fonts, variant));
    const char *source = "\\style(basic, font-family: \"Tinos\")\n\\document(style: basic)\n"
                         "\n"
                         "\\command(f){ return doc.text('f') }\n"
                         "\\command(e){ return doc.text('e') }\n"
                         "\n"
                         "\\f()i \\e\xcc\x81";
    if (shared)
        source = "\\style(basic, font-family: \"Tinos\")\n\\document(style: basic)\n"
                 "\n"
                 "\\command(f){ return doc.text('f') }\n"
                 "\\command(i){ return doc.text('i') }\n"
                 "\\command(e){ return doc.text('e') }\n"
                 "\\command(acute){ return doc.text('\xcc\x81') }\n"
                 "\n"
                 "\\f\\i \\e\\acute";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    const char *expected[] = {"fi é"};
    CHECK(document_text(document.result, expected, 1));
    CHECK(realization_text(litryn_document_realization(document.result), expected[0], NULL));
    litryn_document_destroy(document.result);
    destroy(&f);
    litryn_render_frame *frame = NULL;
    size_t callbacks;
    CHECK(make_frame(source, 0, fonts, &frame, &callbacks) && callbacks == (shared ? 4 : 2));
    litryn_font_opentype_destroy(fonts);
    litryn_text_display_view d;
    litryn_evaluated_snapshot s;
    CHECK(litryn_text_display_get(litryn_render_frame_display(frame), &d) == LITRYN_OK);
    CHECK(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s) == LITRYN_OK);
    bool fi = false, combined = false, mixed = false;
    for (size_t i = 0; i < d.cluster_count; ++i)
    {
        const litryn_text_display_cluster c_record = litryn_text_display_cluster_at(&d, i);
        const litryn_text_display_cluster *c = &c_record;
        if (c->logical_start == 0)
        {
            fi = c->logical_length == 2 && c->geometry.glyph_count == 1 &&
                 litryn_text_display_draw_at(&d, c->geometry.first_glyph).geometry.glyph == 417;
            printf("ligature glyph=%u\n",
                   litryn_text_display_draw_at(&d, c->geometry.first_glyph).geometry.glyph);
        }
        if (c->logical_start == 3)
            combined = c->logical_length == 3;
        if (c->logical_start == 0 || c->logical_start == 3)
        {
            unsigned mask = 0;
            for (size_t j = 0; j < s.mapping_count; ++j)
            {
                const litryn_text_mapping m =
                    litryn_text_mapping_at(&s.records, &(litryn_text_cursor){0}, j);
                if (m.logical_start >= c->logical_start &&
                    m.logical_start < c->logical_start + c->logical_length)
                    mask |= 1U << m.owner.domain;
            }
            if (mask && (mask & (mask - 1)))
                mixed = true;
        }
    }
    printf("native seam glyphs=%zu clusters=%zu fi=%d combining=%d mixed=%d\n", d.draw_count,
           d.cluster_count, fi, combined, mixed);
    CHECK(fi && combined && (mixed || shared));
    litryn_native_inspection *inspection = NULL;
    CHECK(frame_inspection(
              test_allocator_make(&a), (litryn_record_store){0}, frame, NULL, NULL, NULL,
              (litryn_inspection_limits){10000, 16000000, 100000, 100, 1000, false, false, 0},
              &inspection) == LITRYN_OK);
    litryn_inspection_view descriptors;
    litryn_inspection_work inspection_work;
    CHECK(litryn_native_inspection_get(inspection, &descriptors, &inspection_work) == LITRYN_OK);
    size_t scratch[10];
    size_t candidates[10];
    unsigned checked = 0;
    for (size_t i = 0; i < descriptors.region_count; ++i)
    {
        const litryn_inspection_region region = test_region(inspection, i);
        const litryn_text_display_cluster cluster_record =
            litryn_text_display_cluster_at(&d, region.cluster);
        const litryn_text_display_cluster *cluster = &cluster_record;
        if (region.kind != LITRYN_INSPECTION_CELL ||
            (cluster->logical_start != 0 && cluster->logical_start != 3))
            continue;
        litryn_inspection_hit hit;
        CHECK(litryn_native_inspection_hit(inspection, descriptors.identity, region.page,
                                           region.left + (region.right - region.left) / 2,
                                           region.top + (region.bottom - region.top) / 2,
                                           (litryn_inspection_scratch){scratch, 10}, candidates, 10,
                                           &hit) == LITRYN_OK);
        CHECK(hit.ordinary == !shared && hit.count == (shared ? 2 : 1));
        CHECK(candidates[0] == (cluster->logical_start == 0 ? 0 : (shared ? 2 : 1)));
        if (shared)
            CHECK(candidates[1] == candidates[0] + 1);
        ++checked;
    }
    CHECK(checked == 2);
    litryn_native_inspection_destroy(inspection);

    litryn_vector html = {0};
    litryn_text_svg_work work;
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                           litryn_render_frame_display(frame), svg_limits(), &html,
                                           &work, NULL, NULL) == LITRYN_OK);
    CHECK(work.glyphs == 3 && work.empty_outlines == 1 && work.segments > 20);
    bool curve = false;
    for (size_t i = 0; i < html.length; ++i)
        curve |= ((const unsigned char *)html.data)[i] == (variant == 2 ? 'C' : 'Q');
    CHECK(curve);
    litryn_vector_destroy(&html);
    litryn_render_frame_destroy(frame);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

static bool pipeline_retry(const char *text)
{
    fixture f;
    CHECK(create(&f, text, 0));
    litryn_publishing_report graph;
    litryn_document_report document;
    CHECK(text_document(&f, text, &graph, &document));
    test_allocator_state fonts_allocator = {0};
    test_allocator_state a = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fonts_allocator, &fonts, 0));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&a)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    litryn_text_layout_report old;
    CHECK(litryn_text_layout(test_allocator_make(&a), &q, &old) == LITRYN_OK && old.display);
    const size_t attempts = a.attempts;
    const size_t retained = a.live_count;
    for (size_t i = 1; i <= attempts; ++i)
    {
        a.fail_on_attempt = a.attempts + i;
        litryn_text_layout_report r = {.display = old.display, .phase = LITRYN_TEXT_LAYOUT_READY};
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(r.display == old.display && r.phase == LITRYN_TEXT_LAYOUT_READY &&
              a.live_count == retained && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_text_layout(test_allocator_make(&a), &q, &r) == LITRYN_OK && r.display &&
              r.phase == LITRYN_TEXT_LAYOUT_READY);
        litryn_text_display_view view;
        CHECK(litryn_text_display_get(r.display, &view) == LITRYN_OK && view.draw_count == 103);
        litryn_text_display_destroy(r.display);
    }
    litryn_evaluated_report semantic;
    CHECK(
        litryn_document_preview(litryn_allocator_system(), document.result, NULL, UINT64_MAX,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &semantic) == LITRYN_OK &&
        semantic.view);
    litryn_evaluated_report wrong;
    CHECK(
        litryn_document_preview(litryn_allocator_system(), document.result, NULL, 42,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &wrong) == LITRYN_OK &&
        wrong.view);
    litryn_render_frame *frame = NULL;
    CHECK(litryn_render_frame_create(test_allocator_make(&a), old.display, wrong.view, q.items,
                                     true, &frame) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !frame && a.live_count == retained);
    litryn_evaluated_destroy(wrong.view);
    /* Same publication, source, revision, text and style are insufficient:
     * a separately evaluated input is not the captured paint's producer. */
    litryn_publishing_report independent_graph;
    litryn_document_report independent;
    CHECK(text_document(&f, text, &independent_graph, &independent));
    CHECK(
        litryn_document_preview(litryn_allocator_system(), independent.result, NULL, UINT64_MAX,
                                (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
                                &wrong) == LITRYN_OK &&
        wrong.view);
    CHECK(litryn_render_frame_create(test_allocator_make(&a), old.display, wrong.view, q.items,
                                     true, &frame) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !frame);
    CHECK(litryn_render_frame_create(
              test_allocator_make(&a), old.display, semantic.view,
              litryn_content_realization_items(litryn_document_realization(independent.result)),
              true, &frame) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !frame);
    litryn_evaluated_destroy(wrong.view);
    litryn_document_destroy(independent.result);
    litryn_publishing_report_destroy(&independent_graph);
    a.fail_on_attempt = a.attempts + 1;
    CHECK(litryn_render_frame_create(test_allocator_make(&a), old.display, semantic.view, q.items,
                                     true, &frame) == LITRYN_ERROR_OUT_OF_MEMORY &&
          !frame && a.live_count == retained);
    a.fail_on_attempt = 0;
    CHECK(litryn_render_frame_create(test_allocator_make(&a), old.display, semantic.view, q.items,
                                     true, &frame) == LITRYN_OK);
    litryn_document_destroy(document.result);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    litryn_vector html;
    litryn_text_svg_work work;
    CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                           litryn_render_frame_display(frame), svg_limits(), &html,
                                           &work, NULL, NULL) == LITRYN_OK &&
          work.glyphs == 103);
    litryn_vector_destroy(&html);
    litryn_render_frame_destroy(frame);
    CHECK(!a.live_count && !fonts_allocator.live_count && !a.metadata_error &&
          !fonts_allocator.metadata_error);
    printf("native layout/frame allocations=%zu exact failure/retry and detached replay passed\n",
           attempts + 1);
    return true;
}

static bool font_admission(void)
{
    litryn_vector bytes;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf", &bytes));
    litryn_font_resource files[4];
    for (size_t i = 0; i < 4; ++i)
        files[i] = (litryn_font_resource){.bytes = bytes.data, .length = bytes.length};
    litryn_font_resource_limits limits = {4, 4000000, 8000000};
    test_allocator_state a = {0};
    litryn_font_opentype *original = NULL;
    CHECK(litryn_font_opentype_create(test_allocator_make(&a), 1, "Test", 4, files, limits,
                                      &original) == LITRYN_OK);
    const size_t attempts = a.attempts;
    const size_t live = a.live_count;
    for (size_t i = 1; i <= attempts; ++i)
    {
        a.fail_on_attempt = a.attempts + i;
        litryn_font_opentype *other = original;
        CHECK(litryn_font_opentype_create(test_allocator_make(&a), 2, "Test", 4, files, limits,
                                          &other) == LITRYN_ERROR_OUT_OF_MEMORY &&
              other == original && a.live_count == live);
        a.fail_on_attempt = 0;
        CHECK(litryn_font_opentype_create(test_allocator_make(&a), 2, "Test", 4, files, limits,
                                          &other) == LITRYN_OK);
        litryn_font_opentype_destroy(other);
    }
    files[0].face_index = 1;
    litryn_font_opentype *bad = original;
    CHECK(litryn_font_opentype_create(test_allocator_make(&a), 2, "Test", 4, files, limits, &bad) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          bad == original);
    files[0].face_index = 0;
    files[0].units_per_em = 1;
    CHECK(litryn_font_opentype_create(test_allocator_make(&a), 2, "Test", 4, files, limits, &bad) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          bad == original);
    /* Colour and bitmap glyphs are refused, and said so; a variable face opens. */
    const char *unsupported[] = {
        LITRYN_TEST_ROOT "/dependencies/harfbuzz/test/subset/data/fonts/BungeeColor-Regular.ttf",
        LITRYN_TEST_ROOT "/dependencies/harfbuzz/test/subset/data/fonts/NotoColorEmoji.subset.ttf"};
    {
        litryn_vector font;
        CHECK(read_fixture(
            LITRYN_TEST_ROOT
            "/dependencies/harfbuzz/test/subset/data/fonts/SourceSerifVariable-Roman.ttf",
            &font));
        const litryn_font_resource variable = {.bytes = font.data, .length = font.length};
        litryn_font_opentype_reason reason = LITRYN_FONT_OPENTYPE_UNUSABLE;
        CHECK(litryn_font_opentype_refusal(&variable, &reason) == LITRYN_OK &&
              reason == LITRYN_FONT_OPENTYPE_USABLE);
        /* Its table directory must read and every table it lists lie within the file: a file
         * cut anywhere past its header, short of a header, listing more tables than it holds,
         * or a collection whose index or offset runs past it, is no usable font. */
        unsigned char *copy = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), font.length + 16, 1, (void **)&copy) ==
              LITRYN_OK);
        const size_t cuts[] = {font.length - 1, font.length / 2, 4096, 64, 12, 11, 4};
        for (size_t c = 0; c < sizeof(cuts) / sizeof(cuts[0]); ++c)
        {
            const litryn_font_resource cut = {.bytes = font.data, .length = cuts[c]};
            reason = LITRYN_FONT_OPENTYPE_USABLE;
            CHECK(litryn_font_opentype_refusal(&cut, &reason) == LITRYN_OK &&
                  reason == LITRYN_FONT_OPENTYPE_UNUSABLE);
        }
        memcpy(copy, font.data, font.length);
        copy[4] = 0xff; /* numTables far past the records the file holds */
        const litryn_font_resource counted = {.bytes = copy, .length = font.length};
        reason = LITRYN_FONT_OPENTYPE_USABLE;
        CHECK(litryn_font_opentype_refusal(&counted, &reason) == LITRYN_OK &&
              reason == LITRYN_FONT_OPENTYPE_UNUSABLE);
        /* A collection of one face at offset 16, then at an offset past the file and with an
         * index past its count. */
        static const unsigned char ttcf[16] = {'t', 't', 'c', 'f', 0, 1, 0, 0,
                                               0,   0,   0,   1,   0, 0, 0, 16};
        memcpy(copy, ttcf, 16);
        memcpy(copy + 16, font.data, font.length);
        /* The face's table offsets count from the file's start: shift each by 16. */
        const size_t tables = (size_t)copy[16 + 4] << 8 | copy[16 + 5];
        for (size_t t = 0; t < tables; ++t)
        {
            unsigned char *o = copy + 16 + 12 + 16 * t + 8;
            const uint32_t at =
                ((uint32_t)o[0] << 24 | (uint32_t)o[1] << 16 | (uint32_t)o[2] << 8 | o[3]) + 16;
            o[0] = (unsigned char)(at >> 24);
            o[1] = (unsigned char)(at >> 16);
            o[2] = (unsigned char)(at >> 8);
            o[3] = (unsigned char)at;
        }
        litryn_font_resource collection = {.bytes = copy, .length = font.length + 16};
        reason = LITRYN_FONT_OPENTYPE_UNUSABLE;
        CHECK(litryn_font_opentype_refusal(&collection, &reason) == LITRYN_OK &&
              reason == LITRYN_FONT_OPENTYPE_USABLE);
        collection.face_index = 1;
        CHECK(litryn_font_opentype_refusal(&collection, &reason) == LITRYN_OK &&
              reason == LITRYN_FONT_OPENTYPE_UNUSABLE);
        collection.face_index = 0;
        copy[12] = 0x7f;
        reason = LITRYN_FONT_OPENTYPE_USABLE;
        CHECK(litryn_font_opentype_refusal(&collection, &reason) == LITRYN_OK &&
              reason == LITRYN_FONT_OPENTYPE_UNUSABLE);
        litryn_deallocate(litryn_allocator_system(), copy, font.length + 16, 1);
        litryn_vector_destroy(&font);
    }
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_vector font;
        CHECK(read_fixture(unsupported[i], &font));
        files[0] = (litryn_font_resource){.bytes = font.data, .length = font.length};
        CHECK(litryn_font_opentype_create(test_allocator_make(&a), 2, "Test", 4, files, limits,
                                          &bad) == LITRYN_ERROR_INVALID_ARGUMENT &&
              bad == original && a.live_count == live);
        litryn_font_opentype_reason reason = LITRYN_FONT_OPENTYPE_USABLE;
        CHECK(litryn_font_opentype_refusal(&files[0], &reason) == LITRYN_OK &&
              reason == LITRYN_FONT_OPENTYPE_COLOUR);
        litryn_vector_destroy(&font);
    }
    litryn_font_opentype_destroy(original);
    litryn_vector_destroy(&bytes);
    CHECK(!a.live_count && !a.metadata_error);
    printf("font adapter allocations=%zu retry; collection/UPEM/color/bitmap refusal; a table "
           "directory past the file refused; variable opens; passed\n",
           attempts);
    return true;
}

/* The provider's cache of variable instances (font_opentype.c) under allocation failure: each
 * new instance's growth of the cache failing at its one allocator call leaves the provider as it
 * was, and the retry opens the instance with the metrics a provider that never failed reads. Ten
 * instances grow the cache three times (4, 8, 16); an instance already open allocates nothing.
 * HarfBuzz's own font objects come from its allocator, not the provider's, so only the cache is
 * injected. */
static bool same_face_metrics(const litryn_typesetting_face_metrics *a,
                              const litryn_typesetting_face_metrics *b)
{
    return a->units_per_em == b->units_per_em && a->cap_height == b->cap_height &&
           a->ascent == b->ascent && a->descent == b->descent &&
           a->space_advance == b->space_advance && a->x_height == b->x_height;
}

static bool instance_cache_allocation(void)
{
    litryn_vector font;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/examples/resources/SourceSerifVariable-Roman.ttf", &font));
    const litryn_font_opentype_face face = {.family = "S",
                                            .family_length = 1,
                                            .style = LITRYN_TYPOGRAPHY_NORMAL_STYLE,
                                            .file = {.bytes = font.data, .length = font.length}};
    const litryn_font_resource_limits limits = {4, 4000000, 8000000};
    test_allocator_state a = {0}, b = {0};
    litryn_font_opentype *fonts = NULL, *clean = NULL;
    CHECK(litryn_font_opentype_create_faces(test_allocator_make(&a), 1, &face, 1, limits, &fonts) ==
          LITRYN_OK);
    CHECK(litryn_font_opentype_create_faces(test_allocator_make(&b), 1, &face, 1, limits, &clean) ==
          LITRYN_OK);
    const litryn_typesetting_scalar letter = {.value = 'O', .logical_length = 1};
    litryn_typesetting_font_request q = {.family = "S",
                                         .utf8 = (const unsigned char *)"O",
                                         .logical_length = 1,
                                         .scalars = &letter,
                                         .scalar_count = 1};
    q.key.family.length = 1;
    litryn_typesetting_font resolved;
    /* What a request asks is kept for the next: with no room for it the request is refused, and
     * answered the next time. */
    a.fail_on_attempt = a.attempts + 1;
    CHECK(litryn_font_opentype_resolve(fonts, &q, &resolved) == LITRYN_ERROR_OUT_OF_MEMORY);
    a.fail_on_attempt = 0;
    CHECK(litryn_font_opentype_resolve(fonts, &q, &resolved) == LITRYN_OK && resolved.found &&
          resolved.face.value == litryn_font_face_value(1, 0, 0));
    size_t failed = 0;
    void *tokens[10] = {0};
    size_t count = 0;
    for (unsigned weight = 200; weight <= 900; weight += 75)
    {
        const litryn_typesetting_face instance = {litryn_font_face_value(1, weight, 0)};
        litryn_typesetting_face_metrics expected, got;
        CHECK(litryn_font_opentype_face_metrics(clean, instance, &expected) == LITRYN_OK);
        const size_t live = a.live_count, attempts = a.attempts;
        a.fail_on_attempt = a.attempts + 1;
        const litryn_result first = litryn_font_opentype_face_metrics(fonts, instance, &got);
        a.fail_on_attempt = 0;
        if (first == LITRYN_ERROR_OUT_OF_MEMORY)
        {
            /* The cache grew: refused whole, nothing kept. */
            ++failed;
            CHECK(a.live_count == live && a.attempts == attempts + 1);
            CHECK(litryn_font_opentype_face_metrics(fonts, instance, &got) == LITRYN_OK);
        }
        else
        {
            /* Room was left: no allocator call. */
            CHECK(first == LITRYN_OK && a.attempts == attempts);
        }
        CHECK(same_face_metrics(&got, &expected));
        /* Open now: resolving text at that weight names the instance and borrows the cached font,
         * with no allocator call. */
        q.key.weight = litryn_typography_weight_of(weight);
        const size_t opened = a.attempts;
        a.fail_on_attempt = a.attempts + 1;
        CHECK(litryn_font_opentype_resolve(fonts, &q, &resolved) == LITRYN_OK && resolved.found &&
              resolved.face.value == instance.value && a.attempts == opened);
        a.fail_on_attempt = 0;
        for (size_t k = 0; k < count; ++k)
        {
            CHECK(tokens[k] != resolved.token);
        }
        tokens[count++] = resolved.token;
    }
    /* Growth at the first, fifth and ninth instance: capacities 4, 8 and 16. */
    CHECK(failed == 3 && count == 10);
    litryn_font_opentype_destroy(fonts);
    litryn_font_opentype_destroy(clean);
    litryn_vector_destroy(&font);
    CHECK(!a.live_count && !a.metadata_error && !b.live_count && !b.metadata_error);
    puts("variable instance cache: each growth failing leaves the provider as it was, the retry "
         "reads a clean provider's metrics; passed");
    return true;
}

/* LANGUAGE "Selection", a row a request: which face sets it, and what its value says. */
static bool family_selection(void)
{
    litryn_vector tinos, serif, japanese;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf", &tinos));
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.ttf",
                       &serif));
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/fonts/droid-japanese/DroidSansJapanese.ttf",
                       &japanese));
    const litryn_font_resource plain = {.bytes = serif.data, .length = serif.length};
    const litryn_font_resource cjk = {.bytes = japanese.data, .length = japanese.length};
    const litryn_font_resource standard = {.bytes = tinos.data, .length = tinos.length};
    const unsigned upright = LITRYN_TYPOGRAPHY_NORMAL_STYLE;
    const unsigned slanted = LITRYN_TYPOGRAPHY_ITALIC;
    const litryn_font_opentype_role fallback = LITRYN_FONT_OPENTYPE_FALLBACK;
    const litryn_font_opentype_role last = LITRYN_FONT_OPENTYPE_DEFAULT;
    const litryn_font_opentype_face faces[] = {
        {.family = "Serif", .family_length = 5, .style = upright, .file = plain}, /* 1 */
        /* A family of several faces: 300, 600, 600 at 75%, and italic 400. */
        {.family = "Many", .family_length = 4, .weight = 300, .style = upright, .file = plain},
        {.family = "Many", .family_length = 4, .weight = 600, .style = upright, .file = plain},
        {.family = "Many",
         .family_length = 4,
         .weight = 600,
         .width = 750,
         .style = upright,
         .file = plain},
        {.family = "Many", .family_length = 4, .style = slanted, .file = plain}, /* 5 */
        /* Declared faces whose files cannot be used: a family's only one, one beside another. */
        {.family = "Broken", .family_length = 6, .style = upright},
        {.family = "Partly", .family_length = 6, .style = upright, .file = plain},
        {.family = "Partly", .family_length = 6, .weight = 700, .style = upright}, /* 8 */
        {.family = "CJK",
         .family_length = 3,
         .style = upright,
         .file = cjk,
         .role = fallback,
         .language = "ja"},
        {.family = "CJK",
         .family_length = 3,
         .style = upright,
         .file = cjk,
         .role = fallback,
         .language = "zh-hans"}, /* 10 */
        {.family = "Tinos", .family_length = 5, .style = upright, .file = standard, .role = last},
        {.family = "Tinos",
         .family_length = 5,
         .weight = 700,
         .style = upright,
         .file = standard,
         .role = last}, /* 12 */
        /* A family whose normal and italic faces hold different characters. */
        {.family = "Pair", .family_length = 4, .style = upright, .file = standard},
        {.family = "Pair", .family_length = 4, .style = slanted, .file = plain}, /* 14 */
    };
    const size_t count = sizeof(faces) / sizeof(faces[0]);
    test_allocator_state a = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(litryn_font_opentype_create_faces(test_allocator_make(&a), 1, faces, count,
                                            (litryn_font_resource_limits){16, 64000000, 128000000},
                                            &fonts) == LITRYN_OK);
    CHECK(litryn_font_opentype_count(fonts) == count);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_font_opentype_face got;
        CHECK(litryn_font_opentype_face_at(fonts, i, &got) == LITRYN_OK);
        CHECK(got.family_length == faces[i].family_length &&
              !memcmp(got.family, faces[i].family, got.family_length));
        CHECK(got.weight == faces[i].weight && got.width == faces[i].width &&
              got.style == faces[i].style && got.role == faces[i].role &&
              got.language == faces[i].language);
        CHECK(!got.file.bytes == !faces[i].file.bytes && got.file.length == faces[i].file.length);
    }

    const litryn_u64 later = LITRYN_TYPESETTING_FACE_STANDS_IN;
    const litryn_u64 unregioned = LITRYN_TYPESETTING_FACE_REGION_DEFAULT;
    const litryn_u64 near = LITRYN_TYPESETTING_FACE_NEAREST;
    const litryn_u64 unknown = LITRYN_TYPESETTING_FACE_UNKNOWN_FAMILY;
    const litryn_u64 box = LITRYN_TYPESETTING_FACE_LACKS;
    static const char ij[] = "\xc4\xb2", harbour[] = "\xe6\xb8\xaf", stop[] = "\xe3\x80\x82";
    static const char grin[] = "\xf0\x9f\x98\x80", chosen[] = "A\xef\xb8\x8f";

    const struct
    {
        const char *family, *language, *text;
        unsigned weight, width; /* Zero for normal. */
        bool italic;
        size_t prefer; /* The face before it, by index from one; zero for none. */
        size_t face;
        litryn_u64 marks;
    } cases[] = {
        /* The first listed family holding it, and a later one standing in. */
        {"Serif\x1fTinos", "en", "A", 0, 0, false, 0, 1, 0},
        {"Serif\x1fTinos", "en", ij, 0, 0, false, 0, 11, later},
        /* A listed family there is not is passed over, and told of on every face. */
        {"Nowhere\x1fSerif", "en", "A", 0, 0, false, 0, 1, unknown},
        {"Serif\x1fNowhere", "en", "A", 0, 0, false, 0, 1, unknown},
        {"Nowhere", "en", "A", 0, 0, false, 0, 11, unknown},
        {"Nowhere", "en", "A", 700, 0, false, 0, 12, unknown},
        {"Nowhere", "en", grin, 0, 0, false, 0, 11, unknown | box},
        /* A family whose files cannot be used is passed over, its own problem told. */
        {"Broken\x1fSerif", "en", "A", 0, 0, false, 0, 1, 0},
        {"Broken", "en", "A", 0, 0, false, 0, 11, 0},
        {"Broken", "en", "A", 700, 0, false, 0, 12, 0},
        /* So is one face of a family, whose other faces stand for it. */
        {"Partly", "en", "A", 700, 0, false, 0, 7, 0},
        {"Partly", "en", "A", 600, 0, false, 0, 7, near},
        /* The release fallback, by region; with no region, the default one, marked. */
        {"Tinos", "ja", harbour, 0, 0, false, 0, 9, later},
        {"Tinos", "zh-hans", harbour, 0, 0, false, 0, 10, later},
        {"Tinos", "en", harbour, 0, 0, false, 0, 10, later | unregioned},
        /* Its nearest face is no problem: the document names none of its families, or does. */
        {"Tinos", "ja", harbour, 700, 0, false, 0, 9, later},
        {"CJK", "ja", harbour, 700, 0, false, 0, 9, near},
        /* After it the default family, without a problem as well. */
        {"Serif", "en", ij, 0, 0, false, 0, 11, later},
        {"Serif", "en", ij, 600, 0, false, 0, 12, later},
        /* A Common cluster stays in the family before it, else takes the first holding it. */
        {"Serif\x1fTinos", "ja", stop, 0, 0, false, 9, 9, later},
        {"Serif\x1fTinos", "ja", ",", 0, 0, false, 9, 1, 0},
        {"Tinos", "ja", ",", 0, 0, false, 11, 11, 0},
        /* Characters that show nothing by themselves choose and refuse no face. */
        {"Serif", "en", chosen, 0, 0, false, 0, 1, 0},
        {"Serif", "en", "\xe2\x80\x8d", 0, 0, false, 0, 1, 0},
        /* A character no family holds is the box of the text's own face. */
        {"Serif", "en", grin, 0, 0, false, 0, 1, box},
        {"Many\x1fTinos", "en", grin, 600, 0, false, 0, 3, box},
        {"Many\x1fTinos", "en", grin, 0, 0, true, 0, 5, box},
        /* Italic Han has no italic face, and is set upright; other text is set in the nearest. */
        {"Tinos", "ja", harbour, 0, 0, true, 0, 9, later},
        {"CJK", "ja", harbour, 0, 0, true, 0, 9, 0},
        {"Serif", "en", "A", 0, 0, true, 0, 1, near},
        {"Serif", "en", "A", 700, 0, false, 0, 1, near},
        /* The face asked where it holds the character, else the nearest that does. */
        {"Pair", "en", "A", 0, 0, true, 0, 14, 0},
        {"Pair", "en", ij, 0, 0, true, 0, 13, near},
        /* The nearest: the slant first, then the width, then the weight, of two as near the one
         * further from normal. */
        {"Many", "en", "A", 300, 0, false, 0, 2, 0},
        {"Many", "en", "A", 600, 750, false, 0, 4, 0},
        {"Many", "en", "A", 0, 0, true, 0, 5, 0},
        {"Many", "en", "A", 700, 0, true, 0, 5, near},
        {"Many", "en", "A", 0, 0, false, 0, 2, near},
        {"Many", "en", "A", 100, 0, false, 0, 2, near},
        {"Many", "en", "A", 450, 0, false, 0, 3, near},
        {"Many", "en", "A", 900, 0, false, 0, 3, near},
        {"Many", "en", "A", 300, 750, false, 0, 4, near},
        {"Many", "en", "A", 300, 875, false, 0, 4, near},
        {"Many", "en", "A", 300, 880, false, 0, 2, near},
        {"Many", "en", "A", 300, 1200, false, 0, 2, near},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        litryn_typesetting_scalar scalars[4];
        const unsigned char *text = (const unsigned char *)cases[i].text;
        const litryn_u32 length = (litryn_u32)strlen(cases[i].text);
        size_t scalar_count = 0;
        for (litryn_u32 at = 0; at < length;)
        {
            const litryn_u32 bytes = (litryn_u32)litryn_utf8_scalar_at(text + at, length - at);
            CHECK(bytes && scalar_count < sizeof(scalars) / sizeof(scalars[0]));
            scalars[scalar_count++] =
                (litryn_typesetting_scalar){.value = litryn_utf8_scalar_of(text + at, bytes),
                                            .logical_start = at,
                                            .logical_length = bytes};
            at += bytes;
        }
        litryn_typesetting_font_request q = {.family = cases[i].family,
                                             .language = cases[i].language,
                                             .utf8 = text,
                                             .logical_length = length,
                                             .scalars = scalars,
                                             .scalar_count = scalar_count};
        q.key.family.length = strlen(cases[i].family);
        q.key.language.length = strlen(cases[i].language);
        q.key.weight = cases[i].weight ? litryn_typography_weight_of(cases[i].weight) : 0;
        q.key.width = cases[i].width ? litryn_typography_width_of(cases[i].width) : 0;
        q.key.style = cases[i].italic ? slanted : upright;
        if (cases[i].prefer)
        {
            /* As the resolver gave it: the fallback's faces stand in. */
            q.prefer.value = litryn_font_face_value(cases[i].prefer, 0, 0) |
                             (faces[cases[i].prefer - 1].role == fallback ? later : 0u);
        }
        litryn_typesetting_font got, again;
        CHECK(litryn_font_opentype_resolve(fonts, &q, &got) == LITRYN_OK && got.found);
        CHECK(litryn_font_opentype_resolve(fonts, &q, &again) == LITRYN_OK && again.found &&
              again.face.value == got.face.value && again.token == got.token);
        const litryn_u64 marks = got.face.value ^ litryn_font_face_outlines(got.face.value);
        if (litryn_font_face_id(got.face.value) != cases[i].face || marks != cases[i].marks)
        {
            fprintf(stderr, "case %zu: face %u, marks %llx\n", i,
                    (unsigned)litryn_font_face_id(got.face.value), (unsigned long long)marks);
        }
        CHECK(litryn_font_face_id(got.face.value) == cases[i].face && marks == cases[i].marks);
    }
    /* The scan's questions. */
    CHECK(litryn_font_opentype_family_holds(fonts, NULL, 0, 0x132u) == LITRYN_FONT_OPENTYPE_HOLDS);
    CHECK(litryn_font_opentype_family_holds(fonts, "Serif", 5, 0x132u) ==
          LITRYN_FONT_OPENTYPE_LACKS);
    CHECK(litryn_font_opentype_family_holds(fonts, "Broken", 6, 'A') ==
          LITRYN_FONT_OPENTYPE_NO_FILE);
    CHECK(litryn_font_opentype_family_holds(fonts, "Nowhere", 7, 'A') ==
          LITRYN_FONT_OPENTYPE_NO_FAMILY);
    CHECK(litryn_font_opentype_common(0x3002u) && !litryn_font_opentype_common(0x6e2fu));
    litryn_font_opentype_destroy(fonts);
    litryn_vector_destroy(&tinos);
    litryn_vector_destroy(&serif);
    litryn_vector_destroy(&japanese);
    CHECK(!a.live_count && !a.metadata_error);
    puts("family selection: list order, families there are not, unusable files, the release "
         "fallback by region, the default family, Common clusters, the nearest face and the box; "
         "passed");
    return true;
}

static bool work_growth(void)
{
    const size_t counts[] = {1, 16, 64};
    test_allocator_state a = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&a, &fonts, 0));
    for (unsigned calls = 0; calls < 2; ++calls)
        for (size_t sample = 0; sample < 3; ++sample)
        {
            litryn_vector source;
            CHECK(litryn_vector_init(&source, litryn_allocator_system(), 1, 1) == LITRYN_OK);
            const char *header =
                "\\style(basic, font-family: \"Tinos\")\n\\document(style: basic)\n"
                "\n"
                "\\command(id, takes: inline){ return body }\n"
                "\n";
            CHECK(litryn_vector_append(&source, header, strlen(header)) == LITRYN_OK);
            for (size_t i = 0; i < counts[sample]; ++i)
            {
                const char *piece = calls ? "\\id{X} " : "X ";
                CHECK(litryn_vector_append(&source, piece, strlen(piece)) == LITRYN_OK);
            }
            const char zero = 0;
            CHECK(litryn_vector_append(&source, &zero, 1) == LITRYN_OK);
            litryn_render_frame *frame;
            size_t callbacks;
            CHECK(make_frame(source.data, 0, fonts, &frame, &callbacks));
            CHECK(callbacks == (calls ? counts[sample] : 0));
            litryn_vector_destroy(&source);
            litryn_text_display_view d;
            litryn_evaluated_snapshot semantics;
            CHECK(litryn_text_display_get(litryn_render_frame_display(frame), &d) == LITRYN_OK);
            CHECK(litryn_evaluated_get(litryn_render_frame_semantics(frame), &semantics) ==
                  LITRYN_OK);
            CHECK(semantics.text_length == 2 * counts[sample] - 1 &&
                  semantics.call_count == callbacks && d.cluster_count == 2 * counts[sample] - 1);
            litryn_vector html;
            litryn_text_svg_work work;
            CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                                   litryn_render_frame_display(frame), svg_limits(),
                                                   &html, &work, NULL, NULL) == LITRYN_OK);
            CHECK(work.outlines == (sample ? 2 : 1) && work.glyphs == d.draw_count &&
                  litryn_font_resources_count(d.resources) == 4);
            litryn_vector_destroy(&html);
            printf("native growth calls=%zu logical=%zu mappings=%zu clusters=%zu glyphs=%zu "
                   "lines=%zu pages=%zu capture_bytes=%zu outlines=%zu segments=%zu svg_bytes=%zu "
                   "svg_peak=%zu\n",
                   callbacks, semantics.text_length, semantics.mapping_count, d.cluster_count,
                   d.draw_count, d.line_count, d.page_count, d.storage_bytes, work.outlines,
                   work.segments, work.bytes, work.peak_bytes);
            litryn_render_frame_destroy(frame);
        }
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

static bool decimal_format(void)
{
    /* Exact binary inputs and decimal spellings. The independent integer-ratio
     * oracle below compares output nanounits against numerator / 2^shift,
     * without repeating the formatter's floating multiplication/addition. */
    const struct
    {
        double input;
        litryn_u64 numerator;
        unsigned shift;
        const char *expected;
    } cases[] = {
        {0x0.0p+0, UINT64_C(0), 0, "0.000000000"},
        {0x1.e0685c180db90p+18, UINT64_C(528213803011513), 30, "491937.438968116"},
        {0x1.0000000000000p-10, UINT64_C(1), 10, "0.000976563"},
        {0x1.fffffffffffffp-11, UINT64_C(9007199254740991), 63, "0.000976562"},
        {0x1.0000000000001p-10, UINT64_C(4503599627370497), 62, "0.000976563"},
        {0x1.0000000000000p-31, UINT64_C(1), 31, "0.000000000"},
        {0x1.0000000000000p-30, UINT64_C(1), 30, "0.000000001"},
        {0x1.fffffffffffffp-1, UINT64_C(9007199254740991), 53, "1.000000000"},
        {0x1.0000000000000p+0, UINT64_C(1), 0, "1.000000000"},
        {0x1.0000000000001p+0, UINT64_C(4503599627370497), 52, "1.000000000"},
        {0x1.fffffffffffffp+18, UINT64_C(9007199254740991), 34, "524288.000000000"},
        {0x1.0000000000000p+19, UINT64_C(524288), 0, "524288.000000000"},
        {0x1.0000000000001p+19, UINT64_C(4503599627370497), 33, "524288.000000000"},
        {0x1.e847fffffffffp+19, UINT64_C(8589934591999999), 33, "1000000.000000000"},
        {0x1.e848000000000p+19, UINT64_C(1000000), 0, "1000000.000000000"},
    };

    CHECK(fegetround() == FE_TONEAREST);
    CHECK(setlocale(LC_NUMERIC, ""));
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        CHECK(cases[i].input == ldexp((double)cases[i].numerator, -(int)cases[i].shift));
        for (unsigned sign = 0; sign < 2; ++sign)
        {
            litryn_text_svg_decimal result;
            CHECK(litryn_text_svg_format_number(sign ? -cases[i].input : cases[i].input, &result) ==
                  LITRYN_OK);
            bool negative = sign && strcmp(cases[i].expected, "0.000000000");
            CHECK(result.length == strlen(cases[i].expected) + (negative ? 1 : 0));
            CHECK(!negative || result.bytes[0] == '-');
            CHECK(!strcmp(result.bytes + (negative ? 1 : 0), cases[i].expected));
            litryn_u64 fixed = 0;
            for (size_t j = negative ? 1 : 0; j < result.length; ++j)
            {
                if (result.bytes[j] == '.')
                    continue;
                CHECK(result.bytes[j] >= '0' && result.bytes[j] <= '9');
                fixed = fixed * 10 + (unsigned)(result.bytes[j] - '0');
            }
            litryn_u64 denominator = UINT64_C(1) << cases[i].shift;
            litryn_u64 whole;
            litryn_u64 remainder;
            CHECK(litryn_integer_product_ratio(cases[i].numerator, UINT64_C(1000000000),
                                               denominator, &whole, &remainder) == LITRYN_OK);
            CHECK(fixed == whole || fixed == whole + 1);
            litryn_u64 error = fixed == whole ? remainder : denominator - remainder;
            CHECK(error <= (denominator / 8) * 5); /* <= 5/8 nanounit, exactly. */
            if (i == 1)
            {
                /* Exact error 1077507/2097152 nanounits exceeds 1/2: this
                 * approximation intentionally does not claim nearest decimal. */
                CHECK(error == UINT64_C(1077507) * 512 && error > denominator / 2);
            }
        }
    }
    litryn_text_svg_decimal sentinel;
    litryn_text_svg_decimal out;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    const double invalid[] = {NAN, INFINITY, -INFINITY, 0x1.e848000000001p+19,
                              -0x1.e848000000001p+19};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
    {
        memcpy(&out, &sentinel, sizeof(out));
        CHECK(litryn_text_svg_format_number(invalid[i], &out) == LITRYN_ERROR_LIMIT &&
              !memcmp(&sentinel, &out, sizeof(out)));
    }
    CHECK(litryn_text_svg_format_number(0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    printf("PASS SVG decimal approximation: 30 signed exact cases, rational 5/8-nanounit "
           "bound, refusals, locale decimal point '%s'\n",
           localeconv()->decimal_point);
    CHECK(setlocale(LC_NUMERIC, "C"));
    return true;
}

/* A decimal as integer billionths, read independently of the writer: an optional minus, digits,
 * and an optional point with at most nine digits after it. */
static bool billionths(const char *text, size_t length, int64_t *out)
{
    size_t k = 0;
    const bool negative = length && text[0] == '-';
    k += negative;
    int64_t whole = 0, fraction = 0, scale = 1000000000;
    bool digits = false, point = false;
    for (; k < length; ++k)
    {
        if (text[k] == '.' && !point)
        {
            point = true;
            continue;
        }
        if (text[k] < '0' || text[k] > '9' || (point && scale == 1))
        {
            return false;
        }
        digits = true;
        if (point)
        {
            scale /= 10;
            fraction += (text[k] - '0') * scale;
        }
        else
        {
            whole = whole * 10 + (text[k] - '0');
        }
    }
    const int64_t magnitude = whole * 1000000000 + fraction;
    *out = negative ? -magnitude : magnitude;
    return digits;
}

/* PDF's numbers: litryn_text_svg_format_number's value, read back, in the fewest characters PDF
 * reads it in (no trailing zero, no bare point, no whole part of zero, no minus on zero). */
static bool pdf_decimal_format(void)
{
    static const struct
    {
        double input;
        const char *expected;
    } cases[] = {{0, "0"},
                 {0.5, ".5"},
                 {-0.5, "-.5"},
                 {1, "1"},
                 {-1, "-1"},
                 {12.5, "12.5"},
                 {0x1.e0685c180db90p+18, "491937.438968116"},
                 {0x1.0000000000000p-10, ".000976563"},
                 {0x1.0000000000000p-31, "0"},
                 {-0x1.0000000000000p-31, "0"},
                 {-0x1.0000000000000p-30, "-.000000001"},
                 {0x1.fffffffffffffp-1, "1"},
                 {1000000, "1000000"},
                 {-1000000, "-1000000"},
                 {72.0 / 100, ".72"},
                 {10, "10"},
                 {100.25, "100.25"}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        litryn_text_svg_decimal result;
        CHECK(litryn_text_svg_pdf_number(cases[i].input, &result) == LITRYN_OK);
        if (strcmp(result.bytes, cases[i].expected) || result.length != strlen(result.bytes))
        {
            fprintf(stderr, "%a: %s, not %s\n", cases[i].input, result.bytes, cases[i].expected);
            return false;
        }
    }
    uint64_t seed = UINT64_C(0x9e3779b97f4a7c15);
    size_t checked = 0;
    for (size_t round = 0; round < 2000000; ++round)
    {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        const unsigned kind = (unsigned)(seed % 5);
        const double unit = (double)(seed >> 11) / 9007199254740992.0; /* [0, 1) */
        const double sign = (seed >> 8) & 1 ? -1.0 : 1.0;
        const double value =
            kind == 0   ? sign * unit * 1000000.0
            : kind == 1 ? sign * (double)((seed >> 20) % 2000001) / 1000.0
            : kind == 2 ? sign * ldexp((double)((seed >> 20) % 4096), -(int)((seed >> 40) % 24))
            : kind == 3 ? sign * (double)((seed >> 20) % 1000000)
                        : sign * unit * 1e-6;
        litryn_text_svg_decimal fixed, shortest;
        CHECK(litryn_text_svg_format_number(value, &fixed) == LITRYN_OK);
        CHECK(litryn_text_svg_pdf_number(value, &shortest) == LITRYN_OK);
        int64_t a = 0, b = 0;
        CHECK(billionths(fixed.bytes, fixed.length, &a));
        CHECK(billionths(shortest.bytes, shortest.length, &b));
        CHECK(a == b);
        const char *text = shortest.bytes;
        const size_t n = shortest.length;
        const char *point = memchr(text, '.', n);
        CHECK(n && n == strlen(text) && n < fixed.length + 1);
        CHECK(!point || (text[n - 1] != '0' && text[n - 1] != '.'));
        CHECK(!point || point == text || point[-1] != '0' ||
              (point - text >= 2 && point[-2] != '-'));
        CHECK(strcmp(text, "-0") && (text[0] != '-' || text[1] != '.' || n > 2));
        CHECK(text[text[0] == '-'] != '0' || n == 1u + (text[0] == '-'));
        CHECK(text[0] != '-' || b < 0);
        ++checked;
    }
    litryn_text_svg_decimal sentinel, out;
    memset(&sentinel, 0xa5, sizeof(sentinel));
    memcpy(&out, &sentinel, sizeof(out));
    CHECK(litryn_text_svg_pdf_number(NAN, &out) == LITRYN_ERROR_LIMIT &&
          !memcmp(&sentinel, &out, sizeof(out)));
    CHECK(litryn_text_svg_pdf_number(2e6, &out) == LITRYN_ERROR_LIMIT &&
          !memcmp(&sentinel, &out, sizeof(out)));
    CHECK(litryn_text_svg_pdf_number(0, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    printf("PASS PDF decimals: %zu exact cases and %zu values read back to the nine-decimal value, "
           "each in its shortest form\n",
           sizeof(cases) / sizeof(cases[0]), checked);
    return true;
}

static bool outline_transform(void)
{
    /* The exact numerator product exceeds u64, but both outward bounds fit.
     * Independent quotient: 1000*715827883*10100000001 / (2048*10000000000)
     * lies strictly between 353020586 and 353020587. */
    for (unsigned negative = 0; negative < 2; ++negative)
    {
        for (unsigned ceiling = 0; ceiling < 2; ++ceiling)
        {
            litryn_i64 coordinate = 937;
            CHECK(litryn_font_outline_coordinate(negative ? -1000 : 1000, 715827883,
                                                 UINT64_C(10100000001), UINT64_C(10000000000), 2048,
                                                 ceiling != 0, -17, &coordinate) == LITRYN_OK);
            const litryn_i64 expected =
                negative ? (ceiling ? -353020586 : -353020587) : (ceiling ? 353020587 : 353020586);
            CHECK(coordinate == expected - 17);
        }
    }
    litryn_i64 unchanged = 937;
    CHECK(litryn_font_outline_coordinate(1, 1, 1, 1, 1, false, INT64_MAX, &unchanged) ==
              LITRYN_ERROR_LIMIT &&
          unchanged == 937);
    CHECK(litryn_font_outline_coordinate(1, 1, 1, 0, 1, false, 0, &unchanged) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          unchanged == 937);
    const int64_t inch = LITRYN_LAYOUT_ONE_INCH;
    litryn_text_draw draw = {.geometry = {.inline_origin = 2 * inch,
                                          .block_origin = 3 * inch,
                                          .horizontal_scale_numerator = 3,
                                          .horizontal_scale_denominator = 2}};
    litryn_text_draw_style style = {.materialized_size = inch, .units_per_em = 100};
    double values[6];
    CHECK(litryn_text_svg_transform(&draw, &style, values) == LITRYN_OK);
    CHECK(fabs(values[0] - 0.015) < 1e-15 && values[1] == 0 && values[2] == 0 &&
          values[3] == -0.01 && values[4] == 2 && values[5] == 3);
    /* Outline point (100,50) paints at (3.5,2.5), not (4.5,-3.5). */
    CHECK(fabs(values[4] + 100 * values[0] - 3.5) < 1e-15 && values[5] + 50 * values[3] == 2.5);
    draw.geometry.inline_origin = -inch;
    style.materialized_size = 0;
    CHECK(litryn_text_svg_transform(&draw, &style, values) == LITRYN_OK && values[0] == 0 &&
          values[3] == 0 && values[4] == -1 && values[5] == 3);
    double saved[6];
    memcpy(saved, values, sizeof(saved));
    draw.geometry.inline_origin = INT64_MAX;
    CHECK(litryn_text_svg_transform(&draw, &style, values) == LITRYN_ERROR_LIMIT &&
          !memcmp(saved, values, sizeof(saved)));
    draw.geometry.horizontal_scale_denominator = 0;
    CHECK(litryn_text_svg_transform(&draw, &style, values) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(saved, values, sizeof(saved)));
    puts("PASS independent outline expansion, zero scale, signed origin and y inversion");
    return true;
}

static bool empty_paint(void)
{
    test_allocator_state a = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&a, &fonts, 0));
    const char *sources[] = {"", "\\lua{}",
                             ("\\command(omit, takes: inline){ return doc.content({}) }\n"
                              "\n"
                              "\\omit{\\unknown{Hidden}}")};
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_render_frame *frame;
        size_t callbacks;
        CHECK(make_frame(sources[i], 0, fonts, &frame, &callbacks));
        CHECK(callbacks == (i == 2 ? 1 : 0));
        litryn_text_display_view d;
        litryn_evaluated_snapshot semantics;
        CHECK(litryn_text_display_get(litryn_render_frame_display(frame), &d) == LITRYN_OK &&
              !d.page_count && !d.line_count && !d.draw_count);
        CHECK(litryn_evaluated_get(litryn_render_frame_semantics(frame), &semantics) == LITRYN_OK &&
              !semantics.paragraph_count && semantics.call_count == callbacks &&
              semantics.component_count == callbacks);
        litryn_vector html;
        litryn_text_svg_work work;
        CHECK(litryn_text_svg_fragment_observe(test_allocator_make(&a),
                                               litryn_render_frame_display(frame), svg_limits(),
                                               &html, &work, NULL, NULL) == LITRYN_OK &&
              !work.glyphs && !work.outlines && !work.segments && !work.provider_work);
        litryn_vector_destroy(&html);
        litryn_vector lines = {0};
        litryn_vector bounds = {0};
        litryn_font_outline_work bounds_work;
        CHECK(lines_bounded(test_allocator_make(&a), frame, NULL, &lines, &bounds, &bounds_work) ==
                  LITRYN_OK &&
              !bounds.length && !bounds_work.calls);
        litryn_native_inspection *inspection = NULL;
        CHECK(litryn_inspection_capture_bands(
                  test_allocator_make(&a), (litryn_record_store){0}, frame, &lines, &bounds, NULL,
                  NULL, NULL, NULL,
                  (litryn_inspection_limits){1000, 1000000, 10000, 100, 100, false, false, 0},
                  &inspection, NULL) == LITRYN_OK);
        litryn_inspection_view descriptors;
        litryn_inspection_work inspection_work;
        CHECK(litryn_native_inspection_get(inspection, &descriptors, &inspection_work) ==
                  LITRYN_OK &&
              !descriptors.pages && !descriptors.region_count &&
              descriptors.component_count == callbacks);
        litryn_native_inspection_destroy(inspection);
        litryn_vector_destroy(&bounds);
        litryn_vector_destroy(&lines);
        litryn_render_frame_destroy(frame);
    }
    /* Positive semantic size can materialize to zero. The x + acute cluster
     * instead has a real zero-advance mark with a nonempty outline. */
    const char *small[] = {
        "\\style(basic,font-family:\"Tinos\",font-size:0.000000000001pt)\n\\document(style:basic)\n"
        "\n"
        "\\command(id, takes: inline){ return body }\n"
        "\n"
        "\\id{X}",
        "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n"
        "\n"
        "\\command(id, takes: inline){ return body }\n"
        "\n"
        "\\id{x\xcc\x81}"};
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_render_frame *frame = NULL;
        size_t callbacks;
        CHECK(make_frame(small[i], 0, fonts, &frame, &callbacks) && callbacks == 1);
        litryn_text_display_view display;
        CHECK(litryn_text_display_get(litryn_render_frame_display(frame), &display) == LITRYN_OK &&
              display.draw_count == 1 + i && display.line_count == 1);
        CHECK(litryn_text_display_draw_at(&display, i).geometry.inline_advance == 0);
        if (!i)
            CHECK(litryn_text_display_style_at(&display,
                                               litryn_text_display_draw_at(&display, 0).style)
                      .materialized_size == 0);
        litryn_vector lines = {0};
        litryn_vector bounds = {0};
        litryn_font_outline_work work;
        CHECK(lines_bounded(test_allocator_make(&a), frame, NULL, &lines, &bounds, &work) ==
                  LITRYN_OK &&
              bounds.length == 1 + i);
        CHECK(((const litryn_inspection_outline *)bounds.data)[i].empty == !i);
        litryn_native_inspection *inspection = NULL;
        CHECK(litryn_inspection_capture_bands(
                  test_allocator_make(&a), (litryn_record_store){0}, frame, &lines, &bounds, NULL,
                  NULL, NULL, NULL,
                  (litryn_inspection_limits){1000, 1000000, 10000, 100, 100, false, false, 0},
                  &inspection, NULL) == LITRYN_OK);
        litryn_vector_destroy(&bounds);
        litryn_vector_destroy(&lines);
        litryn_render_frame_destroy(frame);
        litryn_inspection_view d;
        litryn_inspection_work capture_work;
        CHECK(litryn_native_inspection_get(inspection, &d, &capture_work) == LITRYN_OK &&
              d.component_count == 1 && d.region_count == 3 * i);
        size_t scratch[10];
        size_t out[10];
        size_t count;
        size_t visits;
        CHECK(litryn_native_inspection_coverage(inspection, d.identity, 0, 1, 0, d.pages,
                                                (litryn_inspection_scratch){scratch, 10}, out, 10,
                                                &count, &visits) == LITRYN_OK &&
              count == 3 * i);
        litryn_inspection_hit hit;
        litryn_i64 x = 0;
        litryn_i64 y = 0;
        if (i)
        {
            const litryn_inspection_region r = test_region(inspection, 2);
            CHECK(r.kind == LITRYN_INSPECTION_OUTLINE);
            x = r.left + (r.right - r.left) / 2;
            y = r.top + (r.bottom - r.top) / 2;
        }
        CHECK(litryn_native_inspection_hit(inspection, d.identity, 0, x, y,
                                           (litryn_inspection_scratch){scratch, 10}, out, 10,
                                           &hit) == LITRYN_OK &&
              !hit.ordinary && hit.count == i && (hit.region_count != 0) == (i != 0));
        litryn_native_inspection_destroy(inspection);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!a.live_count && !a.metadata_error);
    puts("PASS empty frames and zero-sized materialization: no invented targets; zero-advance "
         "mark retains its outline target");
    return true;
}

#ifdef LITRYN_TEST_EDITOR
static clock_t unavailable_clock(void)
{
    return (clock_t)-1;
}

static bool native_publication(void)
{
    fixture f;
    const char *source = "\\style(basic, font-family: \"Tinos\")\n\\document(style: basic)\n"
                         "\n"
                         "\\command(x, takes: inline){ return body }\n"
                         "\n"
                         "A\\x{X}B";
    CHECK(create(&f, source, 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    test_allocator_state a = {0};
    test_allocator_state fonts_allocator = {0};
    litryn_font_opentype *fonts;
    CHECK(open_fonts(&fonts_allocator, &fonts, 0));
    litryn_live_native_policy policy = {.fonts = fonts,
                                        .hyphenation = TEST_HYPHENATION,
                                        .measure = LITRYN_LAYOUT_ONE_INCH * 3,
                                        .page_extent = LITRYN_LAYOUT_ONE_INCH,
                                        .reuse_plans = false,
                                        .reuse = NULL};
    litryn_evaluated_limits limits = {4000000, 200000, 2000000, 1000, 64000000};
    litryn_native_presentation prior = {0};
    litryn_native_presentation next = {0};
    litryn_native_report report;
    CHECK(litryn_native_presentation_create(test_allocator_make(&a), document.result, f.source,
                                            NULL, NULL, 1, &policy, limits, 16000000, NULL, &prior,
                                            &report) == LITRYN_OK);
    CHECK(report.phase == LITRYN_NATIVE_READY && report.regions == 6 && report.bounds.calls == 3);
    litryn_serialization_profile observed = {0};
    policy.serialization = &observed;
    CHECK(litryn_native_presentation_create(test_allocator_make(&a), document.result, f.source,
                                            NULL, NULL, 1, &policy, limits, 16000000, NULL, &next,
                                            &report) == LITRYN_OK);
    CHECK(observed.invoked && observed.publication == 1 && observed.entered == 63 &&
          observed.valid == 63 && observed.svg_entered == 15 && observed.svg_valid == 15 &&
          observed.result == LITRYN_OK);
    CHECK(observed.source_bytes == strlen(source) && observed.packet_bytes == report.packet_bytes &&
          observed.svg_bytes == report.svg_bytes && observed.output_bytes == next.html.length);
    CHECK(next.html.length == prior.html.length &&
          !memcmp(next.html.data, prior.html.data, prior.html.length));
    litryn_native_presentation_destroy(&next);
    observed.read_clock = unavailable_clock;
    CHECK(litryn_native_presentation_create(test_allocator_make(&a), document.result, f.source,
                                            NULL, NULL, 1, &policy, limits, 16000000, NULL, &next,
                                            &report) == LITRYN_OK);
    CHECK(observed.entered == 63 && observed.valid == 0 && observed.svg_entered == 15 &&
          observed.svg_valid == 0 && observed.result == LITRYN_OK);
    CHECK(next.html.length == prior.html.length &&
          !memcmp(next.html.data, prior.html.data, prior.html.length));
    litryn_native_presentation_destroy(&next);
    observed.read_clock = NULL;
    litryn_source *unrelated = NULL;
    CHECK(litryn_source_create(test_allocator_make(&a), source, strlen(source), &unrelated) ==
          LITRYN_OK);
    next = prior;
    CHECK(litryn_native_presentation_create(test_allocator_make(&a), document.result, unrelated,
                                            NULL, NULL, 2, &policy, limits, 16000000, NULL, &next,
                                            &report) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(next.frame == prior.frame && next.source == prior.source);
    litryn_source_destroy(unrelated);
    next = (litryn_native_presentation){0};
    size_t before = a.attempts;
    CHECK(litryn_native_presentation_create(test_allocator_make(&a), document.result, f.source,
                                            NULL, NULL, 2, &policy, limits, 16000000, NULL, &next,
                                            &report) == LITRYN_OK);
    size_t attempts = a.attempts - before;
    litryn_native_presentation_destroy(&next);
    size_t live = a.live_count;
    for (size_t i = 1; i <= attempts; ++i)
    {
        a.fail_on_attempt = a.attempts + i;
        next = prior;
        litryn_result status = litryn_native_presentation_create(
            test_allocator_make(&a), document.result, f.source, NULL, NULL, 2, &policy, limits,
            16000000, NULL, &next, &report);
        CHECK(observed.invoked && observed.result == status &&
              (observed.valid & ~observed.entered) == 0);
        CHECK(status != LITRYN_OK && next.frame == prior.frame &&
              next.inspection == prior.inspection && a.live_count == live);
        a.fail_on_attempt = 0;
    }
    CHECK(litryn_native_presentation_create(test_allocator_make(&a), document.result, f.source,
                                            NULL, NULL, 3, &policy, limits, 16000000, NULL, &next,
                                            &report) == LITRYN_OK);
    CHECK(next.source->length == strlen(source) &&
          !memcmp(next.source->bytes, source, strlen(source)));
    litryn_document_destroy(document.result);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    litryn_inspection_view d;
    litryn_inspection_work work;
    CHECK(litryn_native_inspection_get(prior.inspection, &d, &work) == LITRYN_OK &&
          d.component_count == 1);
    size_t scratch[16];
    size_t regions[16];
    size_t count;
    size_t visits;
    CHECK(litryn_native_inspection_coverage(prior.inspection, d.identity, 0, 1, 0, d.pages,
                                            (litryn_inspection_scratch){scratch, 16}, regions, 16,
                                            &count, &visits) == LITRYN_OK &&
          count == 2);
    CHECK(prior.source->length == strlen(source) &&
          !memcmp(prior.source->bytes, source, strlen(source)));
    CHECK(prior.html.length > 10000 && next.html.length == prior.html.length);
    printf("native publication allocation sites=%zu regions=%zu source=%zu packet=%zu svg=%zu "
           "query=%zu html=%zu\n",
           attempts, report.regions, prior.source->length, report.packet_bytes, report.svg_bytes,
           report.query_bytes, prior.html.length);
    litryn_native_presentation_destroy(&prior);
    litryn_native_presentation_destroy(&next);
    CHECK(!a.live_count && !a.metadata_error && !fonts_allocator.live_count &&
          !fonts_allocator.metadata_error);
    return true;
}

static bool forward_geometry(void)
{
    test_allocator_state fm = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 1));
    litryn_live_native_policy policy = {.fonts = fonts,
                                        .hyphenation = TEST_HYPHENATION,
                                        .measure = LITRYN_LAYOUT_ONE_INCH * 3,
                                        .page_extent = LITRYN_LAYOUT_ONE_INCH,
                                        .reuse_plans = false,
                                        .reuse = NULL};
    const char *sources[] = {
        "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n"
        "\\command(f, takes: inline){ return doc.content({doc.text('f'),body}) }\n"
        "\\command(e, takes: inline){ return doc.content({doc.text('e'),body}) }\n"
        "\n"
        "\\f{i} \\e{\xcc\x81}",
        "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n"
        "\\command(f, takes: inline){ return doc.content({doc.text('f'),doc.forward(body)}) }\n"
        "\\command(e, takes: inline){ return doc.content({doc.text('e'),doc.forward(body)}) }\n"
        "\n"
        "\\f{i} \\e{\xcc\x81}"};
    litryn_native_presentation frames[2] = {0};
    for (size_t k = 0; k < 2; ++k)
    {
        fixture f;
        CHECK(create(&f, sources[k], 0));
        litryn_document_report document;
        CHECK(document_success(&f, &document));
        litryn_native_report report;
        CHECK(litryn_native_presentation_create(
                  test_allocator_make(&memory), document.result, f.source, f.syntax, f.authored,
                  k + 1, &policy,
                  (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000}, 16000000,
                  NULL, &frames[k], &report) == LITRYN_OK &&
              report.phase == LITRYN_NATIVE_READY);
        litryn_document_destroy(document.result);
        destroy(&f);
    }
    litryn_font_opentype_destroy(fonts);
    litryn_text_display_view a;
    litryn_text_display_view b;
    CHECK(litryn_text_display_get(litryn_render_frame_display(frames[0].frame), &a) == LITRYN_OK &&
          litryn_text_display_get(litryn_render_frame_display(frames[1].frame), &b) == LITRYN_OK);
    size_t exact_a = 0;
    size_t exact_b = 0;
    CHECK(exact_pages_name_their_lines(&a, &exact_a) &&
          exact_pages_name_their_lines(&b, &exact_b) && exact_a == a.page_count &&
          exact_b == b.page_count);
    CHECK(a.draw_count == b.draw_count && a.cluster_count == b.cluster_count &&
          a.page_count == b.page_count && a.line_count == b.line_count && a.draw_count == 3 &&
          litryn_text_display_cluster_at(&b, 0).logical_length == 2 &&
          litryn_text_display_draw_at(&b, 0).geometry.glyph == 417);
    for (size_t i = 0; i < a.draw_count; ++i)
    {
        const litryn_text_draw x_record = litryn_text_display_draw_at(&a, i);
        const litryn_text_draw *x = &x_record;
        const litryn_text_draw y_record = litryn_text_display_draw_at(&b, i);
        const litryn_text_draw *y = &y_record;
        CHECK(x->geometry.glyph == y->geometry.glyph &&
              x->geometry.inline_origin == y->geometry.inline_origin &&
              x->geometry.block_origin == y->geometry.block_origin &&
              x->geometry.face.value == y->geometry.face.value &&
              litryn_text_display_style_at(&a, x->style).materialized_size ==
                  litryn_text_display_style_at(&b, y->style).materialized_size &&
              x->geometry.horizontal_scale_numerator == y->geometry.horizontal_scale_numerator &&
              x->geometry.horizontal_scale_denominator == y->geometry.horizontal_scale_denominator);
    }
    CHECK(litryn_forward_target_count(&frames[0].edits) == 0 &&
          litryn_forward_target_count(&frames[1].edits) == 2);
    litryn_inspection_view d;
    litryn_inspection_work work;
    CHECK(litryn_native_inspection_get(frames[1].inspection, &d, &work) == LITRYN_OK);
    size_t checked = 0;
    for (size_t i = 0; i < d.region_count; ++i)
    {
        const litryn_inspection_region r = test_region(frames[1].inspection, i);
        if (r.kind != LITRYN_INSPECTION_CELL ||
            (litryn_text_display_cluster_at(&b, r.cluster).logical_start != 0 &&
             litryn_text_display_cluster_at(&b, r.cluster).logical_start != 3))
            continue;
        size_t scratch[16];
        size_t out[16];
        litryn_inspection_hit hit;
        CHECK(litryn_native_inspection_hit(
                  frames[1].inspection, d.identity, r.page, r.left + (r.right - r.left) / 2,
                  r.top + (r.bottom - r.top) / 2, (litryn_inspection_scratch){scratch, 16}, out, 16,
                  &hit) == LITRYN_OK &&
              !hit.ordinary && hit.count == 1 && hit.edit_state == LITRYN_INSPECTION_EDIT_MIXED);
        ++checked;
    }
    CHECK(checked == 2);
    litryn_native_presentation_destroy(&frames[0]);
    litryn_native_presentation_destroy(&frames[1]);
    CHECK(!memory.live_count && !memory.metadata_error && !fm.live_count && !fm.metadata_error);
    return true;
}

static bool blank_authority(void)
{
    const char *returns[] = {"doc.forward(body)", "body",
                             "doc.content({doc.forward(body),doc.forward(body)})",
                             "doc.forward(body)", "doc.content({doc.text(''),doc.content({})})"};
    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    const litryn_live_native_policy policy = {.fonts = fonts,
                                              .hyphenation = TEST_HYPHENATION,
                                              .measure = LITRYN_LAYOUT_ONE_INCH,
                                              .page_extent = LITRYN_LAYOUT_ONE_INCH / 8,
                                              .reuse_plans = false,
                                              .reuse = NULL};
    for (unsigned mode = 0; mode < 5; ++mode)
    {
        char source[1024];
        snprintf(source, sizeof(source),
                 "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n"
                 "\\command(x, takes: blocks){ return %s }\n"
                 "\\command(nested, takes: inline){ return body }\n"
                 "\n"
                 "\\x{%s}",
                 returns[mode],
                 mode == 3 ? "\\nested{\\blankline()}" : "\\blankline()\n\n\\blankline()");
        fixture f;
        CHECK(create(&f, source, mode % 3));
        litryn_document_report document;
        CHECK(document_success(&f, &document));
        test_allocator_state memory = {0};
        litryn_native_presentation frame = {0};
        litryn_native_report report;
        CHECK(litryn_native_presentation_create(
                  test_allocator_make(&memory), document.result, f.source, f.syntax, f.authored,
                  700 + mode, &policy,
                  (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000}, 16000000,
                  NULL, &frame, &report) == LITRYN_OK &&
              report.phase == LITRYN_NATIVE_READY);
        litryn_text_display_view display;
        CHECK(litryn_text_display_get(litryn_render_frame_display(frame.frame), &display) ==
              LITRYN_OK);
        CHECK(!display.draw_count && !display.cluster_count &&
              litryn_forward_target_count(&frame.edits) == (mode == 0 ? 2u : 0u));
        CHECK(display.line_count == (mode == 2 ? 4u : mode == 3 ? 1u : mode == 4 ? 0u : 2u));
        if (mode == 0)
        {
            litryn_evaluated_snapshot v;
            CHECK(litryn_evaluated_get(litryn_render_frame_semantics(frame.frame), &v) ==
                  LITRYN_OK);
            CHECK(v.paragraph_count == 2 && !v.text_length && v.call_count == 1);
            for (size_t i = 0; i < v.paragraph_count; ++i)
                CHECK(!litryn_text_paragraph_get(&v.records, i).item_count &&
                      !litryn_text_paragraph_get(&v.records, i).mapping_count);
            litryn_forward_limits limits = {10000, 200000, 2000000, 64000000, 100000, 1000000, 1};
            litryn_forward_targets candidate = frame.edits;
            CHECK(litryn_visual_targets_create(
                      test_allocator_make(&memory), litryn_render_frame_semantics(frame.frame),
                      f.source, f.syntax, f.authored, limits, (litryn_visual_admission){0},
                      &candidate) == LITRYN_ERROR_LIMIT &&
                  candidate.rows.sequence == frame.edits.rows.sequence);
            for (size_t bound = 2; bound <= 3; ++bound)
            {
                limits.blank_targets = bound;
                CHECK(litryn_visual_targets_create(
                          test_allocator_make(&memory), litryn_render_frame_semantics(frame.frame),
                          f.source, f.syntax, f.authored, limits, (litryn_visual_admission){0},
                          &candidate) == LITRYN_OK &&
                      litryn_forward_target_count(&candidate) == 2);
                litryn_forward_targets_destroy(&candidate);
            }
        }
        litryn_native_presentation_destroy(&frame);
        litryn_document_destroy(document.result);
        destroy(&f);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    return true;
}

/* Real-font differential: markers add only their normal block contribution. */
static bool blank_paint_translation(void)
{
    test_allocator_state fm = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    const litryn_live_native_policy policy = {.fonts = fonts,
                                              .hyphenation = TEST_HYPHENATION,
                                              .measure = LITRYN_LAYOUT_ONE_INCH,
                                              .page_extent = 10 * LITRYN_LAYOUT_ONE_INCH,
                                              .reuse_plans = false,
                                              .reuse = NULL};
    litryn_text_draw reference[2];
    litryn_layout_unit base_extent = 0;
    litryn_layout_unit increment = 0;
    for (size_t markers = 0; markers < 3; ++markers)
    {
        char source[512];
        snprintf(source, sizeof(source),
                 "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n"
                 "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                 "\n"
                 "\\x{A\n"
                 "\n"
                 "%s%sB}",
                 markers ? "\\blankline()\n\n" : "", markers == 2 ? "\\blankline()\n\n" : "");
        fixture f;
        CHECK(create(&f, source, (unsigned)markers));
        litryn_document_report document;
        CHECK(document_success(&f, &document));
        litryn_native_presentation frame = {0};
        litryn_native_report report;
        CHECK(litryn_native_presentation_create(
                  test_allocator_make(&memory), document.result, f.source, f.syntax, f.authored,
                  800 + markers, &policy,
                  (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000}, 16000000,
                  NULL, &frame, &report) == LITRYN_OK &&
              report.phase == LITRYN_NATIVE_READY);
        litryn_text_display_view d;
        CHECK(litryn_text_display_get(litryn_render_frame_display(frame.frame), &d) == LITRYN_OK);
        CHECK(d.draw_count == 2 && d.cluster_count == 2 && d.line_count == markers + 2 &&
              d.page_count == 1);
        if (!markers)
        {
            reference[0] = litryn_text_display_draw_at(&d, 0);
            reference[1] = litryn_text_display_draw_at(&d, 1);
            base_extent = litryn_text_display_page_at(&d, 0).block_extent;
        }
        else
        {
            const litryn_glyph_geometry_line blank = litryn_text_display_line_at(&d, 1);
            CHECK(!blank.cluster_count && !blank.glyph_count &&
                  blank.block_end > blank.block_start);
            const litryn_layout_unit gap = litryn_text_display_line_placed(&d, 1)->block_start -
                                           litryn_text_display_line_placed(&d, 0)->block_end;
            const litryn_layout_unit contribution = blank.block_end - blank.block_start + gap;
            CHECK(contribution > 0);
            if (markers == 1)
                increment = contribution;
            CHECK(contribution == increment &&
                  litryn_text_display_page_at(&d, 0).block_extent ==
                      base_extent + (litryn_layout_unit)markers * increment);
            for (size_t i = 0; i < 2; ++i)
            {
                const litryn_glyph_geometry_glyph *a = &reference[i].geometry;
                const litryn_text_draw b_record = litryn_text_display_draw_at(&d, i);
                const litryn_glyph_geometry_glyph *b = &b_record.geometry;
                CHECK(a->glyph == b->glyph && a->face.value == b->face.value &&
                      a->inline_origin == b->inline_origin &&
                      a->inline_advance == b->inline_advance &&
                      a->horizontal_scale_numerator == b->horizontal_scale_numerator &&
                      a->horizontal_scale_denominator == b->horizontal_scale_denominator &&
                      b->block_origin ==
                          a->block_origin + (i ? (litryn_layout_unit)markers * increment : 0));
            }
        }
        litryn_native_presentation_destroy(&frame);
        litryn_document_destroy(document.result);
        destroy(&f);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    return true;
}

#include "test_native_move_oracle.h"

static bool blank_history(void)
{
    static const char setup[] = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                                "\n"
                                "\\x{";
    const char *bodies[] = {"A\n\n\\blankline()\n\nB", "\\blankline()",
                            "\\blankline()\n\n\\blankline()"};
    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    litryn_live_native_policy native = {
        .fonts = fonts, .hyphenation = TEST_HYPHENATION, .reuse_plans = false, .reuse = NULL};
    for (unsigned variant = 0; variant < 4; ++variant)
        for (unsigned ending = 0; ending < 3; ++ending)
        {
            test_allocator_state memory = {0};
            litryn_live_policy policy = litryn_live_default_policy();
            policy.native = &native;
            policy.editable = true;
            policy.line_ending = (litryn_authored_edit_line_ending)ending;
            policy.document.baseline.font_family = "Tinos";
            policy.document.baseline.font_family_length = 5;
            char text[1024];
            char source[1280];
            const bool direct = variant == 3;
            if (direct)
                snprintf(text, sizeof(text), "%s", bodies[0]);
            else
                snprintf(text, sizeof(text), "%s%s}", setup, bodies[variant]);
            CHECK(story_source(source, sizeof(source), text, NULL));
            litryn_live_session *session = NULL;
            CHECK(litryn_live_create(test_allocator_make(&memory), 97, &policy, source,
                                     strlen(source), &session) == LITRYN_OK);
            if (!direct)
                CHECK(litryn_live_trust(session) == LITRYN_OK); /* Its calls run (LANGUAGE §9). */
            for (unsigned step = 0; step < 3; ++step)
            {
                litryn_live_report report;
                CHECK(litryn_live_prepare_story(session, 97, step + 1, step + 1, "s", &report) ==
                      LITRYN_OK);
                if (report.phase != LITRYN_LIVE_READY)
                    fprintf(stderr,
                            "blank phase=%d status=%d layout=%zu variant=%u ending=%u step=%u\n",
                            report.phase, report.status, report.layout_phase, variant, ending,
                            step);
                CHECK(report.phase == LITRYN_LIVE_READY);
                litryn_live_snapshot snap;
                CHECK(litryn_live_snapshot_get(session, true, &snap) == LITRYN_OK);
                CHECK(litryn_live_adopt(session, 97, step + 1, step + 1, snap.publication) ==
                      LITRYN_OK);
                litryn_evaluated_snapshot view;
                CHECK(litryn_evaluated_get(snap.view, &view) == LITRYN_OK);
                size_t empty = 0;
                for (size_t i = 0; i < view.paragraph_count; ++i)
                    if (litryn_text_paragraph_of(&view.records, i)->kind ==
                        LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY)
                    {
                        const litryn_text_paragraph p_at =
                            litryn_text_paragraph_get(&view.records, i);
                        const litryn_text_paragraph *p = &p_at;
                        CHECK(!p->logical_length && !p->item_count && !p->mapping_count &&
                              p->marker_origin.length);
                        ++empty;
                    }
                CHECK(empty == (variant == 2 ? 2u : 1u) + (step ? 1u : 0u) - (step == 2 ? 1u : 0u));
                litryn_native_edit_view d;
                CHECK(litryn_native_edit_get(snap.interaction, &d) == LITRYN_OK);
                litryn_native_edit_cell *flat = test_cells_copy(snap.interaction, d.count);
                CHECK(flat || !d.count);
                size_t chosen = SIZE_MAX;
                size_t blanks = 0;
                for (size_t i = 0; i < d.count; ++i)
                {
                    const litryn_native_edit_cell c = test_cell(snap.interaction, i);
                    if (c.kind != LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH)
                        continue;
                    ++blanks;
                    if (chosen == SIZE_MAX)
                        chosen = 2 * i;
                    /* Page coordinates: a default flow's body starts at its 1in
                     * margin and spans its A4 measure, 796/127in. */
                    const litryn_layout_unit margin = LITRYN_LAYOUT_ONE_INCH;
                    litryn_layout_unit measure = 0;
                    CHECK(litryn_layout_from_length(
                              (litryn_quantity_length){.absolute = {796, 127, false},
                                                       .em = {0, 1, false}},
                              &measure) == LITRYN_OK);
                    CHECK(c.cluster == SIZE_MAX && !c.length && c.left == margin &&
                          c.right == margin + measure && c.bottom > c.top);
                    litryn_native_edit_stop stop;
                    CHECK(litryn_native_edit_stop_get(snap.interaction, d.identity, 2 * i + 1,
                                                      &stop) == LITRYN_ERROR_INVALID_ARGUMENT);
                    for (unsigned x = 0; x < 3; ++x)
                    {
                        litryn_native_edit_hit hit;
                        CHECK(litryn_native_edit_frame_point(
                                  snap.interaction, d.identity, c.target, SIZE_MAX, c.page,
                                  c.left + x * ((c.right - c.left) / 3),
                                  c.top + (c.bottom - c.top) / 2, &hit) == LITRYN_OK &&
                              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.id == 2 * i &&
                              hit.stop.x == margin);
                        CHECK(litryn_native_edit_adjacent(snap.interaction, d.identity, 2 * i,
                                                          x != 0, &hit) == LITRYN_OK &&
                              hit.outcome == LITRYN_NATIVE_EDIT_NONE);
                    }
                    for (unsigned direction = 0; direction < 4; ++direction)
                    {
                        litryn_native_edit_hit hit;
                        litryn_native_edit_hit expected =
                            blank_oracle(flat, d.count, 2 * i, direction, 0);
                        CHECK(litryn_native_edit_move(snap.interaction, d.identity, 2 * i,
                                                      (litryn_native_edit_direction)direction, 0,
                                                      &hit) == LITRYN_OK &&
                              hit.outcome == expected.outcome && hit.stop.id == expected.stop.id);
                    }
                    CHECK(test_highlight_is(snap.interaction, d.identity, 2 * i, 2 * i, NULL, 0));
                }
                free(flat);
                CHECK(blanks == empty && chosen != SIZE_MAX);
                litryn_live_edit_target target = {97,
                                                  step + 1,
                                                  step + 1,
                                                  snap.attempt,
                                                  snap.publication,
                                                  view.identity.evaluation,
                                                  d.identity.resources,
                                                  test_cell(snap.interaction, chosen / 2).target,
                                                  chosen,
                                                  chosen};
                litryn_live_update update;
                const litryn_live_edit_action action = step == 0 ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                                       : step == 1
                                                           ? LITRYN_LIVE_EDIT_REPLACE_RANGE
                                                           : LITRYN_LIVE_EDIT_DELETE_BACKWARD;
                CHECK(litryn_live_edit(session, target, action, step == 1 ? "Hello * world" : NULL,
                                       step == 1 ? 13 : 0, &update) == LITRYN_OK &&
                      update.committed && update.revision == step + 2);
            }
            litryn_live_destroy(session);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    return true;
}

/* Typing inside the innermost of 61 nested inline commands, the parser's deepest admitted
 * nesting, prepares, edits and prepares again in the stack a test has (docs/VALIDATION.md
 * "Stack"): the caret before `x` inserts `y` into the innermost body. */
static bool deep_edit(void)
{
    enum
    {
        LEVELS = 61
    };

    char text[1024];
    size_t at = (size_t)snprintf(text, sizeof(text), "Start ");
    for (unsigned k = 0; k < LEVELS; ++k)
        at += (size_t)snprintf(text + at, sizeof(text) - at, "\\emph{a ");
    at += (size_t)snprintf(text + at, sizeof(text) - at, "x");
    for (unsigned k = 0; k < LEVELS; ++k)
        at += (size_t)snprintf(text + at, sizeof(text) - at, "}");
    snprintf(text + at, sizeof(text) - at, " end.");
    char source[1280];
    CHECK(story_source(source, sizeof(source), text, NULL));
    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    litryn_live_native_policy native = {
        .fonts = fonts, .hyphenation = TEST_HYPHENATION, .reuse_plans = true, .reuse = NULL};
    test_allocator_state memory = {0};
    litryn_live_policy policy = litryn_live_default_policy();
    policy.native = &native;
    policy.editable = true;
    policy.document.baseline.font_family = "Tinos";
    policy.document.baseline.font_family_length = 5;
    litryn_live_session *session = NULL;
    CHECK(litryn_live_create(test_allocator_make(&memory), 97, &policy, source, strlen(source),
                             &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_live_prepare_story(session, 97, 1, 1, "s", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snap;
    CHECK(litryn_live_snapshot_get(session, true, &snap) == LITRYN_OK);
    CHECK(litryn_live_adopt(session, 97, 1, 1, snap.publication) == LITRYN_OK);
    litryn_evaluated_snapshot view;
    CHECK(litryn_evaluated_get(snap.view, &view) == LITRYN_OK);
    litryn_native_edit_view d;
    CHECK(litryn_native_edit_get(snap.interaction, &d) == LITRYN_OK);
    /* `x` is the cell after "Start " and LEVELS times "a ". */
    const size_t x = 6 + 2 * LEVELS;
    CHECK(d.count > x);
    const litryn_native_edit_cell cell = test_cell(snap.interaction, x);
    CHECK(cell.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER);
    litryn_live_edit_target target = {97,
                                      1,
                                      1,
                                      snap.attempt,
                                      snap.publication,
                                      view.identity.evaluation,
                                      d.identity.resources,
                                      cell.target,
                                      2 * x,
                                      2 * x};
    litryn_live_update update;
    CHECK(litryn_live_edit(session, target, LITRYN_LIVE_EDIT_REPLACE_RANGE, "y", 1, &update) ==
              LITRYN_OK &&
          update.committed && update.revision == 2);
    const size_t length = litryn_source_length(litryn_live_source(session));
    CHECK(length == strlen(source) + 1);
    char *edited = calloc(length + 1, 1);
    CHECK(edited);
    CHECK(litryn_source_copy(litryn_live_source(session), 2, 0, length, edited) == LITRYN_OK);
    CHECK(strstr(edited, "\\emph{a yx}"));
    free(edited);
    CHECK(litryn_live_prepare_story(session, 97, 2, 2, "s", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_destroy(session);
    CHECK(!memory.live_count && !memory.metadata_error);
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    return true;
}

static bool forwarded_pages(bool several_lines)
{
    const char *source =
        "\xef\xbb\xbf\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style:basic)"
        "\r\n"
        "\\command(x, takes: blocks){ return doc.strong({body=doc.forward(body)}) }\n"
        "\r\n"
        "\r\n"
        "Before.\r\n"
        "\r\n"
        "\\x{First paragraph contains several words for native wrapping.\r\n"
        "\r\n"
        "Second paragraph contains several more words for native wrapping.}\r\n"
        "\r\n"
        "After.";
    const char *expected[] = {
        "Before.", "First paragraph contains several words for native wrapping.",
        "Second paragraph contains several more words for native wrapping.", "After."};
    test_allocator_state fm = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    litryn_live_native_policy policy = {.fonts = fonts,
                                        .hyphenation = TEST_HYPHENATION,
                                        .measure = LITRYN_LAYOUT_ONE_INCH,
                                        .page_extent =
                                            LITRYN_LAYOUT_ONE_INCH / (several_lines ? 2 : 4),
                                        .reuse_plans = false,
                                        .reuse = NULL};
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document) && document_text(document.result, expected, 4));
    litryn_native_presentation frame = {0};
    litryn_native_report report;
    CHECK(litryn_native_presentation_create(
              test_allocator_make(&memory), document.result, f.source, f.syntax, f.authored, 73,
              &policy, (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000},
              16000000, NULL, &frame, &report) == LITRYN_OK &&
          report.phase == LITRYN_NATIVE_READY);
    litryn_document_destroy(document.result);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(frame.source->length == strlen(source) &&
          !memcmp(frame.source->bytes, source, strlen(source)) &&
          litryn_forward_target_count(&frame.edits) == 2);
    litryn_evaluated_snapshot semantic;
    CHECK(litryn_evaluated_get(litryn_render_frame_semantics(frame.frame), &semantic) ==
              LITRYN_OK &&
          semantic.paragraph_count == 4 && semantic.call_count == 1 &&
          semantic.component_count == 1 && semantic.forward_count == 1 &&
          !litryn_content_forward_at(semantic.records.chunks, &(litryn_content_cursor){0}, 0)
               .repeated);
    litryn_inspection_view d;
    litryn_inspection_work work;
    CHECK(litryn_native_inspection_get(frame.inspection, &d, &work) == LITRYN_OK && d.pages > 2);
    CHECK(edit_region_checks(frame.inspection, d.region_count));
    size_t first[2] = {SIZE_MAX, SIZE_MAX};
    size_t last[2] = {0, 0};
    size_t checked = 0;
    for (size_t i = 0; i < d.region_count; ++i)
    {
        const litryn_inspection_region r = test_region(frame.inspection, i);
        if (r.kind != LITRYN_INSPECTION_CELL || r.edit_state != LITRYN_INSPECTION_EDIT_TARGET)
            continue;
        size_t scratch[16];
        size_t out[16];
        litryn_inspection_hit hit;
        CHECK(litryn_native_inspection_hit(
                  frame.inspection, d.identity, r.page, r.left + (r.right - r.left) / 2,
                  r.top + (r.bottom - r.top) / 2, (litryn_inspection_scratch){scratch, 16}, out, 16,
                  &hit) == LITRYN_OK &&
              !hit.ordinary && hit.count == 1 && hit.edit_state == LITRYN_INSPECTION_EDIT_TARGET &&
              hit.edit_target == r.edit_target && hit.edit_target < 2 && out[0] == 0);
        if (first[hit.edit_target] == SIZE_MAX)
            first[hit.edit_target] = r.page;
        last[hit.edit_target] = r.page;
        ++checked;
    }
    CHECK(checked > 20 && first[0] != SIZE_MAX && first[1] != SIZE_MAX && last[0] > first[0] &&
          last[1] > first[1] && first[1] > first[0]);
    litryn_native_edit_view edit;
    CHECK(litryn_native_edit_get(frame.interaction.geometry, &edit) == LITRYN_OK);
    CHECK(packet_number_checks(frame.inspection, &d, frame.interaction.geometry, &edit,
                               several_lines));
    for (size_t i = 0; i < edit.count * 2; ++i)
    {
        if (test_cell(frame.interaction.geometry, i / 2).suppressed)
            continue;
        litryn_native_edit_stop stop;
        CHECK(litryn_native_edit_stop_get(frame.interaction.geometry, edit.identity, i, &stop) ==
              LITRYN_OK);
        const litryn_forward_target held =
            litryn_forward_target_at(&frame.edits, NULL, stop.target);
        const litryn_forward_target *target = &held;
        size_t expected_source = (size_t)(strstr(source, expected[stop.target + 1]) - source) +
                                 stop.logical - target->logical_start;
        const litryn_native_edit_source private_stop = test_stop_source(&frame.interaction, i);
        CHECK(private_stop.position == expected_source &&
              private_stop.affinity == (stop.after ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                   : LITRYN_AUTHORED_EDIT_BEFORE_NEXT));
        const litryn_native_edit_cell cell = test_cell(frame.interaction.geometry, i / 2);
        bool hangs;
        CHECK(litryn_native_edit_hanging(frame.interaction.geometry, i / 2, &hangs) == LITRYN_OK);
        if (hangs)
        {
            continue; /* No width to point at. */
        }
        litryn_native_edit_hit caret;
        CHECK(litryn_native_edit_frame_point(
                  frame.interaction.geometry, edit.identity, stop.target, SIZE_MAX, stop.page,
                  cell.left + (cell.right - cell.left) / 4, cell.top + (cell.bottom - cell.top) / 2,
                  &caret) == LITRYN_OK &&
              caret.outcome == LITRYN_NATIVE_EDIT_CARET && caret.stop.id == i / 2 * 2);
    }

    printf("forwarded native pages=%zu regions=%zu checked cells=%zu targets=2; exact BOM/CRLF "
           "retained\n",
           d.pages, d.region_count, checked);
    litryn_native_presentation_destroy(&frame);
    CHECK(!memory.live_count && !memory.metadata_error && !fm.live_count && !fm.metadata_error);
    return true;
}

static bool relocation_permission(void)
{
    test_allocator_state fm = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    litryn_live_native_policy policy = {.fonts = fonts,
                                        .hyphenation = TEST_HYPHENATION,
                                        .measure = LITRYN_LAYOUT_ONE_INCH * 3,
                                        .page_extent = LITRYN_LAYOUT_ONE_INCH,
                                        .reuse_plans = false,
                                        .reuse = NULL};
    const char *returns[] = {"doc.forward(body)", "body",
                             "doc.content({doc.forward(body),doc.forward(body)})"};
    for (size_t k = 0; k < 3; ++k)
    {
        char bytes[512];
        int n = snprintf(bytes, sizeof(bytes),
                         "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n"
                         "\\command(x, takes: inline){ return %s }\n"
                         "\n"
                         "\\x{AB}",
                         returns[k]);
        CHECK(n > 0 && (size_t)n < sizeof(bytes));
        fixture f;
        CHECK(create(&f, bytes, 0));
        litryn_document_report document;
        CHECK(document_success(&f, &document));
        /* Exact endpoint evidence is insufficient without a unique current lens. */
        litryn_authored_edit_post_selection post = {
            .source_id = source_id,
            .revision = 1,
            .start = (size_t)n - 1,
            .start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
            .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
            .kind = LITRYN_AUTHORED_EDIT_POST_TEXT};
        litryn_native_presentation frame = {0};
        litryn_native_report report;
        CHECK(litryn_native_presentation_create(
                  test_allocator_make(&memory), document.result, f.source, f.syntax, f.authored,
                  k + 1, &policy,
                  (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000}, 16000000,
                  &post, &frame, &report) == LITRYN_OK &&
              report.phase == LITRYN_NATIVE_READY);
        litryn_document_destroy(document.result);
        destroy(&f);
        const char *expected = k == 0 ? "\"relocation\":[0," : "\"relocation\":null";
        bool matched = false;
        for (size_t i = 0; i + strlen(expected) <= frame.html.length; ++i)
            if (!memcmp((const unsigned char *)frame.html.data + i, expected, strlen(expected)))
                matched = true;
        CHECK(matched);
        if (k == 0)
            printf("native edit capture visits=%zu retained query/private bytes=%zu source-caret "
                   "bytes=%zu\n",
                   frame.interaction.visits, frame.interaction.storage_bytes,
                   frame.interaction.stop_count * sizeof(litryn_native_edit_source));
        litryn_native_presentation_destroy(&frame);
    }
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fm.live_count && !fm.metadata_error);
    return true;
}

static bool native_edit_retry(litryn_live_edit_action action,
                              litryn_authored_edit_line_ending ending, unsigned blank)
{
    test_allocator_state fm = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fm, &fonts, 0));
    litryn_live_native_policy native = {
        .fonts = fonts, .hyphenation = TEST_HYPHENATION, .reuse_plans = false, .reuse = NULL};
    litryn_live_policy policy = litryn_live_default_policy();
    policy.native = &native;
    policy.editable = true;
    policy.line_ending = ending;
    policy.document.baseline.font_family = "Tinos";
    policy.document.baseline.font_family_length = 5;
    const char *source = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                         "\n"
                         "\\x{Old}";
    const char *expected = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                           "\n"
                           "\\x{New *}";
    const char *visible = "New *";
    size_t relocated_target = 0;
    if (action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK)
    {
        expected = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                   "\n"
                   "\\x{O\n"
                   "\n"
                   "ld}";
        if (ending == LITRYN_AUTHORED_EDIT_LINE_CRLF)
            expected = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                       "\n"
                       "\\x{O\r\n"
                       "\r\n"
                       "ld}";
        if (ending == LITRYN_AUTHORED_EDIT_LINE_CR)
            expected = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                       "\n"
                       "\\x{O\r\rld}";
        visible = "Old";
        relocated_target = 1;
    }
    else if (action != LITRYN_LIVE_EDIT_REPLACE_RANGE)
    {
        source = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                 "\n"
                 "\\x{\\strong{A  }\n"
                 "\n"
                 "\\emph{  B}}";
        expected = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                   "\n"
                   "\\x{\\strong{A  }\\emph{B}}";
        visible = "A B";
    }
    if (blank)
    {
        source = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                 "\n"
                 "\\x{A\n"
                 "\n"
                 "\\blankline()\n"
                 "\n"
                 "B}";
        visible = "AB";
        if (blank == 1)
        {
            expected = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                       "\n"
                       "\\x{A\n"
                       "\n"
                       "\\blankline()\n"
                       "\n"
                       "\\blankline\n"
                       "\n"
                       "B}";
            relocated_target = 2;
        }
        else if (blank == 2)
        {
            expected = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                       "\n"
                       "\\x{A\n"
                       "\n"
                       "New *\n"
                       "\n"
                       "B}";
            visible = "ANew *B";
            relocated_target = 1;
        }
        else
        {
            expected = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                       "\n"
                       "\\x{A\n"
                       "\n"
                       "B}";
            relocated_target = action == LITRYN_LIVE_EDIT_DELETE_FORWARD && blank == 3 ? 1 : 0;
        }
    }
    if (blank >= 5)
    {
        source =
            "\\command(x, takes: inline){ return doc.content({doc.text('P'),doc.forward(body)}) }\n"
            "\n"
            "\\x{}";
        if (blank == 5)
        {
            expected = "\\command(x, takes: inline){ return "
                       "doc.content({doc.text('P'),doc.forward(body)}) }\n"
                       "\n"
                       "\\x{New *}";
            visible = "PNew *";
        }
        if (blank == 6)
        {
            expected = "\\command(x, takes: inline){ return "
                       "doc.content({doc.text('P'),doc.forward(body)}) }\n"
                       "\n"
                       "\\x{\\newline}";
            visible = "P\n";
        }
        if (blank == 7)
        {
            expected = source;
            source = "\\command(x, takes: inline){ return "
                     "doc.content({doc.text('P'),doc.forward(body)}) }\n"
                     "\n"
                     "\\x{\\blankline()}";
            visible = "P";
        }
        relocated_target = 0;
    }
    /* Selected-break recovery profiles: interior, empty right, both empty. */
    if (blank >= 8)
    {
        source = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                 "\n"
                 "\\x{Old}";
        expected = blank == 8   ? "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                                  "\n"
                                  "\\x{O\n"
                                  "\n"
                                  "d}"
                   : blank == 9 ? "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                                  "\n"
                                  "\\x{O\n"
                                  "\n"
                                  "\\blankline}"
                                : "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                                  "\n"
                                  "\\x{\\blankline\n"
                                  "\n"
                                  "\\blankline}";
        visible = blank == 8 ? "Od" : blank == 9 ? "O" : "";
        relocated_target = 1;
    }
    if (blank >= 11)
    {
        source = "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                 "\n"
                 "\\x{Abc\n"
                 "\n"
                 "\\blankline()\n"
                 "\n"
                 "deF}";
        expected = blank == 11   ? "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                                   "\n"
                                   "\\x{AXF}"
                   : blank == 12 ? "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                                   "\n"
                                   "\\x{AF}"
                   : blank == 13 ? "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                                   "\n"
                                   "\\x{A\n"
                                   "\n"
                                   "F}"
                   : blank == 14 ? "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                                   "\n"
                                   "\\x{\\blankline}"
                                 : "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                                   "\n"
                                   "\\x{\\blankline\n"
                                   "\n"
                                   "\\blankline}";
        visible = blank == 11 ? "AXF" : blank < 14 ? "AF" : "";
        relocated_target = blank == 13 || blank == 15 ? 1 : 0;
    }
    char story_before[512];
    char story_after[512];
    CHECK(story_source(story_before, sizeof(story_before), source, STORY_FLOW_BODY("3in", "1in")));
    CHECK(story_source(story_after, sizeof(story_after), expected, STORY_FLOW_BODY("3in", "1in")));
    source = story_before;
    expected = story_after;
    size_t sites = 0;
    size_t precommit = 0;
    size_t committed = 0;
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state m = {0};
        litryn_live_session *session = NULL;
        CHECK(litryn_live_create(test_allocator_make(&m), 91, &policy, source, strlen(source),
                                 &session) == LITRYN_OK);
        CHECK(litryn_live_trust(session) == LITRYN_OK); /* Its calls run (LANGUAGE §9). */
        litryn_live_report report;
        CHECK(litryn_live_prepare_story(session, 91, 1, 1, "s", &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot old;
        litryn_live_snapshot next;
        CHECK(litryn_live_snapshot_get(session, true, &old) == LITRYN_OK);
        CHECK(litryn_live_adopt(session, 91, 1, 1, old.publication) == LITRYN_OK);
        litryn_evaluated_snapshot view;
        CHECK(litryn_evaluated_get(old.view, &view) == LITRYN_OK);
        litryn_live_edit_target target = {
            91,
            1,
            1,
            old.attempt,
            old.publication,
            view.identity.evaluation,
            litryn_font_resources_namespace(litryn_font_opentype_resources(fonts)),
            0,
            0,
            0};
        if (blank >= 8)
        {
            litryn_native_edit_view d;
            CHECK(litryn_native_edit_get(old.interaction, &d) == LITRYN_OK);
            target.anchor = target.focus = SIZE_MAX;
            for (size_t i = 0; i < d.count * 2; ++i)
            {
                litryn_native_edit_stop stop;
                if (litryn_native_edit_stop_get(old.interaction, d.identity, i, &stop) != LITRYN_OK)
                    continue;
                if (stop.logical == (blank == 10 || blank >= 14 ? 0u : 1u) && !stop.after)
                    target.anchor = i;
                if (stop.logical == (blank >= 14   ? 6u
                                     : blank >= 11 ? 5u
                                     : blank == 8  ? 2u
                                                   : 3u) &&
                    stop.after)
                    target.focus = i;
            }
            CHECK(target.anchor != SIZE_MAX && target.focus != SIZE_MAX);
        }
        else if (blank)
        {
            litryn_native_edit_view d;
            CHECK(litryn_native_edit_get(old.interaction, &d) == LITRYN_OK);
            target.anchor = SIZE_MAX;
            for (size_t i = 0; i < d.count; ++i)
            {
                if (((blank < 4 || blank == 7) &&
                     test_cell(old.interaction, i).kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH) ||
                    ((blank == 5 || blank == 6) &&
                     test_cell(old.interaction, i).kind == LITRYN_NATIVE_EDIT_VACANT_GAP) ||
                    (blank == 4 && test_cell(old.interaction, i).target == 0))
                {
                    target.target = test_cell(old.interaction, i).target;
                    target.anchor = target.focus = 2 * i + (blank == 4 ? 1u : 0u);
                    break;
                }
            }
            CHECK(target.anchor != SIZE_MAX);
        }
        else if (action != LITRYN_LIVE_EDIT_REPLACE_RANGE)
        {
            litryn_native_edit_view d;
            CHECK(litryn_native_edit_get(old.interaction, &d) == LITRYN_OK);
            const bool backward = action == LITRYN_LIVE_EDIT_DELETE_BACKWARD;
            target.target = backward ? 1 : 0;
            target.anchor = SIZE_MAX;
            for (size_t i = 0; i < d.count * 2; ++i)
            {
                if (test_cell(old.interaction, i / 2).suppressed)
                    continue;
                litryn_native_edit_stop stop;
                CHECK(litryn_native_edit_stop_get(old.interaction, d.identity, i, &stop) ==
                      LITRYN_OK);
                if (stop.target == target.target && stop.logical == 1 && stop.after != backward)
                {
                    target.anchor = target.focus = i;
                    break;
                }
            }
            CHECK(target.anchor != SIZE_MAX);
        }
        litryn_live_update update = {.revision = 999};
        /* Even a length that could contain a paragraph separator needs actual bytes.
         * Refusal leaves this same publication and selection ready for the edit. */
        if (!fail && action == LITRYN_LIVE_EDIT_REPLACE_RANGE && !blank)
        {
            CHECK(whole_edit(session, target, NULL, 3, &update) == LITRYN_ERROR_INVALID_ARGUMENT &&
                  update.revision == 999 && litryn_live_get(session).revision == 1);
        }
        size_t before = m.attempts;
        m.fail_on_attempt = fail ? before + fail : 0;
        litryn_result status = (action == LITRYN_LIVE_EDIT_REPLACE_RANGE && !blank
                                    ? whole_edit(session, target, "New *", 5, &update)
                                    : litryn_live_edit(session, target, action,
                                                       blank == 11                  ? "X"
                                                       : (blank == 2 || blank == 5) ? "New *"
                                                                                    : NULL,
                                                       blank == 11                  ? 1
                                                       : (blank == 2 || blank == 5) ? 5
                                                                                    : 0,
                                                       &update));
        if (!fail)
            sites = m.attempts - before;
        m.fail_on_attempt = 0;
        if (status != LITRYN_OK)
        {
            ++precommit;
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && update.revision == 999 &&
                  litryn_live_get(session).revision == 1);
            CHECK((action == LITRYN_LIVE_EDIT_REPLACE_RANGE && !blank
                       ? whole_edit(session, target, "New *", 5, &update)
                       : litryn_live_edit(session, target, action,
                                          blank == 11                  ? "X"
                                          : (blank == 2 || blank == 5) ? "New *"
                                                                       : NULL,
                                          blank == 11                  ? 1
                                          : (blank == 2 || blank == 5) ? 5
                                                                       : 0,
                                          &update)) == LITRYN_OK);
        }
        else if (fail)
            ++committed;
        CHECK(update.committed && update.revision == 2 && old.source_length == strlen(source) &&
              !memcmp(old.source, source, strlen(source)));
        char bytes[512];
        CHECK(litryn_source_length(litryn_live_source(session)) == strlen(expected) &&
              litryn_source_copy(litryn_live_source(session), 2, 0, strlen(expected), bytes) ==
                  LITRYN_OK &&
              !memcmp(bytes, expected, strlen(expected)));
        /* A committed edit survives a derived allocation failure; retry retains
         * exact post-caret evidence without committing again. */
        m.fail_on_attempt = m.attempts + 1;
        CHECK(litryn_live_prepare_story(session, 91, 2, 2, "s", &report) == LITRYN_OK &&
              report.phase != LITRYN_LIVE_READY && report.status == LITRYN_ERROR_OUT_OF_MEMORY &&
              litryn_live_get(session).revision == 2);
        m.fail_on_attempt = 0;
        CHECK(litryn_live_prepare_story(session, 91, 2, 2, "s", &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.document.work.callbacks == 1);
        CHECK(litryn_live_snapshot_get(session, true, &next) == LITRYN_OK &&
              litryn_evaluated_get(next.view, &view) == LITRYN_OK &&
              view.text_length == strlen(visible) &&
              text_reads(&view.records, 0, visible, view.text_length));
        char relocation[64];
        snprintf(relocation, sizeof(relocation), "\"relocation\":[%zu,", relocated_target);
        bool relocated = false;
        for (size_t i = 0; i + strlen(relocation) <= next.html_length; ++i)
        {
            if (!memcmp(next.html + i, relocation, strlen(relocation)))
                relocated = true;
        }
        CHECK(relocated); /* new packet/paint's candidate metadata, not old stop IDs */
        CHECK(litryn_live_get(session).revision == 2);
        litryn_live_destroy(session);
        CHECK(!m.live_count && !m.metadata_error);
    }
    printf("forward mutation action=%u blank=%u allocation sites=%zu precommit=%zu committed "
           "recovery=%zu\n",
           (unsigned)action, blank, sites, precommit, committed);
    litryn_font_opentype_destroy(fonts);
    CHECK(!fm.live_count && !fm.metadata_error);
    return true;
}

static bool native_live_retry(void)
{
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(open_fonts(&fonts_memory, &fonts, 0));
    litryn_live_native_policy native = {
        .fonts = fonts, .hyphenation = TEST_HYPHENATION, .reuse_plans = false, .reuse = NULL};
    litryn_live_policy policy = litryn_live_default_policy();
    policy.native = &native;
    policy.editable = true;
    policy.document.baseline.font_family = "Tinos";
    policy.document.baseline.font_family_length = 5;
    litryn_live_session *session = NULL;
    char first[256];
    CHECK(story_source(first, sizeof(first), "Old.", STORY_FLOW_BODY("3in", "1in")));
    const size_t first_length = strlen(first);
    CHECK(litryn_live_create(test_allocator_make(&memory), 73, &policy, first, first_length,
                             &session) == LITRYN_OK);
    CHECK(litryn_live_trust(session) == LITRYN_OK); /* Its calls run (LANGUAGE §9). */
    litryn_live_report report;
    CHECK(litryn_live_prepare_story(session, 73, 1, 1, "s", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot old;
    litryn_live_snapshot next;
    CHECK(litryn_live_snapshot_get(session, true, &old) == LITRYN_OK);
    CHECK(litryn_live_adopt(session, 73, 1, 1, old.publication) == LITRYN_OK);
    char source[512];
    CHECK(story_source(source, sizeof(source),
                       "\\command(x, takes: blocks){ return doc.forward(body) }\n"
                       "\n"
                       "A\\x{X}B",
                       STORY_FLOW_BODY("3in", "1in")));
    const size_t source_length = strlen(source);
    litryn_live_update update;
    const litryn_source_edit edit = {0, litryn_live_get(session).source_length, source,
                                     source_length};
    CHECK(litryn_live_apply(session, 73, 1, &edit, 1, &update) == LITRYN_OK && update.committed &&
          update.revision == 2);
    CHECK(litryn_live_trust(session) == LITRYN_OK); /* New Lua: granted again. */
    /* The first preparation makes the revision's text, which its source keeps for the later ones.
     */
    CHECK(litryn_live_prepare_story(session, 73, 2, 2, "s", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_discard(session);
    size_t before = memory.attempts;
    CHECK(litryn_live_prepare_story(session, 73, 2, 2, "s", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    const size_t sites = memory.attempts - before;
    litryn_live_discard(session);
    const size_t retained = memory.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        CHECK(litryn_live_prepare_story(session, 73, 2, 2, "s", &report) == LITRYN_OK &&
              report.phase != LITRYN_LIVE_READY && report.status == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memory.live_count == retained && !memory.metadata_error);
        CHECK(litryn_live_snapshot_get(session, true, &next) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_live_get(session).revision == 2 && old.source_length == first_length &&
              !memcmp(old.source, first, first_length));
        char actual[sizeof(source)];
        CHECK(litryn_source_copy(litryn_live_source(session), 2, 0, source_length, actual) ==
                  LITRYN_OK &&
              !memcmp(actual, source, source_length));
        memory.fail_on_attempt = 0;
        CHECK(litryn_live_prepare_story(session, 73, 2, 2, "s", &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.document.work.callbacks == 1 &&
              report.regions == 6);
        CHECK(litryn_live_snapshot_get(session, true, &next) == LITRYN_OK);
        litryn_evaluated_snapshot view;
        CHECK(litryn_evaluated_get(next.view, &view) == LITRYN_OK && view.text_length == 3 &&
              text_reads(&view.records, 0, "AXB", 3) && view.component_count == 1);
        CHECK(next.source_length == source_length && !memcmp(next.source, source, source_length) &&
              next.publication > old.publication);
        litryn_live_discard(session);
    }
    printf("native live preparation allocation sites=%zu: committed revision retained, exact "
           "retries, immutable last-good\n",
           sites);
    CHECK(litryn_live_prepare_story(session, 73, 2, 2, "s", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_live_snapshot_get(session, true, &next) == LITRYN_OK);
    CHECK(litryn_live_adopt(session, 73, 2, 2, next.publication) == LITRYN_OK);
    litryn_evaluated_snapshot view;
    CHECK(litryn_evaluated_get(next.view, &view) == LITRYN_OK);
    litryn_live_edit_target target = {
        73,
        2,
        2,
        next.attempt,
        next.publication,
        view.identity.evaluation,
        litryn_font_resources_namespace(litryn_font_opentype_resources(fonts)),
        1, /* The story's "A", forwarded "X" and "B" are targets 0..2. */
        0,
        0};
    const size_t before_edit = memory.attempts;
    CHECK(whole_edit(session, target, "X", 1, &update) == LITRYN_OK && !update.committed);
    const size_t edit_sites = memory.attempts - before_edit;
    for (size_t i = 1; i <= edit_sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        update = (litryn_live_update){.revision = 999};
        CHECK(whole_edit(session, target, "Y", 1, &update) == LITRYN_ERROR_OUT_OF_MEMORY &&
              update.revision == 999 && litryn_live_get(session).revision == 2);
        memory.fail_on_attempt = 0;
        CHECK(whole_edit(session, target, "X", 1, &update) == LITRYN_OK && !update.committed);
    }
    for (unsigned i = 0; i < 8; ++i)
    {
        litryn_live_edit_target bad = target;
        switch (i)
        {
            case 0:
                bad.epoch++;
                break;
            case 1:
                bad.generation++;
                break;
            case 2:
                bad.revision++;
                break;
            case 3:
                bad.attempt++;
                break;
            case 4:
                bad.publication++;
                break;
            case 5:
                bad.evaluation++;
                break;
            case 6:
                bad.resources++;
                break;
            default:
                bad.target = SIZE_MAX;
        }
        CHECK(whole_edit(session, bad, "Y", 1, &update) != LITRYN_OK &&
              litryn_live_get(session).revision == 2);
    }
    CHECK(whole_edit(session, target, "Changed *", 9, &update) == LITRYN_OK && update.committed &&
          update.revision == 3);
    CHECK(whole_edit(session, target, "Y", 1, &update) == LITRYN_ERROR_REVISION_MISMATCH);
    /* Deterministic postcommit allocation failure preserves the new source and
     * detached old source; explicit preparation retry never commits again. */
    memory.fail_on_attempt = memory.attempts + 1;
    CHECK(litryn_live_prepare_story(session, 73, 3, 3, "s", &report) == LITRYN_OK &&
          report.phase != LITRYN_LIVE_READY);
    CHECK(litryn_live_get(session).revision == 3 && next.source_length == source_length &&
          !memcmp(next.source, source, source_length));
    memory.fail_on_attempt = 0;
    CHECK(litryn_live_prepare_story(session, 73, 3, 3, "s", &report) == LITRYN_OK);
    CHECK(report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_live_snapshot_get(session, true, &next) == LITRYN_OK);
    CHECK(litryn_evaluated_get(next.view, &view) == LITRYN_OK && view.text_length == 11 &&
          text_reads(&view.records, 0, "AChanged *B", 11));
    CHECK(litryn_live_adopt(session, 73, 3, 3, next.publication) == LITRYN_OK);
    printf("forward edit planner allocation sites=%zu; revision 2->3, postcommit retry preserved "
           "source\n",
           edit_sites);
    litryn_live_destroy(session);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count &&
          !fonts_memory.metadata_error);
    return true;
}

#endif

#ifdef LITRYN_TEST_EDITOR
#include "test_blank_navigation_frame.h"
#include "test_forward_cross_range.h"
#include "test_forward_selected_break.h"
#include "test_native_gap_frame.h"
#include "test_native_word_capture.h"
#include "test_story_native.h"
#endif

#include "test_page_layout.h"

#include "composition_pipeline_checks.h"
#include "font_margin_checks.h"
#include "paragraph_plan_reuse_checks.h"
#if defined(LITRYN_TEST_EDITOR) && defined(LITRYN_TEXT_OPTIMIZER)
#include "flow_capacity_cases.h"
#include "flow_sizing_capture.h"
#include "native_scene_checks.h"
#endif

#ifdef LITRYN_TEST_EDITOR
/* The packet tests' paper: `width` by 1in, body inset 0.75in/0.25in/0.25in/0.5in. */
static litryn_page_box word_page_packet(litryn_i64 width)
{
    const litryn_i64 quarter = LITRYN_LAYOUT_ONE_INCH / 4;
    return (litryn_page_box){.paper_width = width * LITRYN_LAYOUT_ONE_INCH,
                             .paper_height = LITRYN_LAYOUT_ONE_INCH,
                             .body_left = 3 * quarter,
                             .body_top = quarter,
                             .body_right = width * LITRYN_LAYOUT_ONE_INCH - quarter,
                             .body_bottom = 2 * quarter,
                             .source_page = true};
}
#endif

#ifdef LITRYN_TEST_EDITOR
/* Native edit, range and blank-navigation retries: allocation-failure sweeps over
 * the live editor, run as their own test so they proceed alongside the rest. */
static bool native_edit_retries(void)
{
    return native_edit_retry(LITRYN_LIVE_EDIT_REPLACE_RANGE, LITRYN_AUTHORED_EDIT_LINE_LF, 11) &&
           native_edit_retry(LITRYN_LIVE_EDIT_REPLACE_RANGE, LITRYN_AUTHORED_EDIT_LINE_LF, 12) &&
           native_edit_retry(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 13) &&
           native_edit_retry(LITRYN_LIVE_EDIT_REPLACE_RANGE, LITRYN_AUTHORED_EDIT_LINE_LF, 14) &&
           native_edit_retry(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 15) &&
           native_live_retry() && selected_native_breaks() && cross_native_ranges(false) &&
           cross_native_ranges(true) &&
           native_edit_retry(LITRYN_LIVE_EDIT_REPLACE_RANGE, LITRYN_AUTHORED_EDIT_LINE_LF, 0) &&
           native_edit_retry(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 8) &&
           native_edit_retry(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 9) &&
           native_edit_retry(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 10) &&
           native_edit_retry(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 0) &&
           native_edit_retry(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_AUTHORED_EDIT_LINE_CRLF, 0) &&
           native_edit_retry(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_AUTHORED_EDIT_LINE_CR, 0) &&
           native_edit_retry(LITRYN_LIVE_EDIT_DELETE_BACKWARD, LITRYN_AUTHORED_EDIT_LINE_LF, 0) &&
           native_edit_retry(LITRYN_LIVE_EDIT_DELETE_FORWARD, LITRYN_AUTHORED_EDIT_LINE_LF, 0) &&
           native_edit_retry(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 1) &&
           native_edit_retry(LITRYN_LIVE_EDIT_REPLACE_RANGE, LITRYN_AUTHORED_EDIT_LINE_LF, 2) &&
           native_edit_retry(LITRYN_LIVE_EDIT_DELETE_BACKWARD, LITRYN_AUTHORED_EDIT_LINE_LF, 3) &&
           native_edit_retry(LITRYN_LIVE_EDIT_DELETE_FORWARD, LITRYN_AUTHORED_EDIT_LINE_LF, 3) &&
           native_edit_retry(LITRYN_LIVE_EDIT_DELETE_FORWARD, LITRYN_AUTHORED_EDIT_LINE_LF, 4) &&
           native_edit_retry(LITRYN_LIVE_EDIT_REPLACE_RANGE, LITRYN_AUTHORED_EDIT_LINE_LF, 5) &&
           native_edit_retry(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 6) &&
           native_edit_retry(LITRYN_LIVE_EDIT_DELETE_BACKWARD, LITRYN_AUTHORED_EDIT_LINE_LF, 7) &&
           native_edit_retry(LITRYN_LIVE_EDIT_DELETE_FORWARD, LITRYN_AUTHORED_EDIT_LINE_LF, 7) &&
           blank_authority() && blank_paint_translation() && blank_history() &&
           relocation_permission() && forward_geometry() && forwarded_pages(false) &&
           forwarded_pages(true);
}
#endif

int main(int argc, char **argv)
{
#ifdef LITRYN_TEST_EDITOR
    if (argc == 2 && !strcmp(argv[1], "--edit-retries"))
        return native_edit_retries() ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--deep-edit"))
        return deep_edit() ? 0 : 1;
#endif
#if defined(LITRYN_TEST_EDITOR) && defined(LITRYN_TEXT_OPTIMIZER)
    if (argc == 3 && !strcmp(argv[1], "--evaluate-flow-capacity"))
    {
        return flow_capacity_file(argv[2]) ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--sizing-capture"))
    {
        return sizing_capture_layout() ? 0 : 1;
    }
    if (argc == 3 && !strcmp(argv[1], "--scene-proof"))
    {
        return native_scene_checks(NULL, argv[2]) ? 0 : 1;
    }
    if (argc == 3 && !strcmp(argv[1], "--scene-html"))
    {
        return native_scene_checks(argv[2], NULL) ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--scene"))
    {
        return native_scene_checks(NULL, NULL) ? 0 : 1;
    }
#endif
#ifdef LITRYN_TEXT_OPTIMIZER
    if (argc == 2 && !strcmp(argv[1], "--frames"))
        return frame_composition_pipeline() && frame_box_insets() && frame_line_indents() &&
                       tab_stops_place_text() && tab_stops_mirror_right_to_left() &&
                       tab_leaders_fill_gaps() && soft_hyphens_break_words() &&
                       path_text_places() && path_text_aligns() && path_text_effects() &&
                       drop_caps_set_lines() && inline_objects_set_lines() && first_line_styles() &&
                       soft_hyphen_faces() && saturated_lines_fill() && saturated_lines_spread() &&
                       ragged_lines_fill() && paragraphs_drawn_in()
                   ? 0
                   : 1;
    if (argc == 2 && !strcmp(argv[1], "--plan-reuse"))
        return plan_reuse_pipeline() && plan_reuse_partner() && plan_reuse_branches() &&
                       plan_reuse_composition() && plan_reuse_amounts() && plan_reuse_settings() &&
                       staged_plan_ranges() && paragraph_starts() && staged_origin_claims() &&
                       plan_reuse_splice() && plan_reuse_flow() && plan_reuse_moved_lines(0) &&
                       plan_reuse_moved_lines(1) && plan_reuse_moved_lines(3) &&
                       plan_reuse_continuation_store() && plan_reuse_continued_stand_in()
                   ? 0
                   : 1;
#endif
#ifdef LITRYN_TEXT_LIANG
#ifdef LITRYN_TEXT_OPTIMIZER
    if (argc == 2 && !strcmp(argv[1], "--reconstruction-space"))
        return reconstruction_space_metrics(false) && reconstruction_space_metrics(true) ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--profiles"))
        return profiles_pipeline(false) ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--profiles-auto"))
        return profiles_pipeline(true) ? 0 : 1;
#endif
#ifdef LITRYN_TEST_EDITOR
    if (argc == 2 && !strcmp(argv[1], "--composition-publication"))
    {
        return composition_publication() ? 0 : 1;
    }
#endif
    if (argc == 2 && !strcmp(argv[1], "--hyphenation"))
    {
        return hyphenation_pipeline() ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--font-margins"))
    {
        return font_margins() ? 0 : 1;
    }
#endif
    if (argc == 2 && !strcmp(argv[1], "--composition"))
    {
        return composition_pipeline() ? 0 : 1;
    }
#ifdef LITRYN_TEST_EDITOR
    if (argc == 4 &&
        (!strcmp(argv[1], "--composition-packet") || !strcmp(argv[1], "--optimized-packet")))
    {
        return story_native_packet(argv[2], argv[3], !strcmp(argv[1], "--optimized-packet") ? 2 : 1,
                                   NULL)
                   ? 0
                   : 1;
    }
    if (argc == 4 &&
        (!strcmp(argv[1], "--profiles-packet") || !strcmp(argv[1], "--hyphenation-packet")))
        return story_native_packet(argv[2], argv[3],
                                   !strcmp(argv[1], "--hyphenation-packet") ? 4 : 3, NULL)
                   ? 0
                   : 1;
    if (argc == 5 && !strcmp(argv[1], "--wrapped-packet"))
        return story_native_packet(argv[2], argv[3], 0, argv[4]) ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "--root-packet"))
    {
#ifdef LITRYN_TEST_EDITOR
        return story_native_packet(argv[2], argv[3], 0, NULL) ? 0 : 1;
#else
        return 2;
#endif
    }
    if (argc == 4 && !strcmp(argv[1], "--page-packet"))
    {
        const litryn_page_box page = word_page_packet(2);
        return capture_word_frame_page(
                   "alpha beta, é אבג\n\n\\blankline()\n\n\\blankline()\n\nbeta!",
                   "doc.forward(body)", 1, 0, 0, true, argv[2], argv[3], &page)
                   ? 0
                   : 1;
    }
    if (argc == 4 && !strcmp(argv[1], "--page-gap-packet"))
    {
        const litryn_page_box page = word_page_packet(3);
        return capture_word_frame_page("", "doc.content({doc.text('prefix'),doc.forward(body)})", 1,
                                       0, 0, false, argv[2], argv[3], &page)
                   ? 0
                   : 1;
    }
    if (argc == 4 && !strcmp(argv[1], "--word-packet"))
        return capture_word_frame("alpha beta, fi é אבג\n\n\\blankline()\n\nbeta!",
                                  "doc.forward(body)", 1, 0, 0, false, argv[2], argv[3])
                   ? 0
                   : 1;
#else
    (void)argc;
    (void)argv;
#endif
    litryn_vector source;
    if (!read_fixture(LITRYN_TEST_ROOT "/examples/native-text-preview.litryn", &source))
        return 1;
    const unsigned char zero = 0;
    if (litryn_vector_append(&source, &zero, 1) != LITRYN_OK)
    {
        return 1;
    }
    bool ok = page_layout_frames() && decimal_format() && pdf_decimal_format() && empty_paint() &&
              outline_transform() && font_admission() && instance_cache_allocation() &&
              family_selection() && strike_paint() && underline_reads() &&
              main_example(source.data) && pipeline_retry(source.data) && work_growth() &&
              seams(1, false) && seams(2, false) && seams(1, true) && seams(2, true);
#ifdef LITRYN_TEST_EDITOR
    ok = ok && story_native_settings_placement() && story_native_deletion() &&
         story_native_authority() && story_capture_locality() && story_native_formatting() &&
         (native_named_selection(false) && native_named_selection(true) &&
          native_paragraph_reference()) &&
         capture_word_frames() && blank_navigation_frames() && vacant_frames() &&
         native_publication();
#endif
    litryn_vector_destroy(&source);
    if (!ok)
        return 1;
    puts("PASS native source/font/layout/outline/semantic lifetime and failure checks");
    return 0;
}
