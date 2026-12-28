#include "source_trial.h"

#include "authored_update.h"
#include "document_preview.h"
#include "edit_fragment.h"
#include "edit_general.h"
#include "live_session_internal.h"
#include "lowering_problems.h"
#include "preview_policy.h"
#include "semantic_index.h"

#include <stdio.h>
#include <string.h>

static litryn_result trial_create(const litryn_live_session *live, litryn_allocator allocator,
                                  const void *bytes, size_t length, bool preview,
                                  litryn_source_trial *out)
{
    *out = (litryn_source_trial){0};
    litryn_result r = litryn_source_create(allocator, bytes, length, &out->source);
    r = r == LITRYN_OK ? litryn_token_stream_create(allocator, &out->tokens) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_create(allocator, &out->syntax) : r;
    const litryn_u64 revision = r == LITRYN_OK ? litryn_source_revision(out->source) : 0;
    r = r == LITRYN_OK ? litryn_token_stream_lex(out->tokens, out->source, revision) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_parse(out->syntax, out->source, out->tokens, revision)
                       : r;
    if (r != LITRYN_OK || litryn_syntax_tree_diagnostic_count(out->syntax))
    {
        return r;
    }
    const litryn_source_id id = {LITRYN_SOURCE_TRIAL_ID};
    r = litryn_authored_lower_full(allocator, out->source, out->syntax, id, &out->authored);
    /* A book's trial composes with its other files, as the session does (LANGUAGE §7): the graph
     * of a document with \\include reads the composed result. */
    const char *main = NULL;
    const char *own = NULL;
    litryn_live_book_paths(live, &main, &own);
    const litryn_library_bank *files =
        litryn_library_bank_for_trial(live->libraries, live->planned_image);
    litryn_publishing_report composed = {.outcome = LITRYN_PUBLISHING_READY};
    r = r == LITRYN_OK
            ? litryn_library_book_compose(allocator, out->source, out->syntax, id, out->authored,
                                          files, main, own, &out->book, &composed)
            : r;
    out->hint = composed.hint;
    const bool whole = r == LITRYN_OK && composed.outcome == LITRYN_PUBLISHING_READY;
    litryn_publishing_report_destroy(&composed);
    if (!whole)
    {
        return r;
    }
    /* The trial's Lua runs only when the grant covers its own Lua bytes. */
    unsigned char lua[32];
    r = litryn_live_lua_digest(allocator, out->source, out->authored, files, lua, NULL);
    if (r == LITRYN_OK)
    {
        /* A caret's reading shows the same stand-ins as the page. A proposal checked before
         * commitment must still stand on its own. */
        const litryn_authored_result *const authored = litryn_source_trial_authored(out);
        const bool trusted = litryn_live_trusts(live, lua);
        r = preview ? litryn_preview_graph_composing(allocator, out->source, id, authored, NULL,
                                                     files, trusted, NULL, NULL, NULL, &out->graph)
                    : litryn_preview_graph(allocator, out->source, id, authored, files, trusted,
                                           NULL, &out->graph);
    }
    out->ready = r == LITRYN_OK && out->graph.outcome == LITRYN_PUBLISHING_READY;
    out->hint = r == LITRYN_OK ? out->graph.hint : out->hint;
    return r;
}

litryn_result litryn_source_trial_create(const litryn_live_session *live,
                                         litryn_allocator allocator, const void *bytes,
                                         size_t length, litryn_source_trial *out)
{
    return trial_create(live, allocator, bytes, length, false, out);
}

const litryn_authored_result *litryn_source_trial_authored(const litryn_source_trial *trial)
{
    return trial->book.authored ? trial->book.authored : trial->authored;
}

void litryn_source_trial_destroy(litryn_source_trial *trial)
{
    litryn_publishing_report_destroy(&trial->graph);
    litryn_library_book_destroy(&trial->book);
    litryn_authored_result_destroy(trial->authored);
    litryn_syntax_tree_destroy(trial->syntax);
    litryn_token_stream_destroy(trial->tokens);
    litryn_source_destroy(trial->source);
    *trial = (litryn_source_trial){0};
}

/* The problems found in [from, to) of a trial's bytes, litryn_trial_problem from `from`. */
typedef struct trial_problems
{
    size_t from, to;
    litryn_vector *out;
} trial_problems;

static litryn_result meet(const trial_problems *found, size_t code,
                          const litryn_authored_origin *at)
{
    if (at->source_entry || at->start < found->from || at->start >= found->to)
    {
        return LITRYN_OK;
    }
    const size_t left = found->to - at->start;
    const litryn_trial_problem problem = {.code = (unsigned)code,
                                          .start = at->start - found->from,
                                          .length = at->length < left ? at->length : left};
    return litryn_vector_append(found->out, &problem, 1);
}

/* The problems of a trial that is not read further: the whole has one, which `hint` names. */
static litryn_result meet_whole(const trial_problems *found, litryn_publishing_hint hint)
{
    const litryn_trial_problem problem = {.code = hint == LITRYN_PUBLISHING_HINT_NONE
                                                      ? 0
                                                      : LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                            (unsigned)hint};
    return litryn_vector_append(found->out, &problem, 1);
}

static litryn_result meet_lowering(const trial_problems *found,
                                   const litryn_authored_result *authored)
{
    litryn_result r = LITRYN_OK;
    litryn_lowering_walk walk = litryn_lowering_problems(authored);
    for (litryn_lowering_problem p; r == LITRYN_OK && litryn_lowering_next(&walk, &p);)
    {
        r = meet(found, LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (size_t)p.hint, &p.origin);
    }
    return r;
}

/* What the setting of paragraph `i` would find: a turned cell's list or drop cap, whose text is set
 * upright (litryn_cell_turns), or a footnote's paragraph that is set plain
 * (litryn_footnote_paragraph_refusal). */
static litryn_publishing_hint paragraph_set(const litryn_text_itemization_view *text,
                                            litryn_typography_cursor *contexts, size_t i)
{
    const litryn_text_paragraph stands = litryn_text_paragraph_get(text, i);
    const litryn_publishing_paragraph *own = stands.record->paragraph_defaults;
    const litryn_typography_table_place at =
        litryn_typography_table_of(text->contexts, contexts, stands.context);
    if (!litryn_cell_turns(at.cell ? at.cell->turn : 0, stands.record->list_marker,
                           (own->specified & (1u << LITRYN_PUBLISHING_DROP_CAP)) && own->drop_cap))
    {
        return LITRYN_PUBLISHING_HINT_CELL_TURN;
    }
    if (litryn_typography_note_round(text->contexts, contexts, stands.context, true) ==
        LITRYN_TYPOGRAPHY_NONE)
    {
        return LITRYN_PUBLISHING_HINT_NONE;
    }
    switch (litryn_footnote_paragraph_refusal(
        (own->specified & (1u << LITRYN_PUBLISHING_BREAK_BEFORE)) && own->break_before,
        at.row != NULL))
    {
        case LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE:
            return LITRYN_PUBLISHING_HINT_FOOTNOTE_TABLE;
        case LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW:
            return LITRYN_PUBLISHING_HINT_FOOTNOTE_FLOW;
        default:
            return LITRYN_PUBLISHING_HINT_NONE;
    }
}

/* What only the setting of a text would find, told of the whole. */
static litryn_result meet_setting(const trial_problems *found, const litryn_document_result *made)
{
    litryn_text_itemization_view text;
    const litryn_result r = litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(made)), &text);
    if (r != LITRYN_OK || (!text.paragraph_count && !text.mapping_count))
    {
        return r;
    }
    /* Only an empty trial can have no chunks to read its paragraphs and mappings from. */
    if (!text.chunks)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_hint hint = LITRYN_PUBLISHING_HINT_NONE;
    litryn_typography_cursor contexts = {0};
    litryn_text_cursor placed = {0};
    for (size_t i = 0; !hint && i < text.paragraph_count; ++i)
    {
        hint = paragraph_set(&text, &contexts, i);
    }
    for (size_t i = 0; !hint && i < text.mapping_count; ++i)
    {
        /* A footnote's mark in a cell turned a quarter. */
        const size_t in = litryn_text_mapping_at(&text, &placed, i).context;
        const litryn_typography_context *context =
            litryn_typography_context_in(text.contexts, &contexts, in);
        if (context && context->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK)
        {
            const litryn_table_part *const cell =
                litryn_typography_table_of(text.contexts, &contexts, in).cell;
            hint = litryn_cell_turns(cell ? cell->turn : 0, false, true)
                       ? hint
                       : LITRYN_PUBLISHING_HINT_CELL_TURN;
        }
    }
    return hint ? meet_whole(found, hint) : LITRYN_OK;
}

/* The number of the text tried: its story `id`, or with `header` that of the header written round
 * the bytes on the first of its pages. */
static size_t story_tried(const litryn_publishing_view *view, const char *id, bool header,
                          const trial_problems *found)
{
    if (!header)
    {
        return litryn_publishing_story_named(view->order, id, strlen(id));
    }
    for (size_t i = view->single_story_count; i < view->story_count; ++i)
    {
        const litryn_publishing_story_view story = litryn_publishing_story_at(view->order, i);
        if (!story.definition || !story.copy.text || !story.copy.text->resolved.margin_text)
        {
            continue;
        }
        const litryn_authored_origin *const whole = &story.definition->whole;
        if (!whole->source_entry && whole->start <= found->from &&
            whole->start + whole->length >= found->to)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* What the graph of a trial finds wrong, then its text (story_tried), evaluated in *report. */
static litryn_result trial_reads(litryn_live_session *s, const litryn_source_trial *t,
                                 const char *id, bool header, const trial_problems *found,
                                 litryn_document_report *report)
{
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(t->graph.result, &view);
    for (size_t i = 0; r == LITRYN_OK && i < view.problem_count; ++i)
    {
        r = meet(found, LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (size_t)view.problems[i].hint,
                 &view.problems[i].origin);
    }
    const litryn_authored_result *authored = litryn_source_trial_authored(t);
    r = r == LITRYN_OK ? meet_lowering(found, authored) : r;
    const litryn_semantic_index *index =
        r == LITRYN_OK ? litryn_publishing_semantics(t->graph.result) : NULL;
    const size_t issue_count = index ? litryn_semantic_issue_count(index) : 0;
    for (size_t i = 0; r == LITRYN_OK && i < issue_count; ++i)
    {
        const litryn_semantic_issue issue = litryn_semantic_issue_at(index, i);
        r = issue.kind == LITRYN_SEMANTIC_MISSING_TARGET ||
                    issue.kind == LITRYN_SEMANTIC_UNLABELLED_PAGE
                ? r
                : meet(found, litryn_semantic_issue_code(&issue), &issue.origin);
    }
    const size_t story = r == LITRYN_OK ? story_tried(&view, id, header, found) : SIZE_MAX;
    if (r != LITRYN_OK || story == SIZE_MAX)
    {
        return r;
    }
    const litryn_semantic_pages assumed = {0}; /* No page is set: each number read is assumed. */
    litryn_document_request request = s->policy.document;
    request.untrusted = true;
    request.document = (litryn_content_document_context){.source = t->source,
                                                         .authored = authored,
                                                         .source_id = {LITRYN_SOURCE_TRIAL_ID},
                                                         .publishing = t->graph.result,
                                                         .story = story,
                                                         .pages = &assumed};
    request.revision = litryn_source_revision(t->source);
    request.source_length = litryn_source_length(t->source);
    request.identity = 1;
    r = litryn_document_evaluate(s->allocator, &request, report);
    if (r == LITRYN_OK && report->outcome == LITRYN_DOCUMENT_EVALUATED)
    {
        const size_t count = litryn_document_unknown_count(report->result);
        for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
        {
            const litryn_semantic_issue issue = litryn_document_unknown(report->result, i);
            r = meet(found, litryn_semantic_issue_code(&issue), &issue.origin);
        }
        r = r == LITRYN_OK ? meet_setting(found, report->result) : r;
    }
    else if (r == LITRYN_OK && !found->out->length)
    {
        r = meet_whole(found, report->hint);
    }
    return r;
}

static void report_destroy(litryn_document_report *report)
{
    litryn_document_destroy(report->result);
    litryn_document_report_release(report);
}

static litryn_result put(litryn_vector *text, const char *s)
{
    return litryn_vector_append(text, s, strlen(s));
}

/* The document's declarations and the opening of a text, whose story's name is `id`, or with
 * `header` that of its pages' header. */
static litryn_result text_opens(litryn_live_session *s, litryn_vector *text, char *id, size_t size,
                                bool header)
{
    litryn_result r = litryn_source_declarations(s->source, s->syntax, text);
    /* A story's name none of the declarations spells. */
    snprintf(id, size, "offered");
    for (size_t n = 1, at = 0; r == LITRYN_OK && at + strlen(id) <= text->length; ++at)
    {
        if (!memcmp((const char *)text->data + at, id, strlen(id)))
        {
            snprintf(id, size, "offered-%zu", n++);
            at = 0;
        }
    }
    r = r == LITRYN_OK ? put(text, "\\paginate(") : r;
    r = r == LITRYN_OK ? put(text, id) : r;
    return r == LITRYN_OK ? put(text, header ? ", header: {" : "){") : r;
}

/* The end of that text, which collects the endnotes written in it, as the text of a document does
 * once they are put there. */
static litryn_result text_closes(litryn_vector *text, bool header)
{
    return put(text, header ? "}){}" : "\n\n\\endnotes}");
}

litryn_result litryn_source_trial_first(litryn_live_session *s, const litryn_trial_place *place,
                                        const void *bytes, size_t length,
                                        litryn_trial_problem *first, bool *found)
{
    litryn_vector problems = {0};
    litryn_result r = litryn_vector_init(&problems, s->allocator, sizeof(litryn_trial_problem),
                                         _Alignof(litryn_trial_problem));
    r = r == LITRYN_OK ? litryn_source_trial_text(s, place, bytes, length, &problems) : r;
    *found = r == LITRYN_OK && problems.length;
    if (*found)
    {
        *first = *(const litryn_trial_problem *)problems.data;
    }
    litryn_vector_destroy(&problems);
    return r;
}

litryn_result litryn_source_trial_text(litryn_live_session *s, const litryn_trial_place *place,
                                       const void *bytes, size_t length, litryn_vector *out)
{
    size_t closers = 0;
    bool header = false;
    char id[32];
    litryn_vector round = {0}; /* What opens the scopes round the place. */
    litryn_vector text = {0};
    litryn_result r = litryn_vector_init(&round, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&text, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_general_edit_headers(s->allocator, s->source,
                                          litryn_source_revision(s->source), s->syntax, place->from,
                                          place->to, place->text, &round, &closers, &header)
            : r;
    r = r == LITRYN_OK ? text_opens(s, &text, id, sizeof(id), header) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&text, round.data, round.length) : r;
    r = r == LITRYN_OK ? put(&text, place->before) : r;
    const trial_problems found = {.from = text.length, .to = text.length + length, .out = out};
    r = r == LITRYN_OK && length ? litryn_vector_append(&text, bytes, length) : r;
    r = r == LITRYN_OK ? put(&text, place->after) : r;
    for (size_t i = 0; r == LITRYN_OK && i < closers; ++i)
    {
        r = put(&text, "}");
    }
    r = r == LITRYN_OK ? text_closes(&text, header) : r;
    litryn_source_trial trial = {0};
    litryn_document_report report = {0};
    r = r == LITRYN_OK ? litryn_source_trial_create(s, s->allocator, text.data, text.length, &trial)
                       : r;
    r = r != LITRYN_OK ? r
        : trial.ready  ? trial_reads(s, &trial, id, header, &found, &report)
                       : meet_whole(&found, trial.hint);
    report_destroy(&report);
    litryn_source_trial_destroy(&trial);
    litryn_vector_destroy(&text);
    litryn_vector_destroy(&round);
    return r;
}

litryn_result litryn_source_trial_show(litryn_live_session *s, const void *bytes, size_t length,
                                       litryn_vector *problems, litryn_trial_shown *out)
{
    char id[32];
    litryn_vector text = {0};
    *out = (litryn_trial_shown){0};
    litryn_result r = litryn_vector_init(&text, s->allocator, 1, 1);
    r = r == LITRYN_OK ? text_opens(s, &text, id, sizeof(id), false) : r;
    out->at = text.length;
    const trial_problems found = {.from = out->at, .to = out->at + length, .out = problems};
    r = r == LITRYN_OK ? litryn_vector_append(&text, bytes, length) : r;
    r = r == LITRYN_OK ? text_closes(&text, false) : r;
    r = r == LITRYN_OK ? trial_create(s, s->allocator, text.data, text.length, true, &out->trial)
                       : r;
    litryn_vector_destroy(&text);
    if (r != LITRYN_OK || !out->trial.ready)
    {
        return r;
    }
    r = trial_reads(s, &out->trial, id, false, &found, &out->evaluated);
    return r == LITRYN_OK && out->evaluated.outcome == LITRYN_DOCUMENT_EVALUATED &&
                   out->evaluated.result
               ? litryn_document_preview(s->allocator, out->evaluated.result, NULL, 1,
                                         s->policy.projection, &out->shown)
               : r;
}

void litryn_trial_shown_destroy(litryn_trial_shown *t)
{
    litryn_evaluated_destroy(t->shown.view);
    report_destroy(&t->evaluated);
    litryn_source_trial_destroy(&t->trial);
    *t = (litryn_trial_shown){0};
}
