#include "live_session_opened.h"
#include "edit_general.h"
#include "live_session_typed_formats.h"
#include "source_edits.h"

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

litryn_result litryn_live_opened_start(litryn_live_session *s, const size_t *places, size_t count,
                                       litryn_live_opened *out)
{
    *out = (litryn_live_opened){.now = litryn_live_revision_now(s)};
    TRY(litryn_vector_init(&out->edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    TRY(litryn_general_edit_groups_open(s->source, s->state.revision, s->syntax, places, count,
                                        &out->edits));
    return out->edits.length
               ? litryn_planned_revision_enter(s->allocator, &out->now, out->edits.data,
                                               out->edits.length, &out->planned)
               : LITRYN_OK;
}

void litryn_live_opened_end(litryn_live_opened *o)
{
    if (o->planned)
    {
        litryn_planned_revision_leave(o->planned, &o->now);
        litryn_planned_revision_destroy(o->planned);
    }
    litryn_vector_destroy(&o->edits);
}

size_t litryn_live_opened_place(const litryn_live_opened *o, size_t at)
{
    return litryn_edits_place(o->edits.data, o->edits.length, at);
}

litryn_result litryn_live_opened_origins(litryn_live_session *s, const litryn_live_opened *o,
                                         const litryn_vector *origins, litryn_vector *out)
{
    TRY(litryn_vector_init(out, s->allocator, sizeof(litryn_authored_origin),
                           _Alignof(litryn_authored_origin)));
    TRY(litryn_vector_append(out, origins->data, origins->length));
    litryn_authored_origin *const all = out->data;
    for (size_t i = 0; i < out->length; ++i)
    {
        const size_t end = litryn_live_opened_place(o, all[i].start + all[i].length);
        all[i].start = litryn_live_opened_place(o, all[i].start);
        all[i].length = end - all[i].start;
    }
    return LITRYN_OK;
}

/* Leaves the edits `first` to `last` out of those that open the groups, where they open one that
 * `planned` write nothing in and take nothing of: what is planned after it, and the place *post of
 * the source it makes, follow. *left is false for a group that it reaches into. */
static void group_left(litryn_vector *open, size_t first, size_t last, litryn_source_edit *planned,
                       size_t count, litryn_authored_edit_post_selection *post, bool *left)
{
    litryn_source_edit *const all = open->data;
    const size_t from = litryn_edits_place(all, open->length, all[first].start);
    const size_t to =
        litryn_edits_place(all, open->length, all[last].start + all[last].delete_length);
    *left = true;
    for (size_t i = 0; *left && i < count; ++i)
    {
        *left = planned[i].start >= to || planned[i].start + planned[i].delete_length <= from;
    }
    if (!*left)
    {
        return;
    }
    size_t place = post->start;
    size_t grown = 0; /* Modulo. */
    for (size_t i = first; i <= last; ++i)
    {
        const size_t past =
            litryn_edits_place(all, open->length, all[i].start) + all[i].insert_length;
        const size_t length = all[i].delete_length - all[i].insert_length;
        place += litryn_edits_place(planned, count, past) <= post->start ? length : 0;
        grown += length;
    }
    post->start = place;
    for (size_t i = 0; i < count; ++i)
    {
        planned[i].start += planned[i].start >= to ? grown : 0;
    }
    memmove(all + first, all + last + 1, (open->length - last - 1) * sizeof(*all));
    open->length -= last + 1 - first;
}

litryn_result litryn_live_opened_edits(litryn_live_session *s, litryn_live_opened *o,
                                       const litryn_source_edit *planned, size_t count,
                                       litryn_authored_edit_post_selection *post,
                                       litryn_vector *edits, litryn_vector *bytes)
{
    bool same = false;
    TRY(o->edits.length
            ? litryn_edits_same(s->source, litryn_source_revision(s->source), planned, count, &same)
            : LITRYN_OK);
    if (same)
    {
        return LITRYN_OK;
    }
    litryn_vector moved;
    TRY(litryn_vector_init(&moved, s->allocator, sizeof(*planned), _Alignof(litryn_source_edit)));
    litryn_result r = o->edits.length ? litryn_vector_append(&moved, planned, count) : LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && post && i < o->edits.length;)
    {
        /* A group's first edit writes its `{`, its last one its `}`. */
        const litryn_source_edit *const open = o->edits.data;
        size_t last = i;
        while (last + 1 < o->edits.length &&
               (open[last].insert_length != 1 || *(const char *)open[last].insert != '}'))
        {
            ++last;
        }
        bool left;
        group_left(&o->edits, i, last, moved.data, count, post, &left);
        i = left ? i : last + 1;
    }
    r = r == LITRYN_OK
            ? litryn_edits_compose(o->edits.data, o->edits.length,
                                   moved.length ? moved.data : planned, count, edits, bytes)
            : r;
    litryn_vector_destroy(&moved);
    return r;
}

litryn_result litryn_live_opened_apply(litryn_live_session *s, litryn_live_edit_target id,
                                       const native_selection *proved, const void *text,
                                       size_t length, const litryn_vector *edits, bool opens,
                                       litryn_authored_edit_post_selection *post,
                                       litryn_live_update *out)
{
    if (!opens || (!length && edits->length <= s->policy.edits))
    {
        return litryn_live_typed_apply(s, id, proved, text, length, edits->data, edits->length,
                                       true, post, out);
    }
    litryn_vector bytes;
    litryn_source_edit whole;
    TRY(litryn_vector_init(&bytes, s->allocator, 1, 1));
    litryn_result r =
        litryn_edits_join(s->source, s->state.revision, edits->data, edits->length, &bytes, &whole);
    if (r == LITRYN_OK && length && post->start >= whole.start &&
        post->start - whole.start <= whole.insert_length)
    {
        const size_t end = post->start - whole.start;
        s->kept_written[0] = litryn_live_typed_start(whole.insert, 0, end, text, length);
        s->kept_written[1] = whole.insert_length - end;
    }
    r = r == LITRYN_OK
            ? litryn_live_typed_apply(s, id, proved, text, length, &whole, 1, true, post, out)
            : r;
    litryn_vector_destroy(&bytes);
    return r;
}

litryn_result litryn_live_items_left(litryn_live_session *s, const size_t *places, size_t count,
                                     bool starts, litryn_vector *edits, litryn_vector *bytes,
                                     litryn_authored_edit_post_selection *post, bool *found,
                                     bool *opens)
{
    litryn_live_opened opened;
    litryn_vector moved = {0};
    litryn_general_edit *g = NULL;
    litryn_result r = litryn_live_opened_start(s, places, count, &opened);
    r = r == LITRYN_OK ? litryn_vector_init(&moved, s->allocator, sizeof(size_t), _Alignof(size_t))
                       : r;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const size_t place = litryn_live_opened_place(&opened, places[i]);
        r = litryn_vector_append(&moved, &place, 1);
    }
    r = r == LITRYN_OK
            ? litryn_general_edit_leave_plan(s->allocator, s->source,
                                             litryn_source_revision(s->source), s->syntax,
                                             moved.data, count, starts, s->policy.line_ending, &g)
            : r;
    *found = r == LITRYN_OK && g;
    *opens = opened.edits.length != 0;
    if (*found)
    {
        *post = litryn_general_edit_post(g);
        r = litryn_live_opened_edits(s, &opened, litryn_general_edit_edits(g),
                                     litryn_general_edit_count(g), post, edits, bytes);
        post->revision = s->state.revision + 1; /* One transaction, with what opens the groups. */
    }
    litryn_general_edit_destroy(g);
    litryn_vector_destroy(&moved);
    litryn_live_opened_end(&opened);
    return r;
}

/* A change that writes markup and reads no text of a literal group, planned on the source as it
 * stands: made with what opens the groups of prose it writes in, or takes the delimiters of. */
typedef struct rounds
{
    const litryn_source_edit *made; /* The edits of both, */
    size_t count;
    const litryn_source_edit *planned; /* those of the change alone, */
    size_t planned_count;
    litryn_vector open; /* and those of the groups; none where there are none. */
    litryn_vector edits, bytes;
} rounds;

/* The planned edits must live as long as *out, which rounds_destroy frees whatever
 * this returns. */
static litryn_result rounds_make(litryn_live_session *s, const litryn_source_edit *planned,
                                 size_t count, rounds *out)
{
    *out = (rounds){.made = planned, .count = count, .planned = planned, .planned_count = count};
    litryn_vector places;
    litryn_vector moved;
    TRY(litryn_vector_init(&out->open, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    TRY(litryn_vector_init(&out->edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    TRY(litryn_vector_init(&out->bytes, s->allocator, 1, 1));
    TRY(litryn_vector_init(&places, s->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const size_t ends[2] = {planned[i].start, planned[i].start + planned[i].delete_length};
        r = litryn_vector_append(&places, ends, 2);
    }
    r = r == LITRYN_OK ? litryn_general_edit_groups_open(s->source, s->state.revision, s->syntax,
                                                         places.data, places.length, &out->open)
                       : r;
    litryn_vector_destroy(&places);
    if (r != LITRYN_OK || !out->open.length)
    {
        return r;
    }
    TRY(litryn_vector_init(&moved, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_source_edit edit = planned[i];
        edit.start = litryn_edits_place(out->open.data, out->open.length, planned[i].start);
        edit.delete_length = litryn_edits_place(out->open.data, out->open.length,
                                                planned[i].start + planned[i].delete_length) -
                             edit.start;
        r = litryn_vector_append(&moved, &edit, 1);
    }
    r = r == LITRYN_OK ? litryn_edits_compose(out->open.data, out->open.length, moved.data,
                                              moved.length, &out->edits, &out->bytes)
                       : r;
    litryn_vector_destroy(&moved);
    out->made = out->edits.data;
    out->count = out->edits.length;
    return r;
}

/* Move the planned selection past the groups opened with the change. */
static void rounds_post(const rounds *c, litryn_authored_edit_post_selection *post)
{
    if (c->open.length)
    {
        const size_t end = litryn_edits_place_with(c->open.data, c->open.length, c->planned,
                                                   c->planned_count, post->start + post->length);
        post->start = litryn_edits_place_with(c->open.data, c->open.length, c->planned,
                                              c->planned_count, post->start);
        post->length = end - post->start;
    }
}

static void rounds_destroy(rounds *c)
{
    litryn_vector_destroy(&c->bytes);
    litryn_vector_destroy(&c->edits);
    litryn_vector_destroy(&c->open);
}

litryn_authored_edit_post_selection
litryn_live_selection_kept(litryn_live_session *s, litryn_authored_edit_post_selection post)
{
    post.backward = post.length && s->before.backward;
    s->post = post;
    return post;
}

litryn_result litryn_live_change_apply(litryn_live_session *s,
                                       const litryn_live_paragraph_fields *fields,
                                       const litryn_source_edit *planned, size_t count, bool opened,
                                       bool *admitted, litryn_live_update *out,
                                       litryn_authored_edit_post_selection *post)
{
    rounds change = {.made = planned, .count = count};
    *admitted = false;
    litryn_result r = opened ? LITRYN_OK : rounds_make(s, planned, count, &change);
    r = r == LITRYN_OK ? litryn_live_planned_admits(s, fields, change.made, change.count, admitted)
                       : r;
    r = r == LITRYN_OK && *admitted ? litryn_live_apply(s, s->state.epoch, s->state.revision,
                                                        change.made, change.count, out)
                                    : r;
    if (r == LITRYN_OK && *admitted && out->committed)
    {
        if (!opened)
        {
            rounds_post(&change, post);
        }
        post->revision = s->state.revision;
        *post = litryn_live_selection_kept(s, *post);
    }
    if (!opened)
    {
        rounds_destroy(&change);
    }
    return r;
}

litryn_result litryn_live_rounds_apply(litryn_live_session *s, litryn_live_edit_target id,
                                       const native_selection *proved, const void *text,
                                       size_t length, const litryn_source_edit *planned,
                                       size_t count, litryn_authored_edit_post_selection *post,
                                       litryn_live_update *out)
{
    rounds change;
    litryn_result r = rounds_make(s, planned, count, &change);
    if (r == LITRYN_OK)
    {
        rounds_post(&change, post);
        r = litryn_live_typed_apply(s, id, proved, text, length, change.made, change.count, false,
                                    post, out);
    }
    rounds_destroy(&change);
    return r;
}

litryn_result litryn_live_group_copied(const litryn_authored_text_edit_plan *plan, bool *out)
{
    *out = false;
    for (size_t i = 0; !*out && i < litryn_authored_text_edit_plan_edit_count(plan); ++i)
    {
        litryn_source_edit edit;
        TRY(litryn_authored_text_edit_plan_edit(plan, i, &edit));
        *out = litryn_prose_group_half(edit.insert, edit.insert_length);
    }
    return LITRYN_OK;
}
