/* Column room for composition, from wraps and shaped or path frames. */
#include "text_layout_internal.h"
#include <string.h>

/* litryn_paragraph_flow.room: a shaped frame's region asks the outline's room (page_geometry.c), in
 * the region's coordinates: what the part of the band within the region meets, the whole of it but
 * at a column's top, above which its first line's box may begin (litryn_optimizer_grid_top). */
litryn_result litryn_frame_room(void *user, size_t region, litryn_layout_unit top,
                                litryn_layout_unit height,
                                litryn_layout_unit out[2 * LITRYN_PARAGRAPH_STRETCHES],
                                size_t *count)
{
    frame_composition *f = user;
    if (region >= f->flow.region_count || !f->rooms ||
        (!f->rooms[region].count && !f->rooms[region].along && !f->rooms[region].wrap_count) ||
        height < 0 || top > INT64_MAX / 4 || height > INT64_MAX / 4)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const struct room_region *r = &f->rooms[region];
    const litryn_layout_unit from = r->top + (top > 0 ? top : 0);
    const litryn_layout_unit to = r->top + (top + height > 0 ? top + height : 0);
    if (r->along)
    {
        /* A path frame's one line takes its whole reach; the optimizer gives it one line. */
        out[0] = 0;
        out[1] = r->right - r->left;
        *count = 1;
        return LITRYN_OK;
    }
    _Static_assert(LITRYN_PARAGRAPH_STRETCHES == LITRYN_PUBLISHING_STRETCHES, "one bound");
    litryn_result s = LITRYN_OK;
    if (r->count)
    {
        s = litryn_publishing_room((const litryn_path_segment *)f->outline_rings.data + r->first,
                                   r->count, r->inset, r->left, r->right, from, to, f->allocator,
                                   out, count);
    }
    else
    {
        out[0] = r->left; /* The column, which only outline wraps cut. */
        out[1] = r->right;
        *count = 1;
    }
    if (s == LITRYN_OK && r->wrap_count)
    {
        /* Less the outline wraps across the band. */
        s = litryn_publishing_outline_cut(
            (const litryn_path_segment *)f->outline_rings.data,
            (const litryn_publishing_wrap_outline *)f->wrap_outlines.data + r->wrap_first,
            r->wrap_count, r->left, r->right, from, to, f->allocator, out, count);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; i < 2 * *count; ++i)
    {
        out[i] -= r->left;
    }
    return LITRYN_OK;
}

/* The room regions, once (shaped frames, path frames and outline wraps ask them). */
static litryn_result rooms_open(frame_composition *f)
{
    const size_t count = f->flow.region_count;
    if (f->rooms)
    {
        return count && f->shaped && f->along ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = LITRYN_OK;
    if (!f->outline_rings.element_size)
    {
        r = litryn_vector_init(&f->outline_rings, f->allocator, sizeof(litryn_path_segment),
                               _Alignof(litryn_path_segment));
    }
    r = r == LITRYN_OK ? litryn_frame_allocate(f, count, sizeof(*f->rooms),
                                               _Alignof(struct room_region), (void **)&f->rooms)
                       : r;
    r = r == LITRYN_OK ? litryn_frame_allocate(f, count, sizeof(*f->shaped), _Alignof(litryn_u64),
                                               (void **)&f->shaped)
                       : r;
    r = r == LITRYN_OK
            ? litryn_frame_allocate(f, count, sizeof(*f->along), _Alignof(bool), (void **)&f->along)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* Zero regions produce no storage. Only publish a complete set. */
    if (!f->rooms || !f->shaped || !f->along)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memset(f->rooms, 0, count * sizeof(*f->rooms));
    memset(f->shaped, 0, count * sizeof(*f->shaped));
    memset(f->along, 0, count * sizeof(*f->along));
    f->flow.shaped = f->shaped;
    f->flow.along = f->along;
    f->flow.room = litryn_frame_room;
    f->flow.room_user = f;
    return LITRYN_OK;
}

#define FRAME_TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static litryn_result block_wraps(frame_composition *f, const litryn_publishing_view *model)
{
    const litryn_text_layout_frames *input = f->request->frames;
    /* Text wrap (LANGUAGE §5): the blocks each wrap on a column's page makes there, read from
     * the graph (litryn_publishing_wraps). */
    size_t wrapped = 0;
    size_t most = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        size_t column_at = 0;
        size_t at = 0;
        for (size_t holder = litryn_publishing_story_at(model->order, input->story).first_frame;
             holder != SIZE_MAX && holder < model->frame_count;
             holder = litryn_publishing_frame_at(model->order, holder).next)
        {
            for (size_t i = 0;
                 i < litryn_publishing_frame_at(model->order, holder).definition->columns;
                 ++i, ++column_at)
            {
                /* Counted first, then read whole: however many wraps reach the column. */
                size_t count = 0;
                const litryn_publishing_wrap_block *blocks = f->wrap_read;
                FRAME_TRY(litryn_publishing_wraps(input->publishing, holder, i,
                                                  pass ? f->wrap_read : NULL,
                                                  pass ? f->wrap_read_count : 0, &count));
                if (pass && count > f->wrap_read_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                most = count > most ? count : most;
                for (size_t k = 0; pass && k < count; ++k, ++at)
                {
                    f->wraps[at] = (litryn_paragraph_wrap){.region = column_at,
                                                           .top = blocks[k].top,
                                                           .bottom = blocks[k].bottom,
                                                           .left = blocks[k].left,
                                                           .right = blocks[k].right,
                                                           .column = blocks[k].column};
                }
                wrapped += pass ? 0 : count;
            }
        }
        if (!pass && wrapped)
        {
            FRAME_TRY(litryn_frame_allocate(f, wrapped, sizeof(*f->wraps),
                                            _Alignof(litryn_paragraph_wrap), (void **)&f->wraps));
            f->flow.wraps = f->wraps;
            f->flow.wrap_count = wrapped;
            if (most > SIZE_MAX / sizeof(*f->wrap_read))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            FRAME_TRY(litryn_allocate(f->allocator, most * sizeof(*f->wrap_read),
                                      _Alignof(litryn_publishing_wrap_block),
                                      (void **)&f->wrap_read));
            f->wrap_read_count = most;
        }
        if (!wrapped)
        {
            break;
        }
    }
    return LITRYN_OK;
}

static litryn_result shaped_frames(frame_composition *f, const litryn_publishing_view *model)
{
    const litryn_text_layout_frames *input = f->request->frames;
    /* Shaped frames (LANGUAGE §5): each column of one asks its outline's room, read from the
     * graph (litryn_publishing_frame_outline, litryn_publishing_room). */
    size_t column_at = 0;
    for (size_t holder = litryn_publishing_story_at(model->order, input->story).first_frame;
         holder != SIZE_MAX && holder < model->frame_count;
         holder = litryn_publishing_frame_at(model->order, holder).next)
    {
        if (!litryn_publishing_frame_at(model->order, holder).definition->shaped)
        {
            column_at += litryn_publishing_frame_at(model->order, holder).definition->columns;
            continue;
        }
        FRAME_TRY(rooms_open(f));
        if (litryn_publishing_frame_at(model->order, holder).definition->along)
        {
            /* A path frame: one region of one line at its reach,
             * searched as a shaped one; its identity holds that it is one. */
            litryn_publishing_column_box box;
            FRAME_TRY(litryn_publishing_column_materialize(input->publishing, holder, 0, &box));
            if (column_at >= f->flow.region_count ||
                litryn_publishing_frame_at(model->order, holder).definition->columns != 1)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            f->rooms[column_at] = (struct room_region){
                .left = box.left, .top = box.top, .right = box.right, .along = true};
            f->along[column_at] = true;
            f->shaped[column_at] = (UINT64_C(0x616c6f6e67) * UINT64_C(1099511628211)) ^
                                   (litryn_u64)(box.right - box.left);
            ++column_at;
            continue;
        }
        const size_t first = f->outline_rings.length;
        litryn_layout_unit inset[4] = {0};
        FRAME_TRY(
            litryn_publishing_frame_outline(input->publishing, holder, &f->outline_rings, inset));
        const size_t count = f->outline_rings.length - first;
        for (size_t i = 0; i < litryn_publishing_frame_at(model->order, holder).definition->columns;
             ++i, ++column_at)
        {
            litryn_publishing_column_box box;
            FRAME_TRY(litryn_publishing_column_materialize(input->publishing, holder, i, &box));
            if (column_at >= f->flow.region_count || !count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            f->rooms[column_at] = (struct room_region){.first = first,
                                                       .count = count,
                                                       .left = box.left,
                                                       .top = box.top,
                                                       .right = box.right};
            memcpy(f->rooms[column_at].inset, inset, sizeof(inset));
            /* Its identity: the rings in the column's coordinates and the inset (FNV-1a). */
            litryn_u64 h = UINT64_C(14695981039346656037);
            const litryn_path_segment *s =
                (const litryn_path_segment *)f->outline_rings.data + first;
            for (size_t k = 0; k < count; ++k)
            {
                const litryn_u64 words[3] = {(litryn_u64)s[k].verb,
                                             (litryn_u64)(s[k].x[0] - box.left),
                                             (litryn_u64)(s[k].y[0] - box.top)};
                for (size_t w = 0; w < 3; ++w)
                {
                    h = (h ^ words[w]) * UINT64_C(1099511628211);
                }
            }
            for (size_t k = 0; k < 4; ++k)
            {
                h = (h ^ (litryn_u64)inset[k]) * UINT64_C(1099511628211);
            }
            f->shaped[column_at] = h ? h : 1;
        }
    }
    return LITRYN_OK;
}

static litryn_result outline_wraps(frame_composition *f, const litryn_publishing_view *model)
{
    const litryn_text_layout_frames *input = f->request->frames;
    /* Outline wraps: a column one reaches asks its room too, the column
     * or its shape's stretches less each outline across a line's band, read from the graph; its
     * identity folds in each outline's rings in the column's coordinates, its gap and its side.
     * Columns no outline reaches keep their route. */
    size_t column_at = 0;
    for (size_t holder = litryn_publishing_story_at(model->order, input->story).first_frame;
         holder != SIZE_MAX && holder < model->frame_count;
         holder = litryn_publishing_frame_at(model->order, holder).next)
    {
        for (size_t i = 0; i < litryn_publishing_frame_at(model->order, holder).definition->columns;
             ++i, ++column_at)
        {
            if (!f->wrap_outlines.element_size)
            {
                FRAME_TRY(litryn_vector_init(&f->wrap_outlines, f->allocator,
                                             sizeof(litryn_publishing_wrap_outline),
                                             _Alignof(litryn_publishing_wrap_outline)));
            }
            if (!f->outline_rings.element_size)
            {
                FRAME_TRY(litryn_vector_init(&f->outline_rings, f->allocator,
                                             sizeof(litryn_path_segment),
                                             _Alignof(litryn_path_segment)));
            }
            const size_t first = f->wrap_outlines.length;
            FRAME_TRY(litryn_publishing_wrap_outlines(input->publishing, holder, i,
                                                      &f->outline_rings, &f->wrap_outlines));
            const size_t count = f->wrap_outlines.length - first;
            if (!count)
            {
                continue;
            }
            if (column_at >= f->flow.region_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            FRAME_TRY(rooms_open(f));
            litryn_publishing_column_box box;
            FRAME_TRY(litryn_publishing_column_materialize(input->publishing, holder, i, &box));
            struct room_region *room = &f->rooms[column_at];
            room->left = box.left;
            room->top = box.top;
            room->right = box.right;
            room->wrap_first = first;
            room->wrap_count = count;
            litryn_u64 h =
                f->shaped[column_at] ? f->shaped[column_at] : UINT64_C(14695981039346656037);
            const litryn_publishing_wrap_outline *o =
                (const litryn_publishing_wrap_outline *)f->wrap_outlines.data + first;
            const litryn_path_segment *s = (const litryn_path_segment *)f->outline_rings.data;
            for (size_t k = 0; k < count; ++k)
            {
                const litryn_u64 head[6] = {o[k].keep,
                                            (litryn_u64)o[k].gap[0],
                                            (litryn_u64)o[k].gap[1],
                                            (litryn_u64)o[k].gap[2],
                                            (litryn_u64)o[k].gap[3],
                                            o[k].count};
                for (size_t w = 0; w < 6; ++w)
                {
                    h = (h ^ head[w]) * UINT64_C(1099511628211);
                }
                for (size_t j = o[k].first; j < o[k].first + o[k].count; ++j)
                {
                    const litryn_u64 words[3] = {(litryn_u64)s[j].verb,
                                                 (litryn_u64)(s[j].x[0] - box.left),
                                                 (litryn_u64)(s[j].y[0] - box.top)};
                    for (size_t w = 0; w < 3; ++w)
                    {
                        h = (h ^ words[w]) * UINT64_C(1099511628211);
                    }
                }
            }
            f->shaped[column_at] = h ? h : 1;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_frame_prepare_rooms(frame_composition *f, const litryn_publishing_view *model)
{
    const litryn_text_layout_frames *input = f->request->frames;
    if (!(input->without & LITRYN_TEXT_LAYOUT_NO_WRAPS) && model->wrap_sources.blocks)
    {
        FRAME_TRY(block_wraps(f, model));
    }
    if (!(input->without & LITRYN_TEXT_LAYOUT_NO_SHAPES) &&
        litryn_publishing_story_at(model->order, input->story).columns->shaped)
    {
        FRAME_TRY(shaped_frames(f, model));
    }
    if (!(input->without & LITRYN_TEXT_LAYOUT_NO_WRAPS) && model->wrap_sources.outlines)
    {
        FRAME_TRY(outline_wraps(f, model));
    }
    return LITRYN_OK;
}

#undef FRAME_TRY
