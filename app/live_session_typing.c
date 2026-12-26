#include "edit_general.h"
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

/* Keeps the headers and closers of `rounds`, the innermost first, unless a \\link's is among them:
 * it goes with its target. */
static litryn_result rounds_keep(litryn_live_session *s, const litryn_general_edit_round *rounds,
                                 size_t count)
{
    static const char link[] = "\\link";
    size_t open = 0;
    size_t close = 0;
    for (size_t k = 0; k < count; ++k)
    {
        open += rounds[k].open_end - rounds[k].start;
        close += rounds[k].end - rounds[k].close_start;
    }
    if (!s->kept_style.element_size)
    {
        const litryn_result r = litryn_vector_init(&s->kept_style, s->allocator, 1, 1);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    litryn_vector_clear(&s->kept_style);
    litryn_result r = litryn_vector_reserve(&s->kept_style, open + close);
    unsigned char *const bytes = s->kept_style.data;
    size_t before = open;
    size_t after = open;
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        const size_t header = rounds[k].open_end - rounds[k].start;
        const size_t closer = rounds[k].end - rounds[k].close_start;
        before -= header;
        r = litryn_source_copy(s->source, s->state.revision, rounds[k].start, header,
                               bytes + before);
        r = r == LITRYN_OK ? litryn_source_copy(s->source, s->state.revision, rounds[k].close_start,
                                                closer, bytes + after)
                           : r;
        after += closer;
        if (r == LITRYN_OK && header >= sizeof(link) - 1 &&
            !memcmp(bytes + before, link, sizeof(link) - 1))
        {
            return LITRYN_OK;
        }
    }
    if (r == LITRYN_OK)
    {
        s->kept_style.length = open + close;
        s->kept_open = open;
        s->kept_revision = UINT64_MAX; /* Until the deletion is made, litryn_live_kept_made. */
    }
    return r;
}

litryn_result litryn_live_kept_record(litryn_live_session *s,
                                      litryn_authored_edit_selection selection,
                                      const litryn_source_edit *edit)
{
    s->kept_revision = 0;
    if (s->along.end)
    {
        selection.start = s->along.start;
        selection.length = s->along.end - s->along.start;
    }
    const size_t end = edit->start + edit->delete_length;
    const size_t text_end = selection.start + selection.length;
    if (edit->insert_length || !selection.length || selection.start < edit->start || text_end > end)
    {
        return LITRYN_OK;
    }
    litryn_vector rounds;
    litryn_result r = litryn_vector_init(&rounds, s->allocator, sizeof(litryn_general_edit_round),
                                         _Alignof(litryn_general_edit_round));
    r = r == LITRYN_OK ? litryn_general_edit_left_blank(s->source, s->state.revision, s->syntax,
                                                        edit->start, end, selection.start, &rounds)
                       : r;
    /* Those that go whole, round all of the text. */
    const litryn_general_edit_round *const round = rounds.data;
    size_t count = 0;
    while (r == LITRYN_OK && count < rounds.length && round[count].start >= edit->start &&
           round[count].end <= end && round[count].close_start >= text_end)
    {
        ++count;
    }
    if (count)
    {
        s->kept_at = edit->start;
        r = rounds_keep(s, round, count);
    }
    litryn_vector_destroy(&rounds);
    return r;
}

void litryn_live_kept_made(litryn_live_session *s, bool made)
{
    if (s->kept_revision == UINT64_MAX)
    {
        s->kept_revision = made ? s->state.revision : 0;
    }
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
