#include "document_problems.h"
#include "document_preview.h"
#include "page_answers.h"
#include <string.h>

typedef litryn_document_problem problem;

litryn_result litryn_problems_init(litryn_vector *out, litryn_allocator allocator)
{
    return litryn_vector_init(out, allocator, sizeof(problem), _Alignof(problem));
}

/* Whether `a` is told before `b`: by place, and of one place in the order of their finders. How far
 * it reaches and the page that marks it decide only which of several stays that say the same. */
static bool before(const problem *a, const problem *b)
{
    const bool warned = a->finder == LITRYN_PROBLEM_WARNED;
    if (warned != (b->finder == LITRYN_PROBLEM_WARNED))
    {
        return !warned;
    }
    if (a->at != b->at)
    {
        return a->at < b->at;
    }
    const size_t x[] = {a->origin.source_entry, a->origin.start, a->finder, a->code,
                        a->origin.length,       a->page};
    const size_t y[] = {b->origin.source_entry, b->origin.start, b->finder, b->code,
                        b->origin.length,       b->page};
    for (size_t i = 0; i < sizeof(x) / sizeof(x[0]); ++i)
    {
        if (x[i] != y[i])
        {
            return x[i] < y[i];
        }
    }
    return false;
}

/* Takes number `i` to place `kept` of the list, before it or where it is. */
static void keep(problem *all, size_t kept, size_t i)
{
    if (kept != i)
    {
        all[kept] = all[i];
    }
}

/* Where the problems from `at` on that stand in order end. */
static size_t run_end(const problem *all, size_t at, size_t count)
{
    size_t end = at < count ? at + 1 : count;
    while (end < count && !before(&all[end], &all[end - 1]))
    {
        ++end;
    }
    return end;
}

/* Merges the runs that stand in order, two by two, until one is left: a list in order costs one
 * look at each problem. */
static litryn_result sort(litryn_vector *problems)
{
    const size_t count = problems->length;
    litryn_vector merged = {0};
    litryn_result r = LITRYN_OK;
    while (r == LITRYN_OK && run_end(problems->data, 0, count) != count)
    {
        r = merged.element_size ? r : litryn_problems_init(&merged, problems->allocator);
        r = r == LITRYN_OK ? litryn_vector_reserve(&merged, count) : r;
        litryn_vector_clear(&merged);
        const problem *all = problems->data;
        for (size_t at = 0; r == LITRYN_OK && at < count;)
        {
            const size_t middle = run_end(all, at, count);
            const size_t end = run_end(all, middle, count);
            size_t second = middle;
            for (size_t first = at; r == LITRYN_OK && (first < middle || second < end);)
            {
                const bool later =
                    first == middle || (second < end && before(&all[second], &all[first]));
                r = litryn_vector_push(&merged, later ? &all[second++] : &all[first++],
                                       sizeof(problem));
            }
            at = end;
        }
        if (r == LITRYN_OK)
        {
            const litryn_vector was = *problems;
            *problems = merged;
            merged = was;
        }
    }
    litryn_vector_destroy(&merged);
    return r;
}

/* Whether one of the first `count` in order is of the code and the place of `p`, behind them. */
static bool told_there(const problem *all, size_t count, const problem *p)
{
    bool told = false;
    while (count-- && !told && p->origin.start != SIZE_MAX && all[count].at == p->at &&
           all[count].origin.source_entry == p->origin.source_entry &&
           all[count].origin.start == p->origin.start)
    {
        told = all[count].code == p->code;
    }
    return told;
}

litryn_result litryn_problems_settle(litryn_vector *problems)
{
    const litryn_result r = sort(problems);
    problem *all = problems->data;
    size_t kept = 0;
    for (size_t i = 0; r == LITRYN_OK && i < problems->length; ++i)
    {
        if (!told_there(all, kept, &all[i]))
        {
            keep(all, kept++, i);
        }
    }
    problems->length = r == LITRYN_OK ? kept : problems->length;
    return r;
}

void litryn_problems_place(litryn_vector *problems, const litryn_library_book *book)
{
    problem *all = problems->data;
    size_t kept = 0;
    for (size_t i = 0; i < problems->length; ++i)
    {
        if (all[i].origin.start != SIZE_MAX &&
            (!all[i].origin.source_entry || litryn_library_book_file(book, all[i].origin)))
        {
            const litryn_authored_origin at = litryn_library_book_place(book, all[i].origin);
            keep(all, kept, i);
            all[kept].at = at.start;
            all[kept++].length = at.length;
        }
    }
    problems->length = kept;
}

/* Moves a place with `changes`, of which the first `count` do not end before it begins and those
 * before them added `growth` bytes (modular). False for one of whose bytes none is left. */
static bool place_moved(const litryn_text_change *changes, size_t count, size_t growth, size_t *at,
                        size_t *length)
{
    const litryn_text_change *const end_of = changes + count;
    const litryn_text_change *c = changes;
    size_t start = *at + growth;
    size_t end = *at + *length;
    if (c != end_of && c->old_start < *at + (*length != 0))
    {
        /* Its first bytes are gone, or the two one of no bytes stood between. */
        start = c->old_start + growth + c->new_length;
        if (!*length)
        {
            return false;
        }
    }
    for (; c != end_of && c->old_start + c->old_length < end; ++c)
    {
        growth += c->new_length - c->old_length;
    }
    end = growth + (c != end_of && c->old_start < end ? c->old_start : end);
    if (*length && end <= start)
    {
        return false;
    }
    *at = start;
    *length = *length ? end - start : 0;
    return true;
}

void litryn_problems_move(litryn_vector *problems, const litryn_text_change *changes, size_t count)
{
    problem *all = problems->data;
    size_t kept = 0;
    size_t passed = 0;
    size_t growth = 0;
    size_t last = 0;
    for (size_t i = 0; i < problems->length; ++i)
    {
        size_t at = all[i].at;
        size_t length = all[i].length;
        if (at < last) /* What another one found begins. */
        {
            passed = 0;
            growth = 0;
        }
        last = at;
        for (; passed < count && changes[passed].old_start + changes[passed].old_length <= at;
             ++passed)
        {
            growth += changes[passed].new_length - changes[passed].old_length;
        }
        if (place_moved(changes + passed, count - passed, growth, &at, &length))
        {
            keep(all, kept, i);
            problem *const one = &all[kept++];
            one->at = at;
            one->length = length;
            one->origin.start = one->origin.source_entry ? one->origin.start : at;
            one->origin.length = one->origin.source_entry ? one->origin.length : length;
        }
    }
    problems->length = kept;
}

/* What of a file is read: what meets bytes [from, to], both ends included, and begins at `seen` or
 * after it, where an earlier reading ended. */
typedef struct reach
{
    size_t from, to, seen;
} reach;

static const reach whole = {.to = SIZE_MAX};

/* Adds the problems within reach that a node tells itself. */
static litryn_result add_issues(const litryn_authored_result *authored, litryn_authored_handle node,
                                litryn_problem_finder finder, const reach *within,
                                litryn_vector *out)
{
    litryn_authored_node_info info = {0};
    litryn_result r = litryn_authored_result_node(authored, node, &info);
    for (size_t i = 0; r == LITRYN_OK && i < info.issue_count; ++i)
    {
        litryn_authored_issue issue;
        r = litryn_authored_result_issue(authored, node, i, &issue);
        const litryn_authored_origin at =
            r == LITRYN_OK ? issue.origin : (litryn_authored_origin){0};
        const bool syntax = r == LITRYN_OK && issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX;
        if (r != LITRYN_OK || !issue.has_origin ||
            (!syntax && issue.domain != LITRYN_AUTHORED_ISSUE_LOWERING) ||
            at.start < within->seen || at.start > within->to || at.start + at.length < within->from)
        {
            continue;
        }
        const problem one = {.code =
                                 syntax ? issue.code
                                        : LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                              (unsigned)litryn_publishing_lowering_hint(issue.code),
                             .finder = finder,
                             .origin = at,
                             .at = at.start,
                             .length = at.length,
                             .label = ""};
        r = litryn_vector_push(out, &one, sizeof(one));
    }
    return r;
}

/* A node whose inner ones are being read: the entries from `entry` on, then the children from
 * `child` on. */
typedef struct level
{
    litryn_authored_handle node;
    size_t entry, entries, child, children;
} level;

static litryn_result open_level(const litryn_authored_result *authored, litryn_authored_handle node,
                                const reach *within, litryn_vector *levels)
{
    litryn_authored_node_info info;
    litryn_result r = litryn_authored_result_node(authored, node, &info);
    if (r != LITRYN_OK || !(info.flags & LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES))
    {
        return r;
    }
    level in = {.node = node, .entries = info.entry_count, .children = info.child_count};
    if (within->from)
    {
        r = litryn_authored_reuse_children_before(authored, node, within->from, &in.child);
        in.child -= in.child != 0; /* That one may reach the first byte. */
    }
    return r == LITRYN_OK ? litryn_vector_push(levels, &in, sizeof(in)) : r;
}

/* The next node in `in` that may tell a problem within reach; null past the last. */
static litryn_result next_inner(const litryn_authored_result *authored, level *in,
                                const reach *within, litryn_authored_handle *out)
{
    litryn_result r = LITRYN_OK;
    *out = litryn_authored_handle_null();
    if (in->entry < in->entries)
    {
        litryn_authored_entry entry;
        r = litryn_authored_result_entry(authored, in->node, in->entry++, &entry);
        *out = r == LITRYN_OK ? entry.target : *out;
        return r;
    }
    if (within->to == SIZE_MAX && in->child < in->children)
    {
        return litryn_authored_result_child(authored, in->node, in->child++, out);
    }
    for (; r == LITRYN_OK && in->child < in->children; ++in->child)
    {
        litryn_authored_child_span child;
        r = litryn_authored_reuse_child_span(authored, in->node, in->child, &child);
        if (r == LITRYN_OK && child.start > within->to)
        {
            return LITRYN_OK;
        }
        if (r == LITRYN_OK && child.issues)
        {
            ++in->child;
            *out = child.child;
            return LITRYN_OK;
        }
    }
    return r;
}

/* Adds the problems within reach of every node inside the document node, in the order written: only
 * a node that holds one is entered. */
static litryn_result add_written(const litryn_authored_result *authored, const reach *within,
                                 litryn_vector *out)
{
    litryn_vector levels;
    litryn_result r = litryn_vector_init(&levels, out->allocator, sizeof(level), _Alignof(level));
    r = r == LITRYN_OK
            ? open_level(authored, litryn_authored_result_root(authored), within, &levels)
            : r;
    while (r == LITRYN_OK && levels.length)
    {
        litryn_authored_handle node;
        r = next_inner(authored, (level *)levels.data + levels.length - 1, within, &node);
        if (r != LITRYN_OK || !litryn_authored_handle_is_valid(node))
        {
            --levels.length;
            continue;
        }
        r = add_issues(authored, node, LITRYN_PROBLEM_WRITTEN, within, out);
        r = r == LITRYN_OK ? open_level(authored, node, within, &levels) : r;
    }
    litryn_vector_destroy(&levels);
    return r;
}

litryn_result litryn_problems_written(const litryn_authored_result *authored, litryn_vector *out)
{
    litryn_result r = add_issues(authored, litryn_authored_result_root(authored),
                                 LITRYN_PROBLEM_OF_FILE, &whole, out);
    r = r == LITRYN_OK ? add_written(authored, &whole, out) : r;
    return r == LITRYN_OK ? sort(out) : r;
}

litryn_result litryn_problems_included(const litryn_authored_result *authored, litryn_vector *out)
{
    size_t kept = out->length;
    const litryn_result r = add_written(authored, &whole, out);
    problem *all = out->data;
    for (size_t i = kept; i < out->length; ++i)
    {
        if (all[i].origin.source_entry)
        {
            keep(all, kept++, i);
        }
    }
    out->length = kept;
    return r;
}

litryn_result litryn_problems_follow(litryn_vector *problems,
                                     const litryn_authored_result *authored,
                                     const litryn_edit_range *touched, size_t count)
{
    problem *all = problems->data;
    size_t kept = 0;
    size_t passed = 0; /* Ranges that end before the problem looked at, */
    size_t growth = 0; /* and what they added (modular). */
    for (size_t i = 0; i < problems->length; ++i)
    {
        const size_t at = all[i].at;
        for (; passed < count && touched[passed].end < at; ++passed)
        {
            growth += touched[passed].length - (touched[passed].end - touched[passed].start);
        }
        if (all[i].finder != LITRYN_PROBLEM_OF_FILE &&
            (passed == count || touched[passed].start > at + all[i].length))
        {
            keep(all, kept, i);
            all[kept].at = at + growth;
            all[kept].origin.start = at + growth;
            ++kept;
        }
    }
    problems->length = kept;
    litryn_result r = add_issues(authored, litryn_authored_result_root(authored),
                                 LITRYN_PROBLEM_OF_FILE, &whole, problems);
    reach within = {0};
    growth = 0;
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        within.from = touched[k].start + growth;
        within.to = within.from + touched[k].length;
        r = add_written(authored, &within, problems);
        within.seen = within.to + 1;
        growth += touched[k].length - (touched[k].end - touched[k].start);
    }
    return r == LITRYN_OK ? sort(problems) : r;
}

/* The declared page whose tree `owner` owns, looked for from page `from` on and round to it: what
 * is left out of one page is told together, and page after page. SIZE_MAX for none. */
static size_t declared_page(const litryn_publishing_view *graph, size_t owner, size_t from)
{
    for (size_t i = 0; i < graph->page_count; ++i)
    {
        const size_t page = (from + i) % graph->page_count;
        const litryn_publishing_page *declared =
            litryn_publishing_page_definition_at(graph->order, page);
        if (declared->owner == owner && declared->sequence == SIZE_MAX)
        {
            return page;
        }
    }
    return SIZE_MAX;
}

/* What is left out, without the page its mark is on. */
static problem left_out(const litryn_publishing_problem *p)
{
    problem one = {.code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)p->hint,
                   .finder = LITRYN_PROBLEM_LEFT_OUT,
                   .origin = p->origin,
                   .at = p->origin.start,
                   .length = p->origin.length,
                   .label = p->about ? p->about : "",
                   .page = SIZE_MAX,
                   .frame = p->mark_frame,
                   .option = p->option};
    memcpy(one.box, p->mark, sizeof(one.box));
    return one;
}

litryn_result litryn_problems_left_out(const litryn_publishing_view *graph,
                                       const litryn_publishing_problem *problems, size_t count,
                                       litryn_vector *out)
{
    /* The page tree a left-out object was last looked for in, and its page. */
    size_t owner = SIZE_MAX;
    size_t owned = SIZE_MAX;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_publishing_problem *p = &problems[i];
        if (!litryn_publishing_problem_told(p))
        {
            continue;
        }
        problem one = left_out(p);
        if (p->marked && p->mark_frame != SIZE_MAX)
        {
            one.page = p->mark_frame < graph->frame_count
                           ? litryn_publishing_frame_at(graph->order, p->mark_frame).page
                           : SIZE_MAX;
        }
        else if (p->marked)
        {
            /* A left-out object's page is the declared one it is written on. */
            if (p->mark_owner != owner)
            {
                owner = p->mark_owner;
                owned = declared_page(graph, owner, owned < graph->page_count ? owned : 0);
            }
            one.page = owned;
        }
        one.marked = p->marked && one.page < graph->page_count;
        r = litryn_vector_push(out, &one, sizeof(one));
    }
    return r;
}

litryn_result litryn_problems_meant(const litryn_semantic_issue *issue, litryn_vector *out)
{
    const problem one = {.code = litryn_semantic_issue_code(issue),
                         .finder = LITRYN_PROBLEM_MEANT,
                         .origin = issue->origin,
                         .at = issue->origin.start,
                         .length = issue->origin.length,
                         .label = issue->label,
                         .called = issue->kind == LITRYN_SEMANTIC_CALL_IN_ERROR};
    return litryn_vector_push(out, &one, sizeof(one));
}

litryn_result litryn_problems_warned(litryn_publishing_warning warning, litryn_vector *out)
{
    const problem one = {.code = LITRYN_PUBLISHING_WARNING_BASE + (unsigned)warning.kind,
                         .finder = LITRYN_PROBLEM_WARNED,
                         .origin = warning.origin,
                         .at = warning.origin.start,
                         .length = warning.origin.length,
                         .label = ""};
    return litryn_vector_push(out, &one, sizeof(one));
}

litryn_result litryn_problems_of_graph(const litryn_publishing_view *graph,
                                       const litryn_semantic_index *index, litryn_vector *out)
{
    const size_t meant = index ? litryn_semantic_issue_count(index) : 0;
    litryn_semantic_records_cursor at = {0};
    litryn_result r = litryn_problems_left_out(graph, graph->problems, graph->problem_count, out);
    for (size_t i = 0; r == LITRYN_OK && i < meant; ++i)
    {
        const litryn_semantic_issue issue = litryn_semantic_issue_at(index, &at, i);
        r = litryn_problems_meant(&issue, out);
    }
    for (size_t i = 0; r == LITRYN_OK && i < graph->warning_count; ++i)
    {
        r = litryn_problems_warned(graph->warnings[i], out);
    }
    return r;
}

litryn_result litryn_document_problems(const litryn_publishing *graph,
                                       const litryn_authored_result *authored, litryn_vector *out)
{
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(graph, &view);
    r = r == LITRYN_OK ? litryn_problems_of_graph(&view, litryn_publishing_semantics(graph), out)
                       : r;
    return r == LITRYN_OK ? litryn_problems_written(authored, out) : r;
}

/* Whether a command that `graph` declares, or a library it uses, has Lua for a body. */
static bool has_lua(const litryn_publishing *graph)
{
    litryn_publishing_view view;
    bool lua = false;
    const size_t lists = litryn_publishing_get(graph, &view) == LITRYN_OK ? view.use_count + 1 : 0;
    for (size_t k = 0; k < lists && !lua; ++k)
    {
        const litryn_command_manifest *manifest = litryn_publishing_commands(graph, k);
        lua = manifest && litryn_command_manifest_has_lua(manifest);
    }
    return lua;
}

void litryn_problems_untrusted(litryn_vector *problems, const litryn_publishing *graph)
{
    const bool lua = has_lua(graph);
    problem *all = problems->data;
    size_t kept = 0;
    for (size_t i = 0; i < problems->length; ++i)
    {
        const unsigned code = all[i].code;
        if (code != LITRYN_PUBLISHING_WARNING_BASE + LITRYN_PUBLISHING_WARNING_NEEDS_TRUST &&
            !(lua && code == 2000u + LITRYN_SEMANTIC_MISSING_TARGET))
        {
            keep(all, kept++, i);
        }
    }
    problems->length = kept;
}

void litryn_problems_of_uses(litryn_vector *problems, const litryn_publishing *graph)
{
    litryn_publishing_view view;
    problem *all = problems->data;
    size_t kept = 0;
    const size_t uses = litryn_publishing_get(graph, &view) == LITRYN_OK ? view.use_count : 0;
    for (size_t i = 0; i < problems->length; ++i)
    {
        bool told = false;
        for (size_t k = 0; k < uses && all[i].origin.source_entry && !told; ++k)
        {
            told = view.uses[k].artworks == all[i].origin.source_entry &&
                   litryn_library_module_view(view.uses[k].module).problem.outcome !=
                       LITRYN_LIBRARY_VALID;
        }
        if (!told)
        {
            keep(all, kept++, i);
        }
    }
    problems->length = kept;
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

/* Adds the problems a text's chunks hold (litryn_document_issue), the text `moved` since. */
static litryn_result held_problems(const litryn_text_sequence *text, litryn_text_moved moved,
                                   litryn_vector *out)
{
    const size_t count = litryn_text_sequence_called(text, LITRYN_TEXT_ISSUES);
    litryn_content_cursor at = {0};
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_semantic_issue issue = litryn_document_issue(text, &at, i);
        issue.origin = litryn_text_origin_moved(issue.origin, moved);
        r = litryn_problems_meant(&issue, out);
    }
    return r;
}

litryn_result litryn_document_text_problems(litryn_allocator allocator,
                                            const litryn_document_request *policy,
                                            const litryn_content_document_context *document,
                                            litryn_document_report *report, litryn_vector *out)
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
    if (r != LITRYN_OK || report->outcome != LITRYN_DOCUMENT_EVALUATED)
    {
        return r;
    }
    const size_t count = litryn_document_unknown_count(report->result);
    r = held_problems(litryn_text_itemization_chunks(litryn_content_realization_items(
                          litryn_document_realization(report->result))),
                      (litryn_text_moved){0}, out);
    for (size_t i = count - litryn_document_left_out(report->result); r == LITRYN_OK && i < count;
         ++i)
    {
        const litryn_semantic_issue issue = litryn_document_unknown(report->result, i);
        r = litryn_problems_meant(&issue, out);
    }
    return r;
}

void litryn_document_evaluation_release(litryn_document_report *report)
{
    litryn_document_destroy(report->result);
    report->result = NULL;
    litryn_document_report_release(report);
}

litryn_result litryn_problems_no_text(const litryn_evaluated_view *text, litryn_text_moved moved,
                                      litryn_vector *out)
{
    litryn_evaluated_snapshot view;
    litryn_result r = litryn_evaluated_get(text, &view);
    litryn_evaluated_no_text runs = {.view = &view};
    litryn_text_mapping run;
    for (size_t i = 0; r == LITRYN_OK && litryn_evaluated_no_text_next(&runs, &run, &i);)
    {
        const problem found = left_out(&(litryn_publishing_problem){
            .hint = LITRYN_PUBLISHING_HINT_MALFORMED_TEXT,
            .origin = litryn_text_origin_moved(litryn_evaluated_written(&view, i), moved)});
        r = litryn_vector_push(out, &found, sizeof(found));
    }
    return r;
}

litryn_result litryn_problems_of_text(const litryn_evaluated_view *text, litryn_text_moved moved,
                                      litryn_vector *out)
{
    litryn_evaluated_snapshot view;
    litryn_result r = litryn_evaluated_get(text, &view);
    r = r == LITRYN_OK ? held_problems(view.records.chunks, moved, out) : r;
    return r == LITRYN_OK ? litryn_problems_no_text(text, moved, out) : r;
}

litryn_result litryn_document_no_text(litryn_allocator allocator,
                                      const litryn_document_result *document,
                                      litryn_evaluated_limits limits, litryn_vector *out)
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
    r = litryn_document_preview(allocator, document, NULL, 1, limits, &shown);
    r = r == LITRYN_OK && shown.view
            ? litryn_problems_no_text(shown.view, (litryn_text_moved){0}, out)
            : r;
    litryn_evaluated_destroy(shown.view);
    return r;
}
