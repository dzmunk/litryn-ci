#ifndef LITRYN_SEMANTIC_DOCUMENTS_H
#define LITRYN_SEMANTIC_DOCUMENTS_H
/* A document edited through the incremental parser and lowering, with its graph, the comparison of
 * a semantic index with one of the same source made from nothing, and that of what one states it
 * changed with what did. */
#include "authored_update.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "publishing.h"
#include "semantic_labels.h"
#include "syntax_evidence.h"
#include "test.h"
#include <stdlib.h>
#include <string.h>

static const litryn_source_id ID = {817};

typedef struct document
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
    litryn_publishing_report graph;
} document;

static inline void document_open_with(document *d, const char *text, litryn_allocator a)
{
    *d = (document){0};
    CHECK(litryn_source_create(a, text, strlen(text), &d->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &d->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &d->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(d->tokens, d->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(d->syntax, d->source, d->tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(a, d->source, d->syntax, ID, &d->authored, &d->sidecar,
                                            NULL) == LITRYN_OK);
    CHECK(litryn_publishing_build_values(a, d->source, ID, d->authored, NULL, NULL, NULL, NULL,
                                         NULL, NULL, &d->graph) == LITRYN_OK &&
          d->graph.result);
}

static inline void document_open(document *d, const char *text)
{
    document_open_with(d, text, litryn_allocator_system());
}

static inline void document_close(document *d)
{
    litryn_publishing_report_destroy(&d->graph);
    litryn_authored_sidecar_destroy(d->sidecar);
    litryn_authored_result_destroy(d->authored);
    litryn_syntax_tree_destroy(d->syntax);
    litryn_token_stream_destroy(d->tokens);
    litryn_source_destroy(d->source);
    *d = (document){0};
}

/* An edit: `removed` bytes `skip` past where `find` is found, or with WHOLE all it finds,
 * replaced. */
#define WHOLE SIZE_MAX

typedef struct edit
{
    const char *name, *find;
    size_t skip, removed;
    const char *text;
} edit;

/* Where the source first holds `find`, SIZE_MAX nowhere. */
static inline size_t place_in(const document *d, const char *find)
{
    const size_t length = litryn_source_length(d->source);
    char *all = malloc(length + 1);
    CHECK(all && litryn_source_copy(d->source, litryn_source_revision(d->source), 0, length, all) ==
                     LITRYN_OK);
    all[length] = 0;
    const char *at = strstr(all, find);
    const size_t place = at ? (size_t)(at - all) : SIZE_MAX;
    free(all);
    return place;
}

static inline size_t place_of(const document *d, const char *find)
{
    const size_t place = place_in(d, find);
    CHECK(place != SIZE_MAX && *find);
    return place;
}

/* Applies the edit to the source and the authored result, with `behind`, where it is one, put in
 * behind all it finds, and states it as one splice of the text, or, outside the text, as none: how
 * many. */
static inline size_t document_edit_round(document *d, const edit *e, const char *behind,
                                         litryn_content_splice *splice, size_t *root_child)
{
    const litryn_u64 revision = litryn_source_revision(d->source);
    const size_t place = place_of(d, e->find), start = place + e->skip;
    const size_t made = strlen(e->text), length = litryn_source_length(d->source);
    const size_t removed = e->removed == WHOLE ? strlen(e->find) : e->removed;
    const size_t put = behind ? strlen(behind) : 0;
    const size_t end = behind ? place + strlen(e->find) : start + removed;
    const litryn_source_edit write[] = {{start, removed, e->text, made}, {end, 0, behind, put}};
    const litryn_text_change change[] = {{start, removed, made}, {end, 0, put}};
    const size_t count = behind ? 2 : 1;
    const litryn_text_transition transition = {
        revision, revision + 1, length, length - removed + made + put, change, count};
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *next = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement m;
    CHECK(litryn_source_apply(d->source, revision, write, count) == LITRYN_OK);
    CHECK(litryn_token_stream_update(d->tokens, d->source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(d->syntax, d->source, d->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    CHECK(litryn_authored_update(d->authored, d->sidecar, d->source, d->syntax, ID, &transition,
                                 evidence, &next, &sidecar, &m) == LITRYN_OK);
    CHECK(!m.full_lower_calls && m.body_span_count == (size_t)m.body_spliced);
    const litryn_authored_body_span outside = {0};
    const litryn_authored_body_span *span = m.body_spliced ? m.body_spans : &outside;
    const size_t spans = m.body_span_count;
    *splice = (litryn_content_splice){.first = span->first,
                                      .was = span->count,
                                      .made = span->made,
                                      .start = start,
                                      .end = end,
                                      .length = end - start - removed + made + put};
    *root_child = m.body_story;
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_sidecar_destroy(d->sidecar);
    litryn_authored_result_destroy(d->authored);
    d->authored = next;
    d->sidecar = sidecar;
    return spans;
}

static inline size_t document_edit(document *d, const edit *e, litryn_content_splice *splice,
                                   size_t *root_child)
{
    return document_edit_round(d, e, NULL, splice, root_child);
}

static inline bool same_spelling(const char *a, const char *b)
{
    return !strcmp(a ? a : "", b ? b : "");
}

/* What a reader reads of an entry, but its label and where it is written. */
static inline bool same_entry(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return a->kind == b->kind && a->level == b->level && a->numbered == b->numbered &&
           a->listed == b->listed && a->reading == b->reading &&
           same_spelling(a->label, b->label) && same_spelling(a->title, b->title) &&
           a->numbering.style == b->numbering.style && a->numbering.length == b->numbering.length &&
           same_spelling(a->style, b->style);
}

static inline bool same_origin(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.start == b.start && a.length == b.length;
}

/* Where the item an item stands in, or the figure or table a caption is of, stands: SIZE_MAX for
 * none. */
static inline size_t owner_place(const litryn_semantic_index *x, const litryn_semantic_entry *e)
{
    const litryn_semantic_entry *owner =
        e->kind == LITRYN_SEMANTIC_ITEM || e->kind == LITRYN_SEMANTIC_CAPTION
            ? litryn_semantic_owner(x, e)
            : NULL;
    return owner ? litryn_semantic_place(x, owner) : SIZE_MAX;
}

/* Two indexes of the same bytes list the same: every entry, reference, empty format and issue in
 * its order and place, the title and the authors, whatever nodes they are of. */
static inline void listing_equal(const litryn_semantic_index *x, const litryn_semantic_index *y)
{
    const size_t count = litryn_semantic_count(y);
    CHECK(litryn_semantic_count(x) == count && !litryn_semantic_at(x, count));
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_semantic_entry *a = litryn_semantic_at(x, i);
        const litryn_semantic_entry *b = litryn_semantic_at(y, i);
        litryn_semantic_span at, other;
        CHECK(!strcmp(label_numbered(x, a, &at), label_numbered(y, b, &other)) &&
              at.start == other.start && at.end == other.end);
        CHECK(same_entry(a, b) && litryn_semantic_place(x, a) == i &&
              owner_place(x, a) == owner_place(y, b));
        CHECK(same_origin(litryn_semantic_origin(x, a), litryn_semantic_origin(y, b)));
    }
    litryn_semantic_records_cursor p = {0}, q = {0};
    for (const litryn_semantic_reference *a, *b;;)
    {
        a = litryn_semantic_next_reference(x, &p);
        b = litryn_semantic_next_reference(y, &q);
        CHECK(!a == !b);
        if (!a)
        {
            break;
        }
        CHECK(same_spelling(a->label, b->label) && a->story == b->story && a->link == b->link &&
              a->url == b->url && a->numbered == b->numbered && a->titled == b->titled);
        CHECK(same_origin(litryn_semantic_written(x, a->item, a->in_item),
                          litryn_semantic_written(y, b->item, b->in_item)));
    }
    p = q = (litryn_semantic_records_cursor){0};
    for (litryn_authored_origin a, b;;)
    {
        const bool more = litryn_semantic_next_empty(x, &p, &a);
        CHECK(litryn_semantic_next_empty(y, &q, &b) == more);
        if (!more)
        {
            break;
        }
        CHECK(same_origin(a, b));
    }
    CHECK(litryn_semantic_issue_count(x) == litryn_semantic_issue_count(y));
    p = q = (litryn_semantic_records_cursor){0};
    for (size_t i = 0; i < litryn_semantic_issue_count(x); ++i)
    {
        const litryn_semantic_issue a = litryn_semantic_issue_at(x, &p, i);
        const litryn_semantic_issue b = litryn_semantic_issue_at(y, &q, i);
        CHECK(a.kind == b.kind && a.code == b.code && same_spelling(a.label, b.label) &&
              same_origin(a.origin, b.origin));
    }
    CHECK(same_spelling(x->title, y->title) && same_spelling(x->authors, y->authors));
}

/* `x` is `cold`, the index of the same authored result made from nothing. */
static inline void index_equal(const litryn_semantic_index *x, const litryn_semantic_index *cold)
{
    listing_equal(x, cold);
    for (size_t i = 0; i < litryn_semantic_count(cold); ++i)
    {
        const litryn_semantic_entry *a = litryn_semantic_at(x, i);
        const litryn_semantic_entry *b = litryn_semantic_at(cold, i);
        CHECK(a->node.index == b->node.index && a->generated == b->generated &&
              litryn_semantic_same_made(a->made, b->made));
        CHECK((a->generated ? litryn_semantic_find_generated(x, a->made)
                            : litryn_semantic_find_node(x, a->node)) == a);
    }
    const litryn_semantic_story *a = x->stories.data;
    const litryn_semantic_story *b = cold->stories.data;
    CHECK(x->calls == cold->calls && x->stories.length == cold->stories.length);
    for (size_t i = 0; i < x->stories.length; ++i)
    {
        CHECK(a[i].story == b[i].story && a[i].calls == b[i].calls && a[i].names == b[i].names &&
              a[i].refers == b[i].refers && a[i].reading == b[i].reading &&
              a[i].entries == b[i].entries && a[i].repeated == b[i].repeated &&
              a[i].non_printing == b[i].non_printing);
    }
}

/* An index's entries kept apart from it. */
typedef struct kept_entry
{
    size_t place;
    litryn_semantic_entry entry;
    litryn_semantic_span shown; /* Of its number, the part a reference may show alone. */
    char *number, *label, *title;
} kept_entry;

typedef struct kept_entries
{
    kept_entry *of;
    size_t count;
    char *title, *authors; /* The document's. */
} kept_entries;

static inline char *kept_text(const char *text)
{
    const size_t n = strlen(text ? text : "") + 1;
    char *copy = malloc(n);
    CHECK(copy);
    memcpy(copy, text ? text : "", n);
    return copy;
}

static inline kept_entries entries_keep(const litryn_semantic_index *x)
{
    kept_entries e = {.count = litryn_semantic_count(x),
                      .title = kept_text(x->title),
                      .authors = kept_text(x->authors)};
    e.of = calloc(e.count + 1, sizeof(*e.of));
    CHECK(e.of);
    for (size_t i = 0; i < e.count; ++i)
    {
        kept_entry *l = &e.of[i];
        *l = (kept_entry){.place = i, .entry = *litryn_semantic_at(x, i)};
        l->number = kept_text(label_numbered(x, litryn_semantic_at(x, i), &l->shown));
        l->entry.label = l->label = kept_text(l->entry.label);
        l->entry.title = l->title = kept_text(l->entry.title);
    }
    return e;
}

static inline void entries_drop(kept_entries *e)
{
    for (size_t i = 0; i < e->count; ++i)
    {
        free(e->of[i].number);
        free(e->of[i].label);
        free(e->of[i].title);
    }
    free(e->of);
    free(e->title);
    free(e->authors);
    *e = (kept_entries){0};
}

/* Whether readers read the same of both. */
static inline bool same_kept(const kept_entry *a, const kept_entry *b)
{
    return same_entry(&a->entry, &b->entry) && !strcmp(a->number, b->number) &&
           a->shown.start == b->shown.start && a->shown.end == b->shown.end;
}

static inline litryn_u64 kept_element(const kept_entry *e)
{
    return litryn_semantic_element(e->entry.node, e->entry.made);
}

/* The entry of `e` that is `element`; NULL for none. */
static inline const kept_entry *entry_of(const kept_entries *e, litryn_u64 element)
{
    for (size_t i = 0; element && i < e->count; ++i)
    {
        if (kept_element(&e->of[i]) == element)
        {
            return &e->of[i];
        }
    }
    return NULL;
}

static inline bool keys_hold(const litryn_vector *keys, litryn_u64 key)
{
    const litryn_u64 *k = keys->data;
    size_t i = 0;
    while (i < keys->length && k[i] != key)
    {
        ++i;
    }
    return i < keys->length;
}

/* The first entry with the id `label`, which it names. */
static inline const kept_entry *first_named(const kept_entries *e, const char *label)
{
    for (size_t i = 0; i < e->count; ++i)
    {
        if (*label && !strcmp(e->of[i].label, label))
        {
            return &e->of[i];
        }
    }
    return NULL;
}

/* Every id of `of` that names an entry in one of the two alone, or another, is stated by its key.
 */
static inline void ids_stated(const litryn_vector *ids, const kept_entries *of,
                              const kept_entries *was, const kept_entries *now)
{
    for (size_t i = 0; i < of->count; ++i)
    {
        const kept_entry *a = first_named(was, of->of[i].label);
        const kept_entry *b = first_named(now, of->of[i].label);
        const bool same = a && b ? a->entry.node.index == b->entry.node.index &&
                                       litryn_semantic_same_made(a->entry.made, b->entry.made)
                                 : a == b;
        CHECK(same || keys_hold(ids, litryn_semantic_id_key(of->of[i].label)));
    }
}

/* The entry of `e` with the name `of` has, whether readers name it or not; NULL for none. */
static inline const kept_entry *entry_like(const kept_entries *e, const kept_entry *of)
{
    for (size_t i = 0; i < e->count; ++i)
    {
        if (e->of[i].entry.node.index == of->entry.node.index &&
            litryn_semantic_same_made(e->of[i].entry.made, of->entry.made))
        {
            return &e->of[i];
        }
    }
    return NULL;
}

/* Whether `l`, of one of the two, has the id of this key and in `other` has not. */
static inline bool id_moved(const kept_entry *l, const kept_entries *other, litryn_u64 key)
{
    const kept_entry *o = entry_like(other, l);
    return *l->label && litryn_semantic_id_key(l->label) == key &&
           !(o && !strcmp(o->label, l->label));
}

/* Whether an id of this key was given or taken, or the entries both have stand in another order. */
static inline bool id_touched(const kept_entries *was, const kept_entries *now, litryn_u64 key)
{
    bool touched = false;
    size_t past = 0;
    for (size_t i = 0; i < was->count; ++i)
    {
        const kept_entry *o = entry_like(now, &was->of[i]);
        touched |= id_moved(&was->of[i], now, key) || (o && o->place < past);
        past = o ? o->place + 1 : past;
    }
    for (size_t i = 0; i < now->count; ++i)
    {
        touched |= id_moved(&now->of[i], was, key);
    }
    return touched;
}

/* The statement names every element whose entry differs and no other, and every id that names
 * another entry than it did, and none but those given, taken or put in another order. */
static inline void changes_exact(const litryn_semantic_changes *c, const kept_entries *was,
                                 const kept_entries *now)
{
    CHECK(c->stated && !c->elements);
    ids_stated(&c->ids, was, was, now);
    ids_stated(&c->ids, now, was, now);
    const litryn_u64 *keys = c->ids.data;
    for (size_t i = 0; i < c->ids.length; ++i)
    {
        CHECK(!i || keys[i - 1] < keys[i]);
        CHECK(id_touched(was, now, keys[i]));
    }
    for (size_t i = 0; i < now->count; ++i)
    {
        const litryn_u64 element = kept_element(&now->of[i]);
        const kept_entry *old = entry_of(was, element);
        CHECK(!element || (old && same_kept(old, &now->of[i])) || keys_hold(&c->changed, element));
    }
    for (size_t i = 0; i < was->count; ++i)
    {
        const litryn_u64 element = kept_element(&was->of[i]);
        CHECK(!element || entry_of(now, element) || keys_hold(&c->changed, element));
    }
    const litryn_u64 *elements = c->changed.data;
    for (size_t i = 0; i < c->changed.length; ++i)
    {
        const kept_entry *old = entry_of(was, elements[i]), *new = entry_of(now, elements[i]);
        CHECK(!i || elements[i - 1] < elements[i]);
        CHECK(old || new);
        CHECK(!old || !new || !same_kept(old, new));
    }
}

/* Whether a text reads the same of `was` and `now`, entry by entry in order and by name: story
 * `story` its own, or with SIZE_MAX any text all of them, and the title and the authors. */
static inline bool read_same(const kept_entries *was, const kept_entries *now, size_t story)
{
    const bool all = story == SIZE_MAX;
    size_t i = 0, j = 0;
    for (;; ++i, ++j)
    {
        while (!all && i < was->count && was->of[i].entry.story != story)
        {
            ++i;
        }
        while (!all && j < now->count && now->of[j].entry.story != story)
        {
            ++j;
        }
        if (i == was->count || j == now->count)
        {
            break;
        }
        const litryn_semantic_entry *a = &was->of[i].entry, *b = &now->of[j].entry;
        if (a->story != b->story || a->node.index != b->node.index ||
            !litryn_semantic_same_made(a->made, b->made) || !same_kept(&was->of[i], &now->of[j]))
        {
            return false;
        }
    }
    return i == was->count && j == now->count &&
           (!all || (!strcmp(was->title, now->title) && !strcmp(was->authors, now->authors)));
}

/* The numbers `last`, of `was`, and those of `x`, of `now`, tell a text reads the same only where
 * it does, and with `exact` wherever it does: for each story of `x` and for all. */
static inline void read_same_told(const litryn_semantic_numbers *last, const kept_entries *was,
                                  const litryn_semantic_index *x, const kept_entries *now,
                                  bool exact)
{
    const litryn_semantic_story *stories = x->stories.data;
    for (size_t s = 0; s <= x->stories.length; ++s)
    {
        const size_t story = s < x->stories.length ? stories[s].story : SIZE_MAX;
        const bool same = read_same(was, now, story);
        const bool told = litryn_semantic_numbers_read_same(last, x->numbers, story);
        CHECK(told ? same : !same || !exact);
    }
}

#endif
