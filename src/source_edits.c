#include "source_edits.h"

#include <string.h>

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

size_t litryn_edits_place(const litryn_source_edit *edits, size_t count, size_t at)
{
    size_t place = at;
    for (size_t i = 0; i < count && edits[i].start < at; ++i)
    {
        const size_t gone = at - edits[i].start;
        place += edits[i].insert_length;
        place -= gone < edits[i].delete_length ? gone : edits[i].delete_length;
    }
    return place;
}

size_t litryn_edits_place_with(const litryn_source_edit *open, size_t open_count,
                               const litryn_source_edit *planned, size_t count, size_t at)
{
    size_t source = 0; /* Where the source goes on after the edits so far, */
    size_t made = 0;   /* where the one they make does, */
    size_t place = 0;  /* and that with `open` made too. */
    size_t from = 0;   /* `source` where `open` alone are made. */
    for (size_t i = 0;; ++i)
    {
        const size_t kept = i < count ? planned[i].start - source : SIZE_MAX;
        const bool here = at - made <= kept;
        source += here ? at - made : kept;
        const size_t to = litryn_edits_place(open, open_count, source);
        place += to - from;
        made += kept;
        if (here || at - made <= planned[i].insert_length)
        {
            return here ? place : place + (at - made);
        }
        made += planned[i].insert_length;
        place += planned[i].insert_length;
        source += planned[i].delete_length;
        from = litryn_edits_place(open, open_count, source);
    }
}

/* Edits being made of the runs of the source that are kept and the bytes written between them. */
typedef struct edits_writer
{
    litryn_vector *edits, *bytes;
    size_t kept; /* Where the source that is kept so far ends, or the last edit does. */
    size_t from; /* Where in `bytes` begins what is written after it. */
} edits_writer;

/* What is taken and written up to the place `end` of the source as an edit of its own. */
static litryn_result edit_end(edits_writer *w, size_t end)
{
    const litryn_source_edit edit = {.start = w->kept,
                                     .delete_length = end - w->kept,
                                     .insert_length = w->bytes->length - w->from};
    w->kept = end;
    w->from = w->bytes->length;
    return edit.delete_length || edit.insert_length ? litryn_vector_append(w->edits, &edit, 1)
                                                    : LITRYN_OK;
}

/* [start, end) of the source kept. */
static litryn_result source_keep(edits_writer *w, size_t start, size_t end)
{
    if (start == end)
    {
        return LITRYN_OK;
    }
    const litryn_result r = edit_end(w, start);
    w->kept = end;
    return r;
}

/* What `first` leaves between two places: the source from `start`, or the bytes `written`. */
typedef struct edits_run
{
    const unsigned char *written;
    size_t start, length;
} edits_run;

static litryn_result run_keep(edits_writer *w, const edits_run *run, size_t from, size_t to)
{
    return run->written ? litryn_vector_append(w->bytes, run->written + from, to - from)
                        : source_keep(w, run->start + from, run->start + to);
}

litryn_result litryn_edits_compose(const litryn_source_edit *first, size_t first_count,
                                   const litryn_source_edit *second, size_t second_count,
                                   litryn_vector *edits, litryn_vector *bytes)
{
    edits_writer w = {.edits = edits, .bytes = bytes};
    size_t at = 0;     /* The run's place in the source that `first` makes, */
    size_t gone = 0;   /* up to where `second` takes that one, */
    size_t next = 0;   /* and its next edit. */
    size_t source = 0; /* Where the source goes on after the edits of `first` so far. */
    for (size_t i = 0; i <= 2 * first_count; ++i)
    {
        const litryn_source_edit *const e = i < 2 * first_count ? first + i / 2 : NULL;
        const edits_run run =
            i % 2 ? (edits_run){.written = e->insert, .length = e->insert_length}
                  : (edits_run){.start = source,
                                .length =
                                    e ? e->start - source : SIZE_MAX - (source > at ? source : at)};
        const size_t end = at + run.length;
        size_t from = gone < at ? at : gone < end ? gone : end;
        TRY(i % 2 && gone <= at ? edit_end(&w, e->start) : LITRYN_OK);
        for (; next < second_count && second[next].start < end; ++next)
        {
            TRY(run_keep(&w, &run, from - at, second[next].start - at));
            TRY(litryn_vector_append(bytes, second[next].insert, second[next].insert_length));
            gone = second[next].start + second[next].delete_length;
            from = gone < end ? gone : end;
        }
        TRY(run_keep(&w, &run, from - at, run.length));
        at = end;
        source = i % 2 ? e->start + e->delete_length : source;
        TRY(i % 2 && gone <= at ? edit_end(&w, source) : LITRYN_OK);
    }
    litryn_source_edit *const made = edits->data;
    size_t from = 0;
    for (size_t i = 0; i < edits->length; ++i)
    {
        made[i].insert = made[i].insert_length ? (const unsigned char *)bytes->data + from : NULL;
        from += made[i].insert_length;
    }
    return LITRYN_OK;
}

litryn_result litryn_edits_join(const litryn_source *source, litryn_u64 revision,
                                const litryn_source_edit *edits, size_t count, litryn_vector *bytes,
                                litryn_source_edit *out)
{
    size_t at = edits[0].start;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t kept = edits[i].start - at;
        if (kept)
        {
            TRY(litryn_vector_reserve(bytes, bytes->length + kept));
            TRY(litryn_source_copy(source, revision, at, kept,
                                   (unsigned char *)bytes->data + bytes->length));
            bytes->length += kept;
        }
        TRY(litryn_vector_append(bytes, edits[i].insert, edits[i].insert_length));
        at = edits[i].start + edits[i].delete_length;
    }
    *out = (litryn_source_edit){.start = edits[0].start,
                                .delete_length = at - edits[0].start,
                                .insert = bytes->length ? bytes->data : NULL,
                                .insert_length = bytes->length};
    return LITRYN_OK;
}

/* Bytes compared with those of the source, piece by piece. */
typedef struct bytes_compared
{
    const unsigned char *bytes;
    bool same;
} bytes_compared;

static litryn_result span_compare(void *user, const unsigned char *bytes, size_t length)
{
    bytes_compared *const c = user;
    c->same = c->same && !memcmp(c->bytes, bytes, length);
    c->bytes += length;
    return LITRYN_OK;
}

void litryn_edits_span(const litryn_source_edit *edits, size_t count, litryn_source_edit *whole)
{
    if (!count)
    {
        return;
    }
    const size_t last = edits[count - 1].start + edits[count - 1].delete_length;
    const size_t end = whole->start + whole->insert_length;
    const size_t before = edits->start < whole->start ? whole->start - edits->start : 0;
    const size_t after = last > end ? last - end : 0;
    whole->start -= before;
    whole->delete_length += before + after;
    whole->insert_length += before + after;
    for (size_t i = 0; i < count; ++i)
    {
        whole->insert_length += edits[i].insert_length - edits[i].delete_length;
    }
}

litryn_result litryn_edits_same(const litryn_source *source, litryn_u64 revision,
                                const litryn_source_edit *edits, size_t count, bool *same)
{
    bytes_compared c = {.same = true};
    for (size_t i = 0; c.same && i < count; ++i)
    {
        c.same = edits[i].insert_length == edits[i].delete_length;
        c.bytes = edits[i].insert;
        TRY(c.same && edits[i].delete_length
                ? litryn_source_visit(source, revision, edits[i].start, edits[i].delete_length,
                                      span_compare, &c)
                : LITRYN_OK);
    }
    *same = c.same;
    return LITRYN_OK;
}
