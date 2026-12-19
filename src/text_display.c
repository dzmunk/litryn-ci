#include "hash_slot.h"
#include "text_display_internal.h"
#include "turn_map.h"
#include <string.h>

struct litryn_text_display
{
    litryn_allocator allocator;
    litryn_font_resources *resources;
    litryn_text_display_view view;
    litryn_stop_table stops; /* The lists its gradients' stops are held in (view.stops). */
    const litryn_text_itemization *input; /* Live frame-construction association. */
    size_t signature_bytes, line_signature_bytes;
    /* Built whole during capture, then kept as page chunks (pack). */
    litryn_text_display_cluster *clusters;
    litryn_text_draw *draws;
    /* While capturing, the clusters and draws of the pages not shared whole: cluster_base and
     * draw_base are the first held, cluster_window and draw_window how many. */
    size_t cluster_base, cluster_window, draw_base, draw_window;
    litryn_text_draw_style *styles;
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
    /* While capturing: the previous display's view, whose styles' gradients chunk_equal reads. */
    const litryn_text_display_view *previous;
    /* While capturing, the moved lines carried rather than built (line_carried): per line, the
     * previous display's line it moved from, or SIZE_MAX; and the difference of its draws' style
     * numbers from that line's. A carried line's records are built only where a pass must read
     * them (materialize), and always under verify, which then checks what carrying gave. */
    size_t *carried, *carried_style;
    size_t carried_count;
    litryn_line_compose_patch carry; /* The patch from the previous display's composition. */
    bool verify;
    size_t note_paragraph; /* The request's. */
    const litryn_glyph_geometry_view *geometry;
    const litryn_line_compose_view *compose;
    litryn_text_display_page_lines *lines; /* view.page_lines */
    size_t *line_blocks, line_block_count; /* view.line_blocks */
    size_t *ranked;                        /* view.ranked_orders, exact_lines of them */
    /* The composition the display holds, and its view (view.composition); NULL where the display
     * holds a copy of its mappings and text instead, the view's arrays. */
    litryn_line_compose_result *composed;
    litryn_line_compose_view composed_view;
    const litryn_text_source_index *source_index; /* view.source_index, held */
    litryn_line_compose_mapping *own_mappings;
    unsigned char *own_text;
};

size_t litryn_text_display_find_page(const litryn_text_display_view *d, size_t li)
{
    size_t lo = 0;
    if (d->line_blocks)
    {
        lo = d->line_blocks[li / LITRYN_TEXT_DISPLAY_LINE_BLOCK];
        while (lo + 1 < d->page_count && d->page_store[lo + 1].first_line <= li)
        {
            ++lo;
        }
    }
    else
    {
        size_t hi = d->page_count;
        while (hi - lo > 1)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (d->page_store[mid].first_line <= li)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
    }
    while (lo && li - d->page_store[lo].first_line >= d->page_store[lo].line_count)
    {
        --lo;
    }
    return lo;
}

/* Whether page p's runs hold composition line k of `flow`, and on which of its lines. */
static bool run_holds(const litryn_text_display_view *d, size_t p, unsigned flow, size_t k,
                      size_t *line)
{
    const litryn_text_display_page_lines *e = &d->page_lines[p];
    for (size_t i = 0; e->chunk && i < e->chunk->flow_count; ++i)
    {
        const litryn_page_flow_view *v = &e->chunk->flows[i];
        const size_t first = e->composition_line + v->first;
        if (v->flow == flow && k >= first && k - first < v->count)
        {
            *line = e->first_line + v->line + (k - first);
            return true;
        }
    }
    return false;
}

bool litryn_text_display_composition_page(const litryn_text_display_view *d, unsigned flow,
                                          size_t k, size_t *page, size_t *line, size_t *visited)
{
    if (flow >= LITRYN_PAGE_FLOWS || !d->page_count || !d->page_lines)
    {
        return false;
    }
    size_t read = 0;
    bool found = false;
    if (d->flows_unordered)
    {
        for (size_t p = 0; p < d->page_count && !found; ++p)
        {
            ++read;
            found = run_holds(d, p, flow, k, line);
            *page = p;
        }
    }
    else
    {
        /* The last page whose flow stands at or before k at its start. */
        size_t lo = 0, hi = d->page_count;
        while (hi - lo > 1)
        {
            const size_t mid = lo + (hi - lo) / 2;
            ++read;
            if (d->page_lines[mid].flow_at[flow] <= k)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
        ++read;
        *page = lo;
        found = run_holds(d, lo, flow, k, line);
    }
    if (visited)
    {
        *visited += read;
    }
    return found;
}

void litryn_text_display_reader_seek(litryn_text_display_reader *r, size_t li)
{
    const litryn_text_display_view *d = r->view;
    size_t p = r->entry ? r->page + 1 : d->page_count;
    if (p >= d->page_count || li - d->page_store[p].first_line >= d->page_store[p].line_count)
    {
        p = litryn_text_display_line_page(d, li);
    }
    r->page = p;
    r->entry = &d->page_lines[p];
    r->first = d->page_store[p].first_line;
    r->count = d->page_store[p].line_count;
}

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
    if (!r->chunk || r->piece_count || !k || r->chunk->proved != k || e->pending ||
        r->line != e->first_line || r->first_cluster != e->cluster || r->first_draw != e->glyph)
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
/* Draws given as records, or packed in chunk `source`. */
static bool uses_add(const litryn_text_draw *draws, const litryn_text_display_chunk *source,
                     const litryn_text_display_packed_draw *packed, size_t count, litryn_u64 *table,
                     size_t slots, litryn_u64 *uses, size_t *use_count)
{
    if (!draws && (!source || !packed))
    {
        return !count;
    }
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_text_draw d =
            draws ? draws[k] : litryn_text_display_unpack_draw(source, &packed[k]);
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
    const bool listed = uses_add(draws, NULL, NULL, count, table, slots, uses, use_count);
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
    align = _Alignof(litryn_page_flow_view) > align ? _Alignof(litryn_page_flow_view) : align;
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

static void carried_release(litryn_text_display *r)
{
    litryn_deallocate(r->allocator, r->carried, r->carried_count * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(r->allocator, r->carried_style, r->carried_count * sizeof(size_t),
                      _Alignof(size_t));
    r->carried = r->carried_style = NULL;
    r->carried_count = 0;
}

/* Whether line li is carried and its records not built (under verify they are). */
static bool unbuilt(const litryn_text_display *r, size_t li)
{
    return r->carried && !r->verify && r->carried[li] != SIZE_MAX;
}

/* Whether a line of page p is carried. */
static bool page_carries(const litryn_text_display *r, size_t p)
{
    const litryn_glyph_geometry_page *page = &r->view.page_store[p];
    for (size_t li = page->first_line; r->carried && li < page->first_line + page->line_count; ++li)
    {
        if (r->carried[li] != SIZE_MAX)
        {
            return true;
        }
    }
    return false;
}

/* Whether a line of page p is carried with its records unbuilt. */
static bool page_unbuilt(const litryn_text_display *r, size_t p)
{
    const litryn_glyph_geometry_page *page = &r->view.page_store[p];
    for (size_t li = page->first_line; r->carried && li < page->first_line + page->line_count; ++li)
    {
        if (unbuilt(r, li))
        {
            return true;
        }
    }
    return false;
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
    REQUIRE(l->page == p && l->composition_line < c->line_count && l->block_start <= l->baseline &&
            l->baseline <= l->block_end && l->first_cluster == cluster &&
            range(cluster, l->cluster_count, g->cluster_count) && l->first_glyph == glyph &&
            range(glyph, l->glyph_count, g->glyph_count));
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
    for (size_t j = 0; j < cl->mapping_count; ++j)
    {
        const litryn_line_compose_mapping m =
            litryn_line_compose_mapping_at(c, cl->first_mapping + j);
        REQUIRE(m.line == l->composition_line &&
                range(m.display_start, m.display_length, c->display_length));
    }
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
            (!g->cluster_count || g->clusters || g->line_clusters) &&
            (!g->glyph_count || g->glyphs || g->line_glyphs) &&
            (c->piece_count ||
             ((!c->run_count || c->runs) && (!c->cluster_count || c->cluster_array) &&
              (!c->glyph_count || c->glyph_array) && (!c->mapping_count || c->mappings) &&
              (!c->display_length || c->display_utf8))));
    litryn_line_compose_glyph_reader glyph_reader = litryn_line_compose_read_glyphs(c);
    litryn_line_compose_reader cluster_reader = litryn_line_compose_read(c);
    size_t line = 0;
    size_t cluster = 0;
    size_t glyph = 0;
    /* Consecutive clusters share a run: its face and size are read once per run. */
    size_t checked_run = SIZE_MAX;
    litryn_font_resource resource = {0};
    litryn_layout_unit size = 0;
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
            const litryn_glyph_geometry_line *l = &g->lines[line];
            TRY(check_line(q->inline_measure, g, c, p, l, cluster, glyph));
            const litryn_line_compose_line cl_at =
                litryn_line_compose_line_at(c, l->composition_line);
            const litryn_line_compose_line *cl = &cl_at;
            if (g->reused_lines && g->reused_lines[line] != SIZE_MAX)
            {
                cluster += l->cluster_count;
                glyph += l->glyph_count;
                continue;
            }
            for (size_t ce = cluster + l->cluster_count; cluster < ce; ++cluster)
            {
                const litryn_glyph_geometry_cluster *k =
                    &g->clusters[litryn_glyph_geometry_cluster_index(g, line, cluster)];
                REQUIRE(k->page == p && k->line == line && k->source_cluster < c->cluster_count &&
                        k->first_glyph == glyph && range(glyph, k->glyph_count, g->glyph_count));
                REQUIRE(k->visual_ordinal == cluster - l->first_cluster &&
                        litryn_line_compose_visual_at(
                            c, cl->first_visual_cluster + k->visual_ordinal) == k->source_cluster);
                const litryn_line_compose_cluster ck =
                    litryn_line_compose_read_cluster(&cluster_reader, k->source_cluster);
                REQUIRE(ck.run < c->run_count &&
                        range(ck.first_mapping, ck.mapping_count, c->mapping_count) &&
                        ck.first_mapping >= cl->first_mapping &&
                        range(ck.first_mapping - cl->first_mapping, ck.mapping_count,
                              cl->mapping_count));
                const litryn_line_compose_run_ref r_ref = litryn_line_compose_run_at(c, ck.run);
                const litryn_line_compose_run *r = r_ref.record;
                REQUIRE(r_ref.line == l->composition_line && r->units_per_em);
                if (ck.run != checked_run)
                {
                    TRY(litryn_font_resources_get(q->resources, q->resource_namespace,
                                                  r->face.value, &resource));
                    REQUIRE(resource.units_per_em == r->units_per_em);
                    TRY(litryn_layout_from_length(r->key.size, &size));
                    checked_run = ck.run;
                }
                for (size_t ge = glyph + k->glyph_count; glyph < ge; ++glyph)
                {
                    const litryn_glyph_geometry_glyph *v =
                        &g->glyphs[litryn_glyph_geometry_glyph_index(g, line, glyph)];
                    REQUIRE(
                        v->page == p && v->line == line && v->cluster == cluster &&
                        v->source_cluster == k->source_cluster &&
                        v->source_glyph < c->glyph_count && v->source_glyph >= ck.first_glyph &&
                        v->source_glyph - ck.first_glyph < ck.glyph_count &&
                        v->face.value == r->face.value && v->glyph < resource.glyph_count &&
                        v->glyph ==
                            litryn_line_compose_read_glyph(&glyph_reader, v->source_glyph).glyph &&
                        v->horizontal_scale_numerator && v->horizontal_scale_denominator &&
                        gcd(v->horizontal_scale_numerator, v->horizontal_scale_denominator) == 1);
                }
            }
            REQUIRE(glyph == l->first_glyph + l->glyph_count);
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
    const litryn_u64 al = a & 0xFFFFFFFFu, ah = a >> 32, bl = b & 0xFFFFFFFFu, bh = b >> 32;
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
    int64_t ac, cd, bc, dd;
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

static void pack_release(litryn_text_display *r);

void litryn_text_display_destroy(litryn_text_display *r)
{
    if (!r)
    {
        return;
    }
    pack_release(r);
#define FREE(f, n, T) \
    litryn_deallocate(r->allocator, (void *)r->view.f, r->view.n * sizeof(T), _Alignof(T))
    litryn_deallocate(r->allocator, r->uses, r->use_room * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    litryn_deallocate(r->allocator, r->use_table, r->use_slots * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    carried_release(r);
    FREE(page_store, page_count, litryn_glyph_geometry_page);
    FREE(page_boxes, page_count, litryn_page_box);
    for (size_t i = 0; r->lines && i < r->view.page_count; ++i)
    {
        line_chunk_release(r->lines[i].chunk);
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
    litryn_text_source_index_drop(r->source_index);
    litryn_deallocate(r->allocator, r->own_mappings,
                      r->own_mappings ? r->view.mapping_count * sizeof(litryn_line_compose_mapping)
                                      : 0,
                      _Alignof(litryn_line_compose_mapping));
    litryn_deallocate(r->allocator, r->own_text, r->own_text ? r->view.display_length : 0, 1);
    if (r->view.pending)
    {
        FREE(pending, page_count, bool);
    }
    litryn_deallocate(r->allocator, r->clusters,
                      r->cluster_window * sizeof(litryn_text_display_cluster),
                      _Alignof(litryn_text_display_cluster));
    litryn_deallocate(r->allocator, r->draws, r->draw_window * sizeof(litryn_text_draw),
                      _Alignof(litryn_text_draw));
    litryn_deallocate(r->allocator, r->styles,
                      r->view.draw_style_count * sizeof(litryn_text_draw_style),
                      _Alignof(litryn_text_draw_style));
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
    litryn_deallocate(r->allocator, (void *)r->view.signatures, r->signature_bytes, 1);
    if (r->view.signature_ends)
    {
        FREE(signature_ends, page_count, size_t);
    }
    if (r->view.matches)
    {
        FREE(matches, page_count, size_t);
    }
    if (r->view.line_matches)
    {
        FREE(line_matches, line_count, size_t);
    }
    if (r->view.line_least)
    {
        FREE(line_least, exact_lines, litryn_text_display_line_least);
    }
    litryn_deallocate(r->allocator, (void *)r->view.line_signatures, r->line_signature_bytes, 1);
    if (r->view.line_signature_ends)
    {
        FREE(line_signature_ends, line_count, size_t);
    }
    if (r->view.flat_source_lines)
    {
        FREE(flat_source_lines, line_count, size_t);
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

/* Whether a placed line is set in a lane (litryn_publishing_flow_split), not its column. */
static bool flow_lanes(const litryn_publishing_flow_view *flow)
{
    for (size_t i = 0; i < flow->placed_lines; ++i)
    {
        const litryn_publishing_flow_line *line = &flow->lines[i];
        const litryn_publishing_column_box *box = &flow->columns[line->column].box;
        if (line->left != box->left || line->right != box->right || line->top != box->top ||
            line->bottom != box->bottom)
        {
            return true;
        }
    }
    return false;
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

/* Pages taken from a previous display (reused) already hold their clusters and draws in place. */
/* Clusters [first_cluster, + clusters) and draws [first_draw, + draws) of page p placed on its
 * paper. */
static litryn_result paper_records(litryn_text_display *r, size_t p, const litryn_page_box *box,
                                   size_t first_cluster, size_t clusters, size_t first_draw,
                                   size_t draws)
{
    for (size_t i = first_cluster; i < first_cluster + clusters; ++i)
    {
        litryn_glyph_geometry_cluster *c = &r->clusters[i - r->cluster_base].geometry;
        REQUIRE(c->page == p);
        TRY(translate(&c->inline_start, box->body_left));
        TRY(translate(&c->inline_end, box->body_left));
    }
    for (size_t i = first_draw; i < first_draw + draws; ++i)
    {
        litryn_glyph_geometry_glyph *g = &r->draws[i - r->draw_base].geometry;
        REQUIRE(g->page == p);
        TRY(translate(&g->inline_origin, box->body_left));
        TRY(translate(&g->block_origin, box->body_top));
    }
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

/* Each page's clusters and draws placed on its paper. By page: a page taken whole is not in the
 * arrays at all (it is shared, or was copied in place already translated), nor is a pending one.
 */
static litryn_result paper_pages(litryn_text_display *r, const size_t *reused)
{
    for (size_t p = 0; p < r->view.exact_pages; ++p)
    {
        if ((reused && reused[p] != SIZE_MAX) || !litryn_text_display_page_exact(&r->view, p))
        {
            continue;
        }
        const litryn_glyph_geometry_page *page = &r->view.page_store[p];
        const litryn_page_box *box = &r->view.page_boxes[p];
        if (page_unbuilt(r, p))
        {
            /* Line by line, past the carried ones: they are placed where they are carried to. */
            for (size_t li = page->first_line; li < page->first_line + page->line_count; ++li)
            {
                const litryn_glyph_geometry_line l = litryn_text_display_line_at(&r->view, li);
                if (!unbuilt(r, li))
                {
                    TRY(paper_records(r, p, box, l.first_cluster, l.cluster_count, l.first_glyph,
                                      l.glyph_count));
                }
            }
            continue;
        }
        TRY(paper_records(r, p, box, page->first_cluster, page->cluster_count, page->first_glyph,
                          page->glyph_count));
    }
    return LITRYN_OK;
}

/* A line chunk for `count` lines in `runs` flow runs, with their columns with lanes, in one
 * allocation, referenced once; framed, their boxes in a page box chunk of their own, which others
 * hold. */
static litryn_result line_chunk_make(litryn_allocator a, size_t count, size_t runs, bool framed,
                                     bool lanes, litryn_text_display_line_chunk **out)
{
    const size_t align = line_chunk_align();
    const size_t line_at = (sizeof(litryn_text_display_line_chunk) + align - 1) / align * align;
    REQUIRE(sizeof(litryn_glyph_geometry_line) % _Alignof(litryn_page_flow_view) == 0 &&
            sizeof(litryn_page_flow_view) % _Alignof(litryn_line_box) == 0 && runs <= count &&
            count <= (SIZE_MAX - line_at) /
                         (sizeof(litryn_glyph_geometry_line) + sizeof(litryn_page_flow_view) +
                          2 * sizeof(litryn_line_box)));
    const size_t flows_at = line_at + count * sizeof(litryn_glyph_geometry_line);
    const size_t columns_at = flows_at + runs * sizeof(litryn_page_flow_view);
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
        .box_chunk = box_chunk,
        .flows = runs ? (const litryn_page_flow_view *)(void *)(base + flows_at) : NULL,
        .flow_count = runs};
    *out = k;
    return LITRYN_OK;
}

/* Widens a chunk's paragraph range by a line's paragraph less its first line's (modular). */
static void paragraph_range(litryn_text_display_line_chunk *k, size_t relative)
{
    if (relative <= SIZE_MAX / 2)
    {
        k->paragraph_above = relative > k->paragraph_above ? relative : k->paragraph_above;
    }
    else
    {
        const size_t below = (size_t)0 - relative;
        k->paragraph_below = below > k->paragraph_below ? below : k->paragraph_below;
    }
}

static bool line_box_same(litryn_line_box a, litryn_line_box b)
{
    return litryn_line_box_equal(a, b);
}

/* Whether two line chunks hold equal lines and boxes. */
static bool line_chunks_equal(const litryn_text_display_line_chunk *a,
                              const litryn_text_display_line_chunk *b, bool counted)
{
    if (a->count != b->count || !a->boxes != !b->boxes || !a->columns != !b->columns ||
        a->flow_count != b->flow_count)
    {
        return false;
    }
    for (size_t i = 0; i < a->flow_count; ++i)
    {
        const litryn_page_flow_view *x = &a->flows[i], *y = &b->flows[i];
        if (x->first != y->first || x->count != y->count || x->line != y->line ||
            x->logical_start != y->logical_start || x->logical_length != y->logical_length ||
            x->flow != y->flow)
        {
            return false;
        }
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

/* The flow a line sets (src/page_view.h): its notes' bodies from the request's note paragraph. */
static unsigned line_flow(const litryn_text_display *r, const litryn_glyph_geometry_line *l)
{
    return r->note_paragraph && l->paragraph >= r->note_paragraph ? LITRYN_PAGE_FLOW_NOTES
                                                                  : LITRYN_PAGE_FLOW_TEXT;
}

/* Whether line b continues line a's flow run: the same flow, the next composition line. */
static bool same_run(const litryn_text_display *r, const litryn_glyph_geometry_line *a,
                     const litryn_glyph_geometry_line *b)
{
    return line_flow(r, a) == line_flow(r, b) && b->composition_line == a->composition_line + 1;
}

/* A page's runs in flow order, then composition order: a few, sorted in place. */
static void sort_runs(litryn_page_flow_view *v, size_t n)
{
    for (size_t i = 1; i < n; ++i)
    {
        const litryn_page_flow_view x = v[i];
        size_t j = i;
        while (j &&
               (v[j - 1].flow > x.flow || (v[j - 1].flow == x.flow && v[j - 1].first > x.first)))
        {
            v[j] = v[j - 1];
            --j;
        }
        v[j] = x;
    }
}

/* Page p's lines from geometry, each placed on its paper (translated onto its page, or a frame's
 * line, with its box), every number relative to the page's (litryn_text_display_page_lines). */
static litryn_result build_lines(const litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                 const litryn_publishing_flow_view *flow, size_t p, bool lanes,
                                 litryn_text_display_line_chunk **out)
{
    const litryn_glyph_geometry_page *page = &g->pages[p];
    const litryn_page_box *box = &r->view.page_boxes[p];
    size_t runs = 0;
    for (size_t i = 0; i < page->line_count; ++i)
    {
        runs += !i ||
                !same_run(r, &g->lines[page->first_line + i - 1], &g->lines[page->first_line + i]);
    }
    litryn_text_display_line_chunk *k = NULL;
    TRY(line_chunk_make(litryn_allocator_is_valid(r->records) ? r->records : r->allocator,
                        page->line_count, runs, flow != NULL, lanes, &k));
    litryn_page_flow_view *views = (litryn_page_flow_view *)k->flows;
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)k->lines;
    litryn_line_box *boxes = (litryn_line_box *)k->boxes;
    litryn_line_box *columns = (litryn_line_box *)k->columns;
    const litryn_glyph_geometry_line *base = &g->lines[page->first_line];
    k->counted = litryn_glyph_geometry_built(g, p);
    k->in_order = true;
    litryn_result s = LITRYN_OK;
    size_t cluster = page->first_cluster;
    size_t glyph = page->first_glyph;
    for (size_t i = 0; s == LITRYN_OK && i < page->line_count; ++i)
    {
        litryn_glyph_geometry_line l = g->lines[page->first_line + i];
        s = check_line(r->view.inline_measure, g, r->compose, p, &l, cluster, glyph);
        if (s != LITRYN_OK)
        {
            break;
        }
        cluster += l.cluster_count;
        glyph += l.glyph_count;
        if (flow)
        {
            s = litryn_text_display_frame_line_box(flow, &l, &boxes[i],
                                                   columns ? &columns[i] : NULL);
            if (s == LITRYN_OK && l.turned)
            {
                path_line_column(&boxes[i], columns ? &columns[i] : NULL);
            }
            boxes[i].page = 0;
            boxes[i].order -= base->input_line;
            if (columns)
            {
                columns[i].page = 0;
                columns[i].order -= base->input_line;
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
        l.input_line -= base->input_line;
        l.composition_line -= base->composition_line;
        l.page = 0;
        l.paragraph -= base->paragraph;
        l.logical_start -= base->logical_start;
        l.first_cluster -= page->first_cluster;
        l.first_glyph -= page->first_glyph;
        k->in_order &=
            l.composition_line == i && l.input_line == i && (!flow || boxes[i].order == i);
        paragraph_range(k, l.paragraph);
        if (!i ||
            !same_run(r, &g->lines[page->first_line + i - 1], &g->lines[page->first_line + i]))
        {
            *views++ =
                (litryn_page_flow_view){.first = l.composition_line,
                                        .line = i,
                                        .logical_start = l.logical_start,
                                        .flow = line_flow(r, &g->lines[page->first_line + i])};
        }
        views[-1].count += 1;
        views[-1].logical_length = l.logical_start + l.logical_length - views[-1].logical_start;
        lines[i] = l;
    }
    if (s == LITRYN_OK)
    {
        sort_runs((litryn_page_flow_view *)k->flows, k->flow_count);
    }
    if (s != LITRYN_OK)
    {
        line_chunk_release(k);
        return s;
    }
    *out = k;
    return LITRYN_OK;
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
    if (!signer || !signer->lines_from || !o || !o->page_lines || p >= signer->pages ||
        !litryn_allocator_is_valid(r->records))
    {
        return NULL;
    }
    const size_t q = signer->lines_from[p];
    if (q >= o->page_count || !o->page_lines[q].chunk)
    {
        return NULL;
    }
    const litryn_text_display_line_chunk *k = o->page_lines[q].chunk;
    const litryn_allocator *made = &k->allocator;
    const litryn_page_box *now = &r->view.page_boxes[p];
    const litryn_page_box *was = &o->page_boxes[q];
    if (k->count != g->pages[p].line_count || (!k->counted && litryn_glyph_geometry_built(g, p)) ||
        !k->boxes != !r->view.framed || !k->columns != !lanes || made->user != r->records.user ||
        made->allocate != r->records.allocate || made->deallocate != r->records.deallocate ||
        (!r->view.framed && (now->body_left != was->body_left || now->body_top != was->body_top)))
    {
        return NULL;
    }
    return k;
}

/* Each page's lines: the previous display's chunk where lines_from names it (under verify only
 * when built equal), else built. Then, framed, which display line each composition line is placed
 * on, where that is not the same line. */
static litryn_result place_lines(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                 const litryn_publishing_flow_view *flow, bool lanes,
                                 const litryn_text_display_signer *signer,
                                 const litryn_text_display_view *o)
{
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
    bool in_order = true;
    size_t at[LITRYN_PAGE_FLOWS] = {0}; /* Where each flow stands. */
    for (size_t p = 0; p < g->page_count; ++p)
    {
        const litryn_glyph_geometry_page *page = &g->pages[p];
        litryn_text_display_page_lines *e = &r->lines[p];
        ++r->view.counted.walked;
        *e = (litryn_text_display_page_lines){.first_line = page->first_line,
                                              .cluster = page->first_cluster,
                                              .glyph = page->first_glyph,
                                              .pending = !litryn_glyph_geometry_built(g, p)};
        memcpy(e->flow_at, at, sizeof(at));
        if (!page->line_count)
        {
            continue;
        }
        const litryn_glyph_geometry_line *base = &g->lines[page->first_line];
        e->input_line = base->input_line;
        e->composition_line = base->composition_line;
        e->paragraph = base->paragraph;
        e->logical = base->logical_start;
        e->order = base->input_line;
        const litryn_text_display_line_chunk *was = lines_from(r, g, signer, o, p, lanes);
        if (was && !r->verify)
        {
            ++((litryn_text_display_line_chunk *)(void *)was)->references;
            e->chunk = was;
        }
        else
        {
            litryn_text_display_line_chunk *k = NULL;
            TRY(build_lines(r, g, flow, p, lanes, &k));
            r->view.counted.made += page->line_count;
            e->chunk = k;
            REQUIRE(!was || line_chunks_equal(k, was, k->counted));
        }
        in_order &= e->chunk->in_order && e->composition_line == e->first_line &&
                    e->input_line == e->first_line;
        for (size_t i = 0; i < e->chunk->flow_count; ++i)
        {
            const litryn_page_flow_view *v = &e->chunk->flows[i];
            const size_t first = e->composition_line + v->first;
            r->view.flows_unordered |= first < e->flow_at[v->flow];
            at[v->flow] = first + v->count > at[v->flow] ? first + v->count : at[v->flow];
        }
    }
    if (!flow || in_order)
    {
        return LITRYN_OK;
    }
    const size_t lines = r->view.line_count;
    REQUIRE(lines <= SIZE_MAX / sizeof(size_t));
    size_t *order = NULL;
    TRY(litryn_allocate(r->allocator, lines * sizeof(size_t), _Alignof(size_t), (void **)&order));
    r->view.flat_source_lines = order;
    for (size_t i = 0; i < lines; ++i)
    {
        order[i] = SIZE_MAX;
    }
    for (size_t i = 0; i < lines; ++i)
    {
        const size_t source_line = litryn_text_display_line_composition_line(&r->view, i);
        REQUIRE(source_line < lines && order[source_line] == SIZE_MAX);
        order[source_line] = i;
    }
    return LITRYN_OK;
}

/* Under verify: each line is found again by its flow and composition line
 * (litryn_text_display_composition_page), on its own page. */
static litryn_result lines_found_by_composition(const litryn_text_display *r)
{
    const litryn_text_display_view *d = &r->view;
    for (size_t li = 0; li < d->line_count; ++li)
    {
        const size_t paragraph = litryn_text_display_line_paragraph(d, li);
        const unsigned flow = r->note_paragraph && paragraph >= r->note_paragraph
                                  ? LITRYN_PAGE_FLOW_NOTES
                                  : LITRYN_PAGE_FLOW_TEXT;
        size_t page = 0, line = 0;
        REQUIRE(
            litryn_text_display_composition_page(
                d, flow, litryn_text_display_line_composition_line(d, li), &page, &line, NULL) &&
            page == litryn_text_display_line_page(d, li) && line == li);
    }
    return LITRYN_OK;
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
    /* Where each line's order is its number, the exact lines' ranks are their numbers less the
     * pending lines before them, and a pending line's is past every exact one's by the exact lines
     * after it: one difference for each page. */
    bool numbered = true;
    size_t exact = 0;
    size_t p = 0;
    for (; p < r->view.page_count && r->view.page_store[p].first_line < bound; ++p)
    {
        const litryn_text_display_page_lines *e = &r->lines[p];
        numbered &= !e->chunk || (e->chunk->in_order && e->input_line == e->first_line);
        exact += litryn_text_display_page_exact(&r->view, p) ? r->view.page_store[p].line_count : 0;
    }
    if (numbered)
    {
        REQUIRE(exact <= bound);
        size_t before = 0; /* Exact lines before the page. */
        for (size_t i = 0; i < p; ++i)
        {
            litryn_text_display_page_lines *e = &r->lines[i];
            const bool held = litryn_text_display_page_exact(&r->view, i);
            const size_t first = r->view.page_store[i].first_line;
            e->order = held ? before : exact + (first - before);
            before += held ? r->view.page_store[i].line_count : 0;
        }
        return LITRYN_OK;
    }
    exact = 0;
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
    for (size_t order = 0, next = 0, later = exact; order < lines; ++order)
    {
        const size_t held = rank[order];
        rank[order] = held == 2 ? later : next;
        next += held == 1;
        later += held == 2;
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
    page_box_cache trims = {0};
    for (size_t i = 0; i < model->page_count; ++i)
    {
        TRY(litryn_text_display_frame_box(model, i, &r->view.page_store[i], &trims,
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
    const size_t n = g->lines[bent->line].cluster_count;
    REQUIRE(n);
    /* Left to right: a right-to-left line's clusters stand in descending order. */
    const litryn_glyph_geometry_cluster *head = &bent->clusters[0].geometry,
                                        *tail = &bent->clusters[n - 1].geometry;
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
        const litryn_layout_unit low = k->inline_start < k->inline_end ? k->inline_start
                                                                       : k->inline_end,
                                 high = k->inline_start < k->inline_end ? k->inline_end
                                                                        : k->inline_start;
        const litryn_layout_unit from = low > piece->inline_start ? low : piece->inline_start,
                                 to = high < piece->inline_end ? high : piece->inline_end;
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
            const litryn_glyph_turn *t =
                &g->turns[litryn_glyph_geometry_glyph_index(g, bent->line, k->first_glyph)];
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
    litryn_layout_unit left, right, bottom, top;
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
    const litryn_glyph_geometry_line *l = &g->lines[line];
    REQUIRE(g->turns && l->glyph_count && l->first_glyph < g->glyph_count &&
            (!g->reused_lines || g->reused_lines[line] == SIZE_MAX));
    const litryn_glyph_turn *t =
        &g->turns[litryn_glyph_geometry_glyph_index(g, line, l->first_glyph)];
    const int64_t one = INT64_C(1) << 32;
    const int64_t a = t->axes[0], b = t->axes[1];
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
    const litryn_glyph_geometry_line *l = &g->lines[line];
    if (!l->turned || !g->turns || (g->reused_lines && g->reused_lines[line] != SIZE_MAX) ||
        !l->glyph_count || l->first_glyph > g->glyph_count ||
        l->glyph_count > g->glyph_count - l->first_glyph)
    {
        return false;
    }
    const litryn_glyph_turn *a =
        &g->turns[litryn_glyph_geometry_glyph_index(g, line, l->first_glyph)];
    const int64_t one = INT64_C(1) << 32, x = a->axes[0], y = a->axes[1];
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
        const litryn_glyph_turn *t = &g->turns[litryn_glyph_geometry_glyph_index(g, line, k)];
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

static litryn_result materialize(litryn_text_display *r, size_t li);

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
    for (size_t i = 0; i < c->run_count; ++i)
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
    /* Rules are read from every built line's clusters: a carried line's are built. */
    for (size_t i = 0; r->carried && i < r->view.exact_lines; ++i)
    {
        if (litryn_text_display_line_exact(&r->view, i))
        {
            TRY(materialize(r, i));
        }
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
            const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(&r->view, i);
            const litryn_glyph_geometry_line *line = &line_value;
            REQUIRE(range(line->first_cluster, line->cluster_count, r->view.cluster_count));
            if (!litryn_text_display_line_exact(&r->view, i))
            {
                continue;
            }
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
            const bent_line bent_at = {.geometry = geometry,
                                       .line = i,
                                       .clusters =
                                           r->clusters + (line->first_cluster - r->cluster_base)};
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
                        const litryn_text_display_cluster *dc =
                            &r->clusters[line->first_cluster + j - r->cluster_base];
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
                const litryn_text_display_cluster *dc =
                    &r->clusters[line->first_cluster + j - r->cluster_base];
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

/* Line li's clusters and draws (all but styles) from line pl of the previous display, whose
 * records the signer found equal once translated: moved across and down, every index rebased and
 * the composition's own records read as a built line reads them. */
static litryn_result take_line_by(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                  const litryn_line_compose_view *c,
                                  const litryn_text_display_view *o, size_t li, size_t pl,
                                  litryn_layout_unit across, litryn_layout_unit down)
{
    REQUIRE(pl < o->line_count);
    litryn_line_compose_glyph_reader glyph_reader = litryn_line_compose_read_glyphs(c);
    litryn_line_compose_reader cluster_reader = litryn_line_compose_read(c);
    const litryn_glyph_geometry_line *line = &g->lines[li];
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(o, pl);
    REQUIRE(was.page < o->page_count);
    const litryn_text_display_page_records *from_page = &o->record_store[was.page];
    REQUIRE(line->cluster_count == was.cluster_count && line->glyph_count == was.glyph_count);
    const litryn_line_compose_line cl_at = litryn_line_compose_line_at(c, line->composition_line);
    const litryn_line_compose_line *cl = &cl_at;
    litryn_text_display_cluster *clusters = r->clusters;
    litryn_text_draw *draws = r->draws;
    for (size_t k = 0; k < line->cluster_count; ++k)
    {
        const litryn_text_display_cluster taken = litryn_text_display_page_cluster(
            from_page, was.first_cluster + k - from_page->first_cluster);
        const litryn_glyph_geometry_cluster *x = &taken.geometry;
        REQUIRE(x->line == pl && x->first_glyph >= was.first_glyph &&
                range(x->first_glyph - was.first_glyph, x->glyph_count, line->glyph_count) &&
                x->visual_ordinal < cl->visual_cluster_count);
        const size_t source =
            litryn_line_compose_visual_at(c, cl->first_visual_cluster + x->visual_ordinal);
        REQUIRE(source < c->cluster_count);
        const litryn_line_compose_cluster kc =
            litryn_line_compose_read_cluster(&cluster_reader, source);
        REQUIRE(kc.run < c->run_count && x->glyph_count <= kc.glyph_count);
        litryn_glyph_geometry_cluster geometry = *x;
        TRY(fit(source, &geometry.source_cluster));
        TRY(fit(line->page, &geometry.page));
        TRY(fit(li, &geometry.line));
        TRY(fit(line->first_glyph + (x->first_glyph - was.first_glyph), &geometry.first_glyph));
        TRY(shift(&geometry.inline_start, across));
        TRY(shift(&geometry.inline_end, across));
        clusters[line->first_cluster + k - r->cluster_base] = (litryn_text_display_cluster){
            .geometry = geometry,
            .logical_start = kc.logical_start,
            .logical_length = kc.logical_length,
            .first_mapping = kc.first_mapping,
            .mapping_count = kc.mapping_count,
            .text_start = kc.display_start,
            .text_length = kc.display_length,
            .level = litryn_line_compose_run_at(c, kc.run).record->level,
            .direction = litryn_line_compose_run_at(c, kc.run).record->direction};
        for (size_t j = 0; j < x->glyph_count; ++j)
        {
            litryn_glyph_geometry_glyph glyph =
                litryn_text_display_page_draw(from_page, x->first_glyph + j - from_page->first_draw)
                    .geometry;
            TRY(fit(kc.first_glyph + j, &glyph.source_glyph));
            TRY(fit(source, &glyph.source_cluster));
            TRY(fit(line->page, &glyph.page));
            TRY(fit(li, &glyph.line));
            TRY(fit(line->first_cluster + k, &glyph.cluster));
            TRY(shift(&glyph.inline_origin, across));
            TRY(shift(&glyph.block_origin, down));
            REQUIRE(glyph.source_glyph < c->glyph_count &&
                    glyph.glyph ==
                        litryn_line_compose_read_glyph(&glyph_reader, glyph.source_glyph).glyph &&
                    glyph.face.value == litryn_line_compose_run_at(c, kc.run).record->face.value);
            draws[geometry.first_glyph + j - r->draw_base].geometry = glyph;
        }
    }
    return LITRYN_OK;
}

/* Taken before paper places this display's records: moved by the difference of the two lines'
 * baselines and inline origins, this line's before paper places it, like every record built here.
 */
static litryn_result take_line(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                               const litryn_line_compose_view *c, const litryn_text_display_view *o,
                               size_t li, size_t pl)
{
    REQUIRE(pl < o->line_count);
    ++r->view.counted.copied;
    litryn_layout_unit across;
    litryn_layout_unit down;
    TRY(offset(g->lines[li].inline_origin, litryn_text_display_line_placed(o, pl)->inline_origin,
               &across));
    TRY(offset(g->lines[li].baseline, litryn_text_display_line_placed(o, pl)->baseline, &down));
    return take_line_by(r, g, c, o, li, pl, across, down);
}

static bool same_cluster(const litryn_text_display_cluster *, const litryn_text_display_cluster *);
static bool same_draw(const litryn_text_draw *, const litryn_text_draw *);

/* Whether built line li's records (clusters, draws and their styles) are exactly what taking line
 * pl of the previous display would give it (take_line, and the style pass for a taken line). */
static bool line_as_taken(const litryn_text_display *r, const litryn_glyph_geometry_view *g,
                          const litryn_line_compose_view *c, const litryn_text_display_view *o,
                          size_t li, size_t pl)
{
    litryn_line_compose_reader cluster_reader = litryn_line_compose_read(c);
    const litryn_glyph_geometry_line *line = &g->lines[li];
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
    litryn_layout_unit across;
    litryn_layout_unit down;
    if (offset(line->inline_origin, was.inline_origin, &across) != LITRYN_OK ||
        offset(line->baseline, was.baseline, &down) != LITRYN_OK)
    {
        return false;
    }
    const litryn_line_compose_line cl_at = litryn_line_compose_line_at(c, line->composition_line);
    const litryn_line_compose_line *cl = &cl_at;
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
        if (kc.run >= c->run_count || x->glyph_count > kc.glyph_count)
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
        if (!same_cluster(&expected, &r->clusters[line->first_cluster + k - r->cluster_base]))
        {
            return false;
        }
        for (size_t j = 0; j < x->glyph_count; ++j)
        {
            const litryn_text_draw before = litryn_text_display_page_draw(
                from_page, x->first_glyph + j - from_page->first_draw);
            if (before.style < from_page->first_style ||
                before.style - from_page->first_style >= from_page->style_count)
            {
                return false;
            }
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
            const litryn_text_draw *built = &r->draws[geometry.first_glyph + j - r->draw_base];
            const litryn_text_draw expected_draw = {.geometry = glyph, .style = built->style};
            if (!same_draw(&expected_draw, built) || built->style >= r->view.draw_style_count ||
                !draw_style_equal(&r->styles[built->style], &r->view,
                                  &from_page->styles[before.style - from_page->first_style], o))
            {
                return false;
            }
        }
    }
    return true;
}

/* Built lines whose records equal a previous line's as taking it would give them (a line of a
 * paragraph composed again, whose signature names its new plan), matched to that line as taken
 * ones are (litryn_text_display_view.line_matches), so the captures may pass its records on
 * (PUBLISHING "Proportionate updates"). Tried as the moved-line proof tries them: the
 * line at the same place, at the shift a single edit gives every later line, and at the last
 * matched line's offset. Pages taken or shared whole are left as they are. */
static litryn_result match_built(litryn_text_display *r, const litryn_text_display_signer *signer,
                                 const litryn_glyph_geometry_view *g,
                                 const litryn_line_compose_view *c,
                                 const litryn_text_display_view *o, const size_t *moved,
                                 const size_t *reused, size_t storage_limit)
{
    const long long shift_lines = (long long)g->line_count - (long long)o->line_count;
    long long matched = 0;
    for (size_t li = 0; li < r->view.exact_lines; ++li)
    {
        const size_t page = g->lines[li].page;
        if (moved && moved[li] != SIZE_MAX)
        {
            matched = (long long)moved[li] - (long long)li;
            continue;
        }
        if (page >= g->page_count || r->pages[page].chunk || (reused && reused[page] != SIZE_MAX) ||
            !litryn_text_display_page_exact(&r->view, page) ||
            !litryn_text_display_line_signable(signer, &g->lines[li]))
        {
            continue;
        }
        const size_t tried[3] = {
            li, (long long)li - shift_lines >= 0 ? (size_t)((long long)li - shift_lines) : SIZE_MAX,
            (long long)li + matched >= 0 ? (size_t)((long long)li + matched) : SIZE_MAX};
        size_t found = SIZE_MAX;
        for (size_t k = 0; k < 3 && found == SIZE_MAX; ++k)
        {
            const size_t pl = tried[k];
            if (pl < o->line_count && litryn_text_display_line_exact(o, pl) &&
                (k == 0 || pl != tried[0]) && (k < 2 || pl != tried[1]) &&
                line_as_taken(r, g, c, o, li, pl))
            {
                found = pl;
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
        ++r->view.matched_lines;
        matched = (long long)found - (long long)li;
    }
    return LITRYN_OK;
}

/* Page p's clusters and draws (all but styles) from page q of the previous display, whose records
 * the signer found equal: geometry from there, every index rebased and the composition's own
 * records read as a built page reads them. */
static litryn_result take_page(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                               const litryn_line_compose_view *c, const litryn_text_display_view *o,
                               size_t p, size_t q)
{
    REQUIRE(q < o->page_count);
    litryn_line_compose_glyph_reader glyph_reader = litryn_line_compose_read_glyphs(c);
    litryn_line_compose_reader cluster_reader = litryn_line_compose_read(c);
    const litryn_glyph_geometry_page *page = &g->pages[p];
    const litryn_glyph_geometry_page *was = &o->page_store[q];
    const litryn_text_display_page_records *from_page = &o->record_store[q];
    REQUIRE(page->line_count == was->line_count && page->cluster_count == was->cluster_count &&
            page->glyph_count == was->glyph_count);
    litryn_text_display_cluster *clusters = r->clusters;
    litryn_text_draw *draws = r->draws;
    for (size_t k = 0; k < page->cluster_count; ++k)
    {
        const litryn_text_display_cluster taken = litryn_text_display_page_cluster(
            from_page, was->first_cluster + k - from_page->first_cluster);
        const litryn_glyph_geometry_cluster *x = &taken.geometry;
        REQUIRE(x->line >= was->first_line && x->line - was->first_line < page->line_count &&
                x->first_glyph >= was->first_glyph &&
                range(x->first_glyph - was->first_glyph, x->glyph_count, page->glyph_count));
        const size_t line = page->first_line + (x->line - was->first_line);
        const litryn_line_compose_line cl_at =
            litryn_line_compose_line_at(c, g->lines[line].composition_line);
        const litryn_line_compose_line *cl = &cl_at;
        REQUIRE(x->visual_ordinal < cl->visual_cluster_count);
        const size_t source =
            litryn_line_compose_visual_at(c, cl->first_visual_cluster + x->visual_ordinal);
        REQUIRE(source < c->cluster_count);
        const litryn_line_compose_cluster kc =
            litryn_line_compose_read_cluster(&cluster_reader, source);
        REQUIRE(kc.run < c->run_count && x->glyph_count <= kc.glyph_count);
        litryn_glyph_geometry_cluster geometry = *x;
        TRY(fit(source, &geometry.source_cluster));
        TRY(fit(p, &geometry.page));
        TRY(fit(line, &geometry.line));
        TRY(fit(page->first_glyph + (x->first_glyph - was->first_glyph), &geometry.first_glyph));
        clusters[page->first_cluster + k - r->cluster_base] = (litryn_text_display_cluster){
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
            litryn_glyph_geometry_glyph glyph =
                litryn_text_display_page_draw(from_page, x->first_glyph + j - from_page->first_draw)
                    .geometry;
            TRY(fit(kc.first_glyph + j, &glyph.source_glyph));
            TRY(fit(source, &glyph.source_cluster));
            TRY(fit(p, &glyph.page));
            TRY(fit(line, &glyph.line));
            TRY(fit(page->first_cluster + k, &glyph.cluster));
            REQUIRE(glyph.source_glyph < c->glyph_count &&
                    glyph.glyph ==
                        litryn_line_compose_read_glyph(&glyph_reader, glyph.source_glyph).glyph &&
                    glyph.face.value == litryn_line_compose_run_at(c, kc.run).record->face.value);
            draws[geometry.first_glyph + j - r->draw_base].geometry = glyph;
        }
    }
    return LITRYN_OK;
}

/* Whether page q of the previous display can stand, shared, for page p: what take_page would
 * copy, checked as take_page checks it (each glyph against the new shaping), made relative to
 * page p, equals q's chunk exactly. A copied record takes its geometry from q and the rest from
 * the composition; every number in it is q's moved by one difference per base, so equality is
 * each record giving the same difference. On success *out is q's records with p's bases; the
 * styles are numbered by the style pass. */
/* The bases of page q's records as page p's, checked against this composition record by record:
 * what take_page would copy, checked as take_page checks it (each glyph against the new shaping),
 * made relative to page p, equals q's chunk exactly. */
static bool checked(const litryn_glyph_geometry_view *g, const litryn_line_compose_view *c,
                    const litryn_text_display_page_records *old,
                    const litryn_glyph_geometry_page *page, litryn_text_display_page_records *out)
{
    litryn_text_display_page_records b = *out;
    litryn_line_compose_glyph_reader glyph_reader = litryn_line_compose_read_glyphs(c);
    litryn_line_compose_reader cluster_reader = litryn_line_compose_read(c);
    bool first = true;
    bool glyphs_first = true;
    for (size_t k = 0; k < page->cluster_count; ++k)
    {
        const litryn_text_display_cluster raw = litryn_text_display_raw_cluster(old, k);
        const litryn_text_display_cluster *x = &raw;
        const size_t line = page->first_line + x->geometry.line;
        if (x->geometry.line >= page->line_count || line >= g->line_count)
        {
            return false;
        }
        const litryn_line_compose_line cl_at =
            litryn_line_compose_line_at(c, g->lines[line].composition_line);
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
            kc.logical_length != x->logical_length || kc.mapping_count != x->mapping_count ||
            kc.display_length != x->text_length ||
            litryn_line_compose_run_at(c, kc.run).record->level != x->level ||
            litryn_line_compose_run_at(c, kc.run).record->direction != x->direction)
        {
            return false;
        }
        /* One difference per base for every record of the page. */
        const size_t sc = source - x->geometry.source_cluster;
        const size_t mp = kc.first_mapping - x->first_mapping;
        const size_t tx = kc.display_start - x->text_start;
        const size_t lg = kc.logical_start - x->logical_start;
        if (source < x->geometry.source_cluster || kc.first_mapping < x->first_mapping ||
            kc.display_start < x->text_start || kc.logical_start < x->logical_start ||
            (!first &&
             (sc != b.source_cluster || mp != b.mapping || tx != b.text || lg != b.logical)))
        {
            return false;
        }
        b.source_cluster = sc;
        b.mapping = mp;
        b.text = tx;
        b.logical = lg;
        first = false;
        for (size_t j = 0; j < x->geometry.glyph_count; ++j)
        {
            const size_t at = x->geometry.first_glyph + j;
            if (at >= old->draw_count)
            {
                return false;
            }
            const litryn_text_draw drawn = litryn_text_display_raw_draw(old, at);
            const litryn_text_draw *d = &drawn;
            const size_t glyph = kc.first_glyph + j;
            if (glyph >= c->glyph_count ||
                d->geometry.source_cluster != x->geometry.source_cluster ||
                d->geometry.cluster != k || d->geometry.line != x->geometry.line ||
                glyph < d->geometry.source_glyph ||
                d->geometry.glyph != litryn_line_compose_read_glyph(&glyph_reader, glyph).glyph ||
                d->geometry.face.value !=
                    litryn_line_compose_run_at(c, kc.run).record->face.value ||
                (!glyphs_first && glyph - d->geometry.source_glyph != b.source_glyph))
            {
                return false;
            }
            b.source_glyph = glyph - d->geometry.source_glyph;
            glyphs_first = false;
        }
    }
    if (first)
    {
        b.source_cluster = b.mapping = b.text = b.logical = 0;
    }
    if (glyphs_first)
    {
        b.source_glyph = 0;
    }
    *out = b;
    return true;
}

/* Carried over without reading a record: page q was captured from the composition this one
 * patched (the previous display's stamp is the patch's `from`), and every line of q, and of p in
 * the same order, lies in one region the patch kept, so every record's composition indexes moved by
 * that region's differences and the bases with them (PUBLISHING "Proportionate updates"). */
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
    const size_t first = litryn_text_display_line_composition_line(o, was->first_line);
    const bool front = first < k->front_lines;
    const bool tail = !front && first >= k->tail_from;
    if ((!front && !tail) || (front && !k->front_logical) || (tail && !k->tail_logical))
    {
        return false;
    }
    for (size_t i = 0; i < page->line_count; ++i)
    {
        const size_t then = litryn_text_display_line_composition_line(o, was->first_line + i);
        const size_t now = g->lines[page->first_line + i].composition_line;
        if (front ? then >= k->front_lines || now != then
                  : then < k->tail_from || now != then + k->lines || now < k->tail_to)
        {
            return false;
        }
    }
    if (tail)
    {
        out->source_cluster += k->clusters;
        out->mapping += k->mappings;
        out->text += k->bytes;
        out->logical += k->logical;
        out->source_glyph += k->glyphs;
    }
    return true;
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
    if (by_patch && (!same || b.source_cluster != moved.source_cluster ||
                     b.mapping != moved.mapping || b.text != moved.text ||
                     b.logical != moved.logical || b.source_glyph != moved.source_glyph))
    {
        *refused = true;
        return false;
    }
    *out = b;
    return same;
}

/* The signer's signatures and, against a comparable previous display, its matches, copied into
 * the display's own storage. */
static litryn_result adopt(litryn_text_display *r, const litryn_text_display_signer *g,
                           size_t storage_limit)
{
    litryn_text_display_view *d = &r->view;
    REQUIRE(g->pages == d->page_count && g->signed_pages == d->page_count);
    const size_t added = g->length + (g->comparable ? 2 : 1) * d->page_count * sizeof(size_t);
    if (d->storage_bytes > storage_limit || added > storage_limit - d->storage_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_text_display_copy(r->allocator, g->bytes, g->length, 1, 1,
                                 (const void **)&d->signatures));
    r->signature_bytes = g->length;
    TRY(litryn_text_display_copy(r->allocator, g->ends, d->page_count, sizeof(size_t),
                                 _Alignof(size_t), (const void **)&d->signature_ends));
    if (g->comparable)
    {
        TRY(litryn_text_display_copy(r->allocator, g->matches, d->page_count, sizeof(size_t),
                                     _Alignof(size_t), (const void **)&d->matches));
        d->matched_pages = g->matched;
        d->taken_pages = g->taken;
    }
    for (size_t p = 0; p < d->page_count; ++p)
    {
        d->undecided_pages += g->deferred[p];
    }
    d->storage_bytes += added;
    REQUIRE(g->line_ends.length == d->line_count);
    const size_t lines = g->line_bytes.length + d->line_count * sizeof(size_t);
    if (lines > storage_limit - d->storage_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_text_display_copy(r->allocator, g->line_bytes.data, g->line_bytes.length, 1, 1,
                                 (const void **)&d->line_signatures));
    r->line_signature_bytes = g->line_bytes.length;
    TRY(litryn_text_display_copy(r->allocator, g->line_ends.data, d->line_count, sizeof(size_t),
                                 _Alignof(size_t), (const void **)&d->line_signature_ends));
    d->matched_lines += g->matched_lines; /* With the built lines matched (match_built). */
    /* Every page's and line's signature copied into the display. */
    litryn_stage_count_add(&d->counted, &g->counted);
    d->counted.copied += d->page_count + d->line_count;
    d->storage_bytes += lines;
    return LITRYN_OK;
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

/* A cluster and a draw made relative to a page's bases (litryn_text_display_page_records). */
static litryn_text_display_cluster relative_cluster(litryn_text_display_cluster x,
                                                    const litryn_text_display_page_records *b)
{
    x.geometry.source_cluster = (litryn_u32)(x.geometry.source_cluster - b->source_cluster);
    x.geometry.page = 0;
    x.geometry.line = (litryn_u32)(x.geometry.line - b->line);
    x.geometry.first_glyph = (litryn_u32)(x.geometry.first_glyph - b->draw_base);
    x.first_mapping = (litryn_u32)(x.first_mapping - b->mapping);
    x.text_start -= b->text;
    x.logical_start -= b->logical;
    return x;
}

static litryn_text_draw relative_draw(litryn_text_draw x, const litryn_text_display_page_records *b)
{
    x.geometry.source_glyph = (litryn_u32)(x.geometry.source_glyph - b->source_glyph);
    x.geometry.source_cluster = (litryn_u32)(x.geometry.source_cluster - b->source_cluster);
    x.geometry.page = 0;
    x.geometry.line = (litryn_u32)(x.geometry.line - b->line);
    x.geometry.cluster = (litryn_u32)(x.geometry.cluster - b->cluster_base);
    x.style = (litryn_u32)(x.style - b->style_base);
    return x;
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

/* Whether the chunk of `old` (another display's page) holds exactly these records made relative
 * to b: then the page references it instead of a copy. */
static bool chunk_equal(const litryn_text_display *r, const litryn_text_display_page_records *b,
                        const litryn_text_display_page_records *old)
{
    if (!old->chunk || old->cluster_count != b->cluster_count || old->draw_count != b->draw_count ||
        old->style_count != b->style_count)
    {
        return false;
    }
    /* Only a chunk this display's allocator made outlives what it outlives. */
    const litryn_allocator *made = &old->chunk->allocator;
    if (made->user != r->records.user || made->allocate != r->records.allocate ||
        made->deallocate != r->records.deallocate)
    {
        return false;
    }
    /* A page with no clusters or draws may lie outside the window, which may hold none. */
    const litryn_text_display_cluster *clusters =
        b->cluster_count ? r->clusters + (b->first_cluster - r->cluster_base) : NULL;
    const litryn_text_draw *draws =
        b->draw_count ? r->draws + (b->first_draw - r->draw_base) : NULL;
    for (size_t k = 0; k < b->cluster_count; ++k)
    {
        const litryn_text_display_cluster x = relative_cluster(clusters[k], b);
        const litryn_text_display_cluster y = litryn_text_display_raw_cluster(old, k);
        if (!same_cluster(&x, &y))
        {
            return false;
        }
    }
    for (size_t k = 0; k < b->draw_count; ++k)
    {
        const litryn_text_draw x = relative_draw(draws[k], b);
        const litryn_text_draw y = litryn_text_display_raw_draw(old, k);
        if (!same_draw(&x, &y))
        {
            return false;
        }
    }
    for (size_t k = 0; k < b->style_count; ++k)
    {
        if (!draw_style_equal(&r->styles[b->first_style + k], &r->view, &old->styles[k],
                              r->previous))
        {
            return false;
        }
    }
    return true;
}

/* Page p's records, made relative to the page, as one chunk. */
/* A run of a page's lines: moved lines whose records are contiguous in one flat chunk of the
 * previous display (source), or lines kept in the page's own chunk (source NULL). */
typedef struct page_run
{
    const litryn_text_display_chunk *source;
    const litryn_text_display_packed_cluster *clusters;
    const litryn_text_display_packed_draw *draws;
    size_t first_cluster, cluster_count, first_draw, draw_count;
} page_run;

enum
{
    MOST_PIECES = 8
};

/* Line ml of the previous display as a range of a flat chunk: *run's source and arrays (NULL
 * source when it is no flat chunk's, or another allocator made it). */
static void moved_source(const litryn_text_display *r, const litryn_text_display_view *o, size_t ml,
                         page_run *run)
{
    run->source = NULL;
    const litryn_glyph_geometry_line l = litryn_text_display_line_at(o, ml);
    if (l.page >= o->page_count)
    {
        return;
    }
    const litryn_text_display_page_records *ro = &o->record_store[l.page];
    if (!ro->chunk || l.first_cluster < ro->first_cluster || l.first_glyph < ro->first_draw)
    {
        return;
    }
    const size_t ci = l.first_cluster - ro->first_cluster;
    const size_t di = l.first_glyph - ro->first_draw;
    if (ci + l.cluster_count > ro->cluster_count || di + l.glyph_count > ro->draw_count)
    {
        return;
    }
    const litryn_text_display_chunk *source = ro->chunk;
    const litryn_text_display_packed_cluster *clusters = ro->clusters ? ro->clusters + ci : NULL;
    const litryn_text_display_packed_draw *draws = ro->draws ? ro->draws + di : NULL;
    if (ro->piece_count)
    {
        /* A piece page's range: the flat chunk behind the one piece holding the whole line. */
        const litryn_text_display_piece *a = litryn_text_display_piece_of(ro, ci, false);
        const litryn_text_display_piece *b = litryn_text_display_piece_of(ro, di, true);
        if (a != b || !a->source || ci + l.cluster_count > a->first_cluster + a->cluster_count ||
            (l.glyph_count && di + l.glyph_count > a->first_draw + a->draw_count) ||
            (l.glyph_count && di < a->first_draw))
        {
            return;
        }
        source = a->source;
        clusters = a->clusters ? a->clusters + (ci - a->first_cluster) : NULL;
        draws = a->draws ? a->draws + (di - a->first_draw) : NULL;
    }
    const litryn_allocator *made = &source->allocator;
    if (made->user != r->records.user || made->allocate != r->records.allocate ||
        made->deallocate != r->records.deallocate || (l.cluster_count && !clusters) ||
        (l.glyph_count && !draws))
    {
        return;
    }
    run->source = source;
    run->clusters = clusters;
    run->draws = draws;
}

/* Whether moved line li, from line pl of the previous display, is carried (PUBLISHING
 * "Proportionate updates"): both lines lie in one region the patch kept, as a carried page's do,
 * so every record's composition indexes moved by that region's differences; and its records are a
 * range of one flat chunk this display's pages may reference. Its records are then that range,
 * each number moved by one difference (carried_piece), and are not built. */
static bool line_carried(const litryn_text_display *r, const litryn_glyph_geometry_view *g,
                         const litryn_text_display_view *o, size_t li, size_t pl)
{
    const litryn_line_compose_patch *k = &r->carry;
    if (!k->from || li >= g->line_count || pl >= o->exact_lines ||
        !litryn_text_display_line_exact(o, pl))
    {
        return false;
    }
    const litryn_glyph_geometry_line *line = &g->lines[li];
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(o, pl);
    if (!line->cluster_count || line->cluster_count != was.cluster_count ||
        line->glyph_count != was.glyph_count || line->turned || was.turned)
    {
        return false;
    }
    const size_t then = was.composition_line;
    const size_t now = line->composition_line;
    const bool front = then < k->front_lines;
    if (front
            ? !k->front_logical || now != then
            : !k->tail_logical || then < k->tail_from || now != then + k->lines || now < k->tail_to)
    {
        return false;
    }
    page_run run = {0};
    moved_source(r, o, pl, &run);
    return run.source != NULL;
}

/* Carried line li as a piece of its page with every base zero: the flat chunk's range it is, and
 * the differences that make that chunk's numbers this display's and move its positions to the
 * line's place (on its paper). Read after paper places the lines. */
static litryn_result carried_piece(const litryn_text_display *r, size_t li,
                                   litryn_text_display_piece *out)
{
    const litryn_text_display_view *o = r->previous;
    const size_t pl = r->carried[li];
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(&r->view, li);
    const litryn_glyph_geometry_line *line = &line_value;
    const litryn_glyph_geometry_line was_value = litryn_text_display_line_at(o, pl);
    const litryn_glyph_geometry_line *was = &was_value;
    const litryn_text_display_page_records *from = &o->record_store[was->page];
    page_run run = {0};
    moved_source(r, o, pl, &run);
    REQUIRE(run.source);
    /* The old page's numbers: its bases, and the piece's differences when the line was one. */
    litryn_text_display_piece a = {0};
    if (from->piece_count)
    {
        a = *litryn_text_display_piece_of(from, was->first_cluster - from->first_cluster, false);
    }
    const litryn_line_compose_patch *k = &r->carry;
    const bool tail = was->composition_line >= k->front_lines;
    litryn_layout_unit across;
    litryn_layout_unit down;
    TRY(offset(line->inline_origin, was->inline_origin, &across));
    TRY(offset(line->baseline, was->baseline, &down));
    TRY(shift(&across, a.x));
    TRY(shift(&down, a.y));
    *out = (litryn_text_display_piece){
        .source = run.source,
        .clusters = run.clusters,
        .draws = line->glyph_count ? run.draws : NULL,
        .first_cluster = line->first_cluster,
        .cluster_count = line->cluster_count,
        .first_draw = line->first_glyph,
        .draw_count = line->glyph_count,
        .line = (litryn_u32)(a.line + from->line + (li - pl)),
        .source_cluster =
            (litryn_u32)(a.source_cluster + from->source_cluster + (tail ? k->clusters : 0)),
        .source_glyph = (litryn_u32)(a.source_glyph + from->source_glyph + (tail ? k->glyphs : 0)),
        .glyph = (litryn_u32)(a.glyph + from->draw_base + (line->first_glyph - was->first_glyph)),
        .mapping = (litryn_u32)(a.mapping + from->mapping + (tail ? k->mappings : 0)),
        .cluster = (litryn_u32)(a.cluster + from->cluster_base +
                                (line->first_cluster - was->first_cluster)),
        .style = (litryn_u32)(a.style + from->style_base + r->carried_style[li]),
        .text = a.text + from->text + (tail ? k->bytes : 0),
        .logical = a.logical + from->logical + (tail ? k->logical : 0),
        .x = across,
        .y = down};
    return LITRYN_OK;
}

/* Whether two carried lines' pieces are one: the second's records follow the first's in their
 * chunk and every difference is the same. */
static bool carried_joins(const litryn_text_display_piece *a, const litryn_text_display_piece *b)
{
    return a->source == b->source && a->clusters + a->cluster_count == b->clusters &&
           (!a->draw_count || !b->draw_count || a->draws + a->draw_count == b->draws) &&
           a->line == b->line && a->source_cluster == b->source_cluster &&
           a->source_glyph == b->source_glyph && a->glyph == b->glyph && a->mapping == b->mapping &&
           a->cluster == b->cluster && a->style == b->style && a->text == b->text &&
           a->logical == b->logical && a->x == b->x && a->y == b->y;
}

/* Carried line li's records built, as taking its line and the style pass would have built them,
 * after paper: where a pass reads them, or its page is better built flat. It is a moved line
 * like any other then. */
static litryn_result materialize(litryn_text_display *r, size_t li)
{
    if (!r->carried || r->carried[li] == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const size_t pl = r->carried[li];
    r->carried[li] = SIZE_MAX;
    if (r->verify)
    {
        return LITRYN_OK; /* Built already. */
    }
    const litryn_text_display_view *o = r->previous;
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(&r->view, li);
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(o, pl);
    litryn_layout_unit across;
    litryn_layout_unit down;
    TRY(offset(line.inline_origin, was.inline_origin, &across));
    TRY(offset(line.baseline, was.baseline, &down));
    TRY(take_line_by(r, r->geometry, r->compose, o, li, pl, across, down));
    const litryn_text_display_page_records *from = &o->record_store[was.page];
    for (size_t j = 0; j < line.glyph_count; ++j)
    {
        const litryn_text_draw before =
            litryn_text_display_page_draw(from, was.first_glyph + j - from->first_draw);
        r->draws[line.first_glyph + j - r->draw_base].style =
            (litryn_u32)(before.style + r->carried_style[li]);
    }
    return LITRYN_OK;
}

/* Run's records placed as a piece of a page with bases b: the differences from its first records,
 * kept only when every record then equals the page's own (flat, global). */
static bool place_run(const page_run *run, const litryn_text_display_page_records *b,
                      const litryn_text_display_cluster *clusters, const litryn_text_draw *draws,
                      litryn_text_display_piece *out)
{
    litryn_text_display_piece p = {.source = run->source,
                                   .clusters = run->clusters,
                                   .draws = run->draw_count ? run->draws : NULL,
                                   .first_cluster = run->first_cluster,
                                   .cluster_count = run->cluster_count,
                                   .first_draw = run->first_draw,
                                   .draw_count = run->draw_count};
    if ((run->cluster_count && !run->clusters) || (run->draw_count && !run->draws))
    {
        return false;
    }
    if (run->cluster_count)
    {
        const litryn_text_display_cluster x = relative_cluster(clusters[run->first_cluster], b);
        const litryn_text_display_cluster y =
            litryn_text_display_unpack_cluster(run->source, &run->clusters[0]);
        p.line = x.geometry.line - y.geometry.line;
        p.source_cluster = x.geometry.source_cluster - y.geometry.source_cluster;
        p.glyph = x.geometry.first_glyph - y.geometry.first_glyph;
        p.mapping = x.first_mapping - y.first_mapping;
        p.text = x.text_start - y.text_start;
        p.logical = x.logical_start - y.logical_start;
        p.x = x.geometry.inline_start - y.geometry.inline_start;
    }
    if (run->draw_count)
    {
        const litryn_text_draw x = relative_draw(draws[run->first_draw], b);
        const litryn_text_draw y = litryn_text_display_unpack_draw(run->source, &run->draws[0]);
        p.source_glyph = x.geometry.source_glyph - y.geometry.source_glyph;
        p.cluster = x.geometry.cluster - y.geometry.cluster;
        p.style = x.style - y.style;
        p.y = x.geometry.block_origin - y.geometry.block_origin;
        if (!run->cluster_count)
        {
            return false;
        }
    }
    litryn_text_display_page_records one = {
        .pieces = &p, .piece_count = 1, .cluster_count = 0, .draw_count = 0};
    for (size_t k = 0; k < run->cluster_count; ++k)
    {
        const litryn_text_display_cluster x = relative_cluster(clusters[run->first_cluster + k], b);
        const litryn_text_display_cluster y =
            litryn_text_display_raw_cluster(&one, run->first_cluster + k);
        if (!same_cluster(&x, &y))
        {
            return false;
        }
    }
    for (size_t k = 0; k < run->draw_count; ++k)
    {
        const litryn_text_draw x = relative_draw(draws[run->first_draw + k], b);
        const litryn_text_draw y = litryn_text_display_raw_draw(&one, run->first_draw + k);
        if (!same_draw(&x, &y))
        {
            return false;
        }
    }
    *out = p;
    return true;
}

static bool same_piece(const litryn_text_display_piece *a, const litryn_text_display_piece *b)
{
    return a->source == b->source && a->clusters == b->clusters && a->draws == b->draws &&
           a->first_cluster == b->first_cluster && a->cluster_count == b->cluster_count &&
           a->first_draw == b->first_draw && a->draw_count == b->draw_count && a->line == b->line &&
           a->source_cluster == b->source_cluster && a->source_glyph == b->source_glyph &&
           a->glyph == b->glyph && a->mapping == b->mapping && a->cluster == b->cluster &&
           a->style == b->style && a->text == b->text && a->logical == b->logical && a->x == b->x &&
           a->y == b->y;
}

/* Whether a run of a chunk's records, records [first, + count), keeps lines ascending, from the
 * last record before them (the run's first must not name an earlier line). */
static bool run_ascending(const litryn_text_display_page_records *b, size_t first, size_t count,
                          bool draws, bool whole_ascending)
{
    if (!count)
    {
        return true;
    }
    const size_t line = draws ? litryn_text_display_raw_draw(b, first).geometry.line
                              : litryn_text_display_raw_cluster(b, first).geometry.line;
    if (first && line < (draws ? litryn_text_display_raw_draw(b, first - 1).geometry.line
                               : litryn_text_display_raw_cluster(b, first - 1).geometry.line))
    {
        return false;
    }
    for (size_t k = first + 1; !whole_ascending && k < first + count; ++k)
    {
        if ((draws ? litryn_text_display_raw_draw(b, k).geometry.line
                   : litryn_text_display_raw_cluster(b, k).geometry.line) <
            (draws ? litryn_text_display_raw_draw(b, k - 1).geometry.line
                   : litryn_text_display_raw_cluster(b, k - 1).geometry.line))
        {
            return false;
        }
    }
    return true;
}

/* Page p as a chunk of pieces when most of its records are moved lines' ranges of the previous
 * display's flat chunks: those ranges referenced, the rest kept in the chunk. A carried line's
 * piece follows from its line alone (carried_piece); another moved line's is admitted by comparing
 * its records (place_run), as a carried one's is under verify, where a difference refuses the
 * render. *made false: the page is better built flat (few moved records, too many pieces, or none
 * placed). */
static litryn_result piece_chunk(litryn_text_display *r, size_t p,
                                 const litryn_text_display_view *o,
                                 const litryn_text_display_cluster *clusters,
                                 const litryn_text_draw *draws, litryn_text_display_page_records *b,
                                 bool *made)
{
    *made = false;
    const litryn_glyph_geometry_page *g = &r->view.page_store[p];
    const size_t *matches = r->view.line_matches;
    if (!o || !matches || !g->line_count || !g->cluster_count)
    {
        return LITRYN_OK;
    }
    page_run runs[MOST_PIECES];
    litryn_text_display_piece pieces[MOST_PIECES];
    /* A carried run's piece with every base zero (carried_piece); others' unset. */
    litryn_text_display_piece carried[MOST_PIECES];
    bool carries[MOST_PIECES];
    size_t count = 0;
    size_t moved = 0;
    size_t carried_lines = 0;
    for (size_t li = g->first_line; li < g->first_line + g->line_count; ++li)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(&r->view, li);
        page_run here = {.first_cluster = l.first_cluster - g->first_cluster,
                         .cluster_count = l.cluster_count,
                         .first_draw = l.first_glyph - g->first_glyph,
                         .draw_count = l.glyph_count};
        const bool carry = r->carried && r->carried[li] != SIZE_MAX;
        litryn_text_display_piece want = {0};
        const size_t ml = matches[li];
        if (carry)
        {
            ++carried_lines;
            TRY(carried_piece(r, li, &want));
            here.source = want.source;
            here.clusters = want.clusters;
            here.draws = want.draws;
        }
        else if (ml < o->line_count &&
                 litryn_text_display_line_placed(o, ml)->cluster_count == l.cluster_count &&
                 litryn_text_display_line_at(o, ml).glyph_count == l.glyph_count)
        {
            moved_source(r, o, ml, &here);
        }
        page_run *last = count ? &runs[count - 1] : NULL;
        const bool joins =
            last && last->source == here.source && carries[count - 1] == carry &&
            (carry ? carried_joins(&carried[count - 1], &want)
                   : !here.source || (last->clusters + last->cluster_count == here.clusters &&
                                      (!here.draw_count || !last->draw_count ||
                                       last->draws + last->draw_count == here.draws)));
        if (joins)
        {
            last->cluster_count += here.cluster_count;
            if (!last->draw_count)
            {
                last->draws = here.draws;
            }
            last->draw_count += here.draw_count;
            if (carry)
            {
                carried[count - 1].cluster_count += want.cluster_count;
                carried[count - 1].draws =
                    carried[count - 1].draw_count ? carried[count - 1].draws : want.draws;
                carried[count - 1].draw_count += want.draw_count;
            }
            continue;
        }
        if (count == MOST_PIECES)
        {
            return LITRYN_OK;
        }
        carries[count] = carry;
        carried[count] = want;
        runs[count++] = here;
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (carries[i])
        {
            /* Its differences from this page's bases; the first records' numbers need no read. */
            const litryn_text_display_piece *w = &carried[i];
            pieces[i] = (litryn_text_display_piece){
                .source = runs[i].source,
                .clusters = runs[i].clusters,
                .draws = runs[i].draw_count ? runs[i].draws : NULL,
                .first_cluster = runs[i].first_cluster,
                .cluster_count = runs[i].cluster_count,
                .first_draw = runs[i].first_draw,
                .draw_count = runs[i].draw_count,
                .line = (litryn_u32)(w->line - b->line),
                .source_cluster = (litryn_u32)(w->source_cluster - b->source_cluster),
                .source_glyph = (litryn_u32)(w->source_glyph - b->source_glyph),
                .glyph = (litryn_u32)(w->glyph - b->draw_base),
                .mapping = (litryn_u32)(w->mapping - b->mapping),
                .cluster = (litryn_u32)(w->cluster - b->cluster_base),
                .style = (litryn_u32)(w->style - b->style_base),
                .text = w->text - b->text,
                .logical = w->logical - b->logical,
                .x = w->x,
                .y = w->y};
            if (!runs[i].draw_count)
            {
                /* No draws: their differences are none, as placing the run leaves them. */
                pieces[i].source_glyph = pieces[i].cluster = pieces[i].style = 0;
                pieces[i].y = 0;
            }
            litryn_text_display_piece placed;
            if (r->verify && (!place_run(&runs[i], b, clusters, draws, &placed) ||
                              !same_piece(&placed, &pieces[i])))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else if (runs[i].source && !place_run(&runs[i], b, clusters, draws, &pieces[i]))
        {
            runs[i].source = NULL;
        }
        moved += runs[i].source ? runs[i].cluster_count : 0;
    }
    if (2 * moved < g->cluster_count)
    {
        return LITRYN_OK;
    }
    /* Adjacent own runs become one: their records are kept together in the chunk. */
    size_t own_clusters = 0;
    size_t own_draws = 0;
    for (size_t i = 0; i < count; ++i)
    {
        own_clusters += runs[i].source ? 0 : runs[i].cluster_count;
        own_draws += runs[i].source ? 0 : runs[i].draw_count;
    }
    /* The page's glyph uses, run by run: a carried run's from its chunk's records. */
    size_t use_count = 0;
    bool listed = true;
    if (b->draw_count)
    {
        TRY(use_room(r, b->draw_count));
        for (size_t i = 0; listed && i < count; ++i)
        {
            listed = uses_add(carries[i] ? NULL : draws + runs[i].first_draw,
                              carries[i] ? runs[i].source : NULL, runs[i].draws, runs[i].draw_count,
                              r->use_table, r->use_slots, r->uses, &use_count);
        }
        uses_clear(r->use_table, r->use_slots, r->uses, use_count);
        use_count = listed ? use_count : 0;
    }
    /* The own runs' records, packed into the scratch in one pass. */
    packer k;
    TRY(pack_room(r, own_clusters, own_draws, &k));
    {
        size_t oc = 0;
        size_t od = 0;
        for (size_t i = 0; i < count; ++i)
        {
            for (size_t x = 0; !runs[i].source && x < runs[i].cluster_count; ++x)
            {
                const litryn_text_display_cluster y =
                    relative_cluster(clusters[runs[i].first_cluster + x], b);
                pack_cluster(&k, &y, &r->pack_clusters[oc++]);
            }
            for (size_t x = 0; !runs[i].source && x < runs[i].draw_count; ++x)
            {
                const litryn_text_draw y = relative_draw(draws[runs[i].first_draw + x], b);
                pack_draw(&k, &y, &r->pack_draws[od++]);
            }
        }
    }
    const size_t head = (sizeof(litryn_text_display_chunk) + 15u) / 16u * 16u;
    const size_t piece_bytes = count * sizeof(litryn_text_display_piece);
    const size_t style_bytes = b->style_count * sizeof(litryn_text_draw_style);
    const size_t use_bytes = use_count * sizeof(litryn_u64);
    const size_t table_bytes = packer_bytes(&k);
    const size_t cluster_bytes = own_clusters * sizeof(litryn_text_display_packed_cluster);
    const size_t draw_bytes = own_draws * sizeof(litryn_text_display_packed_draw);
    const size_t bytes =
        head + piece_bytes + style_bytes + use_bytes + table_bytes + cluster_bytes + draw_bytes;
    litryn_text_display_chunk *c = NULL;
    TRY(litryn_allocate(r->records, bytes, _Alignof(litryn_text_display_chunk), (void **)&c));
    *c = (litryn_text_display_chunk){.allocator = r->records, .references = 1, .bytes = bytes};
    unsigned char *at = (unsigned char *)c + head;
    litryn_text_display_piece *kp = (litryn_text_display_piece *)(void *)at;
    at += piece_bytes;
    litryn_text_draw_style *ks = (litryn_text_draw_style *)(void *)at;
    at += style_bytes;
    if (use_bytes)
    {
        litryn_u64 *kept = (litryn_u64 *)(void *)at;
        memcpy(kept, r->uses, use_bytes);
        c->uses = kept;
    }
    at += use_bytes;
    packer_keep(&k, c, at, &r->view);
    at += table_bytes;
    litryn_text_display_packed_cluster *kc = (litryn_text_display_packed_cluster *)(void *)at;
    litryn_text_display_packed_draw *kd =
        (litryn_text_display_packed_draw *)(void *)(at + cluster_bytes);
    if (cluster_bytes)
    {
        memcpy(kc, r->pack_clusters, cluster_bytes);
    }
    if (draw_bytes)
    {
        memcpy(kd, r->pack_draws, draw_bytes);
    }
    c->use_count = use_count;
    c->unlisted = !listed;
    size_t oc = 0;
    size_t od = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (runs[i].source)
        {
            kp[i] = pieces[i];
            ++((litryn_text_display_chunk *)(void *)runs[i].source)->references;
            continue;
        }
        kp[i] = (litryn_text_display_piece){.clusters = kc + oc,
                                            .draws = runs[i].draw_count ? kd + od : NULL,
                                            .first_cluster = runs[i].first_cluster,
                                            .cluster_count = runs[i].cluster_count,
                                            .first_draw = runs[i].first_draw,
                                            .draw_count = runs[i].draw_count};
        oc += runs[i].cluster_count;
        od += runs[i].draw_count;
    }
    c->pieces = kp;
    c->piece_count = count;
    if (style_bytes)
    {
        memcpy(ks, r->styles + b->first_style, style_bytes);
    }
    b->chunk = c;
    b->clusters = NULL;
    b->draws = NULL;
    b->styles = b->style_count ? ks : NULL;
    b->pieces = kp;
    b->piece_count = count;
    /* Ascending piece by piece: a referenced range of an ascending chunk is, and so is the step
     * into each piece. */
    bool ascending = true;
    for (size_t i = 0; ascending && i < count; ++i)
    {
        const bool whole = kp[i].source && kp[i].source->ascending;
        ascending = run_ascending(b, kp[i].first_cluster, kp[i].cluster_count, false, whole) &&
                    run_ascending(b, kp[i].first_draw, kp[i].draw_count, true, whole);
    }
    c->ascending = ascending;
    r->view.carried_lines += carried_lines;
    *made = true;
    return LITRYN_OK;
}

/* The least numbers of a page's records, its bases (litryn_text_display_page_records), and its
 * last style. */
typedef litryn_text_display_line_least page_least;

static void least_cluster(page_least *m, size_t source_cluster, size_t mapping, size_t text,
                          size_t logical)
{
    m->source_cluster = smallest(m->source_cluster, source_cluster);
    m->mapping = smallest(m->mapping, mapping);
    m->text = smallest(m->text, text);
    m->logical = smallest(m->logical, logical);
}

static void least_draw(page_least *m, size_t source_cluster, size_t source_glyph, size_t style)
{
    m->source_cluster = smallest(m->source_cluster, source_cluster);
    m->source_glyph = smallest(m->source_glyph, source_glyph);
    m->first_style = m->drawn ? smallest(m->first_style, style) : style;
    m->last_style = m->drawn && m->last_style > style ? m->last_style : style;
    m->drawn = true;
}

/* Built clusters [ci, + cn) and draws [di, + dn) of the page with bases b (its page and first
 * numbers set). */
static litryn_result least_built(const litryn_text_display_cluster *clusters,
                                 const litryn_text_draw *draws,
                                 const litryn_text_display_page_records *b, size_t ci, size_t cn,
                                 size_t di, size_t dn, page_least *m)
{
    REQUIRE((!cn || clusters) && (!dn || draws));
    for (size_t k = ci; k < ci + cn; ++k)
    {
        least_cluster(m, clusters[k].geometry.source_cluster, clusters[k].first_mapping,
                      clusters[k].text_start, clusters[k].logical_start);
        REQUIRE(clusters[k].geometry.page == b->page && clusters[k].geometry.line >= b->line &&
                clusters[k].geometry.first_glyph >= b->first_draw);
    }
    for (size_t k = di; k < di + dn; ++k)
    {
        least_draw(m, draws[k].geometry.source_cluster, draws[k].geometry.source_glyph,
                   draws[k].style);
        REQUIRE(draws[k].geometry.page == b->page && draws[k].geometry.line >= b->line &&
                draws[k].geometry.cluster >= b->first_cluster);
    }
    return LITRYN_OK;
}

/* A carried line's records as its chunk holds them, each number moved by its piece w (every base
 * zero): the numbers this display gives them. */
static void least_carried(const litryn_text_display_piece *w, page_least *m)
{
    for (size_t k = 0; w->clusters && k < w->cluster_count; ++k)
    {
        const litryn_text_display_cluster c =
            litryn_text_display_unpack_cluster(w->source, &w->clusters[k]);
        least_cluster(m, (litryn_u32)(c.geometry.source_cluster + w->source_cluster),
                      (litryn_u32)(c.first_mapping + w->mapping), c.text_start + w->text,
                      c.logical_start + w->logical);
    }
    for (size_t k = 0; w->draws && k < w->draw_count; ++k)
    {
        const litryn_text_draw d = litryn_text_display_unpack_draw(w->source, &w->draws[k]);
        least_draw(m, (litryn_u32)(d.geometry.source_cluster + w->source_cluster),
                   (litryn_u32)(d.geometry.source_glyph + w->source_glyph),
                   (litryn_u32)(d.style + w->style));
    }
}

static bool least_equal(const page_least *a, const page_least *b)
{
    return a->source_cluster == b->source_cluster && a->source_glyph == b->source_glyph &&
           a->mapping == b->mapping && a->text == b->text && a->logical == b->logical &&
           a->first_style == b->first_style && a->last_style == b->last_style &&
           a->drawn == b->drawn;
}

/* A line's least numbers (unset: SIZE_MAX, undrawn) taken into a page's, as reading its records
 * after the page's earlier ones would take them. */
static void least_merge(page_least *m, const page_least *line)
{
    m->source_cluster = smallest(m->source_cluster, line->source_cluster);
    m->source_glyph = smallest(m->source_glyph, line->source_glyph);
    m->mapping = smallest(m->mapping, line->mapping);
    m->text = smallest(m->text, line->text);
    m->logical = smallest(m->logical, line->logical);
    if (line->drawn)
    {
        m->first_style = m->drawn ? smallest(m->first_style, line->first_style) : line->first_style;
        m->last_style =
            m->drawn && m->last_style > line->last_style ? m->last_style : line->last_style;
        m->drawn = true;
    }
}

static const page_least line_unread = {.source_cluster = SIZE_MAX,
                                       .source_glyph = SIZE_MAX,
                                       .mapping = SIZE_MAX,
                                       .text = SIZE_MAX,
                                       .logical = SIZE_MAX};

/* Carried line li's least numbers, its piece w: its records read, or, where the previous display
 * kept the least numbers of the line it was (line_least), those moved by the carry's differences
 * (carried_piece's), which every record of the line moves by. Under verify both, and equal. */
static litryn_result least_of_carried(const litryn_text_display *r, size_t li,
                                      const litryn_text_display_piece *w, page_least *out)
{
    const litryn_text_display_view *o = r->previous;
    const size_t pl = r->carried[li];
    const page_least *x =
        o->line_least && litryn_text_display_line_exact(o, pl) && o->line_least[pl].known
            ? &o->line_least[pl]
            : NULL;
    page_least moved = line_unread;
    if (x)
    {
        const litryn_line_compose_patch *k = &r->carry;
        const bool tail = litryn_text_display_line_composition_line(o, pl) >= k->front_lines;
        moved = *x;
        if (x->source_cluster != SIZE_MAX)
        {
            moved.source_cluster = (litryn_u32)(x->source_cluster + (tail ? k->clusters : 0));
        }
        if (x->source_glyph != SIZE_MAX)
        {
            moved.source_glyph = (litryn_u32)(x->source_glyph + (tail ? k->glyphs : 0));
        }
        if (x->mapping != SIZE_MAX)
        {
            moved.mapping = (litryn_u32)(x->mapping + (tail ? k->mappings : 0));
        }
        if (x->text != SIZE_MAX)
        {
            moved.text = x->text + (tail ? k->bytes : 0);
        }
        if (x->logical != SIZE_MAX)
        {
            moved.logical = x->logical + (tail ? k->logical : 0);
        }
        if (x->drawn)
        {
            moved.first_style = (litryn_u32)(x->first_style + r->carried_style[li]);
            moved.last_style = (litryn_u32)(x->last_style + r->carried_style[li]);
        }
        if (!r->verify)
        {
            *out = moved;
            out->known = true;
            return LITRYN_OK;
        }
    }
    page_least read = line_unread;
    least_carried(w, &read);
    if (x && !least_equal(&read, &moved))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = read;
    out->known = true;
    return LITRYN_OK;
}

static litryn_result page_chunk(litryn_text_display *r, size_t p, size_t style_end,
                                const litryn_text_display_page_records *old,
                                const litryn_text_display_view *moved_from,
                                litryn_text_display_page_records *out)
{
    const litryn_glyph_geometry_page *g = &r->view.page_store[p];
    REQUIRE((!g->cluster_count || r->clusters) && (!g->glyph_count || r->draws));
    /* A page with no clusters or draws may lie outside the window, which may hold none. */
    const litryn_text_display_cluster *clusters =
        g->cluster_count ? r->clusters + (g->first_cluster - r->cluster_base) : NULL;
    const litryn_text_draw *draws =
        g->glyph_count ? r->draws + (g->first_glyph - r->draw_base) : NULL;
    litryn_text_display_page_records b = {.cluster_count = g->cluster_count,
                                          .draw_count = g->glyph_count,
                                          .page = p,
                                          .first_cluster = g->first_cluster,
                                          .first_draw = g->first_glyph,
                                          .first_style = style_end,
                                          .line = g->first_line,
                                          .source_cluster = SIZE_MAX,
                                          .source_glyph = SIZE_MAX,
                                          .mapping = SIZE_MAX,
                                          .text = SIZE_MAX,
                                          .logical = SIZE_MAX};
    /* The bases: the least numbers of the page's records, a carried line's from its chunk's. */
    page_least flat = {.source_cluster = SIZE_MAX,
                       .source_glyph = SIZE_MAX,
                       .mapping = SIZE_MAX,
                       .text = SIZE_MAX,
                       .logical = SIZE_MAX,
                       .first_style = style_end};
    page_least carry = flat;
    const bool carrying = page_carries(r, p);
    page_least *lines_least = (page_least *)(void *)r->view.line_least;
    bool lined = lines_least && !carrying;
    for (size_t li = g->first_line, next = g->first_cluster, drawn = g->first_glyph;
         lined && li <= g->first_line + g->line_count; ++li)
    {
        if (li == g->first_line + g->line_count)
        {
            lined = next == g->first_cluster + g->cluster_count &&
                    drawn == g->first_glyph + g->glyph_count;
            break;
        }
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(&r->view, li);
        lined = l.first_cluster == next && l.first_glyph == drawn;
        next += l.cluster_count;
        drawn += l.glyph_count;
    }
    if (lined)
    {
        /* Line by line, each line's kept (line_least) for a later display carrying it. */
        size_t next_cluster = g->first_cluster;
        size_t next_draw = g->first_glyph;
        for (size_t li = g->first_line; li < g->first_line + g->line_count; ++li)
        {
            const litryn_glyph_geometry_line l = litryn_text_display_line_at(&r->view, li);
            REQUIRE(l.first_cluster == next_cluster && l.first_glyph == next_draw);
            next_cluster += l.cluster_count;
            next_draw += l.glyph_count;
            page_least line = line_unread;
            TRY(least_built(clusters, draws, &b, l.first_cluster - g->first_cluster,
                            l.cluster_count, l.first_glyph - g->first_glyph, l.glyph_count, &line));
            line.known = true;
            least_merge(&flat, &line);
            lines_least[li] = line;
        }
        REQUIRE(next_cluster == g->first_cluster + g->cluster_count &&
                next_draw == g->first_glyph + g->glyph_count);
    }
    else if (!carrying || r->verify)
    {
        TRY(least_built(clusters, draws, &b, 0, b.cluster_count, 0, b.draw_count, &flat));
    }
    if (carrying)
    {
        size_t next_cluster = g->first_cluster;
        size_t next_draw = g->first_glyph;
        for (size_t li = g->first_line; li < g->first_line + g->line_count; ++li)
        {
            const litryn_glyph_geometry_line l = litryn_text_display_line_at(&r->view, li);
            REQUIRE(l.first_cluster == next_cluster && l.first_glyph == next_draw);
            next_cluster += l.cluster_count;
            next_draw += l.glyph_count;
            page_least line = line_unread;
            if (r->carried[li] == SIZE_MAX)
            {
                TRY(least_built(clusters, draws, &b, l.first_cluster - g->first_cluster,
                                l.cluster_count, l.first_glyph - g->first_glyph, l.glyph_count,
                                &line));
                line.known = true;
            }
            else
            {
                litryn_text_display_piece w;
                TRY(carried_piece(r, li, &w));
                TRY(least_of_carried(r, li, &w, &line));
            }
            least_merge(&carry, &line);
            if (lines_least)
            {
                lines_least[li] = line;
            }
        }
        REQUIRE(next_cluster == g->first_cluster + g->cluster_count &&
                next_draw == g->first_glyph + g->glyph_count);
        if (r->verify && !least_equal(&flat, &carry))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const page_least *least = carrying ? &carry : &flat;
    b.source_cluster = least->source_cluster;
    b.source_glyph = least->source_glyph;
    b.mapping = least->mapping;
    b.text = least->text;
    b.logical = least->logical;
    b.first_style = least->first_style;
    const size_t last_style = least->last_style;
    b.style_count = b.draw_count ? last_style - b.first_style + 1 : 0;
    b.cluster_base = b.first_cluster;
    b.draw_base = b.first_draw;
    b.style_base = b.first_style;
    REQUIRE(b.first_style + b.style_count <= r->view.draw_style_count);
    b.source_cluster = b.source_cluster == SIZE_MAX ? 0 : b.source_cluster;
    b.source_glyph = b.source_glyph == SIZE_MAX ? 0 : b.source_glyph;
    b.mapping = b.mapping == SIZE_MAX ? 0 : b.mapping;
    b.text = b.text == SIZE_MAX ? 0 : b.text;
    b.logical = b.logical == SIZE_MAX ? 0 : b.logical;
    /* A carried line's slots are unwritten: its page is never its chunk's equal unbuilt. */
    if (old && (!carrying || r->verify) && chunk_equal(r, &b, old))
    {
        /* Shared: the previous display's chunk, with this page's bases. */
        ++((litryn_text_display_chunk *)(void *)old->chunk)->references;
        b.chunk = old->chunk;
        b.clusters = old->clusters;
        b.draws = old->draws;
        b.pieces = old->pieces;
        b.piece_count = old->piece_count;
        b.styles = old->styles;
        *out = b;
        return LITRYN_OK;
    }
    /* Most of its records moved lines' ranges of the previous display's chunks: referenced. */
    if (moved_from)
    {
        bool made = false;
        TRY(piece_chunk(r, p, moved_from, clusters, draws, &b, &made));
        if (made)
        {
            *out = b;
            return LITRYN_OK;
        }
    }
    if (page_carries(r, p))
    {
        /* Better built flat: its carried lines' records are built, and it is packed again (under
         * verify they are built already, and the page counts its lines as the reuse would). */
        const size_t lines = g->first_line + g->line_count;
        for (size_t li = g->first_line; li < lines; ++li)
        {
            TRY(materialize(r, li));
        }
        return page_chunk(r, p, style_end, old, moved_from, out);
    }
    /* The page's glyph uses, found before the chunk is sized for them. */
    size_t use_count = 0;
    bool listed = true;
    if (b.draw_count)
    {
        TRY(use_room(r, b.draw_count));
        listed = first_uses(draws, b.draw_count, r->use_table, r->use_slots, r->uses, &use_count);
    }
    packer k;
    TRY(pack_room(r, b.cluster_count, b.draw_count, &k));
    bool ascending = true;
    litryn_u32 last_line = 0;
    /* Proved against the page's line chunk when each record names the line holding it there and
     * the bases are the lines' (litryn_text_display_page_proved). */
    const litryn_text_display_page_lines *e = r->lines ? &r->lines[p] : NULL;
    const litryn_text_display_line_chunk *lines = e ? e->chunk : NULL;
    bool proved = lines && lines->counted && !e->pending && b.line == e->first_line &&
                  b.first_cluster == e->cluster && b.first_draw == e->glyph;
    size_t held = 0;
    for (size_t i = 0; i < b.cluster_count; ++i)
    {
        const litryn_text_display_cluster x = relative_cluster(clusters[i], &b);
        ascending = ascending && (!i || x.geometry.line >= last_line);
        last_line = x.geometry.line;
        while (proved && held < lines->count &&
               i >= lines->lines[held].first_cluster + lines->lines[held].cluster_count)
        {
            ++held;
        }
        proved = proved && held < lines->count && x.geometry.line == held &&
                 i >= lines->lines[held].first_cluster;
        pack_cluster(&k, &x, &r->pack_clusters[i]);
    }
    held = 0;
    for (size_t i = 0; i < b.draw_count; ++i)
    {
        const litryn_text_draw x = relative_draw(draws[i], &b);
        ascending = ascending && (!i || x.geometry.line >= last_line);
        last_line = x.geometry.line;
        while (proved && held < lines->count &&
               i >= lines->lines[held].first_glyph + lines->lines[held].glyph_count)
        {
            ++held;
        }
        proved = proved && held < lines->count && x.geometry.line == held &&
                 i >= lines->lines[held].first_glyph;
        pack_draw(&k, &x, &r->pack_draws[i]);
    }
    const size_t head = (sizeof(litryn_text_display_chunk) + 15u) / 16u * 16u;
    const size_t style_bytes = b.style_count * sizeof(litryn_text_draw_style);
    const size_t use_bytes = use_count * sizeof(litryn_u64);
    const size_t table_bytes = packer_bytes(&k);
    const size_t cluster_bytes = b.cluster_count * sizeof(litryn_text_display_packed_cluster);
    const size_t draw_bytes = b.draw_count * sizeof(litryn_text_display_packed_draw);
    const size_t bytes = head + style_bytes + use_bytes + table_bytes + cluster_bytes + draw_bytes;
    litryn_text_display_chunk *c = NULL;
    TRY(litryn_allocate(r->records, bytes, _Alignof(litryn_text_display_chunk), (void **)&c));
    *c = (litryn_text_display_chunk){.allocator = r->records, .references = 1, .bytes = bytes};
    unsigned char *at = (unsigned char *)c + head;
    litryn_text_draw_style *ks = (litryn_text_draw_style *)(void *)at;
    if (use_bytes)
    {
        litryn_u64 *kept = (litryn_u64 *)(void *)(at + style_bytes);
        memcpy(kept, r->uses, use_bytes);
        c->uses = kept;
    }
    c->flat_draw_count = b.draw_count;
    c->use_count = use_count;
    c->unlisted = !listed;
    packer_keep(&k, c, at + style_bytes + use_bytes, &r->view);
    litryn_text_display_packed_cluster *kc =
        (litryn_text_display_packed_cluster *)(void *)(at + style_bytes + use_bytes + table_bytes);
    litryn_text_display_packed_draw *kd =
        (litryn_text_display_packed_draw *)(void *)(at + style_bytes + use_bytes + table_bytes +
                                                    cluster_bytes);
    if (cluster_bytes)
    {
        memcpy(kc, r->pack_clusters, cluster_bytes);
    }
    if (draw_bytes)
    {
        memcpy(kd, r->pack_draws, draw_bytes);
    }
    c->ascending = ascending;
    if (proved)
    {
        ++((litryn_text_display_line_chunk *)(void *)lines)->references;
        c->proved = lines;
    }
    if (style_bytes)
    {
        memcpy(ks, r->styles + b.first_style, style_bytes);
    }
    b.chunk = c;
    b.clusters = b.cluster_count ? kc : NULL;
    b.draws = b.draw_count ? kd : NULL;
    b.styles = b.style_count ? ks : NULL;
    *out = b;
    return LITRYN_OK;
}

/* Whether page p's records read through its entry (litryn_text_display_page_cluster, _draw and
 * its styles) are exactly the records capture built for it: what every reader takes. Checked when
 * capture verifies (a carried line's records are then built too). */
static bool reads_back(const litryn_text_display *r, size_t p,
                       const litryn_text_display_page_records *b)
{
    const litryn_glyph_geometry_page *g = &r->view.page_store[p];
    if (b->page != p || b->cluster_count != g->cluster_count || b->draw_count != g->glyph_count ||
        b->first_cluster != g->first_cluster || b->first_draw != g->first_glyph)
    {
        return false;
    }
    for (size_t k = 0; k < b->cluster_count; ++k)
    {
        const litryn_text_display_cluster x = litryn_text_display_page_cluster(b, k);
        if (!same_cluster(&x, &r->clusters[b->first_cluster + k - r->cluster_base]))
        {
            return false;
        }
    }
    for (size_t k = 0; k < b->draw_count; ++k)
    {
        const litryn_text_draw x = litryn_text_display_page_draw(b, k);
        if (!same_draw(&x, &r->draws[b->first_draw + k - r->draw_base]))
        {
            return false;
        }
    }
    for (size_t k = 0; k < b->style_count; ++k)
    {
        if (!draw_style_equal(&b->styles[k], &r->view, &r->styles[b->first_style + k], &r->view))
        {
            return false;
        }
    }
    return true;
}

/* The built records as page chunks; the whole-display arrays go. */
static litryn_result pack(litryn_text_display *r, size_t storage_limit,
                          const litryn_text_display_view *previous, const size_t *reused,
                          bool share)
{
    litryn_text_display_view *d = &r->view;
    /* The page records were counted when capture allocated them; the lines' least numbers are
     * kept where they fit, and are otherwise read again by a display carrying the lines. */
    size_t style_end = 0;
    if (share && d->exact_lines && !d->line_least && d->storage_bytes <= storage_limit &&
        d->exact_lines <= (storage_limit - d->storage_bytes) / sizeof(page_least))
    {
        page_least *kept = NULL;
        TRY(litryn_allocate(r->allocator, d->exact_lines * sizeof(page_least), _Alignof(page_least),
                            (void **)&kept));
        for (size_t li = 0; li < d->exact_lines; ++li)
        {
            kept[li] = line_unread;
        }
        d->line_least = kept;
        d->storage_bytes += d->exact_lines * sizeof(page_least);
    }
    for (size_t p = 0; p < d->page_count; ++p)
    {
        if (p < d->exact_pages && !litryn_text_display_page_exact(d, p))
        {
            /* Pending between exact pages: no records, numbered where its own would stand. */
            const litryn_glyph_geometry_page *g = &d->page_store[p];
            r->pages[p] = (litryn_text_display_page_records){.page = p,
                                                             .first_cluster = g->first_cluster,
                                                             .first_draw = g->first_glyph,
                                                             .first_style = style_end,
                                                             .line = g->first_line,
                                                             .cluster_base = g->first_cluster,
                                                             .draw_base = g->first_glyph,
                                                             .style_base = style_end};
            continue;
        }
        if (p >= d->exact_pages)
        {
            /* Pending: no records, numbered after the exact pages' as a display holding only
             * those would number them. */
            r->pages[p] = (litryn_text_display_page_records){.page = p,
                                                             .first_cluster = d->exact_clusters,
                                                             .first_draw = d->exact_draws,
                                                             .first_style = style_end,
                                                             .line = d->exact_lines,
                                                             .cluster_base = d->exact_clusters,
                                                             .draw_base = d->exact_draws,
                                                             .style_base = style_end};
            continue;
        }
        if (r->pages[p].chunk)
        {
            /* Shared in capture (share_page), its styles numbered by the style pass. */
            litryn_text_display_page_records *b = &r->pages[p];
            REQUIRE(!b->style_count || (b->first_style + b->style_count <= d->draw_style_count &&
                                        b->first_style + 1 >= style_end));
            b->first_style = b->style_count ? b->first_style : style_end;
            b->style_base = b->first_style;
            style_end = b->style_count ? b->first_style + b->style_count : style_end;
            continue;
        }
        /* A page taken whole from the previous display may share its chunk there. */
        const bool taken = share && previous && reused && reused[p] != SIZE_MAX &&
                           reused[p] < previous->page_count;
        TRY(page_chunk(r, p, style_end, taken ? &previous->record_store[reused[p]] : NULL,
                       share ? previous : NULL, &r->pages[p]));
        const litryn_text_display_page_records *b = &r->pages[p];
        REQUIRE(!r->verify || reads_back(r, p, b));
        if (b->style_count)
        {
            REQUIRE(b->first_style + 1 >= style_end); /* Pages share at most their edge style. */
            style_end = b->first_style + b->style_count;
        }
    }
    d->record_store = r->pages;
    carried_release(r);
    litryn_deallocate(r->allocator, r->uses, r->use_room * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    litryn_deallocate(r->allocator, r->use_table, r->use_slots * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    r->uses = r->use_table = NULL;
    r->use_room = r->use_slots = 0;
    pack_release(r);
    litryn_deallocate(r->allocator, r->clusters,
                      r->cluster_window * sizeof(litryn_text_display_cluster),
                      _Alignof(litryn_text_display_cluster));
    litryn_deallocate(r->allocator, r->draws, r->draw_window * sizeof(litryn_text_draw),
                      _Alignof(litryn_text_draw));
    litryn_deallocate(r->allocator, r->styles, d->draw_style_count * sizeof(litryn_text_draw_style),
                      _Alignof(litryn_text_draw_style));
    r->clusters = NULL;
    r->draws = NULL;
    r->styles = NULL;
    return LITRYN_OK;
}

/* Whether line `line` holds logical position `position` (its end included). */
static bool holds(const litryn_glyph_geometry_line *line, size_t position)
{
    return line->logical_start <= position &&
           position - line->logical_start <= line->logical_length;
}

/* The furthest page holding a line at `position`, plus one (0: none), and the first such line on
 * it; with `mark`, each such line's page marked. The composition's lines are in logical order:
 * those holding it are found by binary search, and each names the line placed from it
 * (litryn_glyph_geometry_view.composed_lines). */
static void lines_at(const litryn_line_compose_view *c, const litryn_glyph_geometry_view *g,
                     size_t position, size_t *here, size_t *at, bool *mark, size_t *held)
{
    size_t lo = 0;
    size_t hi = c->line_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_line_compose_line m_at = litryn_line_compose_line_at(c, mid);
        const litryn_line_compose_line *m = &m_at;
        if (m->logical_start + m->logical_length < position)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    *here = *at = *held = 0;
    for (size_t k = lo;
         k < c->line_count && litryn_line_compose_line_at(c, k).logical_start <= position; ++k)
    {
        const size_t l = g->composed_lines[k];
        if (l == SIZE_MAX || !holds(&g->lines[l], position))
        {
            continue;
        }
        const litryn_glyph_geometry_line *line = &g->lines[l];
        ++*held;
        if (mark)
        {
            mark[line->page] = true;
        }
        /* The first line on the furthest page, in the order lines are placed. */
        if (line->page + 1 > *here || (line->page + 1 == *here && l < *at))
        {
            *here = line->page + 1;
            *at = l;
        }
    }
}

/* lines_at's answer read cold, from every line, which a verifying capture compares with it. */
static litryn_result lines_at_checked(const litryn_line_compose_view *c,
                                      const litryn_glyph_geometry_view *g, size_t position,
                                      size_t here, size_t at, size_t held)
{
    size_t cold_here = 0;
    size_t cold_at = 0;
    size_t cold_held = 0;
    for (size_t l = 0; l < g->line_count; ++l)
    {
        const litryn_glyph_geometry_line *line = &g->lines[l];
        if (!holds(line, position))
        {
            continue;
        }
        ++cold_held;
        REQUIRE(line->composition_line < c->line_count &&
                g->composed_lines[line->composition_line] == l);
        if (line->page >= cold_here)
        {
            cold_here = line->page + 1;
            cold_at = l;
        }
    }
    REQUIRE(cold_here == here && cold_held == held && (!here || cold_at == at));
    return LITRYN_OK;
}

/* Pages through the furthest one holding a line at each exact source's logical position
 * (litryn_text_display_request.exact_sources, litryn_text_source_position). With `mark` (page_count
 * flags), the page of each line holding a source is marked (a paragraph's end is also where the
 * next one starts, on the next page perhaps), and where it stands on a page's last line the page
 * after it, which the next key there may reach. */
static litryn_result exact_through_sources(const litryn_text_display_request *q,
                                           const litryn_typesetting_view *shaping,
                                           const litryn_line_compose_view *c,
                                           const litryn_glyph_geometry_view *g, size_t *furthest,
                                           bool *mark)
{
    *furthest = 0;
    if (!q->exact_source_count || !q->exact_pages || (q->exact_pages >= g->page_count && !mark))
    {
        return LITRYN_OK;
    }
    REQUIRE(q->exact_sources && c->line_count == g->composed_line_count &&
            (!c->line_count || g->composed_lines));
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(shaping->itemization, &items));
    for (size_t t = 0; t < q->exact_source_count; ++t)
    {
        size_t position = 0;
        const bool found =
            litryn_text_source_position(&items, q->exact_sources[t], &position, NULL);
        size_t here = 0;
        size_t at = 0;
        if (found)
        {
            size_t held = 0;
            lines_at(c, g, position, &here, &at, mark, &held);
            if (q->verify)
            {
                TRY(lines_at_checked(c, g, position, here, at, held));
            }
        }
        *furthest = here > *furthest ? here : *furthest;
        if (mark && here)
        {
            const litryn_glyph_geometry_page *page = &g->pages[here - 1];
            if (here < g->page_count && at + 1 == page->first_line + page->line_count)
            {
                mark[here] = true;
            }
        }
    }
    return LITRYN_OK;
}

/* Whether page p is taken whole from an exact page of the last display: its records are
 * referenced, not built, so it is exact at no cost. */
static bool taken(const litryn_glyph_geometry_view *g, const litryn_text_display_view *last,
                  size_t p)
{
    return last && g->reused && g->reused[p] != SIZE_MAX &&
           litryn_text_display_page_exact(last, g->reused[p]);
}

/* Whether, after page `from`, a page holding lines is taken whole after the last page not taken:
 * the edit has come back in step before the text's end. */
static bool in_step(const litryn_glyph_geometry_view *g, const litryn_text_display_view *last,
                    size_t from)
{
    size_t changed = g->page_count;
    while (changed > from && taken(g, last, changed - 1))
    {
        --changed;
    }
    for (size_t p = changed; p < g->page_count; ++p)
    {
        if (g->pages[p].line_count)
        {
            return true;
        }
    }
    return false;
}

/* The stop moved past each page taken whole, so an edit that leaves the later pages as they stood
 * leaves none pending (PUBLISHING "Pending pages"). When a page holding lines is taken whole after
 * the last page the edit changed, the edit has come back in step before the text's end: every page
 * is exact at the cost of the changed ones alone, as a whole capture would build them, and none is
 * left for a completion to build again. */
static size_t past_taken(const litryn_glyph_geometry_view *g, const litryn_text_display_view *last,
                         size_t exact)
{
    while (exact < g->page_count && taken(g, last, exact))
    {
        ++exact;
    }
    return in_step(g, last, exact) ? g->page_count : exact;
}

/* The pages a capture of q over g makes exact, and how far its exact sources reach (PUBLISHING
 * "Pending pages"). A prefix: the pages asked for, moved past each page taken whole, then to the
 * exact sources' furthest page, moved past each page taken whole again. A set (exact_set, which
 * `pending` (page_count flags, all clear) is given for): the window, the prefix and the pages
 * asked for, each source's page and the one after it, each page taken whole and each page the
 * geometry has built already (a continued capture's), through the last of which *exact_pages runs,
 * marking the others before it pending. */
static litryn_result stop_at(const litryn_text_display_request *q,
                             const litryn_typesetting_view *shaping,
                             const litryn_line_compose_view *c, const litryn_glyph_geometry_view *g,
                             size_t *exact_pages, size_t *sources_exact, bool *pending)
{
    size_t exact =
        q->exact_pages && q->exact_pages < g->page_count ? q->exact_pages : g->page_count;
    const litryn_text_display_view *last = q->previous ? &q->previous->view : NULL;
    *sources_exact = 0;
    if (pending && q->exact_set && q->exact_pending && q->exact_pages)
    {
        memcpy(pending, q->exact_pending, exact * sizeof(bool));
        *exact_pages = exact;
        return LITRYN_OK;
    }
    if (pending && q->exact_set && q->exact_pages)
    {
        /* Marked exact first, then turned into the pending ones. */
        const size_t from = q->exact_from < exact ? q->exact_from : exact;
        for (size_t p = 0; p < g->page_count && (p < exact || p < q->exact_prefix); ++p)
        {
            pending[p] = p >= from || p < q->exact_prefix;
        }
        for (size_t p = q->asked_from; p < q->asked_end && p < g->page_count; ++p)
        {
            pending[p] = true;
        }
        /* Every page, when the edit has come back in step (past_taken). */
        const bool every = in_step(g, last, 0);
        bool whole = true;
        for (size_t p = 0; p < g->page_count; ++p)
        {
            pending[p] =
                every || pending[p] || taken(g, last, p) || litryn_glyph_geometry_built(g, p);
            whole = whole && pending[p];
        }
        /* The sources are found while a page would be pending, or for a later text's stop. */
        if (!whole || q->sources_read_later)
        {
            TRY(exact_through_sources(q, shaping, c, g, sources_exact, pending));
        }
        size_t bound = 0;
        for (size_t p = 0; p < g->page_count; ++p)
        {
            bound = pending[p] ? p + 1 : bound;
            pending[p] = !pending[p];
        }
        for (size_t p = bound; p < g->page_count; ++p)
        {
            pending[p] = false;
        }
        *exact_pages = bound;
        return LITRYN_OK;
    }
    exact = past_taken(g, last, exact);
    /* The sources are found while a page would be pending, or for a later text's stop. */
    if (exact < g->page_count || q->sources_read_later)
    {
        TRY(exact_through_sources(q, shaping, c, g, sources_exact, NULL));
    }
    *exact_pages = *sources_exact > exact ? past_taken(g, last, *sources_exact) : exact;
    return LITRYN_OK;
}

litryn_result litryn_text_display_stop(void *user, const litryn_glyph_geometry_view *g,
                                       size_t *pages, bool *pending)
{
    const litryn_text_display_request *q = user;
    REQUIRE(q && g && pages);
    *pages = g->page_count;
    if (!q->exact_pages)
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
    size_t sources_exact = 0;
    return stop_at(q, &shaping, &c, g, pages, &sources_exact, pending);
}

/* The source index of the itemization the composition was made from, read while that lives (the
 * display is made from it) and held where it is kept where the display's chunks are
 * (litryn_text_display_view.source_index): what a source position's logical one is read from,
 * the publication's own whatever stores and realizations have made since. */
static litryn_result hold_source_index(litryn_text_display *r, const litryn_line_compose_view *c)
{
    litryn_linebreak_view breaks;
    litryn_typesetting_view shaping;
    TRY(litryn_linebreak_get(c->linebreak, &breaks));
    TRY(litryn_typesetting_get(breaks.typesetting, &shaping));
    const litryn_text_source_index *x = litryn_text_itemization_source_index(shaping.itemization);
    if (litryn_text_source_index_made_with(x, r->records))
    {
        litryn_text_source_index_hold(x);
        r->source_index = r->view.source_index = x;
    }
    return LITRYN_OK;
}

/* The display's own copy of the composition's mappings, each on its composition line, and its
 * text, read through a view of them alone: for a composition another allocator holds. */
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
    return LITRYN_OK;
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
    litryn_line_compose_glyph_reader glyph_reader = litryn_line_compose_read_glyphs(&c);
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
    const bool lanes = g.flow && flow_lanes(&flow);
    if (g.flow)
    {
        COUNT(g.line_count, l.lines, size_t);
        COUNT(g.line_count, l.lines, size_t);
        COUNT(g.line_count, l.lines, litryn_line_box);
    }
    if (lanes)
    {
        COUNT(g.line_count, l.lines, litryn_line_box);
    }
    COUNT(c.display_length, l.bytes, unsigned char);
    COUNT(q->gradients ? q->gradient_count : 0, SIZE_MAX, litryn_gradient);
#undef COUNT
    /* The exact pages' lines, clusters and draws come before every later pending page's; a page
     * the set leaves pending before them (exact_set) holds none of its own. Geometry stopped by the
     * same rules (litryn_text_display_stop) built the pages made exact, and only those. */
    size_t exact = 0;
    size_t sources_exact = 0;
    bool *holes = NULL;
    if (q->exact_set && q->exact_pages && g.page_count)
    {
        TRY(litryn_allocate(a, g.page_count * sizeof(bool), _Alignof(bool), (void **)&holes));
        memset(holes, 0, g.page_count * sizeof(bool));
    }
    litryn_result stopped = stop_at(q, &shaping, &c, &g, &exact, &sources_exact, holes);
    size_t hole_count = 0;
    for (size_t p = 0; stopped == LITRYN_OK && p < exact; ++p)
    {
        const bool hole = holes && holes[p];
        hole_count += hole;
        stopped =
            hole || litryn_glyph_geometry_built(&g, p) ? stopped : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (stopped != LITRYN_OK || !hole_count)
    {
        litryn_deallocate(a, holes, holes ? g.page_count * sizeof(bool) : 0, _Alignof(bool));
        holes = NULL;
        TRY(stopped);
    }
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
        litryn_deallocate(a, holes, holes ? g.page_count * sizeof(bool) : 0, _Alignof(bool));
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
                                        .sources_exact = sources_exact}};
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
    if (g.empty_turn_count)
    {
        COPY(empty_turns, empty_turn_count, litryn_glyph_line_turn, g.empty_turns);
    }
    /* The composition's mappings and text are the display's: read where it holds them when it is
     * kept where the display's chunks are (which outlives the display), else copied. */
    r->composed_view = c;
    r->view.composition = &r->composed_view;
    if (s == LITRYN_OK && litryn_allocator_is_valid(r->records) &&
        litryn_line_compose_same_allocator(composition, r->records))
    {
        r->composed = (litryn_line_compose_result *)(void *)(uintptr_t)composition;
        litryn_line_compose_retain(r->composed);
    }
    else if (s == LITRYN_OK)
    {
        s = copy_composition(r, &c);
    }
    if (s == LITRYN_OK && litryn_allocator_is_valid(r->records))
    {
        s = hold_source_index(r, &c);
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
    const size_t *moved = g.reused_lines;
    const litryn_text_display_view *o = q->previous ? &q->previous->view : NULL;
    r->previous = o;
    r->verify = q->verify;
    r->note_paragraph = q->note_paragraph;
    r->geometry = &g;
    r->compose = &c;
    if (moved && g.line_count)
    {
        /* Kept for the captures, which pass a moved line's records on (PUBLISHING "Proportionate
         * updates"). */
        s = r->view.storage_bytes > l.storage_bytes ||
                    g.line_count > (l.storage_bytes - r->view.storage_bytes) / sizeof(size_t)
                ? LITRYN_ERROR_LIMIT
                : litryn_text_display_copy(a, moved, g.line_count, sizeof(size_t), _Alignof(size_t),
                                           (const void **)&r->view.line_matches);
        if (s != LITRYN_OK)
        {
            litryn_text_display_destroy(r);
            return s;
        }
        r->view.storage_bytes += g.line_count * sizeof(size_t);
    }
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
    /* First the pages shared whole: the clusters and draws are held only for the rest, from the
     * first one's to the last one's (an edit's pages, beside every page it does not change). */
    size_t cluster_end = 0;
    size_t draw_end = 0;
    r->cluster_base = r->view.cluster_count;
    r->draw_base = r->view.draw_count;
    for (size_t p = 0; s == LITRYN_OK && p < exact; ++p)
    {
        const litryn_glyph_geometry_page *page = &g.pages[p];
        if (holes && holes[p])
        {
            continue; /* Pending: no records. */
        }
        if (reused && reused[p] != SIZE_MAX)
        {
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
            if (refused)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                continue;
            }
            r->pages[p] = (litryn_text_display_page_records){0};
        }
        if (page->cluster_count)
        {
            r->cluster_base =
                page->first_cluster < r->cluster_base ? page->first_cluster : r->cluster_base;
            cluster_end = page->first_cluster + page->cluster_count;
        }
        if (page->glyph_count)
        {
            r->draw_base = page->first_glyph < r->draw_base ? page->first_glyph : r->draw_base;
            draw_end = page->first_glyph + page->glyph_count;
        }
    }
    r->cluster_base = cluster_end ? r->cluster_base : 0;
    r->draw_base = draw_end ? r->draw_base : 0;
    /* Moved lines are carried, unbuilt, when the patch from the previous display's composition
     * proves them (line_carried) and their pages may reference its chunks. */
    const litryn_u64 composed_from = q->previous ? q->previous->composition : 0;
    const litryn_line_compose_patch *carry = patch_from(patch, composed_from);
    if (s == LITRYN_OK && moved && share && o && carry && g.line_count)
    {
        r->carry = *carry;
        r->carried_count = g.line_count; /* Each array freed by this length when it was made. */
        s = g.line_count > SIZE_MAX / sizeof(size_t) ? LITRYN_ERROR_LIMIT : LITRYN_OK;
        s = s == LITRYN_OK ? litryn_allocate(r->allocator, g.line_count * sizeof(size_t),
                                             _Alignof(size_t), (void **)&r->carried)
                           : s;
        s = s == LITRYN_OK ? litryn_allocate(r->allocator, g.line_count * sizeof(size_t),
                                             _Alignof(size_t), (void **)&r->carried_style)
                           : s;
        if (s == LITRYN_OK)
        {
            for (size_t li = 0; li < g.line_count; ++li)
            {
                r->carried[li] = SIZE_MAX;
                r->carried_style[li] = 0;
            }
        }
    }
    r->cluster_window = cluster_end - r->cluster_base;
    r->draw_window = draw_end - r->draw_base;
    /* The windows are written line by line as lines are built or taken; a carried line's slots
     * are written only when it is built (materialize), and nothing reads them before. */
    if (s == LITRYN_OK && r->cluster_window)
    {
        s = r->cluster_window > SIZE_MAX / sizeof(litryn_text_display_cluster)
                ? LITRYN_ERROR_LIMIT
                : litryn_allocate(a, r->cluster_window * sizeof(litryn_text_display_cluster),
                                  _Alignof(litryn_text_display_cluster), (void **)&r->clusters);
    }
    if (s == LITRYN_OK && r->draw_window)
    {
        s = r->draw_window > SIZE_MAX / sizeof(litryn_text_draw)
                ? LITRYN_ERROR_LIMIT
                : litryn_allocate(a, r->draw_window * sizeof(litryn_text_draw),
                                  _Alignof(litryn_text_draw), (void **)&r->draws);
    }
    for (size_t p = 0; s == LITRYN_OK && p < exact; ++p)
    {
        const litryn_glyph_geometry_page *page = &g.pages[p];
        if (r->pages[p].chunk || (holes && holes[p]))
        {
            continue; /* Shared above, or pending. */
        }
        if (reused && reused[p] != SIZE_MAX)
        {
            s = take_page(r, &g, &c, o, p, reused[p]);
            continue;
        }
        for (size_t li = page->first_line; moved && li < page->first_line + page->line_count; ++li)
        {
            if (moved[li] != SIZE_MAX)
            {
                if (q->signer && o && o->line_signature_ends && r->carried &&
                    line_carried(r, &g, o, li, moved[li]))
                {
                    r->carried[li] = moved[li];
                    if (!q->verify)
                    {
                        continue;
                    }
                }
                s = q->signer && o && o->line_signature_ends
                        ? take_line(r, &g, &c, o, li, moved[li])
                        : LITRYN_ERROR_INVALID_ARGUMENT;
                if (s != LITRYN_OK)
                {
                    break;
                }
            }
        }
        for (size_t li = page->first_line;
             s == LITRYN_OK && li < page->first_line + page->line_count; ++li)
        {
            const litryn_glyph_geometry_line *line = &g.lines[li];
            if (moved && moved[li] != SIZE_MAX)
            {
                continue; /* Taken above. */
            }
            const size_t held =
                line->cluster_count
                    ? litryn_glyph_geometry_cluster_index(&g, li, line->first_cluster)
                    : 0;
            litryn_line_compose_reader read = litryn_line_compose_read(&c);
            for (size_t i = line->first_cluster; i < line->first_cluster + line->cluster_count; ++i)
            {
                const litryn_line_compose_cluster k = litryn_line_compose_read_cluster(
                    &read, g.clusters[held + (i - line->first_cluster)].source_cluster);
                r->clusters[i - r->cluster_base] = (litryn_text_display_cluster){
                    .geometry = g.clusters[held + (i - line->first_cluster)],
                    .logical_start = k.logical_start,
                    .logical_length = k.logical_length,
                    .first_mapping = k.first_mapping,
                    .mapping_count = k.mapping_count,
                    .text_start = k.display_start,
                    .text_length = k.display_length,
                    .level = litryn_line_compose_run_at(&c, k.run).record->level,
                    .direction = litryn_line_compose_run_at(&c, k.run).record->direction};
            }
        }
    }
    if (s != LITRYN_OK)
    {
        litryn_text_display_destroy(r);
        return s;
    }
    /* Two passes: count where the style changes from one draw to the next, then keep each once. A
     * page or line taken from the previous display keeps its draws' styles. */
    for (unsigned pass = 0; pass < 2; ++pass)
    {
        litryn_text_draw_style previous = {0};
        size_t styles = 0;
        for (size_t li = 0; li < exact_lines; ++li)
        {
            const litryn_glyph_geometry_line *line = &g.lines[li];
            const litryn_glyph_geometry_page *page = &g.pages[line->page];
            litryn_text_display_page_records *shared = &r->pages[line->page];
            if (holes && holes[line->page])
            {
                continue; /* Pending: no draws. */
            }
            if (shared->chunk)
            {
                /* A shared page's styles are its chunk's, in order: the first merges into the
                 * last one before it when equal, as numbering glyph by glyph would. */
                if (li != page->first_line || !shared->style_count)
                {
                    continue;
                }
                const bool merged =
                    styles && draw_style_equal(&shared->styles[0], &r->view, &previous, &r->view);
                shared->first_style = shared->style_base = styles - (merged ? 1u : 0u);
                for (size_t k = merged ? 1u : 0u; k < shared->style_count; ++k)
                {
                    if (pass)
                    {
                        r->styles[styles] = shared->styles[k];
                    }
                    ++styles;
                }
                previous = shared->styles[shared->style_count - 1];
                continue;
            }
            if (o && unbuilt(r, li) && line->glyph_count)
            {
                /* Carried: its styles are its line's, numbered as glyph by glyph they would be:
                 * the first merges into the last one before it when equal, each later one is
                 * new as it was. */
                const litryn_glyph_geometry_line was =
                    litryn_text_display_line_at(o, r->carried[li]);
                const litryn_text_display_page_records *at = &o->record_store[was.page];
                const size_t first =
                    litryn_text_display_page_draw(at, was.first_glyph - at->first_draw).style;
                const size_t end = litryn_text_display_page_draw(
                                       at, was.first_glyph + was.glyph_count - 1 - at->first_draw)
                                       .style +
                                   1;
                bool kept = first >= at->first_style && end > first &&
                            end - at->first_style <= at->style_count;
                for (size_t k = first; kept && k + 1 < end; ++k)
                {
                    kept = !draw_style_equal(&at->styles[k + 1 - at->first_style], &r->view,
                                             &at->styles[k - at->first_style], &r->view);
                }
                if (kept)
                {
                    const litryn_text_draw_style *own = &at->styles[first - at->first_style];
                    const bool merged =
                        styles && draw_style_equal(own, &r->view, &previous, &r->view);
                    r->carried_style[li] = styles - (merged ? 1u : 0u) - first;
                    for (size_t k = first + (merged ? 1u : 0u); k < end; ++k)
                    {
                        if (pass)
                        {
                            r->styles[styles] = at->styles[k - at->first_style];
                        }
                        ++styles;
                    }
                    previous = at->styles[end - 1 - at->first_style];
                    continue;
                }
                /* Numbered otherwise: built, and numbered glyph by glyph below. */
                s = take_line(r, &g, &c, o, li, r->carried[li]);
                if (s != LITRYN_OK)
                {
                    litryn_text_display_destroy(r);
                    return s;
                }
                r->carried[li] = SIZE_MAX;
            }
            /* The previous display's glyph each of this line's stands for, when taken from it:
             * from a matched page at the same place in it, or from a moved line. */
            size_t from = SIZE_MAX;
            const litryn_text_display_page_records *taken = NULL;
            if (o && reused && reused[line->page] != SIZE_MAX)
            {
                from = o->page_store[reused[line->page]].first_glyph +
                       (line->first_glyph - page->first_glyph);
                taken = &o->record_store[reused[line->page]];
            }
            else if (o && moved && moved[li] != SIZE_MAX)
            {
                from = litryn_text_display_line_at(o, moved[li]).first_glyph;
                taken = &o->record_store[litryn_text_display_line_page(o, moved[li])];
            }
            const bool was = from != SIZE_MAX;
            /* Where a built line's glyphs are held. */
            const size_t held = !was && line->glyph_count
                                    ? litryn_glyph_geometry_glyph_index(&g, li, line->first_glyph)
                                    : 0;
            litryn_line_compose_reader read = litryn_line_compose_read(&c);
            for (size_t i = line->first_glyph; i < line->first_glyph + line->glyph_count; ++i)
            {
                litryn_text_draw_style style;
                if (was)
                {
                    /* Read through the page it was taken from: no search per glyph. */
                    const litryn_text_draw before = litryn_text_display_page_draw(
                        taken, from + (i - line->first_glyph) - taken->first_draw);
                    style = taken->styles[before.style - taken->first_style];
                }
                else
                {
                    const litryn_line_compose_cluster source = litryn_line_compose_read_cluster(
                        &read, g.glyphs[held + (i - line->first_glyph)].source_cluster);
                    const litryn_line_compose_run *run =
                        litryn_line_compose_run_at(&c, source.run).record;
                    const litryn_text_display_color colored =
                        q->color_count ? cluster_color(q, &source) : (litryn_text_display_color){0};
                    style = (litryn_text_draw_style){.size = run->key.size,
                                                     .units_per_em = run->units_per_em,
                                                     .color = colored.color,
                                                     .ink = colored.ink,
                                                     .gradient = colored.gradient};
                    s = colored.gradient > r->view.gradient_count
                            ? LITRYN_ERROR_INVALID_ARGUMENT
                            : stroke_style(q->stroke_count ? cluster_stroke(q, &source) : NULL,
                                           &style);
                    if (s != LITRYN_OK)
                    {
                        litryn_text_display_destroy(r);
                        return s;
                    }
                    const litryn_u32 flags =
                        litryn_line_compose_read_glyph(
                            &glyph_reader, g.glyphs[held + (i - line->first_glyph)].source_glyph)
                            .flags;
                    if (run->object && (flags & LITRYN_TYPESETTING_GLYPH_MATH))
                    {
                        /* A maths glyph at its level's size: a percent of its run's, exact. */
                        s = math_size(run->key.size,
                                      flags >> LITRYN_TYPESETTING_GLYPH_PERCENT_SHIFT & 0xFFu,
                                      &style.size);
                        if (s != LITRYN_OK)
                        {
                            litryn_text_display_destroy(r);
                            return s;
                        }
                    }
                    if (!(run->object && (flags & LITRYN_TYPESETTING_GLYPH_MATH)))
                    {
                        s = glyph_lean(&run->key, style.lean);
                        if (s != LITRYN_OK)
                        {
                            litryn_text_display_destroy(r);
                            return s;
                        }
                    }
                    if (g.turns)
                    {
                        const litryn_glyph_turn *t = &g.turns[held + (i - line->first_glyph)];
                        memcpy(style.axes, t->axes, sizeof(style.axes));
                        style.place[0] = t->place[0];
                        style.place[1] = t->place[1];
                        style.anchor[0] = t->anchor[0];
                        style.anchor[1] = t->anchor[1];
                    }
                    s = litryn_layout_from_length(style.size, &style.materialized_size);
                    if (s != LITRYN_OK)
                    {
                        litryn_text_display_destroy(r);
                        return s;
                    }
                }
                if (!styles || !draw_style_equal(&style, &r->view, &previous, &r->view))
                {
                    if (pass)
                    {
                        r->styles[styles] = style;
                    }
                    ++styles;
                    previous = style;
                }
                if (pass)
                {
                    litryn_text_draw *draw = r->draws + (i - r->draw_base);
                    if (!was)
                    {
                        draw->geometry = g.glyphs[held + (i - line->first_glyph)];
                    }
                    draw->style = (litryn_u32)(styles - 1);
                }
            }
            if (pass && taken && r->carried && r->carried[li] != SIZE_MAX && line->glyph_count)
            {
                /* Carried and built (verify): the difference its numbering gave. */
                const litryn_text_draw before =
                    litryn_text_display_page_draw(taken, from - taken->first_draw);
                r->carried_style[li] =
                    r->draws[line->first_glyph - r->draw_base].style - (size_t)before.style;
            }
        }
        if (!pass)
        {
            if (styles > UINT32_MAX || r->view.storage_bytes > l.storage_bytes ||
                styles > (l.storage_bytes - r->view.storage_bytes) / sizeof(litryn_text_draw_style))
            {
                litryn_text_display_destroy(r);
                return LITRYN_ERROR_LIMIT;
            }
            r->view.draw_style_count = styles;
            s = litryn_text_display_copy(a, NULL, styles, sizeof(litryn_text_draw_style),
                                         _Alignof(litryn_text_draw_style),
                                         (const void **)&r->styles);
            if (s != LITRYN_OK)
            {
                litryn_text_display_destroy(r);
                return s;
            }
            r->view.storage_bytes += styles * sizeof(litryn_text_draw_style);
        }
    }
    if (s == LITRYN_OK && q->signer && o)
    {
        s = match_built(r, q->signer, &g, &c, o, moved, reused, l.storage_bytes);
    }
    s = s == LITRYN_OK ? (g.flow ? frame_paper(r, &model) : paper(r, q->page)) : s;
    s = s == LITRYN_OK ? place_lines(r, &g, g.flow ? &flow : NULL, lanes, q->signer, o) : s;
    s = s == LITRYN_OK && r->verify ? lines_found_by_composition(r) : s;
    s = s == LITRYN_OK && !g.flow ? paper_pages(r, reused) : s;
    s = s == LITRYN_OK && g.flow ? rank_exact_lines(r) : s;
    if (s == LITRYN_OK)
    {
        s = strike_rules(r, &c, q, l.storage_bytes, reused, &g);
    }
    if (s == LITRYN_OK && q->signer)
    {
        s = adopt(r, q->signer, l.storage_bytes);
    }
    if (s == LITRYN_OK)
    {
        pend(r, &g);
        s = pack(r, l.storage_bytes, o, reused, litryn_allocator_is_valid(q->records));
    }
    if (s != LITRYN_OK)
    {
        litryn_text_display_destroy(r);
        return s;
    }
    r->composition = patch[0].stamp;
    r->geometry = NULL;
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
        if (!litryn_text_display_text_is(b, bt, x, n))
        {
            return false;
        }
        at += n;
        bt += n;
        length -= n;
    }
    return true;
}

typedef struct page_bases
{
    size_t page, line, cluster, glyph, logical, paragraph, composition, input, source_cluster,
        source_glyph, mapping, text;
} page_bases;

static page_bases bases(const litryn_text_display_view *d, size_t p)
{
    const litryn_glyph_geometry_page *g = &d->page_store[p];
    page_bases b = {
        .page = p, .line = g->first_line, .cluster = g->first_cluster, .glyph = g->first_glyph};
    if (g->line_count)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(d, g->first_line);
        b.logical = l.logical_start;
        b.paragraph = l.paragraph;
        b.composition = l.composition_line;
        b.input = l.input_line;
    }
    if (g->cluster_count)
    {
        const litryn_text_display_cluster c =
            litryn_text_display_page_cluster(&d->record_store[p], 0);
        b.source_cluster = c.geometry.source_cluster;
        b.mapping = c.first_mapping;
        b.text = c.text_start;
    }
    if (g->glyph_count)
    {
        b.source_glyph =
            litryn_text_display_page_draw(&d->record_store[p], 0).geometry.source_glyph;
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

static bool lines_equal(const litryn_glyph_geometry_line *x, page_bases a,
                        const litryn_glyph_geometry_line *y, page_bases b)
{
    return x->input_line - a.input == y->input_line - b.input &&
           x->composition_line - a.composition == y->composition_line - b.composition &&
           x->page - a.page == y->page - b.page &&
           x->paragraph - a.paragraph == y->paragraph - b.paragraph &&
           x->logical_start - a.logical == y->logical_start - b.logical &&
           x->logical_length == y->logical_length && x->block_start == y->block_start &&
           x->baseline == y->baseline && x->block_end == y->block_end &&
           x->logical_inline_advance == y->logical_inline_advance &&
           x->optical_inline_advance == y->optical_inline_advance &&
           x->inline_origin == y->inline_origin && x->left_protrusion == y->left_protrusion &&
           x->right_protrusion == y->right_protrusion && x->left_source == y->left_source &&
           x->right_source == y->right_source && x->turned == y->turned &&
           x->turn_measure == y->turn_measure && x->right_to_left == y->right_to_left &&
           x->nudge[0] == y->nudge[0] && x->nudge[1] == y->nudge[1] &&
           x->first_cluster - a.cluster == y->first_cluster - b.cluster &&
           x->cluster_count == y->cluster_count &&
           x->first_glyph - a.glyph == y->first_glyph - b.glyph && x->glyph_count == y->glyph_count;
}

static bool clusters_equal(const litryn_text_display_cluster *x, page_bases a,
                           const litryn_text_display_cluster *y, page_bases b)
{
    const litryn_glyph_geometry_cluster *p = &x->geometry;
    const litryn_glyph_geometry_cluster *q = &y->geometry;
    return p->source_cluster - a.source_cluster == q->source_cluster - b.source_cluster &&
           p->page - a.page == q->page - b.page && p->line - a.line == q->line - b.line &&
           p->visual_ordinal == q->visual_ordinal && p->inline_start == q->inline_start &&
           p->shape_advance == q->shape_advance && p->word_space_delta == q->word_space_delta &&
           p->math_glue_delta == q->math_glue_delta && p->tracking_delta == q->tracking_delta &&
           p->fixed_tracking == q->fixed_tracking &&
           p->desired_word_space == q->desired_word_space &&
           p->desired_letter_spacing == q->desired_letter_spacing &&
           p->inline_end == q->inline_end && p->suppressed == q->suppressed &&
           p->display_empty == q->display_empty &&
           p->first_glyph - a.glyph == q->first_glyph - b.glyph &&
           p->glyph_count == q->glyph_count &&
           x->logical_start - a.logical == y->logical_start - b.logical &&
           x->logical_length == y->logical_length &&
           x->first_mapping - a.mapping == y->first_mapping - b.mapping &&
           x->mapping_count == y->mapping_count &&
           x->text_start - a.text == y->text_start - b.text && x->text_length == y->text_length &&
           x->level == y->level && x->direction == y->direction;
}

static bool styles_equal(const litryn_text_display_view *da, size_t x,
                         const litryn_text_display_view *db, size_t y)
{
    const litryn_text_draw_style a = litryn_text_display_style_at(da, x);
    const litryn_text_draw_style b = litryn_text_display_style_at(db, y);
    return draw_style_equal(&a, da, &b, db);
}

static bool draws_equal(const litryn_text_display_view *da, const litryn_text_draw *x, page_bases a,
                        const litryn_text_display_view *db, const litryn_text_draw *y, page_bases b)
{
    const litryn_glyph_geometry_glyph *p = &x->geometry;
    const litryn_glyph_geometry_glyph *q = &y->geometry;
    return p->source_glyph - a.source_glyph == q->source_glyph - b.source_glyph &&
           p->source_cluster - a.source_cluster == q->source_cluster - b.source_cluster &&
           p->page - a.page == q->page - b.page && p->line - a.line == q->line - b.line &&
           p->cluster - a.cluster == q->cluster - b.cluster && p->glyph == q->glyph &&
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
        if (!lines_equal(&xa, a, &xb, b))
        {
            return LITRYN_OK;
        }
        if (da->framed)
        {
            litryn_line_box x = litryn_text_display_line_box(da, la);
            litryn_line_box y = litryn_text_display_line_box(db, lb);
            if (x.page - pa != y.page - pb ||
                (ranks ? x.order != ranks[lb] : x.order - a.input != y.order - b.input))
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
        if (!clusters_equal(x, a, y, b) ||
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
                m.display_start - a.text != n.display_start - b.text ||
                m.display_length != n.display_length || m.origin != n.origin ||
                m.logical_start - a.logical != n.logical_start - b.logical ||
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
        if (!draws_equal(da, &xd, a, db, &yd, b))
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
