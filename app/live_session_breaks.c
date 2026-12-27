#include "live_session_breaks.h"
#include "edit_general.h"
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

enum
{
    BREAK_BYTES = sizeof(LITRYN_EDIT_PARAGRAPH_BREAK) - 1
};

size_t litryn_live_break_next(const unsigned char *text, size_t length, size_t at)
{
    while (at + BREAK_BYTES <= length && !litryn_edit_break_at(text, length, at))
    {
        ++at;
    }
    return at + BREAK_BYTES <= length ? at : length;
}

litryn_result litryn_live_breaks_lines(litryn_allocator allocator, const unsigned char *text,
                                       size_t length, litryn_vector *out)
{
    TRY(litryn_vector_init(out, allocator, 1, 1));
    for (size_t at = 0; at < length;)
    {
        const size_t end = litryn_live_break_next(text, length, at);
        TRY(litryn_vector_append(out, text + at, end - at));
        TRY(end < length ? litryn_vector_append(out, "\n", 1) : LITRYN_OK);
        at = end < length ? end + BREAK_BYTES : length;
    }
    return LITRYN_OK;
}

/* The breaks of a text whose edits are planned. */
typedef struct break_run
{
    litryn_live_session *s;
    litryn_revision now;
    litryn_planned_revision *steps; /* Where the source stands. */
    litryn_vector places;           /* size_t: where each break stands. */
    size_t led;                     /* Those made from the first. */
    bool begins;                    /* The first of them begins the text. */
    litryn_authored_edit_post_selection *post;
    litryn_source_edit whole;
} break_run;

/* Where the last `count` breaks before the caret stand in the source that the edits make. */
static litryn_result places_find(break_run *b, const litryn_source_edit *edits, size_t count,
                                 size_t breaks)
{
    size_t moved = 0; /* Modulo. */
    size_t i = 0;
    while (i < count && b->post->start - edits[i].start - moved > edits[i].insert_length)
    {
        moved += edits[i].insert_length - edits[i].delete_length;
        ++i;
    }
    if (i == count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t start = edits[i].start + moved;
    size_t at = b->post->start - start;
    TRY(litryn_vector_reserve(&b->places, breaks));
    b->places.length = breaks;
    size_t *const place = b->places.data;
    while (breaks && at >= BREAK_BYTES)
    {
        if (litryn_edit_break_at(edits[i].insert, at, at - BREAK_BYTES))
        {
            at -= BREAK_BYTES;
            place[--breaks] = start + at;
        }
        else
        {
            --at;
        }
    }
    return breaks ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
}

/* Enter over the break `i`, which changes nothing beyond the break before it. One that has to
 * `lead` is made only where it writes before its text, and nothing beyond the next: *made. */
static litryn_result break_make(break_run *b, size_t i, bool lead, bool *made)
{
    litryn_live_session *const s = b->s;
    size_t *const place = b->places.data;
    const litryn_u64 revision = litryn_source_revision(s->source);
    const size_t at = place[i];
    const size_t from = i > b->led ? place[i - 1] + BREAK_BYTES : 0;
    const litryn_general_edit_shown shown = {.selected = true};
    litryn_general_edit *g = NULL;
    TRY(litryn_general_edit_plan(s->allocator, s->source, revision, s->syntax, at, at + BREAK_BYTES,
                                 NULL, 0, LITRYN_GENERAL_EDIT_SPLIT, &shown, s->policy.line_ending,
                                 &g));
    const size_t count = g ? litryn_general_edit_count(g) : 0;
    const litryn_source_edit *const planned = count ? litryn_general_edit_edits(g) : NULL;
    litryn_vector edits = {0};
    litryn_result r = LITRYN_ERROR_INVALID_ARGUMENT;
    *made =
        count &&
        (!lead || (planned->start < at &&
                   planned[count - 1].start + planned[count - 1].delete_length <= place[i + 1]));
    if (count && planned->start >= from)
    {
        r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                               _Alignof(litryn_source_edit));
        r = r == LITRYN_OK && *made ? litryn_vector_append(&edits, planned, count) : r;
    }
    if (r == LITRYN_OK && *made)
    {
        /* The caret goes on from a break that ends the text, and stays at the end of any other. */
        const bool ends = at + BREAK_BYTES == b->post->start;
        const size_t end = litryn_edits_place(edits.data, edits.length, b->post->start);
        *b->post = ends ? litryn_general_edit_post(g) : *b->post;
        b->post->start = ends ? b->post->start : end;
        for (size_t k = i + 1; lead && k < b->places.length; ++k)
        {
            place[k] = litryn_edits_place(edits.data, edits.length, place[k]);
        }
        r = litryn_general_edit_hyphens(s->source, revision, s->syntax, &edits, &b->post->start);
        r = r == LITRYN_OK
                ? litryn_planned_revision_go_on(b->steps, &b->now, edits.data, edits.length)
                : r;
    }
    if (r == LITRYN_OK && *made)
    {
        litryn_edits_span(edits.data, edits.length, &b->whole);
    }
    litryn_vector_destroy(&edits);
    litryn_general_edit_destroy(g);
    return r;
}

/* Enter over each break. The last is made first, so that the others stay as they are; but Enter
 * before all the text of a heading or a title leaves that whole, an empty paragraph before it, and
 * there the breaks that begin the text are made from the first. */
static litryn_result breaks_make(break_run *b)
{
    const size_t *const place = b->places.data;
    bool made = b->begins;
    litryn_result r = LITRYN_OK;
    while (r == LITRYN_OK && made && b->led + 1 < b->places.length &&
           place[b->led + 1] == place[b->led] + BREAK_BYTES)
    {
        r = break_make(b, b->led, true, &made);
        b->led += made;
    }
    for (size_t i = b->places.length; r == LITRYN_OK && i-- > b->led;)
    {
        r = break_make(b, i, false, &made);
    }
    return r;
}

litryn_result litryn_live_breaks_part(litryn_live_session *s, const unsigned char *text,
                                      size_t length, const litryn_source_edit *edits, size_t count,
                                      litryn_authored_edit_post_selection *post,
                                      litryn_vector *bytes, litryn_source_edit *whole)
{
    size_t breaks = 0;
    for (size_t at = 0; (at = litryn_live_break_next(text, length, at)) < length; at += BREAK_BYTES)
    {
        ++breaks;
    }
    break_run b = {.s = s,
                   .now = litryn_live_revision_now(s),
                   .post = post,
                   .begins = litryn_edit_break_at(text, length, 0),
                   .whole = {.start = count ? edits->start : 0}};
    b.now.authored = NULL; /* What the text is on its way is read for the next break alone. */
    b.now.sidecar = NULL;
    TRY(litryn_vector_init(bytes, s->allocator, 1, 1));
    TRY(litryn_vector_init(&b.places, s->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result r = places_find(&b, edits, count, breaks);
    r = r == LITRYN_OK ? litryn_planned_revision_enter(s->allocator, &b.now, edits, count, &b.steps)
                       : r;
    if (r == LITRYN_OK)
    {
        litryn_edits_span(edits, count, &b.whole);
        r = breaks_make(&b);
        r = r == LITRYN_OK ? litryn_vector_reserve(bytes, b.whole.insert_length) : r;
        r = r == LITRYN_OK ? litryn_source_copy(s->source, litryn_source_revision(s->source),
                                                b.whole.start, b.whole.insert_length, bytes->data)
                           : r;
        litryn_planned_revision_leave(b.steps, &b.now);
        litryn_planned_revision_destroy(b.steps);
    }
    if (r == LITRYN_OK)
    {
        bytes->length = b.whole.insert_length;
        *whole = b.whole;
        whole->insert = bytes->data;
        post->revision = s->state.revision + 1;
    }
    litryn_vector_destroy(&b.places);
    return r;
}
