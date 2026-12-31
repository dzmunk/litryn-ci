/* What one stretch of a text gives a semantic index (litryn_semantic_facts): its records gathered,
 * a list of each kind, then one immutable piece of memory that every index of a text holding the
 * item shares. */
#include "record_room.h"
#include "semantic_index.h"
#include <stddef.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The lists, in the order they lie in the facts' memory; the names are after them. */
enum
{
    LIST_ENTRIES,
    LIST_ISSUES,
    LIST_REFERENCES,
    LIST_EMPTY_BODIES,
    LIST_BYLINES,
    LIST_CALLS,
    LIST_NOTES,
    LIST_COLLECTS,
    LIST_DRAWN,
    LIST_STOPPED,
    LISTS
};

litryn_semantic_standing litryn_semantic_own_standing(void)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    return (litryn_semantic_standing){.depth = 1, .item = none, .figure = none, .picture = none};
}

static litryn_semantic_stretch no_stretch(void)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    const litryn_semantic_standing own = litryn_semantic_own_standing();
    return (litryn_semantic_stretch){.unit = {.item = none, .at = own},
                                     .after = none,
                                     .inner = none,
                                     .within = own,
                                     .item = none};
}

litryn_result litryn_semantic_gathering_init(litryn_semantic_gathering *g, litryn_allocator a)
{
    *g = (litryn_semantic_gathering){.allocator = a, .of = no_stretch()};
    litryn_held_text_init(&g->text, a);
#define INIT(list, type) TRY(litryn_vector_init(&g->list, a, sizeof(type), _Alignof(type)))
    INIT(entries, litryn_semantic_entry);
    INIT(issues, litryn_semantic_found);
    INIT(references, litryn_semantic_reference);
    INIT(empty_bodies, litryn_semantic_empty);
    INIT(bylines, litryn_semantic_byline);
    INIT(calls, litryn_semantic_call);
    INIT(notes, litryn_semantic_note);
    INIT(collects, litryn_semantic_mark);
    INIT(drawn, litryn_semantic_drawing);
    INIT(stopped, litryn_semantic_stopped);
#undef INIT
    return LITRYN_OK;
}

/* The lists, in their order. */
#define LISTS_OF(g) \
    {[LIST_ENTRIES] = &(g)->entries,       [LIST_ISSUES] = &(g)->issues, \
     [LIST_REFERENCES] = &(g)->references, [LIST_EMPTY_BODIES] = &(g)->empty_bodies, \
     [LIST_BYLINES] = &(g)->bylines,       [LIST_CALLS] = &(g)->calls, \
     [LIST_NOTES] = &(g)->notes,           [LIST_COLLECTS] = &(g)->collects, \
     [LIST_DRAWN] = &(g)->drawn,           [LIST_STOPPED] = &(g)->stopped}

void litryn_semantic_gathering_destroy(litryn_semantic_gathering *g)
{
    litryn_vector *const all[LISTS] = LISTS_OF(g);
    for (size_t k = 0; k < LISTS; ++k)
    {
        litryn_vector_destroy(all[k]);
    }
    litryn_held_text_destroy(&g->text);
}

void litryn_semantic_gathering_clear(litryn_semantic_gathering *g)
{
    litryn_vector *const all[LISTS] = LISTS_OF(g);
    for (size_t k = 0; k < LISTS; ++k)
    {
        all[k]->length = 0;
    }
    g->item = (litryn_semantic_mark){0};
    g->bodies = g->deep = g->refers = false;
    g->of = no_stretch();
}

static bool counted(const litryn_vector *list, litryn_u32 *out)
{
    *out = (litryn_u32)list->length;
    return list->length <= UINT32_MAX;
}

litryn_result litryn_semantic_gathered(const litryn_semantic_gathering *g,
                                       litryn_semantic_mark *out)
{
    litryn_semantic_mark at = {0};
    const bool fits = counted(&g->entries, &at.entries) && counted(&g->issues, &at.issues) &&
                      counted(&g->references, &at.references) &&
                      counted(&g->empty_bodies, &at.empty_bodies) &&
                      counted(&g->bylines, &at.bylines) && counted(&g->calls, &at.calls);
    if (!fits)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *out = at;
    return LITRYN_OK;
}

litryn_result litryn_semantic_gather_note(litryn_semantic_gathering *g, litryn_authored_handle node,
                                          size_t entry, bool footnote)
{
    const bool begun = entry == SIZE_MAX;
    if (g->collects.length > UINT32_MAX || (!begun && entry > UINT32_MAX))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const litryn_semantic_note note = {.node = node,
                                       .part = (litryn_u32)g->collects.length,
                                       .entry = begun ? 0 : (litryn_u32)entry,
                                       .footnote = footnote,
                                       .begun = begun};
    return litryn_vector_append(&g->notes, &note, 1);
}

litryn_result litryn_semantic_gather_collector(litryn_semantic_gathering *g)
{
    litryn_semantic_mark at;
    TRY(litryn_semantic_gathered(g, &at));
    return litryn_vector_append(&g->collects, &at, 1);
}

litryn_result litryn_semantic_gather_bodies(litryn_semantic_gathering *g)
{
    if (!g->bodies)
    {
        TRY(litryn_semantic_gathered(g, &g->item));
        g->bodies = true;
    }
    return LITRYN_OK;
}

static bool add(litryn_u32 *at, litryn_u32 more)
{
    *at += more;
    return *at >= more;
}

/* `at`, counted past `by`. False where that is past what a mark counts. */
static bool mark_move(litryn_semantic_mark *at, const litryn_semantic_mark *by)
{
    const bool texts = add(&at->entries, by->entries) && add(&at->references, by->references) &&
                       add(&at->calls, by->calls);
    return texts && add(&at->issues, by->issues) && add(&at->empty_bodies, by->empty_bodies) &&
           add(&at->bylines, by->bylines);
}

litryn_result litryn_semantic_gathering_join(litryn_semantic_gathering *own,
                                             litryn_semantic_gathering *bodies)
{
    TRY(litryn_semantic_gather_bodies(own));
    bool fits = true;
    litryn_semantic_note *notes = own->notes.data;
    for (size_t i = 0; i < own->notes.length; ++i)
    {
        fits =
            fits && mark_move(&notes[i].first, &own->item) && mark_move(&notes[i].end, &own->item);
    }
    litryn_semantic_entry *entries = bodies->entries.data;
    for (size_t i = 0; i < bodies->entries.length; ++i)
    {
        entries[i].parent += entries[i].parent == SIZE_MAX ? 0 : own->item.entries;
    }
    litryn_semantic_call *calls = bodies->calls.data;
    for (size_t i = 0; i < bodies->calls.length; ++i)
    {
        fits =
            fits && mark_move(&calls[i].first, &own->item) && mark_move(&calls[i].end, &own->item);
    }
    litryn_vector *const to[LISTS] = LISTS_OF(own);
    litryn_vector *const from[LISTS] = LISTS_OF(bodies);
    for (size_t k = 0; fits && k < LISTS; ++k)
    {
        TRY(from[k]->length ? litryn_vector_append(to[k], from[k]->data, from[k]->length)
                            : LITRYN_OK);
    }
    own->deep |= bodies->deep;
    own->refers |= bodies->refers;
    litryn_semantic_gathering_clear(bodies);
    return fits ? LITRYN_OK : LITRYN_ERROR_OVERFLOW;
}

/* The names of some records laid one after another from `to` on, `used` bytes of them so far; only
 * counted while `to` is null. */
typedef struct name_room
{
    char *to;
    size_t used;
    bool fits;
} name_room;

/* `*name`, of `length` bytes, laid down NUL-ended and named there. */
static void lay(name_room *n, const char **name, size_t length)
{
    n->fits = n->fits && length < SIZE_MAX - n->used;
    if (!length || !n->fits)
    {
        *name = n->to && *name ? "" : *name;
        return;
    }
    if (n->to)
    {
        char *at = n->to + n->used;
        memcpy(at, *name, length);
        at[length] = '\0';
        *name = at;
    }
    n->used += length + 1;
}

/* A name laid down, or the one laid for the record before where it is the same: a list's items
 * share its style. */
static void lay_name(name_room *n, const char **name, const char *before)
{
    if (before && *name && !strcmp(before, *name))
    {
        *name = n->to ? before : *name;
        return;
    }
    lay(n, name, *name ? strlen(*name) : 0);
}

static void lay_format(name_room *n, litryn_semantic_numbering *format,
                       const litryn_semantic_numbering *before)
{
    if (before && format->length && before->length == format->length &&
        !memcmp(before->format, format->format, format->length))
    {
        format->format = n->to ? before->format : format->format;
        return;
    }
    lay(n, &format->format, format->length);
}

/* The names of the records, and of what a list gives its items. */
static void lay_names(void *const list[LISTS], const size_t count[LISTS],
                      litryn_semantic_list *given, name_room *n)
{
    lay_name(n, &given->style, NULL);
    lay_format(n, &given->numbering, NULL);
    litryn_semantic_entry *entries = list[LIST_ENTRIES];
    for (size_t i = 0; i < count[LIST_ENTRIES]; ++i)
    {
        litryn_semantic_entry *e = entries + i;
        const litryn_semantic_entry *before = i ? e - 1 : NULL;
        lay_name(n, &e->label, before ? before->label : NULL);
        lay_name(n, &e->number, before ? before->number : NULL);
        lay_name(n, &e->style, before ? before->style : NULL);
        lay_name(n, &e->title, before ? before->title : NULL);
        lay_name(n, &e->figure_kind, before ? before->figure_kind : NULL);
        lay_format(n, &e->numbering, before ? &before->numbering : NULL);
    }
    litryn_semantic_found *issues = list[LIST_ISSUES];
    for (size_t i = 0; i < count[LIST_ISSUES]; ++i)
    {
        lay_name(n, &issues[i].issue.label, i ? issues[i - 1].issue.label : NULL);
    }
    litryn_semantic_reference *references = list[LIST_REFERENCES];
    for (size_t i = 0; i < count[LIST_REFERENCES]; ++i)
    {
        lay_name(n, &references[i].label, i ? references[i - 1].label : NULL);
    }
    litryn_semantic_byline *bylines = list[LIST_BYLINES];
    for (size_t i = 0; i < count[LIST_BYLINES]; ++i)
    {
        lay_name(n, &bylines[i].text, i ? bylines[i - 1].text : NULL);
    }
    litryn_semantic_call *calls = list[LIST_CALLS];
    for (size_t i = 0; i < count[LIST_CALLS]; ++i)
    {
        lay_name(n, &calls[i].name, i ? calls[i - 1].name : NULL);
    }
    litryn_semantic_drawing *drawn = list[LIST_DRAWN];
    for (size_t i = 0; i < count[LIST_DRAWN]; ++i)
    {
        const char *spelling = (const char *)drawn[i].spelling;
        lay(n, &spelling, drawn[i].length);
        drawn[i].spelling = (const unsigned char *)spelling;
    }
    litryn_semantic_stopped *stopped = list[LIST_STOPPED];
    for (size_t i = 0; i < count[LIST_STOPPED]; ++i)
    {
        lay_name(n, &stopped[i].command, i ? stopped[i - 1].command : NULL);
        lay_name(n, &stopped[i].words, i ? stopped[i - 1].words : NULL);
    }
}

/* Where each list goes, the names after them, and all of it. */
typedef struct facts_layout
{
    size_t at[LISTS], names, bytes;
} facts_layout;

static litryn_result layout_of(const litryn_vector *const from[LISTS], litryn_semantic_list given,
                               facts_layout *out)
{
    void *list[LISTS];
    size_t count[LISTS];
    bool fits = true;
    out->bytes = sizeof(litryn_semantic_facts);
    for (size_t k = 0; k < LISTS; ++k)
    {
        list[k] = from[k]->data;
        count[k] = from[k]->length;
        fits = fits && count[k] <= UINT32_MAX;
        out->at[k] = litryn_record_room(&out->bytes, count[k], from[k]->element_size,
                                        from[k]->alignment, &fits);
    }
    name_room names = {.fits = true};
    lay_names(list, count, &given, &names);
    fits = fits && names.fits;
    out->names = litryn_record_room(&out->bytes, names.used, 1, 1, &fits);
    return fits ? LITRYN_OK : LITRYN_ERROR_OVERFLOW;
}

litryn_result litryn_semantic_gathering_seal(const litryn_semantic_gathering *g,
                                             const litryn_semantic_facts *written,
                                             const litryn_semantic_facts **out)
{
    const litryn_vector *const from[LISTS] = LISTS_OF(g);
    litryn_semantic_mark all;
    facts_layout l;
    TRY(litryn_semantic_gathered(g, &all));
    TRY(layout_of(from, g->of.list, &l));
    void *memory = NULL;
    TRY(litryn_allocate(g->allocator, l.bytes, _Alignof(max_align_t), &memory));
    unsigned char *base = memory;
    void *list[LISTS];
    size_t count[LISTS];
    for (size_t k = 0; k < LISTS; ++k)
    {
        list[k] = base + l.at[k];
        count[k] = from[k]->length;
        if (count[k])
        {
            memcpy(list[k], from[k]->data, count[k] * from[k]->element_size);
        }
    }
    name_room names = {.to = (char *)base + l.names, .fits = true};
    litryn_semantic_stretch of = g->of;
    lay_names(list, count, &of.list, &names);
    litryn_semantic_facts *f = memory;
    *f = (litryn_semantic_facts){.allocator = g->allocator,
                                 .holders = 1,
                                 .bytes = l.bytes,
                                 .of = of,
                                 .entries = list[LIST_ENTRIES],
                                 .issues = list[LIST_ISSUES],
                                 .references = list[LIST_REFERENCES],
                                 .empty_bodies = list[LIST_EMPTY_BODIES],
                                 .bylines = list[LIST_BYLINES],
                                 .calls = list[LIST_CALLS],
                                 .notes = list[LIST_NOTES],
                                 .collects = list[LIST_COLLECTS],
                                 .drawn = list[LIST_DRAWN],
                                 .stopped = list[LIST_STOPPED],
                                 .item = g->bodies ? g->item : all,
                                 .all = all,
                                 .note_count = (litryn_u32)count[LIST_NOTES],
                                 .collect_count = (litryn_u32)count[LIST_COLLECTS],
                                 .drawn_count = (litryn_u32)count[LIST_DRAWN],
                                 .stopped_count = (litryn_u32)count[LIST_STOPPED],
                                 .written = written,
                                 .deep = g->deep,
                                 .refers = g->refers};
    if (written)
    {
        litryn_semantic_facts_hold(written);
    }
    *out = f;
    return LITRYN_OK;
}

void litryn_semantic_facts_hold(const litryn_semantic_facts *f)
{
    ++((litryn_semantic_facts *)f)->holders;
}

void litryn_semantic_facts_drop(const litryn_semantic_facts *f)
{
    litryn_semantic_facts *held = (litryn_semantic_facts *)f;
    while (held && !--held->holders)
    {
        litryn_semantic_facts *const written = (litryn_semantic_facts *)held->written;
        litryn_deallocate(held->allocator, held, held->bytes, _Alignof(max_align_t));
        held = written;
    }
}

void litryn_semantic_facts_drop_all(litryn_vector *facts)
{
    const litryn_semantic_facts *const *all = facts->data;
    for (size_t i = 0; i < facts->length; ++i)
    {
        litryn_semantic_facts_drop(all[i]);
    }
    facts->length = 0;
}

static bool same_name(const char *a, const char *b)
{
    return !strcmp(a ? a : "", b ? b : "");
}

static bool same_node(litryn_authored_handle a, litryn_authored_handle b)
{
    return litryn_authored_handle_equal(a, b);
}

static bool origin_same(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.source_entry == b.source_entry && a.start == b.start && a.length == b.length &&
           a.role == b.role && a.occurrence == b.occurrence;
}

static bool numbering_same(const litryn_semantic_numbering *a, const litryn_semantic_numbering *b)
{
    return a->style == b->style && a->reset == b->reset && a->length == b->length &&
           (!a->length || !memcmp(a->format, b->format, a->length));
}

static bool mark_same(litryn_semantic_mark a, litryn_semantic_mark b)
{
    return a.entries == b.entries && a.issues == b.issues && a.references == b.references &&
           a.empty_bodies == b.empty_bodies && a.bylines == b.bylines && a.calls == b.calls;
}

static bool entry_same(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return a->kind == b->kind && same_node(a->node, b->node) &&
           origin_same(a->in_item, b->in_item) && origin_same(a->label_in_item, b->label_in_item) &&
           origin_same(a->text_in_item, b->text_in_item) && a->level == b->level &&
           a->numbered == b->numbered && a->listed == b->listed &&
           a->pictureless == b->pictureless && a->awaits == b->awaits && a->start == b->start &&
           a->value == b->value && a->parent == b->parent && a->owner == b->owner &&
           a->generated == b->generated && litryn_semantic_same_made(a->made, b->made) &&
           numbering_same(&a->numbering, &b->numbering) && same_name(a->label, b->label) &&
           same_name(a->number, b->number) && same_name(a->style, b->style) &&
           same_name(a->title, b->title) && same_name(a->figure_kind, b->figure_kind);
}

static bool issue_same(const litryn_semantic_found *a, const litryn_semantic_found *b)
{
    return same_node(a->node, b->node) && a->issue.kind == b->issue.kind &&
           a->issue.code == b->issue.code && origin_same(a->issue.origin, b->issue.origin) &&
           same_name(a->issue.label, b->issue.label);
}

static bool reference_same(const litryn_semantic_reference *a, const litryn_semantic_reference *b)
{
    return same_node(a->node, b->node) && origin_same(a->in_item, b->in_item) &&
           origin_same(a->target_in_item, b->target_in_item) && a->generated == b->generated &&
           a->link == b->link && a->url == b->url && a->numbered == b->numbered &&
           a->titled == b->titled && same_name(a->label, b->label);
}

static bool empty_same(const litryn_semantic_empty *a, const litryn_semantic_empty *b)
{
    return same_node(a->node, b->node) && origin_same(a->in_item, b->in_item);
}

static bool byline_same(const litryn_semantic_byline *a, const litryn_semantic_byline *b)
{
    return same_node(a->node, b->node) && a->author == b->author && same_name(a->text, b->text);
}

static bool call_same(const litryn_semantic_call *a, const litryn_semantic_call *b)
{
    return same_name(a->name, b->name) && mark_same(a->first, b->first) &&
           mark_same(a->end, b->end);
}

static bool note_same(const litryn_semantic_note *a, const litryn_semantic_note *b)
{
    return same_node(a->node, b->node) && a->part == b->part && a->entry == b->entry &&
           a->footnote == b->footnote && a->begun == b->begun && mark_same(a->first, b->first) &&
           mark_same(a->end, b->end);
}

static bool drawing_same(const litryn_semantic_drawing *a, const litryn_semantic_drawing *b)
{
    return a->length == b->length && (!a->length || !memcmp(a->spelling, b->spelling, a->length)) &&
           origin_same(a->in_item, b->in_item) && a->in_text == b->in_text;
}

static bool stopped_same(const litryn_semantic_stopped *a, const litryn_semantic_stopped *b)
{
    return same_node(a->call, b->call) && !a->words == !b->words &&
           same_name(a->command, b->command) && same_name(a->words, b->words);
}

bool litryn_semantic_same_list(const litryn_semantic_list *a, const litryn_semantic_list *b)
{
    return a->numbered == b->numbered && a->start == b->start &&
           numbering_same(&a->numbering, &b->numbering) && same_name(a->style, b->style);
}

bool litryn_semantic_same_standing(const litryn_semantic_standing *a,
                                   const litryn_semantic_standing *b)
{
    return a->depth == b->depth && a->lists == b->lists && a->listed == b->listed &&
           a->note == b->note && a->footnote == b->footnote && a->unread == b->unread &&
           a->bytes == b->bytes && same_node(a->item, b->item) && same_node(a->figure, b->figure) &&
           same_node(a->picture, b->picture);
}

static bool stretch_same(const litryn_semantic_stretch *a, const litryn_semantic_stretch *b)
{
    return same_node(a->unit.item, b->unit.item) &&
           litryn_semantic_same_standing(&a->unit.at, &b->unit.at) &&
           same_node(a->after, b->after) && same_node(a->inner, b->inner) &&
           same_node(a->item, b->item) && litryn_semantic_same_standing(&a->within, &b->within) &&
           litryn_semantic_same_list(&a->list, &b->list);
}

bool litryn_semantic_facts_equal(const litryn_semantic_facts *a, const litryn_semantic_facts *b)
{
    if (!a || !b)
    {
        return a == b;
    }
    bool same = a->deep == b->deep && a->refers == b->refers && !a->written == !b->written &&
                stretch_same(&a->of, &b->of) && mark_same(a->item, b->item) &&
                mark_same(a->all, b->all) && a->note_count == b->note_count &&
                a->collect_count == b->collect_count && a->drawn_count == b->drawn_count &&
                a->stopped_count == b->stopped_count;
#define EACH(list, count, same_record) \
    for (size_t i = 0; same && i < (count); ++i) \
    { \
        same = same_record(a->list + i, b->list + i); \
    }
    EACH(entries, a->all.entries, entry_same)
    EACH(issues, a->all.issues, issue_same)
    EACH(references, a->all.references, reference_same)
    EACH(empty_bodies, a->all.empty_bodies, empty_same)
    EACH(bylines, a->all.bylines, byline_same)
    EACH(calls, a->all.calls, call_same)
    EACH(notes, a->note_count, note_same)
    EACH(drawn, a->drawn_count, drawing_same)
    EACH(stopped, a->stopped_count, stopped_same)
#undef EACH
    for (size_t i = 0; same && i < a->collect_count; ++i)
    {
        same = mark_same(a->collects[i], b->collects[i]);
    }
    return same;
}
