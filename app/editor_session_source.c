#include "editor_session_internal.h"

#define LITRYN_EDITOR_PROJECTION_BYTES SIZE_MAX

/* What making a projection did, in bytes: those scanned (made), those copied from the last one, and
 * those its patch compared. */
static void projection_counted(litryn_editor_session *s, const litryn_editor_snapshot *p)
{
    if (!s->work)
    {
        return;
    }
    const litryn_source_projection_info info = litryn_source_projection_get(p->projection);
    const litryn_stage_count c = {.made = info.visited_bytes,
                                  .copied = info.copied_bytes,
                                  .compared = p->patch.visited_bytes};
    litryn_stage_count_add(&s->work->stage[LITRYN_STAGE_PROJECTION], &c);
}

/* The projection of p's bytes, the edits' outcome, and its patch from the session's: derived
 * from the session's (litryn_source_projection_derive) but under the whole control, and compared
 * with the whole under verify. */
static litryn_result projection_follow(litryn_editor_session *s, const litryn_source_edit *edits,
                                       size_t count, litryn_u64 revision, litryn_editor_snapshot *p)
{
    const litryn_live_derivation derivation = litryn_live_derivation_of(s->live);
    if (count && derivation != LITRYN_LIVE_WHOLE)
    {
        const size_t from = edits[0].start;
        const size_t to = edits[count - 1].start + edits[count - 1].delete_length;
        litryn_result r = litryn_source_projection_derive(
            s->allocator, s->projection, s->text->bytes, p->text->bytes, p->text->length, from, to,
            to + p->text->length - s->text->length, revision, LITRYN_EDITOR_PROJECTION_BYTES,
            LITRYN_PROJECTION_SNAPSHOT, &p->projection, &p->patch);
        if (r == LITRYN_OK)
        {
            projection_counted(s, p);
        }
        if (r != LITRYN_OK || derivation != LITRYN_LIVE_VERIFIED)
        {
            return r;
        }
        litryn_source_projection *whole = NULL;
        litryn_source_projection_patch patch;
        r = litryn_source_projection_create(s->allocator, p->text->bytes, p->text->length, revision,
                                            LITRYN_EDITOR_PROJECTION_BYTES, LITRYN_PROJECTION_COPY,
                                            &whole);
        r = r == LITRYN_OK ? litryn_source_projection_difference(s->projection, s->text->bytes,
                                                                 whole, p->text->bytes, &patch)
                           : r;
        if (r == LITRYN_OK &&
            (!litryn_source_projection_equal(whole, p->projection) || patch.from != p->patch.from ||
             patch.to != p->patch.to || patch.inserted != p->patch.inserted))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_source_projection_destroy(whole);
        return r;
    }
    litryn_result r = litryn_source_projection_create(s->allocator, p->text->bytes, p->text->length,
                                                      revision, LITRYN_EDITOR_PROJECTION_BYTES,
                                                      LITRYN_PROJECTION_SNAPSHOT, &p->projection);
    r = r == LITRYN_OK
            ? litryn_source_projection_difference(s->projection, s->text->bytes, p->projection,
                                                  p->text->bytes, &p->patch)
            : r;
    if (r == LITRYN_OK)
    {
        projection_counted(s, p);
    }
    return r;
}

litryn_result litryn_editor_snapshot_prepare(litryn_editor_session *s, const litryn_source *source,
                                             const litryn_source_edit *edits, size_t count,
                                             litryn_editor_snapshot *p)
{
    size_t length = litryn_source_length(source);
    for (size_t i = 0; i < count; ++i)
    {
        length = length - edits[i].delete_length + edits[i].insert_length;
    }
    if (!litryn_source_projection_fits(length))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result r =
        litryn_source_text_make(s->allocator, length, litryn_source_revision(source) + 1, &p->text);
    size_t old_at = 0;
    size_t new_at = 0;
    for (size_t i = 0; r == LITRYN_OK && i <= count; ++i)
    {
        const size_t end = i == count ? litryn_source_length(source) : edits[i].start;
        r = litryn_source_copy(source, litryn_source_revision(source), old_at, end - old_at,
                               p->text->bytes + new_at);
        new_at += end - old_at;
        if (i != count)
        {
            if (edits[i].insert_length)
            {
                memcpy(p->text->bytes + new_at, edits[i].insert, edits[i].insert_length);
            }
            new_at += edits[i].insert_length;
            old_at = end + edits[i].delete_length;
        }
    }
    if (r == LITRYN_OK)
    {
        r = projection_follow(s, edits, count, litryn_source_revision(source) + 1, p);
    }
    return r;
}

litryn_result litryn_editor_snapshot_open(litryn_editor_session *s, const void *bytes,
                                          size_t length)
{
    litryn_source_text *text = NULL;
    litryn_result r = litryn_source_text_make(s->allocator, length, 1, &text);
    if (r == LITRYN_OK)
    {
        if (length)
        {
            memcpy(text->bytes, bytes, length);
        }
        s->text = text;
        r = litryn_source_projection_create(s->allocator, text->bytes, length, 1,
                                            LITRYN_EDITOR_PROJECTION_BYTES,
                                            LITRYN_PROJECTION_SNAPSHOT, &s->projection);
    }
    return r;
}

void litryn_editor_snapshot_drop(litryn_source_projection *projection,
                                 const litryn_source_text *text)
{
    litryn_source_projection_destroy(projection);
    litryn_source_text_drop(text);
}
