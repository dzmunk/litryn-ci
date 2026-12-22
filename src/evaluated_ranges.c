/* The changes the evaluated view reads from the realization and passes to its consumers. */
#include "evaluated_ranges.h"

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* A last number of space `s` a kept record names, moved by the runs that end at or before it. */
static size_t moved_past(const litryn_edit_map *map, litryn_edit_space s, size_t at)
{
    return at == SIZE_MAX ? at : litryn_edit_map_past(map, s, at);
}

/* The realization already moved each supplier. Its displacement applies to both
 * source bases only when every positioned supplier moved by the same amount.
 * This handles edits on both sides of a note and multiple disjoint replacements. */
static bool moved_sources(const litryn_text_supplier *was, const litryn_text_supplier *now,
                          const litryn_text_chunk *chunk, litryn_evaluated_chunk_bases *b)
{
    size_t delta = 0;
    bool found = false;
    for (size_t i = 0; i < chunk->supplier_count; ++i)
    {
        if ((chunk->reaches && !chunk->reaches[i].mapped) ||
            !litryn_text_supplier_positioned(&was[i]))
        {
            continue;
        }
        const size_t shift = now[i].origin_base - was[i].origin_base;
        if (found && shift != delta)
        {
            return false;
        }
        delta = shift;
        found = true;
    }
    /* Modular size_t arithmetic also covers deletion in a 32-bit build. */
    if (b->source != UINT64_MAX)
    {
        b->source = (size_t)b->source + delta;
    }
    if (b->empty_source != UINT64_MAX)
    {
        b->empty_source = (size_t)b->empty_source + delta;
    }
    return true;
}

litryn_result litryn_evaluated_rebase(const litryn_evaluated_snapshot *before,
                                      const litryn_text_itemization_view *text,
                                      const litryn_edit_map *runs, const size_t *made, size_t count,
                                      litryn_vector *again, litryn_vector *bases, bool *held)
{
    *held = false;
    TRY(litryn_vector_reserve_exact(bases, text->chunk_count));
    litryn_evaluated_chunk_bases *out = bases->data;
    size_t k = 0;
    for (size_t i = 0; i < text->chunk_count; ++i)
    {
        if (k < count && made[k] == i)
        {
            ++k;
        }
        else
        {
            const size_t j = litryn_edit_map_last(runs, LITRYN_EDIT_CHUNKS, i);
            const litryn_text_chunk_place *now = &text->chunks[i];
            if (j >= before->records.chunk_count || !now->chunk ||
                now->chunk != before->records.chunks[j].chunk)
            {
                return LITRYN_OK;
            }
            const litryn_text_chunk_place *was = &before->records.chunks[j];
            litryn_evaluated_chunk_bases b = before->bases[j];
            if (!now->chunk->supplier_count ||
                moved_sources(before->records.suppliers + was->supplier,
                              text->suppliers + now->supplier, now->chunk, &b))
            {
                b.occurrence = moved_past(runs, LITRYN_EDIT_OCCURRENCES, b.occurrence);
                b.context = moved_past(runs, LITRYN_EDIT_CONTEXTS, b.context);
                out[i] = b;
                continue;
            }
        }
        TRY(litryn_vector_append(again, &i, 1));
    }
    *held = k == count;
    return LITRYN_OK;
}

/* The gaps before, between and after the replacements correspond exactly. */
bool litryn_evaluated_ranges_fit(const litryn_evaluated_taken *taken, size_t was, size_t now)
{
    size_t from = 0;
    size_t to = 0;
    for (size_t k = 0; k < taken->run_count; ++k)
    {
        const litryn_evaluated_run *r = &taken->runs[k];
        if (r->first < to || r->was_first < from || r->first > now || r->was_first > was ||
            r->count > now - r->first || r->was_count > was - r->was_first ||
            r->first - to != r->was_first - from)
        {
            return false;
        }
        from = r->was_first + r->was_count;
        to = r->first + r->count;
    }
    return now - to == was - from;
}

void litryn_evaluated_seek(litryn_evaluated_cursor *cursor, size_t i)
{
    const litryn_evaluated_taken *t = cursor->taken;
    size_t lo = 0;
    size_t hi = t->run_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (t->runs[mid].first <= i)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_evaluated_run *r = lo ? &t->runs[lo - 1] : NULL;
    const size_t start = r ? r->first + r->count : 0;
    if (r && i < start)
    {
        cursor->first = r->first;
        cursor->end = start;
        cursor->was_first = r->count == r->was_count ? r->was_first : SIZE_MAX;
        cursor->kept = false;
        return;
    }
    const size_t stop = lo < t->run_count ? t->runs[lo].first : SIZE_MAX;
    lo = 0;
    hi = t->made_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (t->made[mid] < i)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo < t->made_count && t->made[lo] == i)
    {
        cursor->first = i;
        cursor->end = i + 1;
        cursor->was_first = r ? r->was_first + r->was_count + (i - start) : i;
        cursor->kept = false;
        return;
    }
    cursor->first = lo && t->made[lo - 1] >= start ? t->made[lo - 1] + 1 : start;
    cursor->end = lo < t->made_count && t->made[lo] < stop ? t->made[lo] : stop;
    cursor->was_first = r ? r->was_first + r->was_count + (cursor->first - start) : cursor->first;
    cursor->occurrences = r ? r->occurrences : 0;
    cursor->kept = true;
}

/* A run of paragraphs appended to `runs` (litryn_evaluated_run), joined with the run before it
 * where they touch or overlap. */
static litryn_result run_push(litryn_vector *runs, litryn_evaluated_run r)
{
    litryn_evaluated_run *last =
        runs->length ? (litryn_evaluated_run *)runs->data + runs->length - 1 : NULL;
    if (last && r.first <= last->first + last->count)
    {
        const size_t end = r.first + r.count;
        const size_t was_end = r.was_first + r.was_count;
        last->count = end > last->first + last->count ? end - last->first : last->count;
        last->was_count = was_end > last->was_first + last->was_count ? was_end - last->was_first
                                                                      : last->was_count;
        last->occurrences = r.occurrences;
        return LITRYN_OK;
    }
    return litryn_vector_append(runs, &r, 1);
}

litryn_result litryn_evaluated_paragraph_runs(const litryn_evaluated_taken *taken,
                                              size_t paragraphs, litryn_vector *runs, bool *ranged)
{
    *ranged = false;
    runs->length = 0;
    size_t was_paragraphs = paragraphs; /* Modular: exact. */
    for (size_t r = 0; r < taken->run_count; ++r)
    {
        was_paragraphs -= taken->runs[r].count - taken->runs[r].was_count;
    }
    if (!litryn_evaluated_ranges_fit(taken, was_paragraphs, paragraphs))
    {
        return LITRYN_OK;
    }
    size_t k = 0;      /* The next made chunk. */
    size_t growth = 0; /* Of the view's runs pushed, modular. */
    size_t moved = 0;  /* Their occurrences', modular. */
    for (size_t r = 0; r <= taken->run_count; ++r)
    {
        const litryn_evaluated_run *run = r < taken->run_count ? &taken->runs[r] : NULL;
        const size_t until = run ? run->first : paragraphs;
        /* The chunks made alone before it, each a run of one. */
        for (; k < taken->made_count && taken->made[k] < until; ++k)
        {
            const size_t i = taken->made[k];
            TRY(run_push(runs, (litryn_evaluated_run){i, 1, i - growth, 1, moved}));
        }
        if (!run)
        {
            break;
        }
        litryn_evaluated_run joined = *run;
        /* Those made inside it, and one right after it, joined. */
        for (; k < taken->made_count && taken->made[k] <= joined.first + joined.count &&
               taken->made[k] < paragraphs;
             ++k)
        {
            if (taken->made[k] == joined.first + joined.count)
            {
                ++joined.count;
                ++joined.was_count;
            }
        }
        if (!joined.was_count && joined.first)
        {
            --joined.first;
            --joined.was_first;
            ++joined.count;
            ++joined.was_count;
        }
        else if (!joined.was_count && joined.first + joined.count < paragraphs &&
                 joined.was_first < was_paragraphs)
        {
            ++joined.count;
            ++joined.was_count;
        }
        growth += run->count - run->was_count;
        moved = run->occurrences;
        TRY(run_push(runs, joined));
    }
    const litryn_evaluated_run *joined = runs->data;
    *ranged = runs->length != 0;
    for (size_t i = 0; *ranged && i < runs->length; ++i)
    {
        *ranged = joined[i].was_count != 0;
    }
    return LITRYN_OK;
}

size_t litryn_evaluated_previous_paragraph(const void *taken, size_t now)
{
    const litryn_evaluated_taken *t = taken;
    litryn_driver_chunk chunk;
    if (litryn_driver_sequence_chunk(t->after, now, &chunk) != LITRYN_OK || !chunk.identity)
    {
        return SIZE_MAX;
    }
    const size_t first = litryn_driver_sequence_named(t->after, chunk.identity);
    const size_t prior = litryn_driver_sequence_named(t->before, chunk.identity);
    if (first > now || prior == SIZE_MAX || now - first > SIZE_MAX - prior)
    {
        return SIZE_MAX;
    }
    const size_t at = prior + (now - first);
    litryn_driver_chunk old;
    return litryn_driver_sequence_chunk(t->before, at, &old) == LITRYN_OK &&
                   old.identity == chunk.identity
               ? at
               : SIZE_MAX;
}
