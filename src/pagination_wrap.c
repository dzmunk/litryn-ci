#include "pagination_internal.h"

/* The blocks the wraps make in column `column`, read from the model at its first call. */
static litryn_result column_wrap_blocks(litryn_publishing_flow_result *r, size_t column,
                                        const litryn_publishing_wrap_block **out, size_t *count)
{
    if (!r->wrap_sources.blocks)
    {
        *out = NULL;
        *count = 0;
        return LITRYN_OK;
    }
    const column_wraps unread = {0};
    while (r->wrap_reads.length <= column)
    {
        TRY(litryn_vector_append(&r->wrap_reads, &unread, 1));
    }
    if (!((const column_wraps *)r->wrap_reads.data)[column].read)
    {
        const litryn_publishing_flow_column *c =
            &((const litryn_publishing_flow_column *)r->columns.data)[column];
        /* However many wraps reach the column: up to 16 read in place, as most columns are,
         * more counted and then read into place. */
        litryn_publishing_wrap_block small[16];
        size_t block_count = 0;
        const size_t first = r->wrap_blocks.length;
        TRY(litryn_publishing_wraps(r->view.publishing, c->box.frame, c->box.column, small,
                                    sizeof(small) / sizeof(*small), &block_count));
        if (block_count <= sizeof(small) / sizeof(*small))
        {
            TRY(litryn_vector_append(&r->wrap_blocks, small, block_count));
        }
        else
        {
            if (block_count > SIZE_MAX - first)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            TRY(litryn_vector_reserve(&r->wrap_blocks, first + block_count));
            size_t read = 0;
            TRY(litryn_publishing_wraps(r->view.publishing, c->box.frame, c->box.column,
                                        (litryn_publishing_wrap_block *)r->wrap_blocks.data + first,
                                        block_count, &read));
            if (read != block_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            r->wrap_blocks.length = first + block_count;
        }
        ((column_wraps *)r->wrap_reads.data)[column] =
            (column_wraps){.first = first, .count = block_count, .read = true};
    }
    const column_wraps *read = (const column_wraps *)r->wrap_reads.data + column;
    *out = read->count ? (const litryn_publishing_wrap_block *)r->wrap_blocks.data + read->first
                       : NULL;
    *count = read->count;
    return LITRYN_OK;
}

litryn_result litryn_flow_wrap_room(litryn_publishing_flow_result *r, size_t column,
                                    litryn_layout_unit used, litryn_layout_unit height,
                                    wrap_room *out,
                                    litryn_layout_unit stretches[2 * LITRYN_PUBLISHING_STRETCHES],
                                    size_t *count, litryn_layout_unit *below)
{
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[column];
    *count = 0;
    *below = used;
    const litryn_publishing_wrap_block *reaching = NULL;
    size_t block_count = 0;
    TRY(column_wrap_blocks(r, column, &reaching, &block_count));
    if (c->area_of)
    {
        /* A footnote area takes no wrap; one reaching into it, which text layout refuses
         * (3159), is the plan's error. Its blocks are its column's, from that column's top. */
        const litryn_publishing_flow_column *owner =
            &((const litryn_publishing_flow_column *)r->columns.data)[c->area_of - 1];
        const litryn_layout_unit top = c->box.top - owner->box.top;
        for (size_t k = 0; k < block_count; ++k)
        {
            if (reaching[k].bottom > top && reaching[k].top < top + (c->box.bottom - c->box.top))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        *out = PLACE_WRAP_NONE;
        return LITRYN_OK;
    }
    const litryn_layout_unit width = c->box.right - c->box.left;
    const litryn_layout_unit band = height > 0 ? height : 1;
    *count = 0;
    *below = used;
    bool met = false;
    bool next = false;
    /* Only the blocks meeting the band count from here on. */
    for (size_t k = 0; k < block_count; ++k)
    {
        if (used >= reaching[k].bottom || used + band <= reaching[k].top)
        {
            continue;
        }
        met = true;
        next |= reaching[k].column;
        *below = reaching[k].bottom > *below ? reaching[k].bottom : *below;
    }
    litryn_layout_unit room[2 * LITRYN_PUBLISHING_STRETCHES] = {0, width};
    size_t rooms = 1;
    if ((c->outline_count || c->wrap_count) && !next)
    {
        /* In a shaped frame: its outline's stretches at this band, less
         * the outline wraps across it, which the blocks cut; without room one step down,
         * counted from the column's top. */
        room[0] = c->box.left;
        room[1] = c->box.right;
        if (c->outline_count)
        {
            TRY(litryn_publishing_room(
                (const litryn_path_segment *)r->rings.data + c->outline_first, c->outline_count,
                c->outline_inset, c->box.left, c->box.right, c->box.top + used,
                c->box.top + used + height, r->allocator, room, &rooms));
        }
        if (c->wrap_count)
        {
            TRY(litryn_publishing_outline_cut(
                (const litryn_path_segment *)r->rings.data,
                (const litryn_publishing_wrap_outline *)r->wrap_outlines.data + c->wrap_first,
                c->wrap_count, c->box.left, c->box.right, c->box.top + used,
                c->box.top + used + height, r->allocator, room, &rooms));
        }
        for (size_t k = 0; k < 2 * rooms; ++k)
        {
            room[k] -= c->box.left;
        }
        met = true;
        *below = used - used % LITRYN_PUBLISHING_ROOM_STEP + LITRYN_PUBLISHING_ROOM_STEP;
    }
    if (!met || next)
    {
        *out = !met ? PLACE_WRAP_NONE : PLACE_WRAP_NEXT;
        return LITRYN_OK;
    }
    /* Each room cut by the blocks: what no block covers, a piece at a time. */
    for (size_t k = 0; k < rooms; ++k)
    {
        litryn_layout_unit x = room[2 * k];
        while (x < room[2 * k + 1])
        {
            litryn_layout_unit y = room[2 * k + 1];
            bool covered = false;
            for (size_t i = 0; i < block_count; ++i)
            {
                const litryn_publishing_wrap_block *b = &reaching[i];
                if (used >= b->bottom || used + band <= b->top)
                {
                    continue; /* Not meeting the band. */
                }
                if (b->left <= x && b->right > x)
                {
                    covered = true;
                    y = b->right; /* Past it, at least. */
                    break;
                }
                if (b->left > x && b->left < y)
                {
                    y = b->left;
                }
            }
            if (!covered && (y - x) * 4 >= width && *count < LITRYN_PUBLISHING_STRETCHES)
            {
                stretches[2 * *count] = x;
                stretches[2 * *count + 1] = y;
                ++*count;
            }
            x = y;
        }
    }
    *out = *count ? PLACE_WRAP_ROOM : PLACE_WRAP_DOWN;
    return LITRYN_OK;
}
