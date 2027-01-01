/* What a command puts into the text at the caret (EDITING "Blocks at the caret"), planned as copied
 * source is (live_session_paste.c) and made in one transaction. */
#include "command_names.h"
#include "document_config.h"
#include "edit_general.h"
#include "held_text.h"
#include "live_session_opened.h"
#include "source_edits.h"
#include "source_form.h"
#include "source_trial.h"
#include <limits.h>
#include <stdio.h>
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

/* The planned edits made, *post what they leave selected; none where they change nothing (a soft
 * hyphen before a hyphen). */
static litryn_result insert_commit(litryn_live_session *s, const litryn_vector *edits,
                                   litryn_live_update *out,
                                   litryn_authored_edit_post_selection *post)
{
    bool same = false;
    TRY(litryn_edits_same(s->source, s->state.revision, edits->data, edits->length, &same));
    TRY(same ? LITRYN_OK
             : litryn_live_apply(s, s->state.epoch, s->state.revision, edits->data, edits->length,
                                 out));
    post->revision = s->state.revision;
    *post = litryn_live_selection_kept(s, *post);
    return LITRYN_OK;
}

/* Source keeps the selected bytes, including any mixture of line endings.
 * Where the selection takes its last line's ending, leave that ending after
 * the listing instead of also giving the listing an empty last line. */
static litryn_result source_code(const litryn_live_session *s, litryn_authored_edit_selection at,
                                 litryn_vector *body, bool *whole, bool *listing)
{
    const litryn_u64 revision = s->state.revision;
    if (at.start > s->state.source_length || at.length > s->state.source_length - at.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_reserve_exact(body, at.length));
    TRY(litryn_source_copy(s->source, revision, at.start, at.length, body->data));
    body->length = at.length;
    const unsigned char *const text = body->data;
    *listing = memchr(text, '\n', at.length) || memchr(text, '\r', at.length);
    if (*listing)
    {
        if (text[body->length - 1] == '\n')
        {
            --body->length;
        }
        if (body->length && text[body->length - 1] == '\r')
        {
            --body->length;
        }
        unsigned char before = '\n';
        unsigned char after = '\n';
        const size_t end = at.start + body->length;
        TRY(at.start ? litryn_source_copy(s->source, revision, at.start - 1, 1, &before)
                     : LITRYN_OK);
        TRY(end < s->state.source_length ? litryn_source_copy(s->source, revision, end, 1, &after)
                                         : LITRYN_OK);
        *whole = (before == '\n' || before == '\r') && (after == '\n' || after == '\r');
    }
    return LITRYN_OK;
}

/* A native selection or the exact bytes selected in the open file. */
static litryn_result selection_at(litryn_live_session *s, litryn_live_format_selection selected,
                                  native_selection *proof, litryn_authored_edit_selection *at)
{
    if (selected.visual)
    {
        TRY(litryn_live_selection_get(s, selected.target, proof));
        *at = proof->source;
    }
    else
    {
        TRY(association(s, selected.target.epoch, selected.target.revision));
        TRY(litryn_live_frontend_prepare(s));
        *at = selected.source;
    }
    return LITRYN_OK;
}

/* The page supplies words, Source supplies bytes. At a bare caret the
 * dialog supplies the text. An answer never overwrites a selection. */
static litryn_result read_code(litryn_live_session *s, litryn_live_format_selection selected,
                               const void *answer, size_t length, litryn_vector *body,
                               bool *listing)
{
    litryn_authored_edit_selection at;
    native_selection proof;
    TRY(selection_at(s, selected, &proof, &at));
    if ((!at.length && !length) || (at.length && length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool whole = false;
    *listing = false;
    if (length)
    {
        if (memchr(answer, '\n', length) || memchr(answer, '\r', length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(body, answer, length));
    }
    else if (!selected.visual)
    {
        TRY(source_code(s, at, body, &whole, listing));
    }
    else
    {
        litryn_vector free = {0};
        litryn_result r = litryn_live_free_within(s, at.start, at.start + at.length, &free);
        const bool kept = free.length != 0;
        litryn_vector_destroy(&free);
        TRY(r);
        if (kept)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_live_selected_code(&proof, body, &whole));
        *listing = body->length && memchr(body->data, '\n', body->length);
    }
    if (*listing && !whole)
    {
        s->refusal = LITRYN_LIVE_EDIT_REFUSAL_CODE_LINES;
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return body->length ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The same literal delimiters as when typing in code. The payload is
 * [*from, *to) in the result. */
static litryn_result spell_code(const litryn_vector *body, bool listing, const char *eol,
                                litryn_vector *out, size_t *from, size_t *to)
{
    const size_t level =
        litryn_literal_level(body->data, body->length, LITRYN_LITERAL_BRACES, listing);
    const char *const command = listing ? "\\verbatim" : "\\verb";
    TRY(litryn_vector_append(out, command, strlen(command)));
    TRY(litryn_general_literal_delimiter(out, '[', level));
    TRY(listing ? litryn_vector_append(out, eol, strlen(eol)) : LITRYN_OK);
    *from = out->length;
    TRY(litryn_vector_append(out, body->data, body->length));
    *to = out->length;
    TRY(listing ? litryn_vector_append(out, eol, strlen(eol)) : LITRYN_OK);
    return litryn_general_literal_delimiter(out, ']', level);
}

/* All the bytes between the delimiters are already there in Source. Put
 * just the delimiters around them, after checking the resulting command
 * inside the scopes at this selection. */
static litryn_result enclose_code(litryn_live_session *s, size_t at, const litryn_vector *spelling,
                                  size_t from, size_t to, litryn_vector *edits,
                                  litryn_authored_edit_post_selection *post,
                                  litryn_live_put_outcome *put)
{
    if (spelling->length > SIZE_MAX - s->state.source_length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t end = at + (to - from);
    const litryn_trial_place place = {
        .from = at, .to = end, .text = true, .before = "", .after = ""};
    litryn_trial_problem problem;
    bool found = false;
    put->read = true;
    bool can_enclose;
    TRY(litryn_general_edit_enclose_code(s->source, s->state.revision, s->syntax, at, end,
                                         &can_enclose));
    if (!can_enclose)
    {
        return LITRYN_OK;
    }
    TRY(litryn_source_trial_first(s, &place, spelling->data, spelling->length, &problem, &found));
    if (found)
    {
        put->problem = problem.code;
        return LITRYN_OK;
    }
    const litryn_source_edit sides[] = {
        {.start = at, .insert = spelling->data, .insert_length = from},
        {.start = end,
         .insert = (const unsigned char *)spelling->data + to,
         .insert_length = spelling->length - to}};
    TRY(litryn_vector_append(edits, sides, 2));
    TRY(litryn_live_planned_admits(s, NULL, sides, 2, &put->fits));
    *post =
        (litryn_authored_edit_post_selection){.source_id = {11103},
                                              .start = at + to,
                                              .start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                              .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                              .kind = LITRYN_AUTHORED_EDIT_POST_TEXT};
    return LITRYN_OK;
}

static litryn_result code_plan(litryn_live_session *s, litryn_live_format_selection selected,
                               const void *answer, size_t length, litryn_vector *edits,
                               litryn_vector *bytes, litryn_authored_edit_post_selection *post,
                               litryn_live_put_outcome *put)
{
    const bool enclose = !selected.visual && selected.source.length;
    litryn_vector body = {0};
    litryn_vector fragment = {0};
    bool listing = false;
    size_t from = 0;
    size_t to = 0;
    litryn_result r = litryn_vector_init(&body, s->allocator, 1, 1);
    r = r == LITRYN_OK ? read_code(s, selected, answer, length, &body, &listing) : r;
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        if (!s->refusal)
        {
            s->refusal = LITRYN_LIVE_EDIT_REFUSAL_CODE_TEXT;
        }
        r = LITRYN_OK;
    }
    else if (r == LITRYN_OK)
    {
        const char *const eol =
            enclose && listing ? litryn_form_line_ending(s->source, s->state.revision) : "\n";
        r = litryn_vector_init(&fragment, s->allocator, 1, 1);
        r = r == LITRYN_OK
                ? spell_code(&body, listing, eol, enclose ? bytes : &fragment, &from, &to)
                : r;
        if (r == LITRYN_OK)
        {
            r = enclose
                    ? enclose_code(s, selected.source.start, bytes, from, to, edits, post, put)
                    : litryn_live_put_plan(s, selected, LITRYN_LIVE_INSERT_LINE, false,
                                           fragment.data, fragment.length, edits, bytes, post, put);
        }
    }
    litryn_vector_destroy(&fragment);
    litryn_vector_destroy(&body);
    return r;
}

/* A first id must not capture a dangling link or reference. A figure whose
 * id is edited explicitly must meet the same condition as an id suggested
 * for Insert Reference. */
bool litryn_live_first_id(const litryn_publishing *graph, const litryn_semantic_index *x,
                          const litryn_semantic_entry *entry, const char *name)
{
    if (!entry || (entry->label && *entry->label) || !name ||
        !litryn_name_valid((const unsigned char *)name, strlen(name), false) ||
        !strcmp(name, "none") || !strcmp(name, "true") || !strcmp(name, "false") ||
        litryn_semantic_find_label(x, name) || litryn_publishing_element_declared(graph, name))
    {
        return false;
    }
    litryn_semantic_records_cursor references = {0};
    for (const litryn_semantic_reference *ref;
         (ref = litryn_semantic_next_reference(x, &references)) != NULL;)
    {
        if (!ref->url && ref->label && !strcmp(ref->label, name))
        {
            return false;
        }
    }
    return true;
}

/* On a collision, collect just the names beginning with the proposed name
 * and a hyphen. The number of collisions does not multiply the size of the
 * book when many entries have the same title. */
static litryn_result hold_suffix(litryn_held_names *taken, const litryn_spelling *id,
                                 const char *name)
{
    const char *held;
    return name && !strncmp(name, id->bytes, id->length) && name[id->length] == '-'
               ? litryn_held_names_copy(taken, name + id->length, &held)
               : LITRYN_OK;
}

static litryn_result choose_suffix(const litryn_semantic_index *x, const litryn_vector *placed,
                                   litryn_held_names *taken, litryn_spelling *id)
{
    const char *ids = placed->data;
    for (size_t i = 0; i < placed->length; i += strlen(ids + i) + 1)
    {
        TRY(hold_suffix(taken, id, ids + i));
    }
    litryn_semantic_cursor entries = litryn_semantic_from(x, 0, 0);
    for (const litryn_semantic_entry *e; (e = litryn_semantic_next(&entries)) != NULL;)
    {
        TRY(hold_suffix(taken, id, e->label));
    }
    litryn_semantic_records_cursor references = {0};
    for (const litryn_semantic_reference *ref;
         (ref = litryn_semantic_next_reference(x, &references)) != NULL;)
    {
        TRY(ref->url ? LITRYN_OK : hold_suffix(taken, id, ref->label));
    }
    const size_t count = taken->count;
    for (size_t n = 2;; ++n)
    {
        char suffix[sizeof(size_t) * CHAR_BIT + 2];
        const char *held;
        (void)snprintf(suffix, sizeof(suffix), "-%zu", n);
        TRY(litryn_held_names_copy(taken, suffix, &held));
        if (taken->count != count)
        {
            return litryn_spelling_add(id, held);
        }
    }
}

static litryn_result fresh_id(const litryn_publishing *graph, const litryn_semantic_index *x,
                              const litryn_semantic_entry *entry, litryn_spelling *id)
{
    if (litryn_live_first_id(graph, x, entry, id->bytes))
    {
        return LITRYN_OK;
    }
    litryn_held_names taken;
    litryn_held_names_init(&taken, id->allocator);
    litryn_vector placed = {0};
    litryn_result r = litryn_vector_init(&placed, id->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_publishing_element_names(graph, &placed) : r;
    r = r == LITRYN_OK ? choose_suffix(x, &placed, &taken, id) : r;
    litryn_vector_destroy(&placed);
    litryn_held_names_destroy(&taken);
    return r;
}

/* The outline and insertion see the same targets, never a repeated text's
 * copies. A heading, figure, table or equation may take an id. */
const char *litryn_live_reference_kind(const litryn_semantic_entry *e,
                                       const litryn_publishing_view *view)
{
    if (e->story >= view->written_story_count || view->stories[e->story].repeated ||
        e->non_printing)
    {
        return NULL;
    }
    switch (e->kind)
    {
        case LITRYN_SEMANTIC_HEADING:
            return "heading";
        case LITRYN_SEMANTIC_FIGURE:
            return "figure";
        case LITRYN_SEMANTIC_TABLE:
            return "table";
        case LITRYN_SEMANTIC_EQUATION:
            return "equation";
        case LITRYN_SEMANTIC_ITEM:
            return e->label && *e->label ? "item" : NULL;
        case LITRYN_SEMANTIC_NOTE:
            return e->label && *e->label ? "note" : NULL;
        default:
            return NULL;
    }
}

/* A library's generated id may have one qualifier. A proposed id is a
 * single name in the open file. */
static bool reference_name(const unsigned char *name, size_t length, bool proposed)
{
    const unsigned char *const dot = proposed ? NULL : memchr(name, '.', length);
    const size_t first = dot ? (size_t)(dot - name) : length;
    return litryn_name_valid(name, first, false) &&
           (!dot || litryn_name_valid(dot + 1, length - first - 1, false));
}

/* Match a named entry by its id alone. An entry without an id may be
 * named only by the whole call in our own file. The call a generated
 * entry points to is its maker and cannot take that entry's name. */
static litryn_result reference_entry(const litryn_publishing *graph,
                                     const litryn_publishing_view *view,
                                     const litryn_semantic_index *x,
                                     const litryn_live_reference *target, const char *id,
                                     const litryn_semantic_entry **out)
{
    *out = NULL;
    const bool new_id = target->to != 0;
    litryn_semantic_cursor entries = litryn_semantic_from(x, 0, 0);
    for (const litryn_semantic_entry *e; (e = litryn_semantic_next(&entries)) != NULL;)
    {
        if (new_id)
        {
            if (e->generated || (e->label && *e->label))
            {
                continue;
            }
            const litryn_authored_origin call = litryn_semantic_origin(x, e);
            if (call.source_entry || call.start != target->from ||
                call.length != target->to - target->from)
            {
                continue;
            }
        }
        else if (!e->label || strcmp(e->label, id))
        {
            continue;
        }
        if (*out || !litryn_live_reference_kind(e, view))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = e;
    }
    const bool placed = !new_id && litryn_publishing_element_declared(graph, id);
    if (placed)
    {
        return !*out && target->show == LITRYN_LIVE_REFERENCE_PAGE ? LITRYN_OK
                                                                   : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return *out ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The id and the reference are independent edits on the same revision.
 * Shift the resulting caret by the new id wherever it precedes the caret. */
static litryn_result add_name(litryn_vector *edits, const litryn_source_edit *name,
                              litryn_authored_edit_post_selection *post)
{
    const litryn_source_edit *all = edits->data;
    size_t before = 0;
    while (before < edits->length && all[before].start < name->start)
    {
        ++before;
    }
    if (!name->insert_length ||
        (before && all[before - 1].delete_length > name->start - all[before - 1].start) ||
        (before < edits->length && (all[before].start == name->start ||
                                    name->delete_length > all[before].start - name->start)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    post->start = litryn_edits_place_with(name, 1, all, edits->length, post->start);
    const size_t after = edits->length - before;
    TRY(litryn_vector_append(edits, name, 1));
    litryn_source_edit *slot = (litryn_source_edit *)edits->data + before;
    memmove(slot + 1, slot, after * sizeof(*slot));
    *slot = *name;
    return LITRYN_OK;
}

static litryn_result reference_text(const litryn_spelling *id, litryn_live_reference_show show,
                                    bool compact, litryn_spelling *text)
{
    static const char *const how[] = {"label", "number", "title", "label-title", "page"};
    TRY(litryn_spelling_add(text, "\\ref("));
    TRY(litryn_spelling_append(text, id->bytes, id->length));
    if (show != LITRYN_LIVE_REFERENCE_LABEL)
    {
        TRY(litryn_spelling_add(text, litryn_form_comma(compact)));
        TRY(litryn_spelling_add(text, "show"));
        TRY(litryn_spelling_add(text, litryn_form_colon(compact)));
        TRY(litryn_spelling_add(text, how[show]));
    }
    return litryn_spelling_add(text, ")");
}

static litryn_result reference_plan(litryn_live_session *s, litryn_live_format_selection selected,
                                    const litryn_live_reference *target, bool compact,
                                    const void *name, size_t length, litryn_vector *edits,
                                    litryn_vector *bytes, litryn_vector *options,
                                    litryn_authored_edit_post_selection *post,
                                    litryn_live_put_outcome *put)
{
    native_selection proof;
    litryn_authored_edit_selection at;
    TRY(selection_at(s, selected, &proof, &at));
    if (at.length)
    {
        s->refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_CARET;
        return LITRYN_OK;
    }
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    litryn_spelling id;
    litryn_spelling text;
    litryn_spelling_init(&id, s->allocator);
    litryn_spelling_init(&text, s->allocator);
    litryn_result r = reference_name(name, length, target->to != 0)
                          ? litryn_spelling_append(&id, name, length)
                          : LITRYN_ERROR_INVALID_ARGUMENT;
    r = r == LITRYN_OK ? litryn_live_publishing(s, &graph) : r;
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(graph.result, &view)
                                                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_semantic_index *x = litryn_live_semantics(s, s->state.revision);
    if (r == LITRYN_OK && !x)
    {
        x = litryn_publishing_semantics(graph.result);
    }
    const litryn_semantic_entry *entry = NULL;
    r = r == LITRYN_OK ? reference_entry(graph.result, &view, x, target, id.bytes, &entry) : r;
    if (r == LITRYN_OK && entry)
    {
        const litryn_authored_origin call = litryn_semantic_origin(x, entry);
        if (!call.source_entry && at.start > call.start && at.start - call.start < call.length)
        {
            s->refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_OUTSIDE;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_source_edit named = {0};
    if (r == LITRYN_OK && target->to)
    {
        r = entry ? fresh_id(graph.result, x, entry, &id) : LITRYN_ERROR_INVALID_ARGUMENT;
        r = r == LITRYN_OK
                ? litryn_options_plan(s->allocator, s->source, view.source_id, s->state.revision,
                                      litryn_live_authored(s), entry->node, id.bytes, NULL, 0,
                                      options, &named, compact)
                : r;
    }
    r = r == LITRYN_OK ? reference_text(&id, target->show, compact, &text) : r;
    litryn_publishing_report_destroy(&graph);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        if (!s->refusal)
        {
            s->refusal = LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_TARGET;
        }
        r = LITRYN_OK;
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_live_put_plan(s, selected, LITRYN_LIVE_INSERT_LINE, false, text.bytes,
                                 text.length, edits, bytes, post, put);
        if (r == LITRYN_OK && put->fits && target->to)
        {
            /* Admit the whole change, including the id added at the other call. */
            r = add_name(edits, &named, post);
            r = r == LITRYN_OK
                    ? litryn_live_planned_admits(s, NULL, edits->data, edits->length, &put->fits)
                    : r;
        }
    }
    litryn_spelling_destroy(&text);
    litryn_spelling_destroy(&id);
    return r;
}

/* Source tried at its place, and put there where it fits and `apply` asks it; *post is what is
 * selected then, nothing else. */
static litryn_result insert_try(litryn_live_session *s, litryn_live_format_selection selected,
                                litryn_live_insert_place where, bool here, const void *source,
                                size_t length, const litryn_live_reference *reference, bool compact,
                                bool apply, litryn_live_put_outcome *put, litryn_live_update *out,
                                litryn_authored_edit_post_selection *post)
{
    *out = (litryn_live_update){.revision = s->state.revision};
    *post = (litryn_authored_edit_post_selection){0};
    litryn_vector edits;
    litryn_vector bytes;
    TRY(litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    TRY(litryn_vector_init(&bytes, s->allocator, 1, 1));
    litryn_vector options = {0};
    litryn_result r;
    if (reference)
    {
        r = litryn_vector_init(&options, s->allocator, 1, 1);
        r = r == LITRYN_OK ? reference_plan(s, selected, reference, compact, source, length, &edits,
                                            &bytes, &options, post, put)
                           : r;
    }
    else if (where == LITRYN_LIVE_INSERT_CODE)
    {
        r = code_plan(s, selected, source, length, &edits, &bytes, post, put);
    }
    else
    {
        r = litryn_live_put_plan(s, selected, where, here, source, length, &edits, &bytes, post,
                                 put);
    }
    const bool made = r == LITRYN_OK && put->fits && apply;
    r = made ? insert_commit(s, &edits, out, post) : r;
    *post = made && r == LITRYN_OK ? *post : (litryn_authored_edit_post_selection){0};
    litryn_vector_destroy(&options);
    litryn_vector_destroy(&bytes);
    litryn_vector_destroy(&edits);
    return r;
}

litryn_result litryn_live_insert(litryn_live_session *s, litryn_live_format_selection selected,
                                 litryn_live_insert_place where, const void *source, size_t length,
                                 const litryn_live_reference *reference, bool compact,
                                 litryn_live_update *out, litryn_authored_edit_post_selection *post,
                                 unsigned *problem)
{
    if (!s || (length && !source) || (!length && where != LITRYN_LIVE_INSERT_CODE) ||
        where > LITRYN_LIVE_INSERT_CODE || !out || !post || !problem ||
        (reference && (where != LITRYN_LIVE_INSERT_LINE ||
                       (unsigned)reference->show > LITRYN_LIVE_REFERENCE_PAGE ||
                       ((reference->from || reference->to) && reference->from >= reference->to))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_live_put_outcome put = {0};
    *problem = 0;
    s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
    litryn_result r = insert_try(s, selected, where, false, source, length, reference, compact,
                                 true, &put, out, post);
    if (r == LITRYN_OK && !put.fits)
    {
        if (!s->refusal)
        {
            s->refusal = put.read ? LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE
                                  : LITRYN_LIVE_EDIT_REFUSAL_INSERT_SOURCE;
        }
        native_selection proof;
        const litryn_authored_edit_selection at =
            selected.visual && litryn_live_selection_get(s, selected.target, &proof) == LITRYN_OK
                ? proof.source
                : selected.source;
        s->refusal_start = at.start;
        s->refusal_length = at.length;
        *problem = put.problem;
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return r;
}

litryn_result litryn_live_empty_kind(litryn_live_session *s, litryn_live_format_selection selected,
                                     litryn_live_paragraph_kind kind, unsigned level, bool compact,
                                     bool apply, bool *taken, litryn_live_format_info *info,
                                     litryn_live_update *out,
                                     litryn_authored_edit_post_selection *post)
{
    char heading[32] = "\\heading{}";
    const char *const sources[] = {[LITRYN_LIVE_KIND_HEADING] = heading,
                                   [LITRYN_LIVE_KIND_LIST] = "\\list{\n  \\item{}\n}",
                                   [LITRYN_LIVE_KIND_NUMBERED] =
                                       "\\list(kind: numbered){\n  \\item{}\n}",
                                   [LITRYN_LIVE_KIND_QUOTE] = "\\quote{}"};
    *taken = false;
    if (selected.visual || selected.source.length || kind == LITRYN_LIVE_KIND_BODY)
    {
        return LITRYN_OK;
    }
    TRY(association(s, selected.target.epoch, selected.target.revision));
    TRY(litryn_live_frontend_prepare(s));
    TRY(litryn_general_edit_empty_place(s->source, s->state.revision, s->syntax,
                                        selected.source.start, taken));
    if (!*taken)
    {
        return LITRYN_OK;
    }
    if (level > 1)
    {
        (void)snprintf(heading, sizeof(heading), "\\heading(level%s%u){}",
                       litryn_form_colon(compact), level);
    }
    litryn_live_put_outcome put = {0};
    TRY(insert_try(s, selected, LITRYN_LIVE_INSERT_BLOCK, true, sources[kind],
                   strlen(sources[kind]), NULL, compact, apply, &put, out, post));
    *info = (litryn_live_format_info){
        .set_on = put.fits,
        .state = put.fits ? LITRYN_LIVE_FORMAT_OFF : LITRYN_LIVE_FORMAT_UNKNOWN,
        .reason = put.fits ? LITRYN_AUTHORED_EDIT_CAPABLE
                           : LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
        .problem = put.problem};
    return LITRYN_OK;
}
