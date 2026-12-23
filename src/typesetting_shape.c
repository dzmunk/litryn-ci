#include "typesetting_shape.h"
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

bool litryn_shape_certified(const litryn_shape_output *output, size_t relative, litryn_u32 hazards)
{
    if (!(output->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID))
    {
        return false;
    }
    const litryn_typesetting_shaper_glyph *wire = output->wire.data;
    bool found = false;
    for (size_t i = 0; i < output->wire.length; ++i)
    {
        if (wire[i].cluster_start == relative)
        {
            found = true;
            if (wire[i].flags & hazards)
            {
                return false;
            }
        }
    }
    return found;
}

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

/* value * scale, the nearest whole design unit, a half away from zero. */
static litryn_result scaled_metric(int64_t value, litryn_quantity_rational scale, int64_t *out)
{
    const litryn_u64 magnitude = (litryn_u64)(value < 0 ? -value : value);
    if (magnitude > UINT64_MAX / scale.numerator || scale.denominator > UINT64_MAX / 2)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_u64 product = magnitude * scale.numerator;
    litryn_u64 quotient = product / scale.denominator;
    quotient += 2 * (product % scale.denominator) >= scale.denominator;
    if (quotient > (litryn_u64)INT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = value < 0 ? -(int64_t)quotient : (int64_t)quotient;
    return LITRYN_OK;
}

/* `horizontal-scale` (LANGUAGE §6): every x advance and offset a shaper gives, scaled once here,
 * where every shaping of a run is collected (initial shaping, hyphen patches, reconstruction), so
 * composition, its oracles and glyph geometry read scaled advances alone; paint scales the
 * outlines by the exact ratio (glyph geometry's horizontal scale). y stays as shaped. */
static litryn_result horizontally_scaled(litryn_typesetting_shaper_glyph *glyphs, size_t count,
                                         litryn_quantity_rational scale)
{
    if (!scale.denominator || scale.negative)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i)
    {
        TRY(scaled_metric(glyphs[i].x_advance, scale, &glyphs[i].x_advance));
        TRY(scaled_metric(glyphs[i].x_offset, scale, &glyphs[i].x_offset));
    }
    return LITRYN_OK;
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
    const size_t first = sink->output->wire.length;
    sink->status = litryn_vector_append(&sink->output->wire, glyphs, count);
    if (sink->status == LITRYN_OK && q->key.horizontal_scale.numerator)
    {
        sink->status =
            horizontally_scaled((litryn_typesetting_shaper_glyph *)sink->output->wire.data + first,
                                count, q->key.horizontal_scale);
    }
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
        TRY(litryn_vector_push(glyphs, &glyph, sizeof(glyph)));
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
        TRY(litryn_vector_push(clusters, &cluster, sizeof(cluster)));
    } while (count != 0 && (rtl ? cursor != 0 : cursor != count));
    run->cluster_count = clusters->length - run->first_cluster;
    return LITRYN_OK;
}

litryn_result litryn_shape_joined_init(litryn_shape_joined *joined, litryn_allocator allocator)
{
    *joined = (litryn_shape_joined){0};
    TRY(litryn_vector_init(&joined->bytes, allocator, 1, 1));
    return litryn_vector_init(&joined->starts, allocator, sizeof(litryn_u32), _Alignof(litryn_u32));
}

void litryn_shape_joined_destroy(litryn_shape_joined *joined)
{
    litryn_vector_destroy(&joined->bytes);
    litryn_vector_destroy(&joined->starts);
}

litryn_result litryn_shape_joined_request(litryn_shape_joined *joined,
                                          const litryn_typesetting_scalar *scalars,
                                          size_t scalar_count, size_t lo, size_t hi,
                                          litryn_typesetting_shape_request *q)
{
    static const unsigned char joiner[3] = {0xE2, 0x81, 0xA0};
    const size_t start = q->logical_start;
    const size_t end = q->logical_start + q->logical_length;
    if (!q->utf8 || q->pre_context_count || q->post_context_count || lo > start || end > hi ||
        lo < q->context_start || hi > q->context_start + q->context_length || hi - lo > UINT32_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_clear(&joined->bytes);
    litryn_vector_clear(&joined->starts);
    TRY(litryn_vector_append(&joined->bytes, q->utf8 + (lo - q->context_start), hi - lo));
    unsigned char *bytes = joined->bytes.data;
    size_t covered = lo;
    for (size_t i = 0; i < scalar_count; ++i)
    {
        const litryn_typesetting_scalar *s = &scalars[i];
        if (s->logical_start != covered || s->logical_length > hi - covered)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        covered += s->logical_length;
        if (s->kind == LITRYN_TEXT_ITEM_OBJECT)
        {
            if (s->logical_length != sizeof(joiner))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            memcpy(bytes + (s->logical_start - lo), joiner, sizeof(joiner));
        }
        if (s->logical_start >= start && s->logical_start < end)
        {
            const litryn_u32 at = (litryn_u32)(s->logical_start - lo);
            TRY(litryn_vector_push(&joined->starts, &at, sizeof(at)));
        }
    }
    if (covered != hi || !joined->starts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    joined->pre = (litryn_typesetting_text_slice){q->utf8, lo - q->context_start};
    joined->post = (litryn_typesetting_text_slice){q->utf8 + (hi - q->context_start),
                                                   q->context_start + q->context_length - hi};
    q->utf8 = bytes;
    q->logical_start = start - lo;
    q->context_start = 0;
    q->context_length = hi - lo;
    q->pre_context = &joined->pre;
    q->pre_context_count = 1;
    q->post_context = &joined->post;
    q->post_context_count = 1;
    return LITRYN_OK;
}
