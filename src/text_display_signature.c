#include "text_display_internal.h"
#include <string.h>

/* The boxes capture gives a page and, in a frame flow, a line: shared with the signer, which signs
 * a page before capture places anything. */
litryn_result litryn_text_display_uniform_box(const litryn_page_box *prototype,
                                              litryn_layout_unit measure,
                                              const litryn_glyph_geometry_page *page,
                                              litryn_page_box *out)
{
    litryn_page_box p = prototype ? *prototype
                                  : (litryn_page_box){.paper_width = measure,
                                                      .paper_height = page->block_extent,
                                                      .body_right = measure,
                                                      .body_bottom = page->block_extent};
    p.consumed_flow_extent = page->block_extent;
    p.blank = page->blank;
    p.overfull = page->overfull;
    REQUIRE(litryn_page_box_valid(p));
    REQUIRE(p.body_right - p.body_left == measure);
    *out = p;
    return LITRYN_OK;
}

static bool same_rational(litryn_quantity_rational x, litryn_quantity_rational y)
{
    return x.numerator == y.numerator && x.denominator == y.denominator && x.negative == y.negative;
}

static bool same_length(litryn_quantity_length x, litryn_quantity_length y)
{
    return same_rational(x.absolute, y.absolute) && same_rational(x.em, y.em);
}

litryn_result litryn_text_display_frame_box(const litryn_publishing_view *model, size_t i,
                                            const litryn_glyph_geometry_page *page,
                                            page_box_cache *cache, litryn_page_box *out)
{
    REQUIRE(i < model->page_count);
    const litryn_publishing_page *trim = &model->pages[i];
    if (!cache->held || !same_length(cache->width, trim->width) ||
        !same_length(cache->height, trim->height))
    {
        TRY(litryn_publishing_page_materialize(trim, &cache->box));
        cache->held = true;
        cache->width = trim->width;
        cache->height = trim->height;
    }
    litryn_page_box box = cache->box;
    box.consumed_flow_extent = box.body_bottom - box.body_top;
    box.blank = page->blank;
    REQUIRE(litryn_page_box_valid(box));
    *out = box;
    return LITRYN_OK;
}

/* A line's box: where it is set, its column or its lane (litryn_publishing_flow_line), moved with
 * a nudged line (litryn_glyph_geometry_line.nudge) so its regions stand in it; with `column`, its
 * column's, which stays. */
litryn_result litryn_text_display_frame_line_box(const litryn_publishing_flow_view *flow,
                                                 const litryn_glyph_geometry_line *line,
                                                 litryn_line_box *out, litryn_line_box *column_out)
{
    REQUIRE(line->input_line < flow->placed_lines);
    const litryn_publishing_flow_line *placed = &flow->lines[line->input_line];
    const size_t column = placed->column;
    REQUIRE(column < flow->column_count);
    const litryn_publishing_column_box *box = &flow->columns[column].box;
    /* A quarter-turned cell's lines stack down from its row unbounded by the column: their glyphs
     * stand turned within the cell (glyph geometry). A column's first line may rise above its top
     * by a first baseline, its baseline within it. */
    /* A nudged line is checked at the place the flow gave it. */
    REQUIRE(box->page == line->page &&
            (line->block_start - line->nudge[1] >= placed->top ||
             line->baseline - line->nudge[1] >= placed->top) &&
            (line->turned || line->block_end - line->nudge[1] <= placed->bottom) &&
            placed->left >= box->left && placed->right <= box->right && placed->top >= box->top &&
            placed->bottom <= box->bottom);
    const litryn_layout_unit dx = line->nudge[0];
    const litryn_layout_unit dy = line->nudge[1];
    REQUIRE((dx >= 0 ? placed->right <= INT64_MAX - dx : placed->left >= INT64_MIN - dx) &&
            (dy >= 0 ? placed->bottom <= INT64_MAX - dy : placed->top >= INT64_MIN - dy));
    *out = (litryn_line_box){placed->left + dx,   placed->top + dy, placed->right + dx,
                             placed->bottom + dy, line->page,       line->input_line,
                             box->frame};
    if (column_out)
    {
        *column_out = (litryn_line_box){box->left,  box->top,         box->right, box->bottom,
                                        line->page, line->input_line, box->frame};
    }
    return LITRYN_OK;
}

/* Page signatures. Unsigned LEB128, signed values zigzag first: exact, never hashed. A writer
 * stores the bytes that fit its room and counts them all: one that ran out writes again into
 * room for its length. */
typedef struct signature_writer
{
    unsigned char *data;
    size_t length, room;
} signature_writer;

static void put(signature_writer *w, litryn_u64 x)
{
    do
    {
        const unsigned char low = (unsigned char)(x & 0x7fu);
        x >>= 7;
        if (w->length < w->room)
        {
            w->data[w->length] = (unsigned char)(low | (x ? 0x80u : 0u));
        }
        ++w->length;
    } while (x);
}

static void put_signed(signature_writer *w, litryn_i64 x)
{
    const litryn_u64 u = (litryn_u64)x;
    put(w, (u << 1) ^ (x < 0 ? UINT64_MAX : 0));
}

/* A colour, then its ink when it has one: the colour's high word says which. */
static void put_color(signature_writer *w, litryn_u32 color, const litryn_ink *ink)
{
    put(w, color | (litryn_u64)(ink->space != 0) << 32);
    if (ink->space)
    {
        put(w, ink->space | (litryn_u64)ink->flags << 8 | (litryn_u64)ink->spot << 32);
        put(w, ink->value[0] | (litryn_u64)ink->value[1] << 16 | (litryn_u64)ink->value[2] << 32 |
                   (litryn_u64)ink->value[3] << 48);
    }
}

/* The spans over [from, to), clipped and relative to from: what struck_cluster and cluster_color
 * read for a line whose bytes start at from + 1 (or at zero). */
static void put_spans(signature_writer *w, const litryn_text_display_strike *spans,
                      const litryn_text_display_color *colors, size_t count, size_t from, size_t to)
{
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const size_t start = spans ? spans[mid].logical_start : colors[mid].logical_start;
        const size_t length = spans ? spans[mid].logical_length : colors[mid].logical_length;
        if (start + length <= from)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    for (size_t i = lo; i < count; ++i)
    {
        const size_t start = spans ? spans[i].logical_start : colors[i].logical_start;
        const size_t end = start + (spans ? spans[i].logical_length : colors[i].logical_length);
        if (start >= to)
        {
            break;
        }
        const size_t a = start > from ? start : from;
        const size_t b = end < to ? end : to;
        put(w, 1 + a - from);
        put(w, b - a);
        if (colors)
        {
            put_color(w, colors[i].color, &colors[i].ink);
        }
    }
    put(w, 0);
}

/* Gradient `index` (plus one) of the request: the index and, by content, its form and stops, so
 * equal signatures name equal gradients by equal indices. */
static void put_gradient(signature_writer *w, const litryn_text_display_request *q,
                         litryn_u32 index)
{
    put(w, index);
    const litryn_gradient *g =
        q->gradients && index && index <= q->gradient_count ? &q->gradients[index - 1] : NULL;
    const litryn_gradient_stop *stop = NULL;
    size_t count = 0;
    if (!g || !litryn_stop_table_gradient(q->stops, g->stops, &stop, &count))
    {
        return; /* Capture refuses it. */
    }
    put(w, g->radial | (litryn_u64)g->angle.negative << 1);
    put(w, count);
    put(w, g->angle.numerator);
    put(w, g->angle.denominator);
    for (size_t k = 0; k < count; ++k)
    {
        put(w, stop[k].at.numerator);
        put(w, stop[k].at.denominator);
        put_color(w, stop[k].rgb, &stop[k].ink);
    }
}

/* The gradients of the colour spans over [from, to), in span order (put_gradient). */
static void put_gradients(signature_writer *w, const litryn_text_display_request *q, size_t from,
                          size_t to)
{
    if (!q->gradient_count)
    {
        put(w, 0);
        return;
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
    for (size_t i = lo; i < q->color_count && q->colors[i].logical_start < to; ++i)
    {
        const litryn_text_display_color *c = &q->colors[i];
        if (c->gradient)
        {
            put_gradient(w, q, c->gradient);
        }
    }
    put(w, 0);
}

/* An underline's lines over [from, to), as put_spans writes spans, with each line's parts and its
 * gradient (put_gradient). */
static void put_lines(signature_writer *w, const litryn_text_display_request *q,
                      const litryn_text_display_line *lines, size_t count, size_t from, size_t to)
{
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (lines[mid].logical_start + lines[mid].logical_length <= from)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    for (size_t i = lo; i < count; ++i)
    {
        const size_t start = lines[i].logical_start;
        const size_t end = start + lines[i].logical_length;
        if (start >= to)
        {
            break;
        }
        const size_t a = start > from ? start : from;
        const size_t b = end < to ? end : to;
        put(w, 1 + a - from);
        put(w, b - a);
        put_color(w, lines[i].color, &lines[i].ink);
        put(w, lines[i].set);
        const litryn_quantity_length parts[] = {lines[i].width, lines[i].offset};
        for (size_t k = 0; k < 2; ++k)
        {
            put(w, parts[k].absolute.numerator);
            put(w, parts[k].absolute.denominator);
            put(w, parts[k].absolute.negative);
        }
        put(w, lines[i].join);
        if (lines[i].gradient)
        {
            put_gradient(w, q, lines[i].gradient);
        }
        put(w, lines[i].dash_count);
        const litryn_quantity_length *dash = NULL;
        size_t n = 0;
        if (!litryn_stop_table_dash(q->stops, lines[i].dash, &dash, &n))
        {
            n = 0;
        }
        for (size_t k = 0; k < n; ++k)
        {
            put(w, dash[k].absolute.numerator);
            put(w, dash[k].absolute.denominator);
        }
    }
    put(w, 0);
}

/* Whether line x has a signature: its paragraph's plan is recorded and the line is not turned (a
 * turned line stands where its path or its turned cell puts it, which no signature holds). */
bool litryn_text_display_line_signable(const litryn_text_display_signer *g,
                                       const litryn_glyph_geometry_line *x)
{
    const litryn_text_display_request *q = g->q;
    const size_t par = x->paragraph;
    return par < q->paragraph_identity_count && q->paragraph_identities[par] &&
           g->first_lines[par] <= x->composition_line && !x->turned;
}

/* A page signature's start: its counts and its page box, before its lines. */
/* A hang the face's own margin data or a `protrusion-amounts` table set, which only signatures of
 * lines with one hold. */
static void sign_sources(signature_writer *w, const litryn_glyph_geometry_line *x)
{
    if (x->left_source >= LITRYN_MARGIN_PROTRUSION_FONT ||
        x->right_source >= LITRYN_MARGIN_PROTRUSION_FONT)
    {
        put(w, x->left_source);
        put(w, x->right_source);
    }
}

static void sign_page_box(signature_writer *w, const litryn_glyph_geometry_page *page,
                          const litryn_page_box *box)
{
    put(w, page->line_count);
    put(w, page->cluster_count);
    put_signed(w, page->block_extent);
    put(w, (page->blank ? 1u : 0u) | (page->overfull ? 2u : 0u));
    const litryn_i64 boxes[] = {
        box->paper_width, box->paper_height, box->body_left,           box->body_top,
        box->body_right,  box->body_bottom,  box->consumed_flow_extent};
    for (size_t i = 0; i < sizeof(boxes) / sizeof(boxes[0]); ++i)
    {
        put_signed(w, boxes[i]);
    }
    put(w, (box->source_page ? 1u : 0u) | (box->blank ? 2u : 0u) | (box->overfull ? 4u : 0u));
}

static void sign_page(signature_writer *w, const litryn_text_display_signer *g,
                      const litryn_glyph_geometry_page *page,
                      const litryn_glyph_geometry_line *lines, const litryn_page_box *box,
                      const litryn_line_box *line_boxes)
{
    const litryn_text_display_request *q = g->q;
    const litryn_glyph_geometry_line *base = page->line_count ? &lines[0] : NULL;
    sign_page_box(w, page, box);
    for (size_t l = 0; l < page->line_count; ++l)
    {
        const litryn_glyph_geometry_line *x = &lines[l];
        put(w, q->paragraph_identities[x->paragraph]);
        put(w, x->composition_line - g->first_lines[x->paragraph]);
        put(w, x->paragraph - base->paragraph);
        put_signed(w, (litryn_i64)(x->composition_line - base->composition_line));
        put_signed(w, (litryn_i64)(x->input_line - base->input_line));
        put_signed(w, (litryn_i64)(x->logical_start - base->logical_start));
        put(w, x->logical_length);
        put(w, x->cluster_count);
        const litryn_i64 values[] = {x->block_start,
                                     x->baseline,
                                     x->block_end,
                                     x->logical_inline_advance,
                                     x->optical_inline_advance,
                                     x->inline_origin,
                                     x->left_protrusion,
                                     x->right_protrusion};
        for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i)
        {
            put_signed(w, values[i]);
        }
        sign_sources(w, x);
        if (line_boxes)
        {
            const litryn_line_box *lb = &line_boxes[l];
            put_signed(w, lb->left);
            put_signed(w, lb->top);
            put_signed(w, lb->right);
            put_signed(w, lb->bottom);
            put_signed(w, (litryn_i64)(lb->order - base->input_line));
            put(w, lb->frame);
        }
        const size_t from = x->logical_start ? x->logical_start - 1 : 0;
        const size_t to = x->logical_start + x->logical_length;
        put(w, x->logical_start ? 1u : 0u);
        put_spans(w, q->strikes, NULL, q->strike_count, from, to);
        put_spans(w, q->underlines, NULL, q->underline_count, from, to);
        put_spans(w, q->overlines, NULL, q->overline_count, from, to);
        put_spans(w, NULL, q->colors, q->color_count, from, to);
        put_gradients(w, q, from, to);
        for (size_t kind = 0; kind < 3; ++kind)
        {
            put_lines(w, q, q->rule_lines[kind], q->rule_line_counts[kind], from, to);
        }
        put_lines(w, q, q->strokes, q->stroke_count, from, to);
    }
}

/* What a line's clusters and glyphs follow from apart from where it stands: its plan entry and
 * line in it, its extent and advances, its height about its baseline and the spans over its
 * bytes. Two lines with equal signatures in comparable displays have equal records once
 * translated by the difference of their baselines and inline origins. */
static void sign_line(signature_writer *w, const litryn_text_display_signer *g,
                      const litryn_glyph_geometry_line *x)
{
    const litryn_text_display_request *q = g->q;
    put(w, q->paragraph_identities[x->paragraph]);
    put(w, x->composition_line - g->first_lines[x->paragraph]);
    put(w, x->logical_length);
    put(w, x->cluster_count);
    const litryn_i64 values[] = {x->baseline - x->block_start, x->block_end - x->baseline,
                                 x->logical_inline_advance,    x->optical_inline_advance,
                                 x->left_protrusion,           x->right_protrusion};
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i)
    {
        put_signed(w, values[i]);
    }
    sign_sources(w, x);
    const size_t from = x->logical_start ? x->logical_start - 1 : 0;
    const size_t to = x->logical_start + x->logical_length;
    put(w, x->logical_start ? 1u : 0u);
    put_spans(w, q->strikes, NULL, q->strike_count, from, to);
    put_spans(w, q->underlines, NULL, q->underline_count, from, to);
    put_spans(w, q->overlines, NULL, q->overline_count, from, to);
    put_spans(w, NULL, q->colors, q->color_count, from, to);
    put_gradients(w, q, from, to);
    for (size_t kind = 0; kind < 3; ++kind)
    {
        put_lines(w, q, q->rule_lines[kind], q->rule_line_counts[kind], from, to);
    }
    put_lines(w, q, q->strokes, q->stroke_count, from, to);
}

static litryn_u64 signature_hash(const unsigned char *p, size_t n)
{
    litryn_u64 h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < n; ++i)
    {
        h = (h ^ p[i]) * UINT64_C(1099511628211);
    }
    return h;
}

static size_t signature_start(const litryn_text_display_view *d, size_t page)
{
    return page ? d->signature_ends[page - 1] : 0;
}

/* Find the first exact page with these bytes, or its empty slot. In particular a
 * running story paints only its own page. Indexing all its identical empty pages
 * separately would make quadratic work for every copy of the story. */
static size_t page_slot(const litryn_text_display_signer *g, const litryn_text_display_view *o,
                        const unsigned char *bytes, size_t n)
{
    size_t k = (size_t)signature_hash(bytes, n) & (g->slots - 1);
    while (g->table[k])
    {
        const size_t i = g->table[k] - 1;
        const size_t at = signature_start(o, i);
        if (o->signature_ends[i] - at == n && !memcmp(o->signatures + at, bytes, n))
        {
            break;
        }
        k = (k + 1) & (g->slots - 1);
    }
    return k;
}

static size_t line_signature_start(const litryn_text_display_view *d, size_t line)
{
    return line ? d->line_signature_ends[line - 1] : 0;
}

litryn_result litryn_text_display_signer_rebind(litryn_text_display_signer *g,
                                                const litryn_text_display_request *q,
                                                const litryn_publishing_flow_result *flow)
{
    if (!g)
    {
        return LITRYN_OK;
    }
    g->q = q;
    if (flow && g->framed)
    {
        TRY(litryn_publishing_flow_get(flow, &g->flow));
        TRY(litryn_publishing_get(g->flow.publishing, &g->model));
    }
    return LITRYN_OK;
}

void litryn_text_display_signer_destroy(litryn_text_display_signer *g)
{
    if (!g)
    {
        return;
    }
    litryn_deallocate(g->allocator, g->bytes, g->capacity, 1);
    litryn_deallocate(g->allocator, g->ends, g->pages * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(g->allocator, g->matches, g->pages * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(g->allocator, g->lines_from, g->pages * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(g->allocator, g->deferred, g->pages * sizeof(bool), _Alignof(bool));
    litryn_deallocate(g->allocator, g->table, g->slots * sizeof(size_t), _Alignof(size_t));
    litryn_vector_destroy(&g->line_bytes);
    litryn_vector_destroy(&g->line_ends);
    litryn_deallocate(g->allocator, g->line_table, g->line_slots * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(g->allocator, g, sizeof(*g), _Alignof(litryn_text_display_signer));
}

litryn_result litryn_text_display_signer_create(litryn_allocator a,
                                                const litryn_text_display_request *q,
                                                const size_t *first_lines,
                                                const litryn_publishing_flow_result *flow,
                                                size_t pages, litryn_text_display_signer **out)
{
    REQUIRE(q && out && first_lines && q->paragraph_identities && q->paragraph_identity_count &&
            (flow ? !q->inline_measure : q->inline_measure > 0));
    litryn_text_display_signer *g = NULL;
    TRY(litryn_allocate(a, sizeof(*g), _Alignof(litryn_text_display_signer), (void **)&g));
    *g = (litryn_text_display_signer){
        .allocator = a, .q = q, .first_lines = first_lines, .framed = flow != NULL, .pages = pages};
    litryn_result s = litryn_vector_init(&g->line_bytes, a, 1, 1);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&g->line_ends, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK && flow)
    {
        s = litryn_publishing_flow_get(flow, &g->flow);
        if (s == LITRYN_OK)
        {
            s = litryn_publishing_get(g->flow.publishing, &g->model);
        }
    }
    if (s == LITRYN_OK)
    {
        s = litryn_text_display_copy(a, NULL, pages, sizeof(size_t), _Alignof(size_t),
                                     (const void **)&g->ends);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_text_display_copy(a, NULL, pages, sizeof(size_t), _Alignof(size_t),
                                     (const void **)&g->matches);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_text_display_copy(a, NULL, pages, sizeof(size_t), _Alignof(size_t),
                                     (const void **)&g->lines_from);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_text_display_copy(a, NULL, pages, sizeof(bool), _Alignof(bool),
                                     (const void **)&g->deferred);
    }
    for (size_t i = 0; s == LITRYN_OK && i < pages; ++i)
    {
        g->matches[i] = SIZE_MAX;
        g->lines_from[i] = SIZE_MAX;
        g->deferred[i] = false;
    }
    const litryn_text_display *previous = q->previous;
    const litryn_text_display_view *o = previous ? litryn_text_display_view_of(previous) : NULL;
    g->comparable = s == LITRYN_OK && o && o->signature_ends && o->framed == g->framed &&
                    o->inline_measure == q->inline_measure &&
                    o->resource_namespace == q->resource_namespace;
    g->indexed = g->comparable && q->local && q->local->plan_generation &&
                 o->plan_generation == q->local->plan_generation && o->line_signature_ends &&
                 o->page_count == pages;
    if (g->comparable && !g->indexed)
    {
        g->slots = 2;
        while (s == LITRYN_OK && g->slots < 2 * o->page_count)
        {
            s = g->slots > SIZE_MAX / 4 ? LITRYN_ERROR_LIMIT : LITRYN_OK;
            g->slots *= 2;
        }
        if (s == LITRYN_OK)
        {
            s = litryn_text_display_copy(a, NULL, g->slots, sizeof(size_t), _Alignof(size_t),
                                         (const void **)&g->table);
        }
        /* Only exact pages: a pending one has no records to take. */
        for (size_t i = 0; s == LITRYN_OK && i < o->exact_pages; ++i)
        {
            const size_t at = signature_start(o, i);
            const size_t n = o->signature_ends[i] - at;
            if (!n || !litryn_text_display_page_exact(o, i))
            {
                continue;
            }
            /* A running story leaves most of the paper empty. Index the first such
             * page as usual and compare its bytes before hashing another. */
            if (!o->page_store[i].line_count)
            {
                if (!g->empty)
                {
                    g->empty = i + 1;
                }
                else if (!q->verify)
                {
                    const size_t first = signature_start(o, g->empty - 1);
                    if (o->signature_ends[g->empty - 1] - first == n &&
                        !memcmp(o->signatures + first, o->signatures + at, n))
                    {
                        continue;
                    }
                }
            }
            const size_t k = page_slot(g, o, o->signatures + at, n);
            if (!g->table[k])
            {
                g->table[k] = i + 1;
            }
        }
        if (s != LITRYN_OK)
        {
            g->slots = g->table ? g->slots : 0;
        }
        /* The previous display's lines by signature, when it signed them. */
        if (s == LITRYN_OK && o->line_signature_ends && o->line_count)
        {
            g->line_slots = 2;
            while (s == LITRYN_OK && g->line_slots < 2 * o->line_count)
            {
                s = g->line_slots > SIZE_MAX / 4 ? LITRYN_ERROR_LIMIT : LITRYN_OK;
                g->line_slots *= 2;
            }
            if (s == LITRYN_OK)
            {
                s = litryn_text_display_copy(a, NULL, g->line_slots, sizeof(size_t),
                                             _Alignof(size_t), (const void **)&g->line_table);
            }
            if (s != LITRYN_OK)
            {
                g->line_slots = g->line_table ? g->line_slots : 0;
            }
            for (size_t i = 0; s == LITRYN_OK && i < o->exact_lines; ++i)
            {
                const size_t at = line_signature_start(o, i);
                const size_t n = o->line_signature_ends[i] - at;
                if (!n || !litryn_text_display_line_exact(o, i))
                {
                    continue;
                }
                size_t k = (size_t)signature_hash(o->line_signatures + at, n) & (g->line_slots - 1);
                while (g->line_table[k])
                {
                    k = (k + 1) & (g->line_slots - 1);
                }
                g->line_table[k] = i + 1;
            }
        }
    }
    else
    {
        g->slots = 0;
    }
    if (s != LITRYN_OK)
    {
        litryn_text_display_signer_destroy(g);
        return s;
    }
    *out = g;
    return LITRYN_OK;
}

/* Room for `more` signature bytes after the signer's. */
/* The previous display's page `source`, whose lines are named for page `page`: its line chunk's,
 * read by geometry for their placement, advances and counts. */
static const litryn_glyph_geometry_line *named_lines(litryn_text_display_signer *g,
                                                     const litryn_text_display_view *o, size_t page,
                                                     size_t source)
{
    static const litryn_glyph_geometry_line none = {0};
    g->lines_from[page] = source;
    const litryn_text_display_line_chunk *k = o->page_lines[source].chunk;
    return k ? k->lines : &none;
}

/* The previous display's line i as its page's line chunk holds it, for its advances and counts. */
static const litryn_glyph_geometry_line *line_of(const litryn_text_display_view *o, size_t i)
{
    const litryn_text_display_page_lines *e = &o->page_lines[litryn_text_display_line_page(o, i)];
    return &e->chunk->lines[i - e->first_line];
}

static litryn_result signature_room(litryn_text_display_signer *g, size_t more)
{
    if (more <= g->capacity - g->length)
    {
        return LITRYN_OK;
    }
    size_t capacity = g->capacity ? g->capacity : 256;
    while (capacity - g->length < more)
    {
        if (capacity > SIZE_MAX / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        capacity *= 2;
    }
    unsigned char *grown = NULL;
    TRY(litryn_allocate(g->allocator, capacity, 1, (void **)&grown));
    if (g->length)
    {
        memcpy(grown, g->bytes, g->length);
    }
    litryn_deallocate(g->allocator, g->bytes, g->capacity, 1);
    g->bytes = grown;
    g->capacity = capacity;
    return LITRYN_OK;
}

/* The display whose signatures a page or line takes in place of signing it: the previous one,
 * where it is the plan generation's the composition read (`indexed`). */
static const litryn_text_display_view *signature_source(const litryn_text_display_signer *g)
{
    return g->indexed ? litryn_text_display_view_of(g->q->previous) : NULL;
}

/* Whether a page without a signature was left unsigned (litryn_text_display_defer_page) rather
 * than unsignable: each of its lines has a signature. */
static bool unsigned_page(const litryn_text_display_view *o, size_t page)
{
    for (size_t l = o->page_store[page].first_line;
         l < o->page_store[page].first_line + o->page_store[page].line_count; ++l)
    {
        if (o->line_signature_ends[l] == line_signature_start(o, l))
        {
            return false;
        }
    }
    return true;
}

/* Whether the plan generation's page at the same index has the same counts and box, its lines
 * from `first` on. */
static bool same_head(const litryn_text_display_view *o, size_t page,
                      const litryn_glyph_geometry_page *record, const litryn_page_box *box,
                      size_t first)
{
    if (page >= o->page_count || o->page_store[page].first_line != first ||
        o->page_store[page].line_count != record->line_count)
    {
        return false;
    }
    unsigned char head[128];
    signature_writer w = {.data = head, .room = sizeof(head)};
    sign_page_box(&w, record, box);
    const size_t at = signature_start(o, page);
    if (o->signature_ends[page] == at && unsigned_page(o, page))
    {
        /* Left unsigned: its head from its record and box. */
        unsigned char was[128];
        signature_writer x = {.data = was, .room = sizeof(was)};
        sign_page_box(&x, &o->page_store[page], &o->page_boxes[page]);
        return w.length <= w.room && x.length == w.length && !memcmp(was, head, w.length);
    }
    return w.length <= w.room && o->signature_ends[page] - at > w.length &&
           !memcmp(o->signatures + at, head, w.length);
}

/* Where a page's lines stood in the plan generation's display: in place before the changed
 * paragraphs, moved by their growth after them (`after`). SIZE_MAX where they could not. */
static size_t first_was(const litryn_text_display_local *local,
                        const litryn_glyph_geometry_page *record, bool after)
{
    if (!after)
    {
        return record->first_line;
    }
    return record->first_line >= local->lines ? record->first_line - local->lines + local->lines_was
                                              : SIZE_MAX;
}

/* The plan generation's page at the same index, with the same counts and box and no line
 * of a changed paragraph: its lines all before them or all after them. */
static bool local_page(const litryn_text_display_view *o, const litryn_text_display_local *local,
                       size_t page, const litryn_glyph_geometry_page *record,
                       const litryn_glyph_geometry_line *lines, const litryn_page_box *box)
{
    bool before = false, after = false;
    for (size_t l = 0; l < record->line_count; ++l)
    {
        if (lines[l].paragraph >= local->paragraph &&
            lines[l].paragraph - local->paragraph < local->count)
        {
            return false;
        }
        before |= lines[l].paragraph < local->paragraph;
        after |= lines[l].paragraph >= local->paragraph;
    }
    return !(before && after) && same_head(o, page, record, box, first_was(local, record, after));
}

/* Copy the proven page and line signatures to the next page being signed. */
static litryn_result take_signatures(litryn_text_display_signer *g, size_t page,
                                     const litryn_text_display_view *o,
                                     const litryn_glyph_geometry_page *record)
{
    const size_t at = signature_start(o, page);
    const size_t n = o->signature_ends[page] - at;
    TRY(signature_room(g, n));
    memcpy(g->bytes + g->length, o->signatures + at, n);
    g->length += n;
    g->ends[g->signed_pages++] = g->length;
    /* Taken from a page left unsigned: unsigned too, until it is built (sign_late). */
    g->deferred[g->signed_pages - 1] = !n && unsigned_page(o, page);
    REQUIRE(g->line_ends.length == record->first_line);
    const size_t first = o->page_store[page].first_line;
    const size_t count = o->page_store[page].line_count;
    if (!count)
    {
        return LITRYN_OK;
    }
    const size_t from = line_signature_start(o, first);
    const size_t to = o->line_signature_ends[first + count - 1];
    TRY(litryn_vector_reserve(&g->line_bytes, g->line_bytes.length + (to - from)));
    TRY(litryn_vector_reserve(&g->line_ends, g->line_ends.length + count));
    const size_t base = g->line_bytes.length;
    TRY(litryn_vector_append(&g->line_bytes, o->line_signatures + from, to - from));
    size_t *ends = (size_t *)g->line_ends.data + g->line_ends.length;
    for (size_t k = 0; k < count; ++k)
    {
        ends[k] = base + (o->line_signature_ends[first + k] - from);
    }
    g->line_ends.length += count;
    g->counted.copied += count;
    return LITRYN_OK;
}

/* Whether the page just signed from `start` signs as the previous display's page `i`, its lines
 * too. */
static bool signed_as(const litryn_text_display_signer *g, const litryn_text_display_view *o,
                      size_t i, size_t start)
{
    const size_t at = signature_start(o, i);
    const size_t n = g->length - start;
    if (o->signature_ends[i] != at &&
        (o->signature_ends[i] - at != n || memcmp(o->signatures + at, g->bytes + start, n)))
    {
        return false;
    }
    const size_t *ends = g->line_ends.data;
    const size_t first = o->page_store[i].first_line;
    const size_t count = o->page_store[i].line_count;
    const size_t mine = g->line_ends.length - count;
    for (size_t k = 0; k < count; ++k)
    {
        const size_t a = line_signature_start(o, first + k);
        const size_t b = mine + k ? ends[mine + k - 1] : 0;
        if (o->line_signature_ends[first + k] - a != ends[mine + k] - b ||
            memcmp(o->line_signatures + a, (const unsigned char *)g->line_bytes.data + b,
                   ends[mine + k] - b))
        {
            return false;
        }
    }
    return true;
}

/* Whether every line of a page can be signed, and if so the page's box. */
static litryn_result page_box_of(litryn_text_display_signer *g, size_t page,
                                 const litryn_glyph_geometry_page *record,
                                 const litryn_glyph_geometry_line *lines, bool *signable,
                                 litryn_page_box *box)
{
    *signable = true;
    for (size_t l = 0; l < record->line_count; ++l)
    {
        *signable &= litryn_text_display_line_signable(g, &lines[l]);
    }
    *box = (litryn_page_box){0};
    if (!*signable)
    {
        return LITRYN_OK;
    }
    if (g->framed)
    {
        return litryn_text_display_frame_box(&g->model, page, record, &g->trims, box);
    }
    return litryn_text_display_uniform_box(g->q->page, g->q->inline_measure, record, box);
}

/* A signable page's signature appended after the signer's bytes. */
static litryn_result write_page(litryn_text_display_signer *g,
                                const litryn_glyph_geometry_page *record,
                                const litryn_glyph_geometry_line *lines, const litryn_page_box *box)
{
    /* Up to a page's lines of boxes on the stack; a longer page's are allocated. */
    litryn_line_box stack_boxes[64];
    litryn_line_box *boxes = NULL;
    size_t box_bytes = 0;
    if (g->framed && record->line_count)
    {
        if (record->line_count <= sizeof(stack_boxes) / sizeof(stack_boxes[0]))
        {
            boxes = stack_boxes;
        }
        else
        {
            REQUIRE(record->line_count <= SIZE_MAX / sizeof(litryn_line_box));
            box_bytes = record->line_count * sizeof(litryn_line_box);
            TRY(litryn_allocate(g->allocator, box_bytes, _Alignof(litryn_line_box),
                                (void **)&boxes));
        }
        litryn_result s = LITRYN_OK;
        for (size_t l = 0; s == LITRYN_OK && l < record->line_count; ++l)
        {
            s = litryn_text_display_frame_line_box(&g->flow, &lines[l], &boxes[l], NULL);
        }
        if (s != LITRYN_OK)
        {
            if (box_bytes)
            {
                litryn_deallocate(g->allocator, boxes, box_bytes, _Alignof(litryn_line_box));
            }
            return s;
        }
    }
    signature_writer w = {.data = g->capacity ? g->bytes + g->length : NULL,
                          .room = g->capacity ? g->capacity - g->length : 0};
    sign_page(&w, g, record, lines, box, boxes);
    litryn_result s = LITRYN_OK;
    if (w.length > w.room)
    {
        s = signature_room(g, w.length);
        if (s == LITRYN_OK)
        {
            w = (signature_writer){.data = g->bytes + g->length, .room = w.length};
            sign_page(&w, g, record, lines, box, boxes);
        }
    }
    if (s == LITRYN_OK)
    {
        g->length += w.length;
    }
    if (box_bytes)
    {
        litryn_deallocate(g->allocator, boxes, box_bytes, _Alignof(litryn_line_box));
    }
    return s;
}

/* Each line's signature appended in line order, signable or not (an empty signature matches
 * nothing). */
static litryn_result sign_lines(litryn_text_display_signer *g,
                                const litryn_glyph_geometry_page *record,
                                const litryn_glyph_geometry_line *lines)
{
    REQUIRE(g->line_ends.length == record->first_line);
    TRY(litryn_vector_reserve(&g->line_ends, g->line_ends.length + record->line_count));
    g->counted.made += record->line_count;
    for (size_t l = 0; l < record->line_count; ++l)
    {
        if (litryn_text_display_line_signable(g, &lines[l]))
        {
            litryn_vector *b = &g->line_bytes;
            signature_writer w = {.data = b->capacity ? (unsigned char *)b->data + b->length : NULL,
                                  .room = b->capacity ? b->capacity - b->length : 0};
            sign_line(&w, g, &lines[l]);
            if (w.length > w.room)
            {
                TRY(litryn_vector_reserve(b, b->length + w.length));
                w = (signature_writer){.data = (unsigned char *)b->data + b->length,
                                       .room = w.length};
                sign_line(&w, g, &lines[l]);
            }
            b->length += w.length;
        }
        TRY(litryn_vector_append(&g->line_ends, &g->line_bytes.length, 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_text_display_sign_page(void *user, size_t page,
                                            const litryn_glyph_geometry_page *record,
                                            const litryn_glyph_geometry_line *lines,
                                            size_t *previous_page,
                                            const litryn_glyph_geometry_line **previous_lines)
{
    litryn_text_display_signer *g = user;
    REQUIRE(g && record && previous_page && previous_lines && page == g->signed_pages &&
            page < g->pages && (!record->line_count || lines));
    *previous_page = SIZE_MAX;
    *previous_lines = NULL;
    const litryn_text_display_request *q = g->q;
    bool signable = true;
    litryn_page_box box = {0};
    TRY(page_box_of(g, page, record, lines, &signable, &box));
    const size_t start = g->length;
    /* With no lines, sign_page writes only sign_page_box. Compare every input
     * of that box against the first exact empty page, even on mixed paper.
     * Verification builds the ordinary index and signs each page afresh. */
    bool check_empty = false;
    if (!record->line_count && g->empty)
    {
        const litryn_text_display_view *o = litryn_text_display_view_of(q->previous);
        const size_t i = g->empty - 1;
        const litryn_glyph_geometry_page *was = &o->page_store[i];
        if (record->cluster_count == was->cluster_count &&
            record->block_extent == was->block_extent && record->blank == was->blank &&
            record->overfull == was->overfull && litryn_page_box_equal(box, o->page_boxes[i]))
        {
            if (!q->verify)
            {
                TRY(take_signatures(g, i, o, record));
                g->matches[page] = i;
                ++g->matched;
                *previous_page = i;
                return LITRYN_OK;
            }
            check_empty = true;
        }
    }
    /* A page the paragraph-local proof takes is the previous page at its index, unsigned; under
     * verify it is signed and must sign as that page. */
    const litryn_text_display_view *source = signable ? signature_source(g) : NULL;
    const bool local =
        source && q->local && local_page(source, q->local, page, record, lines, &box);
    if (local && !q->verify)
    {
        TRY(take_signatures(g, page, source, record));
    }
    else
    {
        if (signable)
        {
            TRY(write_page(g, record, lines, &box));
        }
        g->ends[page] = g->length;
        ++g->signed_pages;
        TRY(sign_lines(g, record, lines));
    }
    REQUIRE(!local || !q->verify || signed_as(g, source, page, start));
    if (local && q->verify && source->signature_ends[page] == signature_start(source, page))
    {
        /* Taken unsigned as its source was left: without a page signature, as take leaves it. */
        g->length = start;
        g->ends[page] = start;
        g->deferred[page] = true;
    }
    if (local && g->indexed)
    {
        if (!litryn_text_display_page_exact(source, page))
        {
            return LITRYN_OK;
        }
        g->matches[page] = page;
        ++g->matched;
        ++g->taken;
        *previous_page = page;
        *previous_lines = named_lines(g, source, page, page);
        return LITRYN_OK;
    }
    const size_t n = g->length - start;
    if (!n || !g->comparable)
    {
        return LITRYN_OK;
    }
    const litryn_text_display_view *o = litryn_text_display_view_of(q->previous);
    if (g->indexed)
    {
        const bool exact = page < o->page_count && litryn_text_display_page_exact(o, page);
        const size_t at = exact ? signature_start(o, page) : 0;
        if (exact && o->signature_ends[page] - at == n &&
            !memcmp(o->signatures + at, g->bytes + start, n))
        {
            g->matches[page] = page;
            ++g->matched;
            *previous_page = page;
            *previous_lines = named_lines(g, o, page, page);
        }
        return LITRYN_OK;
    }
    const size_t k = page_slot(g, o, g->bytes + start, n);
    REQUIRE(!check_empty || g->table[k] == g->empty);
    if (g->table[k])
    {
        const size_t i = g->table[k] - 1;
        g->matches[page] = i;
        ++g->matched;
        g->taken += local;
        *previous_page = i;
        *previous_lines = named_lines(g, o, page, i);
    }
    return LITRYN_OK;
}

/* The display take_page compares a page with: with the request's `local`, the plan generation's
 * (signature_source); none without it, whose inputs beyond the lines' composition (spans, rules,
 * colours) nothing proves unchanged. */
static const litryn_text_display_view *take_source(const litryn_text_display_signer *g)
{
    return g->q->local ? signature_source(g) : NULL;
}

bool litryn_text_display_signer_defers(const litryn_text_display_signer *g)
{
    return g && g->q->local;
}

/* Whether a page's input lines all stand before the edited paragraphs or all after them (`after`),
 * none of theirs. */
static bool local_lines(const litryn_text_display_signer *g, const litryn_text_display_local *local,
                        const size_t (*ranges)[2], size_t count, bool *after)
{
    const size_t paragraphs = g->q->paragraph_identity_count;
    if (local->paragraph >= paragraphs || local->count > paragraphs - local->paragraph ||
        g->first_lines[local->paragraph] == SIZE_MAX)
    {
        return false;
    }
    /* The edited paragraphs' lines (an input line is its composition line), to the next line of a
     * paragraph after them. */
    const size_t from = g->first_lines[local->paragraph];
    size_t to = SIZE_MAX;
    for (size_t i = local->paragraph + local->count; i < paragraphs && to == SIZE_MAX; ++i)
    {
        to = g->first_lines[i];
    }
    bool before = false;
    *after = false;
    for (size_t r = 0; r < count; ++r)
    {
        if (ranges[r][0] < to && ranges[r][1] > (ranges[r][0] < from ? from - ranges[r][0] : 0))
        {
            return false;
        }
        before |= ranges[r][1] && ranges[r][0] < from;
        *after |= ranges[r][1] && ranges[r][0] >= to;
    }
    return !(before && *after);
}

litryn_result litryn_text_display_take_page(void *user, size_t page,
                                            const litryn_glyph_geometry_page *record,
                                            const size_t (*ranges)[2], size_t count,
                                            size_t *previous_page,
                                            const litryn_glyph_geometry_line **previous)
{
    litryn_text_display_signer *g = user;
    REQUIRE(g && record && previous_page && previous && page >= g->signed_pages &&
            page < g->pages && (!count || ranges));
    *previous_page = SIZE_MAX;
    *previous = NULL;
    const litryn_text_display_request *q = g->q;
    const litryn_text_display_local *local = q->local;
    const litryn_text_display_view *source = take_source(g);
    if (!source)
    {
        return LITRYN_OK;
    }
    bool after = false;
    if (!local_lines(g, local, ranges, count, &after))
    {
        return LITRYN_OK;
    }
    litryn_page_box box = {0};
    if (g->framed)
    {
        TRY(litryn_text_display_frame_box(&g->model, page, record, &g->trims, &box));
    }
    else
    {
        TRY(litryn_text_display_uniform_box(q->page, q->inline_measure, record, &box));
    }
    if (!same_head(source, page, record, &box, first_was(local, record, after)))
    {
        return LITRYN_OK;
    }
    *previous = named_lines(g, source, page, page);
    /* Under verify, placed and signed as any page, then compared with what is taken here: only the
     * page it would take is named, for the stop. Otherwise its signatures are taken in page order
     * (litryn_text_display_took_page). */
    const bool exact = litryn_text_display_page_exact(source, page);
    if (g->indexed)
    {
        if (exact)
        {
            *previous_page = page;
            g->matches[page] = q->verify ? g->matches[page] : page;
            g->matched += !q->verify;
            g->taken += !q->verify;
        }
        return LITRYN_OK;
    }
    const size_t at = signature_start(source, page);
    const size_t n = source->signature_ends[page] - at;
    if (!n || !g->slots)
    {
        return LITRYN_OK;
    }
    const litryn_text_display_view *o = litryn_text_display_view_of(q->previous);
    const size_t k = page_slot(g, o, source->signatures + at, n);
    if (g->table[k])
    {
        const size_t i = g->table[k] - 1;
        *previous_page = i;
        if (!q->verify)
        {
            g->matches[page] = i;
            ++g->matched;
            ++g->taken;
            *previous = named_lines(g, o, page, i);
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_text_display_took_page(void *user, size_t page,
                                            const litryn_glyph_geometry_page *record,
                                            const litryn_glyph_geometry_line *lines)
{
    (void)lines;
    litryn_text_display_signer *g = user;
    REQUIRE(g && record && page == g->signed_pages && page < g->pages);
    const litryn_text_display_view *source = take_source(g);
    REQUIRE(source);
    return take_signatures(g, page, source, record);
}

litryn_result litryn_text_display_defer_page(void *user, size_t page,
                                             const litryn_glyph_geometry_page *record,
                                             const litryn_glyph_geometry_line *lines)
{
    litryn_text_display_signer *g = user;
    REQUIRE(g && record && page == g->signed_pages && page < g->pages &&
            (!record->line_count || lines));
    g->ends[page] = g->length;
    ++g->signed_pages;
    g->deferred[page] = true;
    return sign_lines(g, record, lines);
}

/* A page left unsigned signed now, as it is built: its signature written after the others, then
 * moved to its place and every later page's moved past it; `n` its length. */
static litryn_result sign_late(litryn_text_display_signer *g, size_t page,
                               const litryn_glyph_geometry_page *record,
                               const litryn_glyph_geometry_line *lines, size_t *n)
{
    const size_t end = g->length;
    bool signable = true;
    litryn_page_box box = {0};
    TRY(page_box_of(g, page, record, lines, &signable, &box));
    if (signable)
    {
        TRY(write_page(g, record, lines, &box));
    }
    *n = g->length - end;
    const size_t at = g->ends[page];
    if (*n && end > at)
    {
        unsigned char *made = NULL;
        const litryn_result s = litryn_allocate(g->allocator, *n, 1, (void **)&made);
        if (s != LITRYN_OK)
        {
            g->length = end; /* Unsigned still, as it was. */
            *n = 0;
            return s;
        }
        memcpy(made, g->bytes + end, *n);
        memmove(g->bytes + at + *n, g->bytes + at, end - at);
        memcpy(g->bytes + at, made, *n);
        litryn_deallocate(g->allocator, made, *n, 1);
    }
    for (size_t i = page; i < g->signed_pages; ++i)
    {
        g->ends[i] += *n;
    }
    g->deferred[page] = false;
    return LITRYN_OK;
}

litryn_result litryn_text_display_sign_built(litryn_text_display_signer *g,
                                             const litryn_glyph_geometry_result *geometry)
{
    litryn_glyph_geometry_view v;
    TRY(litryn_glyph_geometry_get(geometry, &v));
    REQUIRE(g && v.page_count == g->signed_pages);
    for (size_t p = 0; p < v.page_count; ++p)
    {
        if (g->deferred[p] && litryn_glyph_geometry_built(&v, p))
        {
            size_t n = 0;
            TRY(sign_late(g, p, &v.pages[p], v.lines + v.pages[p].first_line, &n));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_text_display_sign_deferred(void *user, size_t page,
                                                const litryn_glyph_geometry_page *record,
                                                const litryn_glyph_geometry_line *lines,
                                                size_t *previous_page,
                                                const litryn_glyph_geometry_line **previous_lines)
{
    litryn_text_display_signer *g = user;
    REQUIRE(g && record && previous_page && previous_lines && page < g->signed_pages &&
            g->deferred[page] && (!record->line_count || lines));
    *previous_page = SIZE_MAX;
    *previous_lines = NULL;
    size_t n = 0;
    TRY(sign_late(g, page, record, lines, &n));
    const size_t at = g->ends[page] - n;
    const litryn_text_display_view *o =
        g->comparable ? litryn_text_display_view_of(g->q->previous) : NULL;
    if (!n || !o)
    {
        return LITRYN_OK;
    }
    if (g->indexed)
    {
        const bool exact = page < o->page_count && litryn_text_display_page_exact(o, page);
        const size_t from = exact ? signature_start(o, page) : 0;
        if (exact && o->signature_ends[page] - from == n &&
            !memcmp(o->signatures + from, g->bytes + at, n))
        {
            g->matches[page] = page;
            ++g->matched;
            *previous_page = page;
            *previous_lines = named_lines(g, o, page, page);
        }
        return LITRYN_OK;
    }
    const size_t k = page_slot(g, o, g->bytes + at, n);
    if (g->table[k])
    {
        const size_t i = g->table[k] - 1;
        g->matches[page] = i;
        ++g->matched;
        *previous_page = i;
        *previous_lines = named_lines(g, o, page, i);
    }
    return LITRYN_OK;
}

/* Whether the previous display's line i is signed as `bytes` with the record's clusters. */
static bool line_signed_as(const litryn_text_display_view *o, size_t i, const unsigned char *bytes,
                           size_t n, const litryn_glyph_geometry_line *record)
{
    const size_t at = line_signature_start(o, i);
    return o->line_signature_ends[i] - at == n && !memcmp(o->line_signatures + at, bytes, n) &&
           litryn_text_display_line_placed(o, i)->cluster_count == record->cluster_count;
}

litryn_result litryn_text_display_sign_line(void *user, size_t line,
                                            const litryn_glyph_geometry_line *record,
                                            size_t *previous_line,
                                            const litryn_glyph_geometry_line **previous)
{
    litryn_text_display_signer *g = user;
    REQUIRE(g && record && previous_line && previous && line < g->line_ends.length);
    *previous_line = SIZE_MAX;
    *previous = NULL;
    const size_t *ends = g->line_ends.data;
    const size_t start = line ? ends[line - 1] : 0;
    const size_t n = ends[line] - start;
    if (!n || (!g->line_slots && !g->indexed))
    {
        return LITRYN_OK;
    }
    ++g->counted.compared;
    const unsigned char *bytes = (const unsigned char *)g->line_bytes.data + start;
    const litryn_text_display_view *o = litryn_text_display_view_of(g->q->previous);
    if (g->indexed)
    {
        /* The line it was: at its index before the edited paragraphs, and after them at its index
         * moved by the changed paragraphs' growth in lines. */
        const litryn_text_display_local *local = g->q->local;
        size_t was = line;
        if (record->paragraph >= local->paragraph &&
            record->paragraph - local->paragraph >= local->edited)
        {
            was = line + local->lines_was >= local->lines ? line + local->lines_was - local->lines
                                                          : SIZE_MAX;
        }
        const bool exact = was < o->line_count && litryn_text_display_line_exact(o, was);
        const size_t at = exact ? line_signature_start(o, was) : 0;
        if (exact && o->line_signature_ends[was] - at == n &&
            !memcmp(o->line_signatures + at, bytes, n) &&
            litryn_text_display_line_placed(o, was)->cluster_count == record->cluster_count)
        {
            ++g->matched_lines;
            *previous_line = was;
            *previous = line_of(o, was);
        }
        return LITRYN_OK;
    }
    /* Of the previous lines signed the same (a text repeating its words has several), the one
     * nearest where the lines before it moved to: moved lines run together, so the line at the
     * last match's distance is tried first, and the composition's patch then proves that one. */
    const size_t near = g->line_moved_later
                            ? (line >= g->line_moved ? line - g->line_moved : SIZE_MAX)
                            : (line <= SIZE_MAX - g->line_moved ? line + g->line_moved : SIZE_MAX);
    size_t best = SIZE_MAX, distance = SIZE_MAX;
    if (near < o->exact_lines && litryn_text_display_line_exact(o, near) &&
        line_signed_as(o, near, bytes, n, record))
    {
        best = near;
    }
    for (size_t k = (size_t)signature_hash(bytes, n) & (g->line_slots - 1);
         best != near && g->line_table[k]; k = (k + 1) & (g->line_slots - 1))
    {
        const size_t i = g->line_table[k] - 1;
        const size_t anchor = near != SIZE_MAX ? near : line;
        const size_t d = i > anchor ? i - anchor : anchor - i;
        if (d < distance && line_signed_as(o, i, bytes, n, record))
        {
            best = i;
            distance = d;
        }
    }
    if (best != SIZE_MAX)
    {
        ++g->matched_lines;
        *previous_line = best;
        *previous = line_of(o, best);
        g->line_moved_later = best < line;
        g->line_moved = best < line ? line - best : best - line;
    }
    return LITRYN_OK;
}

/* A 32-bit record index (see litryn_glyph_geometry_cluster), refused rather than truncated. */
