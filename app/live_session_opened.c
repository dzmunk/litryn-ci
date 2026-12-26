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

litryn_result litryn_live_opened_edits(litryn_live_session *s, const litryn_live_opened *o,
                                       const litryn_source_edit *planned, size_t count,
                                       litryn_vector *edits, litryn_vector *bytes)
{
    bool same = false;
    TRY(o->edits.length
            ? litryn_edits_same(s->source, litryn_source_revision(s->source), planned, count, &same)
            : LITRYN_OK);
    return same
               ? LITRYN_OK
               : litryn_edits_compose(o->edits.data, o->edits.length, planned, count, edits, bytes);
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
                                       post, out);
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
    r = r == LITRYN_OK ? litryn_live_typed_apply(s, id, proved, text, length, &whole, 1, post, out)
                       : r;
    litryn_vector_destroy(&bytes);
    return r;
}

litryn_result litryn_live_rounds_make(litryn_live_session *s, const litryn_source_edit *planned,
                                      size_t count, litryn_live_rounds *out)
{
    *out = (litryn_live_rounds){
        .made = planned, .count = count, .planned = planned, .planned_count = count};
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

void litryn_live_rounds_post(const litryn_live_rounds *c, litryn_authored_edit_post_selection *post)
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

void litryn_live_rounds_destroy(litryn_live_rounds *c)
{
    litryn_vector_destroy(&c->bytes);
    litryn_vector_destroy(&c->edits);
    litryn_vector_destroy(&c->open);
}

litryn_result litryn_live_rounds_apply(litryn_live_session *s, litryn_live_edit_target id,
                                       const native_selection *proved, const void *text,
                                       size_t length, const litryn_source_edit *planned,
                                       size_t count, litryn_authored_edit_post_selection *post,
                                       litryn_live_update *out)
{
    litryn_live_rounds change;
    litryn_result r = litryn_live_rounds_make(s, planned, count, &change);
    if (r == LITRYN_OK)
    {
        litryn_live_rounds_post(&change, post);
        r = litryn_live_typed_apply(s, id, proved, text, length, change.made, change.count, post,
                                    out);
    }
    litryn_live_rounds_destroy(&change);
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
