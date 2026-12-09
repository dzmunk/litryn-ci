#include "typesetting_shape.h"
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

typedef struct shape_sink
{
    litryn_shape_output *output;
    const unsigned char *scalars;
    size_t stride, byte_offset, byte_width; /* The start field: a litryn_u32 or a size_t. */
    const litryn_typesetting_shape_request *request;
    size_t scalar_count;
    bool emitted, invalid;
    litryn_result status;
    litryn_u32 units_per_em, capabilities;
} shape_sink;

static size_t scalar_start(const shape_sink *sink, size_t index)
{
    const unsigned char *at = sink->scalars + index * sink->stride + sink->byte_offset;
    if (sink->byte_width == sizeof(litryn_u32))
    {
        litryn_u32 start;
        memcpy(&start, at, sizeof(start));
        return start;
    }
    size_t start;
    memcpy(&start, at, sizeof(start));
    return start;
}

static bool metric_valid(int64_t value)
{
    return value >= INT32_MIN && value <= INT32_MAX;
}

static litryn_result emit(void *user, const litryn_typesetting_shaper_glyph *glyphs, size_t count,
                          litryn_u32 upem, litryn_u32 capabilities)
{
    shape_sink *sink = user;
    if (sink->status != LITRYN_OK)
    {
        return sink->status;
    }
    if (count > SIZE_MAX / sizeof(*glyphs))
    {
        sink->status = LITRYN_ERROR_OVERFLOW;
        return sink->status;
    }
    if (sink->emitted || upem == 0 ||
        (capabilities & ~LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) != 0 ||
        (count != 0 && glyphs == NULL))
    {
        sink->invalid = true;
    }
    sink->emitted = true;
    sink->units_per_em = upem;
    sink->capabilities = capabilities;
    if (sink->invalid)
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_shape_request *q = sink->request;
    const bool rtl = q->direction == LITRYN_TYPESETTING_RTL;
    size_t scalar = rtl ? sink->scalar_count - 1 : 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_typesetting_shaper_glyph *g = &glyphs[i];
        if (g->cluster_start >= q->logical_length || g->glyph > UINT32_MAX ||
            !metric_valid(g->x_advance) || !metric_valid(g->y_advance) ||
            !metric_valid(g->x_offset) || !metric_valid(g->y_offset) ||
            (g->flags &
             ~(LITRYN_TYPESETTING_UNSAFE_TO_BREAK | LITRYN_TYPESETTING_UNSAFE_TO_CONCAT)) != 0 ||
            (i != 0 && (rtl ? g->cluster_start > glyphs[i - 1].cluster_start
                            : g->cluster_start < glyphs[i - 1].cluster_start)))
        {
            sink->invalid = true;
            return LITRYN_OK;
        }
        size_t position = q->logical_start + g->cluster_start;
        if (rtl)
        {
            while (scalar != 0 && scalar_start(sink, scalar) > position)
            {
                --scalar;
            }
        }
        else
        {
            while (scalar + 1 < sink->scalar_count && scalar_start(sink, scalar) < position)
            {
                ++scalar;
            }
        }
        if (scalar_start(sink, scalar) != position)
        {
            sink->invalid = true;
            return LITRYN_OK;
        }
    }
    if (count != 0 && glyphs[rtl ? count - 1 : 0].cluster_start != 0)
    {
        sink->invalid = true;
        return LITRYN_OK;
    }
    sink->status = litryn_vector_append(&sink->output->wire, glyphs, count);
    return sink->status;
}

litryn_result litryn_shape_collect(litryn_shape_output *output,
                                   const litryn_typesetting_shape_request *request,
                                   const void *scalars, size_t scalar_count, size_t stride,
                                   size_t byte_offset, size_t byte_width,
                                   litryn_typesetting_shape_fn shape, void *user,
                                   litryn_typesetting_outcome *outcome)
{
    if (scalar_count == 0 || request->logical_length == 0 || scalars == NULL ||
        (byte_width != sizeof(litryn_u32) && byte_width != sizeof(size_t)) || stride < byte_width ||
        byte_offset > stride - byte_width || scalar_count > SIZE_MAX / stride)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_clear(&output->wire);
    shape_sink sink = {.output = output,
                       .request = request,
                       .scalars = scalars,
                       .scalar_count = scalar_count,
                       .stride = stride,
                       .byte_offset = byte_offset,
                       .byte_width = byte_width};
    bool accepted = false;
    litryn_result status = shape(user, request, emit, &sink, &accepted);
    if (sink.status != LITRYN_OK)
    {
        return sink.status;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *outcome = sink.invalid || (accepted && !sink.emitted)
                   ? LITRYN_TYPESETTING_INVALID_SHAPER_OUTPUT
               : !accepted ? LITRYN_TYPESETTING_SHAPER_REJECTED
                           : LITRYN_TYPESETTING_SHAPED;
    output->units_per_em = sink.units_per_em;
    output->capabilities = sink.capabilities;
    return LITRYN_OK;
}

void litryn_shape_cluster_next(const litryn_typesetting_shaper_glyph *wire, size_t count, bool rtl,
                               size_t byte_length, size_t *cursor, litryn_shape_cluster *out)
{
    size_t first;
    size_t last;
    size_t start;
    size_t end;
    if (count == 0)
    {
        first = last = start = 0;
        end = byte_length;
    }
    else if (rtl)
    {
        last = *cursor;
        start = wire[*cursor - 1].cluster_start;
        while (*cursor != 0 && wire[*cursor - 1].cluster_start == start)
        {
            --*cursor;
        }
        first = *cursor;
        end = *cursor == 0 ? byte_length : wire[*cursor - 1].cluster_start;
    }
    else
    {
        first = *cursor;
        start = wire[*cursor].cluster_start;
        while (*cursor < count && wire[*cursor].cluster_start == start)
        {
            ++*cursor;
        }
        last = *cursor;
        end = *cursor == count ? byte_length : wire[*cursor].cluster_start;
    }
    *out = (litryn_shape_cluster){.byte_start = start,
                                  .byte_length = end - start,
                                  .first_glyph = first,
                                  .glyph_count = last - first};
    for (size_t i = first; i < last; ++i)
    {
        out->flags |= wire[i].flags;
    }
}

litryn_result litryn_shape_publish(const litryn_typesetting_shaper_glyph *wire, size_t count,
                                   size_t run_index, litryn_typesetting_run *run,
                                   litryn_vector *glyphs, litryn_vector *clusters)
{
    /* The records' 32 bits (litryn_typesetting_cluster): refused past them, never truncated. A
     * run has at most a cluster a glyph, and one when it has none. */
    if (glyphs->length >= UINT32_MAX || count >= UINT32_MAX - glyphs->length ||
        clusters->length >= UINT32_MAX - 1 || count >= UINT32_MAX - 1 - clusters->length ||
        run->logical_start > UINT32_MAX || run->logical_length > UINT32_MAX - run->logical_start)
    {
        return LITRYN_ERROR_LIMIT;
    }
    run->first_glyph = glyphs->length;
    run->glyph_count = count;
    run->first_cluster = clusters->length;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_typesetting_glyph glyph = {.glyph = (litryn_u32)wire[i].glyph,
                                                .x_advance = (int32_t)wire[i].x_advance,
                                                .y_advance = (int32_t)wire[i].y_advance,
                                                .x_offset = (int32_t)wire[i].x_offset,
                                                .y_offset = (int32_t)wire[i].y_offset,
                                                .flags = wire[i].flags};
        TRY(litryn_vector_append(glyphs, &glyph, 1));
    }
    const bool rtl = run->direction == LITRYN_TYPESETTING_RTL;
    size_t cursor = rtl ? count : 0;
    do
    {
        litryn_shape_cluster piece;
        litryn_shape_cluster_next(wire, count, rtl, run->logical_length, &cursor, &piece);
        size_t first = piece.first_glyph;
        size_t last = first + piece.glyph_count;
        size_t start = piece.byte_start;
        size_t end = start + piece.byte_length;
        if (run_index >= UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        /* Within the run's bytes and glyphs, checked above. */
        litryn_typesetting_cluster cluster = {.run = (litryn_u32)run_index,
                                              .logical_start =
                                                  (litryn_u32)(run->logical_start + start),
                                              .logical_length = (litryn_u32)(end - start),
                                              .first_glyph = (litryn_u32)(run->first_glyph + first),
                                              .glyph_count = (litryn_u32)(last - first)};
        for (size_t i = first; i < last; ++i)
        {
            litryn_typesetting_glyph *g =
                &((litryn_typesetting_glyph *)glyphs->data)[run->first_glyph + i];
            g->cluster = (litryn_u32)clusters->length;
            cluster.flags |= g->flags;
        }
        TRY(litryn_vector_append(clusters, &cluster, 1));
    } while (count != 0 && (rtl ? cursor != 0 : cursor != count));
    run->cluster_count = clusters->length - run->first_cluster;
    return LITRYN_OK;
}
