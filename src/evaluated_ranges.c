/* The changes the evaluated view reads passes to its consumers. */
#include "evaluated_view.h"
#include <litryn/vector.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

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

/* How many of `count` ascending numbers are less than i. */
static size_t below(const size_t *numbers, size_t count, size_t i)
{
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (numbers[mid] < i)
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
    lo = below(t->made, t->made_count, i);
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
    /* An edge is the last chunk of its interval. */
    const size_t edge = below(t->edges, t->edge_count, i);
    if (edge && t->edges[edge - 1] >= cursor->first)
    {
        cursor->first = t->edges[edge - 1] + 1;
    }
    if (edge < t->edge_count && t->edges[edge] < cursor->end)
    {
        cursor->end = t->edges[edge] + 1;
    }
    cursor->was_first = r ? r->was_first + r->was_count + (cursor->first - start) : cursor->first;
    cursor->occurrences = r ? r->occurrences : 0;
    cursor->kept = true;
}

/* A run appended to `runs` (litryn_evaluated_run), joined with the run before it where they touch
 * or overlap. */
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

litryn_result litryn_evaluated_chunk_runs(const litryn_evaluated_taken *taken, size_t count,
                                          litryn_vector *runs, bool *ranged)
{
    *ranged = false;
    runs->length = 0;
    size_t was_count = count; /* Modular: exact. */
    for (size_t r = 0; r < taken->run_count; ++r)
    {
        was_count -= taken->runs[r].count - taken->runs[r].was_count;
    }
    if (!litryn_evaluated_ranges_fit(taken, was_count, count))
    {
        return LITRYN_OK;
    }
    size_t k = 0;      /* The next made chunk. */
    size_t growth = 0; /* Of the view's runs pushed, modular. */
    size_t moved = 0;  /* Their occurrences', modular. */
    for (size_t r = 0; r <= taken->run_count; ++r)
    {
        const litryn_evaluated_run *run = r < taken->run_count ? &taken->runs[r] : NULL;
        const size_t until = run ? run->first : count;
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
               taken->made[k] < count;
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
        else if (!joined.was_count && joined.first + joined.count < count &&
                 joined.was_first < was_count)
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

/* Chunks [first, end) of a text as the paragraphs they hold text of, with the one before them or
 * after them where `before` or `after`. */
static litryn_edit_range paragraphs_of(litryn_text_cursor *at, const litryn_text_sequence *text,
                                       size_t first, size_t end, bool before, bool after)
{
    const size_t start = litryn_text_place_at(at, text, first - before)->paragraph;
    const size_t stop = litryn_text_place_at(at, text, end)->paragraph;
    return (litryn_edit_range){.start = start, .end = stop + after};
}

/* Whether chunk `i` goes on with the paragraph of the one before it in either text, `was` its
 * number in the last one. */
static bool goes_on(const litryn_evaluated_taken *taken, litryn_text_cursor at[2], size_t was,
                    size_t i)
{
    return litryn_text_place_at(&at[0], taken->was, was)->chunk->goes_on ||
           litryn_text_place_at(&at[1], taken->now, i)->chunk->goes_on;
}

/* Where a run of a text's chunks that ends at chunk `end` ends as a run of those holding text: all
 * but its last. */
static size_t text_end(const litryn_text_sequence *text, size_t end)
{
    const size_t last = litryn_text_sequence_count(text) - 1;
    return end < last ? end : last;
}

litryn_result litryn_evaluated_paragraph_runs(const litryn_evaluated_taken *taken,
                                              litryn_vector *runs)
{
    litryn_text_cursor at[2] = {0};
    litryn_evaluated_run *const all = runs->data;
    const size_t count = runs->length;
    runs->length = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_evaluated_run r = all[k];
        const size_t was_end = text_end(taken->was, r.was_first + r.was_count);
        const size_t end = text_end(taken->now, r.first + r.count);
        const bool before = goes_on(taken, at, r.was_first, r.first);
        const bool after = goes_on(taken, at, was_end, end);
        const litryn_edit_range was =
            paragraphs_of(&at[0], taken->was, r.was_first, was_end, before, after);
        const litryn_edit_range now =
            paragraphs_of(&at[1], taken->now, r.first, end, before, after);
        /* No more of them than chunks: what is not read yet stays. */
        TRY(run_push(runs, (litryn_evaluated_run){.first = now.start,
                                                  .count = now.end - now.start,
                                                  .was_first = was.start,
                                                  .was_count = was.end - was.start,
                                                  .occurrences = r.occurrences}));
    }
    return LITRYN_OK;
}

size_t litryn_evaluated_previous_paragraph(const void *taken, size_t now)
{
    const litryn_evaluated_taken *t = taken;
    if (now >= litryn_text_sequence_begun(t->now))
    {
        return SIZE_MAX;
    }
    litryn_text_cursor place = {0};
    const size_t i = litryn_text_place_of_paragraph(&place, t->now, now)->index;
    litryn_driver_chunk chunk;
    if (litryn_driver_sequence_chunk(t->after, i, &chunk) != LITRYN_OK || !chunk.identity)
    {
        return SIZE_MAX;
    }
    const size_t first = litryn_driver_sequence_named(t->after, chunk.identity);
    const size_t prior = litryn_driver_sequence_named(t->before, chunk.identity);
    if (first > i || prior == SIZE_MAX)
    {
        return SIZE_MAX;
    }
    /* As many paragraphs after the first that chunks of its node are of, in how many ever. */
    const size_t after = now - litryn_text_place_at(&place, t->now, first)->paragraph;
    const size_t at = litryn_text_place_at(&place, t->was, prior)->paragraph + after;
    litryn_driver_chunk old;
    return at < litryn_text_sequence_begun(t->was) &&
                   litryn_driver_sequence_chunk(
                       t->before, litryn_text_place_of_paragraph(&place, t->was, at)->index,
                       &old) == LITRYN_OK &&
                   old.identity == chunk.identity
               ? at
               : SIZE_MAX;
}
