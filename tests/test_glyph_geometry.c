#include "block_geometry_fixture.h"
#include "glyph_geometry.h"
#include "glyph_inputs.h"
#include "glyph_order.h"
#include "glyph_origins.h"

#include "glyph_geometry_checks.h"
#ifdef LITRYN_TEST_TEXT_DISPLAY
#include "text_display_checks.h"
#endif
static uint64_t suite = UINT64_C(14695981039346656037);
/* Pages a stopped build left without placed lines. */
static size_t unplaced_seen;
/* Clusters seen with fixed letter spacing (LANGUAGE §6), and of those right-to-left. */
static size_t fixed_seen, fixed_rtl_seen;

static litryn_result flow_spacing(void *user, const litryn_block_layout_spacing_request *q,
                                  litryn_block_layout_spacing *out)
{
    (void)user;
    (void)q;
    *out = (litryn_block_layout_spacing){.before = 71, .after = 83};
    return LITRYN_OK;
}

/* Where a stopped build stops: pages [0, stop) built but [hole, hole_end), every later one
 * pending. */
typedef struct stop_rule
{
    size_t stop, hole, hole_end;
} stop_rule;

static litryn_result stop_at(void *user, const litryn_glyph_geometry_view *g, size_t *pages,
                             bool *pending, litryn_glyph_geometry_prior *prior)
{
    (void)prior;
    const stop_rule *rule = user;
    *pages = rule->stop;
    for (size_t p = rule->hole; p < rule->hole_end && p < g->page_count; ++p)
    {
        pending[p] = true;
    }
    return LITRYN_OK;
}

static uint64_t mix(uint64_t h, uint64_t v)
{
    return (h ^ v) * UINT64_C(1099511628211);
}

/* A view's fingerprint over what it holds: its pages' numbering, which are built, and the records
 * of its built lines. */
static uint64_t built_fingerprint(const litryn_glyph_geometry_view *v)
{
    uint64_t h = UINT64_C(14695981039346656037);
    h = mix(mix(mix(h, v->built_pages), v->cluster_count), v->glyph_count);
    for (size_t p = 0; p < v->page_count; ++p)
    {
        const litryn_glyph_geometry_page *page = &v->pages[p];
        h = mix(mix(mix(mix(mix(h, litryn_glyph_geometry_built(v, p)), page->first_cluster),
                        page->cluster_count),
                    page->first_glyph),
                page->glyph_count);
        for (size_t li = page->first_line;
             litryn_glyph_geometry_built(v, p) && li < page->first_line + page->line_count; ++li)
        {
            const litryn_glyph_geometry_line *l = &v->lines[li];
            h = mix(mix(h, l->first_glyph), l->glyph_count);
            for (size_t k = 0; k < l->cluster_count; ++k)
            {
                const litryn_glyph_geometry_cluster *c = &(litryn_glyph_geometry_cluster[1]){
                    litryn_glyph_geometry_cluster_at(v, li, l->first_cluster + k)}[0];
                h = mix(mix(mix(h, c->source_cluster), (uint64_t)c->inline_start), c->first_glyph);
            }
            for (size_t k = 0; k < l->glyph_count; ++k)
            {
                const litryn_glyph_geometry_glyph *g = &(litryn_glyph_geometry_glyph[1]){
                    litryn_glyph_geometry_glyph_at(v, li, l->first_glyph + k)}[0];
                h = mix(mix(mix(h, g->source_glyph), (uint64_t)g->inline_origin),
                        (uint64_t)g->block_origin);
            }
        }
    }
    return h;
}

/* A stopped build's built lines hold the whole build's records, its glyphs numbered after the
 * built pages' before them alone. */
/* Every paragraph and line of a block layout read, folded into *h. */
static bool blocks_hash(const litryn_block_layout_result *r, uint64_t *h)
{
    litryn_block_layout_reader read;
    CHECK(litryn_block_layout_read(r, &read) == LITRYN_OK);
    for (size_t i = 0; i < read.paragraph_count; ++i)
    {
        const litryn_block_layout_paragraph p = litryn_block_layout_paragraph_at(&read, i);
        const int64_t fields[] = {(int64_t)p.input_paragraph,
                                  (int64_t)p.first_line,
                                  (int64_t)p.line_count,
                                  p.before,
                                  p.after,
                                  p.content_start,
                                  p.content_end,
                                  p.outer_end};
        *h = bytes(*h, fields, sizeof(fields));
    }
    for (size_t i = 0; i < read.line_count; ++i)
    {
        const litryn_block_layout_line l = litryn_block_layout_line_at(&read, i);
        const int64_t fields[] = {(int64_t)l.input_line, (int64_t)l.paragraph, l.block_start,
                                  l.baseline, l.block_end};
        *h = bytes(*h, fields, sizeof(fields));
    }
    return true;
}

static bool built_as_whole(const litryn_glyph_geometry_view *v,
                           const litryn_glyph_geometry_view *whole)
{
    size_t glyphs = 0;
    for (size_t p = 0; p < v->page_count; ++p)
    {
        const bool built = litryn_glyph_geometry_built(v, p);
        CHECK(v->pages[p].first_cluster == whole->pages[p].first_cluster &&
              v->pages[p].cluster_count == whole->pages[p].cluster_count &&
              v->pages[p].first_glyph == glyphs &&
              v->pages[p].glyph_count == (built ? whole->pages[p].glyph_count : 0));
        glyphs += v->pages[p].glyph_count;
        for (size_t li = v->pages[p].first_line;
             built && li < v->pages[p].first_line + v->pages[p].line_count; ++li)
        {
            const litryn_glyph_geometry_line *l = &v->lines[li];
            const litryn_glyph_geometry_line *w = &whole->lines[li];
            CHECK(l->cluster_count == w->cluster_count && l->glyph_count == w->glyph_count);
            for (size_t k = 0; k < l->cluster_count; ++k)
            {
                const litryn_glyph_geometry_cluster *a = &(litryn_glyph_geometry_cluster[1]){
                    litryn_glyph_geometry_cluster_at(v, li, l->first_cluster + k)}[0];
                const litryn_glyph_geometry_cluster *b = &(litryn_glyph_geometry_cluster[1]){
                    litryn_glyph_geometry_cluster_at(whole, li, w->first_cluster + k)}[0];
                CHECK(a->source_cluster == b->source_cluster &&
                      a->inline_start == b->inline_start && a->inline_end == b->inline_end &&
                      a->first_glyph - l->first_glyph == b->first_glyph - w->first_glyph);
            }
            for (size_t k = 0; k < l->glyph_count; ++k)
            {
                const litryn_glyph_geometry_glyph *a = &(litryn_glyph_geometry_glyph[1]){
                    litryn_glyph_geometry_glyph_at(v, li, l->first_glyph + k)}[0];
                const litryn_glyph_geometry_glyph *b = &(litryn_glyph_geometry_glyph[1]){
                    litryn_glyph_geometry_glyph_at(whole, li, w->first_glyph + k)}[0];
                CHECK(a->source_glyph == b->source_glyph && a->glyph == b->glyph &&
                      a->inline_origin == b->inline_origin && a->block_origin == b->block_origin);
            }
        }
    }
    CHECK(v->glyph_count == glyphs && v->cluster_count == whole->cluster_count);
    return true;
}

/* Whose reach a lazy build is asked for (litryn_glyph_geometry_places.reached): the paragraphs by
 * `together` ones from the first on, all of those a built page holds one of; none when zero. */
typedef struct lazy_reads
{
    size_t paragraphs, together;
} lazy_reads;

static litryn_result read_reached(void *user, size_t paragraph, size_t *first, size_t *end)
{
    const lazy_reads *l = user;
    *first = *end = paragraph;
    if (l->together)
    {
        *first = paragraph - paragraph % l->together;
        *end = *first + l->together < l->paragraphs ? *first + l->together : l->paragraphs;
    }
    return LITRYN_OK;
}

/* A view tells how far each paragraph it was asked for reaches, and no other: as the whole build's
 * lines of it stand, on whatever page, from their columns' left edges. */
static bool reaches_as_whole(const litryn_glyph_geometry_view *v,
                             const litryn_glyph_geometry_view *whole, const lazy_reads *l,
                             const litryn_publishing_flow_result *flow)
{
    static litryn_glyph_text_reach reach[512];
    static bool asked[512];
    CHECK(l->paragraphs <= 512 && (!flow || whole->flow == flow));
    memset(asked, 0, sizeof(asked));
    for (size_t i = 0; i < l->paragraphs; ++i)
    {
        reach[i] = (litryn_glyph_text_reach){.paragraph = i, .left = INT64_MAX, .right = INT64_MIN};
    }
    litryn_publishing_flow_lines lines;
    litryn_publishing_flow_view fv = {0};
    CHECK(!flow || (litryn_publishing_flow_get(flow, &fv) == LITRYN_OK &&
                    litryn_publishing_flow_read(flow, &lines) == LITRYN_OK));
    for (size_t k = 0; k < whole->placed_count; ++k)
    {
        const litryn_glyph_placed_range *at = &whole->placed[k];
        for (size_t li = at->line; li < at->line + at->count; ++li)
        {
            const litryn_glyph_geometry_line *line = &whole->lines[li];
            const litryn_layout_unit column =
                flow ? litryn_publishing_flow_line_at(&lines, fv.columns[at->column].first_line +
                                                                  (li - at->line))
                           .left
                     : 0;
            const litryn_layout_unit left = line->inline_origin - line->nudge[0] - column;
            const litryn_layout_unit right = left + line->logical_inline_advance;
            litryn_glyph_text_reach *r = &reach[line->paragraph];
            r->left = line->cluster_count && left < r->left ? left : r->left;
            r->right = line->cluster_count && right > r->right ? right : r->right;
            asked[l->together ? line->paragraph / l->together : 0] |=
                l->together && litryn_glyph_geometry_built(v, at->page);
        }
    }
    size_t told = 0;
    for (size_t i = 0; i < l->paragraphs; ++i)
    {
        if (l->together && asked[i / l->together])
        {
            CHECK(told < v->reach_count);
            const litryn_glyph_text_reach *r = &v->reaches[told++];
            CHECK(r->paragraph == i && r->left == reach[i].left && r->right == reach[i].right);
        }
    }
    CHECK(told == v->reach_count);
    return true;
}

/* Every placed line of a view is the whole build's but for its glyphs' numbers, and every built
 * page is placed. */
static bool placed_as_whole(const litryn_glyph_geometry_view *v,
                            const litryn_glyph_geometry_view *whole)
{
    for (size_t p = 0; p < v->page_count; ++p)
    {
        const litryn_glyph_geometry_page *page = &v->pages[p];
        const bool placed = litryn_glyph_geometry_page_placed(v, p);
        CHECK(placed || !litryn_glyph_geometry_built(v, p));
        CHECK(page->first_line == whole->pages[p].first_line &&
              page->line_count == whole->pages[p].line_count);
        for (size_t li = page->first_line; placed && li < page->first_line + page->line_count; ++li)
        {
            litryn_glyph_geometry_line line = v->lines[li];
            line.first_glyph = whole->lines[li].first_glyph;
            line.glyph_count = whole->lines[li].glyph_count;
            CHECK(litryn_glyph_geometry_line_equal(&line, &whole->lines[li]));
        }
    }
    return true;
}

/* Pending pages (litryn_glyph_geometry_view.built_pages, pending): a build stopped at any page,
 * with or without a pending page before the stop, numbers every cluster as the whole build does
 * and builds its pages' records as it does; completed in two steps, the first keeping that page
 * pending, it is the whole build; a step's allocation failure leaves it as it was. Told that lines
 * are read on built pages alone, it places no other page's but one a built run goes on to, and
 * tells how far the texts on the built ones reach (lazy_reads). */
static bool stopped_equals_whole(const litryn_glyph_geometry_request *whole_q,
                                 const litryn_glyph_geometry_view *whole)
{
    const litryn_glyph_geometry_work none = {0};
    const uint64_t expected = geometry_fingerprint(whole, &none);
    for (size_t stop = 0; stop <= whole->page_count; ++stop)
    {
        for (size_t mode = 0; mode < 6; ++mode)
        {
            const size_t holed = mode % 2;
            const size_t lazy = mode / 2; /* Lines placed: all, built, built and reaches told. */
            if (holed && stop < 2)
            {
                continue;
            }
            size_t paragraphs = 0;
            for (size_t li = 0; li < whole->line_count; ++li)
            {
                paragraphs = whole->lines[li].paragraph >= paragraphs
                                 ? whole->lines[li].paragraph + 1
                                 : paragraphs;
            }
            lazy_reads reads = {.paragraphs = paragraphs, .together = lazy == 2 ? 3 : 0};
            stop_rule rule = {
                .stop = stop, .hole = holed ? stop / 3 : 0, .hole_end = holed ? stop / 3 + 1 : 0};
            litryn_glyph_geometry_request q = *whole_q;
            q.stop = stop_at;
            q.stop_user = &rule;
            if (lazy)
            {
                q.sparse = true;
                q.places = (litryn_glyph_geometry_places){.reached = read_reached, .user = &reads};
            }
            test_allocator_state a = {0};
            litryn_glyph_geometry_report r;
            CHECK(litryn_glyph_geometry_build(test_allocator_make(&a), &q, &r) == LITRYN_OK);
            litryn_glyph_geometry_view v;
            CHECK(litryn_glyph_geometry_get(r.result, &v) == LITRYN_OK);
            CHECK(v.built_pages == stop && !v.pending == !holed &&
                  v.page_count == whole->page_count && v.line_count == whole->line_count);
            size_t left = 0;
            size_t unplaced = 0;
            for (size_t p = 0; p < v.page_count; ++p)
            {
                CHECK(litryn_glyph_geometry_built(&v, p) ==
                      (p < stop && (p < rule.hole || p >= rule.hole_end)));
                left += !litryn_glyph_geometry_built(&v, p);
                unplaced += !litryn_glyph_geometry_page_placed(&v, p);
            }
            CHECK(built_as_whole(&v, whole) && placed_as_whole(&v, whole) &&
                  reaches_as_whole(&v, whole, &reads, q.flow));
            CHECK(unplaced <= left && (lazy || !unplaced)); /* A run is made whole. */
            CHECK(!v.unplaced == !(lazy && v.page_count) && (lazy || !unplaced));
            unplaced_seen += unplaced;
            /* Finding missing records and assigning runs each seek once per uninterrupted
             * range of built lines, even for a run spanning several pages. */
            size_t ranges = 0;
            bool previous = false;
            for (size_t li = 0; li < v.line_count; ++li)
            {
                const bool built = litryn_glyph_geometry_built(&v, whole->lines[li].page);
                ranges += built && !previous;
                previous = built;
            }
            CHECK(r.work.run_seeks == 2 * ranges);
            bool kept[64] = {0};
            CHECK(v.page_count <= 64);
            for (size_t p = rule.hole; p < rule.hole_end; ++p)
            {
                kept[p] = true;
            }
            const size_t steps[2] = {stop + (v.page_count - stop) / 2, SIZE_MAX};
            for (size_t step = 0; step < 2; ++step)
            {
                for (size_t fail = 1;; ++fail)
                {
                    CHECK(litryn_glyph_geometry_get(r.result, &v) == LITRYN_OK);
                    const uint64_t before = built_fingerprint(&v);
                    a.fail_on_attempt = a.attempts + fail;
                    const litryn_result done = litryn_glyph_geometry_complete(
                        &q, r.result, steps[step], step ? NULL : kept);
                    a.fail_on_attempt = 0;
                    CHECK(litryn_glyph_geometry_get(r.result, &v) == LITRYN_OK);
                    if (done == LITRYN_OK)
                    {
                        break;
                    }
                    CHECK(done == LITRYN_ERROR_OUT_OF_MEMORY && built_fingerprint(&v) == before);
                }
                CHECK(built_as_whole(&v, whole) && placed_as_whole(&v, whole) &&
                      reaches_as_whole(&v, whole, &reads, q.flow));
                CHECK(v.built_pages == (steps[step] < v.page_count ? steps[step] : v.page_count));
                CHECK(!v.pending == (step || !holed));
            }
            /* Records held in another order where a page was built later than ones after it. */
            CHECK(holed ? built_fingerprint(&v) == built_fingerprint(whole)
                        : geometry_fingerprint(&v, &none) == expected);
            litryn_glyph_geometry_destroy(r.result);
            CHECK(!a.live_count && !a.metadata_error);
        }
    }
    return true;
}

static bool inspect_geometry(chain *c, const litryn_line_compose_view *cv)
{
    litryn_block_layout_report br;
    litryn_block_layout_request bq = {.geometry = c->g.result, .spacing = flow_spacing};
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK && br.result);
    litryn_glyph_geometry_report previous = {0};
    litryn_glyph_geometry_view previous_view = {0};
    litryn_pagination_report previous_pages = {0};
    const int64_t capacities[] = {15, 35, 1000};
    for (size_t capacity = 0; capacity < 3; ++capacity)
    {
        litryn_pagination_report pr;
        litryn_pagination_request pq = {.layout = br.result,
                                        .page_block_extent = capacities[capacity]};
        CHECK(litryn_pagination_build(litryn_allocator_system(), &pq, &pr) == LITRYN_OK);
        litryn_glyph_geometry_request q = {.pagination = pr.result};
        litryn_glyph_geometry_report r;
        test_allocator_state a = {0};
        uint64_t before = lower_snapshot(cv, c);
        size_t metrics_before = c->metrics;
        size_t struts_before = c->struts;
        litryn_pagination_view pv;
        CHECK(litryn_pagination_get(pr.result, &pv) == LITRYN_OK);
        uint64_t placed = bytes(0, pv.pages, pv.page_count * sizeof(*pv.pages));
        placed = bytes(placed, pv.lines, pv.line_count * sizeof(*pv.lines));
        CHECK(blocks_hash(br.result, &placed));
        CHECK(litryn_glyph_geometry_build(test_allocator_make(&a), &q, &r) == LITRYN_OK);
        litryn_glyph_geometry_view v;
        CHECK(litryn_glyph_geometry_get(r.result, &v) == LITRYN_OK);
        CHECK(geometry_oracle(&v, cv, &c->jv, &c->ev, &c->tv, r.work.glyph_position_scales));
        CHECK(r.work.cluster_reads == cv->cluster_count);
        CHECK(stopped_equals_whole(&q, &v));
        for (size_t k = 0; k < v.cluster_count; ++k)
        {
            if (geometry_cluster(&v, k).fixed_tracking)
            {
                ++fixed_seen;
                fixed_rtl_seen += (cv->runs[litryn_line_compose_cluster_at(
                                                cv, geometry_cluster(&v, k).source_cluster)
                                                .run]
                                       .level &
                                   1u) != 0;
            }
        }
#ifdef LITRYN_TEST_TEXT_DISPLAY
        CHECK(display_check(pr.result, cv));
#endif
        /* Change only optical metadata consistently through its published chain. */
        if (c->pv.line_count && c->pv.lines[0].left_protrusion + c->pv.lines[0].right_protrusion)
        {
            litryn_margin_protrusion_line *ml = (litryn_margin_protrusion_line *)c->pv.lines;
            litryn_line_geometry_line *gl = (litryn_line_geometry_line *)c->gv.lines;
            litryn_margin_protrusion_line saved_m = ml[0];
            litryn_line_geometry_line saved_g = gl[0];
            ml[0].left_protrusion = ml[0].right_protrusion = 0;
            ml[0].optical_advance = ml[0].logical_final_advance;
            gl[0].left_protrusion = gl[0].right_protrusion = 0;
            gl[0].optical_inline_advance = gl[0].logical_inline_advance;
            litryn_glyph_geometry_report alternative;
            litryn_glyph_geometry_view av;
            CHECK(litryn_glyph_geometry_build(litryn_allocator_system(), &q, &alternative) ==
                  LITRYN_OK);
            CHECK(litryn_glyph_geometry_get(alternative.result, &av) == LITRYN_OK);
            CHECK(geometry_oracle(&av, cv, &c->jv, &c->ev, &c->tv,
                                  alternative.work.glyph_position_scales));
            for (size_t g = 0; g < v.glyph_count; ++g)
                CHECK(geometry_glyph(&v, g).inline_origin == geometry_glyph(&av, g).inline_origin &&
                      geometry_glyph(&v, g).block_origin == geometry_glyph(&av, g).block_origin);
            litryn_glyph_geometry_destroy(alternative.result);
            ml[0] = saved_m;
            gl[0] = saved_g;
        }
        suite = hash(suite, geometry_fingerprint(&v, &r.work));
        if (previous.result)
        {
            CHECK(v.cluster_count == previous_view.cluster_count &&
                  v.glyph_count == previous_view.glyph_count);
            for (size_t i = 0; i < v.cluster_count; ++i)
            {
                CHECK(geometry_cluster(&v, i).inline_start ==
                          geometry_cluster(&previous_view, i).inline_start &&
                      geometry_cluster(&v, i).inline_end ==
                          geometry_cluster(&previous_view, i).inline_end);
            }
            for (size_t i = 0; i < v.glyph_count; ++i)
            {
                const litryn_glyph_geometry_glyph *g =
                    &(litryn_glyph_geometry_glyph[1]){geometry_glyph(&v, i)}[0];
                const litryn_glyph_geometry_glyph *old =
                    &(litryn_glyph_geometry_glyph[1]){geometry_glyph(&previous_view, i)}[0];
                CHECK(g->inline_origin == old->inline_origin &&
                      g->inline_advance == old->inline_advance);
                CHECK(g->block_origin - v.lines[g->line].baseline ==
                      old->block_origin - previous_view.lines[old->line].baseline);
            }
            litryn_glyph_geometry_destroy(previous.result);
            litryn_pagination_destroy(previous_pages.result);
        }
        size_t attempts = a.attempts;
        litryn_glyph_geometry_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error && before == lower_snapshot(cv, c));
        CHECK(metrics_before == c->metrics && struts_before == c->struts);
        uint64_t placed_after = bytes(0, pv.pages, pv.page_count * sizeof(*pv.pages));
        placed_after = bytes(placed_after, pv.lines, pv.line_count * sizeof(*pv.lines));
        CHECK(blocks_hash(br.result, &placed_after));
        CHECK(placed == placed_after);
        /* Keep an independently allocated value for capacity differentials. */
        CHECK(litryn_glyph_geometry_build(litryn_allocator_system(), &q, &previous) == LITRYN_OK);
        CHECK(litryn_glyph_geometry_get(previous.result, &previous_view) == LITRYN_OK);
        previous_pages = pr;
        if (!capacity)
        {
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                test_allocator_state failing = {.fail_on_attempt = fail};
                litryn_glyph_geometry_report sentinel;
                litryn_glyph_geometry_report saved;
                memset(&sentinel, 0xa5, sizeof(sentinel));
                saved = sentinel;
                CHECK(litryn_glyph_geometry_build(test_allocator_make(&failing), &q, &sentinel) ==
                      LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(!memcmp(&sentinel, &saved, sizeof(saved)) && !failing.live_count &&
                      !failing.metadata_error);
                failing.fail_on_attempt = 0;
                CHECK(litryn_glyph_geometry_build(test_allocator_make(&failing), &q, &sentinel) ==
                      LITRYN_OK);
                litryn_glyph_geometry_destroy(sentinel.result);
                CHECK(!failing.live_count && !failing.metadata_error);
            }
        }
    }
    litryn_glyph_geometry_destroy(previous.result);
    litryn_pagination_destroy(previous_pages.result);
    litryn_block_layout_destroy(br.result);
    return true;
}

static bool refused(const litryn_glyph_geometry_request *q, litryn_result expected)
{
    test_allocator_state a = {0};
    litryn_glyph_geometry_report report;
    litryn_glyph_geometry_report saved;
    memset(&report, 0xa5, sizeof(report));
    saved = report;
    CHECK(litryn_glyph_geometry_build(test_allocator_make(&a), q, &report) == expected);
    CHECK(!memcmp(&report, &saved, sizeof(saved)) && !a.live_count && !a.metadata_error);
    return true;
}

static bool malformed(chain *c, const litryn_line_compose_view *cv)
{
    litryn_block_layout_report br;
    litryn_block_layout_request bq = {.geometry = c->g.result};
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
    litryn_pagination_report pr;
    litryn_pagination_request pq = {.layout = br.result, .page_block_extent = 35};
    CHECK(litryn_pagination_build(litryn_allocator_system(), &pq, &pr) == LITRYN_OK);
    litryn_record_ids ids = {.next = UINT64_MAX};
    litryn_glyph_geometry_request q = {.pagination = pr.result, .ids = &ids};
    CHECK(refused(&q, LITRYN_ERROR_LIMIT) && ids.next == UINT64_MAX);
    q.ids = NULL;
    litryn_line_compose_run *run =
        (litryn_line_compose_run *)litryn_line_compose_run_at(cv, 0).record;
    if (run->shape_clusters)
    {
        /* Its clusters are read from shaping: the first's first glyph moves with its run's shift,
         * and a cluster's run is the run holding it, never one past the last. */
        const litryn_u32 saved_shift = run->glyph_shift;
        run->glyph_shift +=
            (litryn_u32)(cv->glyph_count - litryn_line_compose_cluster_at(cv, 0).first_glyph);
        CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
        run->glyph_shift = saved_shift;
    }
    else
    {
        litryn_line_compose_cluster *cl =
            cv->cluster_array
                ? (litryn_line_compose_cluster *)cv->cluster_array
                : (litryn_line_compose_cluster *)cv->pieces[0].clusters + run->own_cluster;
        litryn_line_compose_cluster saved_cluster = cl[0];
        cl[0].first_glyph = (litryn_u32)cv->glyph_count;
        CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
        cl[0] = saved_cluster;
        cl[0].run = (litryn_u32)cv->run_count;
        CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
        cl[0] = saved_cluster;
    }
    litryn_line_compose_visual_cluster *visual =
        (litryn_line_compose_visual_cluster *)cv->visual_clusters;
    litryn_u32 saved_visual = visual[0].cluster;
    visual[0].cluster = visual[1].cluster;
    CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
    visual[0].cluster = saved_visual;
    litryn_pagination_view pv;
    CHECK(litryn_pagination_get(pr.result, &pv) == LITRYN_OK);
    litryn_pagination_line *pl = (litryn_pagination_line *)pv.lines;
    size_t saved_line = pl[0].input_line;
    pl[0].input_line = pv.line_count;
    CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
    pl[0].input_line = saved_line;
    CHECK(c->ev.adjustment_count && c->tv.adjustment_count && c->jv.adjustment_count);
    litryn_font_expansion_adjustment *ea = (litryn_font_expansion_adjustment *)c->ev.adjustments;
    litryn_font_expansion_adjustment saved_e = ea[0];
    ea[0].scale_denominator = 0;
    CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
    ea[0] = saved_e;
    ++ea[0].cluster_count;
    CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
    ea[0] = saved_e;
    ++ea[0].advance_delta;
    CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
    ea[0] = saved_e;
    ++ea[0].measurement_fragment;
    CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
    /* Even a matching opportunity cannot put the adjustment in another fragment. */
    CHECK(c->ev.opportunities && ea[0].opportunity < c->ev.opportunity_count);
    litryn_font_expansion_opportunity *op =
        (litryn_font_expansion_opportunity *)c->ev.opportunities + ea[0].opportunity;
    const size_t fragment = op->measurement_fragment;
    op->measurement_fragment = ea[0].measurement_fragment;
    CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
    op->measurement_fragment = fragment;
    ea[0] = saved_e;
    ea[0].scale_numerator = UINT64_MAX;
    ea[0].scale_denominator = 1;
    CHECK(refused(&q, LITRYN_ERROR_LIMIT));
    ea[0] = saved_e;
    if (c->ev.adjustment_count > 1)
    {
        litryn_font_expansion_adjustment second = ea[1];
        ea[1] = ea[0];
        CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
        ea[1] = second;
    }
    litryn_tracking_adjustment *ta = (litryn_tracking_adjustment *)c->tv.adjustments;
    litryn_tracking_adjustment saved_t = ta[0];
    ta[0].right_cluster = ta[0].left_cluster;
    CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
    ta[0] = saved_t;
    if (c->tv.adjustment_count > 1)
    {
        litryn_tracking_adjustment other = ta[1];
        ta[1] = ta[0];
        CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
        ta[1] = other;
    }
    litryn_spacing_adjustment *sa = (litryn_spacing_adjustment *)c->jv.adjustments;
    bool saw = false;
    for (size_t i = 0; i < c->jv.adjustment_count; ++i)
    {
        if (sa[i].kind != LITRYN_SPACING_LINE_END_SUPPRESSION)
            continue;
        saw = true;
        litryn_spacing_adjustment old = sa[i];
        ++sa[i].measurement_fragment;
        CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
        sa[i] = old;
        ++sa[i].advance_delta;
        CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
        sa[i] = old;
        sa[i].cluster = 0;
        CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
        sa[i] = old;
    }
    CHECK(saw);
    litryn_pagination_destroy(pr.result);
    litryn_block_layout_destroy(br.result);
    puts("glyph geometry malformed ranges/identities/ratios/adjacency and overflow atomic");
    return true;
}

static bool signed_ratio(void)
{
    for (int64_t x = -40; x <= 40; ++x)
        for (uint64_t n = 0; n < 11; ++n)
            for (uint64_t d = 1; d < 11; ++d)
            {
                int64_t out = 0;
                CHECK(litryn_layout_scale_ratio(x, n, d, &out) == LITRYN_OK);
                CHECK(out == geometry_round(x, n, d));
            }
    int64_t out = 71;
    CHECK(litryn_layout_scale_ratio(INT64_MIN, 1, 1, &out) == LITRYN_OK && out == INT64_MIN);
    CHECK(litryn_layout_scale_ratio(INT64_MAX, 1, 1, &out) == LITRYN_OK && out == INT64_MAX);
    CHECK(litryn_layout_scale_ratio(INT64_MIN, 2, 1, &out) == LITRYN_ERROR_LIMIT &&
          out == INT64_MAX);
    CHECK(litryn_layout_scale_ratio(INT64_MAX, UINT64_MAX, UINT64_MAX, &out) == LITRYN_OK &&
          out == INT64_MAX);
    CHECK(litryn_layout_scale_ratio(1, 1, 0, &out) == LITRYN_ERROR_INVALID_ARGUMENT &&
          out == INT64_MAX);
    return true;
}

static bool signed_fixtures(void)
{
    for (unsigned mode = 0; mode < 10; ++mode)
    {
        setup s = {0};
        backend b = {.upem = 4,
                     .negative = mode == 0,
                     .nonmonotonic = mode == 1,
                     .multiple = mode == 2,
                     .empty = mode == 3,
                     .combined = mode == 4,
                     .zero = mode == 5};
        const char *text = mode == 6   ? "ab\\space()cd"
                           : mode == 7 ? "אבג דהו"
                           : mode == 9 ? "a b c"
                                       : "abcde f";
        CHECK(
            prepare(&s, text, 0, &b, mode >= 6 ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report cr;
        litryn_line_compose_view cv;
        if (mode == 9)
            CHECK(planned(&s, &b, 4, 1, &cr, &cv));
        else if (mode == 6)
            CHECK(planned(&s, &b, 3, 9, &cr, &cv));
        else
            CHECK(compose(&s, &b, mode == 8 ? 9 : 100, &cr, &cv));
        /* Test shaper y/offset variation does not change the lower x measures. */
        for (size_t g = 0; g < cv.glyph_count; ++g)
        {
            litryn_typesetting_glyph *glyph =
                (litryn_typesetting_glyph *)litryn_line_compose_glyphs(&cv, g);
            glyph->x_offset = g % 2 ? -3 : 7;
            glyph->y_offset = g % 2 ? 5 : -9;
            glyph->y_advance = g % 3 ? 2 : -3;
        }
        chain c = {0};
        CHECK(derive(cr.result, true, &c));
        if (mode == 9)
            CHECK(c.jv.lines[0].applied_adjustment < 0 && c.ev.lines[0].applied_expansion < 0 &&
                  c.tv.lines[0].applied_tracking < 0);
        CHECK(inspect_geometry(&c, &cv));
        if (mode == 6)
        {
            CHECK(c.g.work.final_runs_examined > c.g.work.measurement_fragments);
            litryn_line_compose_run *runs = (litryn_line_compose_run *)cv.runs;
            litryn_typesetting_face saved = runs[1].face;
            runs[1].face.value++;
            litryn_block_layout_report br;
            litryn_block_layout_request bq = {.geometry = c.g.result};
            CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
            litryn_pagination_report pr;
            litryn_pagination_request pq = {.layout = br.result, .page_block_extent = 100};
            CHECK(litryn_pagination_build(litryn_allocator_system(), &pq, &pr) == LITRYN_OK);
            litryn_glyph_geometry_request q = {.pagination = pr.result};
            CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
            runs[1].face = saved;
            litryn_pagination_destroy(pr.result);
            litryn_block_layout_destroy(br.result);
        }
        release(&c);
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    return true;
}

typedef struct optical_case
{
    litryn_layout_unit left, right;
    bool justify;
} optical_case;

static litryn_result fit_edges(void *user, const litryn_optical_fitting_request *q,
                               litryn_optical_fitting_allowance *out)
{
    const optical_case *c = user;
    const bool empty = !litryn_line_compose_line_at(q->composition, q->line).visual_cluster_count;
    *out = (litryn_optical_fitting_allowance){
        .left = empty ? 0 : c->left, .right = empty ? 0 : c->right, .justify = c->justify};
    return LITRYN_OK;
}

static litryn_result final_edges(void *user, const litryn_margin_protrusion_policy_request *q,
                                 litryn_margin_protrusion_limit *out)
{
    const optical_case *c = user;
    *out = (litryn_margin_protrusion_limit){
        .enabled = true,
        .amount = q->geometry.side == LITRYN_MARGIN_PROTRUSION_LEFT ? c->left : c->right};
    return LITRYN_OK;
}

static bool optical_origins(void)
{
    for (unsigned row = 0; row < 7; ++row)
    {
        setup s = {0};
        backend backend_state = {.concat = true};
        const bool rtl = row == 3;
        CHECK(prepare(&s, row == 6 ? "" : "a b c", 0, &backend_state,
                      rtl ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report composed;
        litryn_line_compose_view cv;
        if (row == 6)
            CHECK(compose(&s, &backend_state, 100, &composed, &cv));
        else
            CHECK(planned(&s, &backend_state, 4, row == 4 ? 1 : 100, &composed, &cv));
        optical_case optical_state = {row == 5 ? 0 : 2, row == 5 ? 0 : 3, row != 2 && row != 3};
        int64_t cap = row == 1 ? 73 : row == 0 ? 75 : 0;
        chain c = {0};
        const litryn_justification_request jq = {.composition = composed.result,
                                                 .policy = cap ? spaces : NULL,
                                                 .policy_user = &cap,
                                                 .fitting = fit_edges,
                                                 .fitting_user = &optical_state};
        CHECK(litryn_justification_build(litryn_allocator_system(), &jq, &c.j) == LITRYN_OK &&
              c.j.result);
        CHECK(litryn_justification_get(c.j.result, &c.jv) == LITRYN_OK);
        CHECK(litryn_font_expansion_build(
                  litryn_allocator_system(),
                  &(litryn_font_expansion_request){.justification = c.j.result},
                  &c.e) == LITRYN_OK);
        CHECK(litryn_tracking_build(litryn_allocator_system(),
                                    &(litryn_tracking_request){.expansion = c.e.result},
                                    &c.t) == LITRYN_OK);
        CHECK(litryn_margin_protrusion_build(
                  litryn_allocator_system(),
                  &(litryn_margin_protrusion_request){
                      .tracking = c.t.result, .policy = final_edges, .policy_user = &optical_state},
                  &c.p) == LITRYN_OK &&
              c.p.result);
        CHECK(litryn_line_geometry_build(litryn_allocator_system(),
                                         &(litryn_line_geometry_request){.protrusion = c.p.result,
                                                                         .font_metrics = metrics,
                                                                         .font_metrics_user = &c,
                                                                         .strut = strut,
                                                                         .strut_user = &c},
                                         &c.g) == LITRYN_OK &&
              c.g.result);
        litryn_block_layout_report blocks;
        CHECK(litryn_block_layout_build(litryn_allocator_system(),
                                        &(litryn_block_layout_request){.geometry = c.g.result},
                                        &blocks) == LITRYN_OK);
        litryn_pagination_report pages;
        CHECK(litryn_pagination_build(
                  litryn_allocator_system(),
                  &(litryn_pagination_request){.layout = blocks.result, .page_block_extent = 1000},
                  &pages) == LITRYN_OK);
        litryn_glyph_geometry_report glyphs;
        CHECK(litryn_glyph_geometry_build(
                  litryn_allocator_system(),
                  &(litryn_glyph_geometry_request){.pagination = pages.result},
                  &glyphs) == LITRYN_OK);
        litryn_glyph_geometry_view v;
        CHECK(litryn_glyph_geometry_get(glyphs.result, &v) == LITRYN_OK);
        if (row < 2)
        {
            CHECK(c.jv.lines[0].target_advance == 105 &&
                  c.jv.lines[0].final_advance == (row ? 103 : 105));
            CHECK(c.jv.lines[0].residual == (row ? 2 : 0));
            CHECK(v.lines[0].inline_origin == -2 &&
                  v.lines[0].optical_inline_advance == (row ? 98 : 100));
            CHECK(v.lines[1].inline_origin == -2 && v.lines[1].logical_inline_advance == 10);
        }
        if (row == 2)
            CHECK(v.lines[0].inline_origin == -2 && c.jv.lines[0].target_advance == 102);
        if (row == 3)
        {
            CHECK(v.lines[0].inline_origin == 73 && c.jv.lines[0].target_advance == 103);
            CHECK(v.lines[1].inline_origin == 93 &&
                  v.lines[1].inline_origin + v.lines[1].logical_inline_advance - 3 == 100);
        }
        if (row == 4)
            CHECK(v.lines[0].inline_origin == -2 && c.jv.lines[0].overfull &&
                  c.jv.lines[0].residual == -24);
        if (row == 5)
            CHECK(v.lines[0].inline_origin == 0 && c.jv.lines[0].target_advance == 100);
        for (size_t i = 0; i < v.line_count; ++i)
        {
            if (v.lines[i].cluster_count)
                CHECK(geometry_cluster(&v, v.lines[i].first_cluster).inline_start ==
                      v.lines[i].inline_origin);
            else
                CHECK(v.lines[i].inline_origin == 0);
        }
        litryn_glyph_geometry_destroy(glyphs.result);
        litryn_pagination_destroy(pages.result);
        litryn_block_layout_destroy(blocks.result);
        release(&c);
        litryn_line_compose_destroy(composed.result);
        cleanup(&s);
    }
    return true;
}

static bool logical_start(void)
{
    const char *text[] = {"abc", "אבג", "a", ""};
    for (size_t direction = 0; direction < 2; ++direction)
    {
        for (size_t sample = 0; sample < 4; ++sample)
        {
            setup s = {0};
            backend backend_state = {.concat = true};
            CHECK(prepare(&s, text[sample], 0, &backend_state,
                          direction ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR));
            litryn_line_compose_report composed;
            litryn_line_compose_view cv;
            CHECK(compose(&s, &backend_state, 100, &composed, &cv));
            chain c = {0};
            CHECK(derive(composed.result, false, &c));
            litryn_block_layout_report blocks;
            CHECK(litryn_block_layout_build(litryn_allocator_system(),
                                            &(litryn_block_layout_request){.geometry = c.g.result},
                                            &blocks) == LITRYN_OK);
            litryn_pagination_report pages;
            CHECK(litryn_pagination_build(litryn_allocator_system(),
                                          &(litryn_pagination_request){.layout = blocks.result,
                                                                       .page_block_extent = 1000},
                                          &pages) == LITRYN_OK);
            litryn_glyph_geometry_report old;
            litryn_glyph_geometry_report aligned;
            CHECK(litryn_glyph_geometry_build(
                      litryn_allocator_system(),
                      &(litryn_glyph_geometry_request){.pagination = pages.result},
                      &old) == LITRYN_OK);
            CHECK(
                litryn_glyph_geometry_build(litryn_allocator_system(),
                                            &(litryn_glyph_geometry_request){
                                                .pagination = pages.result, .logical_start = true},
                                            &aligned) == LITRYN_OK);
            litryn_glyph_geometry_view a;
            litryn_glyph_geometry_view b;
            CHECK(litryn_glyph_geometry_get(old.result, &a) == LITRYN_OK);
            CHECK(litryn_glyph_geometry_get(aligned.result, &b) == LITRYN_OK);
            CHECK(a.line_count == b.line_count && a.glyph_count == b.glyph_count);
            for (size_t line = 0; line < a.line_count; ++line)
            {
                const litryn_layout_unit offset =
                    direction ? 100 - a.lines[line].logical_inline_advance : 0;
                CHECK(a.lines[line].inline_origin == 0 && b.lines[line].inline_origin == offset);
                CHECK(a.lines[line].logical_inline_advance == b.lines[line].logical_inline_advance);
                CHECK(a.lines[line].optical_inline_advance == b.lines[line].optical_inline_advance);
                for (size_t j = a.lines[line].first_cluster;
                     j < a.lines[line].first_cluster + a.lines[line].cluster_count; ++j)
                {
                    CHECK(geometry_cluster(&b, j).inline_start ==
                          geometry_cluster(&a, j).inline_start + offset);
                    CHECK(geometry_cluster(&b, j).inline_end ==
                          geometry_cluster(&a, j).inline_end + offset);
                    CHECK(geometry_cluster(&b, j).shape_advance ==
                          geometry_cluster(&a, j).shape_advance);
                }
                for (size_t j = a.lines[line].first_glyph;
                     j < a.lines[line].first_glyph + a.lines[line].glyph_count; ++j)
                {
                    CHECK(geometry_glyph(&b, j).inline_origin ==
                          geometry_glyph(&a, j).inline_origin + offset);
                    CHECK(geometry_glyph(&b, j).inline_advance ==
                          geometry_glyph(&a, j).inline_advance);
                    CHECK(geometry_glyph(&b, j).block_origin == geometry_glyph(&a, j).block_origin);
                }
            }
            litryn_glyph_geometry_destroy(aligned.result);
            litryn_glyph_geometry_destroy(old.result);
            litryn_pagination_destroy(pages.result);
            litryn_block_layout_destroy(blocks.result);
            release(&c);
            litryn_line_compose_destroy(composed.result);
            cleanup(&s);
        }
    }
    return true;
}

static bool fixtures(void)
{
    const char *texts[] = {"", "abc", "a b c", "אבג דהו", "abc אבג", "\\newline()\\newline()",
                           "ab­", "a \\format(font-family: \"Other\", font-size: 2em){b}",
                           /* Fixed letter spacing (LANGUAGE §6) of a size of one unit: mixed
                            * runs, a word space, a right-to-left run, a negative amount, a run
                            * ending its line, a soft hyphen. */
                           "ab \\format(tracking: 1em){cd ef} g",
                           "\\format(tracking: 1em){אבג דהו}",
                           "\\format(font-size: 10em, tracking: -0.1em){abc def}",
                           ("\\format(font-size: 3em, tracking: 1em / 3){abc} "
                            "\\format(font-size: 8em, tracking: 0.125em){ab­}")};
    const litryn_layout_unit tracked_widths[] = {60, 60, 350, 70};
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 2, .alternate_faces = true};
        if (i == 6)
        {
            b.policy_kind = 1;
            b.mark_advance = 50;
        }
        CHECK(prepare(&s, texts[i], 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report cr;
        litryn_line_compose_view cv;
        if (i == 2)
            CHECK(planned(&s, &b, 4, 100, &cr, &cv));
        else
            CHECK(compose(&s, &b, i == 6 ? 10 : i >= 8 ? tracked_widths[i - 8] : 100, &cr, &cv));
        litryn_syntax_tree_destroy(s.f.syntax);
        s.f.syntax = NULL;
        litryn_token_stream_destroy(s.f.tokens);
        s.f.tokens = NULL;
        litryn_source_destroy(s.f.source);
        s.f.source = NULL;
        for (unsigned adjusted = 0; adjusted < 2; ++adjusted)
        {
            chain c = {0};
            CHECK(derive(cr.result, adjusted != 0, &c));
            printf("geometry fixture %zu adjusted %u\n", i, adjusted);
            CHECK(inspect_geometry(&c, &cv));
            if (i == 2 && adjusted)
                CHECK(malformed(&c, &cv));
            release(&c);
        }
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    CHECK(fixed_seen && fixed_rtl_seen);
    printf("glyph geometry fixed letter spacing clusters=%zu rtl=%zu\n", fixed_seen,
           fixed_rtl_seen);
    return true;
}

static litryn_result generated_font(void *user, const litryn_typesetting_font_request *q,
                                    litryn_typesetting_font *out)
{
    litryn_result status = font(user, q, out);
    if (status == LITRYN_OK && q->display_scalars && q->scalar_count &&
        q->display_scalars[0].value == 0x2010)
        out->face.value = 2;
    return status;
}

static bool generated_geometry(void)
{
    for (unsigned kind = 0; kind < 3; ++kind)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 2, .policy_kind = kind == 1 ? 4 : 0};
        CHECK(prepare(&s, "ab­cd", 0, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_request cq = request(&s, &b, 15);
        if (kind == 2)
            cq.resolve_font = generated_font;
        litryn_line_compose_report cr;
        litryn_line_compose_view cv;
        CHECK(litryn_line_compose_build(litryn_allocator_system(), &cq, &cr) == LITRYN_OK &&
              cr.result);
        CHECK(litryn_line_compose_get(cr.result, &cv) == LITRYN_OK);
        bool replacement = false, fallback = false;
        for (size_t i = 0; i < cv.mapping_count; ++i)
            replacement |= cv.mappings[i].origin == LITRYN_LINE_DISCRETIONARY_REPLACEMENT;
        for (size_t i = 0; i < cv.run_count; ++i)
            fallback |= cv.runs[i].face.value == 2;
        if (kind == 1)
            CHECK(replacement);
        if (kind == 2)
            CHECK(fallback);
        chain c = {0};
        CHECK(derive(cr.result, true, &c));
        CHECK(inspect_geometry(&c, &cv));
        release(&c);
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    return true;
}

static bool fragment_adjustments(void)
{
    setup s = {0};
    backend b = {0};
    CHECK(prepare(&s, "a \\format(font-size: 2em){b} c d", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(planned(&s, &b, 6, 100, &cr, &cv));
    chain c = {0};
    CHECK(derive(cr.result, true, &c));
    CHECK(c.ev.adjustment_count > 1);
    CHECK(malformed(&c, &cv));
    CHECK(inspect_geometry(&c, &cv));
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    return true;
}

/* Pack the same input again, with one fact changed in the negative cases. A record
 * with turned draws cannot lend a later layout a line, even with identical bytes. */
static bool packed_equal(const litryn_run_record *run, litryn_run_scratch *s)
{
    litryn_run_record *other = NULL;
    const bool same = litryn_run_record_pack(s->allocator, s, &other) == LITRYN_OK &&
                      litryn_run_record_equal(run, other) &&
                      !litryn_run_line_equal(run, 0, other, 0);
    litryn_run_record_drop(other);
    return same;
}

/* An object's cluster can carry a rule pair. Both glyphs must be available
 * in the composition even when neither turns out to be a rule. */
static bool object_glyphs(void)
{
    const litryn_line_compose_run run = {.object = true, .glyph_count = 2, .cluster_count = 1};
    const litryn_line_compose_cluster cluster = {.glyph_count = 2};
    const litryn_typesetting_glyph glyphs[2] = {0};
    litryn_line_compose_view c = {.run_count = 1,
                                  .runs = &run,
                                  .cluster_count = 1,
                                  .cluster_array = &cluster,
                                  .glyph_count = 1,
                                  .glyph_array = glyphs};
    litryn_text_display_cluster placed = {0};
    litryn_run_scratch scratch = {
        .clusters = &placed, .cluster_count = 1, .line_count = 1, .lines = {{.cluster_count = 1}}};
    const litryn_run_paint paint = {0};
    const litryn_run_spans spans = {0};
    CHECK(litryn_run_decorate(&scratch, &c, &paint, &spans, 0, 0, true, 0) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    c.glyph_count = 2;
    CHECK(litryn_run_decorate(&scratch, &c, &paint, &spans, 0, 0, true, 0) == LITRYN_OK);
    c.glyph_array = NULL;
    CHECK(litryn_run_decorate(&scratch, &c, &paint, &spans, 0, 0, true, 0) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    return true;
}

/* Place two lines on different pages. Compare fields with the original relative
 * input plus independently chosen bases, including negative line distances. */
static bool glyph_runs_round_trip(void)
{
    enum
    {
        CLUSTERS = 6,
        GLYPHS = 300
    };

    static litryn_text_display_cluster clusters[2 * CLUSTERS];
    static litryn_text_draw draws[2 * GLYPHS];
    static litryn_text_draw_style styles[GLYPHS];
    test_allocator_state memory = {0};
    litryn_run_scratch s = {.allocator = test_allocator_make(&memory),
                            .clusters = clusters,
                            .draws = draws,
                            .styles = styles,
                            .cluster_count = 2 * CLUSTERS,
                            .draw_count = 2 * GLYPHS,
                            .style_count = GLYPHS,
                            .line_count = 2,
                            .single = true};
    const litryn_run_bases bases = {.source_cluster = 20000,
                                    .source_glyph = 90000,
                                    .mapping = 100,
                                    .text = 900,
                                    .logical = 400};
    const litryn_run_place place[2] = {{.page = 3,
                                        .line = 40,
                                        .first_cluster = 500,
                                        .first_draw = 7000,
                                        .first_style = 10,
                                        .inline_origin = INT64_C(5) << 32,
                                        .baseline = INT64_C(9) << 32,
                                        .bases = bases},
                                       {.page = 4,
                                        .line = 41,
                                        .first_cluster = 506,
                                        .first_draw = 7000 + GLYPHS,
                                        .first_style = 3,
                                        .inline_origin = -(INT64_C(3) << 32),
                                        .baseline = INT64_C(2) << 32,
                                        .bases = bases}};
    for (litryn_u32 l = 0; l < 2; ++l)
    {
        s.lines[l] = (litryn_run_line){.first_cluster = l * CLUSTERS,
                                       .cluster_count = CLUSTERS,
                                       .first_draw = l * GLYPHS,
                                       .draw_count = GLYPHS,
                                       .source_cluster = (int32_t)l * 10,
                                       .source_glyph = (int32_t)l * GLYPHS,
                                       .mapping = (int32_t)l * 7,
                                       .logical = -(int32_t)l * 9,
                                       .text = (int32_t)l * 20,
                                       .last_style = GLYPHS - 1};
        litryn_text_display_cluster *line = clusters + l * CLUSTERS;
        for (litryn_u32 c = 0; c < CLUSTERS; ++c)
        {
            const int64_t start = (int64_t)c * 1000 - 20;
            line[c] = (litryn_text_display_cluster){
                .geometry = {.inline_start = start,
                             .shape_advance = 880,
                             .inline_end = start + 880,
                             .source_cluster = c,
                             .visual_ordinal = c,
                             .first_glyph = c,
                             .glyph_count = c == CLUSTERS - 1 ? GLYPHS - c : 1,
                             .suppressed = c == 1,
                             .display_empty = c == 2},
                .logical_start = c * 3,
                .logical_length = 3,
                .first_mapping = c,
                .mapping_count = 1,
                .text_start = c * 2,
                .text_length = 2,
                .level = (unsigned char)l,
                .direction = l ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR};
        }
        /* Two spacing records, both shared by the next line. */
        line[0].geometry.word_space_delta = -7;
        line[0].geometry.inline_end -= 7;
        litryn_glyph_geometry_cluster *spaced = &line[3].geometry;
        spaced->word_space_delta = 11;
        spaced->tracking_delta = -12;
        spaced->fixed_tracking = 13;
        spaced->desired_word_space = 14;
        spaced->desired_letter_spacing = 15;
        spaced->math_glue_delta = -16;
        spaced->inline_end += 25;
        line[4].geometry.inline_start = INT64_C(1) << 45;
        line[4].geometry.shape_advance = INT64_C(1) << 33;
        line[4].geometry.inline_end =
            line[4].geometry.inline_start + line[4].geometry.shape_advance;
        line[5].geometry.visual_ordinal = 70000;
        line[5].geometry.tracking_delta = 3;
        line[5].geometry.inline_end += 3;
        litryn_text_draw *row = draws + l * GLYPHS;
        for (litryn_u32 g = 0; g < GLYPHS; ++g)
        {
            const litryn_u32 cluster = g < CLUSTERS ? g : CLUSTERS - 1;
            row[g] = (litryn_text_draw){.style = g,
                                        .geometry = {.face = {UINT64_C(0x100000000) + g},
                                                     .inline_origin = (int64_t)g * 77 - 5,
                                                     .block_origin = -(int64_t)g,
                                                     .inline_advance = 600 + (int64_t)g,
                                                     .block_advance = -(int64_t)g,
                                                     .horizontal_scale_numerator = g + 1,
                                                     .horizontal_scale_denominator = 1,
                                                     .source_glyph = g,
                                                     .source_cluster = cluster,
                                                     .cluster = cluster,
                                                     .glyph = g * 3}};
            styles[g] = (litryn_text_draw_style){.axes = {1, g, -(int64_t)g, 1},
                                                 .place = {g, -7},
                                                 .anchor = {INT64_MIN + g, INT64_MAX}};
        }
        row[1].geometry.block_origin = -(INT64_C(1) << 41);
        row[2].geometry.inline_advance = INT64_C(1) << 40;
        row[3].geometry.horizontal_scale_denominator = UINT64_MAX;
    }
    litryn_run_record *run = NULL;
    /* Exercise every allocation before an unlisted run succeeds. */
    for (size_t fail = 1;; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        const litryn_result result = litryn_run_record_pack(s.allocator, &s, &run);
        if (result == LITRYN_OK)
        {
            break;
        }
        CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY && !run &&
              memory.attempts == memory.fail_on_attempt);
        litryn_run_uses_release(&s.uses);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    memory.fail_on_attempt = 0;
    CHECK(run->line_count == 2 && run->wide_cluster_count == 4 && run->spacing_count == 2 &&
          run->unlisted && !run->use_count && run->face_count == LITRYN_RUN_TABLE &&
          run->scale_count == LITRYN_RUN_TABLE &&
          run->wide_draw_count == 2 * (GLYPHS - LITRYN_RUN_TABLE) && !run->names[0] &&
          !run->names[1] && packed_equal(run, &s));
    ++draws[GLYPHS + 3].geometry.inline_advance;
    CHECK(!packed_equal(run, &s));
    --draws[GLYPHS + 3].geometry.inline_advance;
    ++styles[1].place[0];
    CHECK(!packed_equal(run, &s));
    --styles[1].place[0];
    for (size_t l = 0; l < 2; ++l)
    {
        const litryn_run_place *at = &place[l];
        for (size_t c = 0; c < CLUSTERS; ++c)
        {
            const litryn_text_display_cluster x = litryn_run_cluster_at(run, l, c, at);
            const litryn_text_display_cluster *y = &clusters[l * CLUSTERS + c];
            const litryn_glyph_geometry_cluster *a = &x.geometry, *b = &y->geometry;
            CHECK(a->inline_start == b->inline_start + at->inline_origin &&
                  a->inline_end == b->inline_end + at->inline_origin &&
                  a->shape_advance == b->shape_advance &&
                  a->word_space_delta == b->word_space_delta &&
                  a->tracking_delta == b->tracking_delta &&
                  a->fixed_tracking == b->fixed_tracking &&
                  a->desired_word_space == b->desired_word_space &&
                  a->desired_letter_spacing == b->desired_letter_spacing &&
                  a->math_glue_delta == b->math_glue_delta &&
                  a->source_cluster == 20000 + 10 * l + c && a->page == at->page &&
                  a->line == at->line && a->visual_ordinal == b->visual_ordinal &&
                  a->first_glyph == at->first_draw + c && a->glyph_count == b->glyph_count &&
                  a->suppressed == b->suppressed && a->display_empty == b->display_empty);
            CHECK(x.logical_start == 400 - 9 * l + 3 * c && x.logical_length == 3 &&
                  x.text_start == 900 + 20 * l + 2 * c && x.text_length == 2 &&
                  x.first_mapping == 100 + 7 * l + c && x.mapping_count == 1 && x.level == l &&
                  x.direction == y->direction);
        }
        for (size_t g = 0; g < GLYPHS; ++g)
        {
            const litryn_text_draw d = litryn_run_draw_at(run, l, g, at);
            const litryn_glyph_geometry_glyph x = d.geometry;
            const litryn_glyph_geometry_glyph *y = &draws[l * GLYPHS + g].geometry;
            CHECK(x.face.value == y->face.value &&
                  x.inline_origin == y->inline_origin + at->inline_origin &&
                  x.block_origin == y->block_origin + at->baseline &&
                  x.inline_advance == y->inline_advance && x.block_advance == y->block_advance &&
                  x.horizontal_scale_numerator == y->horizontal_scale_numerator &&
                  x.horizontal_scale_denominator == y->horizontal_scale_denominator &&
                  x.source_glyph == 90000 + GLYPHS * l + g &&
                  x.source_cluster == 20000 + 10 * l + y->source_cluster && x.page == at->page &&
                  x.line == at->line && x.cluster == at->first_cluster + y->cluster &&
                  x.glyph == y->glyph && d.style == at->first_style + g);
            const litryn_glyph_turn t = litryn_text_draw_style_turn(&run->styles[g]);
            CHECK(!memcmp(t.axes, styles[g].axes, sizeof(t.axes)) &&
                  !memcmp(t.place, styles[g].place, sizeof(t.place)) &&
                  !memcmp(t.anchor, styles[g].anchor, sizeof(t.anchor)));
        }
    }
    litryn_run_record_drop(run);
    litryn_run_uses_release(&s.uses);
    CHECK(!memory.live_count && !memory.metadata_error);
    /* Both lines name the same glyphs. A page may take their use list only once. */
    for (size_t i = 0; i < s.draw_count; ++i)
    {
        draws[i].geometry.face.value = 1;
    }
    for (size_t fail = 1; fail <= 4; ++fail)
    {
        run = NULL;
        memory.fail_on_attempt = memory.attempts + fail;
        const litryn_result made = litryn_run_record_pack(s.allocator, &s, &run);
        CHECK(fail < 4 ? made == LITRYN_ERROR_OUT_OF_MEMORY && !run : made == LITRYN_OK);
        if (run)
        {
            CHECK(!run->unlisted && run->use_count == GLYPHS);
            for (size_t g = 0; g < GLYPHS; ++g)
            {
                CHECK(run->uses[g] == (UINT64_C(1) << 32 | g * 3));
            }
            litryn_run_record_drop(run);
        }
        litryn_run_uses_release(&s.uses);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    memory.fail_on_attempt = 0;
    run = NULL;
    /* Every cluster and draw in the scratch must belong to a line. */
    s.line_count = 1;
    CHECK(litryn_run_record_pack(s.allocator, &s, &run) == LITRYN_ERROR_INVALID_ARGUMENT && !run);
    s.line_count = LITRYN_RUN_LINES + 1;
    CHECK(litryn_run_record_pack(s.allocator, &s, &run) == LITRYN_ERROR_INVALID_ARGUMENT && !run);
    s.line_count = 2;
    ++clusters[0].geometry.first_glyph;
    CHECK(litryn_run_record_pack(s.allocator, &s, &run) == LITRYN_ERROR_INVALID_ARGUMENT && !run);
    CHECK(litryn_run_uses_begin(&s.uses, SIZE_MAX) == LITRYN_ERROR_LIMIT);
    litryn_run_uses_release(&s.uses);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS glyph runs give back every record exactly and refuse what they cannot keep");
    return true;
}

static bool coordinate_limits(bool wide)
{
    setup s = {0};
    backend b = {.multiple = wide, .upem = wide ? 4u : 1u};
    CHECK(create(&s.f, "ab", 0));
    litryn_typography_request tq = request_for(&s.f);
    tq.baseline.font_size.absolute = (litryn_quantity_rational){.numerator = 1, .denominator = 1};
    litryn_typography_resolution tr;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK && tr.result);
    s.typography = tr.result;
    CHECK(finish(&s, &b, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &b, INT64_MAX, &cr, &cv));
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    litryn_block_layout_report br;
    litryn_block_layout_request bq = {.geometry = c.g.result};
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
    litryn_pagination_report pr;
    litryn_pagination_request pq = {.layout = br.result, .page_block_extent = INT64_MAX};
    CHECK(litryn_pagination_build(litryn_allocator_system(), &pq, &pr) == LITRYN_OK);
    litryn_glyph_geometry_request q = {.pagination = pr.result};
    litryn_typesetting_glyph *g1 = (litryn_typesetting_glyph *)litryn_line_compose_glyphs(&cv, 1);
    if (wide)
    {
        /* Two advances in the first cluster leave the next cluster's vertical pen beyond
         * INT32_MAX. Scaling the summed coordinate still fits. */
        CHECK(cv.cluster_count == 2 && cv.glyph_count == 4 &&
              litryn_line_compose_cluster_at(&cv, 0).first_glyph == 0 &&
              litryn_line_compose_cluster_at(&cv, 0).glyph_count == 2);
        litryn_typesetting_glyph *g0 =
            (litryn_typesetting_glyph *)litryn_line_compose_glyphs(&cv, 0);
        const int32_t first = g0->y_advance;
        const int32_t second = g1->y_advance;
        g0->y_advance = g1->y_advance = INT32_MAX;
        litryn_glyph_geometry_report r;
        litryn_glyph_geometry_view v;
        CHECK(litryn_glyph_geometry_build(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(litryn_glyph_geometry_get(r.result, &v) == LITRYN_OK);
        CHECK(geometry_oracle(&v, &cv, &c.jv, &c.ev, &c.tv, r.work.glyph_position_scales));
        litryn_glyph_geometry_destroy(r.result);
        g0->y_advance = first;
        g1->y_advance = second;
    }
    else
    {
        litryn_typesetting_glyph saved = *g1;
        g1->x_offset = INT32_MAX;
        CHECK(refused(&q, LITRYN_ERROR_LIMIT));
        *g1 = saved;
        g1->y_offset = INT32_MIN;
        CHECK(refused(&q, LITRYN_ERROR_LIMIT));
        *g1 = saved;
    }
    litryn_pagination_destroy(pr.result);
    litryn_block_layout_destroy(br.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    return true;
}

/* Supply unchanged rows to the same stop that decides which pages to build.
 * Check the complete range inventory against a fresh placement. */
typedef struct prior_rows
{
    const litryn_glyph_geometry_view *whole;
    const litryn_glyph_geometry_line *lines;
    bool alternate, agree;
    size_t asked, lines_asked;
} prior_rows;

static litryn_result supply_rows(void *user, const litryn_glyph_geometry_view *g, size_t *pages,
                                 bool *pending, litryn_glyph_geometry_prior *prior)
{
    prior_rows *t = user;
    (void)pending;
    if (g->page_count != t->whole->page_count || (!prior && g->page_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *pages = g->page_count;
    size_t at = 0;
    for (size_t p = 0; p < g->page_count; ++p)
    {
        const litryn_glyph_geometry_page *record = &g->pages[p];
        const litryn_glyph_geometry_page *whole = &t->whole->pages[p];
        size_t held = 0;
        for (; at < g->placed_count && g->placed[at].page == p; ++at)
        {
            const litryn_glyph_placed_range *r = g->placed + at;
            for (size_t k = 0; k < r->count; ++k, ++held)
            {
                if (held >= whole->line_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                const litryn_glyph_geometry_line *line = &t->whole->lines[whole->first_line + held];
                t->agree &= line->input_line == r->composition + k && line->flow == r->flow;
            }
        }
        t->agree &= held == whole->line_count && record->line_count == whole->line_count &&
                    record->first_line == whole->first_line &&
                    record->first_cluster == whole->first_cluster &&
                    record->cluster_count == whole->cluster_count &&
                    record->block_extent == whole->block_extent && record->blank == whole->blank;
        ++t->asked;
        t->lines_asked += held;
        if (!t->alternate || p % 2)
        {
            static const litryn_glyph_geometry_line empty = {0};
            prior->lines[p] = held ? t->lines + whole->first_line : &empty;
        }
    }
    return LITRYN_OK;
}

/* Verified prior rows are placed independently. Corrupt placement, cluster
 * counts and allocation failures refuse without returning a partial result. */
static bool taken_as_placed(const litryn_glyph_geometry_request *whole_q,
                            const litryn_glyph_geometry_view *whole)
{
    const litryn_glyph_geometry_work none = {0};
    const uint64_t expected = geometry_fingerprint(whole, &none);
    static litryn_glyph_geometry_line moved[512];
    CHECK(whole->line_count <= 512);
    if (whole->line_count)
    {
        memcpy(moved, whole->lines, whole->line_count * sizeof(*moved));
    }
    for (size_t mode = 0; mode < 6; ++mode)
    {
        prior_rows t = {.whole = whole, .lines = whole->lines, .agree = true};
        litryn_glyph_geometry_request q = *whole_q;
        q.stop = supply_rows;
        q.stop_user = &t;
        q.sparse = true;
        q.verify_pages = mode == 1 || mode == 3;
        if (mode == 2 || mode == 3)
        {
            if (!whole->line_count)
            {
                continue;
            }
            moved[0].inline_origin = whole->lines[0].inline_origin + 1;
            t.lines = moved;
        }
        if (mode == 4)
        {
            if (!whole->line_count)
            {
                continue;
            }
            moved[0].inline_origin = whole->lines[0].inline_origin;
            moved[0].cluster_count = whole->lines[0].cluster_count + 1;
            t.lines = moved;
        }
        if (mode == 5)
        {
            /* The odd pages' records named: taken as reuse takes them, unbuilt. */
            t.alternate = true;
        }
        test_allocator_state a = {0};
        litryn_glyph_geometry_report r;
        const litryn_result s = litryn_glyph_geometry_build(test_allocator_make(&a), &q, &r);
        if (mode == 3 || mode == 4)
        {
            CHECK(s == LITRYN_ERROR_INVALID_ARGUMENT && !a.live_count && !a.metadata_error);
            moved[0] = whole->lines[0];
            continue;
        }
        CHECK(s == LITRYN_OK && t.agree && t.asked == whole->page_count &&
              t.lines_asked == whole->line_count);
        litryn_glyph_geometry_view v;
        CHECK(litryn_glyph_geometry_get(r.result, &v) == LITRYN_OK);
        CHECK(r.work.taken_pages == (q.verify_pages ? 0
                                     : t.alternate  ? whole->page_count / 2
                                                    : whole->page_count));
        if (mode == 2)
        {
            /* Taken, never placed: it stands where it was taken from. */
            CHECK(v.lines[0].inline_origin == whole->lines[0].inline_origin + 1);
            moved[0] = whole->lines[0];
        }
        else if (mode == 5)
        {
            for (size_t p = 0; p < v.page_count; ++p)
            {
                CHECK(v.pages[p].held == (p % 2 != 0) &&
                      v.pages[p].cluster_count == whole->pages[p].cluster_count);
            }
        }
        else
        {
            if (q.verify_pages)
            {
                CHECK(geometry_fingerprint(&v, &none) == expected);
                /* Every page was held. The independently built records must
                 * stay out of the sequence the next layout will read. */
                const litryn_driver_sequence *runs = litryn_glyph_geometry_runs(r.result);
                for (size_t k = 0; k < litryn_driver_sequence_count(runs); ++k)
                {
                    litryn_driver_chunk chunk;
                    CHECK(litryn_driver_sequence_chunk(runs, k, &chunk) == LITRYN_OK &&
                          !chunk.record);
                }
            }
            for (size_t li = 0; li < v.line_count; ++li)
            {
                CHECK(litryn_glyph_geometry_line_equal(v.lines + li, whole->lines + li));
            }
            const size_t attempts = a.attempts;
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                test_allocator_state failed = {.fail_on_attempt = fail};
                litryn_glyph_geometry_report out = r;
                CHECK(litryn_glyph_geometry_build(test_allocator_make(&failed), &q, &out) ==
                          LITRYN_ERROR_OUT_OF_MEMORY &&
                      !memcmp(&out, &r, sizeof(out)) && !failed.live_count &&
                      !failed.metadata_error);
            }
        }
        litryn_glyph_geometry_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
    }
    return true;
}

static bool long_and_locality(void)
{
    const size_t counts[] = {0, 100, 1000, 4096};
    uint64_t same = 0;
    size_t attempts = 0;
    for (size_t mode = 0; mode < 4; ++mode)
    {
        char text[40000];
        size_t at = 0;
        size_t n = counts[mode];
        for (size_t i = 0; i < n; ++i)
        {
            const char *part = mode == 3 ? "abc\n\n" : "other\n\n";
            size_t len = strlen(part);
            memcpy(text + at, part, len);
            at += len;
        }
        if (mode == 3)
            at -= 2;
        else
        {
            memcpy(text + at, "target", 6);
            at += 6;
        }
        text[at] = 0;
        setup s = {0};
        backend b = {.multiple = true};
        CHECK(create(&s.f, text, 0));
        litryn_typography_request tq = request_for(&s.f);
        litryn_typography_edge path = {.index = n};
        if (mode != 3)
        {
            tq.path = &path;
            tq.path_length = 1;
        }
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        s.typography = tr.result;
        CHECK(finish(&s, &b, LITRYN_TYPESETTING_LTR));
        litryn_line_compose_report cr;
        litryn_line_compose_view cv;
        CHECK(compose(&s, &b, 100, &cr, &cv));
        chain c = {0};
        CHECK(derive(cr.result, false, &c));
        litryn_block_layout_report br;
        litryn_block_layout_request bq = {.geometry = c.g.result};
        CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
        litryn_pagination_report pr;
        litryn_pagination_request pq = {.layout = br.result, .page_block_extent = 100};
        CHECK(litryn_pagination_build(litryn_allocator_system(), &pq, &pr) == LITRYN_OK);
        litryn_glyph_geometry_request q = {.pagination = pr.result};
        litryn_glyph_geometry_report r;
        test_allocator_state a = {0};
        CHECK(litryn_glyph_geometry_build(test_allocator_make(&a), &q, &r) == LITRYN_OK);
        litryn_glyph_geometry_view v;
        CHECK(litryn_glyph_geometry_get(r.result, &v) == LITRYN_OK);
        uint64_t h = geometry_fingerprint(&v, &r.work);
        if (mode == 1)
        {
            CHECK(taken_as_placed(&q, &v));
        }
        if (!mode)
        {
            same = h;
            attempts = a.attempts;
        }
        if (mode < 3)
            CHECK(h == same && a.attempts == attempts);
        else
        {
            CHECK(v.page_count > 2 && r.work.run_seeks == 2);
            CHECK(r.work.lines == 4096 && r.work.visual_clusters == 12288 &&
                  r.work.glyphs == 24576 && r.work.measurement_fragments == 4096);
            CHECK(r.work.measurement_glyph_reads == r.work.glyphs);
            CHECK(r.work.cluster_reads == r.work.visual_clusters);
            CHECK(cv.run_count == r.work.lines && r.work.baseline_calculations == cv.run_count);
            /* Every glyph advances in x only, with neither offset. */
            CHECK(r.work.glyph_position_scales == r.work.glyphs);
            CHECK(r.work.peak_clusters_per_line == 3 && r.work.peak_glyphs_per_line == 6);
        }
        printf("glyph geometry locality/long=%zu pages=%zu lines=%zu clusters=%zu glyphs=%zu "
               "fragments=%zu allocations=%zu fingerprint=%016llx\n",
               n, r.work.pages, r.work.lines, r.work.visual_clusters, r.work.glyphs,
               r.work.measurement_fragments, a.attempts, (unsigned long long)h);
        suite = hash(suite, h);
        litryn_glyph_geometry_destroy(r.result);
        CHECK(!a.live_count && !a.metadata_error);
        litryn_pagination_destroy(pr.result);
        litryn_block_layout_destroy(br.result);
        release(&c);
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    return true;
}

#ifdef LITRYN_TEST_HARFBUZZ
#include "harfbuzz_trace.h"
#include "typesetting_harfbuzz.h"

static litryn_result hb_resolve(void *user, const litryn_typesetting_font_request *q,
                                litryn_typesetting_font *out)
{
    (void)q;
    *out = (litryn_typesetting_font){.found = true, .face = {.value = 1}, .token = user};
    return LITRYN_OK;
}

static hb_bool_t hb_nominal(hb_font_t *f, void *data, hb_codepoint_t cp, hb_codepoint_t *glyph,
                            void *user)
{
    (void)f;
    (void)data;
    (void)user;
    *glyph = cp;
    return true;
}

static hb_position_t hb_advance(hb_font_t *f, void *data, hb_codepoint_t glyph, void *user)
{
    (void)data;
    (void)glyph;
    (void)user;
    int x;
    int y;
    hb_font_get_scale(f, &x, &y);
    return x * 10;
}

static bool harfbuzz_geometry(void)
{
    CHECK(!strcmp(hb_version_string(), "14.5.0"));
    hb_face_t *face = hb_face_create(hb_blob_get_empty(), 0);
    hb_face_set_upem(face, 1);
    hb_font_t *font_object = hb_font_create(face);
    hb_font_set_scale(font_object, 123, 456);
    hb_font_funcs_t *funcs = hb_font_funcs_create();
    hb_font_funcs_set_nominal_glyph_func(funcs, hb_nominal, NULL, NULL);
    hb_font_funcs_set_glyph_h_advance_func(funcs, hb_advance, NULL, NULL);
    hb_font_set_funcs(font_object, funcs, NULL, NULL);
    for (unsigned direction = 0; direction < 2; ++direction)
    {
        setup s = {0};
        backend b = {0};
        CHECK(prepare(&s, direction ? "אבג דהו זחט" : "abc def ghi", 0, &b,
                      direction ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR));
        litryn_typesetting_destroy(s.shaped.result);
        litryn_typesetting_harfbuzz_context ctx = {.allocator = litryn_allocator_system()};
        litryn_typesetting_request q = {.itemization = s.input.result,
                                        .resolve_font = hb_resolve,
                                        .font_user = font_object,
                                        .shape = litryn_typesetting_harfbuzz_shape,
                                        .shape_user = &ctx,
                                        .direction = direction ? LITRYN_TYPESETTING_RTL
                                                               : LITRYN_TYPESETTING_LTR};
        litryn_test_hb_trace = (litryn_test_harfbuzz_trace){0};
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &q, &s.shaped) == LITRYN_OK &&
              s.shaped.result);
        CHECK(test_fill_breaks(&s.shaped, &s.tv));
        litryn_line_compose_request cq = {.typesetting = s.shaped.result,
                                          .max_inline_advance = 85,
                                          .resolve_font = hb_resolve,
                                          .font_user = font_object,
                                          .shape = litryn_typesetting_harfbuzz_shape,
                                          .shape_user = &ctx};
        litryn_line_compose_report cr;
        litryn_line_compose_view cv;
        CHECK(litryn_line_compose_build(litryn_allocator_system(), &cq, &cr) == LITRYN_OK &&
              cr.result);
        CHECK(litryn_line_compose_get(cr.result, &cv) == LITRYN_OK);
        unsigned calls = litryn_test_hb_trace.calls;
        CHECK(calls > 0);
        chain c = {0};
        CHECK(derive(cr.result, true, &c));
        CHECK(inspect_geometry(&c, &cv));
        CHECK(litryn_test_hb_trace.calls == calls);
        int x;
        int y;
        hb_font_get_scale(font_object, &x, &y);
        CHECK(x == 123 && y == 456);
        printf("glyph geometry HarfBuzz 14.5.0 direction=%u shape_calls=%u added=0 "
               "parent_scale=123/456\n",
               direction, calls);
        release(&c);
        litryn_line_compose_destroy(cr.result);
        cleanup(&s);
    }
    hb_font_funcs_destroy(funcs);
    hb_font_destroy(font_object);
    hb_face_destroy(face);
    return true;
}
#endif
#include "persistent_empty_layout.h"

/* Frame paint order can reverse column order. A checked end only
 * belongs to its immediate successor, including across empty lines. */
static bool input_ranges(const litryn_line_compose_view *v, const chain *c)
{
    litryn_glyph_inputs inputs = {.composition = litryn_line_compose_lines_read(v),
                                  .spacing = {.view = &c->jv},
                                  .expansion = {.view = &c->ev},
                                  .tracking = {.view = &c->tv},
                                  .protrusion = {.view = &c->pv}};
    CHECK(litryn_glyph_inputs_check(&inputs, false) == LITRYN_OK);
    static const size_t order[] = {4, 5, 2, 3, 0, 1, 1, 6};
    for (size_t i = 0; i < sizeof(order) / sizeof(*order); ++i)
    {
        const size_t at = order[i];
        litryn_glyph_line_input read;
        CHECK(litryn_glyph_inputs_read(&inputs, at, &read) == LITRYN_OK);
        CHECK(read.line.first_run == v->line_array[at].first_run && read.fit.input_line == at &&
              read.margin.input_line == at);
    }
    CHECK(litryn_glyph_inputs_read(&inputs, v->line_count, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_line_compose_line *lines = (litryn_line_compose_line *)v->line_array;
    const size_t saved = lines[2].first_visual_cluster;
    lines[2].first_visual_cluster++;
    CHECK(litryn_glyph_inputs_read(&inputs, 3, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_glyph_inputs_read(&inputs, 1, NULL) == LITRYN_OK);
    CHECK(litryn_glyph_inputs_read(&inputs, 2, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_glyph_inputs_check(&inputs, true) == LITRYN_ERROR_INVALID_ARGUMENT);
    lines[2].first_visual_cluster = saved;
    CHECK(litryn_glyph_inputs_read(&inputs, 2, NULL) == LITRYN_OK);
    CHECK(litryn_glyph_inputs_check(&inputs, true) == LITRYN_OK);
    return true;
}

/* In paint order even a thread crossing pages needs no index. In the
 * reverse thread, two columns of the same frame retain their own order. */
static bool column_order(const litryn_publishing *model, const litryn_publishing_flow_view *flow)
{
    litryn_publishing_view graph;
    CHECK(litryn_publishing_get(model, &graph) == LITRYN_OK && flow->column_count == 3);
    litryn_publishing_flow_column columns[] = {flow->columns[2], flow->columns[1], flow->columns[1],
                                               flow->columns[0]};
    litryn_publishing_flow_view input = *flow;
    input.columns = columns;
    input.column_count = 4;
    test_allocator_state memory = {.fail_on_attempt = 1};
    litryn_glyph_column_position *order = NULL;
    CHECK(litryn_glyph_order_columns(test_allocator_make(&memory), &graph, &input, &order) ==
              LITRYN_OK &&
          !order && !memory.attempts);
    columns[0].box.page = 2;
    CHECK(litryn_glyph_order_columns(test_allocator_make(&memory), &graph, &input, &order) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !order && !memory.attempts);
    columns[0] = flow->columns[0];
    columns[3] = flow->columns[2];
    CHECK(litryn_glyph_order_columns(test_allocator_make(&memory), &graph, &input, &order) ==
              LITRYN_ERROR_OUT_OF_MEMORY &&
          !order && !memory.live_count);
    memory.fail_on_attempt = 0;
    CHECK(litryn_glyph_order_columns(test_allocator_make(&memory), &graph, &input, &order) ==
              LITRYN_OK &&
          order);
    CHECK(order[0].column == 3 && order[1].column == 1 && order[2].column == 2 &&
          order[3].column == 0);
    litryn_deallocate(test_allocator_make(&memory), order, 4 * sizeof(*order),
                      _Alignof(litryn_glyph_column_position));
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Two lines a column, from line `*user` on. */
static litryn_publishing_flow_position two_a_column(const void *user, size_t line)
{
    const size_t at = line + *(const size_t *)user;
    return (litryn_publishing_flow_position){.column = at / 2,
                                             .block_start = (litryn_layout_unit)(at % 2) * 20};
}

static bool frame_paint(void)
{
    static const char document[] =
        "\\page(p1,width:1in,height:1in,bleed:0in){\n"
        "  "
        "\\frame(f3,x:210in/4294967296,y:220in/4294967296,width:100in/4294967296,height:40in/"
        "4294967296,inset:0in,gutter:0in,columns:1)\n"
        "  "
        "\\frame(f2,x:110in/4294967296,y:120in/4294967296,width:100in/4294967296,height:40in/"
        "4294967296,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\page(p2,width:1in,height:2in,bleed:0in){\n"
        "  "
        "\\frame(f1,x:10in/4294967296,y:20in/4294967296,width:100in/4294967296,height:40in/"
        "4294967296,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\page(blank,width:2in,height:3in,bleed:0in)\n"
        "\\story(s,through:[f1,f2,f3]){}\n"
        "\\story(unplaced,through:[]){}\n"
        "\n"
        "\n"
        "\n";
    fixture f;
    CHECK(create(&f, document, 0));
    litryn_publishing_report model;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.result);
    destroy(&f);
    setup s = {0};
    backend backend_value = {0};
    CHECK(prepare(&s, "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\\newline()g",
                  0, &backend_value, LITRYN_TYPESETTING_LTR));
    litryn_line_compose_report cr;
    litryn_line_compose_view cv;
    CHECK(compose(&s, &backend_value, 100, &cr, &cv) && cv.line_count == 7);
    chain c = {0};
    CHECK(derive(cr.result, false, &c));
    CHECK(input_ranges(&cv, &c));
    litryn_block_layout_request bq = {.geometry = c.g.result};
    litryn_block_layout_report br;
    CHECK(litryn_block_layout_build(litryn_allocator_system(), &bq, &br) == LITRYN_OK);
    const size_t from[2] = {0, 1};
    const litryn_publishing_flow_plan plan = {
        .position_at = two_a_column, .user = from, .line_count = 7, .text_lines = 7};
    litryn_publishing_flow_request fq = {
        .publishing = model.result, .story = 0, .layout = br.result, .plan = &plan};
    litryn_publishing_flow_result *flow;
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &fq, &flow) == LITRYN_OK);
    litryn_publishing_flow_view fv;
    CHECK(litryn_publishing_flow_get(flow, &fv) == LITRYN_OK && fv.placed_lines == 6 && fv.overset);
    CHECK(column_order(model.result, &fv));
    litryn_glyph_geometry_request q = {.flow = flow};
#ifdef LITRYN_TEST_TEXT_DISPLAY
    litryn_font_resources *resources;
    CHECK(frame_resources(&cv, 77, &resources));
    const litryn_run_paint paint = {.resources = resources, .resource_namespace = 77};
    q.paint = &paint;
#endif
    litryn_glyph_geometry_report report;
    test_allocator_state memory = {0};
    const uint64_t snapshot_before = lower_snapshot(&cv, &c);
    const size_t shape_before = backend_value.shapes;
    const size_t metrics_before = c.metrics;
    CHECK(litryn_glyph_geometry_build(test_allocator_make(&memory), &q, &report) == LITRYN_OK);
    const size_t attempts = memory.attempts;
    litryn_glyph_geometry_view v;
    CHECK(litryn_glyph_geometry_get(report.result, &v) == LITRYN_OK);
    CHECK(v.flow == flow && !v.pagination && v.layout == br.result && v.page_count == 3 &&
          v.line_count == 6 && v.cluster_count == 6 && v.glyph_count == 6);
    CHECK(stopped_equals_whole(&q, &v));
    CHECK(taken_as_placed(&q, &v));
    static const size_t source_lines[] = {4, 5, 2, 3, 0, 1};
    static const int64_t left[] = {210, 210, 110, 110, 10, 10};
    static const int64_t top[] = {220, 240, 120, 140, 20, 40};
    for (size_t i = 0; i < 6; ++i)
    {
        const litryn_glyph_geometry_line *line = &v.lines[i];
        CHECK(line->input_line == source_lines[i] && line->composition_line == source_lines[i] &&
              line->page == (i < 4 ? 0 : 1) && line->inline_origin == left[i] &&
              line->block_start == top[i] && line->baseline == top[i] + 12 &&
              line->block_end == top[i] + 20 && line->cluster_count == 1 && line->glyph_count == 1);
        const litryn_glyph_geometry_cluster *cluster =
            &(litryn_glyph_geometry_cluster[1]){geometry_cluster(&v, line->first_cluster)}[0];
        const litryn_glyph_geometry_glyph *glyph =
            &(litryn_glyph_geometry_glyph[1]){geometry_glyph(&v, line->first_glyph)}[0];
        CHECK(cluster->source_cluster == source_lines[i] && cluster->line == i &&
              cluster->page == line->page && cluster->inline_start == left[i]);
        CHECK(glyph->source_cluster == source_lines[i] && glyph->source_glyph == source_lines[i] &&
              glyph->line == i && glyph->page == line->page && glyph->inline_origin == left[i] &&
              glyph->block_origin == top[i] + 12 &&
              glyph->glyph == (litryn_u32)('a' + source_lines[i]));
    }
    CHECK(v.pages[0].line_count == 4 && v.pages[0].first_line == 0 && v.pages[1].line_count == 2 &&
          v.pages[1].first_line == 4 && v.pages[2].line_count == 0 && v.pages[2].first_line == 6 &&
          v.pages[2].blank && v.pages[0].block_extent == INT64_C(4294967296) &&
          v.pages[1].block_extent == INT64_C(8589934592) &&
          v.pages[2].block_extent == INT64_C(12884901888));
    CHECK(lower_snapshot(&cv, &c) == snapshot_before && backend_value.shapes == shape_before &&
          c.metrics == metrics_before);
    /* The detached display keeps exactly the placed runs. Each run is one allocation. */
    size_t held = 0;
#ifdef LITRYN_TEST_TEXT_DISPLAY
    held = v.run_count;
    litryn_text_display *detached;
    CHECK(frame_display_check(report.result, &v, resources, &cv, &detached));
#endif
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state failed = {.fail_on_attempt = fail};
        litryn_glyph_geometry_report out = report;
        CHECK(litryn_glyph_geometry_build(test_allocator_make(&failed), &q, &out) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              !memcmp(&out, &report, sizeof(out)) && !failed.live_count && !failed.metadata_error);
    }
    litryn_glyph_geometry_destroy(report.result);
    CHECK(memory.live_count == held && !memory.metadata_error);
    /* A line that is not in the column holding it: never emit stale coordinates. */
    litryn_publishing_flow_rebind(flow, NULL, from + 1);
    CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
    litryn_publishing_flow_rebind(flow, NULL, from);
    q.pagination = (const litryn_pagination_result *)flow;
    CHECK(refused(&q, LITRYN_ERROR_INVALID_ARGUMENT));
    q.pagination = NULL;
    litryn_publishing_flow_destroy(flow);
    fq.story = 1;
    CHECK(litryn_publishing_flow_build(litryn_allocator_system(), &fq, &flow) == LITRYN_OK);
    q.flow = flow;
    CHECK(litryn_glyph_geometry_build(test_allocator_make(&memory), &q, &report) == LITRYN_OK &&
          litryn_glyph_geometry_get(report.result, &v) == LITRYN_OK && v.page_count == 3 &&
          !v.line_count && !v.cluster_count && !v.glyph_count);
    litryn_glyph_geometry_destroy(report.result);
    CHECK(memory.live_count == held && !memory.metadata_error);
    litryn_publishing_flow_destroy(flow);
    litryn_block_layout_destroy(br.result);
    release(&c);
    litryn_line_compose_destroy(cr.result);
    cleanup(&s);
    litryn_publishing_report_destroy(&model);
#ifdef LITRYN_TEST_TEXT_DISPLAY
    litryn_font_resources_destroy(resources);
    litryn_text_display_view detached_view;
    CHECK(litryn_text_display_get(detached, &detached_view) == LITRYN_OK && detached_view.framed &&
          detached_view.overset && litryn_text_display_source_line(&detached_view, 0) == 4 &&
          litryn_text_display_draw_at(&detached_view, 0).geometry.inline_origin == 210 &&
          litryn_text_display_draw_at(&detached_view, 0).geometry.glyph == 'e' &&
          litryn_text_display_mapping(&detached_view, 0).line == 4);
    litryn_font_resource retained;
    CHECK(litryn_font_resources_get(detached_view.resources, 77, 1, &retained) == LITRYN_OK &&
          *retained.bytes == 7);
    litryn_text_display_destroy(detached);
#endif
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("frame glyphs: exact page/z ordering, source identity, translation, overset and "
         "allocation atomicity");
    return true;
}

/* The composition's runs, read in its order wherever their lines stand: a line continued across a
 * break belongs to its run, a turned line or the end of the placed lines within a run leaves it
 * anonymous, and each line is found where its range places it. */
static bool whole_origins(void)
{
    const litryn_line_compose_line lines[] = {
        {.origin = {.making = 4, .lines = 1}},
        {.origin = {.making = 4, .lines = 1}},
        {.origin = {.making = 5, .lines = 2}},
        {.origin = {.making = 5, .lines = 2, .index = 1}},
    };
    const litryn_line_compose_view c = {.line_array = lines, .line_count = 4};
    /* Lines 0 and 2 on the first page, then 1 and 3 on the second, line 3 before line 1. */
    litryn_glyph_geometry_line placed[] = {
        {.composition_line = 0},
        {.composition_line = 2},
        {.composition_line = 3, .page = 1},
        {.composition_line = 1, .page = 1},
    };
    const litryn_glyph_placed_range ranges[] = {
        {.composition = 0, .line = 0, .count = 1},
        {.composition = 2, .line = 1, .count = 1},
        {.composition = 3, .line = 2, .count = 1, .page = 1},
        {.composition = 1, .line = 3, .count = 1, .page = 1},
    };
    const size_t order[] = {0, 3, 1, 2};
    litryn_glyph_geometry_view v = {.lines = placed,
                                    .line_count = 4,
                                    .placed = ranges,
                                    .placed_order = order,
                                    .placed_count = 4};
    for (size_t li = 0; li < 4; ++li)
    {
        const litryn_glyph_placed_range *r =
            litryn_glyph_geometry_placed(&v, placed[li].composition_line);
        CHECK(r && r->page == placed[li].page &&
              r == litryn_glyph_placed_find(ranges, order, 4, li, true) &&
              litryn_glyph_geometry_composed_line(&v, placed[li].composition_line) == li);
    }
    CHECK(litryn_glyph_geometry_composed_line(&v, 4) == SIZE_MAX);
    size_t count = 0;
    CHECK(litryn_glyph_chunk_at(&c, &v, 0, &count) == 4 && count == 2);
    CHECK(!litryn_glyph_run_start(&c, 1) && litryn_glyph_run_start(&c, 2) == 5);
    CHECK(litryn_glyph_chunk_at(&c, &v, 2, &count) == 5 && count == 2);
    /* A turned line's run is one like any other. */
    placed[2].turned = true;
    CHECK(litryn_glyph_whole_run(&c, &v, 2, &count) == 5 && count == 2);
    /* The last line overset: its run is whole no more, and no chunk crosses the end. */
    v.line_count = 3;
    CHECK(!litryn_glyph_chunk_at(&c, &v, 2, &count) && count == 1);
    CHECK(litryn_glyph_chunk_at(&c, &v, 0, &count) == 4 && count == 2);
    return true;
}

int main(void)
{
    if (!whole_origins() || !frame_paint() || !optical_origins() || !logical_start())
    {
        return 1;
    }
    if (!persistent_empty_layout() || !signed_ratio() || !fixtures() || !signed_fixtures() ||
        !long_and_locality() || !generated_geometry() || !fragment_adjustments() ||
        !coordinate_limits(false) || !coordinate_limits(true) || !object_glyphs() ||
        !glyph_runs_round_trip() || !unplaced_seen)
        return 1;
#ifdef LITRYN_TEST_HARFBUZZ
    if (!harfbuzz_geometry())
        return 1;
#endif
#ifdef LITRYN_TEST_TEXT_DISPLAY
    if (!detached_display())
        return 1;
    printf("text display fingerprint=%016llx\n", (unsigned long long)display_suite);
    if (display_suite != UINT64_C(0x28755f9993ff552d))
    {
        return 1;
    }
#endif
    printf("glyph geometry fingerprint=%016llx\n", (unsigned long long)suite);
#ifdef LITRYN_TEST_HARFBUZZ
    return suite == UINT64_C(0x43675d3b95b3735b) ? 0 : 1;
#else
    return suite == UINT64_C(0x4336ab9ebdae8d94) ? 0 : 1;
#endif
}
