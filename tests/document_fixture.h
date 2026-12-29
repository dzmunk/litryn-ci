#ifndef LITRYN_DOCUMENT_FIXTURE_H
#define LITRYN_DOCUMENT_FIXTURE_H
#include "command_fixture.h"
#include "document_policy.h"
#include "realization_checks.h"
#include "text_bytes.h"

static litryn_document_request document_request(const fixture *f)
{
    return document_policy(f->source, f->authored, source_id);
}

static bool document_text(const litryn_document_result *r, const char *const *expected,
                          size_t count)
{
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(r)), &v) == LITRYN_OK);
    if (v.paragraph_count != count)
        fprintf(stderr, "paragraphs %zu expected %zu\n", v.paragraph_count, count);
    CHECK(v.paragraph_count == count);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_text_paragraph p_at = litryn_text_paragraph_get(&v, i);
        const litryn_text_paragraph *p = &p_at;
        /* An empty document may have no text storage at all. */
        const bool same = p->logical_length == strlen(expected[i]) &&
                          (!p->logical_length ||
                           !memcmp(text_at(&v, p->logical_start), expected[i], p->logical_length));
        if (!same)
            fprintf(stderr, "paragraph %zu: [%.*s] expected [%s]\n", i, (int)p->logical_length,
                    text_at(&v, p->logical_start), expected[i]);
        CHECK(same);
    }
    return true;
}

static bool document_requested(const litryn_document_request *request,
                               litryn_document_report *report)
{
    const litryn_result status =
        litryn_document_evaluate(litryn_allocator_system(), request, report);
    if (status != LITRYN_OK)
        fprintf(stderr, "document status %d\n", status);
    CHECK(status == LITRYN_OK);
    if (report->outcome != LITRYN_DOCUMENT_EVALUATED)
        fprintf(stderr,
                "document %d limit %d assembly %d realization %d runtime %d phase %d "
                "command %d bind %d\n",
                report->outcome, report->limit, report->assembly.outcome,
                report->realization.outcome, report->runtime.outcome,
                report->runtime.invocation.phase, report->runtime.invocation.outcome,
                report->runtime.invocation.binding.outcome);
    if (report->outcome == LITRYN_DOCUMENT_MANIFEST || report->outcome == LITRYN_DOCUMENT_SETUP ||
        report->outcome == LITRYN_DOCUMENT_COMPOSITION)
        fprintf(stderr, "diagnostic: %.*s\n", (int)report->runtime.diagnostic_length,
                report->diagnostic);
    CHECK(report->outcome == LITRYN_DOCUMENT_EVALUATED && report->result != NULL);
    return true;
}

/* Evaluate the fixture's root Content without a graph. */
static bool document_success(const fixture *f, litryn_document_report *report)
{
    const litryn_document_request request = document_request(f);
    return document_requested(&request, report);
}
#endif
