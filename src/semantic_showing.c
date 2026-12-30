#include "semantic_showing.h"
#include <stdlib.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

typedef enum record_kind
{
    RECORD_ENTRY,
    RECORD_ISSUE,
    RECORD_REFERENCE,
    RECORD_EMPTY,
    RECORD_BYLINE
} record_kind;

/* A record the item as written has of a node: number `at` of its kind. */
typedef struct written_record
{
    litryn_authored_handle node;
    record_kind kind;
    bool shown;
    size_t at;
} written_record;

/* The mark of a note shown: its name, or that it stands in a node in error, whose body no walk
 * enters. */
typedef struct shown_mark
{
    litryn_semantic_made made;
    bool error;
} shown_mark;

struct litryn_semantic_showing
{
    litryn_allocator allocator;
    const litryn_authored_result *authored;
    const litryn_semantic_facts *written; /* Held. */
    litryn_authored_origin item;          /* Where it is written. */
    litryn_semantic_gathering to;         /* What is shown. */
    litryn_vector given;                  /* written_record, by node. */
    litryn_vector landed; /* size_t: where each entry written came to stand, SIZE_MAX not shown. */
    litryn_vector marks;  /* shown_mark, of each note. */
    size_t body;          /* The note whose body is being shown, SIZE_MAX for none, */
    size_t next;          /* and the first whose body is still to come. */
    bool untold;          /* What is shown is the body of a note no entry tells of. */
    bool error;           /* What is shown stands in a node in error. */
};

static int by_node(const void *a, const void *b)
{
    const written_record *x = a;
    const written_record *y = b;
    return x->node.index != y->node.index ? (x->node.index > y->node.index ? 1 : -1)
           : x->kind != y->kind           ? (x->kind > y->kind ? 1 : -1)
                                          : (x->at > y->at) - (x->at < y->at);
}

/* The records of the item as written, each under its node. */
static litryn_result give(litryn_semantic_showing *x)
{
    const litryn_semantic_facts *f = x->written;
#define GIVE(list, record) \
    for (size_t i = 0; i < f->all.list; ++i) \
    { \
        const written_record g = {.node = f->list[i].node, .kind = (record), .at = i}; \
        TRY(litryn_vector_append(&x->given, &g, 1)); \
    }
    GIVE(entries, RECORD_ENTRY)
    GIVE(issues, RECORD_ISSUE)
    GIVE(references, RECORD_REFERENCE)
    GIVE(empty_bodies, RECORD_EMPTY)
    GIVE(bylines, RECORD_BYLINE)
#undef GIVE
    const size_t nowhere = SIZE_MAX;
    for (size_t i = 0; i < f->all.entries; ++i)
    {
        TRY(litryn_vector_append(&x->landed, &nowhere, 1));
    }
    return LITRYN_OK;
}

static litryn_result begin(litryn_semantic_showing *x, litryn_authored_handle item)
{
    const litryn_allocator a = x->allocator;
    TRY(litryn_vector_init(&x->given, a, sizeof(written_record), _Alignof(written_record)));
    TRY(litryn_vector_init(&x->landed, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->marks, a, sizeof(shown_mark), _Alignof(shown_mark)));
    TRY(litryn_semantic_gathering_init(&x->to, a));
    x->to.listed = x->written->listed;
    TRY(litryn_authored_result_whole(x->authored, item, &x->item));
    TRY(give(x));
    if (x->given.length > 1)
    {
        qsort(x->given.data, x->given.length, sizeof(written_record), by_node);
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_showing_create(litryn_allocator a,
                                             const litryn_authored_result *authored,
                                             const litryn_semantic_part *part,
                                             litryn_semantic_showing **out)
{
    void *memory = NULL;
    TRY(litryn_allocate(a, sizeof(litryn_semantic_showing), _Alignof(litryn_semantic_showing),
                        &memory));
    litryn_semantic_showing *x = memory;
    *x = (litryn_semantic_showing){
        .allocator = a, .authored = authored, .written = part->facts, .body = SIZE_MAX};
    litryn_semantic_facts_hold(x->written);
    const litryn_result r = begin(x, part->item);
    if (r != LITRYN_OK)
    {
        litryn_semantic_showing_destroy(x);
        return r;
    }
    *out = x;
    return LITRYN_OK;
}

void litryn_semantic_showing_destroy(litryn_semantic_showing *x)
{
    if (x)
    {
        litryn_semantic_facts_drop(x->written);
        litryn_semantic_gathering_destroy(&x->to);
        litryn_vector_destroy(&x->given);
        litryn_vector_destroy(&x->landed);
        litryn_vector_destroy(&x->marks);
        litryn_deallocate(x->allocator, x, sizeof(*x), _Alignof(litryn_semantic_showing));
    }
}

/* Records the note whose mark is `e`, which stands at `at`, named `made`. */
static litryn_result show_note(litryn_semantic_showing *x, const litryn_semantic_entry *e,
                               size_t at, litryn_semantic_made made)
{
    const shown_mark mark = {.made = made, .error = x->error};
    TRY(litryn_vector_append(&x->marks, &mark, 1));
    return litryn_semantic_gather_note(&x->to, e->node, at, e->level == 1);
}

/* An entry appended to those shown; an \\endnotes of the item's own collects there. */
static litryn_result append_entry(litryn_semantic_showing *x, const litryn_semantic_entry *e)
{
    TRY(litryn_vector_append(&x->to.entries, e, 1));
    return e->kind == LITRYN_SEMANTIC_ENDNOTES && !x->to.bodies
               ? litryn_semantic_gather_collector(&x->to)
               : LITRYN_OK;
}

/* Whether the entry that came to stand at `at` stands with those now shown, all of them the item's
 * own or all its notes' bodies'. */
static bool beside(const litryn_semantic_showing *x, size_t at)
{
    return at != SIZE_MAX && (!x->to.bodies || at >= x->to.item.entries);
}

/* Entry `g` of the item as written stands here, for a note's mark perhaps again. An item's parent
 * is one that stands with it. */
static litryn_result show_written(litryn_semantic_showing *x, const written_record *g,
                                  litryn_semantic_made made)
{
    litryn_semantic_entry e = x->written->entries[g->at];
    size_t *landed = x->landed.data;
    if (!g->shown)
    {
        landed[g->at] = x->to.entries.length;
        if (e.kind == LITRYN_SEMANTIC_ITEM && e.parent != SIZE_MAX)
        {
            e.parent = beside(x, landed[e.parent]) ? landed[e.parent] : SIZE_MAX;
        }
        TRY(append_entry(x, &e));
    }
    return e.kind == LITRYN_SEMANTIC_NOTE ? show_note(x, &e, landed[g->at], made) : LITRYN_OK;
}

static litryn_result show_record(litryn_semantic_showing *x, written_record *g,
                                 litryn_semantic_made made)
{
    const litryn_semantic_facts *f = x->written;
    const bool again = g->shown;
    if (g->kind == RECORD_ENTRY)
    {
        TRY(show_written(x, g, made));
    }
    g->shown = true;
    if (again)
    {
        return LITRYN_OK;
    }
    switch (g->kind)
    {
        case RECORD_ISSUE:
            return litryn_vector_append(&x->to.issues, f->issues + g->at, 1);
        case RECORD_REFERENCE:
            return litryn_vector_append(&x->to.references, f->references + g->at, 1);
        case RECORD_EMPTY:
            return litryn_vector_append(&x->to.empty_bodies, f->empty_bodies + g->at, 1);
        case RECORD_BYLINE:
            return litryn_vector_append(&x->to.bylines, f->bylines + g->at, 1);
        case RECORD_ENTRY:
        default:
            return LITRYN_OK;
    }
}

litryn_result litryn_semantic_show_node(litryn_semantic_showing *x, litryn_authored_handle node,
                                        litryn_semantic_made made)
{
    written_record *g = x->given.data;
    size_t low = 0;
    size_t high = x->untold ? 0 : x->given.length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const bool before = g[mid].node.index < node.index;
        low = before ? mid + 1 : low;
        high = before ? high : mid;
    }
    for (; !x->untold && low < x->given.length && g[low].node.index == node.index; ++low)
    {
        TRY(show_record(x, g + low, made));
    }
    return LITRYN_OK;
}

static litryn_result show_inputs(litryn_semantic_showing *x, litryn_authored_handle node,
                                 unsigned depth);

/* `node` shown, and what is written in it, as far as a reading goes: a call's body is the call's
 * to show, and a note's comes after (litryn_semantic_showing_finish). */
static litryn_result show_within(litryn_semantic_showing *x, litryn_authored_handle node,
                                 unsigned depth)
{
    litryn_authored_node_info info;
    litryn_authored_construct_info construct = {.core_form = LITRYN_AUTHORED_CORE_DOCUMENT};
    TRY(litryn_authored_result_node(x->authored, node, &info));
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_authored_result_construct(x->authored, node, &construct));
    }
    if (construct.core_form == LITRYN_AUTHORED_CORE_NONE)
    {
        return LITRYN_OK;
    }
    TRY(litryn_semantic_show_node(x, node, litryn_semantic_unmade()));
    return litryn_authored_core_note(construct.core_form) ? LITRYN_OK : show_inputs(x, node, depth);
}

static litryn_result show_inputs(litryn_semantic_showing *x, litryn_authored_handle node,
                                 unsigned depth)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(x->authored, node, &info));
    for (size_t i = 0; depth < LITRYN_SEMANTIC_MAX_DEPTH && i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(x->authored, node, i, &child));
        TRY(show_within(x, child, depth + 1));
    }
    for (size_t i = 0; depth < LITRYN_SEMANTIC_MAX_DEPTH && i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(x->authored, node, i, &entry));
        TRY(entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT
                ? show_within(x, entry.target, depth + 1)
                : LITRYN_OK);
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_show_error(litryn_semantic_showing *x, litryn_authored_handle node)
{
    x->error = true;
    const litryn_result r = show_within(x, node, 0);
    x->error = false;
    return r;
}

/* The body being shown ends. */
static litryn_result body_end(litryn_semantic_showing *x)
{
    if (x->body != SIZE_MAX)
    {
        litryn_semantic_note *notes = x->to.notes.data;
        TRY(litryn_semantic_gathered(&x->to, &notes[x->body].end));
        x->body = SIZE_MAX;
    }
    return LITRYN_OK;
}

/* Note `k`'s begins. */
static litryn_result body_begin(litryn_semantic_showing *x, size_t k)
{
    TRY(body_end(x));
    TRY(litryn_semantic_gather_bodies(&x->to));
    litryn_semantic_note *notes = x->to.notes.data;
    TRY(litryn_semantic_gathered(&x->to, &notes[k].first));
    x->untold = false;
    x->body = k;
    return LITRYN_OK;
}

litryn_result litryn_semantic_show_body(litryn_semantic_showing *x, litryn_authored_handle node,
                                        litryn_semantic_made made)
{
    const litryn_semantic_note *notes = x->to.notes.data;
    const shown_mark *marks = x->marks.data;
    size_t k = x->next;
    while (k < x->to.notes.length &&
           (marks[k].error || notes[k].node.index != node.index ||
            marks[k].made.call.index != made.call.index || marks[k].made.place != made.mark))
    {
        ++k;
    }
    if (k < x->to.notes.length)
    {
        x->next = k + 1;
        return body_begin(x, k);
    }
    /* A mark too deep in the text has no entry (LITRYN_SEMANTIC_MAX_DEPTH), nor has its body. */
    x->untold = true;
    return body_end(x);
}

size_t litryn_semantic_shown_entries(const litryn_semantic_showing *x)
{
    return x->to.entries.length;
}

void litryn_semantic_show_nested(litryn_semantic_showing *x, size_t at, unsigned level,
                                 size_t parent)
{
    litryn_semantic_entry *e = (litryn_semantic_entry *)x->to.entries.data + at;
    e->level = level;
    e->parent = beside(x, parent) ? parent : SIZE_MAX;
    e->number = e->numbered ? e->number : litryn_semantic_list_bullet(level);
}

litryn_result litryn_semantic_show_entry(litryn_semantic_showing *x, const litryn_semantic_entry *e)
{
    if (x->untold)
    {
        return LITRYN_OK;
    }
    litryn_semantic_entry entry = *e;
    entry.parent = beside(x, e->parent) ? e->parent : SIZE_MAX;
    entry.in_item = litryn_semantic_in_item(e->in_item, x->item);
    entry.label_in_item = litryn_semantic_in_item(e->label_in_item, x->item);
    entry.text_in_item = litryn_semantic_in_item(e->text_in_item, x->item);
    const size_t at = x->to.entries.length;
    TRY(append_entry(x, &entry));
    return e->kind == LITRYN_SEMANTIC_NOTE ? show_note(x, e, at, e->made) : LITRYN_OK;
}

litryn_result litryn_semantic_show_reference(litryn_semantic_showing *x,
                                             const litryn_semantic_reference *r)
{
    litryn_semantic_reference reference = *r;
    reference.in_item = litryn_semantic_in_item(r->in_item, x->item);
    reference.target_in_item = litryn_semantic_in_item(r->target_in_item, x->item);
    return x->untold ? LITRYN_OK : litryn_vector_append(&x->to.references, &reference, 1);
}

litryn_result litryn_semantic_show_drawing(litryn_semantic_showing *x,
                                           const litryn_semantic_drawing *d)
{
    litryn_semantic_drawing drawing = *d;
    drawing.in_item = litryn_semantic_in_item(d->in_item, x->item);
    return litryn_vector_append(&x->to.drawn, &drawing, 1);
}

litryn_result litryn_semantic_show_stopped(litryn_semantic_showing *x,
                                           const litryn_semantic_stopped *s)
{
    litryn_semantic_stopped stopped = *s;
    TRY(litryn_held_text_copy(&x->to.text, s->command, &stopped.command));
    TRY(s->words ? litryn_held_text_copy(&x->to.text, s->words, &stopped.words) : LITRYN_OK);
    return litryn_vector_append(&x->to.stopped, &stopped, 1);
}

litryn_result litryn_semantic_show_hold(litryn_semantic_showing *x, const void *bytes,
                                        size_t length, const char **out)
{
    return litryn_held_text_hold(&x->to.text, bytes, length, out);
}

litryn_result litryn_semantic_showing_finish(litryn_semantic_showing *x,
                                             const litryn_semantic_facts **out)
{
    /* The bodies of the notes in error, which may have such notes in them. */
    x->error = true;
    for (size_t k = 0; k < x->to.notes.length; ++k)
    {
        if (((const shown_mark *)x->marks.data)[k].error)
        {
            TRY(body_begin(x, k));
            TRY(show_inputs(x, ((const litryn_semantic_note *)x->to.notes.data)[k].node, 0));
        }
    }
    TRY(body_end(x));
    return litryn_semantic_gathering_seal(&x->to, true, out);
}
