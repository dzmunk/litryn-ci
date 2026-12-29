#include "typesetting_shape.h"

litryn_result litryn_shape_take_runs(litryn_vector *runs, litryn_shape_run_block **out)
{
    if (!runs->length)
    {
        *out = NULL;
        return LITRYN_OK;
    }
    void *memory = NULL;
    const litryn_result status = litryn_allocate(runs->allocator, sizeof(litryn_shape_run_block),
                                                 _Alignof(litryn_shape_run_block), &memory);
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* Seal the fresh records once. A cut inside a group can still skip
     * directly from the first kept run to its end. */
    litryn_typesetting_run *records = runs->data;
    for (size_t i = runs->length; i-- > 0;)
    {
        records[i].group_length = 1;
        if (i + 1 < runs->length && records[i].face.value == records[i + 1].face.value)
        {
            records[i].group_length += records[i + 1].group_length;
        }
    }
    litryn_shape_run_block *block = memory;
    *block = (litryn_shape_run_block){.records = *runs, .references = 1};
    *runs = (litryn_vector){0};
    *out = block;
    return LITRYN_OK;
}

void litryn_shape_drop_runs(litryn_shape_run_block *block)
{
    if (block && !--block->references)
    {
        const litryn_allocator allocator = block->records.allocator;
        litryn_vector_destroy(&block->records);
        litryn_deallocate(allocator, block, sizeof(*block), _Alignof(litryn_shape_run_block));
    }
}

void litryn_shape_drop_pieces(litryn_vector *pieces)
{
    const litryn_typesetting_piece *p = pieces->data;
    for (size_t i = 0; i < pieces->length; ++i)
    {
        litryn_shape_drop_runs(p[i].run_block);
    }
    litryn_vector_destroy(pieces);
}

static const litryn_typesetting_piece *run_piece(const litryn_typesetting_view *view, size_t i)
{
    /* Upper bound skips paragraphs without any runs. */
    size_t lo = 0;
    size_t hi = view->piece_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (view->pieces[mid].first_run <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return &view->pieces[lo];
}

litryn_typesetting_run_group litryn_typesetting_group_at(const litryn_typesetting_view *view,
                                                         size_t i)
{
    const litryn_typesetting_piece *p = run_piece(view, i);
    const size_t end = p + 1 == view->pieces + view->piece_count ? view->run_count : p[1].first_run;
    const litryn_typesetting_run *runs = p->run_block->records.data;
    const litryn_typesetting_run *r = &runs[i - p->run_base];
    return (litryn_typesetting_run_group){
        .face = r->face, .past = r->group_length < end - i ? i + r->group_length : end};
}

litryn_typesetting_run_view litryn_typesetting_run_at(const litryn_typesetting_view *view, size_t i)
{
    const litryn_typesetting_piece *p = run_piece(view, i);
    const litryn_typesetting_run *runs = p->run_block->records.data;
    const litryn_typesetting_run *r = &runs[i - p->run_base];
    return (litryn_typesetting_run_view){
        .record = r,
        .index = i,
        .paragraph = r->paragraph + p->paragraph_delta,
        .logical_start = r->logical_start + p->logical,
        .context_start = r->context_start + p->logical,
        .first_glyph = r->first_glyph + p->delta[LITRYN_TYPESETTING_GLYPHS],
        .first_cluster = r->first_cluster + p->delta[LITRYN_TYPESETTING_CLUSTERS]};
}

static bool piece_same(const litryn_typesetting_piece *a, const litryn_typesetting_piece *c)
{
    for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        if (a->delta[k] != c->delta[k])
        {
            return false;
        }
    }
    return a->run_block == c->run_block && a->run_base == c->run_base && a->chunk == c->chunk &&
           a->runs == c->runs && a->logical == c->logical && a->items == c->items &&
           a->paragraph_delta == c->paragraph_delta;
}

/* The piece of `v` holding paragraph i's records: the last starting at or before it. */
const litryn_typesetting_piece *litryn_typesetting_paragraph_piece(const litryn_typesetting_view *v,
                                                                   size_t i)
{
    size_t lo = 0;
    size_t hi = v->piece_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (v->pieces[mid].paragraph <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return &v->pieces[lo];
}

size_t litryn_typesetting_next_styled(const litryn_typesetting_view *view, size_t i)
{
    const litryn_typesetting_piece *piece = litryn_typesetting_paragraph_piece(view, i);
    const size_t distance = piece->paragraphs[i - piece->paragraph_delta].chunk_next_styled;
    if (distance && distance < piece->paragraph_end - i)
    {
        return i + distance;
    }
    for (const litryn_typesetting_piece *next = piece + 1; next != view->pieces + view->piece_count;
         ++next)
    {
        if (next->first_styled != SIZE_MAX)
        {
            return next->first_styled;
        }
    }
    return SIZE_MAX;
}

/* A head can cover several earlier pieces. All four cuts are at
 * the same logical boundary. No head owns a paragraph or a run record. */
static litryn_result head_pieces(litryn_vector *pieces, const litryn_typesetting_view *view,
                                 const litryn_shape_head *head,
                                 const litryn_typesetting_paragraph *now)
{
    const litryn_typesetting_paragraph was = litryn_typesetting_paragraph_at(view, head->prior);
    const litryn_typesetting_run_view run = litryn_typesetting_run_at(view, was.first_run);
    const size_t from[] = {was.first_scalar, was.first_grapheme, run.first_glyph,
                           run.first_cluster};
    const size_t first[] = {head->first.scalar, head->first.grapheme, head->first.glyph,
                            head->first.cluster};
    const litryn_typesetting_piece *start =
        litryn_typesetting_seek(view, LITRYN_TYPESETTING_SCALARS, was.first_scalar);
    const size_t end = was.first_scalar + head->count.scalar;
    for (const litryn_typesetting_piece *p = start;
         p != view->pieces + view->piece_count && p->first[LITRYN_TYPESETTING_SCALARS] < end; ++p)
    {
        litryn_typesetting_piece q = *p;
        for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
        {
            q.delta[k] += first[k] - from[k];
            q.first[k] = p == start ? first[k] : p->first[k] + first[k] - from[k];
        }
        q.runs += now->first_run - was.first_run;
        q.logical += now->logical_start - was.logical_start;
        q.items += now->first_item - was.first_item;
        q.first_run = now->first_run;
        q.run_block = NULL;
        q.run_base = 0;
        q.paragraph = q.paragraph_end = head->paragraph;
        q.paragraphs = NULL;
        q.paragraph_delta = 0;
        q.first_styled = SIZE_MAX;
        const litryn_result r = litryn_vector_append(pieces, &q, 1);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

/* Place the shared records before the piece with their paragraph.
 * Advancing the four deltas skips just those records in fresh storage. */
litryn_result litryn_shape_fresh_pieces(litryn_vector *pieces, litryn_typesetting_piece fresh,
                                        litryn_typesetting_paragraph *paragraphs,
                                        const litryn_typesetting_view *view,
                                        const litryn_shape_head *heads, size_t count)
{
    const size_t end = fresh.paragraph_end;
    size_t styled = fresh.first_styled;
    for (size_t i = 0; i <= count; ++i)
    {
        fresh.paragraph_end = i == count ? end : heads[i].paragraph;
        if (fresh.paragraph < fresh.paragraph_end || !count)
        {
            if (count)
            {
                fresh.first_styled = styled < fresh.paragraph_end ? styled : SIZE_MAX;
                for (size_t j = fresh.paragraph; j < fresh.paragraph_end; ++j)
                {
                    litryn_typesetting_paragraph *p = &paragraphs[j];
                    p->first_scalar -= fresh.delta[LITRYN_TYPESETTING_SCALARS];
                    p->first_grapheme -= fresh.delta[LITRYN_TYPESETTING_GRAPHEMES];
                    if (j == styled)
                    {
                        styled = p->chunk_next_styled ? j + p->chunk_next_styled : SIZE_MAX;
                    }
                }
            }
            const litryn_result r = litryn_vector_append(pieces, &fresh, 1);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        if (i == count)
        {
            break;
        }
        const litryn_shape_head *head = &heads[i];
        const litryn_result r = head_pieces(pieces, view, head, &paragraphs[head->paragraph]);
        if (r != LITRYN_OK)
        {
            return r;
        }
        fresh.paragraph = head->paragraph;
        fresh.first_run = head->first.run;
        const size_t start[] = {head->first.scalar, head->first.grapheme, head->first.glyph,
                                head->first.cluster};
        const size_t held[] = {head->count.scalar, head->count.grapheme, head->count.glyph,
                               head->count.cluster};
        for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
        {
            fresh.first[k] = start[k] + held[k];
            fresh.delta[k] += held[k];
        }
    }
    return LITRYN_OK;
}

/* The segment's intersection with each piece it spans. Only the first
 * piece may start inside a piece. Its first record numbers are already
 * known from the preceding segments. Every later piece starts where it
 * did, moved by the same deltas. All displacements are modular. */
litryn_result litryn_shape_add_pieces(litryn_vector *pieces, const litryn_typesetting_view *view,
                                      litryn_shape_segment *segment, size_t *next_styled,
                                      litryn_shape_counts first, litryn_shape_counts delta,
                                      litryn_shape_run_block *rekeyed, size_t key_start,
                                      litryn_stage_count *counted)
{
    const size_t from = segment->from;
    const size_t to = from + segment->count;
    segment->has_caps = false;
    const litryn_typesetting_piece *p = litryn_typesetting_paragraph_piece(view, from);
    while (p != view->pieces && p[-1].paragraph == from)
    {
        --p;
    }
    const litryn_typesetting_piece *start = p;
    const size_t offset[] = {[LITRYN_TYPESETTING_SCALARS] = delta.scalar,
                             [LITRYN_TYPESETTING_GRAPHEMES] = delta.grapheme,
                             [LITRYN_TYPESETTING_GLYPHS] = delta.glyph,
                             [LITRYN_TYPESETTING_CLUSTERS] = delta.cluster};
    for (size_t i = from; i < to; ++p)
    {
        counted->walked += !segment->made;
        litryn_typesetting_piece q = *p;
        for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
        {
            q.delta[k] += offset[k];
            q.first[k] += offset[k];
        }
        if (p == start)
        {
            q.first[LITRYN_TYPESETTING_SCALARS] = first.scalar;
            q.first[LITRYN_TYPESETTING_GRAPHEMES] = first.grapheme;
            q.first[LITRYN_TYPESETTING_GLYPHS] = first.glyph;
            q.first[LITRYN_TYPESETTING_CLUSTERS] = first.cluster;
        }
        q.first_run = i == from ? first.run : q.first_run + delta.run;
        q.runs += delta.run;
        q.run_base += delta.run;
        if (rekeyed && !segment->made && q.run_block)
        {
            q.run_block = rekeyed;
            q.run_base = first.run - key_start;
        }
        q.logical += segment->byte;
        q.items += segment->item;
        q.paragraph_delta += segment->at - from;
        q.paragraph = i - from + segment->at;
        q.first_styled = SIZE_MAX;
        const size_t stop = p->paragraph_end < to ? p->paragraph_end : to;
        while (*next_styled < stop)
        {
            const litryn_typesetting_paragraph styled =
                litryn_typesetting_paragraph_at(view, *next_styled);
            if (*next_styled >= i)
            {
                if (q.first_styled == SIZE_MAX)
                {
                    q.first_styled = *next_styled - from + segment->at;
                }
                segment->has_caps |= styled.has_cap;
            }
            *next_styled = litryn_typesetting_next_styled(view, *next_styled);
            ++counted->walked;
        }
        i = stop;
        q.paragraph_end = i - from + segment->at;
        litryn_typesetting_piece *last =
            pieces->length ? (litryn_typesetting_piece *)pieces->data + pieces->length - 1 : NULL;
        if (last && last->paragraph_end == q.paragraph && piece_same(last, &q))
        {
            last->paragraph_end = q.paragraph_end;
            if (last->first_styled == SIZE_MAX)
            {
                last->first_styled = q.first_styled;
            }
            continue;
        }
        const litryn_result status = litryn_vector_append(pieces, &q, 1);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

/* Locate the piece before the boundary, then search within it.
 * A storage cut can be inside a paragraph. A piece without clusters
 * instead takes its position from its first paragraph. */
size_t litryn_typesetting_cluster_lower(const litryn_typesetting_view *view, size_t byte)
{
    if (!view->cluster_count || !byte)
    {
        return 0;
    }
    const unsigned kind = LITRYN_TYPESETTING_CLUSTERS;
    size_t lo = 0;
    size_t hi = view->piece_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_typesetting_piece *p = &view->pieces[mid];
        const size_t first = p->first[kind];
        const size_t start =
            first < litryn_typesetting_piece_end(view, p, kind)
                ? litryn_typesetting_cluster_in(p, first).logical_start
                : p->paragraphs[p->paragraph - p->paragraph_delta].logical_start + p->logical;
        if (start < byte)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_typesetting_piece *piece = &view->pieces[lo];
    lo = piece->first[kind];
    hi = litryn_typesetting_piece_end(view, piece, kind);
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (litryn_typesetting_cluster_in(piece, mid).logical_start < byte)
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
