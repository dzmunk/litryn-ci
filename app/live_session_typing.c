#include "authored_wrapper.h"
#include "edit_general.h"
#include "live_session_internal.h"
#include <string.h>

/* The formats of text typed at a caret (EDITING "Formats at a caret"): those of the place it goes
 * in, or of what a deletion just took away there, with those the person toggled at it. Nothing is
 * written until text is typed. */

void litryn_live_typing_style(litryn_live_session *s, bool kept, unsigned toggled)
{
    if (s)
    {
        s->keep_style = kept;
        s->toggled = toggled;
    }
}

void litryn_live_kept_spelling(const litryn_live_session *s, size_t *open, size_t *close)
{
    *open = s ? s->kept_written[0] : 0;
    *close = s ? s->kept_written[1] : 0;
}

/* A deletion `edit` of all of the text `selection` with the formatting around it, nothing else
 * (EDITING "Inside fixed formatting"): its headers [edit start, selection) and closers (selection,
 * edit end), kept for typing at its caret; a link goes with its target and is not kept. Called
 * before the deletion is applied, while its bytes stand. */
litryn_result litryn_live_kept_record(litryn_live_session *s,
                                      litryn_authored_edit_selection selection,
                                      const litryn_source_edit *edit)
{
    s->kept_revision = 0;
    const size_t end = edit->start + edit->delete_length;
    const size_t text_end = selection.start + selection.length;
    if (edit->insert_length || !selection.length || edit->start >= selection.start ||
        text_end >= end || selection.start - edit->start < 2)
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
    const size_t open = selection.start - edit->start, close = end - text_end;
    litryn_vector_clear(&s->kept_style);
    litryn_result r = litryn_vector_reserve(&s->kept_style, open + close);
    if (r != LITRYN_OK)
    {
        return r;
    }
    unsigned char *bytes = s->kept_style.data;
    r = litryn_source_copy(s->source, s->state.revision, edit->start, open, bytes);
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

/* The evaluated context text typed at the caret `p` has: its Text's, else its paragraph's. */
static litryn_result caret_context(const native_selection *p, size_t *out)
{
    const litryn_evaluated_snapshot *v = &p->view;
    const litryn_forward_targets *targets = &p->owner->edits;
    if (p->target >= litryn_forward_target_count(targets))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_forward_target held = litryn_forward_target_at(targets, NULL, p->target);
    const litryn_forward_target *t = &held;
    if (t->logical_length && p->logical >= t->logical_start)
    {
        const size_t last = t->logical_start + t->logical_length - 1;
        const size_t logical = p->logical > last ? last : p->logical;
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

/* Whether text in `values` shows the mark of `kind`. */
static bool shows(const litryn_typography_values *values, litryn_authored_wrapper_kind kind)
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

/* Whether the mark of `kind` at `context` stays once its wrappers no longer hold the text: a
 * style's, a property's or the document's sets it too. */
static bool set_outside(const litryn_evaluated_snapshot *v, size_t context,
                        litryn_authored_wrapper_kind kind)
{
    static const struct
    {
        litryn_typography_property field;
        litryn_typography_contribution wrapper;
    } own[] = {
        [LITRYN_AUTHORED_WRAPPER_STRONG] = {LITRYN_TYPOGRAPHY_FONT_WEIGHT,
                                            LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION},
        [LITRYN_AUTHORED_WRAPPER_EMPHASIS] = {LITRYN_TYPOGRAPHY_FONT_STYLE,
                                              LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION},
        [LITRYN_AUTHORED_WRAPPER_STRIKE] = {LITRYN_TYPOGRAPHY_TEXT_DECORATION,
                                            LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION},
        [LITRYN_AUTHORED_WRAPPER_UNDERLINE] = {LITRYN_TYPOGRAPHY_UNDERLINE_LINE,
                                               LITRYN_TYPOGRAPHY_UNDERLINE_CONTRIBUTION},
    };

    if (kind == LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT || kind == LITRYN_AUTHORED_WRAPPER_SUBSCRIPT)
    {
        return false;
    }
    bool wrapped = false; /* A wrapper of the kind was passed. */
    bool other = false;   /* Something else sets the mark, inside it or with none. */
    bool above = false;   /* The mark of the context round the outermost wrapper passed. */
    for (size_t at = context, visits = 0; at < v->context_count && visits <= v->context_count;
         at = litryn_typography_parent(litryn_evaluated_context(v, at), at), ++visits)
    {
        const litryn_typography_context *c = litryn_evaluated_context(v, at);
        const bool on = shows(c->values, kind);
        above = on;
        if (!on || c->properties[own[kind].field].route != LITRYN_TYPOGRAPHY_LOCAL)
        {
            continue;
        }
        if (c->properties[own[kind].field].contribution == own[kind].wrapper)
        {
            wrapped = true;
            const litryn_typography_context *up =
                litryn_evaluated_context(v, litryn_typography_parent(c, at));
            above = up && shows(up->values, kind);
            if (!above)
            {
                break;
            }
        }
        else
        {
            other = true;
        }
    }
    return !wrapped || other || above;
}

/* Whether the kept style's headers hold the wrapper `opening`, taken out with its closer when
 * `take`. */
static bool kept_holds(litryn_live_session *s, const litryn_authored_wrapper_facts *opening,
                       bool take)
{
    bool found = false;
    unsigned char *bytes = s->kept_style.data;
    for (size_t at = 0; at < s->kept_open;)
    {
        size_t end = at;
        while (end < s->kept_open && bytes[end] != '{')
        {
            ++end;
        }
        end += end < s->kept_open;
        const bool holds = end - at == opening->opening_length &&
                           !memcmp(bytes + at, opening->opening, opening->opening_length);
        found = found || holds;
        if (!holds || !take || s->kept_style.length == s->kept_open)
        {
            at = end;
            continue;
        }
        memmove(bytes + at, bytes + end, s->kept_style.length - end);
        s->kept_open -= end - at;
        s->kept_style.length -= end - at + 1;
    }
    return found;
}

litryn_result litryn_live_typing_marks(litryn_live_session *s, const native_selection *p, bool keep,
                                       unsigned *marks)
{
    size_t context = 0;
    litryn_result r = caret_context(p, &context);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const bool kept = kept_applies(s, keep, s->state.revision, p->source.start);
    *marks = 0;
    for (unsigned k = 0; k <= LITRYN_AUTHORED_WRAPPER_UNDERLINE; ++k)
    {
        litryn_authored_wrapper_facts facts;
        const litryn_authored_wrapper_kind kind = (litryn_authored_wrapper_kind)k;
        const bool on = shows(litryn_evaluated_context(&p->view, context)->values, kind) ||
                        (kept && litryn_authored_wrapper_description(kind, &facts) &&
                         kept_holds(s, &facts, false));
        *marks |= on ? 1u << k : 0;
    }
    return LITRYN_OK;
}

/* The style around text typed at the caret `p` with `toggled`: what a deletion kept there loses the
 * wrappers toggled off, and `formats` is left to write, its wrappers to leave those of the place
 * itself. */
static litryn_result toggled_formats(litryn_live_session *s, const native_selection *p, bool kept,
                                     unsigned toggled, litryn_general_edit_formats *formats)
{
    const unsigned super = 1u << LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT;
    const unsigned sub = 1u << LITRYN_AUTHORED_WRAPPER_SUBSCRIPT;
    unsigned marks = 0;
    size_t context = 0;
    litryn_result r = litryn_live_typing_marks(s, p, kept, &marks);
    r = r == LITRYN_OK ? caret_context(p, &context) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* A script takes the other one's place. */
    toggled |= (toggled & super & ~marks) && (marks & sub) ? sub : 0;
    toggled |= (toggled & sub & ~marks) && (marks & super) ? super : 0;
    *formats = (litryn_general_edit_formats){0};
    for (unsigned k = 0; k <= LITRYN_AUTHORED_WRAPPER_UNDERLINE; ++k)
    {
        const unsigned bit = 1u << k;
        const litryn_authored_wrapper_kind kind = (litryn_authored_wrapper_kind)k;
        litryn_authored_wrapper_facts facts;
        if (!(toggled & bit))
        {
            continue;
        }
        if (!(marks & bit))
        {
            formats->enter |= bit;
            continue;
        }
        if (kept && litryn_authored_wrapper_description(kind, &facts))
        {
            (void)kept_holds(s, &facts, true);
        }
        if (shows(litryn_evaluated_context(&p->view, context)->values, kind))
        {
            /* Beside a style kept from a deletion, nothing around the caret is left. */
            *(kept || set_outside(&p->view, context, kind) ? &formats->clear : &formats->leave) |=
                bit;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_live_typing_edit(litryn_live_session *s, litryn_live_edit_target id,
                                      const native_selection *p, bool keep, unsigned toggled,
                                      const void *text, size_t length, litryn_live_update *out,
                                      bool *taken)
{
    *taken = false;
    const litryn_forward_targets *targets = &p->owner->edits;
    if (!toggled || p->target >= litryn_forward_target_count(targets))
    {
        return LITRYN_OK;
    }
    const bool kept = kept_applies(s, keep, id.revision, p->source.start);
    litryn_general_edit_formats formats;
    litryn_result r = toggled_formats(s, p, kept, toggled, &formats);
    const bool in_text =
        litryn_forward_target_at(targets, NULL, p->target).kind == LITRYN_FORWARD_TARGET_TEXT;
    if (r == LITRYN_OK && in_text && !kept && (formats.leave | formats.enter | formats.clear))
    {
        litryn_general_edit *g = NULL;
        bool clean = false;
        r = litryn_general_edit_format_plan(s->allocator, s->source, s->state.revision, s->syntax,
                                            p->source.start, text, length, &formats, &g);
        r = r == LITRYN_OK && g ? litryn_general_edit_verify(g, &clean) : r;
        if (r == LITRYN_OK && clean)
        {
            *taken = true;
            litryn_general_edit_typed(g, &s->kept_written[0], &s->kept_written[1]);
            r = litryn_live_apply(s, id.epoch, id.revision, litryn_general_edit_edits(g),
                                  litryn_general_edit_count(g), out);
            s->kept_written[0] = s->kept_written[1] = 0;
            if (r == LITRYN_OK && out->committed)
            {
                s->post = litryn_general_edit_post(g);
            }
        }
        litryn_general_edit_destroy(g);
        if (r != LITRYN_OK || *taken)
        {
            return r;
        }
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* Written round the text where the ordinary plan puts it, a wrapper that cannot be left
     * cleared inside it: added to what is kept, or that started anew. */
    formats.clear |= formats.leave;
    formats.leave = 0;
    if (!s->kept_style.element_size)
    {
        r = litryn_vector_init(&s->kept_style, s->allocator, 1, 1);
    }
    if (!kept)
    {
        litryn_vector_clear(&s->kept_style);
        s->kept_open = 0;
    }
    const size_t closing = s->kept_style.length - s->kept_open;
    litryn_vector opening = {0};
    size_t closers = 0;
    r = r == LITRYN_OK ? litryn_vector_init(&opening, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_general_edit_format_open(&formats, &opening, &closers) : r;
    r = r == LITRYN_OK ? litryn_vector_reserve(&s->kept_style,
                                               s->kept_open + opening.length + closing + closers)
                       : r;
    if (r == LITRYN_OK)
    {
        /* Closers are `}` alone. */
        unsigned char *bytes = s->kept_style.data;
        if (opening.length)
        {
            memcpy(bytes + s->kept_open, opening.data, opening.length);
        }
        s->kept_open += opening.length;
        memset(bytes + s->kept_open, '}', closing + closers);
        s->kept_style.length = s->kept_open + closing + closers;
        s->typing_opens = true;
    }
    s->kept_revision = 0; /* Its bytes are this edit's alone. */
    litryn_vector_destroy(&opening);
    return r;
}

litryn_result litryn_live_kept_write(litryn_live_session *s, bool keep, litryn_u64 revision,
                                     litryn_source_edit *edit,
                                     litryn_authored_edit_post_selection *post,
                                     unsigned char **buffer, size_t *buffer_size)
{
    *buffer = NULL;
    *buffer_size = 0;
    const bool opens = s->typing_opens;
    s->typing_opens = false;
    if (!edit->insert_length ||
        (!opens && (edit->delete_length || !kept_applies(s, keep, revision, edit->start))))
    {
        return LITRYN_OK;
    }
    const size_t open = s->kept_open, close = s->kept_style.length - open;
    if (!s->kept_style.length)
    {
        return LITRYN_OK;
    }
    /* The typed text in the insert: past the line endings a new paragraph is parted by, up to the
     * caret after it. */
    const unsigned char *insert = edit->insert;
    size_t from = 0;
    size_t to = edit->insert_length;
    if (opens)
    {
        to = post->start >= edit->start && post->start - edit->start <= to
                 ? post->start - edit->start
                 : to;
        while (from < to && (insert[from] == '\n' || insert[from] == '\r'))
        {
            ++from;
        }
    }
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
    memcpy(bytes, insert, from);
    memcpy(bytes + from, style, open);
    memcpy(bytes + from + open, insert + from, to - from);
    memcpy(bytes + open + to, style + open, close);
    memcpy(bytes + open + to + close, insert + to, edit->insert_length - to);
    *buffer_size = size;
    s->kept_written[0] = from + open;
    s->kept_written[1] = close + (edit->insert_length - to);
    post->start = edit->start + open + to;
    post->length = 0;
    post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    edit->insert = bytes;
    edit->insert_length = size;
    return LITRYN_OK;
}
