#include "typesetting_shape.h"

static litryn_typesetting_run_group group_of(const litryn_typesetting_run *record)
{
    const bool tracked = record->key.tracking.numerator != 0;
    return (litryn_typesetting_run_group){.face = record->face,
                                          .tracked = tracked,
                                          .negative = tracked && record->key.tracking.negative};
}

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
    litryn_typesetting_run_group next = {0};
    for (size_t i = runs->length; i-- > 0;)
    {
        const litryn_typesetting_run_group here = group_of(&records[i]);
        records[i].group_length = 1;
        if (i + 1 < runs->length && here.face.value == next.face.value &&
            here.tracked == next.tracked && here.negative == next.negative)
        {
            records[i].group_length += records[i + 1].group_length;
        }
        next = here;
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
    litryn_typesetting_run_group group = group_of(r);
    group.past = r->group_length < end - i ? i + r->group_length : end;
    return group;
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
        if (i == from)
        {
            q.first[LITRYN_TYPESETTING_SCALARS] = first.scalar;
            q.first[LITRYN_TYPESETTING_GRAPHEMES] = first.grapheme;
            q.first[LITRYN_TYPESETTING_GLYPHS] = first.glyph;
            q.first[LITRYN_TYPESETTING_CLUSTERS] = first.cluster;
        }
        q.first_run = i == from ? first.run : q.first_run + delta.run;
        q.runs += delta.run;
        q.run_base += delta.run;
        if (rekeyed && !segment->made)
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

/* Paragraphs and their clusters are in logical order. Find the last piece
 * starting strictly before byte, then search its clusters in their original
 * storage. If byte lies in a gap, that piece's end is the next cluster,
 * even across a run of empty paragraphs. */
size_t litryn_typesetting_cluster_lower(const litryn_typesetting_view *view, size_t byte)
{
    if (!view->cluster_count || !byte)
    {
        return 0;
    }
    size_t lo = 0;
    size_t hi = view->piece_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_typesetting_piece *p = &view->pieces[mid];
        const size_t start =
            p->paragraphs[p->paragraph - p->paragraph_delta].logical_start + p->logical;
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
    lo = piece->first[LITRYN_TYPESETTING_CLUSTERS];
    hi = litryn_typesetting_piece_end(view, piece, LITRYN_TYPESETTING_CLUSTERS);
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
