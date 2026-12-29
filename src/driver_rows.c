#include "driver_rows.h"
#include <string.h>

struct litryn_row_writer
{
    litryn_driver_build *build;
    const litryn_rows *last;
    litryn_rows *out;
    size_t at, end, left;
    litryn_stage_count *work;
};

typedef struct row_walk
{
    const litryn_row_stage *stage;
    const litryn_rows *last;
    litryn_rows *out;
    const litryn_edit_range *changes;
    size_t count, next;
    litryn_vector *remade;
    litryn_stage_count *work;
} row_walk;

void litryn_row_visited(litryn_row_writer *w, size_t count)
{
    if (w->work)
    {
        w->work->walked = litryn_stage_sum(w->work->walked, count);
    }
}

litryn_result litryn_row_emit(litryn_row_writer *w, const void *record,
                              const size_t count[LITRYN_DRIVER_SPACES], litryn_u64 flags,
                              const void *prefix)
{
    if (!w->left || count[0] != 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    --w->left;
    litryn_u64 name;
    if (w->at < w->end)
    {
        litryn_driver_chunk old;
        litryn_result s = litryn_driver_sequence_chunk(w->last->sequence, w->at++, &old);
        if (s != LITRYN_OK)
        {
            return s;
        }
        name = old.identity;
    }
    else
    {
        if (w->out->names == UINT64_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        name = ++w->out->names;
    }
    litryn_result s = litryn_driver_build_chunk(w->build, name, count, prefix);
    s = s == LITRYN_OK ? litryn_driver_build_flags(w->build, flags) : s;
    return s == LITRYN_OK ? litryn_driver_build_record(w->build, record) : s;
}

static litryn_result emit(row_walk *w, litryn_driver_build *b, size_t at, size_t end, size_t first,
                          size_t length, const void *prefix, litryn_stage_count *work)
{
    if (first > w->stage->count || length > w->stage->count - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_row_writer writer = {b, w->last, w->out, at, end, length, work};
    litryn_result s = w->stage->make(w->stage->stage.user, &writer, first, length, prefix);
    return s == LITRYN_OK && writer.left ? LITRYN_ERROR_INVALID_ARGUMENT : s;
}

static litryn_result make_rows(void *user, litryn_driver_build *b, size_t at, size_t *end,
                               unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    row_walk *w = user;
    size_t length = *end - at;
    if (why & LITRYN_DRIVER_NAMED)
    {
        while (w->next < w->count && w->changes[w->next].start < *end)
        {
            const litryn_edit_range r = w->changes[w->next++];
            if (r.start < at || r.end > *end || length < r.end - r.start ||
                r.length > SIZE_MAX - (length - (r.end - r.start)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            length = length - (r.end - r.start) + r.length;
        }
    }
    litryn_result s =
        emit(w, b, at, *end, bases[0], length, prefix, why & LITRYN_DRIVER_VERIFY ? NULL : w->work);
    if (s == LITRYN_OK && !(why & LITRYN_DRIVER_VERIFY) && w->remade)
    {
        litryn_edit_range *ranges = w->remade->data;
        if (w->remade->length && ranges[w->remade->length - 1].end == at)
        {
            litryn_edit_range *r = &ranges[w->remade->length - 1];
            r->end = *end;
            r->length += length;
        }
        else
        {
            const litryn_edit_range r = {at, *end, length};
            s = litryn_vector_append(w->remade, &r, 1);
        }
    }
    *made = s == LITRYN_OK;
    return s;
}

static litryn_result no_reads(void *user, litryn_u64 name, const unsigned char **value,
                              size_t *length, bool *known)
{
    (void)user;
    (void)name;
    (void)value;
    (void)length;
    (void)known;
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result rows_equal(void *user, const litryn_driver_chunk *a,
                                const litryn_driver_chunk *b, bool *equal)
{
    const row_walk *w = user;
    const litryn_driver_stage *stage = &w->stage->stage;
    return stage->equal(stage->user, a, b, equal);
}

static void rows_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    const row_walk *w = user;
    const litryn_driver_stage *stage = &w->stage->stage;
    stage->shape(stage->user, chunk, shape);
}

/* An absent source contributes no rows. */
static const litryn_driver_sequence *edge_sequence(litryn_row_edge edge)
{
    return edge.count && edge.source ? edge.source->sequence : NULL;
}

/* The records, counts and flags move together. Names in different inputs can coincide,
 * so a join gives them names in the new sequence. */
static litryn_result take_edge(litryn_row_writer *writer, litryn_row_edge edge, size_t first)
{
    if (!edge.count)
    {
        return LITRYN_OK;
    }
    litryn_driver_cursor cursor;
    litryn_result s = litryn_driver_cursor_begin(edge_sequence(edge), first, &cursor);
    for (size_t i = 0; s == LITRYN_OK && i < edge.count; ++i)
    {
        litryn_driver_chunk old;
        if (!litryn_driver_cursor_chunk(&cursor, &old))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (writer->build->records->charge)
        {
            old.count[LITRYN_DRIVER_SPACES - 1] = 0;
        }
        s = litryn_row_emit(writer, old.record, old.count, old.flags, NULL);
        litryn_driver_cursor_next(&cursor);
    }
    return s;
}

static const litryn_row_edge no_rows = {0};

static litryn_result whole(const litryn_row_stage *stage, litryn_allocator a,
                           litryn_record_ids *ids, litryn_row_edge head, litryn_row_edge tail,
                           litryn_stage_count *work, litryn_rows *out)
{
    row_walk w = {.stage = stage, .out = out};
    litryn_driver_build b;
    litryn_result s = litryn_driver_build_init_records(&b, a, stage->prefix_size, stage->initial,
                                                       stage->records, ids);
    if (s == LITRYN_OK)
    {
        const size_t gap = stage->count - head.count - tail.count;
        litryn_row_writer writer = {.build = &b, .out = out, .left = head.count + tail.count};
        s = take_edge(&writer, head, 0);
        if (s == LITRYN_OK && (gap || !stage->count))
        {
            s = emit(&w, &b, 0, 0, head.count, gap, stage->initial, work);
        }
        if (s == LITRYN_OK && tail.count)
        {
            const size_t total = litryn_driver_sequence_count(edge_sequence(tail));
            s = take_edge(&writer, tail, total - tail.count);
        }
        s = s == LITRYN_OK ? litryn_driver_build_commit(&b, &out->sequence) : s;
        litryn_driver_build_destroy(&b);
    }
    return s;
}

/* What two rows tell of themselves beside their records. */
static bool told_alike(const litryn_driver_chunk *a, const litryn_driver_chunk *b)
{
    return a->flags == b->flags && !memcmp(a->count, b->count, sizeof(a->count));
}

/* Recompute in a single window without the last sequence or its edit
 * boundaries. Local names and session ids are not semantic values. */
static litryn_result check_whole(const litryn_row_stage *stage, const litryn_rows *out)
{
    litryn_rows cold = {0};
    litryn_result s = whole(stage, stage->scratch, NULL, no_rows, no_rows, NULL, &cold);
    litryn_driver_cursor x;
    litryn_driver_cursor y;
    s = s == LITRYN_OK ? litryn_driver_cursor_begin(out->sequence, 0, &x) : s;
    s = s == LITRYN_OK ? litryn_driver_cursor_begin(cold.sequence, 0, &y) : s;
    for (size_t i = 0; s == LITRYN_OK && i < stage->count; ++i)
    {
        litryn_driver_chunk a;
        litryn_driver_chunk b;
        bool equal = false;
        if (litryn_driver_cursor_chunk(&x, &a) && litryn_driver_cursor_chunk(&y, &b) &&
            told_alike(&a, &b) &&
            (!stage->prefix_size || !memcmp(a.prefix, b.prefix, stage->prefix_size)))
        {
            s = stage->stage.equal(stage->stage.user, &a, &b, &equal);
        }
        s = s == LITRYN_OK && !equal ? LITRYN_ERROR_INVALID_ARGUMENT : s;
        litryn_driver_cursor_next(&x);
        litryn_driver_cursor_next(&y);
    }
    litryn_driver_sequence_drop(cold.sequence);
    return s;
}

/* The old blocks partition the input. Each replacement consumes a
 * disjoint part of it and appends exactly its new length to the result. */
static bool projection_fits(size_t rows, const size_t *ends, size_t blocks,
                            const litryn_edit_range *remade, size_t count)
{
    size_t old = 0;
    for (size_t i = 0; i < blocks; ++i)
    {
        if (ends[i] <= old || ends[i] - old > LITRYN_BLOCK_CAPACITY)
        {
            return false;
        }
        old = ends[i];
    }
    size_t from = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_edit_range r = remade[i];
        if (r.start < from || r.end < r.start || r.end > old || r.start - from > rows ||
            r.length > rows - (r.start - from))
        {
            return false;
        }
        rows -= r.start - from + r.length;
        from = r.end;
    }
    return old - from == rows;
}

litryn_result litryn_rows_project(const litryn_rows *rows, const size_t *ends, size_t blocks,
                                  const litryn_edit_range *remade, size_t count,
                                  litryn_row_block_fn visit, void *user)
{
    const size_t total = litryn_driver_sequence_count(rows->sequence);
    const litryn_edit_range all = {.length = total};
    if (!ends && !blocks && !count)
    {
        remade = &all;
        count = 1;
    }
    if (!visit || (blocks && !ends) || (count && !remade) ||
        !projection_fits(total, ends, blocks, remade, count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t was = 0;
    size_t block = 0;
    size_t change = 0;
    size_t added = 0;
    litryn_driver_place place = {0};
    for (size_t at = 0; at < total;)
    {
        if (!litryn_driver_place_at(rows->sequence, &place, at) || place.first != at ||
            place.end <= at || place.end - at > LITRYN_BLOCK_CAPACITY)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Split at the ends of replacements and of old and new blocks.
         * Every slice consumes at least one row of this block. */
        litryn_row_slice parts[LITRYN_BLOCK_CAPACITY];
        size_t used = 0;
        while (at < place.end)
        {
            while (!added && change < count && remade[change].start == was)
            {
                was = remade[change].end;
                added = remade[change++].length;
            }
            const size_t left = place.end - at;
            if (added)
            {
                const size_t n = added < left ? added : left;
                parts[used++] = (litryn_row_slice){SIZE_MAX, 0, n};
                added -= n;
                at += n;
                continue;
            }
            while (block < blocks && ends[block] <= was)
            {
                ++block;
            }
            if (block == blocks)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            size_t end = ends[block];
            if (change < count && remade[change].start < end)
            {
                end = remade[change].start;
            }
            const size_t n = end - was < left ? end - was : left;
            parts[used++] = (litryn_row_slice){block, was - (block ? ends[block - 1] : 0), n};
            was += n;
            at += n;
        }
        const litryn_result s = visit(user, place.first, place.end, parts, used);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    return LITRYN_OK;
}

/* The last rows [start, end) replaced by `length`, after the changes there are. */
static litryn_result replaced(litryn_vector *changes, bool insertions, size_t start, size_t end,
                              size_t length)
{
    if (start == end && !length)
    {
        return LITRYN_OK;
    }
    litryn_edit_range *ranges = changes->data;
    litryn_edit_range *last = changes->length ? &ranges[changes->length - 1] : NULL;
    if (!insertions && start == end && !(last && last->end == start))
    {
        end += !start;
        start -= start != 0;
        ++length;
    }
    if (last && last->end == start)
    {
        last->end = end;
        last->length += length;
        return LITRYN_OK;
    }
    const litryn_edit_range r = {start, end, length};
    return litryn_vector_append(changes, &r, 1);
}

/* A reader's index supplies possible positions. Check them in order,
 * without asking a second time about a rejected pair. */
static litryn_result candidates(const litryn_row_matcher *m, size_t row, size_t from, size_t end,
                                size_t *at, bool *stands)
{
    const size_t failed = *at;
    for (size_t low = from; !*stands && low < end; low = *at + 1)
    {
        *at = low <= failed && failed < end ? failed : end;
        litryn_result s = m->candidate(m->user, row, low, end, at);
        if (s != LITRYN_OK || *at == SIZE_MAX)
        {
            return s;
        }
        if (*at < low || *at >= end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (*at != failed)
        {
            s = m->stands(m->user, *at, row, stands);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
    }
    return LITRYN_OK;
}

/* The rows outside [first, past) are absent. They cannot establish either
 * edge, and do not have to be visited in the middle. */
static litryn_result match(const litryn_row_matcher *m, size_t was, size_t now, size_t first,
                           size_t past, litryn_vector *changes)
{
    const size_t shorter = was < now ? was : now;
    size_t before = 0;
    size_t after = 0;
    while (!first && before < shorter && before < past)
    {
        bool stands = false;
        const litryn_result s = m->stands(m->user, before, before, &stands);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (!stands)
        {
            break;
        }
        ++before;
    }
    while (past == now && after < shorter - before && after < now - first)
    {
        /* At equal lengths the walks can meet on the same failed pair. */
        if (!first && was == now && now - 1 - after == before)
        {
            break;
        }
        bool stands = false;
        const litryn_result s = m->stands(m->user, was - 1 - after, now - 1 - after, &stands);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (!stands)
        {
            break;
        }
        ++after;
    }
    const size_t end = was - after;
    size_t from = before; /* The last rows from here on are not matched yet, */
    size_t open = before; /* nor are the rows from here to `row`. */
    /* Advance both positions together from the last match. The unseen
     * rows before the requested interval advance the old position too. */
    size_t position = first + before < end ? first + before : end;
    litryn_result s = LITRYN_OK;
    for (size_t row = first + before; s == LITRYN_OK && row < past - after; ++row)
    {
        size_t at = position;
        bool stands = false;
        /* The first and last pairs can already have failed at the edges. */
        if (at < end && !(row == before && !first) &&
            !(past == now && row + 1 == past - after && at + 1 == end))
        {
            s = m->stands(m->user, at, row, &stands);
        }
        if (s == LITRYN_OK && !stands && m->candidate)
        {
            const size_t limit = end - (from < end && past == now && row + 1 == past - after);
            s = candidates(m, row, from, limit, &at, &stands);
        }
        if (s == LITRYN_OK && stands)
        {
            if (changes && (from != at || row != open))
            {
                s = replaced(changes, m->insertions, from, at, row - open);
            }
            from = at + 1;
            open = row + 1;
            position = from;
        }
        else if (position < end)
        {
            ++position;
        }
    }
    return s == LITRYN_OK && changes && (from != end || now - after != open)
               ? replaced(changes, m->insertions, from, end, now - after - open)
               : s;
}

litryn_result litryn_rows_match(const litryn_row_matcher *m, size_t was, size_t now,
                                litryn_vector *changes)
{
    return !was || changes->length ? LITRYN_ERROR_INVALID_ARGUMENT
                                   : match(m, was, now, 0, now, changes);
}

typedef struct replacement
{
    const litryn_row_matcher *matcher;
    size_t *previous;
    size_t first, was, now;
} replacement;

static litryn_result inside(void *user, size_t was, size_t now, bool *stands)
{
    const replacement *r = user;
    was += r->was;
    now += r->now;
    size_t *at = &r->previous[now - r->first];
    if (*at != SIZE_MAX)
    {
        *stands = *at == was;
        return LITRYN_OK;
    }
    const litryn_result s = r->matcher->stands(r->matcher->user, was, now, stands);
    if (s == LITRYN_OK && *stands)
    {
        *at = was;
    }
    return s;
}

litryn_result litryn_rows_match_range(const litryn_row_matcher *m, const litryn_edit_index *change,
                                      size_t first, size_t end, size_t *previous)
{
    if (!m || !m->stands || m->candidate || !change || first > end || (first < end && !previous))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool complete = true;
    for (size_t k = 0; k < end - first; ++k)
    {
        bool stands = false;
        if (previous[k] != SIZE_MAX)
        {
            const litryn_result s = m->stands(m->user, previous[k], first + k, &stands);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
        if (!stands)
        {
            previous[k] = SIZE_MAX;
            complete = false;
        }
    }
    if (complete)
    {
        return LITRYN_OK;
    }
    for (size_t at = first; at < end;)
    {
        size_t k = 0;
        const size_t was = litryn_edit_index_last(change, at, &k);
        replacement part = {.matcher = m, .previous = previous, .first = first};
        litryn_result s;
        if (was != SIZE_MAX)
        {
            bool stands = false;
            s = inside(&part, was, at++, &stands);
        }
        else
        {
            const litryn_edit_range *r = &change->range[k];
            part.was = r->start;
            part.now = r->start + change->moved[k];
            const litryn_row_matcher reader = {.user = &part, .stands = inside};
            const size_t past = end - part.now < r->length ? end - part.now : r->length;
            s = match(&reader, r->end - r->start, r->length, at - part.now, past, NULL);
            at = part.now + past;
        }
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    return LITRYN_OK;
}

/* Whether row j is the last row i. The driver retains the record of an equal
 * row it replaced, but of rows that are all alike not always the one there. */
static litryn_result row_stands(const litryn_rows *last, size_t i, const litryn_rows *rows,
                                size_t j, litryn_row_equal_fn equal, void *user, bool *stands)
{
    litryn_driver_chunk a;
    litryn_driver_chunk b;
    *stands = false;
    litryn_result s = litryn_driver_sequence_chunk(last->sequence, i, &a);
    s = s == LITRYN_OK ? litryn_driver_sequence_chunk(rows->sequence, j, &b) : s;
    if (s != LITRYN_OK || !a.record || !b.record || !told_alike(&a, &b))
    {
        return s;
    }
    *stands = a.record == b.record;
    return *stands ? LITRYN_OK : equal(user, &b, &a, stands);
}

litryn_result litryn_rows_tighten(const litryn_rows *last, const litryn_rows *rows,
                                  litryn_row_equal_fn equal, void *user, litryn_edit_range input,
                                  size_t first, litryn_edit_range *remade)
{
    if (remade->start > input.start || input.start > input.end || input.end > remade->end ||
        first < input.start - remade->start || remade->length < input.length ||
        remade->length - input.length != (remade->end - input.end) + (input.start - remade->start))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t at = first - (input.start - remade->start);
    if (remade->length > SIZE_MAX - at)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result s = LITRYN_OK;
    for (bool stands = true; s == LITRYN_OK && stands && remade->start < input.start;)
    {
        s = row_stands(last, remade->start, rows, at, equal, user, &stands);
        at += stands;
        remade->start += stands;
        remade->length -= stands;
    }
    for (bool stands = true; s == LITRYN_OK && stands && remade->end > input.end;)
    {
        s = row_stands(last, remade->end - 1, rows, at + remade->length - 1, equal, user, &stands);
        remade->end -= stands;
        remade->length -= stands;
    }
    return s;
}

litryn_result litryn_rows_build(const litryn_row_stage *stage, const litryn_rows *last,
                                const litryn_edit_range *changes, size_t count,
                                litryn_vector *remade, litryn_stage_count *work, litryn_rows *out)
{
    *out = (litryn_rows){0};
    if (!last)
    {
        work->made = litryn_stage_sum(work->made, stage->count);
        return whole(stage, stage->store, stage->stage.ids, no_rows, no_rows, work, out);
    }
    out->names = last->names;
    row_walk walk = {.stage = stage,
                     .last = last,
                     .out = out,
                     .changes = changes,
                     .count = count,
                     .remade = remade,
                     .work = work};
    litryn_vector names;
    litryn_result s =
        litryn_vector_init(&names, stage->scratch, sizeof(litryn_u64), _Alignof(litryn_u64));
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
    {
        const litryn_edit_range x = changes[i];
        if (x.start >= x.end || x.end > litryn_driver_sequence_count(last->sequence) ||
            (i && changes[i - 1].end > x.start))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        litryn_driver_cursor cursor;
        s = litryn_driver_cursor_begin(last->sequence, x.start, &cursor);
        for (size_t j = x.start; s == LITRYN_OK && j < x.end; ++j)
        {
            litryn_driver_chunk old;
            s = litryn_driver_cursor_chunk(&cursor, &old)
                    ? litryn_vector_append(&names, &old.identity, 1)
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            litryn_driver_cursor_next(&cursor);
        }
    }
    if (s == LITRYN_OK)
    {
        const litryn_driver_change change = {.identities = names.data, .count = names.length};
        const litryn_driver_stage driver = {.user = &walk,
                                            .ids = stage->stage.ids,
                                            .make = make_rows,
                                            .read = no_reads,
                                            .shape = rows_shape,
                                            .equal = rows_equal,
                                            .verify = stage->stage.verify};
        litryn_driver_report report;
        s = litryn_driver_walk(stage->scratch, last->sequence, &change, &driver, &report,
                               &out->sequence);
        if (s == LITRYN_OK)
        {
            litryn_driver_report_count(&report, work);
            if (report.outcome != LITRYN_DRIVER_TAKEN || walk.next != count ||
                litryn_driver_sequence_count(out->sequence) != stage->count)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    litryn_vector_destroy(&names);
    return s == LITRYN_OK && stage->stage.verify ? check_whole(stage, out) : s;
}

litryn_result litryn_rows_derive(const litryn_row_stage *stage, litryn_row_edge head,
                                 litryn_row_edge tail, litryn_stage_count *work, litryn_rows *out)
{
    *out = (litryn_rows){0};
    const size_t before = litryn_driver_sequence_count(edge_sequence(head));
    const size_t after = litryn_driver_sequence_count(edge_sequence(tail));
    if (stage->prefix_size || stage->stage.ids || !stage->records || head.count > stage->count ||
        tail.count > stage->count - head.count || head.count > before || tail.count > after)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t taken = head.count + tail.count;
    if (!taken)
    {
        return litryn_rows_build(stage, NULL, NULL, 0, NULL, work, out);
    }
    const litryn_rows *last = head.count ? head.source : tail.source;
    const size_t was = head.count ? before : after;
    litryn_result s;
    if ((!tail.count || last == tail.source) &&
        (taken < was || (taken == was && taken == stage->count)))
    {
        const litryn_edit_range change = {head.count, was - tail.count, stage->count - taken};
        s = litryn_rows_build(stage, last, &change, taken < was, NULL, work, out);
    }
    else
    {
        /* Two sources, or a gap with no old row to replace. The same row writer
         * places all three parts, deriving their positions from their counts. */
        s = whole(stage, stage->store, NULL, head, tail, work, out);
        work->made = litryn_stage_sum(work->made, stage->count - taken);
        work->copied = litryn_stage_sum(work->copied, taken);
        work->walked = litryn_stage_sum(work->walked, taken);
        if (s == LITRYN_OK && stage->stage.verify)
        {
            s = check_whole(stage, out);
        }
    }
    if (s != LITRYN_OK)
    {
        litryn_driver_sequence_drop(out->sequence);
        *out = (litryn_rows){0};
    }
    return s;
}

litryn_result litryn_rows_between(const litryn_edit_range *a, size_t na, const litryn_edit_range *b,
                                  size_t nb, litryn_vector *changes)
{
    size_t i = 0;
    size_t j = 0;
    size_t moved = 0; /* Base to a, modular. */
    while (i < na || j < nb)
    {
        const size_t first =
            j == nb || (i < na && a[i].start < b[j].start) ? a[i].start : b[j].start;
        size_t end = first;
        size_t left = 0;
        size_t right = 0;
        /* Close over intersecting and adjacent edits before either pass
         * can reuse a row. Growth inside this interval is modular. */
        while ((i < na && a[i].start <= end) || (j < nb && b[j].start <= end))
        {
            const bool before = i < na && a[i].start <= end;
            const litryn_edit_range x = before ? a[i++] : b[j++];
            if (x.start >= x.end)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            end = end > x.end ? end : x.end;
            const size_t growth = x.length - (x.end - x.start);
            if (before)
            {
                left += growth;
            }
            else
            {
                right += growth;
            }
        }
        const litryn_edit_range r = {first + moved, end + moved + left, end - first + right};
        if (r.start != r.end || r.length)
        {
            const litryn_result s = litryn_vector_append(changes, &r, 1);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
        moved += left;
    }
    return LITRYN_OK;
}

/* A second input can split a range the first input left unchanged. Check
 * unproved values once, even when the first difference must be made next. */
static litryn_result value_range(litryn_dependent_rows *stage, const litryn_blocks *last, size_t at,
                                 size_t was, size_t *length, litryn_u64 *value)
{
    size_t n = 0;
    while (n < *length)
    {
        if (stage->values_known && litryn_edit_walk_from(&stage->values, at + n) == was + n)
        {
            const size_t run = litryn_edit_walk_kept(&stage->values, was + n, *length - n);
            if (!run)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            n += run;
            continue;
        }
        litryn_u64 previous;
        const litryn_result s =
            stage->read(stage->user, at + n, litryn_blocks_get(last, was + n), value, &previous);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (*value != previous)
        {
            break;
        }
        ++n;
    }
    *length = n;
    return LITRYN_OK;
}

static litryn_result place_rows(const litryn_dependent_rows *stage, const litryn_blocks *last,
                                size_t was, size_t count, litryn_blocks *out,
                                litryn_row_counts *work)
{
    litryn_result s;
    if (litryn_blocks_can_share(out, last))
    {
        s = litryn_blocks_share(out, last, was, count);
        ++work->shared;
    }
    else
    {
        s = litryn_blocks_copy(out, last, was, count);
        work->copied += count;
    }
    work->kept += count;
    return s == LITRYN_OK && stage->check ? stage->check(stage->user, out->count) : s;
}

litryn_result litryn_rows_follow(const litryn_dependent_rows *stage, const litryn_blocks *last,
                                 litryn_blocks *out, litryn_vector *remade, litryn_row_counts *work)
{
    *work = (litryn_row_counts){0};
    if (out->count || (remade && remade->length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_dependent_rows rows = *stage;
    size_t was = 0;
    size_t made = 0;
    litryn_result s = LITRYN_OK;
    while (s == LITRYN_OK && out->count < rows.count)
    {
        const size_t at = out->count;
        const size_t from = last ? litryn_edit_walk_from(&rows.changes, at) : SIZE_MAX;
        size_t count = 0;
        if (from != SIZE_MAX)
        {
            count = litryn_edit_walk_kept(&rows.changes, from, rows.count - at);
            if (from < was || from >= last->count || !count || count > last->count - from)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (rows.refresh & last->flags)
            {
                ++work->searches;
                const size_t next = litryn_blocks_find_flagged(last, from, rows.refresh);
                if (next - from < count)
                {
                    count = next - from;
                }
            }
        }
        const size_t input = count;
        litryn_u64 value = 0;
        litryn_u64 ignored = 0;
        if (rows.read)
        {
            s = count ? value_range(&rows, last, at, from, &count, &value)
                      : rows.read(rows.user, at, NULL, &value, &ignored);
        }
        if (s == LITRYN_OK && count)
        {
            if (remade)
            {
                s = replaced(remade, true, was, from, at - made);
            }
            if (s == LITRYN_OK)
            {
                s = place_rows(&rows, last, from, count, out, work);
                was = from + count;
                made = at + count;
            }
        }
        if (s == LITRYN_OK && (!input || count < input))
        {
            s = rows.make(rows.user, at + count, value);
            if (s == LITRYN_OK && out->count != at + count + 1)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if (s == LITRYN_OK && last &&
        (litryn_edit_walk_from(&rows.changes, rows.count) != last->count ||
         rows.changes.k != rows.changes.count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s == LITRYN_OK && last && remade)
    {
        s = replaced(remade, true, was, last->count, rows.count - made);
    }
    return s == LITRYN_OK ? litryn_blocks_finish(out) : s;
}
