#ifndef LITRYN_TEST_TEXT_DISPLAY_CHECKS_H
#define LITRYN_TEST_TEXT_DISPLAY_CHECKS_H
#include "text_display.h"
#include "text_display_internal.h"

static uint64_t display_suite = UINT64_C(14695981039346656037);

static void display_hash(litryn_u64 value)
{
    for (unsigned byte = 0; byte < 8; ++byte)
    {
        display_suite ^= value & 255;
        display_suite *= UINT64_C(1099511628211);
        value >>= 8;
    }
}

typedef struct display_sink_state
{
    const litryn_glyph_geometry_view *g;
    /* The glyphs replayed, in order, where the geometry is gone; NULL: the geometry's. */
    const litryn_glyph_geometry_glyph *expected;
    size_t pages, glyphs;
    bool fail;
} display_sink_state;

static litryn_result record_page(void *user, size_t page, const litryn_glyph_geometry_page *p,
                                 const litryn_page_box *box)
{
    display_sink_state *s = user;
    if (page != s->pages++ || box->paper_width <= 0 ||
        p->block_extent != s->g->pages[page].block_extent)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

static litryn_result record_glyph(void *user, const litryn_text_draw *d)
{
    display_sink_state *s = user;
    if (s->fail)
        return LITRYN_ERROR_LIMIT;
    const litryn_glyph_geometry_glyph g_at =
        s->expected ? s->expected[s->glyphs] : geometry_glyph(s->g, s->glyphs);
    const litryn_glyph_geometry_glyph *g = &g_at;
    ++s->glyphs;
    if (g->glyph != d->geometry.glyph || g->face.value != d->geometry.face.value ||
        g->inline_origin != d->geometry.inline_origin ||
        g->block_origin != d->geometry.block_origin ||
        g->horizontal_scale_numerator != d->geometry.horizontal_scale_numerator ||
        g->horizontal_scale_denominator != d->geometry.horizontal_scale_denominator)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    return LITRYN_OK;
}

/* A display's pages and draws in order, from its view: a display of another resource namespace
 * refuses, and the first failing record stops the walk with its status. */
static litryn_result replay(const litryn_text_display *display, litryn_u64 identity,
                            display_sink_state *state)
{
    litryn_text_display_view v;
    if (litryn_text_display_get(display, &v) != LITRYN_OK || identity != v.resource_namespace)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    for (size_t i = 0; i < v.page_count; ++i)
    {
        const litryn_glyph_geometry_page held = litryn_text_display_page_at(&v, i), *p = &held;
        litryn_result r = record_page(state, i, p, &v.page_boxes[i]);
        for (size_t j = 0; r == LITRYN_OK && j < p->glyph_count; ++j)
        {
            const litryn_text_draw draw =
                litryn_text_display_page_draw(litryn_text_display_records_at(&v, i), j);
            r = record_glyph(state, &draw);
        }
        if (r != LITRYN_OK)
            return r;
    }
    return LITRYN_OK;
}

static bool same_cluster(const litryn_text_display_cluster *a, const litryn_text_display_cluster *b)
{
    return a->geometry.page == b->geometry.page && a->geometry.line == b->geometry.line &&
           a->geometry.source_cluster == b->geometry.source_cluster &&
           a->geometry.visual_ordinal == b->geometry.visual_ordinal &&
           a->geometry.inline_start == b->geometry.inline_start &&
           a->geometry.shape_advance == b->geometry.shape_advance &&
           a->geometry.word_space_delta == b->geometry.word_space_delta &&
           a->geometry.tracking_delta == b->geometry.tracking_delta &&
           a->geometry.fixed_tracking == b->geometry.fixed_tracking &&
           a->geometry.desired_word_space == b->geometry.desired_word_space &&
           a->geometry.desired_letter_spacing == b->geometry.desired_letter_spacing &&
           a->geometry.math_glue_delta == b->geometry.math_glue_delta &&
           a->geometry.inline_end == b->geometry.inline_end &&
           a->geometry.first_glyph == b->geometry.first_glyph &&
           a->geometry.glyph_count == b->geometry.glyph_count &&
           a->geometry.suppressed == b->geometry.suppressed &&
           a->geometry.display_empty == b->geometry.display_empty &&
           a->logical_start == b->logical_start && a->logical_length == b->logical_length &&
           a->text_start == b->text_start && a->text_length == b->text_length &&
           a->first_mapping == b->first_mapping && a->mapping_count == b->mapping_count &&
           a->level == b->level && a->direction == b->direction;
}

static bool same_draw(const litryn_text_draw *a, const litryn_text_draw *b)
{
    return a->geometry.page == b->geometry.page && a->geometry.line == b->geometry.line &&
           a->geometry.source_glyph == b->geometry.source_glyph &&
           a->geometry.source_cluster == b->geometry.source_cluster &&
           a->geometry.cluster == b->geometry.cluster && a->geometry.glyph == b->geometry.glyph &&
           a->geometry.face.value == b->geometry.face.value &&
           a->geometry.inline_origin == b->geometry.inline_origin &&
           a->geometry.inline_advance == b->geometry.inline_advance &&
           a->geometry.block_advance == b->geometry.block_advance &&
           a->geometry.horizontal_scale_numerator == b->geometry.horizontal_scale_numerator &&
           a->geometry.horizontal_scale_denominator == b->geometry.horizontal_scale_denominator &&
           a->geometry.block_origin == b->geometry.block_origin && a->style == b->style;
}

/* A records reader gives every cluster, and every draw with its style, as a search for it alone
 * does: read forward, backward and by leaps, the two in turn, from the first page or the last. */
static bool records_read(const litryn_text_display_view *v)
{
    for (unsigned way = 0; way < 3; ++way)
    {
        litryn_text_display_records_reader r =
            litryn_text_display_read_records(v, way && v->page_count ? v->page_count - 1 : 0);
        const size_t most = v->cluster_count > v->draw_count ? v->cluster_count : v->draw_count;
        for (size_t k = 0; k < most; ++k)
        {
            const size_t i = !way ? k : way == 1 ? most - 1 - k : k % 2 ? most - 1 - k / 2 : k / 2;
            if (i < v->cluster_count)
            {
                const litryn_text_display_cluster a = litryn_text_display_read_cluster(&r, i);
                const litryn_text_display_cluster b = litryn_text_display_cluster_at(v, i);
                CHECK(same_cluster(&a, &b) && r.page == b.geometry.page &&
                      i - r.at.first_cluster < r.cluster_count);
            }
            if (i < v->draw_count)
            {
                const litryn_text_draw a = litryn_text_display_read_draw(&r, i);
                const litryn_text_draw b = litryn_text_display_draw_at(v, i);
                /* Equal styles share a number across pages. Read the draw's own copy. */
                CHECK(b.geometry.page < v->page_count);
                const litryn_text_display_page_records *p =
                    litryn_text_display_records_at(v, b.geometry.page);
                CHECK(same_draw(&a, &b) && r.page == b.geometry.page &&
                      i - r.at.first_draw < r.draw_count &&
                      b.style - p->first_style < p->style_count &&
                      litryn_text_display_read_style(&r, &a) ==
                          &p->styles[b.style - p->first_style]);
            }
        }
    }
    return true;
}

static bool frame_resources(const litryn_line_compose_view *c, litryn_u64 name,
                            litryn_font_resources **out)
{
    unsigned char byte = 7;
    litryn_font_resource faces[2] = {{&byte, 1, 0, 10, UINT32_MAX}, {&byte, 1, 0, 10, UINT32_MAX}};
    for (size_t i = 0; i < c->run_count; ++i)
    {
        CHECK(c->runs[i].face.value >= 1 && c->runs[i].face.value <= 2);
        faces[c->runs[i].face.value - 1].units_per_em = c->runs[i].units_per_em;
    }
    CHECK(litryn_font_resources_create(litryn_allocator_system(), name, faces, 2,
                                       (litryn_font_resource_limits){2, 2, 10000},
                                       out) == LITRYN_OK);
    return true;
}

static bool frame_display_check(const litryn_glyph_geometry_result *geometry,
                                const litryn_glyph_geometry_view *g,
                                litryn_font_resources *resources, const litryn_line_compose_view *c,
                                litryn_text_display **detached)
{
    litryn_text_display_request q = {.geometry = geometry,
                                     .resources = resources,
                                     .resource_namespace = 77,
                                     .publication = 91,
                                     .limits = {100, 100, 100, 100, 100, 10000, 100000}};
    litryn_text_display *result;
    CHECK(litryn_text_display_capture(litryn_allocator_system(), &q, &result) == LITRYN_OK);
    litryn_text_display_view v;
    CHECK(litryn_text_display_get(result, &v) == LITRYN_OK && v.framed && v.overset &&
          !v.inline_measure && v.line_count == 6 && v.page_count == 3 &&
          v.mapping_count < c->mapping_count && v.display_length == c->display_length &&
          litryn_text_display_text_is(&v, 0, c->display_utf8, v.display_length));
    CHECK(v.display_length > 0 && litryn_text_display_text_is(&v, v.display_length, NULL, 0) &&
          !litryn_text_display_text_is(&v, 0, NULL, 1) &&
          !litryn_text_display_text_is(&v, v.display_length, c->display_utf8, 1) &&
          !litryn_text_display_text_is(&v, SIZE_MAX, c->display_utf8, 1));
    CHECK(records_read(&v));
    static const size_t paint_lines[] = {4, 5, 2, 3, 0, 1};
    for (size_t i = 0; i < v.line_count; ++i)
    {
        CHECK(litryn_text_display_source_line(&v, i) == paint_lines[i] &&
              litryn_text_display_line_at(&v, litryn_text_display_source_line(&v, i))
                      .composition_line == i);
    }
    for (size_t i = 0; i < v.mapping_count; ++i)
    {
        const litryn_line_compose_mapping *before = &c->mappings[i];
        const litryn_line_compose_mapping after = litryn_text_display_mapping(&v, i);
        CHECK(after.line == paint_lines[before->line] &&
              after.logical_start == before->logical_start &&
              after.logical_length == before->logical_length &&
              after.display_start == before->display_start &&
              after.display_length == before->display_length && after.origin == before->origin &&
              after.affinity == before->affinity);
    }
    CHECK(v.page_boxes[0].source_page && v.page_boxes[0].body_left == 0 &&
          v.page_boxes[0].body_top == 0 && v.page_boxes[0].paper_width == INT64_C(4294967296) &&
          v.page_boxes[1].paper_height == INT64_C(8589934592) &&
          v.page_boxes[2].paper_width == INT64_C(8589934592) && v.page_boxes[2].blank);
    display_sink_state state = {.g = g};
    CHECK(replay(result, 77, &state) == LITRYN_OK && state.glyphs == 6 && state.pages == 3);
    for (size_t i = 0; i < v.cluster_count; ++i)
    {
        const litryn_glyph_geometry_cluster k = geometry_cluster(g, i);
        CHECK(litryn_text_display_cluster_at(&v, i).geometry.inline_start == k.inline_start &&
              litryn_text_display_cluster_at(&v, i).geometry.inline_end == k.inline_end &&
              litryn_text_display_cluster_at(&v, i).first_mapping ==
                  litryn_line_compose_cluster_at(c, k.source_cluster).first_mapping);
    }
    test_allocator_state memory = {0};
    litryn_text_display *copy;
    CHECK(litryn_text_display_capture(test_allocator_make(&memory), &q, &copy) == LITRYN_OK);
    const size_t attempts = memory.attempts;
    litryn_text_display_destroy(copy);
    CHECK(!memory.live_count && !memory.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        copy = result;
        CHECK(litryn_text_display_capture(test_allocator_make(&memory), &q, &copy) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              copy == result && !memory.live_count && !memory.metadata_error);
    }
    memory.fail_on_attempt = 0;
    q.limits.storage_bytes = v.storage_bytes - 1;
    copy = result;
    CHECK(litryn_text_display_capture(test_allocator_make(&memory), &q, &copy) ==
              LITRYN_ERROR_LIMIT &&
          copy == result);
    q.limits.storage_bytes++;
    CHECK(litryn_text_display_capture(test_allocator_make(&memory), &q, &copy) == LITRYN_OK);
    litryn_text_display_destroy(copy);
    q.inline_measure = 100;
    copy = result;
    CHECK(litryn_text_display_capture(test_allocator_make(&memory), &q, &copy) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          copy == result);
    q.inline_measure = 0;
    q.page = &v.page_boxes[0];
    CHECK(litryn_text_display_capture(test_allocator_make(&memory), &q, &copy) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          copy == result);
    q.page = NULL;
    /* Duplicate source identity must not create two apparent current paint lines. */
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)g->lines;
    const litryn_glyph_geometry_line saved = lines[1];
    lines[1].composition_line = lines[0].composition_line;
    CHECK(litryn_text_display_capture(test_allocator_make(&memory), &q, &copy) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          copy == result);
    lines[1] = saved;
    CHECK(!memory.live_count && !memory.metadata_error);
    /* Correctly identified fonts from another namespace cannot paint these records.
     * No previous display and no verify pass are needed to catch the mismatch. */
    litryn_font_resources *other;
    CHECK(frame_resources(c, 78, &other));
    q.resources = other;
    q.resource_namespace = 78;
    copy = result;
    CHECK(litryn_text_display_capture(test_allocator_make(&memory), &q, &copy) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          copy == result && !memory.live_count && !memory.metadata_error);
    litryn_font_resources_destroy(other);
    *detached = result;
    return true;
}

/* Equal run records do not name their composition's bytes or its
 * mappings. Change the old display's private copy of each alone. */
static bool page_content_changes(litryn_text_display_request q, const litryn_text_display_view *v)
{
    CHECK(!v->composition->result);
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const litryn_text_display_cluster c = litryn_text_display_cluster_at(v, i);
        if (!c.text_length || !c.mapping_count)
        {
            continue;
        }
        const size_t p = c.geometry.page;
        unsigned char *text =
            (unsigned char *)(uintptr_t)v->composition->display_utf8 + c.text_start;
        litryn_line_compose_mapping *m =
            (litryn_line_compose_mapping *)(uintptr_t)v->composition->mappings + c.first_mapping;
        const litryn_line_discretionary_origin origin = m->origin;
        for (size_t k = 0; k < 2; ++k)
        {
            if (k)
            {
                m->origin = origin == LITRYN_LINE_DISCRETIONARY_ORIGINAL
                                ? LITRYN_LINE_DISCRETIONARY_REPLACEMENT
                                : LITRYN_LINE_DISCRETIONARY_ORIGINAL;
            }
            else
            {
                *text ^= 1u;
            }
            test_allocator_state scratch = {0};
            litryn_text_display *next = NULL;
            litryn_text_display_view after;
            bool equal = true;
            CHECK(litryn_text_display_capture(test_allocator_make(&scratch), &q, &next) ==
                      LITRYN_OK &&
                  litryn_text_display_get(next, &after) == LITRYN_OK &&
                  litryn_text_display_previous_page(&after, p, &(litryn_edit_walk){0}) != p &&
                  litryn_text_display_pages_equal(next, p, q.previous, p, &equal) == LITRYN_OK &&
                  !equal);
            litryn_text_display_destroy(next);
            CHECK(!scratch.live_count && !scratch.metadata_error);
            if (k)
            {
                m->origin = origin;
            }
            else
            {
                *text ^= 1u;
            }
        }
        break;
    }
    return true;
}

/* Capture again with the same record allocator and with separate storage.
 * Shared rows survive their original display. Every failed attempt leaves
 * the earlier display intact, including a retry after the storage limit. */
static bool page_row_lifetime(litryn_text_display_request q)
{
    test_allocator_state memory = {0};
    const litryn_allocator a = test_allocator_make(&memory);
    litryn_record_ids ids = {0};
    q.ids = &ids;
    q.records = a;
    litryn_text_display *first = NULL;
    litryn_text_display *second = NULL;
    litryn_text_display *separate = NULL;
    litryn_text_display_view x, y, z;
    CHECK(litryn_text_display_capture(a, &q, &first) == LITRYN_OK &&
          litryn_text_display_get(first, &x) == LITRYN_OK && x.line_count);
    q.previous = first;
    CHECK(page_content_changes(q, &x));
    q.limits.storage_bytes = x.storage_bytes;
    test_allocator_state scratch = {0};
    CHECK(litryn_text_display_capture(test_allocator_make(&scratch), &q, &second) == LITRYN_OK &&
          litryn_text_display_get(second, &y) == LITRYN_OK && y.matched_pages == x.page_count &&
          !y.unbuilt_pages && y.storage_bytes == x.storage_bytes);
    q.records = (litryn_allocator){0};
    test_allocator_state other = {0};
    CHECK(litryn_text_display_capture(test_allocator_make(&other), &q, &separate) == LITRYN_OK &&
          litryn_text_display_get(separate, &z) == LITRYN_OK && z.matched_pages == x.page_count &&
          z.storage_bytes == x.storage_bytes);
    for (size_t p = 0; p < x.page_count; ++p)
    {
        CHECK(litryn_text_display_records_at(&x, p)->chunk &&
              litryn_text_display_records_at(&x, p)->chunk ==
                  litryn_text_display_records_at(&y, p)->chunk &&
              litryn_text_display_records_at(&x, p)->chunk !=
                  litryn_text_display_records_at(&z, p)->chunk);
    }
    litryn_text_display *refused = first;
    --q.limits.storage_bytes;
    CHECK(litryn_text_display_capture(a, &q, &refused) == LITRYN_ERROR_LIMIT && refused == first);
    ++q.limits.storage_bytes;
    const size_t attempts = other.attempts;
    for (size_t i = 1; i <= attempts; ++i)
    {
        test_allocator_state failing = {.fail_on_attempt = i};
        CHECK(litryn_text_display_capture(test_allocator_make(&failing), &q, &refused) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              refused == first && !failing.live_count && !failing.metadata_error);
        failing.fail_on_attempt = 0;
        litryn_text_display *retry = NULL;
        litryn_text_display_view v;
        CHECK(litryn_text_display_capture(test_allocator_make(&failing), &q, &retry) == LITRYN_OK &&
              litryn_text_display_get(retry, &v) == LITRYN_OK && v.matched_pages == x.page_count);
        litryn_text_display_destroy(retry);
        CHECK(!failing.live_count && !failing.metadata_error);
    }
    litryn_text_display_destroy(first);
    for (size_t p = 0; p < y.page_count; ++p)
    {
        bool equal = false;
        CHECK(litryn_text_display_pages_equal(second, p, separate, p, &equal) == LITRYN_OK &&
              equal);
    }
    litryn_text_display_destroy(separate);
    litryn_text_display_destroy(second);
    CHECK(!other.live_count && !other.metadata_error && !scratch.live_count &&
          !scratch.metadata_error && !memory.live_count && !memory.metadata_error);
    return true;
}

/* Every paragraph of a text in the one colour `color` (litryn_text_display_request.spans). */
static litryn_result one_color(void *color, size_t paragraph, litryn_run_spans *out)
{
    (void)paragraph;
    *out = (litryn_run_spans){.colors = color, .color_count = 1};
    return LITRYN_OK;
}

/* Place the pages and immediately capture their records. */
static litryn_result row_display(const litryn_pagination_result *pagination,
                                 litryn_text_display_request *q, litryn_allocator a, bool verify,
                                 litryn_glyph_geometry_report *geometry, litryn_text_display **out)
{
    *geometry = (litryn_glyph_geometry_report){0};
    const litryn_run_paint paint = litryn_text_display_paint(q);
    const litryn_glyph_geometry_request g = {.pagination = pagination,
                                             .paint = &paint,
                                             .ids = q->ids,
                                             .sparse = true,
                                             .verify_pages = verify,
                                             .stop = litryn_text_display_stop,
                                             .stop_user = q};
    litryn_result s = litryn_glyph_geometry_build(a, &g, geometry);
    if (s == LITRYN_OK)
    {
        q->geometry = geometry->result;
        s = litryn_text_display_capture(a, q, out);
        if (s != LITRYN_OK)
        {
            litryn_glyph_geometry_destroy(geometry->result);
            geometry->result = NULL;
        }
    }
    return s;
}

static bool display_check(const litryn_pagination_result *pagination,
                          const litryn_line_compose_view *c)
{
    unsigned char byte = 7;
    litryn_font_resource faces[2] = {{&byte, 1, 0, 10, UINT32_MAX}, {&byte, 1, 0, 10, UINT32_MAX}};
    for (size_t i = 0; i < c->run_count; ++i)
    {
        CHECK(c->runs[i].face.value >= 1 && c->runs[i].face.value <= 2);
        faces[c->runs[i].face.value - 1].units_per_em = c->runs[i].units_per_em;
    }
    test_allocator_state a = {0};
    litryn_font_resources *resources = NULL;
    CHECK(litryn_font_resources_create(test_allocator_make(&a), 77, faces, 2,
                                       (litryn_font_resource_limits){2, 2, 10000},
                                       &resources) == LITRYN_OK);
    byte = 8;
    litryn_font_resource f;
    CHECK(litryn_font_resources_get(resources, 77, 1, &f) == LITRYN_OK && *f.bytes == 7);
    CHECK(litryn_font_resources_get(resources, 78, 1, &f) == LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_run_paint paint = {.resources = resources, .resource_namespace = 77};
    const litryn_glyph_geometry_request input = {.pagination = pagination, .paint = &paint};
    litryn_glyph_geometry_report built_geometry = {0};
    CHECK(litryn_glyph_geometry_build(litryn_allocator_system(), &input, &built_geometry) ==
          LITRYN_OK);
    litryn_glyph_geometry_view view;
    CHECK(litryn_glyph_geometry_get(built_geometry.result, &view) == LITRYN_OK);
    const litryn_glyph_geometry_view *g = &view;
    litryn_text_display_request q = {
        .geometry = built_geometry.result,
        .resources = resources,
        .verify = true,
        .resource_namespace = 77,
        .publication = 91,
        .inline_measure =
            c->line_count ? litryn_line_compose_line_at(c, 0).max_inline_advance : 100,
        .limits = {100000, 100000, 100000, 100000, 100000, 10000000, 100000000}};
    litryn_text_display *result = NULL;
    CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &result) == LITRYN_OK);
    litryn_text_display_view v;
    CHECK(litryn_text_display_get(result, &v) == LITRYN_OK);
    CHECK(v.draw_count == g->glyph_count && v.page_count == g->page_count && records_read(&v));
    for (size_t i = 0; i < v.draw_count; ++i)
    {
        const litryn_line_compose_run *r =
            &c->runs[litryn_line_compose_cluster_at(c, geometry_glyph(g, i).source_cluster).run];
        const litryn_text_draw_style style_record =
            litryn_text_display_style_at(&v, litryn_text_display_draw_at(&v, i).style);
        const litryn_text_draw_style *style = &style_record;
        CHECK(litryn_text_display_draw_at(&v, i).style < v.draw_style_count &&
              style->units_per_em == r->units_per_em &&
              style->size.absolute.numerator == r->key.size.absolute.numerator &&
              style->size.absolute.denominator == r->key.size.absolute.denominator);
    }
    display_hash(v.page_count);
    display_hash(v.line_count);
    display_hash(v.cluster_count);
    display_hash(v.draw_count);
    for (size_t i = 0; i < v.draw_count; ++i)
    {
        const litryn_text_draw draw_record = litryn_text_display_draw_at(&v, i);
        const litryn_text_draw *draw = &draw_record;
        const litryn_text_draw_style style_record = litryn_text_display_style_at(&v, draw->style);
        const litryn_text_draw_style *style = &style_record;
        display_hash(draw->geometry.glyph);
        display_hash(draw->geometry.face.value);
        display_hash((litryn_u64)draw->geometry.inline_origin);
        display_hash((litryn_u64)draw->geometry.block_origin);
        display_hash(draw->geometry.horizontal_scale_numerator);
        display_hash(draw->geometry.horizontal_scale_denominator);
        display_hash(style->size.absolute.numerator);
        display_hash(style->size.absolute.denominator);
        display_hash((litryn_u64)style->materialized_size);
        display_hash(style->units_per_em);
    }
    display_sink_state state = {.g = g};
    CHECK(replay(result, 78, &state) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(replay(result, 77, &state) == LITRYN_OK && state.glyphs == g->glyph_count &&
          state.pages == g->page_count);
    if (g->glyph_count)
    {
        state = (display_sink_state){.g = g, .fail = true};
        CHECK(replay(result, 77, &state) == LITRYN_ERROR_LIMIT);
    }
    if (g->glyph_count)
    {
        /* The first glyph as its run packs it: its record, its face and its scale. */
        size_t holder = 0;
        while (!g->lines[holder].glyph_count)
        {
            ++holder;
        }
        const litryn_glyph_run_use *use = &g->runs[g->line_runs[holder].run];
        const litryn_run_record *run = use->record;
        const litryn_run_line *packed_line = &run->lines[g->line_runs[holder].line];
        litryn_run_draw *mutable_glyph =
            (litryn_run_draw *)(uintptr_t)run->draws + packed_line->first_draw;
        CHECK(!(mutable_glyph->flags & LITRYN_RUN_WIDE));
        litryn_run_cluster *cluster = (litryn_run_cluster *)(uintptr_t)run->clusters +
                                      packed_line->first_cluster + mutable_glyph->cluster;
        CHECK(!(cluster->flags & LITRYN_RUN_WIDE));
        CHECK(mutable_glyph->face < run->face_count && mutable_glyph->scale < run->scale_count);
        litryn_u64 *face = (litryn_u64 *)(uintptr_t)run->faces + mutable_glyph->face;
        litryn_u64 *scale = (litryn_u64 *)(uintptr_t)run->scales + 2 * mutable_glyph->scale;
        litryn_glyph_geometry_line *line =
            (litryn_glyph_geometry_line *)(uintptr_t)g->lines + holder;
        const litryn_run_draw saved = *mutable_glyph;
        const uint16_t source = cluster->source_cluster;
        const litryn_u64 saved_face = *face, saved_scale = scale[1];
        const size_t saved_page = line->page;
        for (unsigned mutation = 0; mutation < 5; ++mutation)
        {
            *mutable_glyph = saved;
            cluster->source_cluster = source;
            *face = saved_face;
            scale[1] = saved_scale;
            line->page = saved_page;
            if (mutation == 0)
                mutable_glyph->glyph ^= 1u;
            if (mutation == 1)
                *face = UINT64_MAX;
            if (mutation == 2)
                scale[1] = 0;
            if (mutation == 3)
                cluster->source_cluster ^= 1u;
            if (mutation == 4)
                line->page = g->page_count;
            litryn_text_display *bad = result;
            CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &bad) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  bad == result);
        }
        *mutable_glyph = saved;
        cluster->source_cluster = source;
        *face = saved_face;
        scale[1] = saved_scale;
        line->page = saved_page;
    }
    /* Full failure sweep while the first publication remains live. */
    const size_t retained = a.live_count;
    const size_t before = a.attempts;
    litryn_text_display *retry = NULL;
    CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &retry) == LITRYN_OK);
    const size_t attempts = a.attempts - before;
    litryn_text_display_destroy(retry);
    for (size_t i = 1; i <= attempts; ++i)
    {
        a.fail_on_attempt = a.attempts + i;
        retry = result;
        CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &retry) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              retry == result);
        CHECK(a.live_count == retained && !a.metadata_error);
        a.fail_on_attempt = 0;
        CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &retry) == LITRYN_OK);
        litryn_text_display_destroy(retry);
    }
    /* The same pieces on the same paper share a page. Changed paper
     * or paint breaks the match. Each matched page equals the cold one. */
    if (c->line_count && v.page_count && pagination)
    {
        litryn_record_ids ids = {0};
        litryn_text_display_request rows = q;
        rows.ids = &ids;
        litryn_glyph_geometry_report built[3];
        litryn_text_display *first = NULL;
        litryn_text_display *second = NULL;
        litryn_text_display *third = NULL;
        CHECK(page_row_lifetime(rows));
        rows.records = test_allocator_make(&a);
        rows.plan_generation = 7;
        CHECK(row_display(pagination, &rows, test_allocator_make(&a), false, &built[0], &first) ==
              LITRYN_OK);
        litryn_text_display_view fv;
        CHECK(litryn_text_display_get(first, &fv) == LITRYN_OK && !fv.matched_pages);
        for (size_t p = 0; p < fv.page_count; ++p)
        {
            CHECK(!fv.page_lines[p].chunk ||
                  (fv.page_lines[p].chunk->id && fv.page_lines[p].chunk->id <= ids.next));
        }
        /* Placed lines of the very same runs on the same paper prove equal pages
         * without asking which paragraph plans produced them. Keep one row for both. */
        litryn_text_display_request again = q;
        again.geometry = built[0].result;
        again.previous = first;
        again.ids = &ids;
        again.records = test_allocator_make(&a);
        litryn_text_display *same = NULL;
        litryn_text_display_view repeated;
        CHECK(litryn_text_display_capture(test_allocator_make(&a), &again, &same) == LITRYN_OK &&
              litryn_text_display_get(same, &repeated) == LITRYN_OK &&
              repeated.matched_pages == fv.page_count);
        for (size_t p = 0; p < fv.page_count; ++p)
        {
            CHECK(repeated.page_lines[p].chunk == fv.page_lines[p].chunk &&
                  litryn_text_display_records_at(&repeated, p)->chunk ==
                      litryn_text_display_records_at(&fv, p)->chunk);
        }
        litryn_text_display_destroy(same);
        rows.previous = first;
        /* Nothing changed: no stretch. */
        const litryn_text_display_local local = {.plan_generation = rows.plan_generation};
        rows.local = &local;
        CHECK(row_display(pagination, &rows, test_allocator_make(&a), false, &built[1], &second) ==
              LITRYN_OK);
        litryn_text_display_view sv;
        litryn_glyph_geometry_view gv;
        CHECK(litryn_text_display_get(second, &sv) == LITRYN_OK &&
              sv.matched_pages == sv.page_count &&
              litryn_glyph_geometry_get(built[1].result, &gv) == LITRYN_OK &&
              sv.taken_pages == sv.page_count);
        /* Held geometry alone cannot supply its previous display records. */
        litryn_text_display_request missing = rows;
        missing.previous = NULL;
        litryn_text_display *unchanged = first;
        const size_t live = a.live_count;
        CHECK(litryn_text_display_capture(test_allocator_make(&a), &missing, &unchanged) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              unchanged == first && a.live_count == live && !a.metadata_error);
        litryn_edit_walk previous = {0};
        for (size_t p = 0; p < sv.page_count; ++p)
        {
            bool equal = false;
            const size_t was = litryn_text_display_previous_page(&sv, p, &previous);
            CHECK(gv.pages[p].held && p == was &&
                  litryn_text_display_pages_equal(second, p, result, p, &equal) == LITRYN_OK &&
                  equal);
            CHECK(!sv.page_lines[p].chunk ||
                  sv.page_lines[p].chunk->id == fv.page_lines[was].chunk->id);
        }
        CHECK(litryn_text_display_previous_page(&sv, sv.page_count, &previous) == SIZE_MAX);
        rows.local = NULL;
        CHECK(sv.draw_style_count == v.draw_style_count && sv.rule_count == v.rule_count);
        bool equal = false;
        CHECK(litryn_text_display_pages_equal(second, sv.page_count, first, 0, &equal) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        /* After the paper alone changes no page can match, though its body and lines are the
         * same. */
        litryn_page_box wider = fv.page_boxes[0];
        litryn_pagination_view paper;
        CHECK(litryn_pagination_get(pagination, &paper) == LITRYN_OK);
        wider.source_page = true;
        wider.paper_height = paper.page_block_extent;
        wider.body_bottom = paper.page_block_extent;
        ++wider.paper_width;
        ++wider.body_left;
        ++wider.body_right;
        wider.paper_height += 3;
        wider.body_top += 3;
        wider.body_bottom += 3;
        rows.page = &wider;
        CHECK(row_display(pagination, &rows, test_allocator_make(&a), false, &built[2], &third) ==
              LITRYN_OK);
        litryn_text_display_view resized;
        CHECK(litryn_text_display_get(third, &resized) == LITRYN_OK && !resized.matched_pages &&
              resized.line_count == fv.line_count && !resized.matched_lines &&
              !resized.origin_count);
        /* The same resize, this time with the prior runs. Only their origins can
         * supply a moved line. Without them even identical lines were left alone. */
        litryn_text_display_request moved = rows;
        const litryn_run_paint ink = litryn_text_display_paint(&moved);
        const litryn_glyph_geometry_request prior = {
            .pagination = pagination,
            .paint = &ink,
            .ids = moved.ids,
            .runs = litryn_glyph_geometry_runs(built[0].result),
            .verify_runs = true};
        litryn_glyph_geometry_report replayed = {0};
        CHECK(litryn_glyph_geometry_build(test_allocator_make(&a), &prior, &replayed) == LITRYN_OK);
        moved.geometry = replayed.result;
        litryn_text_display *translated = NULL;
        litryn_text_display_view tv_moved;
        CHECK(litryn_text_display_capture(test_allocator_make(&a), &moved, &translated) ==
                  LITRYN_OK &&
              litryn_text_display_get(translated, &tv_moved) == LITRYN_OK &&
              !tv_moved.matched_pages && tv_moved.line_count == fv.line_count);
        size_t at_origin = 0, carried = 0;
        for (size_t i = 0; i < tv_moved.line_count; ++i)
        {
            const size_t origin = litryn_text_display_read_origin(&tv_moved, i, &at_origin);
            const bool nonempty = litryn_text_display_line_placed(&fv, i)->cluster_count != 0;
            CHECK(origin == (nonempty ? i : SIZE_MAX));
            carried += nonempty;
        }
        CHECK(tv_moved.matched_lines == carried && tv_moved.origin_count <= carried);
        if (carried)
        {
            moved.limits.storage_bytes = tv_moved.storage_bytes - 1;
            litryn_text_display *refused = first;
            CHECK(litryn_text_display_capture(test_allocator_make(&a), &moved, &refused) ==
                      LITRYN_ERROR_LIMIT &&
                  refused == first);
        }
        litryn_text_display_destroy(translated);
        litryn_glyph_geometry_destroy(replayed.result);
        /* A kept page stores paper coordinates. Geometry must still agree with an
         * independent placement in body coordinates, including in another store. */
        litryn_text_display_request placed = rows;
        placed.previous = third;
        placed.local = &local;
        test_allocator_state other = {0};
        placed.records = test_allocator_make(&other);
        for (size_t check = 0; check < 2; ++check)
        {
            litryn_glyph_geometry_report again_built;
            litryn_text_display *next = NULL;
            CHECK(row_display(pagination, &placed, test_allocator_make(&other), check != 0,
                              &again_built, &next) == LITRYN_OK);
            litryn_glyph_geometry_view kept_geometry;
            CHECK(litryn_glyph_geometry_get(again_built.result, &kept_geometry) == LITRYN_OK);
            for (size_t p = 0; p < resized.page_count; ++p)
            {
                CHECK(kept_geometry.pages[p].held &&
                      again_built.work.taken_pages == (check ? 0 : resized.page_count) &&
                      litryn_text_display_pages_equal(third, p, next, p, &equal) == LITRYN_OK &&
                      equal);
            }
            litryn_text_display_destroy(next);
            litryn_glyph_geometry_destroy(again_built.result);
            CHECK(!other.live_count && !other.metadata_error);
        }
        rows.page = NULL;
        litryn_text_display_destroy(third);
        litryn_glyph_geometry_destroy(built[2].result);
        third = NULL;
        litryn_text_display_color red = {.logical_length = SIZE_MAX, .color = 0xff0000ffu};
        rows.spans = one_color;
        rows.spans_user = &red;
        const size_t kept = a.live_count;
        const size_t started = a.attempts;
        CHECK(row_display(pagination, &rows, test_allocator_make(&a), false, &built[2], &third) ==
              LITRYN_OK);
        const size_t tries = a.attempts - started;
        litryn_text_display_view tv;
        CHECK(litryn_text_display_get(third, &tv) == LITRYN_OK);
        previous = (litryn_edit_walk){0};
        for (size_t p = 0; p < tv.page_count; ++p)
        {
            const size_t was = litryn_text_display_previous_page(&tv, p, &previous);
            CHECK(was == (tv.matched_pages ? litryn_edit_index_last(&tv.page_changes, p, NULL)
                                           : SIZE_MAX));
            CHECK(litryn_text_display_pages_equal(third, p, result, p, &equal) == LITRYN_OK);
            if (litryn_text_display_records_at(&tv, p)->draw_count)
            {
                CHECK(!equal && was == SIZE_MAX &&
                      litryn_text_display_records_at(&tv, p)->chunk !=
                          litryn_text_display_records_at(&fv, p)->chunk);
            }
            else
            {
                CHECK(equal);
            }
        }
        litryn_text_display_destroy(third);
        litryn_glyph_geometry_destroy(built[2].result);
        for (size_t i = 1; i <= tries; ++i)
        {
            a.fail_on_attempt = a.attempts + i;
            third = second;
            CHECK(row_display(pagination, &rows, test_allocator_make(&a), false, &built[2],
                              &third) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  third == second);
            CHECK(a.live_count == kept && !a.metadata_error);
        }
        a.fail_on_attempt = 0;
        litryn_text_display_destroy(second);
        litryn_text_display_destroy(first);
        litryn_glyph_geometry_destroy(built[1].result);
        litryn_glyph_geometry_destroy(built[0].result);
    }
    q.limits.storage_bytes = v.storage_bytes - 1;
    retry = result;
    CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &retry) == LITRYN_ERROR_LIMIT &&
          retry == result);
    q.limits.storage_bytes = v.storage_bytes;
    CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &retry) == LITRYN_OK);
    litryn_text_display_destroy(retry);
    q.limits.storage_bytes = 100000000;
    for (unsigned axis = 0; axis < 6; ++axis)
    {
        size_t *limit = NULL;
        size_t count = 0;
        switch (axis)
        {
            case 0:
                limit = &q.limits.pages;
                count = v.page_count;
                break;
            case 1:
                limit = &q.limits.lines;
                count = v.line_count;
                break;
            case 2:
                limit = &q.limits.clusters;
                count = v.cluster_count;
                break;
            case 3:
                limit = &q.limits.glyphs;
                count = v.draw_count;
                break;
            case 4:
                limit = &q.limits.mappings;
                count = v.mapping_count;
                break;
            case 5:
                limit = &q.limits.bytes;
                count = v.display_length;
                break;
        }
        if (count < 2)
            continue; /* Policies require positive caps. */
        const size_t saved = *limit;
        *limit = count - 1;
        retry = result;
        CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &retry) ==
                  LITRYN_ERROR_LIMIT &&
              retry == result);
        *limit = count;
        CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &retry) == LITRYN_OK);
        litryn_text_display_destroy(retry);
        *limit = count + 1;
        CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &retry) == LITRYN_OK);
        litryn_text_display_destroy(retry);
        *limit = saved;
    }
    q.resource_namespace = 78;
    retry = result;
    CHECK(litryn_text_display_capture(test_allocator_make(&a), &q, &retry) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          retry == result);
    q.resource_namespace = 77;
    litryn_glyph_geometry_destroy(built_geometry.result);
    litryn_font_resources_destroy(resources);
    CHECK(litryn_font_resources_get(v.resources, 77, 1, &f) == LITRYN_OK && *f.bytes == 7);
    litryn_text_display_destroy(result);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

static bool detached_display(void)
{
    setup source = {0};
    backend provider = {.concat = true, .patch_advance = 2};
    CHECK(prepare(&source, "abc", 0, &provider, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report composition;
    litryn_line_compose_view cv;
    CHECK(compose(&source, &provider, 100, &composition, &cv));
    chain c = {0};
    CHECK(derive(composition.result, true, &c));
    litryn_block_layout_report block;
    CHECK(litryn_block_layout_build(litryn_allocator_system(),
                                    &(litryn_block_layout_request){.geometry = c.g.result},
                                    &block) == LITRYN_OK);
    litryn_pagination_report pages;
    CHECK(litryn_pagination_build(litryn_allocator_system(),
                                  &(litryn_pagination_request){block.result, 1000},
                                  &pages) == LITRYN_OK);
    unsigned char byte = 1;
    litryn_font_resource face = {&byte, 1, 0, cv.runs[0].units_per_em, UINT32_MAX};
    litryn_font_resources *resources;
    CHECK(litryn_font_resources_create(litryn_allocator_system(), 9, &face, 1,
                                       (litryn_font_resource_limits){1, 1, 10000},
                                       &resources) == LITRYN_OK);
    const litryn_run_paint paint = {.resources = resources, .resource_namespace = 9};
    litryn_glyph_geometry_report glyphs;
    CHECK(litryn_glyph_geometry_build(
              litryn_allocator_system(),
              &(litryn_glyph_geometry_request){.pagination = pages.result, .paint = &paint},
              &glyphs) == LITRYN_OK);
    litryn_glyph_geometry_view view;
    CHECK(litryn_glyph_geometry_get(glyphs.result, &view) == LITRYN_OK && view.page_count == 1 &&
          view.glyph_count == 3);
    litryn_glyph_geometry_page expected_page = view.pages[0];
    litryn_glyph_geometry_glyph expected_glyphs[3];
    for (size_t i = 0; i < 3; ++i)
    {
        expected_glyphs[i] = geometry_glyph(&view, i);
    }
    litryn_text_display *display;
    litryn_text_display_request q = {.geometry = glyphs.result,
                                     .resources = resources,
                                     .resource_namespace = 9,
                                     .publication = 10,
                                     .inline_measure = 100,
                                     .limits = {100, 100, 100, 100, 100, 10000, 100000}};
    CHECK(litryn_text_display_capture(litryn_allocator_system(), &q, &display) == LITRYN_OK);
    litryn_glyph_geometry_destroy(glyphs.result);
    litryn_pagination_destroy(pages.result);
    litryn_block_layout_destroy(block.result);
    release(&c);
    litryn_line_compose_destroy(composition.result);
    cleanup(&source);
    litryn_font_resources_destroy(resources);
    byte = 0;
    litryn_glyph_geometry_view expected = {.pages = &expected_page};
    display_sink_state state = {.g = &expected, .expected = expected_glyphs};
    CHECK(replay(display, 9, &state) == LITRYN_OK && state.glyphs == 3 && state.pages == 1);
    litryn_text_display_destroy(display);
    puts("PASS detached recording replay after destroying every upstream owner");
    return true;
}
#endif
