#include "hash_slot.h"
#include "text_display_internal.h"
#include "turn_map.h"
#include <string.h>

/* Records as they are made for one chunk (run_line, take_page): clusters, draws, the styles their
 * draws name, the chunk's lines, and the style key's spans; kept across a capture's chunks. */
typedef struct run_scratch
{
    litryn_text_display_cluster *clusters;
    litryn_text_draw *draws;
    litryn_text_draw_style *styles;
    litryn_text_display_run_line *lines;
    litryn_text_display_color *colors;
    litryn_text_display_line *strokes;
    size_t cluster_room, draw_room, style_room, line_room, color_room, stroke_room;
    size_t cluster_count, draw_count, style_count, line_count, color_count, stroke_count;
} run_scratch;

struct litryn_text_display
{
    litryn_allocator allocator;
    litryn_font_resources *resources;
    litryn_text_display_view view;
    litryn_stop_table stops; /* The lists its gradients' stops are held in (view.stops). */
    const litryn_text_itemization *input; /* Live frame-construction association. */
    /* While capturing: a chunk's records as they are made, and a line's as verify builds them. */
    run_scratch made, check;
    /* While capturing: a page's lines' chunks and differences (page_pieces), its pieces and its
     * styles. */
    struct page_line *page_line;
    size_t page_line_room;
    litryn_text_display_piece *page_pieces;
    size_t page_piece_room;
    litryn_text_draw_style *page_styles;
    size_t page_style_room;
    litryn_text_display_page_records *pages; /* view.page_records */
    litryn_allocator records;                /* The chunks' allocator. */
    /* The stamp of the composition this display was captured from (litryn_line_compose_patch),
     * zero none: the next capture carries a page over when its composition patched this one. */
    litryn_u64 composition;
    /* While packing: room for the largest built page's glyph uses and a table over them. */
    litryn_u64 *uses, *use_table;
    size_t use_room, use_slots;
    /* While packing: scratch for a page's packed records and what they keep beside them
     * (pack_room). */
    litryn_text_display_packed_cluster *pack_clusters;
    litryn_text_display_packed_draw *pack_draws;
    litryn_text_display_spacing *pack_spacing;
    litryn_text_display_cluster *pack_wide_clusters;
    litryn_text_draw *pack_wide_draws;
    size_t pack_clusters_room, pack_draws_room;
    /* While capturing: the previous display's view, whose chunks a run taken whole takes. */
    const litryn_text_display_view *previous;
    bool verify;
    bool share; /* Its chunks may be taken by the next display (the request's records). */
    litryn_record_ids *ids; /* The request's. */
    litryn_u64 named;       /* The first name this capture may give a chunk's line. */
    const litryn_line_compose_view *compose;
    litryn_text_display_page_lines *lines; /* view.page_lines */
    size_t *line_blocks, line_block_count; /* view.line_blocks */
    size_t *ranked;                        /* view.ranked_orders, exact_lines of them */
    /* The composition the display holds, and its view (view.composition); NULL where the display
     * holds a copy of its mappings and text instead, the view's arrays. */
    litryn_line_compose_result *composed;
    litryn_line_compose_view composed_view;
    const litryn_text_sequence *chunks; /* view.chunks, held */
    litryn_line_compose_mapping *own_mappings;
    litryn_line_compose_line *own_lines;
    litryn_lineflow_paragraph *own_paragraphs;
    unsigned char *own_text;
    litryn_line_box *placed_columns; /* view.placed_columns */
};

bool litryn_text_display_lines_ascending(const litryn_text_display_page_records *r)
{
    return r && r->chunk && r->chunk->ascending;
}

bool litryn_text_display_page_proved(const litryn_text_display_view *v, size_t page)
{
    if (!v || !v->record_store || !v->page_lines || page >= v->page_count)
    {
        return false;
    }
    const litryn_text_display_page_records *r = &v->record_store[page];
    const litryn_text_display_page_lines *e = &v->page_lines[page];
    const litryn_text_display_line_chunk *k = e->chunk;
    if (!r->chunk || !k || r->chunk->proved != k || e->pending || r->line != e->first_line ||
        r->first_cluster != e->cluster || r->first_draw != e->glyph)
    {
        return false;
    }
    const litryn_glyph_geometry_line *last = k->count ? &k->lines[k->count - 1] : NULL;
    return r->cluster_count == (last ? last->first_cluster + last->cluster_count : 0) &&
           r->draw_count == (last ? last->first_glyph + last->glyph_count : 0);
}

bool litryn_text_display_page_glyphs(const litryn_text_display_page_records *r,
                                     const litryn_u64 **uses, size_t *count)
{
    if (r && r->uses && uses && count)
    {
        *uses = r->uses;
        *count = r->use_count;
        return true;
    }
    if (!r || !r->chunk || !uses || !count || r->chunk->unlisted)
    {
        return false;
    }
    *uses = r->chunk->uses;
    *count = r->chunk->use_count;
    return true;
}

/* The faces and glyphs of draws, once each in first-use order, into uses, over a table of slots
 * (a power of two above count) left empty again; false, with none, when a draw's face is an
 * instance (litryn_text_display_chunk.unlisted). */
static void uses_clear(litryn_u64 *table, size_t slots, const litryn_u64 *uses, size_t use_count)
{
    for (size_t k = 0; k < use_count; ++k)
    {
        size_t at = litryn_hash_slot(uses[k], slots - 1);
        while (table[at] != uses[k])
        {
            at = (at + 1) & (slots - 1);
        }
        table[at] = 0;
    }
}

/* The draws' faces and glyphs not yet among *use_count uses, added in order; false (the table
 * left as it is) when a face value is a variable face's instance (unlisted). */
static bool uses_add(const litryn_text_draw *draws, size_t count, litryn_u64 *table, size_t slots,
                     litryn_u64 *uses, size_t *use_count)
{
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_text_draw d = draws[k];
        if (d.geometry.face.value > UINT32_MAX)
        {
            return false;
        }
        /* A face is at least 1, so no key is zero, the empty slot. */
        const litryn_u64 key = (litryn_u64)d.geometry.face.value << 32 | d.geometry.glyph;
        size_t at = litryn_hash_slot(key, slots - 1);
        while (table[at] && table[at] != key)
        {
            at = (at + 1) & (slots - 1);
        }
        if (!table[at])
        {
            table[at] = key;
            uses[(*use_count)++] = key;
        }
    }
    return true;
}

static bool first_uses(const litryn_text_draw *draws, size_t count, litryn_u64 *table, size_t slots,
                       litryn_u64 *uses, size_t *use_count)
{
    *use_count = 0;
    const bool listed = uses_add(draws, count, table, slots, uses, use_count);
    /* Leave the table empty again; unlisted, no uses. */
    uses_clear(table, slots, uses, *use_count);
    *use_count = listed ? *use_count : 0;
    return listed;
}

/* Room for glyph uses of a page of count draws, kept across the pages one display packs. */
static litryn_result use_room(litryn_text_display *r, size_t count)
{
    if (count <= r->use_room)
    {
        return LITRYN_OK;
    }
    size_t slots = 16;
    while (slots < 2 * count)
    {
        if (slots > SIZE_MAX / 4 / sizeof(litryn_u64))
        {
            return LITRYN_ERROR_LIMIT;
        }
        slots *= 2;
    }
    litryn_deallocate(r->allocator, r->uses, r->use_room * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    litryn_deallocate(r->allocator, r->use_table, r->use_slots * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    r->uses = r->use_table = NULL;
    r->use_room = r->use_slots = 0;
    /* Half the table: as many uses as slots / 2, at least count. */
    TRY(litryn_allocate(r->allocator, slots / 2 * sizeof(litryn_u64), _Alignof(litryn_u64),
                        (void **)&r->uses));
    r->use_room = slots / 2;
    TRY(litryn_allocate(r->allocator, slots * sizeof(litryn_u64), _Alignof(litryn_u64),
                        (void **)&r->use_table));
    memset(r->use_table, 0, slots * sizeof(litryn_u64));
    r->use_slots = slots;
    return LITRYN_OK;
}

static void line_chunk_release(const litryn_text_display_line_chunk *k);

static void chunk_release(const litryn_text_display_chunk *c)
{
    if (c)
    {
        /* Only the count changes after a chunk is built; the records never do. */
        litryn_text_display_chunk *m = (litryn_text_display_chunk *)(void *)c;
        if (!--m->references)
        {
            /* A piece's source is a flat chunk: the release goes no deeper. */
            for (size_t i = 0; i < m->piece_count; ++i)
            {
                chunk_release(m->pieces[i].source);
            }
            line_chunk_release(m->proved);
            litryn_deallocate(m->allocator, m, m->bytes, _Alignof(litryn_text_display_chunk));
        }
    }
}

/* A line chunk's alignment: the widest of its header's, its lines' and its columns', whatever the
 * width of a pointer (a 32-bit target's header need not be a multiple of a line's alignment). */
static size_t line_chunk_align(void)
{
    size_t align = _Alignof(litryn_text_display_line_chunk);
    align =
        _Alignof(litryn_glyph_geometry_line) > align ? _Alignof(litryn_glyph_geometry_line) : align;
    return _Alignof(litryn_line_box) > align ? _Alignof(litryn_line_box) : align;
}

static void line_chunk_release(const litryn_text_display_line_chunk *k)
{
    if (k)
    {
        /* Only the count changes after a chunk is built; its lines never do. */
        litryn_text_display_line_chunk *m = (litryn_text_display_line_chunk *)(void *)k;
        if (!--m->references)
        {
            litryn_page_line_boxes_drop(m->box_chunk);
            litryn_deallocate(m->allocator, m, m->bytes, line_chunk_align());
        }
    }
}

static bool range(size_t a, size_t n, size_t total)
{
    return a <= total && n <= total - a;
}

static litryn_u64 gcd(litryn_u64 a, litryn_u64 b)
{
    while (b)
    {
        litryn_u64 t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* The composition's view, its patch, its origin's (litryn_line_compose_origin_patch_get) and its
 * reach (litryn_line_compose_reach_get). */
static litryn_result composed(const litryn_glyph_geometry_view *g, litryn_line_compose_view *c,
                              litryn_line_compose_patch patch[3],
                              const litryn_line_compose_result **result)
{
    litryn_block_layout_view b;
    litryn_line_geometry_view l;
    litryn_margin_protrusion_view m;
    litryn_tracking_view t;
    litryn_font_expansion_view e;
    litryn_justification_view j;
    TRY(litryn_block_layout_get(g->layout, &b));
    TRY(litryn_line_geometry_get(b.geometry, &l));
    TRY(litryn_margin_protrusion_get(l.protrusion, &m));
    TRY(litryn_tracking_get(m.tracking, &t));
    TRY(litryn_font_expansion_get(t.expansion, &e));
    TRY(litryn_justification_get(e.justification, &j));
    TRY(litryn_line_compose_patch_get(j.composition, &patch[0]));
    TRY(litryn_line_compose_origin_patch_get(j.composition, &patch[1]));
    TRY(litryn_line_compose_reach_get(j.composition, &patch[2]));
    if (result)
    {
        *result = j.composition;
    }
    return litryn_line_compose_get(j.composition, c);
}

/* Of a composition's patches (composed), the one from the composition stamped `previous`: its own,
 * its origin's (as a completion's previous display is the one its stopped capture read, captured
 * before the stopped build its lines equal) or its reach (where builds between patched the one
 * the previous display was composed from, as a layout stopped after composing does). NULL for
 * none. */
static const litryn_line_compose_patch *patch_from(const litryn_line_compose_patch patch[3],
                                                   litryn_u64 previous)
{
    for (size_t i = 0; previous && i < 3; ++i)
    {
        if (patch[i].from == previous)
        {
            return &patch[i];
        }
    }
    return NULL;
}

/* Line l of geometry page p, its first cluster and glyph `cluster` and `glyph`, against its
 * composition line and that line's mappings. A display checks each line it reads from geometry:
 * a line it holds from the previous display was checked there. */
static litryn_result check_line(litryn_layout_unit inline_measure,
                                const litryn_glyph_geometry_view *g,
                                const litryn_line_compose_view *c, size_t p,
                                const litryn_glyph_geometry_line *l, size_t cluster, size_t glyph)
{
    REQUIRE(l->page == p && l->flow < LITRYN_PAGE_FLOWS && l->composition_line < c->line_count &&
            l->block_start <= l->baseline && l->baseline <= l->block_end &&
            l->first_cluster == cluster && range(cluster, l->cluster_count, g->cluster_count) &&
            l->first_glyph == glyph && range(glyph, l->glyph_count, g->glyph_count));
    const litryn_line_compose_line cl_at = litryn_line_compose_line_at(c, l->composition_line);
    const litryn_line_compose_line *cl = &cl_at;
    REQUIRE(cl->paragraph == l->paragraph && cl->logical_start == l->logical_start &&
            cl->logical_length == l->logical_length &&
            (g->flow || cl->max_inline_advance == inline_measure) &&
            cl->visual_cluster_count == l->cluster_count &&
            range(cl->first_visual_cluster, cl->visual_cluster_count, c->visual_cluster_count) &&
            (c->piece_count || !c->visual_cluster_count || c->visual_clusters) &&
            range(cl->first_mapping, cl->mapping_count, c->mapping_count) &&
            (l->composition_line + 1 == c->line_count ||
             litryn_line_compose_line_at(c, l->composition_line + 1).first_mapping ==
                 cl->first_mapping + cl->mapping_count));
    return LITRYN_OK;
}

static litryn_result validate(const litryn_text_display_request *q,
                              const litryn_glyph_geometry_view *g,
                              const litryn_line_compose_view *c)
{
    REQUIRE((g->flow ? (g->line_count <= c->line_count && g->cluster_count <= c->cluster_count)
                     : (g->line_count == c->line_count && g->cluster_count == c->cluster_count)) &&
            (!g->page_count || g->pages) && (!g->line_count || g->lines) &&
            /* Held only for the lines built, which may be none. */
            (!g->line_count || g->line_runs) && (!g->run_count || g->runs) &&
            (c->piece_count ||
             ((!c->run_count || c->runs) && (!c->cluster_count || c->cluster_array) &&
              (!c->glyph_count || c->glyph_array) && (!c->mapping_count || c->mappings) &&
              (!c->display_length || c->display_utf8))));
    size_t line = 0;
    size_t cluster = 0;
    size_t glyph = 0;
    for (size_t p = 0; p < g->page_count; ++p)
    {
        const litryn_glyph_geometry_page *page = &g->pages[p];
        /* A page taken from the previous display, or pending, has no clusters or glyphs here to
         * check. */
        const bool kept =
            (g->reused && g->reused[p] != SIZE_MAX) || !litryn_glyph_geometry_built(g, p);
        REQUIRE(page->input_page == p && page->block_extent > 0 && page->first_line == line &&
                page->first_cluster == cluster && page->first_glyph == glyph &&
                range(line, page->line_count, g->line_count) &&
                range(cluster, page->cluster_count, g->cluster_count) &&
                range(glyph, page->glyph_count, g->glyph_count));
        if (kept)
        {
            /* Its lines are checked where they are read (check_line), when the page's are built. */
            line += page->line_count;
            cluster += page->cluster_count;
            glyph += page->glyph_count;
            continue;
        }
        for (size_t end = line + page->line_count; line < end; ++line)
        {
            const litryn_glyph_geometry_line l_at = litryn_glyph_geometry_line_at(g, line);
            const litryn_glyph_geometry_line *l = &l_at;
            TRY(check_line(q->inline_measure, g, c, p, l, cluster, glyph));
            /* Its records are checked where a run chunk reads them (line_records). */
            REQUIRE((!l->cluster_count && !l->glyph_count) ||
                    litryn_glyph_geometry_line_run(g, line).run < g->run_count);
            cluster += l->cluster_count;
            glyph += l->glyph_count;
        }
        REQUIRE(cluster == page->first_cluster + page->cluster_count &&
                glyph == page->first_glyph + page->glyph_count);
    }
    REQUIRE(line == g->line_count && cluster == g->cluster_count && glyph == g->glyph_count);
    return LITRYN_OK;
}

/* Representation equality: two spellings of one value only cost a second style. */
static bool rational_same(litryn_quantity_rational a, litryn_quantity_rational b)
{
    return a.numerator == b.numerator && a.denominator == b.denominator && a.negative == b.negative;
}

/* Whether style a of view va and style b of view vb fill alike: no gradient, or the same index
 * naming equal gradients in each view's table. */
static bool index_same(litryn_u32 a, const litryn_text_display_view *va, litryn_u32 b,
                       const litryn_text_display_view *vb)
{
    return a == b && (!a || (va && vb && a <= va->gradient_count && b <= vb->gradient_count &&
                             (va->gradients == vb->gradients ||
                              litryn_stop_table_gradient_equal(va->stops, &va->gradients[a - 1],
                                                               vb->stops, &vb->gradients[b - 1]))));
}

static bool gradient_same(const litryn_text_draw_style *a, const litryn_text_display_view *va,
                          const litryn_text_draw_style *b, const litryn_text_display_view *vb)
{
    return index_same(a->gradient, va, b->gradient, vb);
}

/* x * y >> 32 for Q31.32 values, the nearest, a half away from zero; false past 64 bits. */
static bool fixed_product(int64_t x, int64_t y, int64_t *out)
{
    const litryn_u64 a = x < 0 ? -(litryn_u64)x : (litryn_u64)x;
    const litryn_u64 b = y < 0 ? -(litryn_u64)y : (litryn_u64)y;
    const litryn_u64 al = a & 0xFFFFFFFFu;
    const litryn_u64 ah = a >> 32;
    const litryn_u64 bl = b & 0xFFFFFFFFu;
    const litryn_u64 bh = b >> 32;
    /* a b = ah bh 2^64 + (ah bl + al bh) 2^32 + al bl; over 2^32, its half rounding up. */
    const litryn_u64 parts[] = {ah * bl, al * bh, (al * bl) >> 32,
                                ((al * bl) & 0xFFFFFFFFu) >= UINT64_C(0x80000000)};
    if ((ah * bh) >> 31)
    {
        return false;
    }
    litryn_u64 magnitude = (ah * bh) << 32;
    for (size_t k = 0; k < sizeof(parts) / sizeof(*parts); ++k)
    {
        if (parts[k] > (litryn_u64)INT64_MAX - magnitude)
        {
            return false;
        }
        magnitude += parts[k];
    }
    *out = (x < 0) != (y < 0) ? -(int64_t)magnitude : (int64_t)magnitude;
    return true;
}

bool litryn_text_draw_style_matrix(const litryn_text_draw_style *s, int64_t out[4],
                                   litryn_result *status)
{
    const int64_t one = INT64_C(1) << 32;
    const bool turned = litryn_text_draw_style_turned(s);
    const bool leaning = s->lean[0] || s->lean[1];
    *status = LITRYN_OK;
    if (!turned && !leaning)
    {
        return false;
    }
    if (!leaning)
    {
        memcpy(out, s->axes, 4 * sizeof(*out));
        return true;
    }
    if (!turned)
    {
        const int64_t upright[4] = {one, 0, s->lean[0], s->lean[1]};
        memcpy(out, upright, sizeof(upright));
        return true;
    }
    /* The turn M times the lean's (1, 0) and (c, d): (a, b), then (a c + c' d, b c + d' d). */
    int64_t ac;
    int64_t cd;
    int64_t bc;
    int64_t dd;
    if (!fixed_product(s->axes[0], s->lean[0], &ac) ||
        !fixed_product(s->axes[2], s->lean[1], &cd) ||
        !fixed_product(s->axes[1], s->lean[0], &bc) ||
        !fixed_product(s->axes[3], s->lean[1], &dd) || (cd > 0 && ac > INT64_MAX - cd) ||
        (cd < 0 && ac < INT64_MIN - cd) || (dd > 0 && bc > INT64_MAX - dd) ||
        (dd < 0 && bc < INT64_MIN - dd))
    {
        *status = LITRYN_ERROR_LIMIT;
        return false;
    }
    const int64_t mapped[4] = {s->axes[0], s->axes[1], ac + cd, bc + dd};
    memcpy(out, mapped, sizeof(mapped));
    return true;
}

/* A run's lean (litryn_text_draw_style.lean): its vertical scale v, its ratio in Q31.32 ties-even,
 * and -tan(slant) v; all zero for neither. */
static litryn_result glyph_lean(const litryn_typesetting_key *key, litryn_layout_unit lean[2])
{
    lean[0] = lean[1] = 0;
    if (!key->vertical_scale.numerator && !key->slant_tangent)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit v = INT64_C(1) << 32;
    if (key->vertical_scale.numerator)
    {
        REQUIRE(key->vertical_scale.denominator && !key->vertical_scale.negative);
        TRY(litryn_layout_scale_ratio(INT64_C(1) << 32, key->vertical_scale.numerator,
                                      key->vertical_scale.denominator, &v));
    }
    int64_t c;
    if (!fixed_product(-key->slant_tangent, v, &c))
    {
        return LITRYN_ERROR_LIMIT;
    }
    lean[0] = c;
    lean[1] = v;
    return LITRYN_OK;
}

static bool draw_style_equal(const litryn_text_draw_style *a, const litryn_text_display_view *va,
                             const litryn_text_draw_style *b, const litryn_text_display_view *vb)
{
    return gradient_same(a, va, b, vb) && a->materialized_size == b->materialized_size &&
           a->units_per_em == b->units_per_em && a->color == b->color &&
           litryn_ink_equal(&a->ink, &b->ink) && a->axes[0] == b->axes[0] &&
           a->axes[1] == b->axes[1] && a->axes[2] == b->axes[2] && a->axes[3] == b->axes[3] &&
           a->place[0] == b->place[0] && a->place[1] == b->place[1] &&
           a->anchor[0] == b->anchor[0] && a->anchor[1] == b->anchor[1] &&
           rational_same(a->size.absolute, b->size.absolute) &&
           rational_same(a->size.em, b->size.em) && a->stroke_width == b->stroke_width &&
           a->stroke_color == b->stroke_color && litryn_ink_equal(&a->stroke_ink, &b->stroke_ink) &&
           a->stroke_join == b->stroke_join && a->lean[0] == b->lean[0] && a->lean[1] == b->lean[1];
}

const litryn_text_display_view *litryn_text_display_view_of(const litryn_text_display *r)
{
    return &r->view;
}

litryn_result litryn_text_display_copy(litryn_allocator a, const void *src, size_t count,
                                       size_t width, size_t align, const void **out)
{
    if (!count)
    {
        *out = NULL;
        return LITRYN_OK;
    }
    if (count > SIZE_MAX / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t n = count * width;
    void *p = NULL;
    TRY(litryn_allocate(a, n, align, &p));
    if (src)
    {
        memcpy(p, src, n);
    }
    else
    {
        memset(p, 0, n);
    }
    *out = p;
    return LITRYN_OK;
}

static void capture_release(litryn_text_display *r);
static litryn_result grow(litryn_allocator a, void **items, size_t *room, size_t keep, size_t need,
                          size_t width, size_t align);

void litryn_text_display_destroy(litryn_text_display *r)
{
    if (!r)
    {
        return;
    }
    capture_release(r);
#define FREE(f, n, T) \
    litryn_deallocate(r->allocator, (void *)r->view.f, r->view.n * sizeof(T), _Alignof(T))
    FREE(page_store, page_count, litryn_glyph_geometry_page);
    FREE(page_boxes, page_count, litryn_page_box);
    for (size_t i = 0; r->lines && i < r->view.page_count; ++i)
    {
        line_chunk_release(r->lines[i].chunk);
        litryn_page_line_boxes_drop(r->lines[i].unheld_boxes);
    }
    litryn_deallocate(r->allocator, r->lines,
                      r->view.page_count * sizeof(litryn_text_display_page_lines),
                      _Alignof(litryn_text_display_page_lines));
    litryn_deallocate(r->allocator, r->ranked, r->view.exact_lines * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(r->allocator, r->line_blocks, r->line_block_count * sizeof(size_t),
                      _Alignof(size_t));
    if (r->composed)
    {
        litryn_line_compose_destroy(r->composed);
    }
    litryn_text_sequence_drop(r->chunks);
    litryn_deallocate(r->allocator, r->own_mappings,
                      r->own_mappings ? r->view.mapping_count * sizeof(litryn_line_compose_mapping)
                                      : 0,
                      _Alignof(litryn_line_compose_mapping));
    litryn_deallocate(r->allocator, r->own_text, r->own_text ? r->view.display_length : 0, 1);
    litryn_deallocate(
        r->allocator, r->own_paragraphs,
        r->own_paragraphs ? r->composed_view.paragraph_count * sizeof(*r->own_paragraphs) : 0,
        _Alignof(litryn_lineflow_paragraph));
    litryn_deallocate(r->allocator, r->own_lines,
                      r->own_lines ? r->composed_view.line_count * sizeof(*r->own_lines) : 0,
                      _Alignof(litryn_line_compose_line));
    litryn_deallocate(r->allocator, r->placed_columns,
                      r->placed_columns ? r->view.placed_count * sizeof(litryn_line_box) : 0,
                      _Alignof(litryn_line_box));
    if (r->view.pending)
    {
        FREE(pending, page_count, bool);
    }
    if (r->view.sourced)
    {
        FREE(sourced, page_count, bool);
    }
    for (size_t i = 0; r->pages && i < r->view.page_count; ++i)
    {
        chunk_release(r->pages[i].chunk);
    }
    litryn_deallocate(r->allocator, r->pages,
                      r->view.page_count * sizeof(litryn_text_display_page_records),
                      _Alignof(litryn_text_display_page_records));
    FREE(rule_store, rule_count, litryn_text_rule);
    FREE(gradients, gradient_count, litryn_gradient);
    litryn_stop_table_destroy(&r->stops);
    litryn_signatures_clear(r->allocator, r->view.signatures, r->view.page_count);
    if (r->view.matches)
    {
        FREE(matches, page_count, size_t);
    }
    if (r->view.line_matches)
    {
        FREE(line_matches, line_count, size_t);
    }
    FREE(placed, placed_count, litryn_glyph_placed_range);
    if (r->view.placed_order)
    {
        FREE(placed_order, placed_count, size_t);
    }
    if (r->view.empty_turns)
    {
        FREE(empty_turns, empty_turn_count, litryn_glyph_line_turn);
    }
#undef FREE
    litryn_font_resources_destroy(r->resources);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_text_display));
}

/* A line on a path stands bent along it: pointer routing, which prefers
 * a column containing the point, must not send a click far from it (an oval's middle, a frame below
 * it) to it, so its column is its unbent line's box at its path's bounds' top left, not the tall
 * column it is set in; its read-only regions are its glyphs' turned outlines. A turned table cell's
 * line (`rotation`) likewise takes its own line's box. */
static void path_line_column(const litryn_line_box *line_box, litryn_line_box *column_out)
{
    if (column_out)
    {
        *column_out = *line_box;
    }
}

/* Nonnegative translations preserve signed backtracking coordinates; reject only
 * representational overflow, never clip to the paper or body. */
static litryn_result translate(litryn_layout_unit *value, litryn_layout_unit delta)
{
    if (delta < 0 || *value > INT64_MAX - delta)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *value += delta;
    return LITRYN_OK;
}

/* Each page's paper: its box, from the request's page. */
static litryn_result paper(litryn_text_display *r, const litryn_page_box *prototype)
{
    for (size_t i = 0; i < r->view.page_count; ++i)
    {
        TRY(litryn_text_display_uniform_box(prototype, r->view.inline_measure,
                                            &r->view.page_store[i],
                                            (litryn_page_box *)r->view.page_boxes + i));
    }
    return LITRYN_OK;
}

/* A line chunk for `count` lines, with their columns with lanes, in one allocation, referenced
 * once; framed, their boxes in a page box chunk of their own, which others hold. */
static litryn_result line_chunk_make(litryn_allocator a, size_t count, bool framed, bool lanes,
                                     litryn_text_display_line_chunk **out)
{
    const size_t align = line_chunk_align();
    const size_t line_at = (sizeof(litryn_text_display_line_chunk) + align - 1) / align * align;
    REQUIRE(sizeof(litryn_glyph_geometry_line) % _Alignof(litryn_line_box) == 0 &&
            count <= (SIZE_MAX - line_at) /
                         (sizeof(litryn_glyph_geometry_line) + sizeof(litryn_line_box)));
    const size_t columns_at = line_at + count * sizeof(litryn_glyph_geometry_line);
    const size_t bytes = columns_at + (lanes ? count * sizeof(litryn_line_box) : 0);
    const litryn_page_line_boxes *box_chunk = NULL;
    litryn_line_box *boxes = NULL;
    if (framed && count)
    {
        TRY(litryn_page_line_boxes_create(a, count, &box_chunk, &boxes));
    }
    void *memory = NULL;
    const litryn_result made = litryn_allocate(a, bytes, align, &memory);
    if (made != LITRYN_OK)
    {
        litryn_page_line_boxes_drop(box_chunk);
        return made;
    }
    unsigned char *base = memory;
    litryn_text_display_line_chunk *k = memory;
    *k = (litryn_text_display_line_chunk){
        .allocator = a,
        .references = 1,
        .bytes = bytes,
        .count = count,
        .lines = (const litryn_glyph_geometry_line *)(void *)(base + line_at),
        .boxes = boxes,
        .columns = lanes ? (const litryn_line_box *)(void *)(base + columns_at) : NULL,
        .box_chunk = box_chunk};
    *out = k;
    return LITRYN_OK;
}

static bool line_box_same(litryn_line_box a, litryn_line_box b)
{
    return litryn_line_box_equal(a, b);
}

/* Whether two line chunks hold equal lines and boxes. */
static bool line_chunks_equal(const litryn_text_display_line_chunk *a,
                              const litryn_text_display_line_chunk *b, bool counted)
{
    if (a->count != b->count || !a->boxes != !b->boxes || !a->columns != !b->columns)
    {
        return false;
    }
    for (size_t i = 0; i < a->count; ++i)
    {
        litryn_glyph_geometry_line x = a->lines[i];
        litryn_glyph_geometry_line y = b->lines[i];
        if (!counted)
        {
            x.first_glyph = y.first_glyph = 0;
            x.glyph_count = y.glyph_count = 0;
        }
        if (!litryn_glyph_geometry_line_equal(&x, &y) ||
            (a->boxes && !line_box_same(a->boxes[i], b->boxes[i])) ||
            (a->columns && !line_box_same(a->columns[i], b->columns[i])))
        {
            return false;
        }
    }
    return true;
}

/* Page p's lines from geometry, each placed on its paper (translated onto its page, or a frame's
 * line, with its box), every number relative to its flow's first line there or to the page's
 * (litryn_text_display_page_lines). */
static litryn_result build_lines(const litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                 const litryn_publishing_flow_view *flow,
                                 litryn_publishing_flow_lines *flow_lines, size_t p,
                                 litryn_text_display_line_chunk **out)
{
    const litryn_glyph_geometry_page *page = &g->pages[p];
    const litryn_page_box *box = &r->view.page_boxes[p];
    litryn_text_display_line_chunk *k = NULL;
    TRY(line_chunk_make(litryn_allocator_is_valid(r->records) ? r->records : r->allocator,
                        page->line_count, flow != NULL, flow && flow->lanes, &k));
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)k->lines;
    litryn_line_box *boxes = (litryn_line_box *)k->boxes;
    litryn_line_box *columns = (litryn_line_box *)k->columns;
    /* Of each flow, its first line there and the lines read. */
    litryn_glyph_geometry_line base[LITRYN_PAGE_FLOWS] = {{0}};
    size_t read[LITRYN_PAGE_FLOWS] = {0};
    k->counted = litryn_glyph_geometry_built(g, p);
    k->in_order = true;
    litryn_result s = LITRYN_OK;
    size_t cluster = page->first_cluster;
    size_t glyph = page->first_glyph;
    for (size_t i = 0; s == LITRYN_OK && i < page->line_count; ++i)
    {
        litryn_glyph_geometry_line l = litryn_glyph_geometry_line_at(g, page->first_line + i);
        s = check_line(r->view.inline_measure, g, r->compose, p, &l, cluster, glyph);
        if (s != LITRYN_OK)
        {
            break;
        }
        cluster += l.cluster_count;
        glyph += l.glyph_count;
        const size_t at = read[l.flow]++;
        if (!at)
        {
            base[l.flow] = l;
        }
        const litryn_glyph_geometry_line *from = &base[l.flow];
        if (flow)
        {
            s = litryn_text_display_frame_line_box(flow, flow_lines, &l, &boxes[i],
                                                   columns ? &columns[i] : NULL);
            if (s == LITRYN_OK && l.turned)
            {
                path_line_column(&boxes[i], columns ? &columns[i] : NULL);
            }
            boxes[i].page = l.flow;
            boxes[i].order -= from->input_line;
            if (columns)
            {
                columns[i].page = l.flow;
                columns[i].order -= from->input_line;
            }
        }
        else
        {
            const litryn_layout_unit top = box->body_top;
            s = translate(&l.inline_origin, box->body_left);
            s = s == LITRYN_OK ? translate(&l.block_start, top) : s;
            s = s == LITRYN_OK ? translate(&l.baseline, top) : s;
            s = s == LITRYN_OK ? translate(&l.block_end, top) : s;
        }
        l.input_line -= from->input_line;
        l.composition_line -= from->composition_line;
        l.page = 0;
        l.paragraph -= from->paragraph;
        l.logical_start -= from->logical_start;
        l.first_cluster -= page->first_cluster;
        l.first_glyph -= page->first_glyph;
        k->in_order &=
            l.composition_line == at && l.input_line == at && (!flow || boxes[i].order == at);
        lines[i] = l;
    }
    if (s != LITRYN_OK)
    {
        line_chunk_release(k);
        return s;
    }
    litryn_text_display_line_chunk_flows(k);
    *out = k;
    return LITRYN_OK;
}

/* Whether a chunk made by allocator `made` is kept where this display's chunks are. */
static bool kept_with(const litryn_text_display *r, litryn_allocator made)
{
    return litryn_allocator_is_valid(r->records) && made.user == r->records.user &&
           made.allocate == r->records.allocate && made.deallocate == r->records.deallocate;
}

/* The previous display's line chunk page p's lines are, when that display's page whose lines the
 * signer named for it (as geometry took them or reused its records) holds them as this page would:
 * on the same paper, with glyph counts where this page has glyphs, kept where this display's
 * chunks are. */
static const litryn_text_display_line_chunk *lines_from(const litryn_text_display *r,
                                                        const litryn_glyph_geometry_view *g,
                                                        const litryn_text_display_signer *signer,
                                                        const litryn_text_display_view *o, size_t p,
                                                        bool lanes)
{
    if (!signer || !signer->lines_from || !o || !o->page_lines || p >= signer->pages)
    {
        return NULL;
    }
    const size_t q = signer->lines_from[p];
    if (q >= o->page_count || !o->page_lines[q].chunk)
    {
        return NULL;
    }
    const litryn_text_display_line_chunk *k = o->page_lines[q].chunk;
    const litryn_page_box *now = &r->view.page_boxes[p];
    const litryn_page_box *was = &o->page_boxes[q];
    if (k->count != g->pages[p].line_count || (!k->counted && litryn_glyph_geometry_built(g, p)) ||
        !k->boxes != !r->view.framed || !k->columns != !lanes || !kept_with(r, k->allocator) ||
        (!r->view.framed && (now->body_left != was->body_left || now->body_top != was->body_top)))
    {
        return NULL;
    }
    return k;
}

/* Account for changes of placement while placing pages. A shared
 * chunk at the same indices has the same physical lines. A rebuilt
 * page only needs comparison up to the first difference; one whose lines
 * either display does not hold is not compared. This is a
 * diagnostic, never evidence that the page or its contents can be kept. */
static bool placement_differs(const litryn_text_display_line_chunk *k,
                              const litryn_text_display_line_chunk *old)
{
    if (k == old)
    {
        return false;
    }
    if (k->count != old->count || !k->boxes != !old->boxes || !k->columns != !old->columns)
    {
        return true;
    }
    for (size_t i = 0; i < k->count; ++i)
    {
        const litryn_glyph_geometry_line *x = &k->lines[i];
        const litryn_glyph_geometry_line *y = &old->lines[i];
        if (x->block_start != y->block_start || x->baseline != y->baseline ||
            x->block_end != y->block_end || x->inline_origin != y->inline_origin ||
            x->turned != y->turned || x->nudge[0] != y->nudge[0] || x->nudge[1] != y->nudge[1] ||
            (k->boxes && !litryn_line_box_equal(k->boxes[i], old->boxes[i])) ||
            (k->columns && !litryn_line_box_equal(k->columns[i], old->columns[i])))
        {
            return true;
        }
    }
    return false;
}

/* Each placed range's column (litryn_text_display_view.placed_columns). */
static litryn_result place_columns(litryn_text_display *r, const litryn_publishing_flow_view *flow)
{
    const size_t count = r->view.placed_count;
    REQUIRE(count && count <= SIZE_MAX / sizeof(litryn_line_box));
    TRY(litryn_allocate(r->allocator, count * sizeof(litryn_line_box), _Alignof(litryn_line_box),
                        (void **)&r->placed_columns));
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_glyph_placed_range *at = &r->view.placed[i];
        REQUIRE(at->column < flow->column_count);
        const litryn_publishing_column_box *box = &flow->columns[at->column].box;
        REQUIRE(box->page == at->page);
        r->placed_columns[i] = (litryn_line_box){.left = box->left,
                                                 .top = box->top,
                                                 .right = box->right,
                                                 .bottom = box->bottom,
                                                 .page = at->page,
                                                 .frame = box->frame};
    }
    r->view.placed_columns = r->placed_columns;
    r->view.counted.walked += count;
    return LITRYN_OK;
}

/* Page p's lines (one or more, geometry placed them): the previous display's chunk where
 * lines_from names it (under verify only when built equal), else built. */
static litryn_result hold_lines(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                const litryn_publishing_flow_view *flow,
                                litryn_publishing_flow_lines *flow_lines, bool lanes,
                                const litryn_text_display_signer *signer,
                                const litryn_text_display_view *o, size_t p)
{
    litryn_text_display_page_lines *e = &r->lines[p];
    const litryn_text_display_line_chunk *was = lines_from(r, g, signer, o, p, lanes);
    if (was && !r->verify)
    {
        ++((litryn_text_display_line_chunk *)(void *)was)->references;
        e->chunk = was;
        return LITRYN_OK;
    }
    litryn_text_display_line_chunk *k = NULL;
    TRY(build_lines(r, g, flow, flow_lines, p, &k));
    r->view.counted.made += k->count;
    e->chunk = k;
    REQUIRE(!was || line_chunks_equal(k, was, k->counted));
    /* Built under verify where it was taken, it is that chunk proved, and keeps its id. */
    if (was)
    {
        k->id = was->id;
    }
    else
    {
        TRY(litryn_record_id_take(r->ids, &k->id));
    }
    if (k->box_chunk)
    {
        litryn_page_line_boxes_number(k->box_chunk, k->id);
    }
    return LITRYN_OK;
}

/* What the numbers of page p's lines count from: of each flow, its first line there. */
static void line_bases(const litryn_text_display *r, size_t p, litryn_text_display_page_lines *e)
{
    const litryn_text_display_view *d = &r->view;
    bool known[LITRYN_PAGE_FLOWS] = {false};
    for (size_t i = e->range; i < d->placed_count && d->placed[i].page == p; ++i)
    {
        const litryn_glyph_placed_range *at = &d->placed[i];
        if (!known[at->flow])
        {
            const litryn_line_compose_line first =
                litryn_line_compose_line_at(r->compose, at->composition);
            e->from[at->flow] = (litryn_text_display_line_base){.line = at->composition,
                                                                .paragraph = first.paragraph,
                                                                .logical = first.logical_start,
                                                                .order = at->composition};
            known[at->flow] = true;
        }
    }
}

/* Each page's entry, and its lines where geometry placed them. */
static litryn_result place_lines(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                 const litryn_publishing_flow_view *flow, bool lanes,
                                 const litryn_text_display_signer *signer,
                                 const litryn_text_display_view *o)
{
    litryn_publishing_flow_lines flow_lines;
    if (flow)
    {
        TRY(litryn_publishing_flow_read(g->flow, &flow_lines));
    }
    const size_t blocks =
        (g->line_count + LITRYN_TEXT_DISPLAY_LINE_BLOCK - 1) / LITRYN_TEXT_DISPLAY_LINE_BLOCK;
    if (blocks)
    {
        REQUIRE(blocks <= SIZE_MAX / sizeof(size_t));
        TRY(litryn_allocate(r->allocator, blocks * sizeof(size_t), _Alignof(size_t),
                            (void **)&r->line_blocks));
        r->line_block_count = blocks;
        for (size_t p = 0, b = 0; b < blocks; ++b)
        {
            const size_t first = b * LITRYN_TEXT_DISPLAY_LINE_BLOCK;
            while (p + 1 < g->page_count && g->pages[p + 1].first_line <= first)
            {
                ++p;
            }
            r->line_blocks[b] = p;
        }
        r->view.line_blocks = r->line_blocks;
        r->view.counted.walked += blocks;
    }
    size_t range = 0;
    for (size_t p = 0; p < g->page_count; ++p)
    {
        const litryn_glyph_geometry_page *page = &g->pages[p];
        litryn_text_display_page_lines *e = &r->lines[p];
        ++r->view.counted.walked;
        *e = (litryn_text_display_page_lines){.first_line = page->first_line,
                                              .cluster = page->first_cluster,
                                              .glyph = page->first_glyph,
                                              .pending = !litryn_glyph_geometry_built(g, p)};
        if (!page->line_count)
        {
            continue;
        }
        while (range < g->placed_count && g->placed[range].line < page->first_line)
        {
            ++range;
        }
        REQUIRE(range < g->placed_count && g->placed[range].line == page->first_line &&
                g->placed[range].page == p);
        e->range = range;
        line_bases(r, p, e);
        if (litryn_glyph_geometry_page_placed(g, p))
        {
            TRY(hold_lines(r, g, flow, flow ? &flow_lines : NULL, lanes, signer, o, p));
        }
        else
        {
            REQUIRE(e->pending);
            TRY(flow && !r->placed_columns ? place_columns(r, flow) : LITRYN_OK);
        }
        if (o && o->page_lines && !r->view.lines_moved)
        {
            const litryn_text_display_line_chunk *old =
                p < o->page_count ? o->page_lines[p].chunk : NULL;
            r->view.lines_moved = p >= o->page_count ||
                                  o->page_lines[p].first_line != e->first_line ||
                                  (e->chunk && old && placement_differs(e->chunk, old));
        }
    }
    return LITRYN_OK;
}

/* The previous display's boxes for page p's lines, which geometry left unplaced in both: when its
 * page p's ranges stand in the same columns, and are the same lines counted from their flows'
 * first there. */
static const litryn_page_line_boxes *same_columns(const litryn_text_display *r,
                                                  const litryn_text_display_view *o, size_t p)
{
    const litryn_text_display_view *d = &r->view;
    if (!o || !o->page_lines || p >= o->page_count || !o->page_lines[p].unheld_boxes ||
        !kept_with(r, litryn_page_line_boxes_allocator(o->page_lines[p].unheld_boxes)))
    {
        return NULL;
    }
    const litryn_text_display_page_lines *now = &r->lines[p];
    const litryn_text_display_page_lines *was = &o->page_lines[p];
    size_t i = now->range;
    size_t j = was->range;
    for (; i < d->placed_count && d->placed[i].page == p; ++i, ++j)
    {
        const litryn_glyph_placed_range *x = &d->placed[i];
        if (j >= o->placed_count || o->placed[j].page != p || o->placed[j].count != x->count ||
            o->placed[j].flow != x->flow ||
            o->placed[j].composition - was->from[x->flow].line !=
                x->composition - now->from[x->flow].line ||
            !litryn_line_box_equal(o->placed_columns[j], d->placed_columns[i]))
        {
            return NULL;
        }
    }
    return j < o->placed_count && o->placed[j].page == p ? NULL : was->unheld_boxes;
}

/* The boxes of the lines geometry left unplaced before the last exact page, which the readers of
 * the exact lines count and keep by page (litryn_text_display_page_box_chunk). */
static litryn_result unheld_boxes(litryn_text_display *r, const litryn_text_display_view *o)
{
    litryn_text_display_view *d = &r->view;
    for (size_t p = 0; p < d->page_count && d->page_store[p].first_line < d->exact_lines; ++p)
    {
        litryn_text_display_page_lines *e = &r->lines[p];
        if (litryn_text_display_page_held(d, p))
        {
            continue;
        }
        const litryn_page_line_boxes *was = same_columns(r, o, p);
        ++d->counted.compared;
        if (was)
        {
            litryn_page_line_boxes_hold(was);
            e->unheld_boxes = was;
            continue;
        }
        const size_t count = d->page_store[p].line_count;
        litryn_line_box *boxes = NULL;
        TRY(litryn_page_line_boxes_create(litryn_allocator_is_valid(r->records) ? r->records
                                                                                : r->allocator,
                                          count, &e->unheld_boxes, &boxes));
        litryn_u64 number;
        TRY(litryn_record_id_take(r->ids, &number));
        litryn_page_line_boxes_number(e->unheld_boxes, number);
        d->counted.made += count;
        size_t line = 0;
        for (size_t i = e->range; i < d->placed_count && d->placed[i].page == p; ++i)
        {
            const litryn_glyph_placed_range *at = &d->placed[i];
            for (size_t k = 0; k < at->count; ++k)
            {
                REQUIRE(line < count);
                boxes[line] = d->placed_columns[i];
                boxes[line].page = at->flow;
                boxes[line++].order = at->composition + k - e->from[at->flow].line;
            }
        }
        REQUIRE(line == count);
    }
    return LITRYN_OK;
}

/* Under verify: each line is found again by its composition line
 * (litryn_text_display_composition_page), on its own page. */
static litryn_result lines_found_by_composition(const litryn_text_display *r)
{
    const litryn_text_display_view *d = &r->view;
    for (size_t li = 0; li < d->line_count; ++li)
    {
        size_t page = 0;
        size_t line = 0;
        REQUIRE(litryn_text_display_composition_page(
                    d, litryn_text_display_line_composition_line(d, li), &page, &line, NULL) &&
                page == litryn_text_display_line_page(d, li) && line == li);
    }
    return LITRYN_OK;
}

/* How many lines of each flow page p has, and whether each is the composition's line as far after
 * its flow's first one there. */
static bool page_in_order(const litryn_text_display *r, size_t p, size_t count[LITRYN_PAGE_FLOWS])
{
    const litryn_text_display_page_lines *e = &r->lines[p];
    const litryn_text_display_view *d = &r->view;
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        count[f] = e->chunk ? e->chunk->flows[f].count : 0;
    }
    if (e->chunk || !d->page_store[p].line_count)
    {
        return !e->chunk || e->chunk->in_order;
    }
    bool in_order = true;
    for (size_t i = e->range; i < d->placed_count && d->placed[i].page == p; ++i)
    {
        const litryn_glyph_placed_range *at = &d->placed[i];
        in_order &= at->composition - e->from[at->flow].line == count[at->flow];
        count[at->flow] += at->count;
    }
    return in_order;
}

/* A stopped display's lines before its last exact one in reading order (PUBLISHING "Pending
 * pages"). A line past the stop may be read before an exact one: a note set at an exact page's foot
 * is read after its paragraph, which runs on to a pending page. Each exact line's order is then its
 * rank among the exact lines' orders, so that they are [0, n) for n exact lines in the same order,
 * as every reader of a stopped display's lines requires; a line of a pending page between exact
 * ones (litryn_text_display_view.pending) is ranked after them, and is never read. */
static litryn_result rank_exact_lines(litryn_text_display *r)
{
    const size_t lines = r->view.line_count;
    const size_t bound = r->view.exact_lines;
    /* Where each flow's lines follow one another in order, page after page, and all of a flow come
     * before the next one's, a line's rank counts lines alone: one difference for each flow of a
     * page. Of exact lines and of pending ones, those of each flow. */
    bool numbered = true;
    size_t held[2][LITRYN_PAGE_FLOWS] = {{0}};
    size_t next = 0; /* The least number the next line may have. */
    size_t p = 0;
    for (size_t f = 0; numbered && f < LITRYN_PAGE_FLOWS; ++f)
    {
        for (p = 0; p < r->view.page_count && r->view.page_store[p].first_line < bound; ++p)
        {
            size_t count[LITRYN_PAGE_FLOWS];
            numbered &=
                page_in_order(r, p, count) && (!count[f] || r->lines[p].from[f].line >= next);
            next = count[f] ? r->lines[p].from[f].line + count[f] : next;
            held[!litryn_text_display_page_exact(&r->view, p)][f] += count[f];
        }
    }
    if (numbered)
    {
        size_t at[2][LITRYN_PAGE_FLOWS]; /* The rank of the next line of a kind. */
        size_t rank = 0;
        for (size_t k = 0; k < 2 * LITRYN_PAGE_FLOWS; ++k)
        {
            at[k / LITRYN_PAGE_FLOWS][k % LITRYN_PAGE_FLOWS] = rank;
            rank += held[k / LITRYN_PAGE_FLOWS][k % LITRYN_PAGE_FLOWS];
        }
        REQUIRE(rank == bound);
        for (size_t i = 0; i < p; ++i)
        {
            size_t count[LITRYN_PAGE_FLOWS];
            (void)page_in_order(r, i, count);
            size_t *of = at[!litryn_text_display_page_exact(&r->view, i)];
            for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
            {
                r->lines[i].from[f].order = count[f] ? of[f] : 0;
                of[f] += count[f];
            }
        }
        return LITRYN_OK;
    }
    size_t exact = 0;
    for (size_t i = 0; i < bound; ++i)
    {
        exact += litryn_text_display_line_exact(&r->view, i);
    }
    bool read = exact == bound;
    for (size_t i = 0; i < bound; ++i)
    {
        const size_t order = litryn_text_display_line_box(&r->view, i).order;
        REQUIRE(order < lines);
        read &= order < exact;
    }
    if (read)
    {
        return LITRYN_OK;
    }
    REQUIRE(lines <= SIZE_MAX / sizeof(size_t));
    size_t *rank = NULL;
    TRY(litryn_allocate(r->allocator, lines * sizeof(size_t), _Alignof(size_t), (void **)&rank));
    litryn_result s = litryn_allocate(r->allocator, bound * sizeof(size_t), _Alignof(size_t),
                                      (void **)&r->ranked);
    if (s != LITRYN_OK)
    {
        litryn_deallocate(r->allocator, rank, lines * sizeof(size_t), _Alignof(size_t));
        return s;
    }
    memset(rank, 0, lines * sizeof(size_t));
    /* 1: an exact line's order, 2: a pending one's before the bound. */
    for (size_t i = 0; i < bound; ++i)
    {
        rank[litryn_text_display_line_box(&r->view, i).order] =
            litryn_text_display_line_exact(&r->view, i) ? 1 : 2;
    }
    for (size_t order = 0, now = 0, later = exact; order < lines; ++order)
    {
        const size_t kind = rank[order];
        rank[order] = kind == 2 ? later : now;
        now += kind == 1;
        later += kind == 2;
    }
    for (size_t i = 0; i < bound; ++i)
    {
        r->ranked[i] = rank[litryn_text_display_line_box(&r->view, i).order];
    }
    r->view.ranked_orders = r->ranked;
    litryn_deallocate(r->allocator, rank, lines * sizeof(size_t), _Alignof(size_t));
    return LITRYN_OK;
}

/* Frame positions already include their authored origin. Margins describe page
 * furniture, not another translation of glyphs or a substitute frame measure. */
static litryn_result frame_paper(litryn_text_display *r, const litryn_publishing_view *model)
{
    REQUIRE(model->page_count == r->view.page_count);
    for (size_t i = 0; i < model->page_count; ++i)
    {
        TRY(litryn_text_display_frame_box(model, i, &r->view.page_store[i],
                                          (litryn_page_box *)r->view.page_boxes + i));
    }
    return LITRYN_OK;
}

/* A cluster is struck only when one struck interval covers all of its bytes, so
 * a partly struck grapheme is not. A generated insertion (a discretionary
 * hyphen) has no bytes and follows the original byte before its break. */
static bool struck_cluster(const litryn_text_display_strike *spans, size_t span_count,
                           const litryn_line_compose_cluster *k)
{
    size_t start = k->logical_start;
    size_t length = k->logical_length;
    if (!length)
    {
        if (!start)
        {
            return false;
        }
        --start;
        length = 1;
    }
    size_t lo = 0;
    size_t hi = span_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_text_display_strike *m = &spans[mid];
        if (m->logical_start + m->logical_length <= start)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < span_count && spans[lo].logical_start <= start &&
           length <= spans[lo].logical_start + spans[lo].logical_length - start;
}

/* The color of a cluster's first byte; a generated insertion takes the byte before it. */
static litryn_text_display_color cluster_color(const litryn_text_display_request *q,
                                               const litryn_line_compose_cluster *k)
{
    size_t start = k->logical_start;
    if (!k->logical_length && start)
    {
        --start;
    }
    size_t lo = 0;
    size_t hi = q->color_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_text_display_color *m = &q->colors[mid];
        if (m->logical_start + m->logical_length <= start)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < q->color_count && q->colors[lo].logical_start <= start
               ? q->colors[lo]
               : (litryn_text_display_color){0};
}

/* The text-stroke over a cluster's first byte, as cluster_color finds its colour; NULL for none.
 */
static const litryn_text_display_line *cluster_stroke(const litryn_text_display_request *q,
                                                      const litryn_line_compose_cluster *k)
{
    size_t start = k->logical_start;
    if (!k->logical_length && start)
    {
        --start;
    }
    size_t lo = 0;
    size_t hi = q->stroke_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_text_display_line *m = &q->strokes[mid];
        if (m->logical_start + m->logical_length <= start)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < q->stroke_count && q->strokes[lo].logical_start <= start ? &q->strokes[lo] : NULL;
}

/* A stroke's pen into a draw style (LANGUAGE §5): its width where set, else 1pt. */
static litryn_result stroke_style(const litryn_text_display_line *stroke,
                                  litryn_text_draw_style *style)
{
    if (!stroke)
    {
        return LITRYN_OK;
    }
    const litryn_quantity_length point = {.absolute = {1, 72, false}, .em = {0, 1, false}};
    litryn_layout_unit width = 0;
    TRY(litryn_layout_from_length(stroke->set & 1u ? stroke->width : point, &width));
    if (width <= 0 || !stroke->color)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    style->stroke_width = width;
    style->stroke_color = stroke->color;
    style->stroke_ink = stroke->ink;
    style->stroke_join = stroke->set & 8u ? stroke->join : 0;
    return LITRYN_OK;
}

/* A text line's ink, from its text's: the colour's own, without how the glyphs print (a text
 * line knocks out, LANGUAGE §5). */
static litryn_ink rule_ink(litryn_ink ink)
{
    ink.flags &= (unsigned char)~(LITRYN_INK_OVERPRINT | LITRYN_INK_KNOCKOUT);
    return ink;
}

/* A kind's line over a cluster's first byte, as cluster_color finds its colour; NULL for the
 * face's line in the text's colour. */
static const litryn_text_display_line *cluster_line(const litryn_text_display_request *q,
                                                    size_t kind,
                                                    const litryn_line_compose_cluster *k)
{
    size_t start = k->logical_start;
    if (!k->logical_length && start)
    {
        --start;
    }
    const litryn_text_display_line *lines = q->rule_lines[kind];
    const size_t count = q->rule_line_counts[kind];
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_text_display_line *m = &lines[mid];
        if (m->logical_start + m->logical_length <= start)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < count && lines[lo].logical_start <= start ? &lines[lo] : NULL;
}

/* A signed length (a line's offset) in layout units: zero, or its magnitude's, signed. */
static litryn_result signed_layout(litryn_quantity_length v, litryn_layout_unit *out)
{
    if (!v.absolute.numerator && !v.em.numerator)
    {
        *out = 0;
        return LITRYN_OK;
    }
    litryn_quantity_length magnitude = v;
    magnitude.absolute.negative = false;
    TRY(litryn_layout_from_length(magnitude, out));
    *out = v.absolute.negative ? -*out : *out;
    return LITRYN_OK;
}

/* Whether two lines' dashes are the same (none for the face's line): one list of the request's. */
static bool same_dash(const litryn_text_display_line *a, const litryn_text_display_line *b)
{
    return (a && a->dash_count ? a->dash : 0) == (b && b->dash_count ? b->dash : 0);
}

/* The rules a display's dashed and bent lines add beyond one per run: `extra` of them so far, at
 * most `budget`, the rules the caller's storage quota has room for (each dash or piece is one
 * rule, so tiny dashes are bounded work, never a fixed count). */
typedef struct rule_work
{
    size_t extra, budget;
} rule_work;

/* A run of a line as its rules: the whole run, or for a dashed line (`drawn`, LANGUAGE §5) one
 * rule per dash, on and off alternately from the run's left edge, an odd list read twice, the last
 * dash cut at its end. Each dash past the first counts in `extra`. */
/* A line bent onto a path (line_bent), whose rules are put a piece per cluster. */
typedef struct bent_line
{
    const litryn_glyph_geometry_view *geometry;
    size_t line;                                 /* Its index in geometry->lines. */
    const litryn_text_display_cluster *clusters; /* The line's first. */
} bent_line;

/* One rule of a run, or on a bent line its pieces (litryn_text_rule.bent): the parts of
 * [inline_start, inline_end) over each inked cluster, in line order left to right, each with that
 * cluster's first glyph's turn. Every piece past the first is counted in `work`, bounded as dashes
 * are. */
static litryn_result put_piece(const litryn_text_display *r, litryn_text_rule *rules, size_t *count,
                               rule_work *work, const litryn_text_rule *piece,
                               const bent_line *bent)
{
    if (!bent)
    {
        if (rules)
        {
            REQUIRE(*count < r->view.rule_count);
            rules[*count] = *piece;
        }
        ++*count;
        return LITRYN_OK;
    }
    const litryn_glyph_geometry_view *g = bent->geometry;
    const size_t n = litryn_glyph_geometry_line_at(g, bent->line).cluster_count;
    REQUIRE(n);
    /* Left to right: a right-to-left line's clusters stand in descending order. */
    const litryn_glyph_geometry_cluster *head = &bent->clusters[0].geometry;
    const litryn_glyph_geometry_cluster *tail = &bent->clusters[n - 1].geometry;
    const bool descending =
        (head->inline_start < head->inline_end ? head->inline_start : head->inline_end) >
        (tail->inline_start < tail->inline_end ? tail->inline_start : tail->inline_end);
    bool first = true;
    for (size_t m = 0; m < n; ++m)
    {
        const litryn_glyph_geometry_cluster *k =
            &bent->clusters[descending ? n - 1 - m : m].geometry;
        if (k->suppressed || k->display_empty || !k->glyph_count)
        {
            continue;
        }
        const litryn_layout_unit low =
            k->inline_start < k->inline_end ? k->inline_start : k->inline_end;
        const litryn_layout_unit high =
            k->inline_start < k->inline_end ? k->inline_end : k->inline_start;
        const litryn_layout_unit from = low > piece->inline_start ? low : piece->inline_start;
        const litryn_layout_unit to = high < piece->inline_end ? high : piece->inline_end;
        if (from >= to)
        {
            continue;
        }
        if (!first && ++work->extra > work->budget)
        {
            return LITRYN_ERROR_LIMIT;
        }
        first = false;
        REQUIRE(k->first_glyph < g->glyph_count);
        if (rules)
        {
            REQUIRE(*count < r->view.rule_count);
            const litryn_glyph_turn t_at =
                litryn_glyph_geometry_turn_at(g, bent->line, k->first_glyph);
            const litryn_glyph_turn *t = &t_at;
            rules[*count] = *piece;
            rules[*count].inline_start = from;
            rules[*count].inline_end = to;
            memcpy(rules[*count].axes, t->axes, sizeof(t->axes));
            memcpy(rules[*count].place, t->place, sizeof(t->place));
            memcpy(rules[*count].anchor, t->anchor, sizeof(t->anchor));
            rules[*count].bent = true;
        }
        ++*count;
    }
    return LITRYN_OK;
}

/* A run's rule, or its dashes (each from the run's start in line space, so a bent line's dashes
 * run on across its clusters), each put by put_piece. */
static litryn_result put_run(const litryn_text_display *r, const litryn_stop_table *stops,
                             litryn_text_rule *rules, size_t *count, rule_work *work,
                             const litryn_text_rule *span, const litryn_text_display_line *drawn,
                             const bent_line *bent)
{
    if (!drawn || !drawn->dash_count)
    {
        return put_piece(r, rules, count, work, span, bent);
    }
    const litryn_quantity_length *dash = NULL;
    size_t n = 0;
    REQUIRE(litryn_stop_table_dash(stops, drawn->dash, &dash, &n) && n == drawn->dash_count);
    const size_t period = n % 2 ? 2 * n : n;
    REQUIRE(period >= n);
    litryn_layout_unit at = span->inline_start;
    bool first = true;
    for (size_t k = 0; at < span->inline_end; k = (k + 1) % period)
    {
        litryn_layout_unit length = 0;
        TRY(litryn_layout_from_length(dash[k % n], &length));
        REQUIRE(length > 0);
        const litryn_layout_unit end =
            length >= span->inline_end - at ? span->inline_end : at + length;
        if (!(k & 1u))
        {
            if (!first && ++work->extra > work->budget)
            {
                return LITRYN_ERROR_LIMIT;
            }
            first = false;
            litryn_text_rule dash_piece = *span;
            dash_piece.inline_start = at;
            dash_piece.inline_end = end;
            TRY(put_piece(r, rules, count, work, &dash_piece, bent));
        }
        else if (work->extra > work->budget)
        {
            return LITRYN_ERROR_LIMIT; /* Gaps too, so tiny dashes are bounded work. */
        }
        at = end;
    }
    return LITRYN_OK;
}

/* Two passes over page-local clusters: count, then fill the exact array. Rules stay in line order
 * so a line's decorations paint together. */
static size_t first_rule(const litryn_text_display_view *d, size_t line);

/* A maths glyph's size (LANGUAGE §12): `percent` of its run's, exact. */
static litryn_result math_size(litryn_quantity_length size, litryn_u32 percent,
                               litryn_quantity_length *out)
{
    if (percent == 100)
    {
        *out = size;
        return LITRYN_OK;
    }
    litryn_quantity ratio;
    litryn_quantity product;
    litryn_quantity_outcome outcome;
    litryn_result s = litryn_quantity_scalar(percent, 100, false, &outcome, &ratio);
    if (s == LITRYN_OK && outcome == LITRYN_QUANTITY_EVALUATED)
    {
        s = litryn_quantity_binary(
            (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = size}, ratio,
            LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome, &product);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (outcome != LITRYN_QUANTITY_EVALUATED || product.kind != LITRYN_QUANTITY_LENGTH)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = product.as.length;
    return LITRYN_OK;
}

/* A maths rule (LANGUAGE §12) from its glyph pair: its edges on the maths grid from its
 * piece's start on the baseline, each materialized once, drawn as a line of that width whose
 * centre the writers place exactly at its top (litryn_text_rule.line_set). */
static litryn_result math_rule(const litryn_text_display *r, const litryn_line_compose_view *c,
                               const litryn_line_compose_run *run,
                               const litryn_text_display_cluster *dc,
                               const litryn_glyph_geometry_line *line, size_t line_index,
                               const litryn_typesetting_glyph *at,
                               const litryn_typesetting_glyph *extent,
                               const litryn_text_display_request *q,
                               const litryn_line_compose_cluster *k, litryn_text_rule *out)
{
    (void)r;
    REQUIRE(run->units_per_em <= UINT32_MAX / (litryn_u32)LITRYN_MATH_GRID &&
            extent->x_offset > 0 && extent->y_offset > 0);
    const litryn_u32 grid = run->units_per_em * (litryn_u32)LITRYN_MATH_GRID;
    litryn_layout_unit size;
    TRY(litryn_layout_from_length(run->key.size, &size));
    litryn_layout_unit left;
    litryn_layout_unit right;
    litryn_layout_unit bottom;
    litryn_layout_unit top;
    TRY(litryn_layout_scale_design(at->x_offset, size, grid, &left));
    TRY(litryn_layout_scale_design((int64_t)at->x_offset + extent->x_offset, size, grid, &right));
    TRY(litryn_layout_scale_design(at->y_offset, size, grid, &bottom));
    TRY(litryn_layout_scale_design((int64_t)at->y_offset + extent->y_offset, size, grid, &top));
    const litryn_layout_unit width = top - bottom;
    REQUIRE(right > left && width > 0);
    /* Moved by its piece's spaces before it in a justified line, as the piece's glyphs are. */
    litryn_layout_unit moved = 0;
    if (dc->geometry.math_glue_delta)
    {
        TRY(litryn_math_glue_shift(litryn_line_compose_glyphs(c, k->first_glyph), k->glyph_count,
                                   size, run->units_per_em, dc->geometry.math_glue_delta,
                                   at->flags >> LITRYN_TYPESETTING_GLYPH_GLUE_SHIFT, &moved));
    }
    left += moved;
    right += moved;
    /* Maths in a prose script or shifted text stands on the shifted baseline, as its glyphs do. */
    litryn_layout_unit raised;
    TRY(litryn_layout_raise(run->key.size, run->key.shift, run->key.baseline_shift, &raised));
    const litryn_text_display_color colored = cluster_color(q, k);
    *out = (litryn_text_rule){.page = line->page,
                              .line = line_index,
                              .face = run->face,
                              .inline_start = dc->geometry.inline_start + left,
                              .inline_end = dc->geometry.inline_start + right,
                              .baseline = line->baseline - raised,
                              .materialized_size = size,
                              .units_per_em = run->units_per_em,
                              .kind = LITRYN_TEXT_RULE_UNDERLINE,
                              .color = colored.color,
                              .ink = rule_ink(colored.ink),
                              .gradient = colored.gradient,
                              .line_set = 3u,
                              .line_width = width,
                              /* From the baseline down to its top, plus half its width rounded
                               * up, which the writers' half-unit takes back exactly. */
                              .line_offset = -top + (width + 1) / 2};
    return LITRYN_OK;
}

/* A turned table cell's line turns as one rigid block by whole quarter turns (glyph geometry's
 * turn_cell): any of its glyphs' turns maps every point of the line, its rules' boxes too. */
static litryn_result rule_turn(const litryn_glyph_geometry_view *g, size_t line,
                               litryn_text_rule *out)
{
    const litryn_glyph_geometry_line l_at = litryn_glyph_geometry_line_at(g, line);
    const litryn_glyph_geometry_line *l = &l_at;
    REQUIRE(g->turned && l->glyph_count && l->first_glyph < g->glyph_count);
    const litryn_glyph_turn t_at = litryn_glyph_geometry_turn_at(g, line, l->first_glyph);
    const litryn_glyph_turn *t = &t_at;
    const int64_t one = INT64_C(1) << 32;
    const int64_t a = t->axes[0];
    const int64_t b = t->axes[1];
    REQUIRE(t->axes[3] == a && t->axes[2] == -b && ((a == 0) != (b == 0)) &&
            (a == one || a == -one || b == one || b == -one));
    memcpy(out->axes, t->axes, sizeof(out->axes));
    memcpy(out->place, t->place, sizeof(out->place));
    memcpy(out->anchor, t->anchor, sizeof(out->anchor));
    return LITRYN_OK;
}

/* Whether a turned line is bent onto a path rather than turned as one
 * rigid block by whole quarter turns (a turned table cell's, rule_turn): its glyphs' turns are not
 * one map, or not a quarter turn (a path's straight run at a slant). Its rules stay in line space
 * (litryn_text_rule.bent). */
static bool line_bent(const litryn_glyph_geometry_view *g, size_t line)
{
    const litryn_glyph_geometry_line l_at = litryn_glyph_geometry_line_at(g, line);
    const litryn_glyph_geometry_line *l = &l_at;
    if (!l->turned || !g->turned || !l->glyph_count || l->first_glyph > g->glyph_count ||
        l->glyph_count > g->glyph_count - l->first_glyph)
    {
        return false;
    }
    const litryn_glyph_turn a_at = litryn_glyph_geometry_turn_at(g, line, l->first_glyph);
    const litryn_glyph_turn *a = &a_at;
    const int64_t one = INT64_C(1) << 32;
    const int64_t x = a->axes[0];
    const int64_t y = a->axes[1];
    if (!(a->axes[3] == x && a->axes[2] == -y && (x == 0) != (y == 0) &&
          (x == one || x == -one || y == one || y == -one)))
    {
        return true;
    }
    int64_t origin[2];
    if (litryn_turn_point(a->axes, a->place, a->anchor, 0, 0, origin) != LITRYN_OK)
    {
        return true;
    }
    for (size_t k = l->first_glyph + 1; k < l->first_glyph + l->glyph_count; ++k)
    {
        const litryn_glyph_turn t_at = litryn_glyph_geometry_turn_at(g, line, k);
        const litryn_glyph_turn *t = &t_at;
        int64_t at[2];
        if (memcmp(t->axes, a->axes, sizeof(a->axes)) ||
            litryn_turn_point(t->axes, t->place, t->anchor, 0, 0, at) != LITRYN_OK ||
            at[0] != origin[0] || at[1] != origin[1])
        {
            return true;
        }
    }
    return false;
}

static litryn_result strike_rules(litryn_text_display *r, const litryn_line_compose_view *c,
                                  const litryn_text_display_request *q, size_t storage_limit,
                                  const size_t *reused, const litryn_glyph_geometry_view *geometry)
{
    const struct
    {
        const litryn_text_display_strike *spans;
        size_t count;
    } kinds[] = {{q->strikes, q->strike_count},
                 {q->underlines, q->underline_count},
                 {q->overlines, q->overline_count}};

    /* Maths rules (LANGUAGE §12): a fraction's bar or a radical's overbar, a glyph pair of
     * its object's cluster (LITRYN_TYPESETTING_GLYPH_MATH_RULE). */
    size_t maths = 0;
    const bool objects = litryn_text_sequence_has_objects(litryn_text_itemization_chunks(r->input));
    for (size_t i = 0; objects && i < c->run_count; ++i)
    {
        const litryn_line_compose_run_ref run = litryn_line_compose_run_at(c, i);
        if (!run.record->object)
        {
            continue;
        }
        const litryn_typesetting_glyph *glyphs = litryn_line_compose_glyphs(c, run.first_glyph);
        for (size_t g = 0; g < run.record->glyph_count; ++g)
        {
            maths += (glyphs[g].flags & LITRYN_TYPESETTING_GLYPH_MATH_RULE) != 0;
        }
    }
    if (!kinds[0].count && !kinds[1].count && !kinds[2].count && !maths)
    {
        return LITRYN_OK;
    }
    litryn_text_rule *rules = NULL;
    size_t count = 0;
    rule_work work = {.budget =
                          r->view.storage_bytes > storage_limit
                              ? 0
                              : (storage_limit - r->view.storage_bytes) / sizeof(litryn_text_rule)};
    for (int pass = 0; pass < 2; ++pass)
    {
        count = 0;
        work.extra = 0;
        for (size_t i = 0; i < r->view.exact_lines; ++i)
        {
            const size_t on = litryn_text_display_line_page(&r->view, i);
            if (!litryn_text_display_page_exact(&r->view, on))
            {
                const litryn_glyph_geometry_page *past = &r->view.page_store[on];
                i = past->first_line + past->line_count - 1;
                continue;
            }
            const litryn_glyph_geometry_line line_value =
                litryn_text_display_page_line(&r->view, on, i);
            const litryn_glyph_geometry_line *line = &line_value;
            REQUIRE(range(line->first_cluster, line->cluster_count, r->view.cluster_count));
            if (reused && reused[line->page] != SIZE_MAX)
            {
                /* The previous display's line: its rules, at this page and line. */
                const litryn_text_display_view *o = &q->previous->view;
                const size_t was = o->page_store[reused[line->page]].first_line +
                                   (i - r->view.page_store[line->page].first_line);
                for (size_t k = first_rule(o, was);
                     k < o->rule_count && o->rule_store[k].line == was; ++k)
                {
                    if (rules)
                    {
                        REQUIRE(count < r->view.rule_count);
                        rules[count] = o->rule_store[k];
                        rules[count].page = line->page;
                        rules[count].line = i;
                    }
                    ++count;
                }
                continue;
            }
            /* The line's clusters as its page's records give them. */
            const litryn_text_display_page_records *shown = &r->pages[line->page];
            REQUIRE(line->first_cluster >= shown->first_cluster &&
                    range(line->first_cluster - shown->first_cluster, line->cluster_count,
                          shown->cluster_count));
            run_scratch *held = &r->check;
            TRY(grow(r->allocator, (void **)&held->clusters, &held->cluster_room, 0,
                     line->cluster_count, sizeof(litryn_text_display_cluster),
                     _Alignof(litryn_text_display_cluster)));
            for (size_t j = 0; j < line->cluster_count; ++j)
            {
                held->clusters[j] = litryn_text_display_page_cluster(
                    shown, line->first_cluster - shown->first_cluster + j);
            }
            const bent_line bent_at = {.geometry = geometry, .line = i, .clusters = held->clusters};
            const bent_line *bent = line_bent(geometry, i) ? &bent_at : NULL;
            for (size_t kind = 0; kind < 3; ++kind)
            {
                if (!kinds[kind].count)
                {
                    continue;
                }
                bool open = false;
                litryn_text_rule span = {0};
                const litryn_text_display_line *span_drawn = NULL;
                for (size_t j = 0; j <= line->cluster_count; ++j)
                {
                    bool struck = false;
                    litryn_text_rule next = {0};
                    const litryn_text_display_line *drawn = NULL;
                    if (j < line->cluster_count)
                    {
                        const litryn_text_display_cluster *dc = &held->clusters[j];
                        if (dc->geometry.suppressed || dc->geometry.display_empty)
                        {
                            continue;
                        }
                        const litryn_line_compose_cluster k_value =
                            litryn_line_compose_cluster_at(c, dc->geometry.source_cluster);
                        const litryn_line_compose_cluster *k = &k_value;
                        struck = struck_cluster(kinds[kind].spans, kinds[kind].count, k);
                        if (struck)
                        {
                            const litryn_line_compose_run *run =
                                litryn_line_compose_run_at(c, k->run).record;
                            next = (litryn_text_rule){
                                .page = line->page,
                                .line = i,
                                .face = run->face,
                                .inline_start = dc->geometry.inline_start < dc->geometry.inline_end
                                                    ? dc->geometry.inline_start
                                                    : dc->geometry.inline_end,
                                .inline_end = dc->geometry.inline_start < dc->geometry.inline_end
                                                  ? dc->geometry.inline_end
                                                  : dc->geometry.inline_start,
                                .baseline = line->baseline,
                                .units_per_em = run->units_per_em,
                                .kind = (litryn_text_rule_kind)kind,
                                .color = cluster_color(q, k).color,
                                .ink = rule_ink(cluster_color(q, k).ink),
                                .gradient = cluster_color(q, k).gradient};
                            TRY(litryn_layout_from_length(run->key.size, &next.materialized_size));
                            if (line->turned && !bent)
                            {
                                TRY(rule_turn(geometry, i, &next));
                            }
                            /* A synthesized script's or shifted text's lines follow its baseline.
                             */
                            litryn_layout_unit raised;
                            TRY(litryn_layout_raise(run->key.size, run->key.shift,
                                                    run->key.baseline_shift, &raised));
                            next.baseline -= raised;
                            /* An underline or overline over a Han, Hiragana, Katakana,
                             * Bopomofo or Hangul run is drawn whole, as CSS's skip-ink `auto`
                             * leaves it: a rule of its own beside the others. */
                            static const char cjk[5][4] = {{'H', 'a', 'n', 'i'},
                                                           {'H', 'i', 'r', 'a'},
                                                           {'K', 'a', 'n', 'a'},
                                                           {'B', 'o', 'p', 'o'},
                                                           {'H', 'a', 'n', 'g'}};
                            bool whole = false;
                            for (size_t s = 0; !whole && s < 5; ++s)
                            {
                                whole = !memcmp(run->script.tag, cjk[s], 4);
                            }
                            next.line_set = whole ? LITRYN_TEXT_RULE_WHOLE : 0;
                            /* A line drawn as a line: its paint, width, offset and dash. */
                            drawn = cluster_line(q, kind, k);
                            if (drawn)
                            {
                                REQUIRE(drawn->gradient <= q->gradient_count &&
                                        (!drawn->gradient || q->gradients));
                                next.ink = drawn->color ? drawn->ink : next.ink;
                                next.gradient = drawn->color ? drawn->gradient : next.gradient;
                                next.color = drawn->color ? drawn->color : next.color;
                                next.line_set |= drawn->set;
                                if (drawn->set & 1u)
                                {
                                    TRY(litryn_layout_from_length(drawn->width, &next.line_width));
                                    REQUIRE(next.line_width > 0);
                                }
                                if (drawn->set & 2u)
                                {
                                    TRY(signed_layout(drawn->offset, &next.line_offset));
                                }
                            }
                        }
                    }
                    if (open && struck && next.face.value == span.face.value &&
                        next.materialized_size == span.materialized_size &&
                        next.baseline == span.baseline && next.units_per_em == span.units_per_em &&
                        next.color == span.color && litryn_ink_equal(&next.ink, &span.ink) &&
                        next.gradient == span.gradient && next.line_set == span.line_set &&
                        next.line_width == span.line_width &&
                        next.line_offset == span.line_offset &&
                        litryn_text_rule_turn_equal(&next, &span) && same_dash(drawn, span_drawn))
                    {
                        span.inline_start = next.inline_start < span.inline_start
                                                ? next.inline_start
                                                : span.inline_start;
                        span.inline_end =
                            next.inline_end > span.inline_end ? next.inline_end : span.inline_end;
                        continue;
                    }
                    if (open && span.inline_start < span.inline_end)
                    {
                        TRY(put_run(r, q->stops, rules, &count, &work, &span, span_drawn, bent));
                    }
                    open = struck;
                    span = next;
                    span_drawn = drawn;
                }
            }
            for (size_t j = 0; maths && j < line->cluster_count; ++j)
            {
                const litryn_text_display_cluster *dc = &held->clusters[j];
                const litryn_line_compose_cluster k_value =
                    litryn_line_compose_cluster_at(c, dc->geometry.source_cluster);
                const litryn_line_compose_cluster *k = &k_value;
                const litryn_line_compose_run *run = litryn_line_compose_run_at(c, k->run).record;
                if (!run->object || dc->geometry.suppressed)
                {
                    continue;
                }
                const litryn_typesetting_glyph *cluster_glyphs =
                    litryn_line_compose_glyphs(c, k->first_glyph);
                for (size_t g = 0; g + 1 < k->glyph_count; ++g)
                {
                    const litryn_typesetting_glyph *at = &cluster_glyphs[g];
                    if (!(at->flags & LITRYN_TYPESETTING_GLYPH_MATH_RULE))
                    {
                        continue;
                    }
                    const litryn_typesetting_glyph *extent = &cluster_glyphs[++g];
                    if (rules)
                    {
                        REQUIRE(count < r->view.rule_count);
                        TRY(math_rule(r, c, run, dc, line, i, at, extent, q, k, &rules[count]));
                    }
                    ++count;
                }
            }
        }
        if (pass == 0)
        {
            if (!count)
            {
                return LITRYN_OK;
            }
            if (count - work.extra > r->view.cluster_count * 3 + maths ||
                r->view.storage_bytes > storage_limit ||
                count > (storage_limit - r->view.storage_bytes) / sizeof(litryn_text_rule))
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(litryn_text_display_copy(r->allocator, NULL, count, sizeof(litryn_text_rule),
                                         _Alignof(litryn_text_rule), (const void **)&rules));
            /* Owned by the result from here; destroy releases it on any failure. */
            r->view.rule_store = rules;
            r->view.rule_count = count;
            r->view.storage_bytes += count * sizeof(litryn_text_rule);
        }
    }
    REQUIRE(count == r->view.rule_count);
    return LITRYN_OK;
}

static litryn_result fit(size_t value, litryn_u32 *out)
{
    if (value >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_u32)value;
    return LITRYN_OK;
}

/* value + delta, either sign, checked. */
static litryn_result shift(litryn_layout_unit *value, litryn_layout_unit delta)
{
    if ((delta > 0 && *value > INT64_MAX - delta) || (delta < 0 && *value < INT64_MIN - delta))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *value += delta;
    return LITRYN_OK;
}

static litryn_result offset(litryn_layout_unit to, litryn_layout_unit from, litryn_layout_unit *out)
{
    if ((from < 0 && to > INT64_MAX + from) || (from > 0 && to < INT64_MIN + from))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = to - from;
    return LITRYN_OK;
}

static bool same_cluster(const litryn_text_display_cluster *, const litryn_text_display_cluster *);
static bool same_draw(const litryn_text_draw *, const litryn_text_draw *);

/* By how much a record's numbers in the composition and in its text moved, modulo size_t. */
typedef struct record_shift
{
    size_t cluster, mapping, text, logical;
} record_shift;

/* Whether composition cluster `source`, read as kc, gives a record what the previous display's
 * cluster x holds of its text, with its numbers moved by *by: the shift the `first` record of a
 * line or a page sets and every other one has. The glyphs alone do not say so: a no-break space
 * set with the space's glyph is a byte longer. */
static bool record_moved(const litryn_line_compose_view *c, const litryn_line_compose_cluster *kc,
                         size_t source, const litryn_text_display_cluster *x, bool first,
                         record_shift *by)
{
    const record_shift now = {
        source - x->geometry.source_cluster, kc->first_mapping - x->first_mapping,
        kc->display_start - x->text_start, kc->logical_start - x->logical_start};
    if (kc->logical_length != x->logical_length || kc->mapping_count != x->mapping_count ||
        kc->display_length != x->text_length ||
        litryn_line_compose_run_at(c, kc->run).record->level != x->level ||
        litryn_line_compose_run_at(c, kc->run).record->direction != x->direction ||
        (!first && (now.cluster != by->cluster || now.mapping != by->mapping ||
                    now.text != by->text || now.logical != by->logical)))
    {
        return false;
    }
    *by = now;
    return true;
}

/* Whether built line li's records (clusters, draws and their styles) are exactly what taking line
 * pl of the previous display would give it: its records moved by the difference of the two lines'
 * baselines and inline origins and, in the composition and its text, by one shift for the whole
 * line, each draw's style equal to the one it had. */
static bool line_as_taken(const litryn_text_display *r, const litryn_glyph_geometry_view *g,
                          const litryn_line_compose_view *c, const litryn_text_display_view *o,
                          size_t li, size_t pl)
{
    litryn_line_compose_reader cluster_reader = litryn_line_compose_read(c);
    const litryn_glyph_geometry_line line_at = litryn_glyph_geometry_line_at(g, li);
    const litryn_glyph_geometry_line *line = &line_at;
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(o, pl);
    if (was.page >= o->page_count || !line->cluster_count || was.turned ||
        line->cluster_count != was.cluster_count || line->glyph_count != was.glyph_count ||
        line->composition_line >= c->line_count)
    {
        return false;
    }
    const litryn_text_display_page_records *from_page = &o->record_store[was.page];
    if ((!from_page->chunk && !from_page->wide_clusters) ||
        was.first_cluster < from_page->first_cluster ||
        was.first_cluster - from_page->first_cluster + was.cluster_count >
            from_page->cluster_count ||
        (was.glyph_count &&
         (was.first_glyph < from_page->first_draw ||
          was.first_glyph - from_page->first_draw + was.glyph_count > from_page->draw_count)))
    {
        return false;
    }
    /* Both lines where they stand on their papers, as their records do. */
    const litryn_glyph_geometry_line shown = litryn_text_display_line_at(&r->view, li);
    const litryn_text_display_page_records *built_page = &r->pages[line->page];
    litryn_layout_unit across;
    litryn_layout_unit down;
    if (offset(shown.inline_origin, was.inline_origin, &across) != LITRYN_OK ||
        offset(shown.baseline, was.baseline, &down) != LITRYN_OK || !built_page->chunk ||
        line->first_cluster < built_page->first_cluster ||
        line->first_cluster - built_page->first_cluster + line->cluster_count >
            built_page->cluster_count ||
        line->first_glyph < built_page->first_draw ||
        line->first_glyph - built_page->first_draw + line->glyph_count > built_page->draw_count)
    {
        return false;
    }
    const litryn_line_compose_line cl_at = litryn_line_compose_line_at(c, line->composition_line);
    const litryn_line_compose_line *cl = &cl_at;
    record_shift by = {0};
    size_t glyphs_by = 0;
    bool drawn_before = false;
    for (size_t k = 0; k < line->cluster_count; ++k)
    {
        const litryn_text_display_cluster taken = litryn_text_display_page_cluster(
            from_page, was.first_cluster + k - from_page->first_cluster);
        const litryn_glyph_geometry_cluster *x = &taken.geometry;
        if (x->line != pl || x->first_glyph < was.first_glyph ||
            !range(x->first_glyph - was.first_glyph, x->glyph_count, line->glyph_count) ||
            x->visual_ordinal >= cl->visual_cluster_count)
        {
            return false;
        }
        const size_t source =
            litryn_line_compose_visual_at(c, cl->first_visual_cluster + x->visual_ordinal);
        if (source >= c->cluster_count)
        {
            return false;
        }
        const litryn_line_compose_cluster kc =
            litryn_line_compose_read_cluster(&cluster_reader, source);
        if (kc.run >= c->run_count || x->glyph_count > kc.glyph_count ||
            !record_moved(c, &kc, source, &taken, !k, &by))
        {
            return false;
        }
        litryn_glyph_geometry_cluster geometry = *x;
        if (fit(source, &geometry.source_cluster) != LITRYN_OK ||
            fit(line->page, &geometry.page) != LITRYN_OK || fit(li, &geometry.line) != LITRYN_OK ||
            fit(line->first_glyph + (x->first_glyph - was.first_glyph), &geometry.first_glyph) !=
                LITRYN_OK ||
            shift(&geometry.inline_start, across) != LITRYN_OK ||
            shift(&geometry.inline_end, across) != LITRYN_OK)
        {
            return false;
        }
        const litryn_text_display_cluster expected = {
            .geometry = geometry,
            .logical_start = kc.logical_start,
            .logical_length = kc.logical_length,
            .first_mapping = kc.first_mapping,
            .mapping_count = kc.mapping_count,
            .text_start = kc.display_start,
            .text_length = kc.display_length,
            .level = litryn_line_compose_run_at(c, kc.run).record->level,
            .direction = litryn_line_compose_run_at(c, kc.run).record->direction};
        const litryn_text_display_cluster built = litryn_text_display_page_cluster(
            built_page, line->first_cluster + k - built_page->first_cluster);
        if (!same_cluster(&expected, &built))
        {
            return false;
        }
        for (size_t j = 0; j < x->glyph_count; ++j)
        {
            const litryn_text_draw before = litryn_text_display_page_draw(
                from_page, x->first_glyph + j - from_page->first_draw);
            const size_t glyph_by = kc.first_glyph + j - before.geometry.source_glyph;
            if (before.style < from_page->first_style ||
                before.style - from_page->first_style >= from_page->style_count ||
                (drawn_before && glyph_by != glyphs_by))
            {
                return false;
            }
            glyphs_by = glyph_by;
            drawn_before = true;
            litryn_glyph_geometry_glyph glyph = before.geometry;
            if (fit(kc.first_glyph + j, &glyph.source_glyph) != LITRYN_OK ||
                fit(source, &glyph.source_cluster) != LITRYN_OK ||
                fit(line->page, &glyph.page) != LITRYN_OK || fit(li, &glyph.line) != LITRYN_OK ||
                fit(line->first_cluster + k, &glyph.cluster) != LITRYN_OK ||
                shift(&glyph.inline_origin, across) != LITRYN_OK ||
                shift(&glyph.block_origin, down) != LITRYN_OK)
            {
                return false;
            }
            const litryn_text_draw drawn = litryn_text_display_page_draw(
                built_page, geometry.first_glyph + j - built_page->first_draw);
            const litryn_text_draw expected_draw = {.geometry = glyph, .style = drawn.style};
            if (!same_draw(&expected_draw, &drawn) || drawn.style < built_page->first_style ||
                drawn.style - built_page->first_style >= built_page->style_count ||
                !draw_style_equal(&built_page->styles[drawn.style - built_page->first_style],
                                  &r->view,
                                  &from_page->styles[before.style - from_page->first_style], o))
            {
                return false;
            }
        }
    }
    return true;
}

/* Line li's place in the run chunk that holds its records, on a page of these records; NULL for
 * none. */
static const litryn_text_display_run_line *chunk_line(const litryn_text_display_page_records *b,
                                                      const litryn_glyph_geometry_line *line,
                                                      size_t li)
{
    return line->cluster_count && line->first_cluster >= b->first_cluster
               ? litryn_text_display_run_line_of(b, line->first_cluster - b->first_cluster, false,
                                                 li)
               : NULL;
}

/* Whether built line li's records are the same run chunk's line as line pl's of the previous
 * display: then they are that line's records moved, a run chunk holding its run's lines' records
 * wherever they stand. */
static bool same_run_line(const litryn_text_display *r, const litryn_glyph_geometry_view *g,
                          const litryn_text_display_view *o, size_t li, size_t pl)
{
    const litryn_glyph_geometry_line line = litryn_glyph_geometry_line_at(g, li);
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(o, pl);
    if (line.cluster_count != was.cluster_count || line.glyph_count != was.glyph_count ||
        was.page >= o->page_count || was.turned || line.turned)
    {
        return false;
    }
    const litryn_text_display_run_line *at = chunk_line(&r->pages[line.page], &line, li);
    return at && at == chunk_line(&o->record_store[was.page], &was, pl);
}

/* A line of a chunk this capture made, its records those of line pl of the previous display, is
 * known by that line's name. */
static void name_line(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                      const litryn_text_display_view *o, size_t li, size_t pl)
{
    const litryn_glyph_geometry_line line = litryn_glyph_geometry_line_at(g, li);
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(o, pl);
    const litryn_text_display_run_line *now = chunk_line(&r->pages[line.page], &line, li);
    const litryn_text_display_run_line *then =
        now && was.page < o->page_count ? chunk_line(&o->record_store[was.page], &was, pl) : NULL;
    if (then && then->name && r->named && now->name >= r->named)
    {
        /* Nobody else holds the chunk yet. */
        ((litryn_text_display_run_line *)(uintptr_t)now)->name = then->name;
    }
}

/* Built lines whose records equal a previous line's as taking it would give them, matched to that
 * line as taken ones are (litryn_text_display_view.line_matches), so the captures may pass its
 * records on (PUBLISHING "Proportionate updates"). Tried in turn: the line glyph run geometry took
 * for this one's (litryn_glyph_geometry_view.taken_lines), the line at the same place, at the
 * shift a single edit gives every later line, and at the last matched line's offset. A line that
 * is the same run chunk's line as the one geometry took its run from is that line moved
 * (same_run_line): it is matched without comparing them, except under `verify`. Pages taken or
 * shared whole are left as they are. */
/* Whether line li of a geometry view is signed (litryn_text_display_line_signable). */
static bool line_signable_at(const litryn_text_display_signer *signer,
                             const litryn_glyph_geometry_view *g, size_t li)
{
    const litryn_glyph_geometry_line line = litryn_glyph_geometry_line_at(g, li);
    return litryn_text_display_line_signable(signer, &line);
}

/* The previous display's line geometry took line li's run from, or its origin names
 * (litryn_glyph_geometry_view.taken_lines); SIZE_MAX for none. */
static size_t taken_line(const litryn_glyph_geometry_view *g, const litryn_text_display_view *o,
                         size_t li)
{
    return g->taken_lines && g->taken_lines[li] != SIZE_MAX
               ? litryn_text_display_source_line(o, g->taken_lines[li])
               : SIZE_MAX;
}

static litryn_result match_built(litryn_text_display *r, const litryn_text_display_signer *signer,
                                 const litryn_glyph_geometry_view *g,
                                 const litryn_line_compose_view *c,
                                 const litryn_text_display_view *o, const size_t *reused,
                                 bool verify, size_t storage_limit)
{
    const long long shift_lines = (long long)g->line_count - (long long)o->line_count;
    long long matched = 0;
    for (size_t li = 0; li < r->view.exact_lines; ++li)
    {
        const size_t page = litryn_text_display_line_page(&r->view, li);
        if ((reused && reused[page] != SIZE_MAX) || !litryn_text_display_page_exact(&r->view, page))
        {
            li = g->pages[page].first_line + g->pages[page].line_count - 1;
            continue;
        }
        if (!line_signable_at(signer, g, li))
        {
            continue;
        }
        const size_t tried[4] = {
            taken_line(g, o, li), li,
            (long long)li - shift_lines >= 0 ? (size_t)((long long)li - shift_lines) : SIZE_MAX,
            (long long)li + matched >= 0 ? (size_t)((long long)li + matched) : SIZE_MAX};
        size_t found = SIZE_MAX;
        for (size_t k = 0; k < 4 && found == SIZE_MAX; ++k)
        {
            const size_t pl = tried[k];
            bool again = false;
            for (size_t e = 0; e < k; ++e)
            {
                again = again || tried[e] == pl;
            }
            if (again || pl >= o->line_count || !litryn_text_display_line_exact(o, pl))
            {
                continue;
            }
            const bool same = !k && same_run_line(r, g, o, li, pl);
            if ((same && !verify) || line_as_taken(r, g, c, o, li, pl))
            {
                found = pl;
            }
            else if (same)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* Verify: one chunk's line is its line. */
            }
        }
        if (found == SIZE_MAX)
        {
            continue;
        }
        if (!r->view.line_matches)
        {
            if (r->view.storage_bytes > storage_limit ||
                g->line_count > (storage_limit - r->view.storage_bytes) / sizeof(size_t))
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(litryn_text_display_copy(r->allocator, NULL, g->line_count, sizeof(size_t),
                                         _Alignof(size_t), (const void **)&r->view.line_matches));
            r->view.storage_bytes += g->line_count * sizeof(size_t);
            for (size_t i = 0; i < g->line_count; ++i)
            {
                ((size_t *)r->view.line_matches)[i] = SIZE_MAX;
            }
        }
        ((size_t *)r->view.line_matches)[li] = found;
        name_line(r, g, o, li, found);
        ++r->view.matched_lines;
        matched = (long long)found - (long long)li;
    }
    return LITRYN_OK;
}

/* Whether page q of the previous display can stand, shared, for page p: what take_page would
 * copy, checked as take_page checks it (each glyph against the new shaping), made relative to
 * page p, equals q's chunk exactly. A copied record takes its geometry from q and the rest from
 * the composition; every number in it is q's moved by one difference per base, so equality is
 * each record giving the same difference. On success *out is q's records with p's bases; the
 * styles are numbered by the style pass. */
/* The bases of page q's records as page p's, those of each flow, checked against this composition
 * record by record: what take_page would copy, checked as take_page checks it (each glyph against
 * the new shaping), made relative to page p, equals q's chunk exactly. */
static bool checked(const litryn_glyph_geometry_view *g, const litryn_line_compose_view *c,
                    const litryn_text_display_page_records *old,
                    const litryn_glyph_geometry_page *page, litryn_text_display_page_records *out)
{
    litryn_text_display_page_records b = *out;
    litryn_line_compose_glyph_reader glyph_reader = litryn_line_compose_read_glyphs(c);
    litryn_line_compose_reader cluster_reader = litryn_line_compose_read(c);
    record_shift by[LITRYN_PAGE_FLOWS] = {{0}}; /* One for every record of a flow. */
    bool later[LITRYN_PAGE_FLOWS] = {false};
    bool drawn_later[LITRYN_PAGE_FLOWS] = {false};
    for (size_t k = 0; k < page->cluster_count; ++k)
    {
        unsigned flow;
        const litryn_text_display_cluster raw = litryn_text_display_raw_cluster(old, k, &flow);
        const litryn_text_display_cluster *x = &raw;
        const size_t line = page->first_line + x->geometry.line;
        if (x->geometry.line >= page->line_count || line >= g->line_count)
        {
            return false;
        }
        const litryn_line_compose_line cl_at =
            litryn_line_compose_line_at(c, litryn_glyph_geometry_line_at(g, line).composition_line);
        const litryn_line_compose_line *cl = &cl_at;
        if (x->geometry.visual_ordinal >= cl->visual_cluster_count)
        {
            return false;
        }
        const size_t source =
            litryn_line_compose_visual_at(c, cl->first_visual_cluster + x->geometry.visual_ordinal);
        if (source >= c->cluster_count)
        {
            return false;
        }
        const litryn_line_compose_cluster kc =
            litryn_line_compose_read_cluster(&cluster_reader, source);
        if (kc.run >= c->run_count || x->geometry.glyph_count > kc.glyph_count ||
            source < x->geometry.source_cluster || kc.first_mapping < x->first_mapping ||
            kc.display_start < x->text_start || kc.logical_start < x->logical_start ||
            !record_moved(c, &kc, source, x, !later[flow], &by[flow]))
        {
            return false;
        }
        later[flow] = true;
        for (size_t j = 0; j < x->geometry.glyph_count; ++j)
        {
            const size_t at = x->geometry.first_glyph + j;
            if (at >= old->draw_count)
            {
                return false;
            }
            unsigned drawn_flow;
            const litryn_text_draw drawn = litryn_text_display_raw_draw(old, at, &drawn_flow);
            const litryn_text_draw *d = &drawn;
            const size_t glyph = kc.first_glyph + j;
            if (glyph >= c->glyph_count || drawn_flow != flow ||
                d->geometry.source_cluster != x->geometry.source_cluster ||
                d->geometry.cluster != k || d->geometry.line != x->geometry.line ||
                glyph < d->geometry.source_glyph ||
                d->geometry.glyph != litryn_line_compose_read_glyph(&glyph_reader, glyph).glyph ||
                d->geometry.face.value !=
                    litryn_line_compose_run_at(c, kc.run).record->face.value ||
                (drawn_later[flow] &&
                 glyph - d->geometry.source_glyph != b.from[flow].source_glyph))
            {
                return false;
            }
            b.from[flow].source_glyph = glyph - d->geometry.source_glyph;
            drawn_later[flow] = true;
        }
    }
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        b.from[f] = (litryn_text_display_record_base){
            .source_cluster = by[f].cluster,
            .source_glyph = drawn_later[f] ? b.from[f].source_glyph : 0,
            .mapping = by[f].mapping,
            .text = by[f].text,
            .logical = by[f].logical};
    }
    *out = b;
    return true;
}

/* Carried over without reading a record: page q was captured from the composition this one
 * patched (the previous display's stamp is the patch's `from`), and every line of q, and of p in
 * the same order, lies in one gap of the patch with the others of its flow, so every record's
 * composition indexes moved as that gap's and the flow's bases with them (PUBLISHING
 * "Proportionate updates"). */
static bool carried(const litryn_glyph_geometry_view *g, const litryn_text_display_view *o,
                    const litryn_line_compose_patch *k, const litryn_glyph_geometry_page *page,
                    const litryn_glyph_geometry_page *was, litryn_text_display_page_records *out)
{
    if (!k->from || !page->line_count || !page->cluster_count || !page->glyph_count ||
        page->first_line + page->line_count > g->line_count ||
        was->first_line + page->line_count > o->line_count)
    {
        return false;
    }
    size_t at[LITRYN_PAGE_FLOWS] = {0};
    litryn_edit_gap gap[LITRYN_PAGE_FLOWS] = {{0}};
    bool known[LITRYN_PAGE_FLOWS] = {false};
    for (size_t i = 0; i < page->line_count; ++i)
    {
        const litryn_glyph_geometry_line then = litryn_text_display_line_at(o, was->first_line + i);
        const litryn_glyph_geometry_line now =
            litryn_glyph_geometry_line_at(g, page->first_line + i);
        const unsigned f = now.flow;
        if (!known[f])
        {
            at[f] = litryn_edit_index_begun(&k->made.lines, then.composition_line);
            gap[f] = litryn_edit_index_gap(&k->made.lines, at[f], SIZE_MAX);
            known[f] = true;
        }
        if (then.flow != f || then.composition_line < gap[f].from ||
            then.composition_line - gap[f].from >= gap[f].count ||
            now.composition_line != then.composition_line - gap[f].from + gap[f].to)
        {
            return false;
        }
    }
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        if (known[f])
        {
            const litryn_line_compose_shift *shift = &k->shift[at[f]];
            litryn_text_display_record_base *from = &out->from[f];
            from->source_cluster += shift->clusters;
            from->mapping += shift->mappings;
            from->text += shift->bytes;
            from->logical += shift->logical;
            from->source_glyph += shift->glyphs;
        }
    }
    return true;
}

static bool record_bases_equal(const litryn_text_display_page_records *a,
                               const litryn_text_display_page_records *b)
{
    bool equal = true;
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        const litryn_text_display_record_base *x = &a->from[f];
        const litryn_text_display_record_base *y = &b->from[f];
        equal = equal && x->source_cluster == y->source_cluster &&
                x->source_glyph == y->source_glyph && x->mapping == y->mapping &&
                x->text == y->text && x->logical == y->logical;
    }
    return equal;
}

static bool share_page(const litryn_text_display *r, const litryn_glyph_geometry_view *g,
                       const litryn_line_compose_view *c, const litryn_text_display_view *o,
                       size_t p, size_t q, const litryn_line_compose_patch patch[3],
                       litryn_u64 previous, bool verify, litryn_text_display_page_records *out,
                       bool *refused)
{
    if (q >= o->page_count)
    {
        return false;
    }
    const litryn_text_display_page_records *old = &o->record_store[q];
    const litryn_glyph_geometry_page *page = &g->pages[p];
    const litryn_glyph_geometry_page *was = &o->page_store[q];
    if (!old->chunk || page->line_count != was->line_count ||
        page->cluster_count != was->cluster_count || page->glyph_count != was->glyph_count ||
        old->cluster_count != page->cluster_count || old->draw_count != page->glyph_count)
    {
        return false;
    }
    const litryn_allocator *made = &old->chunk->allocator;
    if (made->user != r->records.user || made->allocate != r->records.allocate ||
        made->deallocate != r->records.deallocate)
    {
        return false;
    }
    litryn_text_display_page_records b = *old;
    b.page = p;
    b.first_cluster = b.cluster_base = page->first_cluster;
    b.first_draw = b.draw_base = page->first_glyph;
    b.line = page->first_line;
    /* Carried over when a patch from the previous display's composition proves it (patch_from);
     * under verify checked as well, and a difference refuses the render. */
    litryn_text_display_page_records moved = b;
    const litryn_line_compose_patch *k = patch_from(patch, previous);
    const bool by_patch = k && carried(g, o, k, page, was, &moved);
    if (by_patch && !verify)
    {
        *out = moved;
        return true;
    }
    const bool same = checked(g, c, old, page, &b);
    if (by_patch && (!same || !record_bases_equal(&b, &moved)))
    {
        *refused = true;
        return false;
    }
    *out = b;
    return same;
}

static bool same_allocator(const litryn_allocator *a, const litryn_allocator *b)
{
    return a->user == b->user && a->allocate == b->allocate && a->deallocate == b->deallocate;
}

static size_t smallest(size_t a, size_t b)
{
    return a < b ? a : b;
}

/* A pending page (PUBLISHING "Pending pages") offers a later display no records: it and its lines
 * are matched to nothing. Its page's and its lines' signatures are kept, so that a later display
 * unchanged there takes them rather than signing it again, though it names no pending page or line
 * for reuse. Lines geometry left unbuilt are counted (unbuilt_lines). */
static void pend(litryn_text_display *r, const litryn_glyph_geometry_view *g)
{
    litryn_text_display_view *d = &r->view;
    for (size_t p = 0; d->matches && p < d->page_count; ++p)
    {
        if (!litryn_text_display_page_exact(d, p))
        {
            d->matched_pages -= d->matches[p] != SIZE_MAX && d->matched_pages;
            ((size_t *)d->matches)[p] = SIZE_MAX;
        }
    }
    for (size_t p = 0; d->line_matches && p < d->page_count; ++p)
    {
        const litryn_glyph_geometry_page *page = &d->page_store[p];
        for (size_t l = page->first_line;
             !litryn_text_display_page_exact(d, p) && l < page->first_line + page->line_count; ++l)
        {
            d->matched_lines -= d->line_matches[l] != SIZE_MAX && d->matched_lines;
            ((size_t *)d->line_matches)[l] = SIZE_MAX;
        }
    }
    for (size_t p = 0; p < g->page_count; ++p)
    {
        d->unbuilt_lines += litryn_glyph_geometry_built(g, p) ? 0 : g->pages[p].line_count;
    }
}

static bool same_cluster(const litryn_text_display_cluster *a, const litryn_text_display_cluster *b)
{
    const litryn_glyph_geometry_cluster *x = &a->geometry;
    const litryn_glyph_geometry_cluster *y = &b->geometry;
    return x->inline_start == y->inline_start && x->shape_advance == y->shape_advance &&
           x->word_space_delta == y->word_space_delta && x->math_glue_delta == y->math_glue_delta &&
           x->tracking_delta == y->tracking_delta && x->fixed_tracking == y->fixed_tracking &&
           x->desired_word_space == y->desired_word_space &&
           x->desired_letter_spacing == y->desired_letter_spacing &&
           x->inline_end == y->inline_end && x->source_cluster == y->source_cluster &&
           x->page == y->page && x->line == y->line && x->visual_ordinal == y->visual_ordinal &&
           x->first_glyph == y->first_glyph && x->glyph_count == y->glyph_count &&
           x->suppressed == y->suppressed && x->display_empty == y->display_empty &&
           a->logical_start == b->logical_start && a->text_start == b->text_start &&
           a->logical_length == b->logical_length && a->first_mapping == b->first_mapping &&
           a->mapping_count == b->mapping_count && a->text_length == b->text_length &&
           a->level == b->level && a->direction == b->direction;
}

static bool same_draw(const litryn_text_draw *a, const litryn_text_draw *b)
{
    const litryn_glyph_geometry_glyph *x = &a->geometry;
    const litryn_glyph_geometry_glyph *y = &b->geometry;
    return a->style == b->style && x->face.value == y->face.value &&
           x->inline_origin == y->inline_origin && x->block_origin == y->block_origin &&
           x->inline_advance == y->inline_advance && x->block_advance == y->block_advance &&
           x->horizontal_scale_numerator == y->horizontal_scale_numerator &&
           x->horizontal_scale_denominator == y->horizontal_scale_denominator &&
           x->source_glyph == y->source_glyph && x->source_cluster == y->source_cluster &&
           x->page == y->page && x->line == y->line && x->cluster == y->cluster &&
           x->glyph == y->glyph;
}

/* A chunk's packed records (litryn_text_display_packed_cluster, _draw) are made in two passes
 * over the same records: counting what they keep beside them (spacing and wide records, faces and
 * scales), then, once the chunk is sized, writing them. Both passes number those alike. */
typedef struct packer
{
    size_t spacing, wide_clusters, wide_draws, faces, scales, last_face, last_scale;
    litryn_u64 face[LITRYN_TEXT_DISPLAY_CHUNK_FACES];
    litryn_u64 scale[2 * LITRYN_TEXT_DISPLAY_CHUNK_FACES];
    litryn_text_display_spacing *spacing_at;
    litryn_text_display_cluster *wide_clusters_at;
    litryn_text_draw *wide_draws_at;
} packer;

static bool narrow32(litryn_layout_unit v)
{
    return v >= INT32_MIN && v <= INT32_MAX;
}

/* A 40-bit signed number's low word and high byte (litryn_text_display_wide40): v less the low
 * word is a multiple of 2^32, its quotient in a byte. */
static litryn_u32 low32(litryn_layout_unit v)
{
    return (litryn_u32)((litryn_u64)v & UINT32_MAX);
}

static signed char high8(litryn_layout_unit v)
{
    return (signed char)((v - (litryn_layout_unit)low32(v)) / INT64_C(4294967296));
}

/* Whether v is a 40-bit signed number (litryn_text_display_wide40). */
static bool narrow40(litryn_layout_unit v)
{
    return v >= -(INT64_C(1) << 39) && v < (INT64_C(1) << 39);
}

/* Entry `value` (width numbers) of a table, added when new; SIZE_MAX when it is full. */
static size_t table_entry(litryn_u64 *table, size_t *count, size_t width, const litryn_u64 *value,
                          size_t *last)
{
    if (*last < *count && !memcmp(&table[*last * width], value, width * sizeof(litryn_u64)))
    {
        return *last;
    }
    for (size_t i = 0; i < *count; ++i)
    {
        if (!memcmp(&table[i * width], value, width * sizeof(litryn_u64)))
        {
            *last = i;
            return i;
        }
    }
    if (*count == LITRYN_TEXT_DISPLAY_CHUNK_FACES)
    {
        return SIZE_MAX;
    }
    memcpy(&table[*count * width], value, width * sizeof(litryn_u64));
    *last = *count;
    return (*count)++;
}

/* Cluster x (relative to its page) packed into out, beside it what it keeps in the scratch. */
static void pack_cluster(packer *k, const litryn_text_display_cluster *x,
                         litryn_text_display_packed_cluster *out)
{
    const litryn_glyph_geometry_cluster *g = &x->geometry;
    const bool narrow = !g->page && narrow40(g->inline_start) && narrow32(g->shape_advance) &&
                        narrow40(g->inline_end) && narrow32(g->inline_end - g->inline_start) &&
                        x->text_start <= UINT32_MAX && x->logical_start <= UINT32_MAX &&
                        g->line <= UINT16_MAX && g->visual_ordinal <= UINT16_MAX &&
                        g->glyph_count <= UINT16_MAX && x->logical_length <= UINT16_MAX &&
                        x->text_length <= UINT16_MAX && x->mapping_count <= UINT16_MAX &&
                        (unsigned)x->direction <= UCHAR_MAX;
    if (!narrow)
    {
        k->wide_clusters_at[k->wide_clusters] = *x;
        *out = (litryn_text_display_packed_cluster){.flags = LITRYN_TEXT_DISPLAY_PACKED_WIDE,
                                                    .extra = (litryn_u32)k->wide_clusters};
        ++k->wide_clusters;
        return;
    }
    const bool spaced = g->word_space_delta || g->tracking_delta || g->fixed_tracking ||
                        g->desired_word_space || g->desired_letter_spacing || g->math_glue_delta;
    *out = (litryn_text_display_packed_cluster){
        .inline_start = low32(g->inline_start),
        .inline_start_high = high8(g->inline_start),
        .width = (int32_t)(g->inline_end - g->inline_start),
        .shape_advance = (int32_t)g->shape_advance,
        .source_cluster = g->source_cluster,
        .first_glyph = g->first_glyph,
        .text_start = (litryn_u32)x->text_start,
        .logical_start = (litryn_u32)x->logical_start,
        .first_mapping = x->first_mapping,
        .extra = spaced ? (litryn_u32)k->spacing : 0,
        .line = (uint16_t)g->line,
        .visual_ordinal = (uint16_t)g->visual_ordinal,
        .glyph_count = (uint16_t)g->glyph_count,
        .logical_length = (uint16_t)x->logical_length,
        .text_length = (uint16_t)x->text_length,
        .mapping_count = (uint16_t)x->mapping_count,
        .flags = (unsigned char)((g->suppressed ? LITRYN_TEXT_DISPLAY_PACKED_SUPPRESSED : 0u) |
                                 (g->display_empty ? LITRYN_TEXT_DISPLAY_PACKED_EMPTY : 0u) |
                                 (spaced ? LITRYN_TEXT_DISPLAY_PACKED_SPACING : 0u)),
        .level = x->level,
        .direction = (unsigned char)x->direction};
    if (spaced)
    {
        k->spacing_at[k->spacing] =
            (litryn_text_display_spacing){.word_space_delta = g->word_space_delta,
                                          .tracking_delta = g->tracking_delta,
                                          .fixed_tracking = g->fixed_tracking,
                                          .desired_word_space = g->desired_word_space,
                                          .desired_letter_spacing = g->desired_letter_spacing,
                                          .math_glue_delta = g->math_glue_delta};
    }
    k->spacing += spaced;
}

/* Draw x (relative to its page) packed into out, kept whole in the scratch when it must be. */
static void pack_draw(packer *k, const litryn_text_draw *x, litryn_text_display_packed_draw *out)
{
    const litryn_glyph_geometry_glyph *g = &x->geometry;
    const litryn_u64 scale[2] = {g->horizontal_scale_numerator, g->horizontal_scale_denominator};
    const size_t face = table_entry(k->face, &k->faces, 1, &g->face.value, &k->last_face);
    const size_t scaled = table_entry(k->scale, &k->scales, 2, scale, &k->last_scale);
    const bool narrow = !g->page && face != SIZE_MAX && scaled != SIZE_MAX &&
                        narrow40(g->inline_origin) && narrow40(g->block_origin) &&
                        narrow32(g->inline_advance) && narrow32(g->block_advance) &&
                        g->line <= UINT16_MAX && x->style < UINT16_MAX;
    if (!narrow)
    {
        k->wide_draws_at[k->wide_draws] = *x;
        *out = (litryn_text_display_packed_draw){.face = LITRYN_TEXT_DISPLAY_WIDE_DRAW,
                                                 .glyph = (litryn_u32)k->wide_draws};
        ++k->wide_draws;
        return;
    }
    *out = (litryn_text_display_packed_draw){.inline_origin = low32(g->inline_origin),
                                             .inline_origin_high = high8(g->inline_origin),
                                             .block_origin = low32(g->block_origin),
                                             .block_origin_high = high8(g->block_origin),
                                             .inline_advance = (int32_t)g->inline_advance,
                                             .block_advance = (int32_t)g->block_advance,
                                             .source_glyph = g->source_glyph,
                                             .source_cluster = g->source_cluster,
                                             .cluster = g->cluster,
                                             .glyph = g->glyph,
                                             .line = (uint16_t)g->line,
                                             .style = (uint16_t)x->style,
                                             .face = (unsigned char)face,
                                             .scale = (unsigned char)scaled};
}

/* Bytes the packed records keep beside them in a chunk. */
static size_t packer_bytes(const packer *k)
{
    return k->spacing * sizeof(litryn_text_display_spacing) +
           k->wide_clusters * sizeof(litryn_text_display_cluster) +
           k->wide_draws * sizeof(litryn_text_draw) + k->faces * sizeof(litryn_u64) +
           k->scales * 2 * sizeof(litryn_u64);
}

/* The tables packing wrote to the capture's scratch, copied to `at` (packer_bytes of it) in chunk
 * c, which then reads its records' tables there. */
static void packer_keep(const packer *k, litryn_text_display_chunk *c, unsigned char *at,
                        litryn_text_display_view *view)
{
    view->wide_records += k->wide_clusters + k->wide_draws;
    litryn_text_display_spacing *spacing = (litryn_text_display_spacing *)(void *)at;
    at += k->spacing * sizeof(litryn_text_display_spacing);
    litryn_text_display_cluster *wide_clusters = (litryn_text_display_cluster *)(void *)at;
    at += k->wide_clusters * sizeof(litryn_text_display_cluster);
    litryn_text_draw *wide_draws = (litryn_text_draw *)(void *)at;
    at += k->wide_draws * sizeof(litryn_text_draw);
    litryn_u64 *faces = (litryn_u64 *)(void *)at;
    at += k->faces * sizeof(litryn_u64);
    litryn_u64 *scales = (litryn_u64 *)(void *)at;
    if (k->spacing)
    {
        memcpy(spacing, k->spacing_at, k->spacing * sizeof(*spacing));
    }
    if (k->wide_clusters)
    {
        memcpy(wide_clusters, k->wide_clusters_at, k->wide_clusters * sizeof(*wide_clusters));
    }
    if (k->wide_draws)
    {
        memcpy(wide_draws, k->wide_draws_at, k->wide_draws * sizeof(*wide_draws));
    }
    if (k->faces)
    {
        memcpy(faces, k->face, k->faces * sizeof(litryn_u64));
    }
    if (k->scales)
    {
        memcpy(scales, k->scale, k->scales * 2 * sizeof(litryn_u64));
    }
    c->spacing = spacing;
    c->wide_clusters = wide_clusters;
    c->wide_draws = wide_draws;
    c->faces = faces;
    c->scales = scales;
}

/* Scratch for packing a page of these many records: packed records, spacing and wide records,
 * kept across the pages one capture packs. The packer writes there in one pass; the chunk is then
 * sized and the records copied. */
static litryn_result pack_room(litryn_text_display *r, size_t clusters, size_t draws, packer *k)
{
    if (clusters > r->pack_clusters_room)
    {
        litryn_deallocate(r->allocator, r->pack_clusters,
                          r->pack_clusters_room * sizeof(*r->pack_clusters),
                          _Alignof(litryn_text_display_packed_cluster));
        litryn_deallocate(r->allocator, r->pack_spacing,
                          r->pack_clusters_room * sizeof(*r->pack_spacing),
                          _Alignof(litryn_text_display_spacing));
        litryn_deallocate(r->allocator, r->pack_wide_clusters,
                          r->pack_clusters_room * sizeof(*r->pack_wide_clusters),
                          _Alignof(litryn_text_display_cluster));
        r->pack_clusters = NULL;
        r->pack_spacing = NULL;
        r->pack_wide_clusters = NULL;
        r->pack_clusters_room = 0;
        REQUIRE(clusters <= SIZE_MAX / sizeof(litryn_text_display_cluster));
        TRY(litryn_allocate(r->allocator, clusters * sizeof(*r->pack_clusters),
                            _Alignof(litryn_text_display_packed_cluster),
                            (void **)&r->pack_clusters));
        litryn_result s =
            litryn_allocate(r->allocator, clusters * sizeof(*r->pack_spacing),
                            _Alignof(litryn_text_display_spacing), (void **)&r->pack_spacing);
        s = s == LITRYN_OK
                ? litryn_allocate(r->allocator, clusters * sizeof(*r->pack_wide_clusters),
                                  _Alignof(litryn_text_display_cluster),
                                  (void **)&r->pack_wide_clusters)
                : s;
        r->pack_clusters_room = clusters;
        TRY(s);
    }
    if (draws > r->pack_draws_room)
    {
        litryn_deallocate(r->allocator, r->pack_draws, r->pack_draws_room * sizeof(*r->pack_draws),
                          _Alignof(litryn_text_display_packed_draw));
        litryn_deallocate(r->allocator, r->pack_wide_draws,
                          r->pack_draws_room * sizeof(*r->pack_wide_draws),
                          _Alignof(litryn_text_draw));
        r->pack_draws = NULL;
        r->pack_wide_draws = NULL;
        r->pack_draws_room = 0;
        REQUIRE(draws <= SIZE_MAX / sizeof(litryn_text_draw));
        TRY(litryn_allocate(r->allocator, draws * sizeof(*r->pack_draws),
                            _Alignof(litryn_text_display_packed_draw), (void **)&r->pack_draws));
        const litryn_result s =
            litryn_allocate(r->allocator, draws * sizeof(*r->pack_wide_draws),
                            _Alignof(litryn_text_draw), (void **)&r->pack_wide_draws);
        r->pack_draws_room = draws;
        TRY(s);
    }
    *k = (packer){.spacing_at = r->pack_spacing,
                  .wide_clusters_at = r->pack_wide_clusters,
                  .wide_draws_at = r->pack_wide_draws};
    return LITRYN_OK;
}

/* The scratch pack_room keeps, given back. */
static void pack_release(litryn_text_display *r)
{
    litryn_deallocate(r->allocator, r->pack_clusters,
                      r->pack_clusters_room * sizeof(*r->pack_clusters),
                      _Alignof(litryn_text_display_packed_cluster));
    litryn_deallocate(r->allocator, r->pack_spacing,
                      r->pack_clusters_room * sizeof(*r->pack_spacing),
                      _Alignof(litryn_text_display_spacing));
    litryn_deallocate(r->allocator, r->pack_wide_clusters,
                      r->pack_clusters_room * sizeof(*r->pack_wide_clusters),
                      _Alignof(litryn_text_display_cluster));
    litryn_deallocate(r->allocator, r->pack_draws, r->pack_draws_room * sizeof(*r->pack_draws),
                      _Alignof(litryn_text_display_packed_draw));
    litryn_deallocate(r->allocator, r->pack_wide_draws,
                      r->pack_draws_room * sizeof(*r->pack_wide_draws), _Alignof(litryn_text_draw));
    r->pack_clusters = NULL;
    r->pack_spacing = NULL;
    r->pack_wide_clusters = NULL;
    r->pack_draws = NULL;
    r->pack_wide_draws = NULL;
    r->pack_clusters_room = r->pack_draws_room = 0;
}

/* Room for `need` items of `width` bytes at *items, which has room for *room and holds `keep`:
 * grown to twice what is needed, its items kept. */
static litryn_result grow(litryn_allocator a, void **items, size_t *room, size_t keep, size_t need,
                          size_t width, size_t align)
{
    if (need <= *room)
    {
        return LITRYN_OK;
    }
    REQUIRE(need <= SIZE_MAX / 2 / width);
    void *made = NULL;
    TRY(litryn_allocate(a, 2 * need * width, align, &made));
    if (keep)
    {
        memcpy(made, *items, keep * width);
    }
    litryn_deallocate(a, *items, *room * width, align);
    *items = made;
    *room = 2 * need;
    return LITRYN_OK;
}

#define GROW(a, items, room, keep, need, T) \
    grow(a, (void **)&(items), &(room), keep, need, sizeof(T), _Alignof(T))

/* `count` records of `size` bytes: none from or to a buffer never made. */
static void copy_records(void *to, const void *from, size_t count, size_t size)
{
    if (count)
    {
        memcpy(to, from, count * size);
    }
}

static void scratch_release(litryn_allocator a, run_scratch *s)
{
    litryn_deallocate(a, s->clusters, s->cluster_room * sizeof(*s->clusters),
                      _Alignof(litryn_text_display_cluster));
    litryn_deallocate(a, s->draws, s->draw_room * sizeof(*s->draws), _Alignof(litryn_text_draw));
    litryn_deallocate(a, s->styles, s->style_room * sizeof(*s->styles),
                      _Alignof(litryn_text_draw_style));
    litryn_deallocate(a, s->lines, s->line_room * sizeof(*s->lines),
                      _Alignof(litryn_text_display_run_line));
    litryn_deallocate(a, s->colors, s->color_room * sizeof(*s->colors),
                      _Alignof(litryn_text_display_color));
    litryn_deallocate(a, s->strokes, s->stroke_room * sizeof(*s->strokes),
                      _Alignof(litryn_text_display_line));
    *s = (run_scratch){0};
}

static void scratch_clear(run_scratch *s)
{
    s->cluster_count = s->draw_count = s->style_count = s->line_count = 0;
    s->color_count = s->stroke_count = 0;
}

/* Line k of glyph run `run`, the composition's line `composed`, appended to s as display records
 * standing where `at` puts it, each position then moved by (dx, dy), with its line (x and y its
 * origin as `at` gives it): each cluster with the composition's records for its source cluster,
 * each draw's style appended to s's styles unless it equals the last one there. Each record is
 * checked against the composition and the fonts as it is read: its visual place, mappings, run,
 * face and glyph. */
static litryn_result line_records(const litryn_text_display *r,
                                  const litryn_text_display_request *q,
                                  const litryn_glyph_geometry_view *g,
                                  const litryn_line_compose_view *c, const litryn_glyph_run *run,
                                  size_t k, size_t composed_line, litryn_glyph_run_place at,
                                  litryn_layout_unit dx, litryn_layout_unit dy, run_scratch *s)
{
    REQUIRE(k < run->line_count && composed_line < c->line_count);
    const litryn_glyph_run_line *rl = &run->lines[k];
    const litryn_line_compose_line cl = litryn_line_compose_line_at(c, composed_line);
    REQUIRE(cl.visual_cluster_count == rl->cluster_count &&
            range(cl.first_visual_cluster, cl.visual_cluster_count, c->visual_cluster_count) &&
            range(cl.first_mapping, cl.mapping_count, c->mapping_count));
    for (size_t j = 0; j < cl.mapping_count; ++j)
    {
        const litryn_line_compose_mapping m =
            litryn_line_compose_mapping_at(c, cl.first_mapping + j);
        REQUIRE(m.line == composed_line &&
                range(m.display_start, m.display_length, c->display_length));
    }
    const litryn_allocator a = r->allocator;
    REQUIRE(s->cluster_count + rl->cluster_count <= UINT32_MAX &&
            s->draw_count + rl->glyph_count <= UINT32_MAX);
    TRY(GROW(a, s->clusters, s->cluster_room, s->cluster_count,
             s->cluster_count + rl->cluster_count, litryn_text_display_cluster));
    TRY(GROW(a, s->draws, s->draw_room, s->draw_count, s->draw_count + rl->glyph_count,
             litryn_text_draw));
    TRY(GROW(a, s->styles, s->style_room, s->style_count, s->style_count + rl->glyph_count,
             litryn_text_draw_style));
    TRY(GROW(a, s->lines, s->line_room, s->line_count, s->line_count + 1,
             litryn_text_display_run_line));
    litryn_text_display_run_line *line = &s->lines[s->line_count++];
    *line = (litryn_text_display_run_line){.first_cluster = (litryn_u32)s->cluster_count,
                                           .cluster_count = rl->cluster_count,
                                           .first_draw = (litryn_u32)s->draw_count,
                                           .draw_count = rl->glyph_count,
                                           .x = at.inline_origin,
                                           .y = at.baseline};
    litryn_line_compose_reader read = litryn_line_compose_read(c);
    litryn_line_compose_glyph_reader glyph_reader = litryn_line_compose_read_glyphs(c);
    /* Consecutive clusters share a run: its face is read once per run. */
    size_t checked_run = SIZE_MAX;
    litryn_font_resource resource = {0};
    size_t glyphs = 0;
    for (size_t i = 0; i < rl->cluster_count; ++i)
    {
        litryn_glyph_geometry_cluster built = litryn_glyph_run_cluster_at(run, k, i, at);
        REQUIRE(built.source_cluster < c->cluster_count && built.visual_ordinal == i &&
                litryn_line_compose_visual_at(c, cl.first_visual_cluster + i) ==
                    built.source_cluster &&
                built.first_glyph == at.first_glyph + glyphs &&
                range(glyphs, built.glyph_count, rl->glyph_count));
        TRY(shift(&built.inline_start, dx));
        TRY(shift(&built.inline_end, dx));
        const litryn_line_compose_cluster kc =
            litryn_line_compose_read_cluster(&read, built.source_cluster);
        REQUIRE(kc.run < c->run_count &&
                range(kc.first_mapping, kc.mapping_count, c->mapping_count) &&
                kc.first_mapping >= cl.first_mapping &&
                range(kc.first_mapping - cl.first_mapping, kc.mapping_count, cl.mapping_count));
        const litryn_line_compose_run_ref run_ref = litryn_line_compose_run_at(c, kc.run);
        const litryn_line_compose_run *composed = run_ref.record;
        REQUIRE(run_ref.line == composed_line && composed->units_per_em);
        if (kc.run != checked_run)
        {
            TRY(litryn_font_resources_get(q->resources, q->resource_namespace, composed->face.value,
                                          &resource));
            REQUIRE(resource.units_per_em == composed->units_per_em);
            checked_run = kc.run;
        }
        s->clusters[s->cluster_count++] =
            (litryn_text_display_cluster){.geometry = built,
                                          .logical_start = kc.logical_start,
                                          .logical_length = kc.logical_length,
                                          .first_mapping = kc.first_mapping,
                                          .mapping_count = kc.mapping_count,
                                          .text_start = kc.display_start,
                                          .text_length = kc.display_length,
                                          .level = composed->level,
                                          .direction = composed->direction};
        const litryn_text_display_color colored =
            q->color_count ? cluster_color(q, &kc) : (litryn_text_display_color){0};
        REQUIRE(colored.gradient <= r->view.gradient_count);
        const litryn_text_display_line *stroke = q->stroke_count ? cluster_stroke(q, &kc) : NULL;
        for (size_t e = glyphs + built.glyph_count; glyphs < e; ++glyphs)
        {
            const size_t j = glyphs;
            litryn_glyph_geometry_glyph drawn = litryn_glyph_run_glyph_at(run, k, j, at);
            REQUIRE(drawn.cluster == at.first_cluster + i &&
                    drawn.source_cluster == built.source_cluster &&
                    drawn.source_glyph < c->glyph_count && drawn.source_glyph >= kc.first_glyph &&
                    drawn.source_glyph - kc.first_glyph < kc.glyph_count &&
                    drawn.face.value == composed->face.value &&
                    drawn.glyph < resource.glyph_count && drawn.horizontal_scale_numerator &&
                    drawn.horizontal_scale_denominator &&
                    gcd(drawn.horizontal_scale_numerator, drawn.horizontal_scale_denominator) == 1);
            const litryn_typesetting_glyph shaped =
                litryn_line_compose_read_glyph(&glyph_reader, drawn.source_glyph);
            REQUIRE(drawn.glyph == shaped.glyph);
            TRY(shift(&drawn.inline_origin, dx));
            TRY(shift(&drawn.block_origin, dy));
            litryn_text_draw_style style = {.size = composed->key.size,
                                            .units_per_em = composed->units_per_em,
                                            .color = colored.color,
                                            .ink = colored.ink,
                                            .gradient = colored.gradient};
            TRY(stroke_style(stroke, &style));
            if (composed->object && (shaped.flags & LITRYN_TYPESETTING_GLYPH_MATH))
            {
                /* A maths glyph at its level's size: a percent of its run's, exact. */
                TRY(math_size(composed->key.size,
                              shaped.flags >> LITRYN_TYPESETTING_GLYPH_PERCENT_SHIFT & 0xFFu,
                              &style.size));
            }
            else
            {
                TRY(glyph_lean(&composed->key, style.lean));
            }
            if (g->turned)
            {
                const litryn_glyph_turn t = litryn_glyph_run_turn_at(run, k, j);
                memcpy(style.axes, t.axes, sizeof(style.axes));
                style.place[0] = t.place[0];
                style.place[1] = t.place[1];
                style.anchor[0] = t.anchor[0];
                style.anchor[1] = t.anchor[1];
            }
            TRY(litryn_layout_from_length(style.size, &style.materialized_size));
            if (!s->style_count ||
                !draw_style_equal(&style, &r->view, &s->styles[s->style_count - 1], &r->view))
            {
                s->styles[s->style_count++] = style;
            }
            const size_t at_style = s->style_count - 1;
            line->first_style = j ? line->first_style : (litryn_u32)at_style;
            line->last_style = (litryn_u32)at_style;
            s->draws[s->draw_count++] =
                (litryn_text_draw){.geometry = drawn, .style = (litryn_u32)at_style};
        }
    }
    REQUIRE(glyphs == rl->glyph_count);
    return LITRYN_OK;
}

/* The least numbers of a run chunk's records, which its records are relative to. */
typedef struct run_bases
{
    size_t source_cluster, source_glyph, mapping, text, logical;
} run_bases;

/* The colours and strokes over bytes [from, to) into s, clipped and relative to from; *keyed false
 * when a colour there is a gradient's, whose index no key holds. */
static litryn_result run_key(const litryn_text_display *r, const litryn_text_display_request *q,
                             size_t from, size_t to, run_scratch *s, bool *keyed)
{
    *keyed = true;
    size_t lo = 0;
    size_t hi = q->color_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (q->colors[mid].logical_start + q->colors[mid].logical_length <= from)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    for (size_t i = lo; i < q->color_count && q->colors[i].logical_start < to; ++i)
    {
        litryn_text_display_color x = q->colors[i];
        if (x.gradient)
        {
            *keyed = false;
            return LITRYN_OK;
        }
        const size_t start = x.logical_start > from ? x.logical_start : from;
        const size_t end =
            x.logical_start + x.logical_length < to ? x.logical_start + x.logical_length : to;
        x.logical_start = start - from;
        x.logical_length = end - start;
        TRY(GROW(r->allocator, s->colors, s->color_room, s->color_count, s->color_count + 1,
                 litryn_text_display_color));
        s->colors[s->color_count++] = x;
    }
    lo = 0;
    hi = q->stroke_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (q->strokes[mid].logical_start + q->strokes[mid].logical_length <= from)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    for (size_t i = lo; i < q->stroke_count && q->strokes[i].logical_start < to; ++i)
    {
        litryn_text_display_line x = q->strokes[i];
        const size_t start = x.logical_start > from ? x.logical_start : from;
        const size_t end =
            x.logical_start + x.logical_length < to ? x.logical_start + x.logical_length : to;
        x.logical_start = start - from;
        x.logical_length = end - start;
        TRY(GROW(r->allocator, s->strokes, s->stroke_room, s->stroke_count, s->stroke_count + 1,
                 litryn_text_display_line));
        s->strokes[s->stroke_count++] = x;
    }
    return LITRYN_OK;
}

static bool same_quantity(litryn_quantity_length a, litryn_quantity_length b)
{
    return rational_same(a.absolute, b.absolute) && rational_same(a.em, b.em);
}

/* Whether the colours and strokes over bytes [from, to) are chunk x's key: what its styles
 * follow from besides its run (stroke_style reads a stroke's set, colour, ink, width and join). */
static bool key_holds(const litryn_text_display_chunk *x, const litryn_text_display_request *q,
                      size_t from, size_t to, bool after)
{
    if (x->key_length != to - from || x->after != after)
    {
        return false;
    }
    size_t lo = 0;
    size_t hi = q->color_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (q->colors[mid].logical_start + q->colors[mid].logical_length <= from)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    size_t n = 0;
    for (size_t i = lo; i < q->color_count && q->colors[i].logical_start < to; ++i, ++n)
    {
        const litryn_text_display_color *a = &q->colors[i];
        const size_t start = a->logical_start > from ? a->logical_start : from;
        const size_t end =
            a->logical_start + a->logical_length < to ? a->logical_start + a->logical_length : to;
        const litryn_text_display_color *b = n < x->color_count ? &x->colors[n] : NULL;
        if (!b || a->gradient || b->logical_start != start - from ||
            b->logical_length != end - start || a->color != b->color ||
            !litryn_ink_equal(&a->ink, &b->ink))
        {
            return false;
        }
    }
    if (n != x->color_count)
    {
        return false;
    }
    lo = 0;
    hi = q->stroke_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (q->strokes[mid].logical_start + q->strokes[mid].logical_length <= from)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    n = 0;
    for (size_t i = lo; i < q->stroke_count && q->strokes[i].logical_start < to; ++i, ++n)
    {
        const litryn_text_display_line *a = &q->strokes[i];
        const size_t start = a->logical_start > from ? a->logical_start : from;
        const size_t end =
            a->logical_start + a->logical_length < to ? a->logical_start + a->logical_length : to;
        const litryn_text_display_line *b = n < x->stroke_count ? &x->strokes[n] : NULL;
        if (!b || b->logical_start != start - from || b->logical_length != end - start ||
            a->set != b->set || a->color != b->color || !litryn_ink_equal(&a->ink, &b->ink) ||
            ((a->set & 1u) && !same_quantity(a->width, b->width)) ||
            ((a->set & 8u) && a->join != b->join))
        {
            return false;
        }
    }
    return n == x->stroke_count;
}

/* The records in s as a run chunk of glyph run `run` (zero: one no later display takes), keyed by
 * s's colours and strokes over key_length bytes, one reference held; *bases its least numbers,
 * which its records are made relative to. */
static litryn_result make_chunk(litryn_text_display *r, run_scratch *s, litryn_u64 run, bool after,
                                size_t key_length, run_bases *bases,
                                litryn_text_display_chunk **out)
{
    run_bases m = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    for (size_t i = 0; i < s->cluster_count; ++i)
    {
        const litryn_text_display_cluster *x = &s->clusters[i];
        m.source_cluster = smallest(m.source_cluster, x->geometry.source_cluster);
        m.mapping = smallest(m.mapping, x->first_mapping);
        m.text = smallest(m.text, x->text_start);
        m.logical = smallest(m.logical, x->logical_start);
    }
    for (size_t i = 0; i < s->draw_count; ++i)
    {
        m.source_cluster = smallest(m.source_cluster, s->draws[i].geometry.source_cluster);
        m.source_glyph = smallest(m.source_glyph, s->draws[i].geometry.source_glyph);
    }
    m.source_cluster = m.source_cluster == SIZE_MAX ? 0 : m.source_cluster;
    m.source_glyph = m.source_glyph == SIZE_MAX ? 0 : m.source_glyph;
    m.mapping = m.mapping == SIZE_MAX ? 0 : m.mapping;
    m.text = m.text == SIZE_MAX ? 0 : m.text;
    m.logical = m.logical == SIZE_MAX ? 0 : m.logical;
    for (size_t i = 0; i < s->cluster_count; ++i)
    {
        litryn_text_display_cluster *x = &s->clusters[i];
        x->geometry.source_cluster = (litryn_u32)(x->geometry.source_cluster - m.source_cluster);
        x->first_mapping = (litryn_u32)(x->first_mapping - m.mapping);
        x->text_start -= m.text;
        x->logical_start -= m.logical;
    }
    for (size_t i = 0; i < s->draw_count; ++i)
    {
        litryn_glyph_geometry_glyph *x = &s->draws[i].geometry;
        x->source_cluster = (litryn_u32)(x->source_cluster - m.source_cluster);
        x->source_glyph = (litryn_u32)(x->source_glyph - m.source_glyph);
    }
    /* Each line's least numbers, relative now. */
    for (size_t l = 0; l < s->line_count; ++l)
    {
        litryn_text_display_run_line *e = &s->lines[l];
        size_t sc = SIZE_MAX;
        size_t sg = SIZE_MAX;
        size_t mp = SIZE_MAX;
        size_t tx = SIZE_MAX;
        size_t lg = SIZE_MAX;
        for (size_t i = e->first_cluster; i < e->first_cluster + e->cluster_count; ++i)
        {
            const litryn_text_display_cluster *x = &s->clusters[i];
            sc = smallest(sc, x->geometry.source_cluster);
            mp = smallest(mp, x->first_mapping);
            tx = smallest(tx, x->text_start);
            lg = smallest(lg, x->logical_start);
            if (x->logical_start > e->last_logical)
            {
                e->last_logical = x->logical_start;
            }
        }
        for (size_t i = e->first_draw; i < e->first_draw + e->draw_count; ++i)
        {
            sc = smallest(sc, s->draws[i].geometry.source_cluster);
            sg = smallest(sg, s->draws[i].geometry.source_glyph);
        }
        e->source_cluster = sc == SIZE_MAX ? 0 : (litryn_u32)sc;
        e->source_glyph = sg == SIZE_MAX ? 0 : (litryn_u32)sg;
        e->mapping = mp == SIZE_MAX ? 0 : (litryn_u32)mp;
        e->text = tx == SIZE_MAX ? 0 : tx;
        e->logical = lg == SIZE_MAX ? 0 : lg;
    }
    litryn_u64 number = 0;
    TRY(run && s->line_count ? litryn_record_ids_take(r->ids, s->line_count, &number) : LITRYN_OK);
    for (size_t l = 0; number && l < s->line_count; ++l)
    {
        s->lines[l].name = number + l;
    }
    size_t use_count = 0;
    bool listed = true;
    if (s->draw_count)
    {
        TRY(use_room(r, s->draw_count));
        listed =
            first_uses(s->draws, s->draw_count, r->use_table, r->use_slots, r->uses, &use_count);
    }
    packer k;
    TRY(pack_room(r, s->cluster_count, s->draw_count, &k));
    for (size_t i = 0; i < s->cluster_count; ++i)
    {
        pack_cluster(&k, &s->clusters[i], &r->pack_clusters[i]);
    }
    for (size_t i = 0; i < s->draw_count; ++i)
    {
        pack_draw(&k, &s->draws[i], &r->pack_draws[i]);
    }
    const size_t head = (sizeof(litryn_text_display_chunk) + 15u) / 16u * 16u;
    const size_t line_bytes = s->line_count * sizeof(litryn_text_display_run_line);
    const size_t style_bytes = s->style_count * sizeof(litryn_text_draw_style);
    const size_t use_bytes = use_count * sizeof(litryn_u64);
    const size_t color_bytes = s->color_count * sizeof(litryn_text_display_color);
    const size_t stroke_bytes = s->stroke_count * sizeof(litryn_text_display_line);
    const size_t table_bytes = packer_bytes(&k);
    const size_t cluster_bytes = s->cluster_count * sizeof(litryn_text_display_packed_cluster);
    const size_t draw_bytes = s->draw_count * sizeof(litryn_text_display_packed_draw);
    const size_t bytes = head + line_bytes + style_bytes + use_bytes + color_bytes + stroke_bytes +
                         table_bytes + cluster_bytes + draw_bytes;
    litryn_text_display_chunk *c = NULL;
    TRY(litryn_allocate(r->records, bytes, _Alignof(litryn_text_display_chunk), (void **)&c));
    *c = (litryn_text_display_chunk){.allocator = r->records,
                                     .references = 1,
                                     .bytes = bytes,
                                     .ascending = true,
                                     .unlisted = !listed,
                                     .use_count = use_count,
                                     .flat_draw_count = s->draw_count,
                                     .line_count = s->line_count,
                                     .style_count = s->style_count,
                                     .run = run,
                                     .color_count = s->color_count,
                                     .stroke_count = s->stroke_count,
                                     .key_length = key_length,
                                     .after = after};
    unsigned char *at = (unsigned char *)c + head;
#define PLACE(field, src, size) \
    if (size) \
    { \
        memcpy(at, src, size); \
        c->field = (void *)at; \
    } \
    at += size
    PLACE(lines, s->lines, line_bytes);
    PLACE(styles, s->styles, style_bytes);
    PLACE(uses, r->uses, use_bytes);
    PLACE(colors, s->colors, color_bytes);
    PLACE(strokes, s->strokes, stroke_bytes);
    packer_keep(&k, c, at, &r->view);
    at += table_bytes;
    PLACE(clusters, r->pack_clusters, cluster_bytes);
    PLACE(draws, r->pack_draws, draw_bytes);
#undef PLACE
    *bases = m;
    *out = c;
    return LITRYN_OK;
}

/* The chunk the capture holds for the run it reads (run_held): its run's use and its bases here. */
typedef struct run_held
{
    const litryn_text_display_chunk *chunk;
    size_t use;
    run_bases bases;
} run_held;

/* A page's line with records, as its chunk holds it (page_pieces), and its flow. */
struct page_line
{
    const litryn_text_display_chunk *chunk;
    size_t line, k;
    unsigned flow;
    run_bases bases;
};

/* The previous display's chunk of line li's run, when geometry took that run whole (the same run,
 * its lines' records unchanged) and the colours and strokes over its bytes are the chunk's key,
 * so its records are this display's; *bases where they stand here. NULL otherwise. */
static const litryn_text_display_chunk *
taken_run(const litryn_text_display *r, const litryn_text_display_request *q,
          const litryn_glyph_geometry_view *g, const litryn_line_compose_view *c, size_t li,
          size_t from, size_t to, bool after, run_bases *bases)
{
    const litryn_text_display_view *o = r->previous;
    if (!o || !r->share || !g->taken_lines || !g->runs_taken || !g->runs_taken[li])
    {
        return NULL;
    }
    const size_t pl = taken_line(g, o, li);
    if (pl >= o->line_count || !litryn_text_display_line_exact(o, pl))
    {
        return NULL;
    }
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(o, pl);
    if (!was.cluster_count || was.page >= o->page_count)
    {
        return NULL;
    }
    const litryn_text_display_page_records *ob = &o->record_store[was.page];
    if (!ob->piece_count || was.first_cluster < ob->first_cluster ||
        was.first_cluster - ob->first_cluster >= ob->cluster_count || pl < ob->line)
    {
        return NULL;
    }
    const litryn_text_display_piece *piece =
        litryn_text_display_piece_of(ob, was.first_cluster - ob->first_cluster, false);
    const litryn_text_display_chunk *x = piece->source;
    const litryn_glyph_line_run at = litryn_glyph_geometry_line_run(g, li);
    const litryn_glyph_run_use *use = &g->runs[at.run];
    if (!x || !x->run || x->run != use->run->id || x->line_count != use->run->line_count ||
        !x->clusters || !same_allocator(&x->allocator, &r->records) ||
        (litryn_u32)((litryn_u32)(pl - ob->line) - piece->line) != at.line ||
        !key_holds(x, q, from, to, after))
    {
        return NULL;
    }
    const litryn_text_display_cluster first = litryn_text_display_unpack_cluster(x, x->clusters);
    bases->source_cluster = use->source_cluster + x->run_source_cluster;
    bases->source_glyph = use->source_glyph + x->run_source_glyph;
    const size_t source = bases->source_cluster + first.geometry.source_cluster;
    if (source >= c->cluster_count)
    {
        return NULL;
    }
    const litryn_line_compose_cluster kc = litryn_line_compose_cluster_at(c, source);
    bases->mapping = kc.first_mapping - first.first_mapping;
    bases->text = kc.display_start - first.text_start;
    bases->logical = kc.logical_start - first.logical_start;
    return x;
}

/* Where the `count` lines of a run from composition line `composed` stand, from the first of them
 * geometry placed. Those of a page it left unplaced (litryn_glyph_geometry_view.unplaced) follow
 * the placed ones at the last step between two of them. Any place would do for them: a page's
 * pieces stand by their own lines, and only lines standing alike share one (page_pieces). */
static litryn_result run_places(const litryn_glyph_geometry_view *g, size_t composed, size_t count,
                                litryn_glyph_run_place places[LITRYN_GLYPH_RUN_LINES])
{
    bool known[LITRYN_GLYPH_RUN_LINES];
    size_t first = count;
    litryn_layout_unit origin[2] = {0, 0};
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_glyph_placed_range *at = litryn_glyph_geometry_placed(g, composed + k);
        REQUIRE(at);
        known[k] = litryn_glyph_geometry_page_placed(g, at->page);
        if (!known[k])
        {
            continue;
        }
        const litryn_glyph_geometry_line line =
            litryn_glyph_geometry_line_at(g, at->line + (composed + k - at->composition));
        if (first == count)
        {
            first = k;
            origin[0] = line.inline_origin;
            origin[1] = line.baseline;
        }
        TRY(offset(line.inline_origin, origin[0], &places[k].inline_origin));
        TRY(offset(line.baseline, origin[1], &places[k].baseline));
    }
    REQUIRE(first < count);
    litryn_layout_unit step = 0;
    for (size_t k = first + 1; k < count; ++k)
    {
        const litryn_glyph_run_place *before = &places[k - 1];
        if (!known[k])
        {
            places[k].inline_origin = before->inline_origin;
            places[k].baseline = before->baseline;
            TRY(shift(&places[k].baseline, step));
        }
        else if (known[k - 1] && places[k].baseline > before->baseline)
        {
            TRY(offset(places[k].baseline, before->baseline, &step));
        }
    }
    for (size_t k = first; k-- > 0;)
    {
        places[k].inline_origin = places[k + 1].inline_origin;
        places[k].baseline = places[k + 1].baseline;
        TRY(shift(&places[k].baseline, -step));
    }
    return LITRYN_OK;
}

/* The chunk of line li's run held in *h: kept when it is that run's, else taken from the previous
 * display (taken_run) or made of the run's lines (one reference held either way). */
static litryn_result hold_run(litryn_text_display *r, const litryn_text_display_request *q,
                              const litryn_glyph_geometry_view *g,
                              const litryn_line_compose_view *c, size_t li, run_held *h)
{
    const litryn_glyph_line_run at = litryn_glyph_geometry_line_run(g, li);
    REQUIRE(at.run < g->run_count);
    if (h->chunk && h->use == at.run)
    {
        return LITRYN_OK;
    }
    chunk_release(h->chunk);
    h->chunk = NULL;
    const litryn_glyph_run_use *use = &g->runs[at.run];
    const litryn_glyph_run *run = use->run;
    /* Its lines follow one another in the composition, wherever they stand: on a page geometry left
     * unplaced too, so they are read there. */
    const size_t line = litryn_glyph_geometry_line_at(g, li).composition_line;
    REQUIRE(run && run->line_count <= LITRYN_GLYPH_RUN_LINES && at.line < run->line_count &&
            line >= at.line && range(line - at.line, run->line_count, c->line_count));
    const size_t composed = line - at.line;
    /* Its bytes, from its lines' first to their last end (lines need not be in text order). */
    size_t lo = SIZE_MAX;
    size_t to = 0;
    for (size_t k = 0; k < run->line_count; ++k)
    {
        const litryn_line_compose_line l = litryn_line_compose_line_at(c, composed + k);
        lo = smallest(lo, l.logical_start);
        to = l.logical_start + l.logical_length > to ? l.logical_start + l.logical_length : to;
    }
    const bool after = lo != 0;
    const size_t from = after ? lo - 1 : 0;
    run_bases bases;
    const litryn_text_display_chunk *taken = taken_run(r, q, g, c, li, from, to, after, &bases);
    if (taken)
    {
        ++((litryn_text_display_chunk *)(void *)taken)->references;
        *h = (run_held){.chunk = taken, .use = at.run, .bases = bases};
        return LITRYN_OK;
    }
    run_scratch *s = &r->made;
    scratch_clear(s);
    litryn_glyph_run_place places[LITRYN_GLYPH_RUN_LINES];
    for (size_t k = 0; k < run->line_count; ++k)
    {
        places[k] = (litryn_glyph_run_place){.line = k,
                                             .first_cluster = run->lines[k].first_cluster,
                                             .first_glyph = run->lines[k].first_glyph,
                                             .source_cluster = use->source_cluster,
                                             .source_glyph = use->source_glyph};
    }
    TRY(run_places(g, composed, run->line_count, places));
    for (size_t k = 0; k < run->line_count; ++k)
    {
        TRY(line_records(r, q, g, c, run, k, composed + k, places[k], 0, 0, s));
    }
    bool keyed = !run->turns;
    if (keyed)
    {
        TRY(run_key(r, q, from, to, s, &keyed));
    }
    if (!keyed)
    {
        s->color_count = s->stroke_count = 0;
    }
    litryn_text_display_chunk *made = NULL;
    TRY(make_chunk(r, s, keyed ? run->id : 0, after, to - from, &bases, &made));
    made->run_source_cluster = (litryn_u32)(bases.source_cluster - use->source_cluster);
    made->run_source_glyph = (litryn_u32)(bases.source_glyph - use->source_glyph);
    r->view.counted.made += run->line_count;
    *h = (run_held){.chunk = made, .use = at.run, .bases = bases};
    return LITRYN_OK;
}

/* Page p's records as pieces of its `count` lines' chunks (r->page_line, in line order): the
 * page's bases the least numbers of each flow's lines' records, each line's records a range of its
 * chunk placed at its line's origin on its paper, consecutive lines of one chunk and flow standing
 * alike one piece; its styles each piece's in turn, a piece's first one merged into the last before
 * it when equal, as numbering draw by draw would. */
static litryn_result page_pieces(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                 size_t p, size_t count)
{
    const litryn_glyph_geometry_page *page = &g->pages[p];
    litryn_text_display_page_records b = {.cluster_count = page->cluster_count,
                                          .draw_count = page->glyph_count,
                                          .page = p,
                                          .first_cluster = page->first_cluster,
                                          .first_draw = page->first_glyph,
                                          .line = page->first_line,
                                          .cluster_base = page->first_cluster,
                                          .draw_base = page->first_glyph};
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        b.from[f] =
            (litryn_text_display_record_base){SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    }
    for (size_t i = 0; i < count; ++i)
    {
        const struct page_line *pl = &r->page_line[i];
        const litryn_text_display_run_line *e = &pl->chunk->lines[pl->k];
        litryn_text_display_record_base *least = &b.from[pl->flow];
        least->source_cluster =
            smallest(least->source_cluster, pl->bases.source_cluster + e->source_cluster);
        if (e->cluster_count)
        {
            least->mapping = smallest(least->mapping, pl->bases.mapping + e->mapping);
            least->text = smallest(least->text, pl->bases.text + e->text);
            least->logical = smallest(least->logical, pl->bases.logical + e->logical);
        }
        if (e->draw_count)
        {
            least->source_glyph =
                smallest(least->source_glyph, pl->bases.source_glyph + e->source_glyph);
        }
    }
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        litryn_text_display_record_base *least = &b.from[f];
        least->source_cluster = least->source_cluster == SIZE_MAX ? 0 : least->source_cluster;
        least->source_glyph = least->source_glyph == SIZE_MAX ? 0 : least->source_glyph;
        least->mapping = least->mapping == SIZE_MAX ? 0 : least->mapping;
        least->text = least->text == SIZE_MAX ? 0 : least->text;
        least->logical = least->logical == SIZE_MAX ? 0 : least->logical;
    }
    TRY(GROW(r->allocator, r->page_pieces, r->page_piece_room, 0, count,
             litryn_text_display_piece));
    size_t pieces = 0;
    size_t styles = 0;
    size_t cluster_end = 0;
    size_t draw_end = 0;
    bool styled = false;   /* The last piece's styles are on the page, to `last_style`. */
    size_t last_style = 0; /* Its chunk's last style on the page. */
    bool ascending = true;
    for (size_t i = 0; i < count; ++i)
    {
        const struct page_line *pl = &r->page_line[i];
        const litryn_text_display_chunk *x = pl->chunk;
        const litryn_text_display_run_line *e = &x->lines[pl->k];
        const litryn_glyph_geometry_line line_at = litryn_glyph_geometry_line_at(g, pl->line);
        const litryn_glyph_geometry_line *line = &line_at;
        const litryn_glyph_geometry_line shown = litryn_text_display_line_at(&r->view, pl->line);
        const litryn_text_display_record_base *from = &b.from[pl->flow];
        REQUIRE(line->page == p && line->first_cluster >= page->first_cluster &&
                line->first_glyph >= page->first_glyph);
        litryn_text_display_piece here = {
            .source = x,
            .clusters = e->cluster_count ? x->clusters + e->first_cluster : NULL,
            .draws = e->draw_count ? x->draws + e->first_draw : NULL,
            .first_cluster = line->first_cluster - page->first_cluster,
            .cluster_count = e->cluster_count,
            .first_draw = line->first_glyph - page->first_glyph,
            .draw_count = e->draw_count,
            .line = (litryn_u32)(pl->line - pl->k - b.line),
            .source_cluster = (litryn_u32)(pl->bases.source_cluster - from->source_cluster),
            .source_glyph = (litryn_u32)(pl->bases.source_glyph - from->source_glyph),
            .glyph = (litryn_u32)(line->first_glyph - e->first_draw - b.draw_base),
            .mapping = (litryn_u32)(pl->bases.mapping - from->mapping),
            .cluster = (litryn_u32)(line->first_cluster - e->first_cluster - b.cluster_base),
            .flow = pl->flow,
            .text = pl->bases.text - from->text,
            .logical = pl->bases.logical - from->logical};
        TRY(offset(shown.inline_origin, e->x, &here.x));
        TRY(offset(shown.baseline, e->y, &here.y));
        litryn_text_display_piece *last = pieces ? &r->page_pieces[pieces - 1] : NULL;
        const bool along = last && last->source == x && last->flow == here.flow &&
                           e->first_cluster == cluster_end && e->first_draw == draw_end &&
                           last->first_cluster + last->cluster_count == here.first_cluster &&
                           last->first_draw + last->draw_count == here.first_draw &&
                           last->line == here.line && last->source_cluster == here.source_cluster &&
                           last->source_glyph == here.source_glyph && last->glyph == here.glyph &&
                           last->mapping == here.mapping && last->cluster == here.cluster &&
                           last->text == here.text && last->logical == here.logical &&
                           last->x == here.x && last->y == here.y;
        size_t from_style = e->first_style;
        if (e->draw_count && along && styled)
        {
            /* Its styles continue the piece's: the ones past what the page holds of them. */
            from_style = last_style + 1 > e->first_style ? last_style + 1 : e->first_style;
            here.style = last->style;
        }
        else if (e->draw_count)
        {
            const bool merged = styles && draw_style_equal(&r->page_styles[styles - 1], &r->view,
                                                           &x->styles[e->first_style], &r->view);
            here.style = (litryn_u32)(styles - (merged ? 1u : 0u) - e->first_style);
            from_style = e->first_style + (merged ? 1u : 0u);
        }
        if (e->draw_count)
        {
            REQUIRE(e->last_style < x->style_count && e->first_style <= e->last_style);
            const size_t more = e->last_style + 1 > from_style ? e->last_style + 1 - from_style : 0;
            TRY(GROW(r->allocator, r->page_styles, r->page_style_room, styles, styles + more,
                     litryn_text_draw_style));
            for (size_t k = from_style; k <= e->last_style; ++k)
            {
                REQUIRE((litryn_u32)(k + here.style) == styles);
                r->page_styles[styles++] = x->styles[k];
            }
            last_style = e->last_style;
        }
        if (along)
        {
            last->cluster_count += here.cluster_count;
            if (!last->draw_count)
            {
                last->draws = here.draws;
                last->style = here.style;
            }
            last->draw_count += here.draw_count;
        }
        else
        {
            r->page_pieces[pieces++] = here;
            ascending = ascending && x->ascending;
        }
        styled = (along && styled) || e->draw_count;
        cluster_end = e->first_cluster + e->cluster_count;
        draw_end = e->first_draw + e->draw_count;
    }
    /* The page's first uses, when each piece is its run chunk's draws whole and its chunk lists
     * them: theirs merged in piece order, each glyph once, so a reader of the whole display's
     * first uses walks each page's once (litryn_text_display_page_glyphs). */
    bool listed = true;
    size_t most = 0;
    for (size_t i = 0; listed && i < pieces; ++i)
    {
        const litryn_text_display_piece *e = &r->page_pieces[i];
        listed =
            !e->draw_count || (!e->source->unlisted && e->source->flat_draw_count == e->draw_count);
        most += e->draw_count ? e->source->use_count : 0;
    }
    size_t use_count = 0;
    if (listed && most)
    {
        TRY(use_room(r, most));
        for (size_t i = 0; i < pieces; ++i)
        {
            const litryn_text_display_chunk *x =
                r->page_pieces[i].draw_count ? r->page_pieces[i].source : NULL;
            for (size_t k = 0; x && k < x->use_count; ++k)
            {
                const size_t mask = r->use_slots - 1;
                size_t at = litryn_hash_slot(x->uses[k], mask);
                while (r->use_table[at] && r->use_table[at] != x->uses[k])
                {
                    at = (at + 1) & mask;
                }
                if (!r->use_table[at])
                {
                    r->use_table[at] = x->uses[k];
                    r->uses[use_count++] = x->uses[k];
                }
            }
        }
        uses_clear(r->use_table, r->use_slots, r->uses, use_count);
    }
    const size_t head = (sizeof(litryn_text_display_chunk) + 15u) / 16u * 16u;
    const size_t piece_bytes = pieces * sizeof(litryn_text_display_piece);
    const size_t style_bytes = styles * sizeof(litryn_text_draw_style);
    const size_t use_bytes = use_count * sizeof(litryn_u64);
    _Static_assert(sizeof(litryn_text_display_piece) % _Alignof(litryn_u64) == 0 &&
                       sizeof(litryn_text_draw_style) % _Alignof(litryn_u64) == 0,
                   "a page chunk's uses follow its pieces and styles aligned");
    const size_t bytes = head + piece_bytes + style_bytes + use_bytes;
    litryn_text_display_chunk *c = NULL;
    TRY(litryn_allocate(r->records, bytes, _Alignof(litryn_text_display_chunk), (void **)&c));
    *c = (litryn_text_display_chunk){.allocator = r->records,
                                     .references = 1,
                                     .bytes = bytes,
                                     .ascending = ascending,
                                     .unlisted = !listed,
                                     .use_count = use_count,
                                     .piece_count = pieces};
    if (use_bytes)
    {
        litryn_u64 *ku =
            (litryn_u64 *)(void *)((unsigned char *)c + head + piece_bytes + style_bytes);
        memcpy(ku, r->uses, use_bytes);
        c->uses = ku;
    }
    litryn_text_display_piece *kp =
        (litryn_text_display_piece *)(void *)((unsigned char *)c + head);
    litryn_text_draw_style *ks =
        (litryn_text_draw_style *)(void *)((unsigned char *)c + head + piece_bytes);
    if (piece_bytes)
    {
        memcpy(kp, r->page_pieces, piece_bytes);
        c->pieces = kp;
    }
    for (size_t i = 0; i < pieces; ++i)
    {
        ++((litryn_text_display_chunk *)(void *)kp[i].source)->references;
    }
    if (style_bytes)
    {
        memcpy(ks, r->page_styles, style_bytes);
    }
    /* Each piece is its lines' records, each naming its own line: proved against the page's line
     * chunk when the page's bases are its lines' (litryn_text_display_page_proved). */
    const litryn_text_display_page_lines *at = r->lines ? &r->lines[p] : NULL;
    const litryn_text_display_line_chunk *lines = at ? at->chunk : NULL;
    if (lines && lines->counted && !at->pending && b.line == at->first_line &&
        b.first_cluster == at->cluster && b.first_draw == at->glyph)
    {
        ++((litryn_text_display_line_chunk *)(void *)lines)->references;
        c->proved = lines;
    }
    b.chunk = c;
    b.pieces = c->pieces;
    b.piece_count = pieces;
    b.styles = styles ? ks : NULL;
    b.style_count = styles;
    r->pages[p] = b;
    return LITRYN_OK;
}

/* Page p's records built from its lines' glyph runs: each run's chunk taken or made (hold_run). */
static litryn_result run_page(litryn_text_display *r, const litryn_text_display_request *q,
                              const litryn_glyph_geometry_view *g,
                              const litryn_line_compose_view *c, size_t p, run_held *h)
{
    const litryn_glyph_geometry_page *page = &g->pages[p];
    TRY(GROW(r->allocator, r->page_line, r->page_line_room, 0, page->line_count + 1,
             struct page_line));
    size_t count = 0;
    litryn_result s = LITRYN_OK;
    for (size_t li = page->first_line; s == LITRYN_OK && li < page->first_line + page->line_count;
         ++li)
    {
        const litryn_glyph_geometry_line line_at = litryn_glyph_geometry_line_at(g, li);
        const litryn_glyph_geometry_line *line = &line_at;
        if (!line->cluster_count && !line->glyph_count)
        {
            continue;
        }
        s = hold_run(r, q, g, c, li, h);
        if (s != LITRYN_OK)
        {
            break;
        }
        const size_t k = litryn_glyph_geometry_line_run(g, li).line;
        const litryn_text_display_run_line *e = &h->chunk->lines[k];
        if (e->cluster_count != line->cluster_count || e->draw_count != line->glyph_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        ++((litryn_text_display_chunk *)(void *)h->chunk)->references;
        r->page_line[count++] = (struct page_line){
            .chunk = h->chunk, .line = li, .k = k, .flow = line->flow, .bases = h->bases};
    }
    s = s == LITRYN_OK ? page_pieces(r, g, p, count) : s;
    for (size_t i = 0; i < count; ++i)
    {
        chunk_release(r->page_line[i].chunk);
    }
    return s;
}

/* Under verify: page p's records read through its pieces are what its lines' glyph runs and the
 * composition give them, built here line by line as nothing in capture read them. */
static litryn_result verify_page(litryn_text_display *r, const litryn_text_display_request *q,
                                 const litryn_glyph_geometry_view *g,
                                 const litryn_line_compose_view *c, size_t p)
{
    const litryn_glyph_geometry_page *page = &g->pages[p];
    const litryn_text_display_page_records *b = &r->pages[p];
    REQUIRE(b->page == p && b->cluster_count == page->cluster_count &&
            b->draw_count == page->glyph_count && b->first_cluster == page->first_cluster &&
            b->first_draw == page->first_glyph);
    const litryn_page_box *box = &r->view.page_boxes[p];
    const litryn_layout_unit dx = g->flow ? 0 : box->body_left;
    const litryn_layout_unit dy = g->flow ? 0 : box->body_top;
    run_scratch *s = &r->check;
    for (size_t li = page->first_line; li < page->first_line + page->line_count; ++li)
    {
        const litryn_glyph_geometry_line line_at = litryn_glyph_geometry_line_at(g, li);
        const litryn_glyph_geometry_line *line = &line_at;
        if (!line->cluster_count && !line->glyph_count)
        {
            continue;
        }
        const litryn_glyph_geometry_records records = litryn_glyph_geometry_records_of(g, li);
        scratch_clear(s);
        TRY(line_records(r, q, g, c, records.run, records.line, line->composition_line,
                         records.place, dx, dy, s));
        REQUIRE(s->cluster_count == line->cluster_count && s->draw_count == line->glyph_count);
        for (size_t i = 0; i < s->cluster_count; ++i)
        {
            const litryn_text_display_cluster x =
                litryn_text_display_page_cluster(b, line->first_cluster - b->first_cluster + i);
            REQUIRE(same_cluster(&x, &s->clusters[i]));
        }
        for (size_t j = 0; j < s->draw_count; ++j)
        {
            const litryn_text_draw x =
                litryn_text_display_page_draw(b, line->first_glyph - b->first_draw + j);
            REQUIRE(x.style >= b->first_style && x.style - b->first_style < b->style_count &&
                    draw_style_equal(&b->styles[x.style - b->first_style], &r->view,
                                     &s->styles[s->draws[j].style], &r->view));
            litryn_text_draw want = s->draws[j];
            want.style = x.style;
            REQUIRE(same_draw(&x, &want));
        }
    }
    return LITRYN_OK;
}

/* Page p's records from page o_page of the previous display, whose records the signer found
 * equal: geometry from there, every index rebased and the composition's own records read as a
 * built page reads them, as one chunk no later display takes. Under verify, its page read back. */
static litryn_result take_page(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                               const litryn_line_compose_view *c, const litryn_text_display_view *o,
                               size_t p, size_t o_page)
{
    REQUIRE(o_page < o->page_count);
    litryn_line_compose_glyph_reader glyph_reader = litryn_line_compose_read_glyphs(c);
    litryn_line_compose_reader cluster_reader = litryn_line_compose_read(c);
    const litryn_glyph_geometry_page *page = &g->pages[p];
    const litryn_glyph_geometry_page *was = &o->page_store[o_page];
    const litryn_text_display_page_records *from_page = &o->record_store[o_page];
    REQUIRE(page->line_count == was->line_count && page->cluster_count == was->cluster_count &&
            page->glyph_count == was->glyph_count && page->cluster_count <= UINT32_MAX &&
            page->glyph_count <= UINT32_MAX);
    run_scratch *s = &r->made;
    scratch_clear(s);
    const litryn_allocator a = r->allocator;
    TRY(GROW(a, s->clusters, s->cluster_room, 0, page->cluster_count, litryn_text_display_cluster));
    TRY(GROW(a, s->draws, s->draw_room, 0, page->glyph_count, litryn_text_draw));
    TRY(GROW(a, s->styles, s->style_room, 0, page->glyph_count, litryn_text_draw_style));
    TRY(GROW(a, s->lines, s->line_room, 0, page->line_count, litryn_text_display_run_line));
    /* The records whole, as a built page holds them. */
    for (size_t k = 0; k < page->cluster_count; ++k)
    {
        const litryn_text_display_cluster taken = litryn_text_display_page_cluster(
            from_page, was->first_cluster + k - from_page->first_cluster);
        const litryn_glyph_geometry_cluster *x = &taken.geometry;
        REQUIRE(x->line >= was->first_line && x->line - was->first_line < page->line_count &&
                x->first_glyph >= was->first_glyph &&
                range(x->first_glyph - was->first_glyph, x->glyph_count, page->glyph_count));
        const size_t line = page->first_line + (x->line - was->first_line);
        const litryn_line_compose_line cl =
            litryn_line_compose_line_at(c, litryn_glyph_geometry_line_at(g, line).composition_line);
        REQUIRE(x->visual_ordinal < cl.visual_cluster_count);
        const size_t source =
            litryn_line_compose_visual_at(c, cl.first_visual_cluster + x->visual_ordinal);
        REQUIRE(source < c->cluster_count);
        const litryn_line_compose_cluster kc =
            litryn_line_compose_read_cluster(&cluster_reader, source);
        REQUIRE(kc.run < c->run_count && x->glyph_count <= kc.glyph_count);
        litryn_glyph_geometry_cluster geometry = *x;
        TRY(fit(source, &geometry.source_cluster));
        TRY(fit(p, &geometry.page));
        TRY(fit(line, &geometry.line));
        TRY(fit(page->first_glyph + (x->first_glyph - was->first_glyph), &geometry.first_glyph));
        s->clusters[k] = (litryn_text_display_cluster){
            .geometry = geometry,
            .logical_start = kc.logical_start,
            .logical_length = kc.logical_length,
            .first_mapping = kc.first_mapping,
            .mapping_count = kc.mapping_count,
            .text_start = kc.display_start,
            .text_length = kc.display_length,
            .level = litryn_line_compose_run_at(c, kc.run).record->level,
            .direction = litryn_line_compose_run_at(c, kc.run).record->direction};
        /* A cluster's draws are its shaped glyphs in order. */
        for (size_t j = 0; j < x->glyph_count; ++j)
        {
            const litryn_text_draw before = litryn_text_display_page_draw(
                from_page, x->first_glyph + j - from_page->first_draw);
            REQUIRE(before.style >= from_page->first_style &&
                    before.style - from_page->first_style < from_page->style_count);
            litryn_glyph_geometry_glyph glyph = before.geometry;
            TRY(fit(kc.first_glyph + j, &glyph.source_glyph));
            TRY(fit(source, &glyph.source_cluster));
            TRY(fit(p, &glyph.page));
            TRY(fit(line, &glyph.line));
            TRY(fit(page->first_cluster + k, &glyph.cluster));
            REQUIRE(glyph.source_glyph < c->glyph_count &&
                    glyph.glyph ==
                        litryn_line_compose_read_glyph(&glyph_reader, glyph.source_glyph).glyph &&
                    glyph.face.value == litryn_line_compose_run_at(c, kc.run).record->face.value);
            /* Its style for now its number on the page it was taken from. */
            s->draws[geometry.first_glyph + j - page->first_glyph] = (litryn_text_draw){
                .geometry = glyph, .style = (litryn_u32)(before.style - from_page->first_style)};
        }
    }
    /* The styles in draw order, each once where it changes. */
    for (size_t j = 0; j < page->glyph_count; ++j)
    {
        const litryn_text_draw_style *style = &from_page->styles[s->draws[j].style];
        if (!s->style_count ||
            !draw_style_equal(style, o, &s->styles[s->style_count - 1], &r->view))
        {
            s->styles[s->style_count++] = *style;
        }
        s->draws[j].style = (litryn_u32)(s->style_count - 1);
    }
    s->cluster_count = page->cluster_count;
    s->draw_count = page->glyph_count;
    /* Its lines, their origins on the paper (where its records stand). */
    const litryn_glyph_geometry_line origin =
        page->line_count ? litryn_text_display_line_at(&r->view, page->first_line)
                         : (litryn_glyph_geometry_line){0};
    for (size_t i = 0; i < page->line_count; ++i)
    {
        const litryn_glyph_geometry_line line_at =
            litryn_glyph_geometry_line_at(g, page->first_line + i);
        const litryn_glyph_geometry_line *line = &line_at;
        const litryn_glyph_geometry_line shown =
            litryn_text_display_line_at(&r->view, page->first_line + i);
        litryn_text_display_run_line e = {
            .first_cluster = (litryn_u32)(line->first_cluster - page->first_cluster),
            .cluster_count = (litryn_u32)line->cluster_count,
            .first_draw = (litryn_u32)(line->first_glyph - page->first_glyph),
            .draw_count = (litryn_u32)line->glyph_count};
        REQUIRE(line->first_cluster >= page->first_cluster &&
                line->first_glyph >= page->first_glyph &&
                range(e.first_cluster, e.cluster_count, page->cluster_count) &&
                range(e.first_draw, e.draw_count, page->glyph_count));
        TRY(offset(shown.inline_origin, origin.inline_origin, &e.x));
        TRY(offset(shown.baseline, origin.baseline, &e.y));
        if (e.draw_count)
        {
            e.first_style = s->draws[e.first_draw].style;
            e.last_style = s->draws[e.first_draw + e.draw_count - 1].style;
        }
        s->lines[s->line_count++] = e;
    }
    if (r->verify)
    {
        run_scratch *w = &r->check;
        scratch_clear(w);
        TRY(GROW(a, w->clusters, w->cluster_room, 0, s->cluster_count,
                 litryn_text_display_cluster));
        TRY(GROW(a, w->draws, w->draw_room, 0, s->draw_count, litryn_text_draw));
        TRY(GROW(a, w->styles, w->style_room, 0, s->style_count, litryn_text_draw_style));
        copy_records(w->clusters, s->clusters, s->cluster_count, sizeof(*s->clusters));
        copy_records(w->draws, s->draws, s->draw_count, sizeof(*s->draws));
        copy_records(w->styles, s->styles, s->style_count, sizeof(*s->styles));
    }
    /* Relative to the page: each record's line, first glyph and cluster the chunk's, its
     * positions less its first line's origin. */
    for (size_t k = 0; k < s->cluster_count; ++k)
    {
        litryn_glyph_geometry_cluster *x = &s->clusters[k].geometry;
        x->page = 0;
        x->line = (litryn_u32)(x->line - page->first_line);
        x->first_glyph = (litryn_u32)(x->first_glyph - page->first_glyph);
        TRY(offset(x->inline_start, origin.inline_origin, &x->inline_start));
        TRY(offset(x->inline_end, origin.inline_origin, &x->inline_end));
    }
    for (size_t j = 0; j < s->draw_count; ++j)
    {
        litryn_glyph_geometry_glyph *x = &s->draws[j].geometry;
        x->page = 0;
        x->line = (litryn_u32)(x->line - page->first_line);
        x->cluster = (litryn_u32)(x->cluster - page->first_cluster);
        TRY(offset(x->inline_origin, origin.inline_origin, &x->inline_origin));
        TRY(offset(x->block_origin, origin.baseline, &x->block_origin));
    }
    TRY(GROW(a, r->page_line, r->page_line_room, 0, page->line_count + 1, struct page_line));
    run_bases bases;
    litryn_text_display_chunk *made = NULL;
    TRY(make_chunk(r, s, 0, false, 0, &bases, &made));
    r->view.counted.copied += page->line_count; /* Its lines' records copied once. */
    size_t count = 0;
    for (size_t i = 0; i < page->line_count; ++i)
    {
        const litryn_glyph_geometry_line line_at =
            litryn_glyph_geometry_line_at(g, page->first_line + i);
        const litryn_glyph_geometry_line *line = &line_at;
        if (!line->cluster_count && !line->glyph_count)
        {
            continue;
        }
        ++made->references;
        r->page_line[count++] = (struct page_line){.chunk = made,
                                                   .line = page->first_line + i,
                                                   .k = i,
                                                   .flow = line->flow,
                                                   .bases = bases};
    }
    litryn_result status = page_pieces(r, g, p, count);
    for (size_t i = 0; i < count; ++i)
    {
        chunk_release(r->page_line[i].chunk);
    }
    chunk_release(made);
    TRY(status);
    if (r->verify)
    {
        const litryn_text_display_page_records *b = &r->pages[p];
        const run_scratch *w = &r->check;
        for (size_t k = 0; k < page->cluster_count; ++k)
        {
            const litryn_text_display_cluster x = litryn_text_display_page_cluster(b, k);
            REQUIRE(same_cluster(&x, &w->clusters[k]));
        }
        for (size_t j = 0; j < page->glyph_count; ++j)
        {
            const litryn_text_draw x = litryn_text_display_page_draw(b, j);
            REQUIRE(x.style >= b->first_style && x.style - b->first_style < b->style_count &&
                    draw_style_equal(&b->styles[x.style - b->first_style], &r->view,
                                     &w->styles[w->draws[j].style], &r->view));
            litryn_text_draw want = w->draws[j];
            want.style = x.style;
            REQUIRE(same_draw(&x, &want));
        }
    }
    return LITRYN_OK;
}

/* Each page's style numbers: a page's first style merged into the last one before it when equal,
 * as numbering draw by draw would; a page without records numbered where its own would stand. */
static litryn_result number_styles(litryn_text_display *r, size_t storage_limit)
{
    litryn_text_display_view *d = &r->view;
    size_t end = 0;
    const litryn_text_draw_style *last = NULL;
    for (size_t p = 0; p < d->page_count; ++p)
    {
        litryn_text_display_page_records *b = &r->pages[p];
        if (!litryn_text_display_page_exact(d, p))
        {
            /* Pending: no records, numbered where its own would stand, after the exact pages'
             * when past them, as a display holding only those would number them. */
            const litryn_glyph_geometry_page *g = &d->page_store[p];
            const bool between = p < d->exact_pages;
            const size_t cluster = between ? g->first_cluster : d->exact_clusters;
            const size_t draw = between ? g->first_glyph : d->exact_draws;
            *b =
                (litryn_text_display_page_records){.page = p,
                                                   .first_cluster = cluster,
                                                   .first_draw = draw,
                                                   .first_style = end,
                                                   .line = between ? g->first_line : d->exact_lines,
                                                   .cluster_base = cluster,
                                                   .draw_base = draw,
                                                   .style_base = end};
            continue;
        }
        if (!b->style_count)
        {
            b->first_style = b->style_base = end;
            continue;
        }
        const bool merged = last && draw_style_equal(&b->styles[0], d, last, d);
        b->first_style = b->style_base = end - (merged ? 1u : 0u);
        end = b->first_style + b->style_count;
        last = &b->styles[b->style_count - 1];
    }
    if (end > UINT32_MAX || d->storage_bytes > storage_limit ||
        end > (storage_limit - d->storage_bytes) / sizeof(litryn_text_draw_style))
    {
        return LITRYN_ERROR_LIMIT;
    }
    d->draw_style_count = end;
    d->storage_bytes += end * sizeof(litryn_text_draw_style);
    d->record_store = r->pages;
    return LITRYN_OK;
}

/* The scratch capture kept for making chunks, given back. */
static void capture_release(litryn_text_display *r)
{
    litryn_deallocate(r->allocator, r->uses, r->use_room * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    litryn_deallocate(r->allocator, r->use_table, r->use_slots * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    r->uses = r->use_table = NULL;
    r->use_room = r->use_slots = 0;
    pack_release(r);
    scratch_release(r->allocator, &r->made);
    scratch_release(r->allocator, &r->check);
    litryn_deallocate(r->allocator, r->page_line, r->page_line_room * sizeof(struct page_line),
                      _Alignof(struct page_line));
    litryn_deallocate(r->allocator, r->page_pieces,
                      r->page_piece_room * sizeof(litryn_text_display_piece),
                      _Alignof(litryn_text_display_piece));
    litryn_deallocate(r->allocator, r->page_styles,
                      r->page_style_room * sizeof(litryn_text_draw_style),
                      _Alignof(litryn_text_draw_style));
    r->page_line = NULL;
    r->page_pieces = NULL;
    r->page_styles = NULL;
    r->page_line_room = r->page_piece_room = r->page_style_room = 0;
}

/* Each exact page's records not shared whole: a page taken from the previous display copied
 * (take_page), every other one pieces of its runs' chunks (run_page), checked under verify. */
static litryn_result build_pages(litryn_text_display *r, const litryn_text_display_request *q,
                                 const litryn_glyph_geometry_view *g,
                                 const litryn_line_compose_view *c, const size_t *reused)
{
    run_held h = {0};
    litryn_result s = LITRYN_OK;
    for (size_t p = 0; s == LITRYN_OK && p < r->view.exact_pages; ++p)
    {
        if (r->pages[p].chunk || !litryn_text_display_page_exact(&r->view, p))
        {
            continue; /* Shared whole, or pending. */
        }
        if (reused && reused[p] != SIZE_MAX)
        {
            REQUIRE(r->previous);
            s = take_page(r, g, c, r->previous, p, reused[p]);
            continue;
        }
        s = run_page(r, q, g, c, p, &h);
        s = s == LITRYN_OK && r->verify ? verify_page(r, q, g, c, p) : s;
    }
    chunk_release(h.chunk);
    return s;
}

litryn_result litryn_text_display_stop(void *user, const litryn_glyph_geometry_view *g,
                                       size_t *pages, bool *pending)
{
    const litryn_text_display_request *q = user;
    REQUIRE(q && g && pages);
    *pages = g->page_count;
    if (!litryn_text_display_stops(q))
    {
        return LITRYN_OK;
    }
    litryn_line_compose_view c;
    litryn_line_compose_patch patch[3];
    litryn_linebreak_view breaks;
    litryn_typesetting_view shaping;
    TRY(composed(g, &c, patch, NULL));
    TRY(litryn_linebreak_get(c.linebreak, &breaks));
    TRY(litryn_typesetting_get(breaks.typesetting, &shaping));
    return litryn_text_display_exact_pages(q, &shaping, &c, g, false, pages, pending, NULL);
}

/* Keep the exact composition's text chunks. The display's page chunks and they may
 * have different lifetimes, for example when a story ran a script and cannot be shared. */
static void hold_chunks(litryn_text_display *r, litryn_allocator source_records)
{
    const litryn_text_sequence *x = litryn_text_itemization_chunks(r->input);
    if (litryn_text_sequence_made_with(x, r->records) ||
        (litryn_allocator_is_valid(source_records) &&
         litryn_text_sequence_made_with(x, source_records)))
    {
        litryn_text_sequence_hold(x);
        r->chunks = r->view.chunks = x;
    }
}

/* The display's own copy of the composition's text, mappings, lines and paragraphs, read through a
 * view of them alone: for a composition another allocator holds. */
static litryn_result copy_composition(litryn_text_display *r, const litryn_line_compose_view *c)
{
    const size_t mappings = r->view.mapping_count;
    const size_t bytes = r->view.display_length;
    REQUIRE(mappings <= SIZE_MAX / sizeof(litryn_line_compose_mapping));
    if (mappings)
    {
        TRY(litryn_allocate(r->allocator, mappings * sizeof(litryn_line_compose_mapping),
                            _Alignof(litryn_line_compose_mapping), (void **)&r->own_mappings));
        for (size_t i = 0; i < mappings; ++i)
        {
            r->own_mappings[i] = litryn_line_compose_mapping_at(c, i);
        }
    }
    if (bytes)
    {
        TRY(litryn_allocate(r->allocator, bytes, 1, (void **)&r->own_text));
        for (size_t i = 0; i < c->piece_count; ++i)
        {
            const litryn_line_compose_piece *piece = &c->pieces[i];
            const size_t from = piece->first[LITRYN_LINE_COMPOSE_BYTES];
            const size_t to = piece->end[LITRYN_LINE_COMPOSE_BYTES];
            REQUIRE(from <= to && to <= bytes);
            if (to > from)
            {
                memcpy(r->own_text + from, litryn_line_compose_text(c, from), to - from);
            }
        }
        if (!c->piece_count)
        {
            REQUIRE(c->display_utf8);
            memcpy(r->own_text, c->display_utf8, bytes);
        }
    }
    r->composed_view = (litryn_line_compose_view){.display_length = bytes,
                                                  .mapping_count = mappings,
                                                  .display_utf8 = r->own_text,
                                                  .mappings = r->own_mappings};
    if (c->line_count)
    {
        REQUIRE(c->line_count <= SIZE_MAX / sizeof(*r->own_lines));
        TRY(litryn_allocate(r->allocator, c->line_count * sizeof(*r->own_lines),
                            _Alignof(litryn_line_compose_line), (void **)&r->own_lines));
        litryn_line_compose_line_reader read = litryn_line_compose_lines_read(c);
        for (size_t i = 0; i < c->line_count; ++i)
        {
            r->own_lines[i] = litryn_line_compose_read_line(&read, i);
        }
        r->composed_view.line_array = r->own_lines;
        r->composed_view.line_count = c->line_count;
        r->composed_view.visual_cluster_count = c->visual_cluster_count;
    }
    if (c->paragraph_count)
    {
        REQUIRE(c->paragraph_count <= SIZE_MAX / sizeof(*r->own_paragraphs));
        TRY(litryn_allocate(r->allocator, c->paragraph_count * sizeof(*r->own_paragraphs),
                            _Alignof(litryn_lineflow_paragraph), (void **)&r->own_paragraphs));
        r->composed_view.paragraph_array = r->own_paragraphs;
        r->composed_view.paragraph_count = c->paragraph_count;
        for (size_t i = 0; i < c->paragraph_count; ++i)
        {
            r->own_paragraphs[i] = litryn_line_compose_paragraph_at(c, i);
        }
    }
    return LITRYN_OK;
}

/* Frees `count` flags; *flags is NULL afterwards. */
static void flags_free(litryn_allocator a, bool **flags, size_t count)
{
    litryn_deallocate(a, *flags, *flags ? count * sizeof(bool) : 0, _Alignof(bool));
    *flags = NULL;
}

/* `count` cleared flags. */
static litryn_result flags_make(litryn_allocator a, size_t count, bool **flags)
{
    TRY(litryn_allocate(a, count * sizeof(bool), _Alignof(bool), (void **)flags));
    memset(*flags, 0, count * sizeof(bool));
    return LITRYN_OK;
}

/* The pages the capture makes exact, which geometry stopped by the same rules
 * (litryn_text_display_stop) built, and only those. `holes` receives those left pending before the
 * last of them and `sourced` those its exact sources need (litryn_text_display_view.pending,
 * .sourced), each NULL where it would mark none. */
static litryn_result decide_exact(litryn_allocator a, const litryn_text_display_request *q,
                                  const litryn_typesetting_view *shaping,
                                  const litryn_line_compose_view *c,
                                  const litryn_glyph_geometry_view *g, size_t *exact, bool **holes,
                                  bool **sourced)
{
    litryn_result r = LITRYN_OK;
    if (g->page_count && litryn_text_display_stops(q))
    {
        r = flags_make(a, g->page_count, holes);
        if (r == LITRYN_OK && q->sources_shared && q->exact_source_count)
        {
            r = flags_make(a, g->page_count, sourced);
        }
    }
    r = r == LITRYN_OK
            ? litryn_text_display_exact_pages(q, shaping, c, g, true, exact, *holes, *sourced)
            : r;
    size_t pending = 0;
    size_t needed = 0;
    for (size_t p = 0; r == LITRYN_OK && p < *exact; ++p)
    {
        const bool hole = *holes && (*holes)[p];
        pending += hole;
        needed += *sourced && (*sourced)[p];
        r = hole || litryn_glyph_geometry_built(g, p) ? r : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r != LITRYN_OK || !pending)
    {
        flags_free(a, holes, g->page_count);
    }
    if (r != LITRYN_OK || !needed)
    {
        flags_free(a, sourced, g->page_count);
    }
    return r;
}

litryn_result litryn_text_display_capture(litryn_allocator a, const litryn_text_display_request *q,
                                          litryn_text_display **out)
{
    REQUIRE(q && out && q->publication && q->resources &&
            q->resource_namespace == litryn_font_resources_namespace(q->resources));
    const litryn_text_display_limits l = q->limits;
    REQUIRE(l.pages && l.lines && l.clusters && l.glyphs && l.mappings && l.bytes &&
            l.storage_bytes);

    const struct
    {
        const litryn_text_display_strike *spans;
        size_t count;
    } decorations[] = {{q->strikes, q->strike_count},
                       {q->underlines, q->underline_count},
                       {q->overlines, q->overline_count}};

    for (size_t kind = 0; kind < 3; ++kind)
    {
        const litryn_text_display_strike *spans = decorations[kind].spans;
        REQUIRE(!decorations[kind].count || spans);
        for (size_t i = 0; i < decorations[kind].count; ++i)
        {
            REQUIRE(spans[i].logical_length &&
                    spans[i].logical_start <= SIZE_MAX - spans[i].logical_length &&
                    (!i || spans[i - 1].logical_start + spans[i - 1].logical_length <
                               spans[i].logical_start));
        }
    }
    for (size_t kind = 0; kind < 3; ++kind)
    {
        const litryn_text_display_line *lines = q->rule_lines[kind];
        REQUIRE(!q->rule_line_counts[kind] || lines);
        for (size_t i = 0; i < q->rule_line_counts[kind]; ++i)
        {
            const litryn_text_display_line *drawn = &lines[i];
            REQUIRE(drawn->logical_length &&
                    drawn->logical_start <= SIZE_MAX - drawn->logical_length &&
                    (drawn->set & ~(7u | LITRYN_TEXT_RULE_WHOLE)) == 0 &&
                    (!(drawn->set & 4u)) == !drawn->dash_count &&
                    (!i || lines[i - 1].logical_start + lines[i - 1].logical_length <=
                               drawn->logical_start));
            const litryn_quantity_length *dash = NULL;
            size_t n = 0;
            REQUIRE(!drawn->dash_count ||
                    (litryn_stop_table_dash(q->stops, drawn->dash, &dash, &n) &&
                     n == drawn->dash_count));
        }
    }
    REQUIRE(!q->color_count || q->colors);
    for (size_t i = 0; i < q->color_count; ++i)
    {
        REQUIRE(q->colors[i].logical_length &&
                q->colors[i].logical_start <= SIZE_MAX - q->colors[i].logical_length &&
                (!i || q->colors[i - 1].logical_start + q->colors[i - 1].logical_length <=
                           q->colors[i].logical_start));
    }
    litryn_glyph_geometry_view g;
    litryn_line_compose_view c;
    TRY(litryn_glyph_geometry_get(q->geometry, &g));
    litryn_line_compose_patch patch[3];
    const litryn_line_compose_result *composition = NULL;
    TRY(composed(&g, &c, patch, &composition));
    REQUIRE(g.flow ? (!q->page && !q->inline_measure) : q->inline_measure > 0);
    litryn_publishing_flow_view flow = {0};
    litryn_publishing_view model = {0};
    if (g.flow)
    {
        TRY(litryn_publishing_flow_get(g.flow, &flow));
        TRY(litryn_publishing_get(flow.publishing, &model));
        REQUIRE(g.page_count == model.page_count && g.line_count == flow.placed_lines);
    }
    if (q->page)
    {
        litryn_page_box page = *q->page;
        REQUIRE(page.source_page && page.body_top >= 0 && page.body_bottom > page.body_top);
        page.consumed_flow_extent = page.body_bottom - page.body_top;
        REQUIRE(litryn_page_box_valid(page) &&
                page.body_right - page.body_left == q->inline_measure);
        litryn_pagination_view pagination;
        TRY(litryn_pagination_get(g.pagination, &pagination));
        REQUIRE(pagination.page_block_extent == page.consumed_flow_extent);
    }

    litryn_linebreak_view breaks;
    litryn_typesetting_view shaping;
    TRY(litryn_linebreak_get(c.linebreak, &breaks));
    TRY(litryn_typesetting_get(breaks.typesetting, &shaping));
    TRY(validate(q, &g, &c));
    size_t mapping_count = c.mapping_count;
    if (g.flow)
    {
        mapping_count = g.line_count
                            ? litryn_line_compose_line_at(&c, g.line_count - 1).first_mapping +
                                  litryn_line_compose_line_at(&c, g.line_count - 1).mapping_count
                            : 0;
    }
    size_t storage = sizeof(litryn_text_display);
#define COUNT(n, cap, T) \
    do \
    { \
        if ((n) > (cap) || storage > l.storage_bytes || \
            (n) > (l.storage_bytes - storage) / sizeof(T)) \
            return LITRYN_ERROR_LIMIT; \
        storage += (n) * sizeof(T); \
    } while (0)
    COUNT(g.page_count, l.pages, litryn_glyph_geometry_page);
    COUNT(g.page_count, l.pages, litryn_page_box);
    COUNT(g.line_count, l.lines, litryn_glyph_geometry_line);
    COUNT(g.cluster_count, l.clusters, litryn_text_display_cluster);
    COUNT(g.glyph_count, l.glyphs, litryn_text_draw);
    COUNT(mapping_count, l.mappings, litryn_line_compose_mapping);
    const bool lanes = g.flow && flow.lanes;
    if (g.flow)
    {
        COUNT(g.line_count, l.lines, size_t);
        COUNT(g.line_count, l.lines, litryn_line_box);
    }
    if (lanes)
    {
        COUNT(g.line_count, l.lines, litryn_line_box);
    }
    COUNT(g.placed_count, SIZE_MAX, litryn_glyph_placed_range);
    COUNT(g.placed_order ? g.placed_count : 0, SIZE_MAX, size_t);
    COUNT(g.flow && g.unplaced ? g.placed_count : 0, SIZE_MAX, litryn_line_box);
    COUNT(c.display_length, l.bytes, unsigned char);
    /* The composition's records are charged alike whether the display holds or copies them. */
    COUNT(c.line_count, SIZE_MAX, litryn_line_compose_line);
    COUNT(c.paragraph_count, SIZE_MAX, litryn_lineflow_paragraph);
    COUNT(q->gradients ? q->gradient_count : 0, SIZE_MAX, litryn_gradient);
#undef COUNT
    /* The exact pages' lines, clusters and draws come before every later pending page's; a page
     * left pending before them holds none of its own. */
    size_t exact = 0;
    bool *holes = NULL;
    bool *sourced = NULL;
    TRY(decide_exact(a, q, &shaping, &c, &g, &exact, &holes, &sourced));
    size_t exact_lines = g.line_count;
    size_t exact_clusters = g.cluster_count;
    size_t exact_draws = g.glyph_count;
    for (size_t p = exact; p < g.page_count; ++p)
    {
        const litryn_glyph_geometry_page *page = &g.pages[p];
        exact_lines = page->line_count ? smallest(exact_lines, page->first_line) : exact_lines;
        exact_clusters =
            page->cluster_count ? smallest(exact_clusters, page->first_cluster) : exact_clusters;
        exact_draws = page->glyph_count ? smallest(exact_draws, page->first_glyph) : exact_draws;
    }
    litryn_text_display *r = NULL;
    litryn_result made = litryn_allocate(a, sizeof(*r), _Alignof(litryn_text_display), (void **)&r);
    if (made != LITRYN_OK)
    {
        flags_free(a, &holes, g.page_count);
        flags_free(a, &sourced, g.page_count);
        return made;
    }
    *r = (litryn_text_display){.allocator = a,
                               .records = litryn_allocator_is_valid(q->records) ? q->records : a,
                               .input = shaping.itemization,
                               .view = {.publication = q->publication,
                                        .resource_namespace = q->resource_namespace,
                                        .inline_measure = q->inline_measure,
                                        .page_count = g.page_count,
                                        .line_count = g.line_count,
                                        .empty_turn_count = g.empty_turn_count,
                                        .cluster_count = g.cluster_count,
                                        .draw_count = g.glyph_count,
                                        .mapping_count = mapping_count,
                                        .display_length = c.display_length,
                                        .gradient_count = q->gradients ? q->gradient_count : 0,
                                        .storage_bytes = storage,
                                        .framed = g.flow != NULL,
                                        .overset = flow.overset,
                                        .plan_generation = q->plan_generation,
                                        .exact_pages = exact,
                                        .exact_lines = exact_lines,
                                        .exact_clusters = exact_clusters,
                                        .exact_draws = exact_draws,
                                        .pending = holes,
                                        .sourced = sourced}};
    litryn_result s = litryn_font_resources_retain(q->resources);
    if (s == LITRYN_OK)
    {
        r->resources = q->resources;
        r->view.resources = q->resources;
    }
#define COPY(f, n, T, src) \
    if (s == LITRYN_OK) \
    s = litryn_text_display_copy(a, src, r->view.n, sizeof(T), _Alignof(T), \
                                 (const void **)&r->view.f)
    COPY(page_store, page_count, litryn_glyph_geometry_page, g.pages);
    COPY(page_boxes, page_count, litryn_page_box, NULL);
    r->view.placed_count = s == LITRYN_OK ? g.placed_count : 0;
    COPY(placed, placed_count, litryn_glyph_placed_range, g.placed);
    if (g.placed_order)
    {
        COPY(placed_order, placed_count, size_t, g.placed_order);
    }
    if (g.empty_turn_count)
    {
        COPY(empty_turns, empty_turn_count, litryn_glyph_line_turn, g.empty_turns);
    }
    r->composed_view = c;
    r->view.composition = &r->composed_view;
    if (s == LITRYN_OK && (litryn_line_compose_same_allocator(composition, r->records) ||
                           (litryn_allocator_is_valid(q->source_records) &&
                            litryn_line_compose_same_allocator(composition, q->source_records))))
    {
        r->composed = (litryn_line_compose_result *)(void *)(uintptr_t)composition;
        litryn_line_compose_retain(r->composed);
        hold_chunks(r, q->source_records);
    }
    else if (s == LITRYN_OK)
    {
        s = copy_composition(r, &c);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_text_display_copy(
            a, NULL, r->view.page_count, sizeof(litryn_text_display_page_lines),
            _Alignof(litryn_text_display_page_lines), (const void **)&r->lines);
        r->view.page_lines = r->lines;
    }
    COPY(gradients, gradient_count, litryn_gradient, q->gradients);
    /* Each gradient's stops held in the display's own lists, which outlive the request's. */
    if (s == LITRYN_OK)
    {
        s = litryn_stop_table_init(&r->stops, a);
        r->view.stops = &r->stops;
    }
    for (size_t i = 0; s == LITRYN_OK && i < r->view.gradient_count; ++i)
    {
        litryn_gradient *own = (litryn_gradient *)&r->view.gradients[i];
        s = litryn_stop_table_translate_gradient(&r->stops, q->stops, own->stops, &own->stops);
        s = s == LITRYN_OK && own->count < 2 ? LITRYN_ERROR_INVALID_ARGUMENT : s;
    }
    r->view.storage_bytes += litryn_stop_table_bytes(&r->stops);
    r->view.lanes = lanes;
#undef COPY
    if (s != LITRYN_OK)
    {
        litryn_text_display_destroy(r);
        return s;
    }
    const size_t *reused = g.reused;
    const litryn_text_display_view *o = q->previous ? &q->previous->view : NULL;
    r->previous = o;
    r->verify = q->verify;
    r->share = litryn_allocator_is_valid(q->records);
    r->ids = q->ids;
    r->named = q->ids ? q->ids->next + 1 : 0;
    r->compose = &c;
    const bool share = litryn_allocator_is_valid(q->records);
    s = litryn_text_display_copy(
        a, NULL, r->view.page_count, sizeof(litryn_text_display_page_records),
        _Alignof(litryn_text_display_page_records), (const void **)&r->pages);
    if (s == LITRYN_OK && (r->view.storage_bytes > l.storage_bytes ||
                           r->view.page_count > (l.storage_bytes - r->view.storage_bytes) /
                                                    sizeof(litryn_text_display_page_records)))
    {
        s = LITRYN_ERROR_LIMIT;
    }
    r->view.storage_bytes += s == LITRYN_OK ? r->view.page_count * sizeof(*r->pages) : 0;
    /* First the pages shared whole; then each page's paper and lines, and the records of the rest
     * as pieces of their runs' chunks, standing where their lines do. */
    for (size_t p = 0; s == LITRYN_OK && p < exact; ++p)
    {
        if ((holes && holes[p]) || !reused || reused[p] == SIZE_MAX)
        {
            continue;
        }
        if (!q->signer || !o || q->signer->matches[p] != reused[p])
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            continue;
        }
        /* Shared as it is, when it is what copying it would give; else copied. */
        bool refused = false;
        if (share && share_page(r, &g, &c, o, p, reused[p], patch, q->previous->composition,
                                q->verify, &r->pages[p], &refused))
        {
            /* Referenced now, so a refusal below releases what it took. */
            ++((litryn_text_display_chunk *)(void *)r->pages[p].chunk)->references;
            continue;
        }
        s = refused ? LITRYN_ERROR_INVALID_ARGUMENT : s;
        r->pages[p] = (litryn_text_display_page_records){0};
    }
    s = s == LITRYN_OK ? (g.flow ? frame_paper(r, &model) : paper(r, q->page)) : s;
    s = s == LITRYN_OK ? place_lines(r, &g, g.flow ? &flow : NULL, lanes, q->signer, o) : s;
    s = s == LITRYN_OK && r->verify ? lines_found_by_composition(r) : s;
    s = s == LITRYN_OK ? build_pages(r, q, &g, &c, reused) : s;
    s = s == LITRYN_OK ? number_styles(r, l.storage_bytes) : s;
    if (s == LITRYN_OK && q->signer && o)
    {
        s = match_built(r, q->signer, &g, &c, o, reused, q->verify, l.storage_bytes);
    }
    s = s == LITRYN_OK && g.flow ? unheld_boxes(r, o) : s;
    s = s == LITRYN_OK && g.flow ? rank_exact_lines(r) : s;
    if (s == LITRYN_OK)
    {
        s = strike_rules(r, &c, q, l.storage_bytes, reused, &g);
    }
    if (s == LITRYN_OK && q->signer)
    {
        s = litryn_signatures_adopt(r->allocator, r->records, &r->view, q->signer, l.storage_bytes);
    }
    if (s == LITRYN_OK)
    {
        pend(r, &g);
        capture_release(r);
    }
    if (s != LITRYN_OK)
    {
        litryn_text_display_destroy(r);
        return s;
    }
    r->composition = patch[0].stamp;
    r->compose = NULL;
    *out = r;
    return LITRYN_OK;
}

litryn_u64 litryn_text_display_composition(const litryn_text_display *r)
{
    return r ? r->composition : 0;
}

litryn_result litryn_text_display_get(const litryn_text_display *r, litryn_text_display_view *out)
{
    REQUIRE(r && out);
    *out = r->view;
    return LITRYN_OK;
}

litryn_result litryn_text_display_validate_input(const litryn_text_display *v,
                                                 const litryn_text_itemization *input)
{
    return v && input && v->input == input ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Whether bytes [at, at + length) of one display's text are those from `bt` of another's. */
static bool texts_equal(const litryn_text_display_view *a, size_t at,
                        const litryn_text_display_view *b, size_t bt, size_t length)
{
    while (length)
    {
        size_t n = 0;
        const unsigned char *x = litryn_text_display_text(a, at, &n);
        n = n < length ? n : length;
        if (!n || !litryn_text_display_text_is(b, bt, x, n))
        {
            return false;
        }
        at += n;
        bt += n;
        length -= n;
    }
    return true;
}

/* What a page's numbers count from: its first ones, and of each flow (LITRYN_PAGE_FLOWS) those of
 * its first line, cluster and glyph there. */
typedef struct page_bases
{
    size_t page, line, cluster, glyph;

    struct
    {
        size_t composition, paragraph, logical, source_cluster, mapping, text, source_glyph;
    } from[LITRYN_PAGE_FLOWS];
} page_bases;

static page_bases bases(const litryn_text_display_view *d, size_t p)
{
    const litryn_glyph_geometry_page *g = &d->page_store[p];
    page_bases b = {
        .page = p, .line = g->first_line, .cluster = g->first_cluster, .glyph = g->first_glyph};
    bool lined[LITRYN_PAGE_FLOWS] = {false};
    bool filled[LITRYN_PAGE_FLOWS] = {false};
    bool drawn[LITRYN_PAGE_FLOWS] = {false};
    for (size_t i = 0; i < g->line_count; ++i)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(d, g->first_line + i);
        const unsigned f = l.flow;
        if (!lined[f])
        {
            b.from[f].composition = l.composition_line;
            b.from[f].paragraph = l.paragraph;
            b.from[f].logical = l.logical_start;
            lined[f] = true;
        }
        if (l.cluster_count && !filled[f])
        {
            const litryn_text_display_cluster c = litryn_text_display_page_cluster(
                &d->record_store[p], l.first_cluster - g->first_cluster);
            b.from[f].source_cluster = c.geometry.source_cluster;
            b.from[f].mapping = c.first_mapping;
            b.from[f].text = c.text_start;
            filled[f] = true;
        }
        if (l.glyph_count && !drawn[f])
        {
            b.from[f].source_glyph =
                litryn_text_display_page_draw(&d->record_store[p], l.first_glyph - g->first_glyph)
                    .geometry.source_glyph;
            drawn[f] = true;
        }
    }
    return b;
}

/* Rules are in line order: the first one at or after line. */
static size_t first_rule(const litryn_text_display_view *d, size_t line)
{
    size_t lo = 0;
    size_t hi = d->rule_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (d->rule_store[mid].line < line)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

static bool lines_equal(const litryn_glyph_geometry_line *x, const page_bases *a,
                        const litryn_glyph_geometry_line *y, const page_bases *b)
{
    const unsigned f = x->flow;
    return f == y->flow &&
           x->input_line - a->from[f].composition == y->input_line - b->from[f].composition &&
           x->composition_line - a->from[f].composition ==
               y->composition_line - b->from[f].composition &&
           x->page - a->page == y->page - b->page &&
           x->paragraph - a->from[f].paragraph == y->paragraph - b->from[f].paragraph &&
           x->logical_start - a->from[f].logical == y->logical_start - b->from[f].logical &&
           x->logical_length == y->logical_length && x->block_start == y->block_start &&
           x->baseline == y->baseline && x->block_end == y->block_end &&
           x->logical_inline_advance == y->logical_inline_advance &&
           x->optical_inline_advance == y->optical_inline_advance &&
           x->inline_origin == y->inline_origin && x->left_protrusion == y->left_protrusion &&
           x->right_protrusion == y->right_protrusion && x->left_source == y->left_source &&
           x->right_source == y->right_source && x->turned == y->turned &&
           x->turn_measure == y->turn_measure && x->right_to_left == y->right_to_left &&
           x->nudge[0] == y->nudge[0] && x->nudge[1] == y->nudge[1] &&
           x->first_cluster - a->cluster == y->first_cluster - b->cluster &&
           x->cluster_count == y->cluster_count &&
           x->first_glyph - a->glyph == y->first_glyph - b->glyph &&
           x->glyph_count == y->glyph_count;
}

/* Clusters x and y, both of flow f. */
static bool clusters_equal(const litryn_text_display_cluster *x, const page_bases *a,
                           const litryn_text_display_cluster *y, const page_bases *b, unsigned f)
{
    const litryn_glyph_geometry_cluster *p = &x->geometry;
    const litryn_glyph_geometry_cluster *q = &y->geometry;
    return p->source_cluster - a->from[f].source_cluster ==
               q->source_cluster - b->from[f].source_cluster &&
           p->page - a->page == q->page - b->page && p->line - a->line == q->line - b->line &&
           p->visual_ordinal == q->visual_ordinal && p->inline_start == q->inline_start &&
           p->shape_advance == q->shape_advance && p->word_space_delta == q->word_space_delta &&
           p->math_glue_delta == q->math_glue_delta && p->tracking_delta == q->tracking_delta &&
           p->fixed_tracking == q->fixed_tracking &&
           p->desired_word_space == q->desired_word_space &&
           p->desired_letter_spacing == q->desired_letter_spacing &&
           p->inline_end == q->inline_end && p->suppressed == q->suppressed &&
           p->display_empty == q->display_empty &&
           p->first_glyph - a->glyph == q->first_glyph - b->glyph &&
           p->glyph_count == q->glyph_count &&
           x->logical_start - a->from[f].logical == y->logical_start - b->from[f].logical &&
           x->logical_length == y->logical_length &&
           x->first_mapping - a->from[f].mapping == y->first_mapping - b->from[f].mapping &&
           x->mapping_count == y->mapping_count &&
           x->text_start - a->from[f].text == y->text_start - b->from[f].text &&
           x->text_length == y->text_length && x->level == y->level && x->direction == y->direction;
}

static bool styles_equal(const litryn_text_display_view *da, size_t x,
                         const litryn_text_display_view *db, size_t y)
{
    const litryn_text_draw_style a = litryn_text_display_style_at(da, x);
    const litryn_text_draw_style b = litryn_text_display_style_at(db, y);
    return draw_style_equal(&a, da, &b, db);
}

/* Draws x and y, both of flow f. */
static bool draws_equal(const litryn_text_display_view *da, const litryn_text_draw *x,
                        const page_bases *a, const litryn_text_display_view *db,
                        const litryn_text_draw *y, const page_bases *b, unsigned f)
{
    const litryn_glyph_geometry_glyph *p = &x->geometry;
    const litryn_glyph_geometry_glyph *q = &y->geometry;
    return p->source_glyph - a->from[f].source_glyph == q->source_glyph - b->from[f].source_glyph &&
           p->source_cluster - a->from[f].source_cluster ==
               q->source_cluster - b->from[f].source_cluster &&
           p->page - a->page == q->page - b->page && p->line - a->line == q->line - b->line &&
           p->cluster - a->cluster == q->cluster - b->cluster && p->glyph == q->glyph &&
           p->face.value == q->face.value && p->inline_origin == q->inline_origin &&
           p->block_origin == q->block_origin && p->inline_advance == q->inline_advance &&
           p->block_advance == q->block_advance &&
           p->horizontal_scale_numerator == q->horizontal_scale_numerator &&
           p->horizontal_scale_denominator == q->horizontal_scale_denominator &&
           x->style < da->draw_style_count && y->style < db->draw_style_count &&
           styles_equal(da, x->style, db, y->style);
}

/* With ranks, b's line orders read as ranks[line] and are compared as they stand (a stopped
 * display's exact page against a whole one's ranked alike); without, relative to the pages. */
static litryn_result page_equal(const litryn_text_display *ra, size_t pa,
                                const litryn_text_display *rb, size_t pb, const size_t *ranks,
                                bool *equal)
{
    REQUIRE(ra && rb && equal && pa < ra->view.page_count && pb < rb->view.page_count);
    const litryn_text_display_view *da = &ra->view;
    const litryn_text_display_view *db = &rb->view;
    *equal = false;
    if (!litryn_text_display_page_exact(da, pa) || !litryn_text_display_page_exact(db, pb))
    {
        return LITRYN_OK; /* A pending page holds no records to compare. */
    }
    const litryn_glyph_geometry_page *ga = &da->page_store[pa];
    const litryn_glyph_geometry_page *gb = &db->page_store[pb];
    const page_bases a = bases(da, pa);
    const page_bases b = bases(db, pb);
    if (ga->line_count != gb->line_count || ga->cluster_count != gb->cluster_count ||
        ga->glyph_count != gb->glyph_count || ga->block_extent != gb->block_extent ||
        ga->blank != gb->blank || ga->overfull != gb->overfull ||
        ga->input_page - pa != gb->input_page - pb ||
        !litryn_page_box_equal(da->page_boxes[pa], db->page_boxes[pb]) ||
        da->framed != db->framed || da->inline_measure != db->inline_measure ||
        da->resource_namespace != db->resource_namespace)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < ga->line_count; ++i)
    {
        const size_t la = ga->first_line + i;
        const size_t lb = gb->first_line + i;
        const litryn_glyph_geometry_line xa = litryn_text_display_line_at(da, la);
        const litryn_glyph_geometry_line xb = litryn_text_display_line_at(db, lb);
        if (!lines_equal(&xa, &a, &xb, &b))
        {
            return LITRYN_OK;
        }
        if (da->framed)
        {
            litryn_line_box x = litryn_text_display_line_box(da, la);
            litryn_line_box y = litryn_text_display_line_box(db, lb);
            if (x.page - pa != y.page - pb || (ranks ? x.order != ranks[lb]
                                                     : x.order - a.from[xa.flow].composition !=
                                                           y.order - b.from[xb.flow].composition))
            {
                return LITRYN_OK;
            }
            x.page = y.page = 0;
            x.order = y.order = 0;
            if (!litryn_line_box_equal(x, y) ||
                litryn_text_display_line_frame(da, la) != litryn_text_display_line_frame(db, lb) ||
                litryn_text_display_source_line(da,
                                                litryn_text_display_line_composition_line(da, la)) -
                        a.line !=
                    litryn_text_display_source_line(
                        db, litryn_text_display_line_composition_line(db, lb)) -
                        b.line ||
                da->lanes != db->lanes)
            {
                return LITRYN_OK;
            }
            if (da->lanes)
            {
                /* Lanes: their columns too. */
                x = litryn_text_display_line_column(da, la);
                y = litryn_text_display_line_column(db, lb);
                x.page = y.page = 0;
                x.order = y.order = 0;
                if (!litryn_line_box_equal(x, y))
                {
                    return LITRYN_OK;
                }
            }
        }
        size_t ra0 = first_rule(da, la);
        size_t rb0 = first_rule(db, lb);
        for (;; ++ra0, ++rb0)
        {
            const bool ea = ra0 == da->rule_count || da->rule_store[ra0].line != la;
            const bool eb = rb0 == db->rule_count || db->rule_store[rb0].line != lb;
            if (ea || eb)
            {
                if (ea != eb)
                {
                    return LITRYN_OK;
                }
                break;
            }
            const litryn_text_rule *x = &da->rule_store[ra0];
            const litryn_text_rule *y = &db->rule_store[rb0];
            if (x->page - pa != y->page - pb || x->face.value != y->face.value ||
                x->inline_start != y->inline_start || x->inline_end != y->inline_end ||
                x->baseline != y->baseline || x->materialized_size != y->materialized_size ||
                x->units_per_em != y->units_per_em || x->kind != y->kind || x->color != y->color ||
                !litryn_ink_equal(&x->ink, &y->ink) || x->line_set != y->line_set ||
                x->line_width != y->line_width || x->line_offset != y->line_offset ||
                !litryn_text_rule_turn_equal(x, y) || !index_same(x->gradient, da, y->gradient, db))
            {
                return LITRYN_OK;
            }
        }
    }
    for (size_t i = 0; i < ga->cluster_count; ++i)
    {
        const litryn_text_display_cluster xc =
            litryn_text_display_page_cluster(&da->record_store[pa], i);
        const litryn_text_display_cluster yc =
            litryn_text_display_page_cluster(&db->record_store[pb], i);
        const litryn_text_display_cluster *x = &xc;
        const litryn_text_display_cluster *y = &yc;
        const unsigned f = litryn_text_display_page_flow(da, pa, x->geometry.line);
        if (!clusters_equal(x, &a, y, &b, f) ||
            (x->text_length && !texts_equal(da, x->text_start, db, y->text_start, x->text_length)))
        {
            return LITRYN_OK;
        }
        for (size_t k = 0; k < x->mapping_count; ++k)
        {
            const litryn_line_compose_mapping m =
                litryn_text_display_mapping(da, x->first_mapping + k);
            const litryn_line_compose_mapping n =
                litryn_text_display_mapping(db, y->first_mapping + k);
            if (m.line - a.line != n.line - b.line ||
                m.display_start - a.from[f].text != n.display_start - b.from[f].text ||
                m.display_length != n.display_length || m.origin != n.origin ||
                m.logical_start - a.from[f].logical != n.logical_start - b.from[f].logical ||
                m.logical_length != n.logical_length || m.affinity != n.affinity)
            {
                return LITRYN_OK;
            }
        }
    }
    for (size_t i = 0; i < ga->glyph_count; ++i)
    {
        const litryn_text_draw xd = litryn_text_display_page_draw(&da->record_store[pa], i);
        const litryn_text_draw yd = litryn_text_display_page_draw(&db->record_store[pb], i);
        const unsigned f = litryn_text_display_page_flow(da, pa, xd.geometry.line);
        if (!draws_equal(da, &xd, &a, db, &yd, &b, f))
        {
            return LITRYN_OK;
        }
    }
    *equal = true;
    return LITRYN_OK;
}

litryn_result litryn_text_display_pages_equal(const litryn_text_display *ra, size_t pa,
                                              const litryn_text_display *rb, size_t pb, bool *equal)
{
    return page_equal(ra, pa, rb, pb, NULL, equal);
}

litryn_result litryn_text_display_prefix_equal(litryn_allocator allocator,
                                               const litryn_text_display *part,
                                               const litryn_text_display *whole, bool *equal)
{
    REQUIRE(part && whole && equal && litryn_allocator_is_valid(allocator));
    const litryn_text_display_view *d = &part->view;
    const litryn_text_display_view *w = &whole->view;
    *equal = false;
    if (d->page_count != w->page_count || d->line_count != w->line_count ||
        w->exact_pages != w->page_count || d->framed != w->framed)
    {
        return LITRYN_OK;
    }
    /* The whole display's exact-line orders, ranked: each line by its order, then numbered. */
    size_t *ranks = NULL;
    size_t *line_at = NULL;
    const size_t n = d->framed ? w->line_count : 0;
    REQUIRE(n <= SIZE_MAX / sizeof(size_t));
    litryn_result s = LITRYN_OK;
    bool same = true;
    if (n)
    {
        s = litryn_allocate(allocator, n * sizeof(size_t), _Alignof(size_t), (void **)&ranks);
        if (s == LITRYN_OK)
        {
            s = litryn_allocate(allocator, n * sizeof(size_t), _Alignof(size_t), (void **)&line_at);
        }
    }
    if (s == LITRYN_OK && n)
    {
        for (size_t o = 0; o < n; ++o)
        {
            line_at[o] = SIZE_MAX;
        }
        for (size_t l = 0; same && l < d->exact_lines; ++l)
        {
            if (!litryn_text_display_line_exact(d, l))
            {
                continue;
            }
            const size_t order = litryn_text_display_line_box(w, l).order;
            same = order < n && line_at[order] == SIZE_MAX;
            if (same)
            {
                line_at[order] = l;
            }
        }
        for (size_t o = 0, next = 0; same && o < n; ++o)
        {
            if (line_at[o] != SIZE_MAX)
            {
                ranks[line_at[o]] = next++;
            }
        }
    }
    for (size_t p = 0; s == LITRYN_OK && same && p < d->exact_pages; ++p)
    {
        s = litryn_text_display_page_exact(d, p) ? page_equal(part, p, whole, p, ranks, &same) : s;
    }
    *equal = s == LITRYN_OK && same;
    if (ranks)
    {
        litryn_deallocate(allocator, ranks, n * sizeof(size_t), _Alignof(size_t));
    }
    if (line_at)
    {
        litryn_deallocate(allocator, line_at, n * sizeof(size_t), _Alignof(size_t));
    }
    return s;
}

static bool mappings_equal(const litryn_line_compose_mapping *m,
                           const litryn_line_compose_mapping *n)
{
    return m->line == n->line && m->display_start == n->display_start &&
           m->display_length == n->display_length && m->origin == n->origin &&
           m->logical_start == n->logical_start && m->logical_length == n->logical_length &&
           m->affinity == n->affinity;
}

litryn_result litryn_text_display_equal(const litryn_text_display *ra,
                                        const litryn_text_display *rb, bool *equal)
{
    REQUIRE(ra && rb && equal);
    const litryn_text_display_view *a = &ra->view;
    const litryn_text_display_view *b = &rb->view;
    *equal = false;
    if (a->page_count != b->page_count || a->line_count != b->line_count ||
        a->cluster_count != b->cluster_count || a->draw_count != b->draw_count ||
        a->draw_style_count != b->draw_style_count || a->rule_count != b->rule_count ||
        a->mapping_count != b->mapping_count || a->display_length != b->display_length ||
        a->framed != b->framed || a->overset != b->overset ||
        a->inline_measure != b->inline_measure || a->resource_namespace != b->resource_namespace ||
        a->exact_pages != b->exact_pages || !texts_equal(a, 0, b, 0, a->display_length))
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < a->mapping_count; ++i)
    {
        const litryn_line_compose_mapping x = litryn_text_display_mapping(a, i);
        const litryn_line_compose_mapping y = litryn_text_display_mapping(b, i);
        if (!mappings_equal(&x, &y))
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = 0; i < a->draw_style_count; ++i)
    {
        const litryn_text_draw_style sa = litryn_text_display_style_at(a, i);
        const litryn_text_draw_style sb = litryn_text_display_style_at(b, i);
        if (!draw_style_equal(&sa, a, &sb, b))
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = 0; i < a->exact_draws; ++i)
    {
        if (litryn_text_display_draw_at(a, i).style != litryn_text_display_draw_at(b, i).style)
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = 0; i < a->rule_count; ++i)
    {
        const litryn_text_rule *x = &a->rule_store[i];
        const litryn_text_rule *y = &b->rule_store[i];
        if (x->page != y->page || x->line != y->line || x->face.value != y->face.value ||
            x->inline_start != y->inline_start || x->inline_end != y->inline_end ||
            x->baseline != y->baseline || x->materialized_size != y->materialized_size ||
            x->units_per_em != y->units_per_em || x->kind != y->kind || x->color != y->color ||
            !litryn_ink_equal(&x->ink, &y->ink) || x->line_set != y->line_set ||
            x->line_width != y->line_width || x->line_offset != y->line_offset ||
            !litryn_text_rule_turn_equal(x, y) || !index_same(x->gradient, a, y->gradient, b))
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = 0; a->framed && i < a->line_count; ++i)
    {
        if (litryn_text_display_source_line(a, i) != litryn_text_display_source_line(b, i))
        {
            return LITRYN_OK;
        }
    }
    /* With equal counts, each page at its own index has equal bases, so equal relative records are
     * equal records. */
    for (size_t p = 0; p < a->page_count; ++p)
    {
        if (a->page_store[p].first_line != b->page_store[p].first_line ||
            a->page_store[p].first_cluster != b->page_store[p].first_cluster ||
            a->page_store[p].first_glyph != b->page_store[p].first_glyph)
        {
            return LITRYN_OK;
        }
        if (litryn_text_display_page_exact(a, p) != litryn_text_display_page_exact(b, p))
        {
            return LITRYN_OK;
        }
        bool same = !litryn_text_display_page_exact(a, p);
        TRY(same ? LITRYN_OK : litryn_text_display_pages_equal(ra, p, rb, p, &same));
        if (!same)
        {
            return LITRYN_OK;
        }
    }
    *equal = true;
    return LITRYN_OK;
}
