#include "driver_rows.h"
#include "text_display_internal.h"
#include <string.h>

/* What a page holds of its own (litryn_text_display_page_records): its pieces, then its styles and
 * its glyph uses, in one allocation. It holds each piece's run and the lines its pieces stand on.
 * Only the count of its holders changes once it is built. */
struct litryn_text_display_chunk
{
    litryn_allocator allocator;
    size_t references, bytes, piece_count;
    const litryn_text_display_line_chunk *lines;
    litryn_u64 held[];
};

/* Scratch reused across pages to build pieces, merge styles and collect glyph uses. */
typedef struct page_scratch
{
    litryn_vector pieces, styles;
    litryn_run_uses uses;
} page_scratch;

struct litryn_text_display
{
    litryn_allocator allocator;
    litryn_font_resources *resources;
    litryn_text_display_view view;
    litryn_edit_list changes; /* The view's page_changes. */
    litryn_vector origins;    /* The view's. */
    litryn_stop_table stops;  /* The lists its gradients' stops are held in (view.stops). */
    const litryn_text_itemization *input;    /* Live frame-construction association. */
    page_scratch scratch;                    /* While capturing. */
    litryn_text_display_page_records *pages; /* view.record_store */
    litryn_allocator records;                /* The chunks' allocator. */
    /* The stamp of the composition this display was captured from (litryn_line_compose_patch),
     * zero none: the next capture carries a page over when its composition patched this one. */
    litryn_u64 composition;
    bool verify;
    litryn_record_ids *ids; /* The request's. */
    const litryn_line_compose_view *compose;
    litryn_text_display_page_lines *lines; /* view.page_lines */
    litryn_blocks reaches;                 /* view.paragraph_reaches */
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
};

/* The lines follow the header in the same allocation. */
static size_t line_chunk_align(void)
{
    const size_t a = _Alignof(litryn_text_display_line_chunk);
    return _Alignof(litryn_glyph_geometry_line) > a ? _Alignof(litryn_glyph_geometry_line) : a;
}

static void line_chunk_release(const litryn_text_display_line_chunk *k)
{
    if (k)
    {
        /* Only the count changes after a chunk is built; its lines never do. */
        litryn_text_display_line_chunk *m = (litryn_text_display_line_chunk *)(void *)k;
        if (!--m->references)
        {
            if (m->columns)
            {
                litryn_deallocate(m->allocator, (void *)m->columns, m->count * sizeof(*m->columns),
                                  _Alignof(litryn_line_box));
            }
            litryn_page_line_boxes_drop(m->box_chunk);
            litryn_deallocate(m->allocator, (void *)m->turns, m->turn_count * sizeof(*m->turns),
                              _Alignof(litryn_glyph_line_turn));
            litryn_deallocate(m->allocator, m, m->bytes, line_chunk_align());
        }
    }
}

static void line_chunk_hold(const litryn_text_display_line_chunk *k)
{
    ++((litryn_text_display_line_chunk *)(void *)k)->references;
}

static void chunk_hold(const litryn_text_display_chunk *c)
{
    ++((litryn_text_display_chunk *)(void *)c)->references;
}

static const litryn_text_display_piece *chunk_pieces(const litryn_text_display_chunk *c)
{
    return (const litryn_text_display_piece *)(const void *)c->held;
}

static void chunk_release(const litryn_text_display_chunk *c)
{
    litryn_text_display_chunk *m = (litryn_text_display_chunk *)(void *)c;
    if (m && !--m->references)
    {
        for (size_t i = 0; i < m->piece_count; ++i)
        {
            litryn_run_record_drop(chunk_pieces(m)[i].run);
        }
        line_chunk_release(m->lines);
        litryn_deallocate(m->allocator, m, m->bytes, _Alignof(litryn_text_display_chunk));
    }
}

static bool range(size_t a, size_t n, size_t total)
{
    return a <= total && n <= total - a;
}

/* The composition the glyph geometry read, and its view. */
static litryn_result composed(const litryn_glyph_geometry_view *g, litryn_line_compose_view *c,
                              const litryn_line_compose_result **result)
{
    litryn_margin_protrusion_view m;
    litryn_tracking_view t;
    litryn_font_expansion_view e;
    litryn_justification_view j;
    TRY(litryn_margin_protrusion_get(g->geometry->by.protrusion, &m));
    TRY(litryn_tracking_get(m.tracking, &t));
    TRY(litryn_font_expansion_get(t.expansion, &e));
    TRY(litryn_justification_get(e.justification, &j));
    if (result)
    {
        *result = j.composition;
    }
    return litryn_line_compose_get(j.composition, c);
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
        const bool kept = page->held || !litryn_glyph_geometry_built(g, p);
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
            /* Its records were checked as they were made (litryn_run_record_make). */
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

/* Whether gradient a of view va and gradient b of view vb fill alike: none, or the same index
 * naming equal gradients in each view's table. */
static bool index_same(litryn_u32 a, const litryn_text_display_view *va, litryn_u32 b,
                       const litryn_text_display_view *vb)
{
    return a == b && (!a || (va && vb && a <= va->gradient_count && b <= vb->gradient_count &&
                             (va->gradients == vb->gradients ||
                              litryn_stop_table_gradient_equal(va->stops, &va->gradients[a - 1],
                                                               vb->stops, &vb->gradients[b - 1]))));
}

/* Whether style a of view va and style b of view vb draw alike. */
static bool draw_style_equal(const litryn_text_draw_style *a, const litryn_text_display_view *va,
                             const litryn_text_draw_style *b, const litryn_text_display_view *vb)
{
    return index_same(a->gradient, va, b->gradient, vb) && litryn_text_draw_style_alike(a, b);
}

const litryn_text_display_view *litryn_text_display_view_of(const litryn_text_display *r)
{
    return &r->view;
}

/* `count` items of `width` bytes at `src` copied into new memory (NULL with none); src NULL:
 * zeroed. */
static litryn_result copy_array(litryn_allocator a, const void *src, size_t count, size_t width,
                                size_t align, const void **out)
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
    FREE(gradients, gradient_count, litryn_gradient);
    litryn_stop_table_destroy(&r->stops);
    litryn_edit_list_destroy(&r->changes);
    litryn_vector_destroy(&r->origins);
    FREE(placed, placed_count, litryn_glyph_placed_range);
    if (r->view.placed_order)
    {
        FREE(placed_order, placed_count, size_t);
    }
    FREE(reaches, reach_count, litryn_glyph_text_reach);
    litryn_blocks_destroy(&r->reaches);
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

/* A framed page shares its line boxes with inspection and editing. */
static litryn_result line_chunk_make(litryn_allocator a, size_t count, bool framed,
                                     litryn_text_display_line_chunk **out)
{
    const size_t align = line_chunk_align();
    const size_t line_at = (sizeof(litryn_text_display_line_chunk) + align - 1) / align * align;
    REQUIRE(count <= (SIZE_MAX - line_at) / sizeof(litryn_glyph_geometry_line));
    const size_t bytes = line_at + count * sizeof(litryn_glyph_geometry_line);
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
        .box_chunk = box_chunk};
    *out = k;
    return LITRYN_OK;
}

/* The line box is also the column on most pages. Only a page where
 * the two differ needs separate column boxes. */
static litryn_result store_column(litryn_text_display_line_chunk *k, size_t i,
                                  litryn_line_box column)
{
    if (!k->columns)
    {
        if (litryn_line_box_equal(k->boxes[i], column))
        {
            return LITRYN_OK;
        }
        REQUIRE(k->count <= SIZE_MAX / sizeof(column));
        void *memory = NULL;
        TRY(litryn_allocate(k->allocator, k->count * sizeof(column), _Alignof(litryn_line_box),
                            &memory));
        if (i)
        {
            memcpy(memory, k->boxes, i * sizeof(column));
        }
        k->columns = memory;
    }
    ((litryn_line_box *)k->columns)[i] = column;
    return LITRYN_OK;
}

/* A page's turns (litryn_text_display_line_chunk.turns), its first line `first`, from `turns`. */
static litryn_result store_turns(litryn_text_display_line_chunk *k,
                                 const litryn_glyph_line_turn *turns, size_t count, size_t first)
{
    const size_t from = litryn_glyph_line_turn_from(turns, count, first);
    const size_t to = litryn_glyph_line_turn_from(turns, count, first + k->count);
    if (from == to)
    {
        return LITRYN_OK;
    }
    void *memory = NULL;
    TRY(litryn_allocate(k->allocator, (to - from) * sizeof(*turns),
                        _Alignof(litryn_glyph_line_turn), &memory));
    litryn_glyph_line_turn *own = memory;
    for (size_t i = from; i < to; ++i)
    {
        own[i - from] = turns[i];
        own[i - from].line -= first;
    }
    k->turns = own;
    k->turn_count = to - from;
    return LITRYN_OK;
}

static bool turn_equal(const litryn_glyph_turn *x, const litryn_glyph_turn *y)
{
    return !memcmp(x->axes, y->axes, sizeof(x->axes)) &&
           !memcmp(x->place, y->place, sizeof(x->place)) &&
           !memcmp(x->anchor, y->anchor, sizeof(x->anchor));
}

/* Whether two line chunks hold equal lines and boxes. */
static bool line_chunks_equal(const litryn_text_display_line_chunk *a,
                              const litryn_text_display_line_chunk *b, bool counted)
{
    if (a->count != b->count || !a->boxes != !b->boxes || !a->columns != !b->columns ||
        (counted && a->turn_count != b->turn_count))
    {
        return false;
    }
    for (size_t i = 0; counted && i < a->turn_count; ++i)
    {
        if (a->turns[i].line != b->turns[i].line ||
            !turn_equal(&a->turns[i].turn, &b->turns[i].turn))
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
            (a->boxes && !litryn_line_box_equal(a->boxes[i], b->boxes[i])) ||
            (a->columns && !litryn_line_box_equal(a->columns[i], b->columns[i])))
        {
            return false;
        }
    }
    return true;
}

/* Page p's lines from geometry, each placed on its paper (translated onto its page, or a frame's
 * line, with its box), every number relative to its flow's first line there or to the page's
 * (litryn_text_display_page_lines). `was`: the previous display's of a page geometry built no glyph
 * of, taken from there, whose turns are these (NULL: geometry's). */
static litryn_result build_lines(const litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                 const litryn_publishing_flow_view *flow,
                                 litryn_publishing_flow_lines *flow_lines, size_t p,
                                 litryn_text_display_line_chunk **out)
{
    const litryn_glyph_geometry_page *page = &g->pages[p];
    const litryn_page_box *box = &r->view.page_boxes[p];
    litryn_text_display_line_chunk *k = NULL;
    TRY(line_chunk_make(litryn_allocator_is_valid(r->records) ? r->records : r->allocator,
                        page->line_count, flow != NULL, &k));
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)k->lines;
    litryn_line_box *boxes = (litryn_line_box *)k->boxes;
    /* Of each flow, its first line there and the lines read. */
    litryn_glyph_geometry_line base[LITRYN_PAGE_FLOWS] = {{0}};
    size_t read[LITRYN_PAGE_FLOWS] = {0};
    k->counted = litryn_glyph_geometry_built(g, p);
    k->in_order = true;
    litryn_result s = store_turns(k, g->empty_turns, g->empty_turn_count, page->first_line);
    size_t turns = 0;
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
        turns += l.turned && !l.cluster_count;
        const size_t at = read[l.flow]++;
        if (!at)
        {
            base[l.flow] = l;
        }
        const litryn_glyph_geometry_line *from = &base[l.flow];
        if (flow)
        {
            litryn_line_box column;
            s = litryn_text_display_frame_line_box(flow, flow_lines, &l, &boxes[i],
                                                   flow->lanes ? &column : NULL);
            if (s != LITRYN_OK)
            {
                break;
            }
            if (l.turned)
            {
                path_line_column(&boxes[i], flow->lanes ? &column : NULL);
            }
            boxes[i].page = l.flow;
            boxes[i].order -= from->input_line;
            if (flow->lanes)
            {
                column.page = l.flow;
                column.order -= from->input_line;
                s = store_column(k, i, column);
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
    s = s == LITRYN_OK && k->counted && k->turn_count != turns ? LITRYN_ERROR_INVALID_ARGUMENT : s;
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
    return litryn_allocator_is_valid(r->records) && litryn_allocator_same(made, r->records);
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

/* Page p's lines (one or more): the previous display's of a page geometry holds
 * (litryn_text_display_prior_pages), where it placed them again all the same (its verify) only when
 * built equal; else built. */
static litryn_result hold_lines(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                const litryn_publishing_flow_view *flow,
                                litryn_publishing_flow_lines *flow_lines,
                                const litryn_text_display_view *o, size_t p)
{
    litryn_text_display_page_lines *e = &r->lines[p];
    const litryn_text_display_line_chunk *was =
        g->pages[p].held && o && o->page_lines && p < o->page_count ? o->page_lines[p].chunk : NULL;
    REQUIRE(!g->pages[p].held ||
            (was && was->count == g->pages[p].line_count && kept_with(r, was->allocator)));
    if (was && !(r->verify && litryn_glyph_geometry_page_placed(g, p)))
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
                                 const litryn_publishing_flow_view *flow,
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
        const bool stands = page->held || litryn_glyph_geometry_page_placed(g, p);
        REQUIRE(stands || e->pending);
        TRY(stands ? hold_lines(r, g, flow, flow ? &flow_lines : NULL, o, p) : LITRYN_OK);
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

/* Under verify each line is found from its composition line. */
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

/* How many lines of each flow exact page p has, and whether each is the composition's line as far
 * after its flow's first one there. */
static bool page_in_order(const litryn_text_display *r, size_t p, size_t count[LITRYN_PAGE_FLOWS])
{
    const litryn_text_display_line_chunk *chunk = r->lines[p].chunk;
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        count[f] = chunk ? chunk->flows[f].count : 0;
    }
    return !chunk || chunk->in_order;
}

/* The exact pages' lines of a stopped display in reading order (PUBLISHING "Pending pages"). A line
 * of a pending page may be read before an exact one: a note set at an exact page's foot is read
 * after its paragraph, which runs on to a pending page. Each exact page's line's order is then its
 * rank among those of all of them, so that they are [0, n) for n lines in the same order, as every
 * reader of a stopped display's lines requires. */
static litryn_result rank_exact_lines(litryn_text_display *r)
{
    const litryn_text_display_view *d = &r->view;
    const size_t lines = d->line_count;
    /* Where each flow's lines follow one another in order, page after page, and all of a flow come
     * before the next one's, a line's rank counts lines alone: one difference for each flow of a
     * page. */
    bool numbered = true;
    size_t held[LITRYN_PAGE_FLOWS] = {0};
    size_t next = 0; /* The least number the next line may have. */
    for (size_t f = 0; numbered && f < LITRYN_PAGE_FLOWS; ++f)
    {
        for (size_t p = 0; p < d->exact_pages; ++p)
        {
            if (!litryn_text_display_page_exact(d, p))
            {
                continue;
            }
            size_t count[LITRYN_PAGE_FLOWS];
            numbered &=
                page_in_order(r, p, count) && (!count[f] || r->lines[p].from[f].line >= next);
            next = count[f] ? r->lines[p].from[f].line + count[f] : next;
            held[f] += count[f];
        }
    }
    if (numbered)
    {
        size_t at[LITRYN_PAGE_FLOWS]; /* The rank of a flow's next line. */
        size_t rank = 0;
        for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
        {
            at[f] = rank;
            rank += held[f];
        }
        for (size_t p = 0; p < d->exact_pages; ++p)
        {
            if (!litryn_text_display_page_exact(d, p))
            {
                continue;
            }
            size_t count[LITRYN_PAGE_FLOWS];
            (void)page_in_order(r, p, count);
            for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
            {
                r->lines[p].from[f].order = count[f] ? at[f] : 0;
                at[f] += count[f];
            }
        }
        return LITRYN_OK;
    }
    size_t exact = 0;
    for (size_t p = 0; p < d->exact_pages; ++p)
    {
        exact += litryn_text_display_page_exact(d, p) ? d->page_store[p].line_count : 0;
    }
    bool read = true;
    for (size_t i = 0; i < d->exact_lines; ++i)
    {
        if (litryn_text_display_line_exact(d, i))
        {
            const size_t order = litryn_text_display_line_box(d, i).order;
            REQUIRE(order < lines);
            read &= order < exact;
        }
    }
    if (read)
    {
        return LITRYN_OK;
    }
    REQUIRE(lines <= SIZE_MAX / sizeof(size_t));
    size_t *rank = NULL; /* Of each order: 1 for an exact line's, then how many of those precede. */
    TRY(litryn_allocate(r->allocator, lines * sizeof(size_t), _Alignof(size_t), (void **)&rank));
    litryn_result s = litryn_allocate(r->allocator, d->exact_lines * sizeof(size_t),
                                      _Alignof(size_t), (void **)&r->ranked);
    if (s != LITRYN_OK)
    {
        litryn_deallocate(r->allocator, rank, lines * sizeof(size_t), _Alignof(size_t));
        return s;
    }
    memset(rank, 0, lines * sizeof(size_t));
    for (size_t i = 0; i < d->exact_lines; ++i)
    {
        if (litryn_text_display_line_exact(d, i))
        {
            rank[litryn_text_display_line_box(d, i).order] = 1;
        }
    }
    for (size_t order = 0, now = 0; order < lines; ++order)
    {
        const size_t one = rank[order];
        rank[order] = now;
        now += one;
    }
    for (size_t i = 0; i < d->exact_lines; ++i)
    {
        const size_t order = litryn_text_display_line_composition_line(d, i);
        r->ranked[i] = litryn_text_display_line_exact(d, i) ? rank[order] : order;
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

/* The run holding the records of line li of a display, on an exact page and with clusters, and its
 * line there. */
static const litryn_run_record *line_run(const litryn_text_display_view *d, size_t li, size_t *line)
{
    const size_t p = litryn_text_display_line_page(d, li);
    const size_t cluster = litryn_text_display_page_placed(d, p, li)->first_cluster;
    const litryn_text_display_piece *piece =
        litryn_text_display_piece_of(&d->record_store[p], cluster, false);
    *line = litryn_text_display_piece_line(piece, cluster, false);
    return piece->run;
}

/* Two pages are comparable in their own coordinates. Placement is page-local,
 * as are a piece's numbers relative to the first piece of each flow. A line's
 * name tells which line it is. Paragraphs that say the same make pages that
 * look the same, and a page matched to one its lines never stood on would be
 * no use to a reader of what moved. So two names decide, and records are
 * compared only for a line without one. A name never proves a place or a
 * source range. */
typedef struct page_comparison
{
    litryn_text_display *now;
    const litryn_text_display *was;
} page_comparison;

static litryn_result same_pieces(litryn_text_display *r, const litryn_text_display_page_records *a,
                                 const litryn_text_display_page_records *b, bool *same)
{
    *same = false;
    if (a->piece_count != b->piece_count || a->style_count != b->style_count ||
        a->rule_count != b->rule_count || a->listed != b->listed || a->use_count != b->use_count)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < a->piece_count; ++i)
    {
        const litryn_text_display_piece *x = a->pieces + i;
        const litryn_text_display_piece *y = b->pieces + i;
        if (x->run->single || y->run->single || x->flow != y->flow || x->first != y->first ||
            x->line_count != y->line_count || x->line != y->line || x->style != y->style ||
            x->first_cluster != y->first_cluster || x->first_draw != y->first_draw ||
            x->first_rule != y->first_rule || !litryn_run_bases_equal(&x->bases, &y->bases))
        {
            return LITRYN_OK;
        }
        if (x->run == y->run)
        {
            continue;
        }
        for (size_t j = x->first; j < (size_t)x->first + x->line_count; ++j)
        {
            const litryn_run_bases u = litryn_run_line_bases(x->run->lines + j);
            const litryn_run_bases v = litryn_run_line_bases(y->run->lines + j);
            if (!litryn_run_bases_equal(&u, &v))
            {
                return LITRYN_OK;
            }
            const bool named = x->run->names[j] && y->run->names[j];
            if (named && x->run->names[j] != y->run->names[j])
            {
                return LITRYN_OK;
            }
            r->view.piece_work.compared += !named;
            if ((!named || r->verify) && !litryn_run_line_equal(x->run, j, y->run, j))
            {
                REQUIRE(!named);
                return LITRYN_OK;
            }
        }
    }
    *same = true;
    return LITRYN_OK;
}

/* A run names the glyphs, styles and places within a line. Its references
 * to bytes and mappings name ranges in the composition. Compare those ranges
 * once per line, in their flow's coordinates, even if several clusters use a
 * mapping. A mapping belongs to the line that supplies it. */
static bool line_content(const litryn_text_display_view *d, size_t p,
                         const litryn_text_display_view *o, size_t q, size_t i)
{
    const litryn_text_display_page_lines *here = &d->page_lines[p];
    const litryn_text_display_page_lines *there = &o->page_lines[q];
    const litryn_glyph_geometry_line *line = &here->chunk->lines[i];
    const size_t f = line->flow;
    const size_t at = here->from[f].line + line->composition_line;
    const size_t was = there->from[f].line + line->composition_line;
    if (d->framed && litryn_text_display_page_box(d, p, here->first_line + i, false).order -
                             here->from[f].line !=
                         litryn_text_display_page_box(o, q, there->first_line + i, false).order -
                             there->from[f].line)
    {
        return false;
    }
    const litryn_line_compose_view *a = d->composition;
    const litryn_line_compose_view *b = o->composition;
    const litryn_line_compose_line x = litryn_line_compose_line_at(a, at);
    const litryn_line_compose_line y = litryn_line_compose_line_at(b, was);
    const litryn_run_bases *left = &d->record_store[p].from[f];
    const litryn_run_bases *right = &o->record_store[q].from[f];
    if (x.display_length != y.display_length || x.mapping_count != y.mapping_count ||
        !range(x.display_start, x.display_length, a->display_length) ||
        !range(y.display_start, y.display_length, b->display_length) ||
        !range(x.first_mapping, x.mapping_count, a->mapping_count) ||
        !range(y.first_mapping, y.mapping_count, b->mapping_count) ||
        (x.display_length &&
         (x.display_start - left->text != y.display_start - right->text ||
          memcmp(litryn_line_compose_text(a, x.display_start),
                 litryn_line_compose_text(b, y.display_start), x.display_length))) ||
        (x.mapping_count && x.first_mapping - left->mapping != y.first_mapping - right->mapping))
    {
        return false;
    }
    for (size_t j = 0; j < x.mapping_count; ++j)
    {
        const litryn_line_compose_mapping m =
            litryn_line_compose_mapping_at(a, x.first_mapping + j);
        const litryn_line_compose_mapping n =
            litryn_line_compose_mapping_at(b, y.first_mapping + j);
        if (m.line != at || n.line != was ||
            m.display_start - left->text != n.display_start - right->text ||
            m.display_length != n.display_length || m.origin != n.origin ||
            m.logical_start - x.logical_start != n.logical_start - y.logical_start ||
            m.logical_length != n.logical_length || m.affinity != n.affinity)
        {
            return false;
        }
    }
    return true;
}

static litryn_result same_page(void *user, size_t was, size_t now, bool *same)
{
    const page_comparison *pair = user;
    const litryn_text_display_view *d = &pair->now->view;
    const litryn_text_display_view *o = &pair->was->view;
    *same = false;
    if (!litryn_text_display_page_exact(d, now) || !litryn_text_display_page_exact(o, was))
    {
        return LITRYN_OK;
    }
    const litryn_glyph_geometry_page *x = d->page_store + now;
    const litryn_glyph_geometry_page *y = o->page_store + was;
    if (x->line_count != y->line_count || x->cluster_count != y->cluster_count ||
        x->glyph_count != y->glyph_count || x->block_extent != y->block_extent ||
        x->blank != y->blank || x->overfull != y->overfull ||
        !litryn_page_box_equal(d->page_boxes[now], o->page_boxes[was]))
    {
        return LITRYN_OK;
    }
    const litryn_text_display_page_records *here = &d->record_store[now];
    const litryn_text_display_page_records *there = &o->record_store[was];
    const bool shared = here->chunk == there->chunk;
    TRY(shared ? LITRYN_OK : same_pieces(pair->now, here, there, same));
    const litryn_text_display_line_chunk *a = d->page_lines[now].chunk;
    const litryn_text_display_line_chunk *b = o->page_lines[was].chunk;
    *same = (*same || shared) && (a == b || (a && b && line_chunks_equal(a, b, true)));
    if (*same && !shared && a != b)
    {
        for (size_t i = 0; *same && i < a->count; ++i)
        {
            ++pair->now->view.counted.compared;
            *same = line_content(d, now, o, was, i);
        }
        if (*same && pair->now->verify)
        {
            bool equal = false;
            TRY(litryn_text_display_pages_equal(pair->now, now, pair->was, was, &equal));
            REQUIRE(equal);
        }
    }
    return LITRYN_OK;
}

/* The new page keeps its own line, cluster, glyph and style numbers and its
 * place in this composition. Its chunks own no position outside the page. */
static void keep_page(litryn_text_display *r, size_t p, const litryn_text_display_view *o,
                      size_t was)
{
    const litryn_text_display_line_chunk *lines = o->page_lines[was].chunk;
    const litryn_text_display_page_records *old = o->record_store + was;
    litryn_text_display_page_records *page = r->pages + p;
    if (lines && lines != r->lines[p].chunk && kept_with(r, lines->allocator))
    {
        line_chunk_hold(lines);
        line_chunk_release(r->lines[p].chunk);
        r->lines[p].chunk = lines;
    }
    if (old->chunk && old->chunk != page->chunk && kept_with(r, old->chunk->allocator))
    {
        chunk_hold(old->chunk);
        chunk_release(page->chunk);
        page->chunk = old->chunk;
        page->pieces = old->pieces;
        page->styles = old->styles;
        page->uses = old->uses;
    }
}

static litryn_result match_pages(litryn_text_display *r, const litryn_text_display *last,
                                 size_t limit)
{
    litryn_text_display_view *d = &r->view;
    const litryn_text_display_view *o = last ? &last->view : NULL;
    if (!o || !o->page_count || !d->page_count || d->framed != o->framed ||
        d->inline_measure != o->inline_measure || d->resource_namespace != o->resource_namespace)
    {
        return LITRYN_OK;
    }
    page_comparison pair = {.now = r, .was = last};
    const litryn_row_matcher m = {.user = &pair, .stands = same_page, .insertions = true};
    TRY(litryn_edit_list_init(&r->changes, r->allocator));
    TRY(litryn_rows_match(&m, o->page_count, d->page_count, &r->changes.ranges));
    TRY(litryn_edit_list_settle(&r->changes, o->page_count, d->page_count, &d->page_changes));
    const litryn_vector *storage[] = {&r->changes.ranges, &r->changes.moved};
    for (size_t i = 0; i < 2; ++i)
    {
        const size_t bytes = storage[i]->capacity * storage[i]->element_size;
        if (d->storage_bytes > limit || bytes > limit - d->storage_bytes)
        {
            return LITRYN_ERROR_LIMIT;
        }
        d->storage_bytes += bytes;
    }
    for (size_t i = 0; i <= d->page_changes.count; ++i)
    {
        const litryn_edit_gap same = litryn_edit_index_gap(&d->page_changes, i, o->page_count);
        d->matched_pages += same.count;
        d->counted.copied += same.count;
        for (size_t j = 0; j < same.count; ++j)
        {
            keep_page(r, same.to + j, o, same.from + j);
        }
    }
    return LITRYN_OK;
}

/* What a run's lines were in the previous display, `o`, which has their records where its page is
 * exact, wherever they stood. */
typedef struct line_rows
{
    litryn_text_display *r;
    const litryn_text_display_view *o;
    const litryn_edit_index *change; /* From its composition's lines to this one's. */
    litryn_text_display_reader read;
    const litryn_glyph_run_use *use;
    size_t previous[LITRYN_RUN_LINES]; /* Of the use's lines, its composition's; SIZE_MAX: none. */
} line_rows;

/* A line keeps its name, so two names decide; one without takes that of the equal line that was
 * there. */
static litryn_result line_stands(void *user, size_t was, size_t now, bool *stands)
{
    line_rows *rows = user;
    /* Its names are all of a record that is written once it is made (litryn_run_record.names). */
    litryn_run_record *run = (litryn_run_record *)(uintptr_t)rows->use->record;
    const size_t k = now - rows->use->line;
    const size_t li = litryn_text_display_read_source_line(&rows->read, was);
    *stands = false;
    if (li == SIZE_MAX || !run->lines[k].cluster_count ||
        !litryn_text_display_line_exact(rows->o, li) ||
        litryn_text_display_line_placed(rows->o, li)->cluster_count != run->lines[k].cluster_count)
    {
        return LITRYN_OK;
    }
    size_t j;
    const litryn_run_record *then = line_run(rows->o, li, &j);
    const bool named = run->names[k] && then->names[j];
    *stands = named && run->names[k] == then->names[j];
    if (named ? *stands && rows->r->verify : true)
    {
        const bool equal = litryn_run_line_equal(run, k, then, j);
        ++rows->r->view.piece_work.compared;
        REQUIRE(!named || equal);
        run->names[k] = equal ? then->names[j] : run->names[k];
        *stands = equal;
    }
    return LITRYN_OK;
}

static litryn_result lines_before(line_rows *rows, const litryn_glyph_run_use *use)
{
    const size_t count = use->record->line_count;
    REQUIRE(count <= LITRYN_RUN_LINES);
    rows->use = use;
    for (size_t k = 0; k < count; ++k)
    {
        rows->previous[k] = SIZE_MAX;
    }
    const litryn_row_matcher m = {.user = rows, .stands = line_stands};
    return rows->o && !use->record->single
               ? litryn_rows_match_range(&m, rows->change, use->line, use->line + count,
                                         rows->previous)
               : LITRYN_OK;
}

/* The lines of each record made for this display given their names, that of the same line in the
 * previous display or one of their own. */
static litryn_result name_lines(line_rows *rows, const litryn_glyph_geometry_view *g)
{
    for (size_t i = 0; rows->r->ids && i < g->run_count; ++i)
    {
        litryn_run_record *run = (litryn_run_record *)(uintptr_t)g->runs[i].record;
        if (run->single || !run->line_count || run->names[0])
        {
            continue;
        }
        TRY(lines_before(rows, &g->runs[i]));
        size_t unnamed = 0;
        for (size_t k = 0; k < run->line_count; ++k)
        {
            unnamed += !run->names[k];
        }
        litryn_u64 name = 0;
        TRY(unnamed ? litryn_record_ids_take(rows->r->ids, unnamed, &name) : LITRYN_OK);
        for (size_t k = 0; k < run->line_count; ++k)
        {
            run->names[k] = run->names[k] ? run->names[k] : name++;
        }
    }
    return LITRYN_OK;
}

/* Which lines of the previous display the lines of pages made again are. */
static litryn_result carry_origins(line_rows *rows, const litryn_glyph_geometry_view *g,
                                   size_t limit)
{
    litryn_text_display *r = rows->r;
    litryn_text_display_view *d = &r->view;
    if (d->resource_namespace != rows->o->resource_namespace)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&r->origins, r->allocator, sizeof(litryn_edit_gap),
                           _Alignof(litryn_edit_gap)));
    litryn_edit_gap *last = NULL;
    litryn_edit_walk pages = {0};
    rows->use = NULL;
    for (size_t p = 0; p < d->exact_pages; ++p)
    {
        if (g->pages[p].held || litryn_text_display_previous_page(d, p, &pages) != SIZE_MAX ||
            !litryn_text_display_page_exact(d, p))
        {
            continue;
        }
        const litryn_glyph_geometry_page *page = &g->pages[p];
        for (size_t li = page->first_line; li < page->first_line + page->line_count; ++li)
        {
            const litryn_glyph_line_run at = litryn_glyph_geometry_line_run(g, li);
            const litryn_glyph_run_use *use = &g->runs[at.run];
            TRY(use != rows->use ? lines_before(rows, use) : LITRYN_OK);
            if (rows->previous[at.line] == SIZE_MAX)
            {
                continue;
            }
            const size_t was =
                litryn_text_display_read_source_line(&rows->read, rows->previous[at.line]);
            if (last && last->from + last->count == was && last->to + last->count == li)
            {
                ++last->count;
            }
            else
            {
                const litryn_edit_gap gap = {.from = was, .to = li, .count = 1};
                TRY(litryn_vector_append(&r->origins, &gap, 1));
                last = (litryn_edit_gap *)r->origins.data + r->origins.length - 1;
            }
            ++d->matched_lines;
        }
    }
    const size_t bytes = r->origins.capacity * sizeof(litryn_edit_gap);
    if (d->storage_bytes > limit || bytes > limit - d->storage_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    d->storage_bytes += bytes;
    d->origins = r->origins.data;
    d->origin_count = r->origins.length;
    return LITRYN_OK;
}

/* Carried over without reading a record: page q was captured from the composition this one
 * patched (the previous display's stamp is the patch's `from`), and every range of lines of q, and
 * of p in the same order, lies in one gap of the patch with the others of its flow, so every
 * record's composition indexes moved as that gap's and the flow's bases with them (PUBLISHING
 * "Proportionate updates"). `first` is the first of p's ranges. */
static bool carried(const litryn_glyph_geometry_view *g, size_t first,
                    const litryn_text_display_view *o, const litryn_line_compose_patch *k, size_t p,
                    size_t q, litryn_text_display_page_records *out)
{
    const litryn_glyph_geometry_page *page = &g->pages[p];
    if (!k->from || !page->line_count || !page->cluster_count || !page->glyph_count)
    {
        return false;
    }
    size_t at[LITRYN_PAGE_FLOWS] = {0};
    litryn_edit_gap gap[LITRYN_PAGE_FLOWS] = {{0}};
    bool known[LITRYN_PAGE_FLOWS] = {false};
    size_t lines = 0;
    for (size_t i = 0; lines < page->line_count; ++i)
    {
        const size_t before = o->page_lines[q].range + i;
        if (first + i >= g->placed_count || before >= o->placed_count)
        {
            return false;
        }
        const litryn_glyph_placed_range *now = &g->placed[first + i];
        const litryn_glyph_placed_range *then = &o->placed[before];
        const unsigned f = now->flow;
        if (now->page != p || then->page != q || then->flow != f || then->count != now->count)
        {
            return false;
        }
        if (!known[f])
        {
            at[f] = litryn_edit_index_begun(&k->made.lines, then->composition);
            gap[f] = litryn_edit_index_gap(&k->made.lines, at[f], SIZE_MAX);
            known[f] = true;
        }
        if (then->composition < gap[f].from || then->composition - gap[f].from > gap[f].count ||
            then->count > gap[f].count - (then->composition - gap[f].from) ||
            now->composition != then->composition - gap[f].from + gap[f].to)
        {
            return false;
        }
        lines += now->count;
    }
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        if (known[f])
        {
            const litryn_line_compose_shift *shift = &k->shift[at[f]];
            litryn_run_bases *from = &out->from[f];
            from->source_cluster += shift->clusters;
            from->mapping += shift->mappings;
            from->text += shift->bytes;
            from->logical += shift->logical;
            from->source_glyph += shift->glyphs;
        }
    }
    return true;
}

/* Page p's records, taken as page q of the previous display holds them, where its chunk is kept
 * with this display's and the patch `k` from that display's composition proves them (carried): q's
 * with p's numbers, but for its styles', which number_styles gives. */
static void share_page(const litryn_text_display *r, const litryn_glyph_geometry_view *g,
                       size_t first, const litryn_text_display_view *o, size_t p, size_t q,
                       const litryn_line_compose_patch *k, litryn_text_display_page_records *out)
{
    const litryn_text_display_page_records *old = &o->record_store[q];
    const litryn_glyph_geometry_page *page = &g->pages[p];
    const litryn_glyph_geometry_page *was = &o->page_store[q];
    if (!k || !old->chunk || page->line_count != was->line_count ||
        old->cluster_count != page->cluster_count || old->draw_count != page->glyph_count ||
        !kept_with(r, old->chunk->allocator))
    {
        return;
    }
    litryn_text_display_page_records b = *old;
    b.page = p;
    b.line = page->first_line;
    b.first_cluster = page->first_cluster;
    b.first_draw = page->first_glyph;
    if (carried(g, first, o, k, p, q, &b))
    {
        chunk_hold(b.chunk);
        *out = b;
    }
}

static size_t smallest(size_t a, size_t b)
{
    return a < b ? a : b;
}

/* The run for a nonempty line of an exact page. When geometry took the page from a
 * previous display, its run counts from where this composition now has the line. */
static litryn_result piece_source(const litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                  const litryn_text_display_view *held, size_t p,
                                  const litryn_text_display_page_lines *page, size_t i,
                                  litryn_glyph_run_use *out, size_t *k)
{
    if (!held)
    {
        const litryn_glyph_line_run at = litryn_glyph_geometry_line_run(g, page->first_line + i);
        REQUIRE(at.run < g->run_count);
        *out = g->runs[at.run];
        *k = at.line;
    }
    else
    {
        const litryn_glyph_geometry_line *line = &page->chunk->lines[i];
        const size_t li = page->from[line->flow].line + line->composition_line;
        out->record = line_run(held, held->page_store[p].first_line + i, k);
        REQUIRE(out->record && *k < out->record->line_count);
        const litryn_run_bases own = litryn_run_line_bases(&out->record->lines[*k]);
        const litryn_run_bases here = litryn_run_bases_at(r->compose, li, 1);
        out->bases = litryn_run_bases_less(&here, &own);
    }
    return LITRYN_OK;
}

/* The styles line e of piece x's run uses, on the page (scratch.styles) as far as it has them not
 * yet: *styled is one past the last of the run's that the piece has there, zero for none. */
static litryn_result piece_styles(litryn_text_display *r, litryn_text_display_piece *x,
                                  const litryn_run_line *e, size_t *styled)
{
    litryn_vector *styles = &r->scratch.styles;
    size_t next = *styled > e->first_style ? *styled : e->first_style;
    if (!*styled)
    {
        const litryn_text_draw_style *all = styles->data;
        const bool merged = styles->length && draw_style_equal(&all[styles->length - 1], &r->view,
                                                               &x->run->styles[next], &r->view);
        x->style = (litryn_u32)(styles->length - (merged ? 1u : 0u) - next);
        next += merged ? 1u : 0u;
    }
    for (; next <= e->last_style; ++next)
    {
        REQUIRE((litryn_u32)(next + x->style) == styles->length);
        TRY(litryn_vector_push(styles, &x->run->styles[next], sizeof(litryn_text_draw_style)));
    }
    *styled = next;
    return LITRYN_OK;
}

/* The glyph uses of a page's pieces (scratch.uses), each once: *listed false where a run does not
 * list its own, or has draws that are not the piece's. */
static litryn_result piece_uses(litryn_text_display *r, const litryn_text_display_piece *pieces,
                                size_t count, bool *listed)
{
    size_t most = 0;
    *listed = true;
    for (size_t i = 0; *listed && i < count; ++i)
    {
        const litryn_run_record *run = pieces[i].run;
        *listed =
            !pieces[i].draw_count || (!run->unlisted && run->draw_count == pieces[i].draw_count);
        most += pieces[i].draw_count ? run->use_count : 0;
    }
    TRY(litryn_run_uses_begin(&r->scratch.uses, *listed ? most : 0));
    for (size_t i = 0; *listed && i < count; ++i)
    {
        const litryn_run_record *run = pieces[i].run;
        for (size_t k = 0; pieces[i].draw_count && k < run->use_count; ++k)
        {
            litryn_run_uses_add(&r->scratch.uses, run->uses[k]);
        }
    }
    return LITRYN_OK;
}

static void copy_items(void *to, const void *from, size_t count, size_t size)
{
    if (count)
    {
        memcpy(to, from, count * size);
    }
}

/* Store a page's pieces, styles and glyph uses in one chunk and hold their owners.
 * No pointer into the scratch buffers survives. */
static litryn_result store_pieces(litryn_text_display *r, litryn_text_display_page_records *b)
{
    const litryn_text_display_line_chunk *placed = r->lines[b->page].chunk;
    const litryn_vector *pieces = &r->scratch.pieces;
    const litryn_vector *styles = &r->scratch.styles;
    b->piece_count = pieces->length;
    b->style_count = styles->length;
    TRY(piece_uses(r, pieces->data, b->piece_count, &b->listed));
    b->use_count = r->scratch.uses.count;
    _Static_assert(_Alignof(litryn_text_display_piece) <= _Alignof(litryn_u64) &&
                       _Alignof(litryn_text_draw_style) <= _Alignof(litryn_u64) &&
                       sizeof(litryn_text_display_piece) % sizeof(litryn_u64) == 0 &&
                       sizeof(litryn_text_draw_style) % sizeof(litryn_u64) == 0,
                   "a page's pieces, styles and uses follow one another aligned");
    /* The three vectors already fit separately. Check their sum with the header before
     * placing them back to back in the chunk. */
    const size_t room = (SIZE_MAX - sizeof(litryn_text_display_chunk)) / sizeof(litryn_u64);
    const size_t styles_at =
        b->piece_count * (sizeof(litryn_text_display_piece) / sizeof(litryn_u64));
    const size_t style_words =
        b->style_count * (sizeof(litryn_text_draw_style) / sizeof(litryn_u64));
    if (styles_at > room || style_words > room - styles_at ||
        b->use_count > room - styles_at - style_words)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t uses_at = styles_at + style_words;
    const size_t bytes =
        sizeof(litryn_text_display_chunk) + (uses_at + b->use_count) * sizeof(litryn_u64);
    litryn_text_display_chunk *c = NULL;
    TRY(litryn_allocate(r->records, bytes, _Alignof(litryn_text_display_chunk), (void **)&c));
    *c = (litryn_text_display_chunk){.allocator = r->records,
                                     .references = 1,
                                     .bytes = bytes,
                                     .piece_count = b->piece_count,
                                     .lines = placed};
    copy_items(c->held, pieces->data, b->piece_count, sizeof(litryn_text_display_piece));
    copy_items(c->held + styles_at, styles->data, b->style_count, sizeof(litryn_text_draw_style));
    copy_items(c->held + uses_at, r->scratch.uses.uses, b->use_count, sizeof(litryn_u64));
    b->chunk = c;
    b->pieces = chunk_pieces(c);
    b->styles = (const litryn_text_draw_style *)(const void *)(c->held + styles_at);
    b->uses = c->held + uses_at;
    for (size_t i = 0; i < b->piece_count; ++i)
    {
        litryn_run_record_hold(b->pieces[i].run);
    }
    if (placed)
    {
        line_chunk_hold(placed);
    }
    return LITRYN_OK;
}

/* Lines following one another in one run and on the page form one piece. Read
 * the placed lines directly. The first style of a piece can join the previous one. */
static litryn_result page_pieces(litryn_text_display *r, const litryn_glyph_geometry_view *g,
                                 const litryn_text_display_view *held, size_t p)
{
    const litryn_glyph_geometry_page *page = &g->pages[p];
    const litryn_text_display_page_lines *lines = &r->lines[p];
    const litryn_text_display_line_chunk *placed = lines->chunk;
    REQUIRE(!page->line_count || (placed && placed->count == page->line_count));
    litryn_text_display_page_records b = {.page = p,
                                          .line = page->first_line,
                                          .first_cluster = page->first_cluster,
                                          .first_draw = page->first_glyph};
    litryn_vector *pieces = &r->scratch.pieces;
    litryn_vector_clear(pieces);
    litryn_vector_clear(&r->scratch.styles);
    litryn_text_display_piece *x = NULL;
    bool known[LITRYN_PAGE_FLOWS] = {false};
    size_t styled = 0;
    r->view.piece_work.walked += page->line_count;
    for (size_t i = 0; i < page->line_count; ++i)
    {
        const litryn_glyph_geometry_line *line = &placed->lines[i];
        if (!line->cluster_count)
        {
            continue;
        }
        litryn_glyph_run_use at;
        size_t k;
        TRY(piece_source(r, g, held, p, lines, i, &at, &k));
        REQUIRE(at.record && k < at.record->line_count &&
                at.record->resource_namespace == r->view.resource_namespace);
        const litryn_run_line *e = &at.record->lines[k];
        REQUIRE(e->cluster_count == line->cluster_count && e->draw_count == line->glyph_count);
        if (!known[line->flow])
        {
            b.from[line->flow] = at.bases;
            known[line->flow] = true;
        }
        const litryn_run_bases bases = litryn_run_bases_less(&at.bases, &b.from[line->flow]);
        const litryn_run_line *first = x ? &x->run->lines[x->first] : NULL;
        if (!x || x->run != at.record || x->flow != line->flow || i - x->line != k - x->first ||
            e->first_cluster - first->first_cluster != x->cluster_count ||
            e->first_draw - first->first_draw != x->draw_count ||
            !litryn_run_bases_equal(&x->bases, &bases))
        {
            const litryn_text_display_piece made = {.run = at.record,
                                                    .placed = line,
                                                    .first_cluster = b.cluster_count,
                                                    .first_draw = b.draw_count,
                                                    .first_rule = b.rule_count,
                                                    .first = (litryn_u32)k,
                                                    .line = (litryn_u32)i,
                                                    .flow = line->flow,
                                                    .bases = bases};
            TRY(litryn_vector_push(pieces, &made, sizeof(made)));
            x = (litryn_text_display_piece *)pieces->data + pieces->length - 1;
            ++r->view.piece_work.made;
            styled = 0;
        }
        if (e->draw_count)
        {
            TRY(piece_styles(r, x, e, &styled));
        }
        x->line_count = (litryn_u32)(k + 1) - x->first;
        x->cluster_count += e->cluster_count;
        x->draw_count += e->draw_count;
        b.cluster_count += e->cluster_count;
        b.draw_count += e->draw_count;
        const size_t rules = litryn_run_rules_before(at.record, k + 1) - e->first_rule;
        if (rules > SIZE_MAX - b.rule_count)
        {
            return LITRYN_ERROR_LIMIT;
        }
        b.rule_count += rules;
    }
    REQUIRE(b.cluster_count == page->cluster_count && b.draw_count == page->glyph_count);
    TRY(store_pieces(r, &b));
    r->pages[p] = b;
    return LITRYN_OK;
}

/* Verify only the lines placed on this page. Its run may reach into a different page
 * whose text, number of lines or paint has since changed. */
static litryn_result check_page(const litryn_text_display *r, const litryn_text_display_request *q,
                                const litryn_glyph_geometry_view *g, size_t p)
{
    const litryn_text_display_page_records *b = &r->pages[p];
    const litryn_glyph_geometry_page *page = &g->pages[p];
    const litryn_line_compose_view *c = r->compose;
    REQUIRE(b->chunk && b->page == p && b->line == page->first_line &&
            b->first_cluster == page->first_cluster && b->cluster_count == page->cluster_count &&
            b->first_draw == page->first_glyph && b->draw_count == page->glyph_count);
    litryn_line_compose_reader read = litryn_line_compose_read(c);
    litryn_line_compose_glyph_reader read_glyph = litryn_line_compose_read_glyphs(c);
    const litryn_run_paint paint = litryn_text_display_paint(q);
    for (size_t i = 0; i < b->piece_count; ++i)
    {
        const litryn_text_display_piece *x = &b->pieces[i];
        REQUIRE(x->run && x->first < x->run->line_count && x->line < page->line_count &&
                x->run->resource_namespace == paint.resource_namespace);
    }
    size_t draw = 0;
    for (size_t k = 0; k < b->cluster_count; ++k)
    {
        const litryn_text_display_cluster x = litryn_text_display_page_cluster(b, k);
        const litryn_glyph_geometry_cluster *at = &x.geometry;
        REQUIRE(at->line - page->first_line < page->line_count);
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(&r->view, at->line);
        REQUIRE(line.composition_line < c->line_count && at->source_cluster < c->cluster_count);
        const litryn_line_compose_line cl = litryn_line_compose_line_at(c, line.composition_line);
        const litryn_run_bytes bytes = litryn_run_bytes_of(c, line.composition_line, 1);
        litryn_run_spans spans;
        TRY(litryn_run_paint_spans(&paint, c, line.composition_line, &bytes, &spans));
        REQUIRE(at->page == p && b->first_cluster + k - line.first_cluster == at->visual_ordinal &&
                at->visual_ordinal < cl.visual_cluster_count &&
                litryn_line_compose_visual_at(c, cl.first_visual_cluster + at->visual_ordinal) ==
                    at->source_cluster &&
                at->first_glyph == b->first_draw + draw &&
                range(draw, at->glyph_count, b->draw_count));
        const litryn_line_compose_cluster kc =
            litryn_line_compose_read_cluster(&read, at->source_cluster);
        REQUIRE(kc.run < c->run_count && range(kc.first_glyph, kc.glyph_count, c->glyph_count));
        const litryn_line_compose_run *run = litryn_line_compose_run_at(c, kc.run).record;
        REQUIRE(x.first_mapping == kc.first_mapping && x.mapping_count == kc.mapping_count &&
                x.text_start == kc.display_start && x.text_length == kc.display_length &&
                x.logical_start == kc.logical_start && x.logical_length == kc.logical_length &&
                x.level == run->level && x.direction == run->direction);
        for (size_t end = draw + at->glyph_count; draw < end; ++draw)
        {
            const litryn_text_draw d = litryn_text_display_page_draw(b, draw);
            REQUIRE(d.geometry.page == p && d.geometry.line == at->line &&
                    d.geometry.cluster == b->first_cluster + k &&
                    d.geometry.source_cluster == at->source_cluster &&
                    d.geometry.source_glyph >= kc.first_glyph &&
                    d.geometry.source_glyph - kc.first_glyph < kc.glyph_count &&
                    d.geometry.horizontal_scale_numerator &&
                    d.geometry.horizontal_scale_denominator &&
                    d.geometry.face.value == run->face.value &&
                    d.style - b->first_style < b->style_count);
            const litryn_typesetting_glyph glyph =
                litryn_line_compose_read_glyph(&read_glyph, d.geometry.source_glyph);
            litryn_u32 shown;
            TRY(litryn_run_glyph(&spans, &kc, glyph.glyph, &shown));
            REQUIRE(d.geometry.glyph == shown);
            litryn_glyph_turn turn;
            if (line.turned)
            {
                REQUIRE(litryn_glyph_geometry_built(g, p));
                turn = litryn_glyph_geometry_turn_at(g, at->line, b->first_draw + draw);
            }
            TRY(litryn_run_check_style(&paint, &spans, run, &kc, glyph.flags,
                                       line.turned ? &turn : NULL,
                                       &b->styles[d.style - b->first_style]));
        }
    }
    REQUIRE(draw == b->draw_count);
    return LITRYN_OK;
}

/* The records of each exact page not shared whole, as pieces of its lines' runs. */
static litryn_result build_pages(litryn_text_display *r, const litryn_text_display_request *q,
                                 const litryn_glyph_geometry_view *g,
                                 const litryn_text_display_view *o)
{
    for (size_t p = 0; p < r->view.exact_pages; ++p)
    {
        if (!litryn_text_display_page_exact(&r->view, p))
        {
            continue;
        }
        if (!r->pages[p].chunk)
        {
            TRY(page_pieces(r, g, g->pages[p].held ? o : NULL, p));
        }
        if (r->verify)
        {
            TRY(check_page(r, q, g, p));
        }
    }
    return LITRYN_OK;
}

/* Number each page's rules and styles from its counts. The first style
 * merges into the last one before it when equal. A page without records
 * starts where its own would stand. */
static litryn_result number_paint(litryn_text_display *r, size_t storage_limit)
{
    litryn_text_display_view *d = &r->view;
    size_t end = 0;
    const litryn_text_draw_style *last = NULL;
    if (d->storage_bytes > storage_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (size_t p = 0; p < d->page_count; ++p)
    {
        litryn_text_display_page_records *b = &r->pages[p];
        if (!litryn_text_display_page_exact(d, p))
        {
            /* Pending: no records, numbered where its own would stand, after the exact pages'
             * when past them, as a display holding only those would number them. */
            const litryn_glyph_geometry_page *g = &d->page_store[p];
            const bool between = p < d->exact_pages;
            *b = (litryn_text_display_page_records){
                .page = p,
                .line = between ? g->first_line : d->exact_lines,
                .first_cluster = between ? g->first_cluster : d->exact_clusters,
                .first_draw = between ? g->first_glyph : d->exact_draws,
                .first_style = end,
                .first_rule = d->rule_count};
            continue;
        }
        b->first_rule = d->rule_count;
        if (b->rule_count > (storage_limit - d->storage_bytes) / sizeof(litryn_text_rule))
        {
            return LITRYN_ERROR_LIMIT;
        }
        d->rule_count += b->rule_count;
        d->storage_bytes += b->rule_count * sizeof(litryn_text_rule);
        if (!b->style_count)
        {
            b->first_style = end;
            continue;
        }
        const bool merged = last && draw_style_equal(&b->styles[0], d, last, d);
        b->first_style = end - (merged ? 1u : 0u);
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
    litryn_vector_destroy(&r->scratch.pieces);
    litryn_vector_destroy(&r->scratch.styles);
    litryn_run_uses_release(&r->scratch.uses);
}

static litryn_result capture_begin(litryn_text_display *r)
{
    page_scratch *m = &r->scratch;
    const litryn_allocator a = r->allocator;
    m->uses.allocator = a;
    TRY(litryn_vector_init(&m->pieces, a, sizeof(litryn_text_display_piece),
                           _Alignof(litryn_text_display_piece)));
    return litryn_vector_init(&m->styles, a, sizeof(litryn_text_draw_style),
                              _Alignof(litryn_text_draw_style));
}

litryn_result litryn_text_display_stop(void *user, const litryn_glyph_geometry_view *g,
                                       size_t *pages, bool *pending,
                                       litryn_glyph_geometry_prior *prior)
{
    const litryn_text_display_request *q = user;
    REQUIRE(q && g && pages);
    litryn_line_compose_view c;
    litryn_typesetting_view shaping;
    TRY(composed(g, &c, NULL));
    TRY(litryn_typesetting_get(c.typesetting, &shaping));
    TRY(litryn_text_display_prior_pages(q, &shaping, &c, g, prior));
    *pages = g->page_count;
    if (!litryn_text_display_stops(q))
    {
        return LITRYN_OK;
    }
    TRY(litryn_text_display_exact_pages(q, &shaping, &c, g, prior ? prior->pages : NULL, pages,
                                        pending, NULL));
    /* A page left pending is not held either. */
    for (size_t p = 0; prior && p < g->page_count; ++p)
    {
        prior->pages[p] = p < *pages && !pending[p] ? prior->pages[p] : NULL;
    }
    return LITRYN_OK;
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
            ? litryn_text_display_exact_pages(q, shaping, c, g, NULL, exact, *holes, *sourced)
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
    litryn_glyph_geometry_view g;
    litryn_line_compose_view c;
    TRY(litryn_glyph_geometry_get(q->geometry, &g));
    const litryn_line_compose_result *composition = NULL;
    TRY(composed(&g, &c, &composition));
    litryn_line_compose_patch patch;
    TRY(litryn_line_compose_patch_get(composition, &patch));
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

    litryn_typesetting_view shaping;
    TRY(litryn_typesetting_get(c.typesetting, &shaping));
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
    COUNT(g.reach_count, SIZE_MAX, litryn_glyph_text_reach);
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
    litryn_result s = capture_begin(r);
    s = s == LITRYN_OK ? litryn_font_resources_retain(q->resources) : s;
    if (s == LITRYN_OK)
    {
        r->resources = q->resources;
        r->view.resources = q->resources;
    }
#define COPY(f, n, T, src) \
    if (s == LITRYN_OK) \
    s = copy_array(a, src, r->view.n, sizeof(T), _Alignof(T), (const void **)&r->view.f)
    COPY(page_store, page_count, litryn_glyph_geometry_page, g.pages);
    COPY(page_boxes, page_count, litryn_page_box, NULL);
    r->view.placed_count = s == LITRYN_OK ? g.placed_count : 0;
    COPY(placed, placed_count, litryn_glyph_placed_range, g.placed);
    if (g.placed_order)
    {
        COPY(placed_order, placed_count, size_t, g.placed_order);
    }
    r->view.reach_count = s == LITRYN_OK ? g.reach_count : 0;
    COPY(reaches, reach_count, litryn_glyph_text_reach, g.reaches);
    if (s == LITRYN_OK && g.paragraph_reaches)
    {
        s = litryn_blocks_init_shared(&r->reaches, g.paragraph_reaches);
        r->view.paragraph_reaches = s == LITRYN_OK ? &r->reaches : NULL;
    }
    r->composed_view = c;
    r->view.composition = &r->composed_view;
    r->view.digits = (litryn_text_sequence_flags(litryn_text_itemization_chunks(r->input)) &
                      LITRYN_TEXT_PART_DIGITS) != 0;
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
        s = copy_array(a, NULL, r->view.page_count, sizeof(litryn_text_display_page_lines),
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
    const litryn_text_display_view *o = q->previous ? &q->previous->view : NULL;
    r->verify = q->verify;
    r->ids = q->ids;
    r->compose = &c;
    s = copy_array(a, NULL, r->view.page_count, sizeof(litryn_text_display_page_records),
                   _Alignof(litryn_text_display_page_records), (const void **)&r->pages);
    if (s == LITRYN_OK && (r->view.storage_bytes > l.storage_bytes ||
                           r->view.page_count > (l.storage_bytes - r->view.storage_bytes) /
                                                    sizeof(litryn_text_display_page_records)))
    {
        s = LITRYN_ERROR_LIMIT;
    }
    r->view.storage_bytes += s == LITRYN_OK ? r->view.page_count * sizeof(*r->pages) : 0;
    /* First the pages whose records stand as the previous display holds them; then each page's
     * paper and lines, and the records of the rest, standing where their lines do. */
    const litryn_line_compose_patch *carry =
        litryn_line_compose_patch_from(composition, litryn_text_display_composition(q->previous));
    const litryn_edit_range every = {.end = o ? o->composition->line_count : 0,
                                     .length = c.line_count};
    const size_t before = 0;
    const litryn_edit_index change =
        carry ? carry->made.lines : (litryn_edit_index){&every, &before, 1};
    line_rows rows = {.r = r, .o = o, .change = &change};
    if (o)
    {
        rows.read = litryn_text_display_read(o);
    }
    s = s == LITRYN_OK ? name_lines(&rows, &g) : s;
    size_t range = 0;
    for (size_t p = 0; s == LITRYN_OK && p < g.page_count; ++p)
    {
        if (!litryn_glyph_geometry_built(&g, p))
        {
            ++r->view.unbuilt_pages;
            r->view.unbuilt_lines += g.pages[p].line_count;
        }
        if (!g.pages[p].held || !litryn_text_display_page_exact(&r->view, p))
        {
            continue;
        }
        if (!o || !litryn_text_display_page_exact(o, p) ||
            o->page_store[p].line_count != g.pages[p].line_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            continue;
        }
        ++r->view.taken_pages;
        for (; range < g.placed_count && g.placed[range].page < p; ++range)
        {
        }
        share_page(r, &g, range, o, p, p, carry, &r->pages[p]);
    }
    s = s == LITRYN_OK ? (g.flow ? frame_paper(r, &model) : paper(r, q->page)) : s;
    s = s == LITRYN_OK ? place_lines(r, &g, g.flow ? &flow : NULL, o) : s;
    s = s == LITRYN_OK && r->verify ? lines_found_by_composition(r) : s;
    s = s == LITRYN_OK ? build_pages(r, q, &g, o) : s;
    s = s == LITRYN_OK ? number_paint(r, l.storage_bytes) : s;
    s = s == LITRYN_OK ? match_pages(r, q->previous, l.storage_bytes) : s;
    if (s == LITRYN_OK && o)
    {
        s = carry_origins(&rows, &g, l.storage_bytes);
    }
    s = s == LITRYN_OK && g.flow ? rank_exact_lines(r) : s;
    if (s == LITRYN_OK)
    {
        capture_release(r);
    }
    if (s != LITRYN_OK)
    {
        litryn_text_display_destroy(r);
        return s;
    }
    r->composition = patch.stamp;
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

/* What lines of one flow count from: the first of them. */
static page_bases counted_from(const litryn_glyph_geometry_line *l)
{
    page_bases b = {.page = l->page, .cluster = l->first_cluster, .glyph = l->first_glyph};
    b.from[l->flow].composition = l->composition_line;
    b.from[l->flow].paragraph = l->paragraph;
    b.from[l->flow].logical = l->logical_start;
    return b;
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
           x->turn_measure == y->turn_measure && x->rest == y->rest &&
           x->right_to_left == y->right_to_left && x->nudge[0] == y->nudge[0] &&
           x->nudge[1] == y->nudge[1] &&
           x->first_cluster - a->cluster == y->first_cluster - b->cluster &&
           x->cluster_count == y->cluster_count &&
           x->first_glyph - a->glyph == y->first_glyph - b->glyph &&
           x->glyph_count == y->glyph_count;
}

/* Whether framed lines `la` and `lb` stand in boxes with the same edges in one frame and column,
 * and their lanes' columns alike. */
static bool line_boxes_equal(const litryn_text_display_view *da, size_t la,
                             const litryn_text_display_view *db, size_t lb)
{
    for (unsigned column = 0; column < (da->lanes || db->lanes ? 2u : 1u); ++column)
    {
        litryn_line_box x =
            litryn_text_display_page_box(da, litryn_text_display_line_page(da, la), la, column);
        litryn_line_box y =
            litryn_text_display_page_box(db, litryn_text_display_line_page(db, lb), lb, column);
        x.page = y.page = 0;
        x.order = y.order = 0;
        if (!litryn_line_box_equal(x, y))
        {
            return false;
        }
    }
    return true;
}

bool litryn_text_display_lines_stand(const litryn_text_display_view *a, size_t la,
                                     const litryn_text_display_view *b, size_t lb, size_t count)
{
    page_bases x = {0};
    page_bases y = {0};
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_glyph_geometry_line p = litryn_text_display_line_at(a, la + k);
        const litryn_glyph_geometry_line q = litryn_text_display_line_at(b, lb + k);
        if (!k)
        {
            x = counted_from(&p);
            y = counted_from(&q);
        }
        if (!lines_equal(&p, &x, &q, &y) || a->framed != b->framed ||
            (a->framed && !line_boxes_equal(a, la + k, b, lb + k)))
        {
            return false;
        }
    }
    return true;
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
        litryn_text_line_end ea = {0};
        litryn_text_line_end eb = {0};
        if (xa.turned && (litryn_text_display_line_end(da, la, &ea) !=
                              litryn_text_display_line_end(db, lb, &eb) ||
                          ea.inline_at != eb.inline_at || !turn_equal(&ea.turn, &eb.turn)))
        {
            return LITRYN_OK;
        }
        if (da->framed)
        {
            const litryn_line_box x = litryn_text_display_line_box(da, la);
            const litryn_line_box y = litryn_text_display_line_box(db, lb);
            if (x.page - pa != y.page - pb ||
                (ranks ? x.order != ranks[lb]
                       : x.order - a.from[xa.flow].composition !=
                             y.order - b.from[xb.flow].composition) ||
                !line_boxes_equal(da, la, db, lb) ||
                litryn_text_display_source_line(da,
                                                litryn_text_display_line_composition_line(da, la)) -
                        a.line !=
                    litryn_text_display_source_line(
                        db, litryn_text_display_line_composition_line(db, lb)) -
                        b.line)
            {
                return LITRYN_OK;
            }
        }
        const size_t ra0 = litryn_text_display_rules_from(da, la);
        const size_t rb0 = litryn_text_display_rules_from(db, lb);
        const size_t count = litryn_text_display_rules_from(da, la + 1) - ra0;
        if (count != litryn_text_display_rules_from(db, lb + 1) - rb0)
        {
            return LITRYN_OK;
        }
        for (size_t k = 0; k < count; ++k)
        {
            const litryn_text_rule x = litryn_text_display_rule_at(da, ra0 + k);
            const litryn_text_rule y = litryn_text_display_rule_at(db, rb0 + k);
            if (x.page - pa != y.page - pb || !litryn_text_rule_alike(&x, &y) ||
                !index_same(x.gradient, da, y.gradient, db))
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
        a->framed != b->framed || a->lanes != b->lanes || a->overset != b->overset ||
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
        const litryn_text_rule x = litryn_text_display_rule_at(a, i);
        const litryn_text_rule y = litryn_text_display_rule_at(b, i);
        if (x.page != y.page || x.line != y.line || !litryn_text_rule_alike(&x, &y) ||
            !index_same(x.gradient, a, y.gradient, b))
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
