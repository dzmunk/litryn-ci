#include "edit_general.h"
#include "live_session_internal.h"
#include <string.h>

/* The formats of text typed at a caret (EDITING "Formats at a caret"): those of the place it goes
 * in, with what an edit left there round it; those chosen at it are changed of the typed text
 * (live_session_typed_formats.h). Nothing is written until text is typed. */

void litryn_live_typing_formats(litryn_live_session *s, litryn_u64 kept,
                                const litryn_live_typing_format *formats, size_t count,
                                bool compact)
{
    if (s)
    {
        s->keep = kept;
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

/* A command's header and its closer as they are kept: in braces where it has a literal group, whose
 * text what is typed is not spelled for. */
static size_t header_kept(const litryn_general_edit_round *round)
{
    return round->open_end - round->start - round->group + (round->group != 0);
}

static size_t closer_kept(const litryn_general_edit_round *round)
{
    return round->group ? 1 : round->end - round->close_start;
}

/* The headers and closers of `rounds`, the innermost first, round those of `inner`, NULL for none;
 * but for a link's, which goes with its target. */
static litryn_result rounds_keep(litryn_live_session *s, const litryn_general_edit_round *rounds,
                                 size_t count, const litryn_live_kept *inner)
{
    litryn_live_kept *const out = &s->keeping;
    /* These headers and closers are disjoint parts of the source. What was kept at an
     * earlier revision is separate, and the two lengths must fit together. */
    size_t open = 0;
    size_t close = 0;
    for (size_t k = 0; k < count; ++k)
    {
        open += rounds[k].link ? 0 : header_kept(&rounds[k]);
        close += rounds[k].link ? 0 : closer_kept(&rounds[k]);
    }
    if (inner)
    {
        if (inner->style.length > SIZE_MAX - (open + close))
        {
            return LITRYN_ERROR_LIMIT;
        }
        open += inner->open;
        close += inner->style.length - inner->open;
    }
    if (!open)
    {
        return LITRYN_OK;
    }
    litryn_result r =
        out->style.element_size ? LITRYN_OK : litryn_vector_init(&out->style, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_reserve(&out->style, open + close) : r;
    unsigned char *const bytes = out->style.data;
    size_t before = open;
    size_t after = open;
    if (r == LITRYN_OK && inner)
    {
        before -= inner->open;
        after += inner->style.length - inner->open;
        memcpy(bytes + before, inner->style.data, inner->style.length);
    }
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        const litryn_general_edit_round *const round = &rounds[k];
        if (round->link)
        {
            continue;
        }
        const size_t header = header_kept(round);
        const size_t closer = closer_kept(round);
        const bool group = round->group != 0;
        before -= header;
        r = litryn_source_copy(s->source, s->state.revision, round->start, header - group,
                               bytes + before);
        r = r == LITRYN_OK && !group ? litryn_source_copy(s->source, s->state.revision,
                                                          round->close_start, closer, bytes + after)
                                     : r;
        if (group)
        {
            bytes[before + header - 1] = '{';
            bytes[after] = '}';
        }
        after += closer;
    }
    if (r == LITRYN_OK)
    {
        out->style.length = open + close;
        out->open = open; /* Until the edit is made, litryn_live_kept_made. */
    }
    return r;
}

litryn_result litryn_live_kept_deleted(litryn_live_session *s,
                                       litryn_authored_edit_selection selection,
                                       const litryn_source_edit *edit)
{
    if (s->along.end)
    {
        selection.start = s->along.start;
        selection.length = s->along.end - s->along.start;
    }
    const size_t end = edit->start + edit->delete_length;
    const size_t text_end = selection.start + selection.length;
    if (!selection.length || selection.start < edit->start || text_end > end)
    {
        return LITRYN_OK;
    }
    litryn_vector rounds;
    litryn_result r = litryn_vector_init(&rounds, s->allocator, sizeof(litryn_general_edit_round),
                                         _Alignof(litryn_general_edit_round));
    r = r == LITRYN_OK
            ? litryn_general_edit_left_blank(s->source, s->state.revision, s->syntax, edit->start,
                                             end, selection.start, 0, &rounds)
            : r;
    /* Those that go whole, round all of the text. */
    const litryn_general_edit_round *const round = rounds.data;
    size_t count = 0;
    while (r == LITRYN_OK && count < rounds.length && round[count].start >= edit->start &&
           round[count].end <= end && round[count].close_start >= text_end)
    {
        ++count;
    }
    r = r == LITRYN_OK ? rounds_keep(s, round, count, NULL) : r;
    litryn_vector_destroy(&rounds);
    return r;
}

litryn_result litryn_live_kept_past(litryn_live_session *s, size_t at, bool within)
{
    litryn_vector rounds;
    litryn_result r = litryn_vector_init(&rounds, s->allocator, sizeof(litryn_general_edit_round),
                                         _Alignof(litryn_general_edit_round));
    r = r == LITRYN_OK ? litryn_general_edit_formats_round(s->source, s->state.revision, s->syntax,
                                                           at, &rounds)
                       : r;
    r = r == LITRYN_OK ? rounds_keep(s, rounds.data, rounds.length, within ? &s->kept : NULL) : r;
    litryn_vector_destroy(&rounds);
    return r;
}

void litryn_live_kept_made(litryn_live_session *s, bool made)
{
    if (made && s->keeping.open)
    {
        const litryn_live_kept last = s->kept;
        s->kept = s->keeping;
        s->kept.revision = s->state.revision;
        s->keeping = last;
    }
    s->keeping.open = 0;
}

bool litryn_live_formats_kept(const litryn_live_session *s)
{
    return s && s->kept.open && s->kept.revision == s->state.revision;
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
