#include "source_trial.h"

#include "authored_update.h"
#include "document_preview.h"
#include "edit_fragment.h"
#include "edit_general.h"
#include "live_session_internal.h"
#include "preview_policy.h"
#include "semantic_index.h"

#include <stdio.h>
#include <string.h>

litryn_result litryn_source_trial_create(const litryn_live_session *live,
                                         litryn_allocator allocator, const void *bytes,
                                         size_t length, litryn_source_trial *out)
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
    litryn_publishing_report composed = {.outcome = LITRYN_PUBLISHING_READY};
    r = r == LITRYN_OK ? litryn_library_book_compose(allocator, out->source, out->syntax, id,
                                                     out->authored, litryn_live_libraries(live),
                                                     main, own, &out->book, &composed)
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
    r = litryn_live_lua_digest(allocator, out->source, out->authored, litryn_live_libraries(live),
                               lua, NULL);
    r = r == LITRYN_OK
            ? litryn_preview_graph(allocator, out->source, id, litryn_source_trial_authored(out),
                                   NULL, litryn_live_libraries(live), litryn_live_trusts(live, lua),
                                   &out->graph)
            : r;
    out->ready = r == LITRYN_OK && out->graph.outcome == LITRYN_PUBLISHING_READY;
    out->hint = r == LITRYN_OK ? out->graph.hint : out->hint;
    return r;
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
    for (litryn_authored_handle node = litryn_authored_handle_null();
         r == LITRYN_OK && litryn_authored_result_next_node(authored, &node);)
    {
        litryn_authored_node_info info;
        r = litryn_authored_result_node(authored, node, &info);
        for (size_t k = 0; r == LITRYN_OK && k < info.issue_count; ++k)
        {
            litryn_authored_issue issue;
            r = litryn_authored_result_issue(authored, node, k, &issue);
            if (r == LITRYN_OK && issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING &&
                issue.has_origin)
            {
                r = meet(found,
                         LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                             (size_t)litryn_publishing_lowering_hint(issue.code),
                         &issue.origin);
            }
        }
    }
    return r;
}

/* What the graph of a trial finds wrong, then the text of its story `id`, evaluated in *report. */
static litryn_result trial_reads(litryn_live_session *s, const litryn_source_trial *t,
                                 const char *id, const trial_problems *found,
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
    size_t story = SIZE_MAX;
    for (size_t i = 0; r == LITRYN_OK && i < view.story_count; ++i)
    {
        story = strcmp(view.stories[i].id, id) ? story : i;
    }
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

/* Whether `source` spells `word` anywhere. */
static litryn_result spells(litryn_allocator allocator, const litryn_source *source,
                            const char *word, bool *found)
{
    const size_t n = strlen(word);
    const size_t length = litryn_source_length(source);
    litryn_vector bytes = {0};
    *found = false;
    litryn_result r = litryn_vector_init(&bytes, allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_reserve(&bytes, length + 1) : r;
    r = r == LITRYN_OK
            ? litryn_source_copy(source, litryn_source_revision(source), 0, length, bytes.data)
            : r;
    for (size_t at = 0; r == LITRYN_OK && !*found && at + n <= length; ++at)
    {
        *found = !memcmp((const char *)bytes.data + at, word, n);
    }
    litryn_vector_destroy(&bytes);
    return r;
}

static litryn_result put(litryn_vector *text, const char *s)
{
    return litryn_vector_append(text, s, strlen(s));
}

/* The document's declarations and the opening of a text, whose story's name is `id`. */
static litryn_result text_opens(litryn_live_session *s, litryn_vector *text, char *id, size_t size)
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
    return r == LITRYN_OK ? put(text, "){") : r;
}

/* The end of that text. An endnote is collected where the document collects them. */
static litryn_result text_closes(litryn_live_session *s, litryn_vector *text)
{
    bool collects = false;
    litryn_result r = spells(s->allocator, s->source, "\\endnotes", &collects);
    r = r == LITRYN_OK && collects ? put(text, "\n\n\\endnotes") : r;
    return r == LITRYN_OK ? put(text, "}") : r;
}

litryn_result litryn_source_trial_text(litryn_live_session *s, const litryn_trial_place *place,
                                       const void *bytes, size_t length, litryn_vector *out)
{
    size_t closers = 0;
    char id[32];
    litryn_vector text = {0};
    litryn_result r = litryn_vector_init(&text, s->allocator, 1, 1);
    r = r == LITRYN_OK ? text_opens(s, &text, id, sizeof(id)) : r;
    r = r == LITRYN_OK
            ? litryn_general_edit_headers(s->allocator, s->source, s->state.revision, s->syntax,
                                          place->from, place->to, place->text, &text, &closers)
            : r;
    r = r == LITRYN_OK ? put(&text, place->before) : r;
    const trial_problems found = {.from = text.length, .to = text.length + length, .out = out};
    r = r == LITRYN_OK && length ? litryn_vector_append(&text, bytes, length) : r;
    r = r == LITRYN_OK ? put(&text, place->after) : r;
    for (size_t i = 0; r == LITRYN_OK && i < closers; ++i)
    {
        r = put(&text, "}");
    }
    r = r == LITRYN_OK ? text_closes(s, &text) : r;
    litryn_source_trial trial = {0};
    litryn_document_report report = {0};
    r = r == LITRYN_OK ? litryn_source_trial_create(s, s->allocator, text.data, text.length, &trial)
                       : r;
    r = r != LITRYN_OK ? r
        : trial.ready  ? trial_reads(s, &trial, id, &found, &report)
                       : meet_whole(&found, trial.hint);
    report_destroy(&report);
    litryn_source_trial_destroy(&trial);
    litryn_vector_destroy(&text);
    return r;
}

litryn_result litryn_source_trial_show(litryn_live_session *s, const void *bytes, size_t length,
                                       litryn_vector *problems, litryn_trial_shown *out)
{
    char id[32];
    litryn_vector text = {0};
    *out = (litryn_trial_shown){0};
    litryn_result r = litryn_vector_init(&text, s->allocator, 1, 1);
    r = r == LITRYN_OK ? text_opens(s, &text, id, sizeof(id)) : r;
    out->at = text.length;
    const trial_problems found = {.from = out->at, .to = out->at + length, .out = problems};
    r = r == LITRYN_OK ? litryn_vector_append(&text, bytes, length) : r;
    r = r == LITRYN_OK ? text_closes(s, &text) : r;
    r = r == LITRYN_OK
            ? litryn_source_trial_create(s, s->allocator, text.data, text.length, &out->trial)
            : r;
    litryn_vector_destroy(&text);
    if (r != LITRYN_OK || !out->trial.ready)
    {
        return r;
    }
    r = trial_reads(s, &out->trial, id, &found, &out->evaluated);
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
