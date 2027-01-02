#include "language_evaluations.h"
#include "document_preview.h"
#include "document_problems.h"

/* A text and its last evaluation that left anything. */
typedef struct litryn_language_evaluated
{
    const char *id; /* Held; NULL for a repeated text: what it asks of its page no key tells. */
    size_t story;
    litryn_story_evaluation made;
    litryn_story_inputs *inputs; /* What it read beside its key; NULL where there is none. */
    litryn_evaluated_view *view;
} evaluated;

static void let_go(evaluated *t)
{
    litryn_story_evaluation_destroy(&t->made);
    litryn_story_inputs_release(t->inputs);
    litryn_evaluated_destroy(t->view);
}

static void all_destroy(litryn_vector *all)
{
    evaluated *t = all->data;
    for (size_t i = 0; i < all->length; ++i)
    {
        let_go(&t[i]);
    }
    litryn_vector_destroy(all);
}

litryn_result litryn_language_evaluations_init(litryn_language_evaluations *x,
                                               litryn_allocator allocator,
                                               litryn_evaluated_limits limits)
{
    *x = (litryn_language_evaluations){.allocator = allocator, .limits = limits};
    litryn_held_names_init(&x->ids, allocator);
    return litryn_vector_init(&x->all, allocator, sizeof(evaluated), _Alignof(evaluated));
}

void litryn_language_evaluations_destroy(litryn_language_evaluations *x)
{
    all_destroy(&x->all);
    litryn_story_inputs_release(x->inputs);
    litryn_held_names_destroy(&x->ids);
}

/* The texts of a graph, none evaluated. */
static litryn_result list(litryn_language_evaluations *x, const litryn_publishing *graph,
                          litryn_vector *out)
{
    litryn_vector stories;
    litryn_result r = litryn_vector_init(&stories, x->allocator, sizeof(size_t), _Alignof(size_t));
    r = r == LITRYN_OK ? litryn_document_texts(graph, &stories) : r;
    for (size_t i = 0; r == LITRYN_OK && i < stories.length; ++i)
    {
        evaluated one = {.story = ((const size_t *)stories.data)[i]};
        const litryn_publishing_story_view story = litryn_publishing_story_at(graph, one.story);
        r = story.copy.text ? r : litryn_held_names_copy(&x->ids, story.id, &one.id);
        r = r == LITRYN_OK ? litryn_vector_push(out, &one, sizeof(one)) : r;
    }
    litryn_vector_destroy(&stories);
    return r;
}

/* Each text of `now` takes what is left of the one of its id. They are looked for in the order they
 * stood in, which most keep. */
static void find_again(litryn_vector *was, litryn_vector *now)
{
    evaluated *from = was->data;
    evaluated *to = now->data;
    size_t next = 0;
    for (size_t i = 0; i < now->length; ++i)
    {
        size_t passed = to[i].id ? 0 : was->length;
        for (; passed < was->length && from[next].id != to[i].id; ++passed)
        {
            next = next + 1 < was->length ? next + 1 : 0;
        }
        if (passed < was->length)
        {
            const size_t story = to[i].story;
            to[i] = from[next];
            to[i].story = story;
            from[next] = (evaluated){0};
        }
    }
}

litryn_result litryn_language_evaluations_read(litryn_language_evaluations *x,
                                               const litryn_document_request *request)
{
    litryn_publishing_view graph;
    litryn_story_inputs *inputs = NULL;
    litryn_vector now;
    x->count = 0;
    litryn_result r =
        litryn_vector_init(&now, x->allocator, sizeof(evaluated), _Alignof(evaluated));
    r = r == LITRYN_OK ? litryn_publishing_get(request->document.publishing, &graph) : r;
    r = r == LITRYN_OK ? litryn_story_inputs_create(x->allocator, request, &graph, &inputs) : r;
    r = r == LITRYN_OK ? litryn_story_inputs_index(inputs, &request->document) : r;
    r = r == LITRYN_OK ? list(x, request->document.publishing, &now) : r;
    if (r != LITRYN_OK)
    {
        litryn_story_inputs_release(inputs);
        litryn_vector_destroy(&now);
        return r;
    }
    find_again(&x->all, &now);
    all_destroy(&x->all);
    litryn_story_inputs_release(x->inputs);
    x->all = now;
    x->inputs = inputs;
    x->was = NULL;
    x->alike = false;
    ++x->readings;
    evaluated *t = now.data;
    for (size_t i = 0; i < now.length; ++i)
    {
        /* One without the memory for its own copy goes on holding the whole text. */
        (void)litryn_story_key_settle(&t[i].made.key, x->readings, x->allocator);
    }
    x->count = now.length;
    return LITRYN_OK;
}

/* Whether the last evaluation is what one with `key` would be: most were made of one document. */
static bool stands(litryn_language_evaluations *x, const evaluated *t, const litryn_story_key *key)
{
    if (t->inputs != x->was)
    {
        x->was = t->inputs;
        x->alike = litryn_story_inputs_same(t->inputs, x->inputs, &x->same);
    }
    return x->alike && litryn_story_stands(&t->made.key, t->inputs, x->inputs, x->same, key);
}

/* What is left of an evaluation, for the next: nothing where the view of it has no room. `key`
 * becomes its own. */
static litryn_result keep(litryn_language_evaluations *x, const litryn_document_request *request,
                          const litryn_document_result *result, litryn_story_key *key,
                          evaluated *out)
{
    litryn_evaluated_report shown = {0};
    litryn_result r =
        litryn_document_preview(x->allocator, result, request->last, 1, x->limits, &shown);
    if (r != LITRYN_OK || !shown.view)
    {
        return r;
    }
    *out = (evaluated){.view = shown.view,
                       .inputs = litryn_story_inputs_hold(x->inputs),
                       .made = {.key = *key, .start = key->start}};
    *key = (litryn_story_key){0};
    r = litryn_story_key_evaluated(&out->made.key, result);
    return r == LITRYN_OK
               ? litryn_story_evaluation_keep(&out->made, result, request->document.authored)
               : r;
}

/* Evaluates a text, from what its last evaluation left where there is one; what this one leaves
 * takes the place of that. Nothing is left of a repeated text, of a refused one, nor of one an
 * option of a declaration is left out for (litryn_document_left_out). */
static litryn_result evaluate(litryn_language_evaluations *x, evaluated *t,
                              litryn_document_request *request, const litryn_publishing_view *graph,
                              litryn_story_key *key, litryn_document_report *report,
                              litryn_vector *out)
{
    litryn_authored_changes changes;
    litryn_vector renewed;
    litryn_story_from from = {.renewed = &renewed};
    bool shared = false;
    litryn_result r = litryn_authored_changes_init(&changes, x->allocator);
    const litryn_result listed =
        litryn_vector_init(&renewed, x->allocator, sizeof(litryn_u64), _Alignof(litryn_u64));
    r = r == LITRYN_OK ? listed : r;
    r = r == LITRYN_OK
            ? litryn_story_inputs_settled(t->inputs, x->inputs, &shared, &from.settled, &renewed)
            : r;
    if (shared)
    {
        from.evaluation = &t->made;
        from.view = t->view;
        request->document.semantic_last = t->inputs->numbers;
    }
    r = r == LITRYN_OK ? litryn_story_take(request, graph, key, &from, x->allocator, &changes) : r;
    const litryn_content_document_context document = request->document;
    r = r == LITRYN_OK
            ? litryn_document_text_problems(x->allocator, request, &document, report, out)
            : r;
    x->made += r == LITRYN_OK;
    x->whole += r == LITRYN_OK && !litryn_document_driven(report->result);
    evaluated now = {0};
    if (r == LITRYN_OK && report->outcome == LITRYN_DOCUMENT_EVALUATED)
    {
        r = t->id && !litryn_document_left_out(report->result)
                ? keep(x, request, report->result, key, &now)
                : r;
        r = r != LITRYN_OK ? r
            : now.view     ? litryn_problems_no_text(now.view, (litryn_text_moved){0}, out)
                           : litryn_document_no_text(x->allocator, report->result, x->limits, out);
    }
    litryn_authored_changes_destroy(&changes);
    litryn_vector_destroy(&renewed);
    if (r == LITRYN_OK && now.view)
    {
        const evaluated last = *t;
        *t = now;
        t->id = last.id;
        t->story = last.story;
        now = last;
    }
    let_go(&now);
    return r;
}

litryn_result litryn_language_evaluations_find(litryn_language_evaluations *x,
                                               const litryn_document_request *request, size_t at,
                                               litryn_document_report *report, litryn_vector *out)
{
    evaluated *t = (evaluated *)x->all.data + at;
    litryn_document_request of = *request;
    litryn_publishing_view graph;
    litryn_story_key key = {0};
    *report = (litryn_document_report){0};
    of.document.story = t->story;
    litryn_result r = litryn_publishing_get(of.document.publishing, &graph);
    r = r == LITRYN_OK ? litryn_story_key_make(x->allocator, &of, &graph, t->story, &key) : r;
    if (r == LITRYN_OK && stands(x, t, &key))
    {
        /* All that is wrong with a single text lies in its declaration, so it moved as that did. */
        const litryn_text_moved moved = {.entry = litryn_publishing_story_at(graph.order, t->story)
                                                      .definition->declaration.source_entry,
                                         .by = (litryn_i64)key.start - (litryn_i64)t->made.start};
        litryn_story_key_follow(&t->made.key, &key);
        litryn_story_inputs_release(t->inputs);
        t->inputs = litryn_story_inputs_hold(x->inputs);
        r = litryn_problems_of_text(t->view, moved, out);
    }
    else if (r == LITRYN_OK)
    {
        r = evaluate(x, t, &of, &graph, &key, report, out);
    }
    litryn_story_key_destroy(&key);
    return r;
}
