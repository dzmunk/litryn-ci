#include "live_session_internal.h"
#include <string.h>

/* The formats of text typed at a caret (EDITING "Formats at a caret"): those of the place it goes
 * in, or of what a deletion just took away there; those chosen at it are changed of the typed text
 * (live_session_typed_formats.h). Nothing is written until text is typed. */

void litryn_live_typing_formats(litryn_live_session *s, bool kept,
                                const litryn_live_typing_format *formats, size_t count,
                                bool compact)
{
    if (s)
    {
        s->keep_style = kept;
        s->typing = formats;
        s->typing_count = count;
        s->typing_compact = compact;
    }
}

void litryn_live_kept_spelling(const litryn_live_session *s, size_t *open, size_t *close)
{
    *open = s ? s->kept_written[0] : 0;
    *close = s ? s->kept_written[1] : 0;
}

/* A deletion `edit` of all of the text `selection` with the formatting around it, nothing else
 * (EDITING "Inside fixed formatting"): its headers [edit start, selection) and closers (selection,
 * edit end), kept for typing at its caret; a link goes with its target and is not kept, nor a space
 * that went along with a deleted selection. Called before the deletion is applied, while its bytes
 * stand. */
litryn_result litryn_live_kept_record(litryn_live_session *s,
                                      litryn_authored_edit_selection selection,
                                      const litryn_source_edit *edit)
{
    s->kept_revision = 0;
    size_t start = edit->start;
    size_t end = start + edit->delete_length;
    if (s->along.end)
    {
        selection.start = s->along.start;
        selection.length = s->along.end - s->along.start;
        start = start > s->along.own[0] ? start : s->along.own[0];
        end = end < s->along.own[1] ? end : s->along.own[1];
    }
    const size_t text_end = selection.start + selection.length;
    if (edit->insert_length || !selection.length || start >= selection.start || text_end >= end ||
        selection.start - start < 2)
    {
        return LITRYN_OK;
    }
    if (!s->kept_style.element_size)
    {
        litryn_result r = litryn_vector_init(&s->kept_style, s->allocator, 1, 1);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    const size_t open = selection.start - start, close = end - text_end;
    litryn_vector_clear(&s->kept_style);
    litryn_result r = litryn_vector_reserve(&s->kept_style, open + close);
    if (r != LITRYN_OK)
    {
        return r;
    }
    unsigned char *bytes = s->kept_style.data;
    r = litryn_source_copy(s->source, s->state.revision, start, open, bytes);
    r = r == LITRYN_OK
            ? litryn_source_copy(s->source, s->state.revision, text_end, close, bytes + open)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* Headers each end at their `{` and closers are `}` alone; a \link's does not carry over. */
    bool kept = bytes[open - 1] == '{';
    for (size_t i = 0; kept && i < close; ++i)
    {
        kept = bytes[open + i] == '}';
    }
    static const char link[] = "\\link";
    for (size_t i = 0; kept && i + sizeof(link) - 1 <= open; ++i)
    {
        kept = memcmp(bytes + i, link, sizeof(link) - 1) != 0;
    }
    if (kept)
    {
        s->kept_style.length = open + close;
        s->kept_open = open;
        s->kept_at = edit->start;
        s->kept_revision = UINT64_MAX; /* Set to the deletion's revision once it commits. */
    }
    return LITRYN_OK;
}

/* The style a deletion took away still applies at the caret `at` of `revision`. */
static bool kept_applies(const litryn_live_session *s, bool keep, litryn_u64 revision, size_t at)
{
    return keep && s->kept_revision && s->kept_revision == revision && at == s->kept_at;
}

bool litryn_live_kept_applies(const litryn_live_session *s, const native_selection *caret)
{
    return kept_applies(s, s->keep_style, s->state.revision, caret->source.start);
}

litryn_result litryn_live_caret_content(const litryn_live_session *s, const native_selection *caret,
                                        litryn_authored_handle *out)
{
    const litryn_forward_targets *const targets = &caret->owner->edits;
    const litryn_forward_target at = litryn_forward_target_at(targets, NULL, caret->target);
    *out = at.scope;
    return at.scoped ? LITRYN_OK
                     : litryn_visual_authority_content(targets, &caret->view, document_authored(s),
                                                       at.authority, out);
}

litryn_result litryn_live_caret_context(const native_selection *caret, size_t *out)
{
    const litryn_evaluated_snapshot *v = &caret->view;
    const litryn_forward_targets *targets = &caret->owner->edits;
    if (caret->target >= litryn_forward_target_count(targets))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_forward_target held = litryn_forward_target_at(targets, NULL, caret->target);
    const litryn_forward_target *t = &held;
    if (t->logical_length && caret->logical >= t->logical_start)
    {
        const size_t last = t->logical_start + t->logical_length - 1;
        const size_t logical = caret->logical > last ? last : caret->logical;
        litryn_text_cursor at = {0};
        litryn_text_cursor mapped = {0};
        size_t probes = 0;
        const size_t i = litryn_text_item_search(&v->records, &at, LITRYN_TEXT_ITEM_ENDS_PAST,
                                                 logical, SIZE_MAX, &probes);
        if (i < v->item_count)
        {
            const litryn_text_item item = litryn_evaluated_item_at(v, &at, i);
            for (size_t j = item.first_mapping; j < item.first_mapping + item.mapping_count; ++j)
            {
                const litryn_text_mapping m = litryn_text_mapping_at(&v->records, &mapped, j);
                if (m.logical_start <= logical && logical < m.logical_start + m.logical_length)
                {
                    *out = m.context;
                    return *out < v->context_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
    }
    if (t->paragraph >= v->paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = litryn_text_paragraph_get(&v->records, t->paragraph).context;
    return *out < v->context_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

bool litryn_live_mark_shown(const litryn_typography_values *values,
                            litryn_authored_wrapper_kind kind)
{
    switch (kind)
    {
        case LITRYN_AUTHORED_WRAPPER_STRONG:
            return values->weight >= LITRYN_TYPOGRAPHY_BOLD;
        case LITRYN_AUTHORED_WRAPPER_EMPHASIS:
            return values->style == LITRYN_TYPOGRAPHY_ITALIC;
        case LITRYN_AUTHORED_WRAPPER_STRIKE:
            return (values->decoration & LITRYN_TYPOGRAPHY_STRIKE) != 0;
        case LITRYN_AUTHORED_WRAPPER_UNDERLINE:
            return (values->decoration & LITRYN_TYPOGRAPHY_UNDERLINE) != 0;
        case LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT:
            return values->position == LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT;
        case LITRYN_AUTHORED_WRAPPER_SUBSCRIPT:
            return values->position == LITRYN_TYPOGRAPHY_POSITION_SUBSCRIPT;
    }
    return false;
}

litryn_result litryn_live_kept_write(litryn_live_session *s, bool keep, litryn_u64 revision,
                                     litryn_source_edit *edit,
                                     litryn_authored_edit_post_selection *post,
                                     unsigned char **buffer, size_t *buffer_size)
{
    *buffer = NULL;
    *buffer_size = 0;
    if (!edit->insert_length || edit->delete_length ||
        !kept_applies(s, keep, revision, edit->start))
    {
        return LITRYN_OK;
    }
    const size_t open = s->kept_open, close = s->kept_style.length - open;
    if (edit->insert_length > SIZE_MAX - s->kept_style.length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t size = s->kept_style.length + edit->insert_length;
    litryn_result r = litryn_allocate(s->allocator, size, 1, (void **)buffer);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const unsigned char *style = s->kept_style.data;
    unsigned char *bytes = *buffer;
    memcpy(bytes, style, open);
    memcpy(bytes + open, edit->insert, edit->insert_length);
    memcpy(bytes + open + edit->insert_length, style + open, close);
    *buffer_size = size;
    s->kept_written[0] = open;
    s->kept_written[1] = close;
    post->start = edit->start + open + edit->insert_length;
    post->length = 0;
    post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    edit->insert = bytes;
    edit->insert_length = size;
    return LITRYN_OK;
}
