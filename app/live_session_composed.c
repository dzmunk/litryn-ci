/* The files the last composition read, and the problems told of the document. */
#include "composed_problems.h"
#include "document_problems.h"
#include "live_session_internal.h"
#include "stage_work.h"
#include <stdlib.h>
#include <string.h>

size_t litryn_live_composed_missing(const litryn_live_session *s, litryn_u64 revision,
                                    const litryn_publishing_dependency **out)
{
    if (!s || !out || !revision || s->composed_missing_revision != revision || !s->libraries ||
        s->composed_missing_generation != litryn_library_bank_generation(s->libraries))
    {
        return 0;
    }
    *out = s->composed_missing.data;
    return s->composed_missing.length;
}

bool litryn_live_composed_reads(const litryn_live_session *s, litryn_u64 revision, const char *path)
{
    if (!s || !path || !revision || s->composed_reads_revision != revision)
    {
        return false;
    }
    const char *const *paths = s->composed_reads.data;
    for (size_t i = 0; i < s->composed_reads.length; ++i)
    {
        if (!strcmp(paths[i], path))
        {
            return true;
        }
    }
    return false;
}

/* Records the files `graph` reads, composed from `revision`; on failure none is recorded. */
static void composed_reads(litryn_live_session *s, const litryn_publishing *graph,
                           litryn_u64 revision)
{
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(graph, &view);
    if (r == LITRYN_OK && !s->composed_reads.element_size)
    {
        r = litryn_vector_init(&s->composed_reads, s->allocator, sizeof(const char *),
                               _Alignof(const char *));
    }
    if (r == LITRYN_OK)
    {
        litryn_vector_clear(&s->composed_reads);
    }
    for (size_t i = 0; r == LITRYN_OK && i < view.resource_count; ++i)
    {
        const char *path = NULL;
        r = litryn_held_text_copy(&s->composed_text, view.resources[i].path, &path);
        r = r == LITRYN_OK ? litryn_vector_append(&s->composed_reads, &path, 1) : r;
    }
    s->composed_reads_revision = r == LITRYN_OK ? revision : 0;
    if (r == LITRYN_OK && view.missing_count)
    {
        for (size_t i = 0; r == LITRYN_OK && i < view.missing_count; ++i)
        {
            litryn_publishing_dependency held;
            r = litryn_publishing_dependency_hold(&s->composed_text, view.missing + i, &held);
            r = r == LITRYN_OK ? litryn_vector_append(&s->composed_missing, &held, 1) : r;
        }
        s->composed_missing_revision = r == LITRYN_OK ? revision : 0;
        s->composed_missing_generation = litryn_library_bank_generation(s->libraries);
    }
}

/* The snapshot whose composition told the composed problems, while the session holds it. */
static const snapshot *told_by(const litryn_live_session *s)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    const snapshot *const held[] = {&s->candidate, &s->good};
    for (size_t i = 0; s->problems_publication && i < 2; ++i)
    {
        if (held[i]->complete && held[i]->info.publication == s->problems_publication)
        {
            return held[i];
        }
    }
#else
    (void)s;
#endif
    return NULL;
}

/* That snapshot where its pages show this revision. */
static const snapshot *composed_by(const litryn_live_session *s)
{
    const snapshot *const shown = told_by(s);
    return shown && shown->info.revision == s->state.revision ? shown : NULL;
}

bool litryn_live_composed(const litryn_live_session *s)
{
    return s && composed_by(s);
}

static int origin_order(const void *left, const void *right)
{
    const litryn_authored_origin *a = left;
    const litryn_authored_origin *b = right;
    return a->source_entry != b->source_entry ? (a->source_entry > b->source_entry ? 1 : -1)
                                              : (a->start > b->start) - (a->start < b->start);
}

/* Reads where the texts of the pages `shown` has stand as they are written, in the order of their
 * places. */
static litryn_result written_read(litryn_live_session *s, const snapshot *shown)
{
    litryn_vector_clear(&s->composed_written);
    litryn_result r = LITRYN_OK;
#ifdef LITRYN_TEXT_OPTIMIZER
    r = litryn_native_publication_written(shown->complete, &s->composed_written);
#else
    (void)shown;
#endif
    if (r == LITRYN_OK && s->composed_written.length > 1)
    {
        qsort(s->composed_written.data, s->composed_written.length, sizeof(litryn_authored_origin),
              origin_order);
    }
    s->composed_written_known = r == LITRYN_OK;
    return r;
}

litryn_result litryn_live_stands_as_written(litryn_live_session *s, litryn_authored_origin at,
                                            bool *out)
{
    const snapshot *const shown = composed_by(s);
    const litryn_result r =
        shown && !s->composed_written_known ? written_read(s, shown) : LITRYN_OK;
    /* None stands inside another, so the last beginning at or before it holds it, or none. */
    const litryn_authored_origin *written = s->composed_written.data;
    size_t first = 0;
    for (size_t count = shown && r == LITRYN_OK ? s->composed_written.length : 0; count;)
    {
        const size_t half = count / 2;
        const bool after = origin_order(&written[first + half], &at) > 0;
        first += after ? 0 : half + 1;
        count = after ? half : count - half - 1;
    }
    const litryn_authored_origin *held = first ? &written[first - 1] : NULL;
    *out = held && held->source_entry == at.source_entry &&
           at.start + at.length <= held->start + held->length;
    return r;
}

/* Where the problems' work is counted, NULL while none is. */
static litryn_stage_count *counted(const litryn_live_session *s)
{
    litryn_stage_work *const work = litryn_live_work(s);
    return work ? &work->stage[LITRYN_STAGE_PROBLEMS] : NULL;
}

litryn_result litryn_live_problems(litryn_live_session *s, const litryn_vector **out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_stage_count *const count = counted(s);
    s->limited = false;
    litryn_result r = LITRYN_OK;
    if (!s->written_known && s->authored)
    {
        litryn_vector_clear(&s->written_problems);
        r = litryn_problems_written(s->authored, &s->written_problems);
        s->written_known = r == LITRYN_OK;
        if (count)
        {
            count->made += s->written_problems.length;
        }
    }
    if (r == LITRYN_OK && !s->told_known)
    {
        const litryn_vector *const parts[] = {&s->written_problems, &s->composed_problems};
        litryn_vector_clear(&s->told_problems);
        for (size_t i = 0; r == LITRYN_OK && i < 2; ++i)
        {
            r = parts[i]->length
                    ? litryn_vector_append(&s->told_problems, parts[i]->data, parts[i]->length)
                    : LITRYN_OK;
        }
        r = r == LITRYN_OK ? litryn_problems_settle(&s->told_problems) : r;
        s->told_known = r == LITRYN_OK;
        ++s->told_made;
        if (count)
        {
            count->copied += s->told_problems.length;
        }
    }
    *out = r == LITRYN_OK ? &s->told_problems : NULL;
    return r != LITRYN_OK && s->limited ? LITRYN_ERROR_LIMIT : r;
}

litryn_u64 litryn_live_problems_made(const litryn_live_session *s)
{
    return s->told_made;
}

const char *litryn_live_problem_said(const litryn_live_session *s,
                                     const litryn_document_problem *problem)
{
    const bool told = problem->called || problem->finder == LITRYN_PROBLEM_LEFT_OUT;
    return told && problem->label[0] && told_by(s) ? problem->label : NULL;
}

/* The Content node innermost round the bytes that `t` changed in the file as it was. */
static litryn_authored_handle text_round(const litryn_live_session *s,
                                         const litryn_text_transition *t)
{
    litryn_authored_handle text = litryn_authored_handle_null();
    litryn_vector path = {0};
    if (t->count && litryn_vector_init(&path, s->allocator, sizeof(litryn_authored_body),
                                       _Alignof(litryn_authored_body)) == LITRYN_OK)
    {
        const litryn_text_change *last = &t->changes[t->count - 1];
        const size_t start = t->changes[0].old_start;
        const size_t length = last->old_start + last->old_length - start;
        if (litryn_authored_reuse_content_path(s->authored, start, length, &path) == LITRYN_OK &&
            path.length)
        {
            text = ((const litryn_authored_body *)path.data)[path.length - 1].content;
        }
    }
    litryn_vector_destroy(&path);
    return text;
}

void litryn_live_written_follow(litryn_live_session *s, const litryn_authored_result *now,
                                const litryn_text_transition *t)
{
    litryn_authored_changes changes = {0};
    litryn_authored_handle was_content;
    litryn_authored_handle content;
    if (!s->written_known || !litryn_authored_result_issue_total(now))
    {
        litryn_vector_clear(&s->written_problems); /* Unknown still, or none. */
        return;
    }
    const bool limited = s->limited; /* What finds no memory here is read again when asked for. */
    litryn_result r = litryn_authored_changes_init(&changes, s->allocator);
    r = r == LITRYN_OK ? litryn_authored_result_root_content(s->authored, &was_content) : r;
    r = r == LITRYN_OK ? litryn_authored_result_root_content(now, &content) : r;
    r = r == LITRYN_OK ? litryn_authored_reuse_changes(s->authored, was_content, now, content,
                                                       text_round(s, t), &changes)
                       : r;
    s->written_known = r == LITRYN_OK && changes.stated &&
                       litryn_problems_follow(&s->written_problems, now, changes.touched.data,
                                              changes.touched.length) == LITRYN_OK;
    litryn_authored_changes_destroy(&changes);
    s->limited = limited;
}

void litryn_live_composed_move(litryn_live_session *s, const litryn_text_transition *t)
{
    litryn_problems_move(&s->composed_problems, t->changes, t->count);
    s->told_known = false;
}

void litryn_live_composed_drop(litryn_live_session *s)
{
    litryn_vector_clear(&s->composed_problems);
    s->problems_publication = 0;
    s->composed_written_known = false;
    s->told_known = false;
}

/* A library's own session (EDITOR_APP "Library sessions") tells everything its graph finds, at its
 * own bytes. What the \\use that is another file's tells of it then says no more, unless the
 * library is none or holds what none does; what is written wrong is told as that already. */
static litryn_result own_library_problems(litryn_live_session *s)
{
    const litryn_library_module *own =
        s->book.library ? litryn_library_bank_find(s->libraries, s->book_own) : NULL;
    if (!own)
    {
        return LITRYN_OK;
    }
    const litryn_library_view library = litryn_library_module_view(own);
    const litryn_library_problem *const found = &library.problem;
    const unsigned refused =
        LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)LITRYN_PUBLISHING_HINT_LIBRARY_REFUSED;
    const size_t length = strlen(s->book_own);
    const size_t composed = s->composed_problems.length;
    litryn_publishing_view graph = {0};
    litryn_result r = library.graph ? litryn_publishing_get(library.graph, &graph) : LITRYN_OK;
    r = r == LITRYN_OK ? litryn_problems_left_out(&graph, graph.problems, graph.problem_count,
                                                  &s->composed_problems)
                       : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_document_problem *const all = s->composed_problems.data;
    bool told = found->outcome == LITRYN_LIBRARY_SYNTAX;
    for (size_t i = composed; i < s->composed_problems.length; ++i)
    {
        told = told || all[i].origin.start == found->start;
    }
    size_t kept = 0;
    for (size_t i = 0; i < s->composed_problems.length; ++i)
    {
        litryn_document_problem one = all[i];
        const bool here = one.code == refused && !strncmp(one.label, s->book_own, length) &&
                          one.label[length] == ':';
        if (here)
        {
            one.origin = (litryn_authored_origin){.start = found->start, .length = found->length};
            one.at = found->start;
            one.length = found->length;
        }
        all[kept] = one;
        kept += !here || !told;
    }
    s->composed_problems.length = kept;
    return LITRYN_OK;
}

litryn_result litryn_live_record_composition(litryn_live_session *s,
                                             const litryn_publication_compiled *compiled,
                                             const litryn_publication_compile_report *report,
                                             litryn_u64 revision, litryn_u64 publication)
{
    composed_reads(s, compiled->graph, revision);
    litryn_stage_count *const count = counted(s);
    const litryn_library_book *const book = litryn_live_book(s);
    litryn_publishing_view graph;
    litryn_result r =
        litryn_problems_composed(s->allocator, compiled, report, &s->composed_problems);
    r = r == LITRYN_OK && book && book->authored
            ? litryn_problems_included(book->authored, &s->composed_problems)
            : r;
    r = r == LITRYN_OK ? litryn_publishing_get(compiled->graph, &graph) : r;
    r = r == LITRYN_OK ? litryn_font_catalogue_unknown(&graph, litryn_live_authored(s), s->fonts,
                                                       NULL, &s->composed_problems)
                       : r;
    if (count)
    {
        count->made += s->composed_problems.length;
    }
    if (r == LITRYN_OK)
    {
        litryn_problems_of_uses(&s->composed_problems, compiled->graph);
        litryn_problems_place(&s->composed_problems, book);
        r = own_library_problems(s);
    }
    if (r != LITRYN_OK)
    {
        litryn_live_composed_drop(s);
        return r;
    }
    s->problems_publication = publication;
    return LITRYN_OK;
}

litryn_result litryn_live_record_refusal(litryn_live_session *s, const litryn_live_report *report)
{
    /* The one that refused the last preparation is the last here. */
    const litryn_document_problem *const all = s->composed_problems.data;
    const size_t count = s->composed_problems.length;
    s->composed_problems.length =
        count - (count && all[count - 1].finder == LITRYN_PROBLEM_REFUSING);
    s->told_known = false;
    if (!report || !report->native_has_origin)
    {
        return LITRYN_OK;
    }
    const litryn_document_problem refusing = {
        .code = report->publishing_hint != LITRYN_PUBLISHING_HINT_NONE
                    ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)report->publishing_hint
                    : 1000 + (unsigned)report->phase,
        .finder = LITRYN_PROBLEM_REFUSING,
        .origin = {.start = report->native_origin_start, .length = report->native_origin_length},
        .at = report->native_origin_start,
        .length = report->native_origin_length,
        .label = ""};
    return litryn_vector_append(&s->composed_problems, &refusing, 1);
}
