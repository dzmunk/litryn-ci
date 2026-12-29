#include "document_problems.h"
#include "document_preview.h"
#include "lowering_problems.h"
#include "page_answers.h"

static litryn_result take_hint(litryn_document_problem_taker take, void *user,
                               litryn_publishing_hint hint, litryn_authored_origin origin,
                               const struct litryn_value_row *option)
{
    const litryn_document_problem problem = {.code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                     (unsigned)hint,
                                             .origin = origin,
                                             .option = option};
    return take(user, &problem);
}

static litryn_result take_issue(litryn_document_problem_taker take, void *user,
                                litryn_semantic_issue issue)
{
    const litryn_document_problem problem = {
        .code = litryn_semantic_issue_code(&issue), .origin = issue.origin, .issue = &issue};
    return take(user, &problem);
}

litryn_result litryn_document_problems(const litryn_publishing *graph,
                                       const litryn_authored_result *authored,
                                       litryn_document_problem_taker take, void *user)
{
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(graph, &view);
    for (size_t i = 0; r == LITRYN_OK && i < view.problem_count; ++i)
    {
        const litryn_publishing_problem *p = view.problems + i;
        r = litryn_publishing_problem_told(p) ? take_hint(take, user, p->hint, p->origin, p->option)
                                              : r;
    }
    litryn_lowering_walk walk = litryn_lowering_problems(authored);
    for (litryn_lowering_problem p; r == LITRYN_OK && litryn_lowering_next(&walk, &p);)
    {
        r = take_hint(take, user, p.hint, p.origin, NULL);
    }
    const litryn_semantic_index *index = r == LITRYN_OK ? litryn_publishing_semantics(graph) : NULL;
    const size_t issues = index ? litryn_semantic_issue_count(index) : 0;
    for (size_t i = 0; r == LITRYN_OK && i < issues; ++i)
    {
        r = take_issue(take, user, litryn_semantic_issue_at(index, i));
    }
    return r;
}

litryn_result litryn_document_texts(const litryn_publishing *graph, litryn_vector *out)
{
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(graph, &view);
    for (size_t i = 0; r == LITRYN_OK && i < view.written_story_count; ++i)
    {
        const size_t story = i < view.single_story_count ? i : SIZE_MAX;
        r = litryn_vector_append(out, &story, 1);
    }
    size_t *stories = out->data;
    /* The later cycles of a run repeat its first. */
    for (size_t i = 0; r == LITRYN_OK && i < view.copy_run_count; ++i)
    {
        const litryn_publishing_copy_run *run = view.copy_runs + i;
        for (size_t k = 0; k < run->instances && k < run->count; ++k)
        {
            size_t *first = stories + view.instances[run->instance + k].resolved.story;
            *first = *first == SIZE_MAX ? view.single_story_count + run->copy + k : *first;
        }
    }
    size_t shown = 0;
    for (size_t i = 0; r == LITRYN_OK && i < out->length; ++i)
    {
        stories[shown] = stories[i];
        shown += stories[i] != SIZE_MAX;
    }
    out->length = shown;
    return r;
}

/* No heading stands on a page yet: text repeated by page that shows the current one shows none. */
static litryn_result no_headings(const litryn_page_answers *answers, void *user, litryn_vector *out)
{
    (void)answers;
    (void)user;
    (void)out;
    return LITRYN_OK;
}

litryn_result litryn_document_text_problems(litryn_allocator allocator,
                                            const litryn_document_request *policy,
                                            const litryn_content_document_context *document,
                                            litryn_document_report *report,
                                            litryn_document_problem_taker take, void *user)
{
    const litryn_semantic_pages assumed = {0};
    const litryn_publishing_story_view story =
        litryn_publishing_story_at(document->publishing, document->story);
    *report = (litryn_document_report){0};
    if (!story.definition)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_page_answers answers;
    litryn_result r = litryn_page_answers_init(&answers, allocator, document->publishing,
                                               litryn_publishing_semantics(document->publishing),
                                               no_headings, NULL);
    if (r == LITRYN_OK)
    {
        litryn_document_request request = *policy;
        request.untrusted = true;
        request.document = *document;
        request.document.pages = &assumed;
        request.document.answers = story.copy.text ? &answers : NULL;
        request.revision = litryn_source_revision(document->source);
        request.source_length = litryn_source_length(document->source);
        request.identity = 1;
        r = litryn_document_evaluate(allocator, &request, report);
    }
    litryn_page_answers_destroy(&answers);
    const size_t count = r == LITRYN_OK && report->outcome == LITRYN_DOCUMENT_EVALUATED
                             ? litryn_document_unknown_count(report->result)
                             : 0;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = take_issue(take, user, litryn_document_unknown(report->result, i));
    }
    return r;
}

void litryn_document_evaluation_release(litryn_document_report *report)
{
    litryn_document_destroy(report->result);
    report->result = NULL;
    litryn_document_report_release(report);
}

litryn_result litryn_document_no_text(litryn_allocator allocator,
                                      const litryn_document_result *document,
                                      litryn_evaluated_limits limits,
                                      litryn_document_problem_taker take, void *user)
{
    litryn_text_itemization_view items;
    litryn_result r = litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items);
    if (r != LITRYN_OK ||
        litryn_text_sequence_find(items.chunks, 0, LITRYN_TEXT_PART_MALFORMED) == SIZE_MAX)
    {
        return r;
    }
    litryn_evaluated_report shown = {0};
    litryn_evaluated_snapshot view;
    r = litryn_document_preview(allocator, document, NULL, 1, limits, &shown);
    if (r == LITRYN_OK && shown.view)
    {
        r = litryn_evaluated_get(shown.view, &view);
        litryn_evaluated_no_text runs = {.view = &view};
        litryn_text_mapping run;
        for (size_t i = 0; r == LITRYN_OK && litryn_evaluated_no_text_next(&runs, &run, &i);)
        {
            r = take_hint(take, user, LITRYN_PUBLISHING_HINT_MALFORMED_TEXT,
                          litryn_evaluated_written(&view, i), NULL);
        }
    }
    litryn_evaluated_destroy(shown.view);
    return r;
}
