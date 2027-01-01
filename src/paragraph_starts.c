#include "paragraph_starts.h"
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The start handed to a run, whose equal values are equal bytes: no row is open between two
 * paragraphs, and it has no padding. Of the note lines it says how many are owed. */
typedef struct handed_start
{
    litryn_u64 region, owed, held;
    litryn_layout_unit used, area, foot;
} handed_start;

static handed_start handed(const litryn_optimizer_cursor *at)
{
    return (handed_start){.region = at->region,
                          .owed = at->due - at->pending,
                          .held = at->held,
                          .used = at->used,
                          .area = at->area,
                          .foot = at->foot};
}

/* The start, the note lines before `due` being due there. */
static litryn_optimizer_cursor cursor_of(const handed_start *h, size_t due)
{
    return (litryn_optimizer_cursor){.region = (size_t)h->region,
                                     .used = h->used,
                                     .area = h->area,
                                     .pending = due - (size_t)h->owed,
                                     .due = due,
                                     .held = h->held != 0,
                                     .foot = h->foot};
}

litryn_result litryn_paragraph_start_runs_init(litryn_paragraph_start_runs *r, litryn_allocator a)
{
    r->end = (litryn_optimizer_cursor){0};
    return litryn_vector_init(&r->runs, a, sizeof(litryn_paragraph_start),
                              _Alignof(litryn_paragraph_start));
}

/* In a starts chunk the low three flag bits hold the reason. The
 * remaining bits hold the distance, independent of the run's position. */
static litryn_paragraph_move moved(const litryn_driver_chunk *run)
{
    return (litryn_paragraph_move){.reason = (unsigned)(run->flags & 7u),
                                   .distance = (size_t)(run->flags >> 3)};
}

litryn_paragraph_move litryn_paragraph_move_at(const litryn_driver_sequence *starts, size_t i)
{
    if (starts && litryn_driver_sequence_flags(starts))
    {
        const size_t k = litryn_driver_sequence_find(starts, LITRYN_STARTS_PARAGRAPHS, i);
        litryn_driver_chunk run;
        if (litryn_driver_sequence_chunk(starts, k, &run) == LITRYN_OK &&
            run.base[LITRYN_STARTS_PARAGRAPHS] == i)
        {
            return moved(&run);
        }
    }
    return (litryn_paragraph_move){0};
}

litryn_result litryn_paragraph_start_note(litryn_paragraph_start_runs *r, size_t paragraph,
                                          const litryn_optimizer_cursor *at,
                                          const litryn_optimizer_cursor *end,
                                          litryn_paragraph_move move)
{
    if (move.reason > 7 || (!move.reason && move.distance))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
#if SIZE_MAX > (UINT64_MAX >> 3)
    if (move.distance > (UINT64_MAX >> 3))
    {
        return LITRYN_ERROR_LIMIT;
    }
#endif
    if (!paragraph)
    {
        const litryn_paragraph_start top = {0};
        TRY(litryn_vector_append(&r->runs, &top, 1));
        r->end = top.at;
    }
    const litryn_paragraph_start *runs = r->runs.data;
    if (move.reason || !r->runs.length || runs[r->runs.length - 1].at.region != at->region ||
        !litryn_optimizer_same_cursor(at, &r->end))
    {
        const litryn_paragraph_start run = {.paragraph = paragraph, .at = *at, .move = move};
        TRY(litryn_vector_append(&r->runs, &run, 1));
    }
    r->end = *end;
    return LITRYN_OK;
}

/* Runs [from, to) of those found, up to paragraph `past`, the last handing on `next`. */
static litryn_result append(litryn_driver_build *build, const litryn_paragraph_start_runs *r,
                            size_t from, size_t to, size_t past,
                            const litryn_optimizer_cursor *next)
{
    const litryn_paragraph_start *runs = r->runs.data;
    for (size_t k = from; k < to; ++k)
    {
        const bool last = k + 1 == to;
        const size_t end = last ? past : runs[k + 1].paragraph;
        const litryn_optimizer_cursor *at = last ? next : &runs[k + 1].at;
        if (end < runs[k].paragraph || (end == runs[k].paragraph && end) ||
            at->due < runs[k].at.due)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t count[LITRYN_DRIVER_SPACES] = {
            [LITRYN_STARTS_PARAGRAPHS] = end - runs[k].paragraph,
            [LITRYN_STARTS_NOTE_LINES] = at->due - runs[k].at.due};
        const handed_start on = handed(at);
        TRY(litryn_driver_build_chunk(build, 0, count, &on));
        if (runs[k].move.reason)
        {
            TRY(litryn_driver_build_flags(build, ((litryn_u64)runs[k].move.distance << 3) |
                                                     runs[k].move.reason));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_paragraph_starts_build(litryn_allocator allocator,
                                            const litryn_paragraph_start_runs *r, size_t paragraphs,
                                            litryn_driver_sequence **out)
{
    const litryn_optimizer_cursor none = {0};
    const handed_start top = handed(&none);
    litryn_driver_build build;
    TRY(litryn_driver_build_init(&build, allocator, sizeof(top), &top));
    litryn_result s = append(&build, r, 0, r->runs.length, paragraphs, &r->end);
    s = s == LITRYN_OK ? litryn_driver_build_commit(&build, out) : s;
    litryn_driver_build_destroy(&build);
    return s;
}

typedef struct splicer
{
    const litryn_driver_sequence *last, *cold;
    const litryn_paragraph_start_runs *found;
    const litryn_paragraph_start_splice *splices;
    size_t count;
} splicer;

static litryn_result splice_read(void *user, litryn_u64 name, const unsigned char **value,
                                 size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false;
    return LITRYN_OK;
}

static litryn_result splice_make(void *user, litryn_driver_build *build, size_t at, size_t *end,
                                 unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    const splicer *s = user;
    (void)prefix;
    (void)bases;
    size_t low = 0;
    size_t high = s->count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (s->splices[middle].first < at)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    const litryn_paragraph_start_splice *x = low < s->count ? &s->splices[low] : NULL;
    *made = why == LITRYN_DRIVER_NAMED && x && x->first == at && x->end == *end;
    if (!*made)
    {
        return LITRYN_OK;
    }
    /* The last run found hands on to the one after the part, or to the text's end. */
    litryn_driver_reader reader = {0};
    const litryn_optimizer_cursor next =
        x->end < litryn_driver_sequence_count(s->last)
            ? cursor_of(litryn_driver_handed_at(s->last, &reader, x->end), x->due)
            : s->found->end;
    return append(build, s->found, x->from, x->from + x->count, x->past, &next);
}

static litryn_result splice_cold(void *user, litryn_allocator allocator,
                                 litryn_driver_sequence **cold)
{
    const splicer *s = user;
    (void)allocator;
    litryn_driver_sequence_hold(s->cold);
    *cold = (litryn_driver_sequence *)(void *)s->cold;
    return LITRYN_OK;
}

/* The note lines due where run `k` of the sequence starts, or its paragraphs end. */
static size_t due_at(const litryn_driver_sequence *starts, size_t k)
{
    size_t base[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(starts, k, base);
    return base[LITRYN_STARTS_NOTE_LINES];
}

/* Whether the parts are in the sequence and apart, each with runs to take, and the first of them
 * starts where the runs before it, unchanged, hand on, as many note lines due as they count. */
static bool splices_hold(const splicer *s)
{
    const litryn_paragraph_start *runs = s->found->runs.data;
    const size_t count = litryn_driver_sequence_count(s->last);
    litryn_driver_reader reader = {0};
    size_t further =
        0; /* The note lines after the part before are numbered so much on (modular). */
    for (size_t i = 0; i < s->count; ++i)
    {
        const litryn_paragraph_start_splice *x = &s->splices[i];
        if (x->first >= x->end || x->end > count || (i && x->first <= s->splices[i - 1].end) ||
            !x->count || x->from >= s->found->runs.length ||
            x->count > s->found->runs.length - x->from)
        {
            return false;
        }
        const handed_start *into = litryn_driver_handed_at(s->last, &reader, x->first);
        const handed_start start = handed(&runs[x->from].at);
        if (!into || memcmp(into, &start, sizeof(start)) ||
            runs[x->from].at.due != due_at(s->last, x->first) + further)
        {
            return false;
        }
        further = x->due - due_at(s->last, x->end);
    }
    return true;
}

litryn_result litryn_paragraph_starts_splice(litryn_allocator scratch,
                                             const litryn_driver_sequence *last,
                                             const litryn_paragraph_start_splice *splices,
                                             size_t count, const litryn_paragraph_start_runs *found,
                                             const litryn_driver_sequence *cold,
                                             litryn_driver_sequence **out)
{
    splicer s = {.last = last, .cold = cold, .found = found, .splices = splices, .count = count};
    if (!splices_hold(&s))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector positions;
    TRY(litryn_vector_init(&positions, scratch, sizeof(size_t), _Alignof(size_t)));
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t k = splices[i].first; status == LITRYN_OK && k < splices[i].end; ++k)
        {
            status = litryn_vector_append(&positions, &k, 1);
        }
    }
    const litryn_driver_change change = {.positions = positions.data,
                                         .position_count = positions.length};
    const litryn_driver_stage stage = {.user = &s,
                                       .read = splice_read,
                                       .make = splice_make,
                                       .verify = cold != NULL,
                                       .cold = splice_cold};
    litryn_driver_report report = {0};
    status = status == LITRYN_OK ? litryn_driver_walk(scratch, last, &change, &stage, &report, out)
                                 : status;
    litryn_vector_destroy(&positions);
    return status == LITRYN_OK && report.outcome != LITRYN_DRIVER_TAKEN
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : status;
}

size_t litryn_paragraph_start_reaching(const litryn_driver_sequence *starts, size_t region,
                                       size_t *steps)
{
    /* Runs ascend by region, those of the notes' bodies, set past every region, last. */
    litryn_driver_reader reader = {0};
    size_t low = 0;
    size_t high = litryn_driver_sequence_count(starts);
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const handed_start *at = litryn_driver_handed_at(starts, &reader, middle);
        ++*steps;
        if (at->region < region)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    size_t base[LITRYN_DRIVER_SPACES] = {0};
    (void)litryn_driver_sequence_bases(starts, low, base);
    return base[LITRYN_STARTS_PARAGRAPHS] ? base[LITRYN_STARTS_PARAGRAPHS] - 1 : 0;
}

const litryn_optimizer_cursor *litryn_paragraph_start_read(litryn_paragraph_start_reader *r,
                                                           const litryn_driver_sequence *starts,
                                                           const litryn_driver_sequence *plans,
                                                           size_t i)
{
    if (r->starts != starts || i < r->paragraph || i >= r->end)
    {
        size_t k = litryn_driver_sequence_find(starts, LITRYN_STARTS_PARAGRAPHS, i);
        litryn_driver_chunk run = {0};
        const handed_start *top = litryn_driver_handed_at(starts, &r->runs, k);
        const bool past = litryn_driver_sequence_chunk(starts, k, &run) != LITRYN_OK;
        const size_t due = !top ? 0 : past ? due_at(starts, k) : run.base[LITRYN_STARTS_NOTE_LINES];
        r->starts = starts;
        r->move = !past && i == run.base[LITRYN_STARTS_PARAGRAPHS] ? moved(&run)
                                                                   : (litryn_paragraph_move){0};
        r->at = top ? cursor_of(top, due) : (litryn_optimizer_cursor){0};
        /* Past the last paragraph no step is taken, and the next read finds its run. */
        r->paragraph = past ? i : run.base[LITRYN_STARTS_PARAGRAPHS];
        r->end = past ? i : r->paragraph + run.count[LITRYN_STARTS_PARAGRAPHS];
    }
    if (r->paragraph < i)
    {
        r->move = (litryn_paragraph_move){0};
    }
    while (r->paragraph < i)
    {
        const struct litryn_optimizer_plan *plan =
            litryn_driver_record_at(plans, &r->plans, r->paragraph++);
        r->at =
            plan ? litryn_optimizer_cursor_after(&r->at, litryn_optimizer_plan_step(plan)) : r->at;
    }
    return &r->at;
}
