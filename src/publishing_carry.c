/* The retained inputs and relocation of the publishing graph. */
#include "library.h"
#include "publishing_internal.h"
#include <stdint.h>
#include <string.h>

/* These arrays belong to the composer and can change on its very next
 * sizing pass. A graph compared after an edit must have its own values. */
#define LAYOUT_INPUTS(VISIT) \
    VISIT(counts, count, unsigned) \
    VISIT(after, after_count, unsigned) \
    VISIT(marks, mark_count, litryn_publishing_page_mark) \
    VISIT(grown, grown_count, int64_t) \
    VISIT(places, place_count, litryn_publishing_text_place) \
    VISIT(anchor_wraps, anchor_wrap_count, litryn_publishing_anchor_wrap)

void litryn_publish_inputs_drop(litryn_publishing *p)
{
#define DROP(field, length, type) \
    if (p->layout.field) \
    { \
        litryn_deallocate(p->allocator, (void *)p->layout.field, p->layout.length * sizeof(type), \
                          _Alignof(type)); \
    }
    LAYOUT_INPUTS(DROP)
#undef DROP
    litryn_vector_destroy(&p->row_places);
    p->layout = (litryn_publishing_occurrences){0};
}

litryn_result litryn_publish_unread_keep(litryn_publishing *p, const litryn_library_book *book)
{
    TRY(litryn_vector_init(&p->unread, p->allocator, sizeof(litryn_library_unread),
                           _Alignof(litryn_library_unread)));
    const size_t count = book ? book->unread.length : 0;
    TRY(count ? litryn_vector_append(&p->unread, book->unread.data, count) : LITRYN_OK);
    litryn_library_unread *held = p->unread.data;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_held_text *text = NULL;
        TRY(litryn_held_names_text(&p->names, &text));
        TRY(litryn_publishing_dependency_hold(text, &held[i].dependency, &held[i].dependency));
    }
    return LITRYN_OK;
}

static bool same_text(const char *a, const char *b)
{
    return !strcmp(a ? a : "", b ? b : "");
}

bool litryn_publish_unread_same(const litryn_publishing *p, const litryn_library_book *book)
{
    const litryn_library_unread *a = p->unread.data;
    const litryn_library_unread *b = book ? book->unread.data : NULL;
    const size_t count = book ? book->unread.length : 0;
    bool same = p->unread.length == count;
    for (size_t i = 0; same && i < count; ++i)
    {
        same = a[i].hint == b[i].hint && a[i].whole.source_entry == b[i].whole.source_entry &&
               same_text(a[i].dependency.path, b[i].dependency.path) &&
               same_text(a[i].dependency.chain, b[i].dependency.chain);
    }
    return same;
}

static bool known_layout(const litryn_publishing_occurrences *a)
{
#define KNOWN(field, length, type) \
    if (a->length && (!a->field || a->length > SIZE_MAX / sizeof(type))) \
    { \
        return false; \
    }
    LAYOUT_INPUTS(KNOWN)
#undef KNOWN
    return true;
}

litryn_result litryn_publish_inputs_keep(litryn_publishing *p, const graph_source *from,
                                         size_t *visited)
{
    if (!p->read || from->pictures || from->module ||
        litryn_publishing_lua_values_misses(from->lua))
    {
        return LITRYN_OK;
    }
    const litryn_publishing_occurrences *a = from->occurrences;
    if (a)
    {
        if (!known_layout(a))
        {
            return LITRYN_OK;
        }
        p->layout.omit_furniture = a->omit_furniture;
#define KEEP(field, length, type) \
    if (a->length) \
    { \
        void *held = NULL; \
        const size_t bytes = a->length * sizeof(type); \
        TRY(litryn_allocate(p->allocator, bytes, _Alignof(type), &held)); \
        memcpy(held, a->field, bytes); \
        p->layout.field = held; \
        p->layout.length = a->length; \
    }
        LAYOUT_INPUTS(KEEP)
#undef KEEP
    }
    TRY(litryn_publish_locations(p, visited));
    p->layout_known = true;
    if (p->has_lua)
    {
        /* Neither owns the other. The graph still exists when compared.
         * A new table at an old address cannot remember building this
         * graph. Adding an answer also ends the match. */
        p->table = (uintptr_t)from->lua;
        if (from->lua)
        {
            from->lua->last_graph = (uintptr_t)p;
            p->answers = from->lua->answered;
        }
    }
    return LITRYN_OK;
}

#undef LAYOUT_INPUTS

static bool layout_equal(const litryn_publishing_occurrences *a,
                         const litryn_publishing_occurrences *b)
{
    const litryn_publishing_occurrences minimum = {0};
    b = b ? b : &minimum;
    if (!known_layout(b) || a->omit_furniture != b->omit_furniture ||
        !litryn_publishing_flows_equal(a, b) || a->grown_count != b->grown_count ||
        (a->grown_count && memcmp(a->grown, b->grown, a->grown_count * sizeof(int64_t))) ||
        a->place_count != b->place_count ||
        !litryn_publishing_text_places_equal(a->places, b->places, a->place_count) ||
        a->anchor_wrap_count != b->anchor_wrap_count)
    {
        return false;
    }
    for (size_t i = 0; i < a->anchor_wrap_count; ++i)
    {
        const litryn_publishing_anchor_wrap *x = a->anchor_wraps + i;
        const litryn_publishing_anchor_wrap *y = b->anchor_wraps + i;
        if (x->story != y->story || x->link != y->link || x->frame != y->frame ||
            x->page != y->page || memcmp(x->box, y->box, sizeof(x->box)) ||
            x->paragraph != y->paragraph || x->at != y->at || x->column != y->column ||
            x->side != y->side || x->pile != y->pile || x->reach != y->reach ||
            x->group != y->group || x->floor != y->floor ||
            !litryn_publishing_wrap_same(&x->wrap, &y->wrap))
        {
            return false;
        }
    }
    return true;
}

/* A value read in a field can be a spelling, not just a number
 * in lua_readings. The session can request stand-ins with a fresh
 * empty table. A build with a miss has to report it again. */
static bool answers_stand(const litryn_publishing *p, const litryn_publishing_lua_values *t)
{
    if (!p->has_lua)
    {
        return true;
    }
    if (p->outside.lua_stands_in != (t && t->stand_ins))
    {
        return false;
    }
    if (t && t->stand_ins && !p->answers && !t->answered)
    {
        return true;
    }
    return p->table == (uintptr_t)t &&
           (!t || (p->answers == t->answered && t->last_graph == (uintptr_t)p));
}

/* Whether `p` was built from the same as `from` gives beside the document's own source. */
static bool inputs_stand(const graph_source *from, const litryn_publishing *p)
{
    return litryn_allocator_same(p->allocator, from->allocator) && !p->borrowed &&
           p->layout_known && !from->pictures && !from->module && p->libraries == from->libraries &&
           litryn_publish_unread_same(p, from->book) &&
           p->outside.files == litryn_library_bank_generation(from->libraries) &&
           answers_stand(p, from->lua) && layout_equal(&p->layout, from->occurrences);
}

/* This graph must be the one holder of its records. A retained report or
 * a view of one text counts as another holder. The call giving the graph
 * also ends its uncounted borrows, including every row of a public view. */
static bool can_take(const graph_source *from, const litryn_publishing *p)
{
    return p && !p->shared && from->derive && from->derive->reading.stands && inputs_stand(from, p);
}

/* A graph stands until an answer its declarations asked for changes. One
 * of this very revision gets one more holder. After an edit only the text
 * chunks have to be ready before we know whether the declarations can
 * stand. The full reading can use those same chunks if any subsequent
 * comparison refuses. */
litryn_result litryn_publish_take(const graph_source *from, graph_builds *b,
                                  litryn_publishing_report *out)
{
    const litryn_publishing *built = from->derive ? from->derive->same : NULL;
    if (built && inputs_stand(from, built))
    {
        *out = (litryn_publishing_report){.outcome = LITRYN_PUBLISHING_READY,
                                          .result =
                                              litryn_publishing_retain((litryn_publishing *)built)};
        litryn_held_text_init(&out->text, from->allocator);
        return LITRYN_OK;
    }
    litryn_publishing *p = from->give ? *from->give : NULL;
    if (!can_take(from, p))
    {
        return LITRYN_OK;
    }
    litryn_publishing draft = {.allocator = from->allocator,
                               .source = from->source,
                               .authored = from->authored,
                               .id = from->id,
                               .revision = litryn_source_revision(from->source),
                               .text_chunks = b->text_chunks};
    litryn_held_names_init(&draft.names, from->allocator);
    collector c;
    collector last;
    litryn_publish_reader(&c, &draft, from, b);
    litryn_publish_reader(&last, p, from, b);
    litryn_result r = litryn_publish_text_chunks(&c, false);
    bool same = false;
    r = r == LITRYN_OK ? litryn_publish_nodes_stand(&c, &last, &same) : r;
    b->text_chunks = draft.text_chunks;
    litryn_held_names_destroy(&draft.names);
    const litryn_authored_followed *reading = &from->derive->reading;
    if (r != LITRYN_OK || !same ||
        !litryn_publish_positions(p, reading, false, &c.report.work.walked))
    {
        if (r == LITRYN_OK)
        {
            litryn_publish_charges(&c, true, out);
        }
        return r;
    }

    /* Everything up to here was a borrow. A failure from now on drops
     * only the graph this call took. No partial result is published. */
    *from->give = NULL;
    litryn_authored_result *read = NULL;
    r = litryn_authored_reads_transfer(p->read, from->authored, reading, &read);
    r = r == LITRYN_OK ? litryn_publish_rows_edited(p, reading) : r;
    if (r == LITRYN_OK && !litryn_publish_positions(p, reading, true, &c.report.work.walked))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r != LITRYN_OK)
    {
        litryn_authored_result_destroy(read);
        litryn_publishing_destroy(p);
        return r;
    }
    litryn_semantic_index old_index = p->semantics;
    litryn_vector old_texts = p->text_chunks;
    litryn_authored_result_destroy(p->read);
    p->read = read;
    p->authored = from->authored;
    p->source = from->source;
    p->revision = draft.revision;
    p->libraries = from->libraries;
    p->text_chunks = b->text_chunks;
    p->holds = litryn_publish_holds(p);
    b->text_chunks = (litryn_vector){0};
    p->semantics = (litryn_semantic_index){0};
    c.model = p;
    r = litryn_semantic_index_init(&p->semantics, p->allocator);
    r = r == LITRYN_OK ? litryn_publish_tables_init(&c, true) : r;
    r = r == LITRYN_OK ? litryn_publish_closes(&c) : r;
    r = r == LITRYN_OK && b->asked_changed ? litryn_publish_asked_lists(&c) : r;
    r = r == LITRYN_OK ? litryn_publish_index(&c) : r;
    if (r == LITRYN_OK && c.report.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publish_collector_destroy(&c);
    litryn_publish_text_chunks_destroy(&old_texts);
    litryn_semantic_index_destroy(&old_index);
    if (r != LITRYN_OK)
    {
        litryn_publishing_destroy(p);
        return r;
    }
    litryn_publish_charges(&c, true, out);
    litryn_held_text_init(&out->text, p->allocator);
    out->result = p;
    return LITRYN_OK;
}
