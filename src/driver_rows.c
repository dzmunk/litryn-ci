#include "driver_rows.h"
#include <string.h>

struct litryn_row_writer
{
    litryn_driver_build *build;
    const litryn_rows *last;
    litryn_rows *out;
    size_t at, end, left;
};

typedef struct row_walk
{
    const litryn_row_stage *stage;
    const litryn_rows *last;
    litryn_rows *out;
    const litryn_edit_range *changes;
    size_t count, next;
    litryn_vector *remade;
} row_walk;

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
                          size_t length, const void *prefix)
{
    if (first > w->stage->count || length > w->stage->count - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_row_writer writer = {b, w->last, w->out, at, end, length};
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
    litryn_result s = emit(w, b, at, *end, bases[0], length, prefix);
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

static litryn_result whole(const litryn_row_stage *stage, litryn_allocator a,
                           litryn_record_ids *ids, litryn_rows *out)
{
    row_walk w = {.stage = stage, .out = out};
    litryn_driver_build b;
    litryn_result s = litryn_driver_build_init_records(&b, a, stage->prefix_size, stage->initial,
                                                       stage->records, ids);
    if (s == LITRYN_OK)
    {
        s = emit(&w, &b, 0, 0, 0, stage->count, stage->initial);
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
    litryn_result s = whole(stage, stage->scratch, NULL, &cold);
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

/* The last rows [start, end) replaced by `length`, after the changes there are. */
static litryn_result replaced(litryn_vector *changes, size_t start, size_t end, size_t length)
{
    if (start == end && !length)
    {
        return LITRYN_OK;
    }
    litryn_edit_range *ranges = changes->data;
    litryn_edit_range *last = changes->length ? &ranges[changes->length - 1] : NULL;
    if (start == end && !(last && last->end == start))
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

litryn_result litryn_rows_match(const litryn_row_matcher *m, size_t was, size_t now,
                                litryn_vector *changes)
{
    if (!was || changes->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t shorter = was < now ? was : now;
    size_t before = 0;
    size_t after = 0;
    litryn_result s = LITRYN_OK;
    for (bool stands = true; s == LITRYN_OK && stands && before < shorter; before += stands)
    {
        stands = false;
        s = m->stands(m->user, before, before, &stands);
    }
    for (bool stands = true; s == LITRYN_OK && stands && after < shorter - before; after += stands)
    {
        stands = false;
        s = m->stands(m->user, was - 1 - after, now - 1 - after, &stands);
    }
    const size_t end = was - after;
    size_t from = before; /* The last rows from here on are not matched yet, */
    size_t open = before; /* nor are the rows from here to `row`. */
    for (size_t row = before; s == LITRYN_OK && row < now - after; ++row)
    {
        size_t at = from + (row - open);
        bool stands = false;
        s = at < end ? m->stands(m->user, at, row, &stands) : LITRYN_OK;
        if (s == LITRYN_OK && !stands && m->find)
        {
            s = m->find(m->user, row, from, end, &at);
            stands = s == LITRYN_OK && at != SIZE_MAX;
        }
        if (s == LITRYN_OK && stands)
        {
            s = replaced(changes, from, at, row - open);
            from = at + 1;
            open = row + 1;
        }
    }
    return s == LITRYN_OK ? replaced(changes, from, end, now - after - open) : s;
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
        return whole(stage, stage->store, stage->stage.ids, out);
    }
    out->names = last->names;
    row_walk walk = {.stage = stage,
                     .last = last,
                     .out = out,
                     .changes = changes,
                     .count = count,
                     .remade = remade};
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
