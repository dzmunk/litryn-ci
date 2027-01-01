#include "line_records.h"
#include <stdint.h>
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

enum
{
    LINES = LITRYN_LINE_STREAM_LINES,
    OPPORTUNITIES = LITRYN_LINE_STREAM_OPPORTUNITIES,
    ADJUSTMENTS = LITRYN_LINE_STREAM_ADJUSTMENTS,
    STREAMS = LITRYN_LINE_STREAMS,
    /* So many lines and more have their records packed: a document opened, or laid out again. Fewer
     * are an edit's, which would pay for it at every key to save little. */
    PACKED_LINES = 256
};

static void streams_destroy(litryn_line_records *r)
{
    for (size_t s = 0; s < STREAMS; ++s)
    {
        litryn_vector_destroy(&r->streams[s]);
        if (r->packed)
        {
            litryn_packed_records_destroy(&r->packed[s]);
        }
    }
    litryn_deallocate(r->allocator, r->packed, r->packed ? STREAMS * sizeof(*r->packed) : 0,
                      _Alignof(litryn_packed_records));
    r->packed = NULL;
    litryn_vector_destroy(&r->tallies);
}

void litryn_line_records_destroy(litryn_line_records *r)
{
    if (r)
    {
        streams_destroy(r);
        litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_line_records));
    }
}

litryn_result litryn_line_set_init(litryn_line_set *set, litryn_allocator allocator,
                                   const litryn_line_compose_view *composed,
                                   litryn_line_stage stage, const size_t sizes[STREAMS],
                                   const size_t alignments[STREAMS], bool keep)
{
    *set = (litryn_line_set){.composed = *composed, .stage = stage, .flat = !keep};
    if (keep && (!composed->result || litryn_line_compose_records(composed->result, stage)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_records *r = &set->alone;
    if (keep)
    {
        set->composed = litryn_line_compose_pieces(composed->result);
        TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_line_records), (void **)&r));
    }
    *r = (litryn_line_records){.allocator = allocator};
    set->own = r;
    for (size_t s = 0; s < STREAMS; ++s)
    {
        TRY(litryn_vector_init(&r->streams[s], allocator, sizes[s], alignments[s]));
    }
    if (!keep)
    {
        return LITRYN_OK;
    }
    const litryn_line_tally none = {0};
    TRY(litryn_vector_init(&r->tallies, allocator, sizeof(none), _Alignof(litryn_line_tally)));
    return litryn_vector_append(&r->tallies, &none, 1);
}

void litryn_line_set_destroy(litryn_line_set *set)
{
    if (set->own == &set->alone)
    {
        streams_destroy(set->own);
    }
    else if (set->own && !set->kept)
    {
        litryn_line_records_destroy(set->own);
    }
    set->own = NULL;
}

litryn_result litryn_line_set_add(litryn_line_set *set, size_t adjusted, bool overfull)
{
    litryn_line_records *r = set->own;
    if (set->flat)
    {
        for (size_t s = 0; s < STREAMS; ++s)
        {
            set->total[s] = r->streams[s].length;
        }
        set->adjusted += adjusted;
        set->overfull += overfull;
        return LITRYN_OK;
    }
    const litryn_line_tally *tallies = r->tallies.data;
    litryn_line_tally t = tallies[r->tallies.length - 1];
    if (r->streams[OPPORTUNITIES].length > UINT32_MAX ||
        r->streams[ADJUSTMENTS].length > UINT32_MAX || adjusted > UINT32_MAX - t.adjusted)
    {
        return LITRYN_ERROR_LIMIT;
    }
    t.opportunities = (litryn_u32)r->streams[OPPORTUNITIES].length;
    t.adjustments = (litryn_u32)r->streams[ADJUSTMENTS].length;
    t.adjusted += (litryn_u32)adjusted;
    t.overfull += overfull;
    return litryn_vector_append(&r->tallies, &t, 1);
}

/* Lines [line, end) of r's are the set's next. */
static void counted(litryn_line_set *set, const litryn_line_records *r, size_t line, size_t end)
{
    const litryn_line_tally *from = (const litryn_line_tally *)r->tallies.data + line;
    const litryn_line_tally *to = (const litryn_line_tally *)r->tallies.data + end;
    set->total[LINES] += end - line;
    set->total[OPPORTUNITIES] += to->opportunities - from->opportunities;
    set->total[ADJUSTMENTS] += to->adjustments - from->adjustments;
    set->adjusted += to->adjusted - from->adjusted;
    set->overfull += to->overfull - from->overfull;
}

/* Makes the result's lines [line, end), `*made` of them until one is refused. */
static litryn_result lines_made(litryn_line_set *set, size_t line, size_t end,
                                litryn_line_make_fn make, void *user, bool *made)
{
    const litryn_vector *lines = &set->own->streams[LINES];
    const size_t first = lines->length;
    for (size_t i = line; i < end && lines->length - first == i - line; ++i)
    {
        TRY(make(user, i));
    }
    *made = lines->length - first == end - line;
    return LITRYN_OK;
}

/* Packs a stream, whose records then stand packed alone. */
static litryn_result pack(litryn_line_records *r, size_t s)
{
    litryn_vector *stream = &r->streams[s];
    TRY(litryn_records_pack(&r->packed[s], r->allocator, stream->data, stream->element_size,
                            stream->length));
    const size_t size = stream->element_size;
    const size_t alignment = stream->alignment;
    litryn_vector_destroy(stream);
    return litryn_vector_init(stream, r->allocator, size, alignment);
}

litryn_result litryn_line_set_build(litryn_line_set *set, litryn_line_make_fn make, void *user)
{
    litryn_line_records *own = set->own;
    bool made = true;
    if (set->flat)
    {
        return lines_made(set, 0, set->composed.line_count, make, user, &made);
    }
    for (size_t i = 0; made && i < set->composed.piece_count; ++i)
    {
        const litryn_line_compose_piece *p = &set->composed.pieces[i];
        const size_t first = p->first[LITRYN_LINE_COMPOSE_LINES];
        const size_t end = p->end[LITRYN_LINE_COMPOSE_LINES];
        set->at = (litryn_line_numbers){.line = p->delta[LITRYN_LINE_COMPOSE_LINES],
                                        .cluster = p->delta[LITRYN_LINE_COMPOSE_CLUSTERS],
                                        .fragment = p->fragments};
        if (p->chunk == set->composed.result)
        {
            if (first != set->at.line + own->streams[LINES].length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t line = own->streams[LINES].length;
            TRY(lines_made(set, first, end, make, user, &made));
            counted(set, own, line, own->streams[LINES].length);
            continue;
        }
        const litryn_line_records *held = litryn_line_compose_records(p->chunk, set->stage);
        if (!held)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        counted(set, held, first - set->at.line, end - set->at.line);
        set->taken += end - first;
        set->ranges += end > first;
    }
    if (!made)
    {
        return LITRYN_OK;
    }
    const bool many = own->streams[LINES].length >= PACKED_LINES;
    if (many)
    {
        TRY(litryn_allocate(own->allocator, STREAMS * sizeof(*own->packed),
                            _Alignof(litryn_packed_records), (void **)&own->packed));
        memset(own->packed, 0, STREAMS * sizeof(*own->packed));
    }
    for (size_t s = 0; s < STREAMS; ++s)
    {
        TRY(many && own->streams[s].length ? pack(own, s)
                                           : litryn_vector_shrink_exact(&own->streams[s]));
    }
    TRY(litryn_vector_shrink_exact(&own->tallies));
    litryn_line_compose_keep_records(set->composed.result, set->stage, own);
    set->kept = true;
    return LITRYN_OK;
}

void litryn_line_record_seek(const litryn_line_set *set, litryn_line_record_reader *r, size_t i)
{
    const litryn_line_records *from = set->own;
    *r = (litryn_line_record_reader){.end = set->total[LINES]};
    if (!set->flat)
    {
        const litryn_line_compose_piece *p =
            litryn_line_compose_seek(&set->composed, LITRYN_LINE_COMPOSE_LINES, i);
        from = litryn_line_compose_records(p->chunk, set->stage);
        r->first = p->first[LITRYN_LINE_COMPOSE_LINES];
        r->end = p->end[LITRYN_LINE_COMPOSE_LINES];
        r->at = (litryn_line_numbers){.line = p->delta[LITRYN_LINE_COMPOSE_LINES],
                                      .cluster = p->delta[LITRYN_LINE_COMPOSE_CLUSTERS],
                                      .fragment = p->fragments};
    }
    r->records = from;
}
