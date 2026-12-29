/* The files read and the problems on the page, held for questions after composition. */
#include "live_session_internal.h"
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
    if (r == LITRYN_OK && !s->composed_problems.element_size)
    {
        r = litryn_vector_init(&s->composed_problems, s->allocator,
                               sizeof(litryn_publishing_problem),
                               _Alignof(litryn_publishing_problem));
        /* Allocates nothing: it cannot fail where that did not. */
        (void)litryn_vector_init(&s->composed_written, s->allocator, sizeof(litryn_authored_origin),
                                 _Alignof(litryn_authored_origin));
    }
    if (r == LITRYN_OK)
    {
        litryn_vector_clear(&s->composed_written);
        litryn_vector_clear(&s->composed_problems);
        r = litryn_vector_append(&s->composed_problems, view.problems, view.problem_count);
        s->composed_graph_problems = view.problem_count;
    }
    s->composed_problems_revision = r == LITRYN_OK ? revision : 0;
}

/* The page each composed problem is marked on (LANGUAGE "Problems and their stand-ins"), as
 * `graph` orders its pages: a left-out object's declared page, a paragraph's frame's page. A mark
 * whose page is not there is no mark. */
static void composed_marks(litryn_live_session *s, const litryn_publishing *graph)
{
    litryn_publishing_view view;
    if (litryn_publishing_get(graph, &view) != LITRYN_OK)
    {
        view = (litryn_publishing_view){0};
    }
    litryn_publishing_problem *problems = s->composed_problems.data;
    for (size_t i = 0; i < s->composed_problems.length; ++i)
    {
        litryn_publishing_problem *p = &problems[i];
        size_t page = SIZE_MAX;
        if (p->marked && p->mark_frame != SIZE_MAX)
        {
            page = p->mark_frame < view.frame_count
                       ? litryn_publishing_frame_at(view.order, p->mark_frame).page
                       : SIZE_MAX;
        }
        for (size_t k = 0; p->marked && p->mark_frame == SIZE_MAX && k < view.page_count; ++k)
        {
            if (litryn_publishing_page_definition_at(view.order, k)->owner == p->mark_owner &&
                litryn_publishing_page_definition_at(view.order, k)->sequence == SIZE_MAX)
            {
                page = k;
                break;
            }
        }
        p->mark_page = page;
        p->marked = p->marked && page < view.page_count;
    }
}

static int origin_order(const void *left, const void *right)
{
    const litryn_authored_origin *a = left;
    const litryn_authored_origin *b = right;
    return a->source_entry != b->source_entry ? (a->source_entry > b->source_entry ? 1 : -1)
                                              : (a->start > b->start) - (a->start < b->start);
}

/* Where the publication's texts stand as they are written, in the order of their places. */
static litryn_result composed_written(litryn_live_session *s,
                                      const litryn_native_publication *publication)
{
    const litryn_result r = litryn_native_publication_written(publication, &s->composed_written);
    if (r == LITRYN_OK && s->composed_written.length > 1)
    {
        qsort(s->composed_written.data, s->composed_written.length, sizeof(litryn_authored_origin),
              origin_order);
    }
    return r;
}

bool litryn_live_stands_as_written(const litryn_live_session *s, litryn_authored_origin at)
{
    if (!litryn_live_composed(s))
    {
        return false;
    }
    /* None stands inside another, so the last beginning at or before it holds it, or none. */
    const litryn_authored_origin *written = s->composed_written.data;
    size_t first = 0;
    for (size_t count = s->composed_written.length; count;)
    {
        const size_t half = count / 2;
        const bool after = origin_order(&written[first + half], &at) > 0;
        first += after ? 0 : half + 1;
        count = after ? half : count - half - 1;
    }
    const litryn_authored_origin *held = first ? &written[first - 1] : NULL;
    return held && held->source_entry == at.source_entry &&
           at.start + at.length <= held->start + held->length;
}

const litryn_semantic_issue *litryn_live_composed_issues(const litryn_live_session *s,
                                                         size_t *count)
{
    const bool current =
        s && s->composed_issues_revision && s->composed_issues_revision == s->state.revision;
    *count = current ? s->composed_issue_count : 0;
    return current ? s->composed_issues : NULL;
}

bool litryn_live_composed(const litryn_live_session *s)
{
    return s && s->composed_problems_revision && s->composed_problems_revision == s->state.revision;
}

size_t litryn_live_composed_problem_count(const litryn_live_session *s)
{
    return litryn_live_composed(s) ? s->composed_problems.length : 0;
}

size_t litryn_live_graph_problem_count(const litryn_live_session *s)
{
    return litryn_live_composed_problem_count(s) ? s->composed_graph_problems : 0;
}

const litryn_publishing_problem *litryn_live_composed_problem(const litryn_live_session *s,
                                                              size_t index)
{
    return index < litryn_live_composed_problem_count(s)
               ? (const litryn_publishing_problem *)s->composed_problems.data + index
               : NULL;
}

void litryn_live_record_composition(litryn_live_session *s,
                                    const litryn_publication_compiled *compiled,
                                    litryn_u64 revision)
{
    s->composed_reads_revision = 0;
    s->composed_problems_revision = 0;
    s->composed_issues_revision = 0;
    if (compiled->graph)
    {
        composed_reads(s, compiled->graph, revision);
    }
    /* With what composition stood in: a paragraph set without lanes or a span it cannot take; and
     * where the texts stand as they are written. */
    if (s->composed_problems_revision == revision &&
        (litryn_native_publication_stand_ins(compiled->publication, &s->composed_problems) !=
             LITRYN_OK ||
         composed_written(s, compiled->publication) != LITRYN_OK))
    {
        s->composed_problems_revision = 0;
    }
    if (s->composed_problems_revision == revision)
    {
        composed_marks(s, compiled->graph);
    }
}
