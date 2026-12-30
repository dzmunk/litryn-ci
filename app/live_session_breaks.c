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
    while (at < length && length - at >= BREAK_BYTES)
    {
        if (litryn_edit_break_at(text, length, at))
        {
            return at;
        }
        ++at;
    }
    return length;
}

static bool blank_at(const unsigned char *text, size_t at)
{
    return text[at] == ' ' || text[at] == '\t';
}

/* Past the break at `at` and those after it with nothing but blanks between them. */
static size_t breaks_past(const unsigned char *text, size_t length, size_t at)
{
    size_t past = at;
    size_t next = at;
    while (next < length && (blank_at(text, next) || litryn_edit_break_at(text, length, next)))
    {
        const bool blank = blank_at(text, next);
        next += blank ? 1 : BREAK_BYTES;
        past = blank ? past : next;
    }
    return past;
}

litryn_result litryn_live_breaks_copy(litryn_allocator allocator, const unsigned char *text,
                                      size_t length, bool lines, litryn_vector *out)
{
    TRY(litryn_vector_init(out, allocator, 1, 1));
    for (size_t at = 0; at < length;)
    {
        const size_t end = litryn_live_break_next(text, length, at);
        size_t shown = end;
        while (!lines && end < length && shown > at && blank_at(text, shown - 1))
        {
            --shown;
        }
        TRY(litryn_vector_append(out, text + at, shown - at));
        if (end == length)
        {
            break;
        }
        TRY(litryn_vector_append(out, lines ? "\n" : LITRYN_EDIT_PARAGRAPH_BREAK,
                                 lines ? 1 : BREAK_BYTES));
        at = lines ? end + BREAK_BYTES : breaks_past(text, length, end);
    }
    return LITRYN_OK;
}

/* The byte at `at` of the source; zero past either end of it. */
static unsigned char byte_there(const litryn_live_session *s, size_t at)
{
    unsigned char byte = 0;
    return at < litryn_source_length(s->source) &&
                   litryn_source_copy(s->source, s->state.revision, at, 1, &byte) == LITRYN_OK
               ? byte
               : 0;
}

/* Reads the blanks round the place an edit left on its line (litryn_authored_edit_post_selection).
 */
void litryn_live_post_line(litryn_live_session *s)
{
    litryn_authored_edit_post_selection *const p = &s->post;
    p->indent = 0;
    for (unsigned char b; (b = byte_there(s, p->start - p->indent - 1)) == ' ' || b == '\t';)
    {
        ++p->indent;
    }
    size_t end = p->start;
    while (byte_there(s, end) == ' ' || byte_there(s, end) == '\t')
    {
        ++end;
    }
    const unsigned char ends = byte_there(s, end);
    end += ends == '\r' && byte_there(s, end + 1) == '\n';
    p->ending = ends == '\r' || ends == '\n' ? end + 1 - p->start : 0;
}

/* The caret behind an edit that ends in a break stands before the text the break moved down, whose
 * call may start after the one that ends with it. A line ending in a `\\verb` is a space, which
 * moves nothing and at its paragraph's end shows nothing: where such end the code's text the caret
 * stays in it before them. */
void litryn_live_past_break(litryn_live_session *s)
{
    const size_t at = s->post.start;
    litryn_general_code code = {LITRYN_GENERAL_CODE_NONE, 0, 0};
    s->post.start_affinity = s->post.end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    if (litryn_general_edit_code_at(s->source, s->state.revision, s->syntax, at, &code) !=
            LITRYN_OK ||
        code.kind != LITRYN_GENERAL_CODE_IN_LINE || code.end != at)
    {
        return;
    }
    unsigned char window[64];
    const size_t before = at - code.start < sizeof(window) ? at - code.start : sizeof(window);
    size_t endings = 0;
    if (litryn_source_copy(s->source, s->state.revision, at - before, before, window) == LITRYN_OK)
    {
        while (endings < before &&
               (window[before - 1 - endings] == '\n' || window[before - 1 - endings] == '\r'))
        {
            ++endings;
        }
    }
    if (endings < before)
    {
        s->post.start -= endings;
        s->post.start_affinity = s->post.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    }
}

/* The breaks of a text whose edits are planned. */
typedef struct break_run
{
    litryn_live_session *s;
    litryn_revision now;
    litryn_planned_revision *steps; /* Where the source stands. */
    litryn_vector places;           /* size_t: where each break stands. */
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

/* Enter over the break `i`, which changes nothing beyond the break before it. */
static litryn_result break_make(break_run *b, size_t i)
{
    litryn_live_session *const s = b->s;
    const size_t *const place = b->places.data;
    const litryn_u64 revision = litryn_source_revision(s->source);
    const size_t at = place[i];
    const size_t from = i ? place[i - 1] + BREAK_BYTES : 0;
    const litryn_general_edit_shown shown = {.selected = true};
    litryn_general_edit *g = NULL;
    TRY(litryn_general_edit_plan(s->allocator, s->source, revision, s->syntax, at, at + BREAK_BYTES,
                                 NULL, 0, LITRYN_GENERAL_EDIT_SPLIT, &shown, s->policy.line_ending,
                                 &g));
    const litryn_source_edit *planned;
    size_t count;
    litryn_vector edits = {0};
    litryn_result r = litryn_general_edit_batch(g, s->source, &planned, &count);
    if (r == LITRYN_OK && (!count || planned->start < from))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                               _Alignof(litryn_source_edit));
        r = r == LITRYN_OK ? litryn_vector_append(&edits, planned, count) : r;
    }
    if (r == LITRYN_OK)
    {
        /* The caret goes on from a break that ends the text, and stays at the end of any other. */
        const bool ends = at + BREAK_BYTES == b->post->start;
        const size_t end = litryn_edits_place(edits.data, edits.length, b->post->start);
        *b->post = ends ? litryn_general_edit_post(g) : *b->post;
        b->post->start = ends ? b->post->start : end;
        r = litryn_general_edit_hyphens(s->source, revision, s->syntax, &edits, &b->post->start, 1);
    }
    r = r == LITRYN_OK ? litryn_planned_revision_go_on(b->steps, &b->now, edits.data, edits.length)
                       : r;
    if (r == LITRYN_OK)
    {
        litryn_edits_span(edits.data, edits.length, &b->whole);
    }
    litryn_vector_destroy(&edits);
    litryn_general_edit_destroy(g);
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
        /* The last first, so that the others stay as they are. */
        for (size_t i = breaks; r == LITRYN_OK && i-- > 0;)
        {
            r = break_make(&b, i);
        }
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
