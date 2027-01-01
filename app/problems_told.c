#include "problems_told.h"
#include "document_problems.h"
#include <string.h>
#define TRY(x) \
    do \
    { \
        litryn_result r_ = (x); \
        if (r_ != LITRYN_OK) \
        { \
            return r_; \
        } \
    } while (0)

typedef litryn_told_problem told_problem;

litryn_result litryn_problems_told_init(litryn_problems_told *t, litryn_allocator allocator)
{
    *t = (litryn_problems_told){0};
    litryn_result r =
        litryn_vector_init(&t->held, allocator, sizeof(told_problem), _Alignof(told_problem));
    r = r == LITRYN_OK
            ? litryn_vector_init(&t->next, allocator, sizeof(told_problem), _Alignof(told_problem))
            : r;
    return r == LITRYN_OK ? litryn_vector_init(&t->changes, allocator, sizeof(litryn_told_change),
                                               _Alignof(litryn_told_change))
                          : r;
}

void litryn_problems_told_destroy(litryn_problems_told *t)
{
    litryn_vector_destroy(&t->held);
    litryn_vector_destroy(&t->next);
    litryn_vector_destroy(&t->changes);
}

void litryn_problems_told_forget(litryn_problems_told *t)
{
    litryn_vector_clear(&t->held);
    t->made = 0;
}

/* Moves [*from, *from + length) behind a replacement; false for a place it cuts. */
static bool moved(litryn_u64 *from, litryn_u64 length, const litryn_told_span *r)
{
    if (*from + length <= r->from)
    {
        return true;
    }
    if (*from < r->to)
    {
        return false;
    }
    *from = *from - r->to + r->from + r->inserted;
    return true;
}

void litryn_problems_told_move(litryn_problems_told *t, const litryn_told_span *bytes,
                               const litryn_told_span *text)
{
    told_problem *all = t->held.data;
    size_t kept = 0;
    for (size_t i = 0; i < t->held.length; ++i)
    {
        const litryn_u64 shown = all[i].to - all[i].from;
        if (moved(&all[i].at, all[i].length, bytes) && moved(&all[i].from, shown, text))
        {
            all[i].to = all[i].from + shown;
            if (kept != i)
            {
                all[kept] = all[i];
            }
            ++kept;
        }
    }
    t->held.length = kept;
}

/* The bytes whose text may be another than the host was told: those put there, and as far to either
 * side as a character may reach, or a run of bytes that are no text and are shown as one. */
static litryn_result shown_anew(const litryn_source_projection *shown, litryn_u64 revision,
                                const litryn_told_span *bytes, size_t *from, size_t *to)
{
    const size_t reach = 4;
    const size_t whole = litryn_source_projection_get(shown).source_bytes;
    const size_t start = bytes->from > reach ? bytes->from - reach : 0;
    const size_t end = bytes->from + bytes->inserted;
    TRY(litryn_source_projection_shows(
        shown, revision, start, (whole - end > reach ? end + reach : whole) - start, from, to));
    TRY(litryn_source_projection_to_byte(shown, revision, *from, from));
    return litryn_source_projection_to_byte(shown, revision, *to, to);
}

/* Whether `a` stands before `b` in a list: by place, warnings after all else. */
static bool before(const told_problem *a, const told_problem *b)
{
    const bool warned = a->code >= LITRYN_PUBLISHING_WARNING_BASE;
    return warned == (b->code >= LITRYN_PUBLISHING_WARNING_BASE) ? a->at < b->at : !warned;
}

/* What is told of `p` but for the text that shows it. */
static told_problem told_of(const litryn_document_problem *p)
{
    told_problem told = {.code = p->code,
                         .at = p->at,
                         .length = p->length,
                         .page = p->marked ? p->page : UINT64_MAX,
                         .frame = p->marked && p->frame != SIZE_MAX ? p->frame : UINT64_MAX};
    if (p->marked)
    {
        memcpy(told.box, p->box, sizeof(told.box));
    }
    return told;
}

/* One goes or comes, or both, behind the changes so far and `kept` more that stay. */
static litryn_result change(litryn_vector *changes, size_t *kept, bool removed, bool added)
{
    if (!changes->length || *kept)
    {
        const litryn_told_change next = {.kept = *kept};
        TRY(litryn_vector_push(changes, &next, sizeof(next)));
        *kept = 0;
    }
    litryn_told_change *last = (litryn_told_change *)changes->data + changes->length - 1;
    last->removed += removed;
    last->added += added;
    return LITRYN_OK;
}

/* Of a list that is the host's own but for its moves, nothing is told. */
static void tell_none(litryn_problems_told *t)
{
    litryn_vector_clear(&t->next);
    litryn_vector_clear(&t->changes);
    t->added = 0;
}

static litryn_result find_changes(litryn_problems_told *t, const litryn_vector *problems,
                                  const litryn_source_projection *shown,
                                  const litryn_told_span *bytes)
{
    const litryn_u64 revision = litryn_source_projection_get(shown).revision;
    const told_problem *held = t->held.data;
    size_t anew_from = 0;
    size_t anew_to = SIZE_MAX;
    size_t kept = 0;
    size_t i = 0;
    TRY(t->made ? shown_anew(shown, revision, bytes, &anew_from, &anew_to) : LITRYN_OK);
    TRY(litryn_vector_reserve(&t->next, problems->length));
    told_problem *const next = t->next.data;
    for (size_t j = 0; j < problems->length; ++j)
    {
        const litryn_document_problem *const p =
            (const litryn_document_problem *)problems->data + j;
        told_problem now = told_of(p);
        for (; i < t->held.length && before(&held[i], &now); ++i)
        {
            TRY(change(&t->changes, &kept, true, false));
        }
        const told_problem *const there =
            i < t->held.length && !before(&now, &held[i]) ? &held[i++] : NULL;
        if (there && there->length == now.length &&
            (now.at + now.length < anew_from || now.at > anew_to))
        {
            now.from = there->from;
            now.to = there->to;
        }
        else
        {
            size_t from;
            size_t to;
            TRY(litryn_source_projection_shows(shown, revision, p->at, p->length, &from, &to));
            now.from = from;
            now.to = to;
        }
        if (there && !memcmp(there, &now, sizeof(now)))
        {
            ++kept;
        }
        else
        {
            TRY(change(&t->changes, &kept, there != NULL, true));
            ++t->added;
        }
        next[j] = now;
    }
    t->next.length = problems->length;
    for (; i < t->held.length; ++i)
    {
        TRY(change(&t->changes, &kept, true, false));
    }
    return LITRYN_OK;
}

litryn_result litryn_problems_told_change(litryn_problems_told *t, litryn_u64 document,
                                          litryn_u64 made, const litryn_vector *problems,
                                          const litryn_source_projection *shown,
                                          const litryn_told_span *bytes)
{
    if (problems && made && t->made == made && t->document == document)
    {
        return LITRYN_OK;
    }
    const litryn_result r =
        problems ? find_changes(t, problems, shown, bytes) : LITRYN_ERROR_OUT_OF_MEMORY;
    if (r != LITRYN_OK)
    {
        tell_none(t);
    }
    t->document = document;
    t->made = r == LITRYN_OK ? made : 0;
    return r;
}

size_t litryn_problems_told_count(const litryn_problems_told *t)
{
    return t->changes.length ? t->next.length : t->held.length;
}

void litryn_problems_told_read(litryn_problems_told *t)
{
    if (t->changes.length)
    {
        const litryn_vector held = t->held;
        t->held = t->next;
        t->next = held;
    }
    tell_none(t);
}
