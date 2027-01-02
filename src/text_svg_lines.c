#include "text_svg_internal.h"

/* Line `line`'s draws from draw k, read one by one. */
static line_head head_scan(litryn_text_display_records_reader *r, size_t k, size_t end, size_t line)
{
    line_head h = {.first = k,
                   .line = line,
                   .x = INT64_MAX,
                   .y = INT64_MAX,
                   .right = INT64_MIN,
                   .bottom = INT64_MIN,
                   .cluster = SIZE_MAX,
                   .logical = SIZE_MAX};
    for (; k < end; ++k)
    {
        const litryn_text_draw d = litryn_text_display_read_draw(r, k);
        const litryn_glyph_geometry_glyph *g = &d.geometry;
        if (g->line != line)
        {
            break;
        }
        const size_t start = litryn_text_display_read_cluster(r, g->cluster).logical_start;
        h.x = g->inline_origin < h.x ? g->inline_origin : h.x;
        h.y = g->block_origin < h.y ? g->block_origin : h.y;
        h.right = g->inline_origin > h.right ? g->inline_origin : h.right;
        h.bottom = g->block_origin > h.bottom ? g->block_origin : h.bottom;
        h.cluster = g->cluster < h.cluster ? g->cluster : h.cluster;
        h.logical = start < h.logical ? start : h.logical;
        h.shaded = h.shaded || litryn_text_display_read_style(r, &d)->gradient;
    }
    h.end = k;
    return h;
}

/* Line `line`'s draws from draw k as `was` gives them relative to its first draw, when the page
 * holds them so (that many draws of the line, and no more): false otherwise. */
static bool head_moved(litryn_text_display_records_reader *r, size_t k, size_t end,
                       const litryn_glyph_geometry_glyph *first,
                       const litryn_text_svg_line_head *was, line_head *out)
{
    if (!was->draws || was->shaded || was->draws > end - k)
    {
        return false;
    }
    const size_t line = first->line;
    const size_t after = k + was->draws;
    if (litryn_text_display_read_draw(r, after - 1).geometry.line != line ||
        (after < end && litryn_text_display_read_draw(r, after).geometry.line == line))
    {
        return false;
    }
    const litryn_glyph_geometry_glyph g = *first;
    const size_t start = litryn_text_display_read_cluster(r, g.cluster).logical_start;
    if (was->cluster > g.cluster || was->logical > start)
    {
        return false;
    }
    *out = (line_head){.first = k,
                       .end = after,
                       .line = line,
                       .x = (litryn_i64)((litryn_u64)g.inline_origin - was->x),
                       .y = (litryn_i64)((litryn_u64)g.block_origin - was->y),
                       .right = (litryn_i64)((litryn_u64)g.inline_origin + was->right),
                       .bottom = (litryn_i64)((litryn_u64)g.block_origin + was->bottom),
                       .cluster = g.cluster - was->cluster,
                       .logical = start - was->logical,
                       .copied = true};
    return true;
}

/* Room for one more head, and for the line it is handed over as. */
static litryn_result head_room(writer *w)
{
    if (w->head_count < w->head_capacity)
    {
        return LITRYN_OK;
    }
    const size_t width = sizeof(line_head) + (w->paging ? sizeof(*w->painted) : 0);
    const size_t grown = w->head_capacity ? 2 * w->head_capacity : 64;
    const size_t room = w->limits.storage_bytes > w->temporary_bytes
                            ? (w->limits.storage_bytes - w->temporary_bytes) / width
                            : 0;
    if (grown - w->head_capacity > room)
    {
        return LITRYN_ERROR_LIMIT;
    }
    line_head *heads = NULL;
    litryn_text_svg_painted_line *painted = NULL;
    TRY(litryn_allocate(w->bytes.allocator, grown * sizeof(line_head), _Alignof(line_head),
                        (void **)&heads));
    const litryn_result made =
        w->paging ? litryn_allocate(w->bytes.allocator, grown * sizeof(*painted),
                                    _Alignof(litryn_text_svg_painted_line), (void **)&painted)
                  : LITRYN_OK;
    if (made != LITRYN_OK)
    {
        litryn_deallocate(w->bytes.allocator, heads, grown * sizeof(line_head),
                          _Alignof(line_head));
        return made;
    }
    if (w->head_count)
    {
        memcpy(heads, w->heads, w->head_count * sizeof(line_head));
        if (painted)
        {
            memcpy(painted, w->painted, w->head_count * sizeof(*painted));
        }
    }
    litryn_text_svg_heads_release(w);
    w->temporary_bytes += grown * width;
    w->heads = heads;
    w->painted = painted;
    w->head_capacity = grown;
    return LITRYN_OK;
}

void litryn_text_svg_heads_release(writer *w)
{
    litryn_deallocate(w->bytes.allocator, w->heads, w->head_capacity * sizeof(line_head),
                      _Alignof(line_head));
    litryn_deallocate(w->bytes.allocator, w->painted,
                      w->painted ? w->head_capacity * sizeof(*w->painted) : 0,
                      _Alignof(litryn_text_svg_painted_line));
    w->temporary_bytes -=
        w->head_capacity * (sizeof(line_head) + (w->painted ? sizeof(*w->painted) : 0));
    w->heads = NULL;
    w->painted = NULL;
    w->head_capacity = 0;
}

/* Page p's lines in draw order (w->heads), each read once for the run's bases and its glyph runs.
 * A line whose text is known from where it last stood (litryn_text_svg_paging.line) reads its head
 * from its first draw, its records being that line's moved whole; under verify_copies every line
 * is read draw by draw, and a head known must agree. */
litryn_result litryn_text_svg_page_heads(writer *w, const litryn_text_display_view *v, size_t p)
{
    if (w->head_view == (const void *)v && w->head_page == p)
    {
        return LITRYN_OK;
    }
    w->head_view = NULL;
    w->head_count = 0;
    const litryn_glyph_geometry_page held = litryn_text_display_page_at(v, p);
    const litryn_glyph_geometry_page *page = &held;
    const size_t end = page->first_glyph + page->glyph_count;
    litryn_text_svg_paging *paging = w->paging;
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, p);
    size_t last = SIZE_MAX;
    for (size_t k = page->first_glyph; k < end;)
    {
        const litryn_glyph_geometry_glyph g = litryn_text_display_read_draw(&records, k).geometry;
        const size_t line = g.line;
        /* A page's lines follow one another in draw order, each once. */
        if (last != SIZE_MAX && line <= last)
        {
            return w->status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        last = line;
        const litryn_u64 name =
            paging ? litryn_text_display_draw_name(litryn_text_display_records_at(v, p),
                                                   k - page->first_glyph)
                   : 0;
        litryn_text_svg_line_text known = {0};
        const bool known_line = name && paging->line && paging->line(paging->user, name, &known);
        line_head h;
        line_head moved;
        const bool derived = known_line && head_moved(&records, k, end, &g, &known.head, &moved);
        if (derived && !paging->verify_copies)
        {
            h = moved;
        }
        else
        {
            h = head_scan(&records, k, end, line);
            if (derived && (moved.end != h.end || moved.x != h.x || moved.y != h.y ||
                            moved.right != h.right || moved.bottom != h.bottom ||
                            moved.cluster != h.cluster || moved.logical != h.logical || h.shaded))
            {
                return w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        /* A text of as many draws from this one on is these draws'. */
        if (derived)
        {
            h.text = known.bytes;
            h.text_length = known.length;
        }
        const litryn_result roomy = head_room(w);
        if (roomy != LITRYN_OK)
        {
            return w->status = roomy;
        }
        if (w->painted)
        {
            const size_t start =
                litryn_text_display_read_cluster(&records, g.cluster).logical_start;
            w->painted[w->head_count] = (litryn_text_svg_painted_line){
                .name = name,
                .start = SIZE_MAX,
                .end = SIZE_MAX,
                .head = {.x = (litryn_u64)g.inline_origin - (litryn_u64)h.x,
                         .y = (litryn_u64)g.block_origin - (litryn_u64)h.y,
                         .right = (litryn_u64)h.right - (litryn_u64)g.inline_origin,
                         .bottom = (litryn_u64)h.bottom - (litryn_u64)g.block_origin,
                         .cluster = g.cluster - h.cluster,
                         .logical = start - h.logical,
                         .draws = h.end - h.first,
                         .shaded = h.shaded}};
        }
        w->heads[w->head_count++] = h;
        k = h.end;
    }
    w->head_view = v;
    w->head_page = p;
    return LITRYN_OK;
}
