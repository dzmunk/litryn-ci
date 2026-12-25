/* The numbered semantic index (PUBLISHING "The semantic index by chunk"): a driver sequence of
 * pieces, each what one item of a text gives (litryn_semantic_facts), numbered. A piece reads its
 * item's facts, the styles' numbering and the counters handed into it, nothing else, and every
 * index of the document that has it shares it. A story's pieces stand
 * in the order it is read: its items', each \\endnotes followed by the bodies it collects, then its
 * footnotes' bodies, then its end. An edit makes again the pieces of the items it replaced and
 * those a counter it moved reaches. */
#include "semantic_numbers.h"
#include <stdlib.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Each entry's own key, then each one's label's; an entry without a label gives its own again. */
static bool piece_key(void *user, const void *record, size_t i, litryn_u64 *key)
{
    (void)user;
    const piece *p = record;
    const bool label = i >= p->entry_count;
    if (label && (!(p->flags & HAS_LABEL) || i - p->entry_count >= p->entry_count))
    {
        return false;
    }
    const litryn_semantic_entry *e = p->entries + (label ? i - p->entry_count : i);
    *key = label && named(e->label) ? label_key(e->label)
           : e->generated           ? occurrence_key(e->story, e->occurrence)
                                    : node_key(e->node);
    return true;
}

static const litryn_driver_records piece_records = {.hold = litryn_semantic_piece_hold,
                                                    .drop = litryn_semantic_piece_drop,
                                                    .key = piece_key};

static bool mark_any(litryn_semantic_mark from, litryn_semantic_mark to)
{
    return memcmp(&from, &to, sizeof(from)) != 0;
}

/* The pieces item `part` of story `story` is entered as: its own appended to w->order, split after
 * each \\endnotes in it, and those of its notes' bodies that hold something to w->ends and w->feet,
 * where they wait. An \\endnotes takes the ones waiting in w->ends. */
static litryn_result item_sources(work *w, const litryn_semantic_part *part, size_t story)
{
    const litryn_semantic_facts *f = part->facts;
    const litryn_semantic_note *notes = f->notes.data;
    const litryn_semantic_mark *collects = f->collects.data;
    litryn_semantic_mark from = {0};
    size_t waiting = 0;
    for (size_t k = 0; k <= f->collects.length; ++k)
    {
        const bool collector = k < f->collects.length;
        source s = {.facts = f,
                    .item = part->item,
                    .identity = ID_PART(k) | ((litryn_u64)part->item.index + 1),
                    .story = story,
                    .from = from,
                    .to = collector ? collects[k] : litryn_semantic_mark_of(&f->item),
                    .split = k > 0,
                    .collector = collector};
        for (; waiting < f->notes.length &&
               (notes[waiting].nested || notes[waiting].entry < s.to.entries);
             ++waiting)
        {
            const litryn_semantic_note *n = notes + waiting;
            if (litryn_semantic_unread(w->request, story, n->nested ? &f->bodies : &f->item,
                                       n->entry) ||
                (n->nested && !n->footnote) || !mark_any(n->first, n->end))
            {
                continue; /* Not text, an endnote nothing collects, or nothing to enter. */
            }
            const source body = {.facts = f,
                                 .item = part->item,
                                 .identity = ID_BODY | ((litryn_u64)n->node.index + 1),
                                 .story = story,
                                 .from = n->first,
                                 .to = n->end,
                                 .body = true};
            TRY(litryn_vector_append(n->footnote ? &w->feet : &w->ends, &body, 1));
            ++*(n->footnote ? &s.feet : &s.ends);
        }
        TRY(litryn_vector_append(&w->order, &s, 1));
        if (collector && w->ends.length)
        {
            TRY(litryn_vector_append(&w->order, w->ends.data, w->ends.length));
            w->ends.length = 0;
        }
        from = s.to;
    }
    return LITRYN_OK;
}

static source story_end(size_t story)
{
    return (source){.item = litryn_authored_handle_null(),
                    .identity = ID_END | ((litryn_u64)story + 1),
                    .story = story};
}

/* Every child of a story's text read, for a text without chunks: `parts` holds the facts. */
static litryn_result read_story(const litryn_semantic_request *q, litryn_allocator a, size_t story,
                                litryn_vector *parts)
{
    const litryn_authored_result *authored = q->from.authored;
    const litryn_authored_handle body = q->stories[story].body;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, body, &info));
    TRY(litryn_vector_reserve(parts, info.child_count));
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_semantic_part part = {0};
        TRY(litryn_authored_result_child(authored, body, i, &part.item));
        TRY(litryn_semantic_facts_make(a, &q->from, part.item, &part.facts));
        TRY(litryn_vector_append(parts, &part, 1)); /* Reserved: it cannot fail. */
    }
    return LITRYN_OK;
}

static void parts_drop(litryn_vector *parts)
{
    const litryn_semantic_part *p = parts->data;
    for (size_t i = 0; i < parts->length; ++i)
    {
        litryn_semantic_facts_drop(p[i].facts);
    }
    litryn_vector_destroy(parts);
}

/* Story `story`'s parts, each held: those the request has, or read here. */
static litryn_result story_parts(const litryn_semantic_request *q, litryn_allocator a, size_t story,
                                 litryn_vector *parts)
{
    TRY(litryn_vector_init(parts, a, sizeof(litryn_semantic_part), _Alignof(litryn_semantic_part)));
    bool held = false;
    litryn_result r = q->parts ? q->parts(q->user, story, parts, &held) : LITRYN_OK;
    r = r == LITRYN_OK && !held ? read_story(q, a, story, parts) : r;
    if (r != LITRYN_OK)
    {
        parts_drop(parts);
    }
    return r;
}

/* Every piece's source, in order, into w->order; `kept` holds the facts they name. */
static litryn_result whole_order(work *w, litryn_vector *kept)
{
    const litryn_semantic_request *q = w->request;
    w->order.length = 0;
    for (size_t s = 0; s < q->count; ++s)
    {
        w->ends.length = w->feet.length = 0;
        litryn_vector parts;
        TRY(story_parts(q, w->allocator, s, &parts));
        const litryn_semantic_part *p = parts.data;
        litryn_result r = LITRYN_OK;
        for (size_t i = 0; r == LITRYN_OK && i < parts.length; ++i)
        {
            r = item_sources(w, p + i, s);
        }
        r = r == LITRYN_OK && w->feet.length
                ? litryn_vector_append(&w->order, w->feet.data, w->feet.length)
                : r;
        const source end = story_end(s);
        r = r == LITRYN_OK ? litryn_vector_append(&w->order, &end, 1) : r;
        r = r == LITRYN_OK && parts.length ? litryn_vector_append(kept, parts.data, parts.length)
                                           : r;
        if (r != LITRYN_OK)
        {
            parts_drop(&parts);
            return r;
        }
        litryn_vector_destroy(&parts); /* `kept` has their holds. */
    }
    return LITRYN_OK;
}

/* The figure kinds these sources count, in the order they first stand. */
static litryn_result order_kinds(const work *w, rules *r)
{
    const source *all = w->order.data;
    for (size_t i = 0; i < w->order.length; ++i)
    {
        const litryn_semantic_entry *e =
            all[i].facts ? litryn_semantic_records_of(all + i)->entries.data : NULL;
        for (size_t k = all[i].from.entries; e && k < all[i].to.entries; ++k)
        {
            TRY(e[k].kind == LITRYN_SEMANTIC_FIGURE
                    ? litryn_semantic_rules_kind(r, e[k].figure_kind)
                    : LITRYN_OK);
        }
    }
    return LITRYN_OK;
}

/* A build handed no count yet: the work's counters, just made (work_rules). */
static litryn_result build_begin(const work *w, litryn_driver_build *b)
{
    return litryn_driver_build_init_records(b, w->allocator, w->handed, w->now, &piece_records,
                                            NULL);
}

/* Every piece made from nothing by `*r` (NULL: made here from the index's styles). */
static litryn_result whole_pieces(work *w, const litryn_semantic_index *x, rules **r,
                                  litryn_driver_sequence **out)
{
    litryn_vector kept;
    TRY(litryn_vector_init(&kept, w->allocator, sizeof(litryn_semantic_part),
                           _Alignof(litryn_semantic_part)));
    litryn_result s = whole_order(w, &kept);
    rules *made = NULL;
    s = s == LITRYN_OK && !*r ? litryn_semantic_rules_make(w->allocator, &x->styles, &made) : s;
    s = s == LITRYN_OK && made ? order_kinds(w, made) : s;
    s = s == LITRYN_OK ? litryn_semantic_work_rules(w, made ? made : *r) : s;
    litryn_driver_build b = {0};
    const bool begun = s == LITRYN_OK;
    s = s == LITRYN_OK ? build_begin(w, &b) : s;
    const source *all = w->order.data;
    for (size_t i = 0; s == LITRYN_OK && i < w->order.length; ++i)
    {
        s = litryn_semantic_piece_make(w, all + i, &b);
    }
    if (s == LITRYN_OK && w->unknown_kind)
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT; /* Given rules short of a kind the text counts. */
    }
    s = s == LITRYN_OK ? litryn_driver_build_commit(&b, out) : s;
    if (begun)
    {
        litryn_driver_build_destroy(&b);
    }
    parts_drop(&kept);
    if (s != LITRYN_OK)
    {
        litryn_semantic_rules_drop(made);
        return s;
    }
    *r = made ? made : *r;
    return LITRYN_OK;
}

/* Pieces [first, first + was) of the last index give way to w->order's sources [from, to). */
typedef struct replacement
{
    size_t first, was, from, to, turn;
} replacement;

static int by_place(const void *a, const void *b)
{
    const replacement *x = a;
    const replacement *y = b;
    return x->first != y->first ? (x->first > y->first) - (x->first < y->first)
                                : (x->turn > y->turn) - (x->turn < y->turn);
}

static litryn_result replaced(litryn_vector *all, size_t first, size_t was, size_t from, size_t to)
{
    if (!was && from == to)
    {
        return LITRYN_OK;
    }
    const replacement r = {first, was, from, to, all->length};
    return litryn_vector_append(all, &r, 1);
}

bool litryn_semantic_story_pieces(const litryn_driver_sequence *pieces, size_t s, size_t *first,
                                  size_t *end)
{
    *first = s ? litryn_driver_sequence_named(pieces, story_end(s - 1).identity) : SIZE_MAX;
    *end = litryn_driver_sequence_named(pieces, story_end(s).identity);
    *first = *first == SIZE_MAX ? 0 : *first + 1;
    return *end != SIZE_MAX && *first <= *end;
}

/* What splice `e` replaces in the last index `was`, and the sources in its place. *stated false
 * when an \\endnotes comes or goes, which moves what others collect. */
static litryn_result splice_sources(work *w, const litryn_driver_sequence *was,
                                    const litryn_semantic_splice *e, litryn_vector *all,
                                    bool *stated)
{
    size_t first;
    size_t end;
    if (!litryn_semantic_story_pieces(was, e->story, &first, &end))
    {
        *stated = false;
        return LITRYN_OK;
    }
    bases story;
    bases last;
    (void)litryn_driver_sequence_bases(was, first, story);
    (void)litryn_driver_sequence_bases(was, end, last);
    const size_t items = last[COUNT_ITEMS] - story[COUNT_ITEMS];
    const size_t feet = end - (last[COUNT_FEET] - story[COUNT_FEET]);
    const size_t gone = e->whole ? items : e->was;
    if (e->first > items || gone > items - e->first)
    {
        *stated = false;
        return LITRYN_OK;
    }
    const size_t from =
        e->first < items
            ? litryn_driver_sequence_find(was, COUNT_ITEMS, story[COUNT_ITEMS] + e->first)
            : feet;
    const size_t to = from + gone;
    bases before;
    bases after;
    (void)litryn_driver_sequence_bases(was, from, before);
    (void)litryn_driver_sequence_bases(was, to, after);
    if (after[COUNT_ITEMS] - before[COUNT_ITEMS] != gone ||
        after[COUNT_COLLECTORS] != before[COUNT_COLLECTORS])
    {
        *stated = false;
        return LITRYN_OK;
    }
    w->ends.length = w->feet.length = 0;
    size_t placed = w->order.length;
    for (size_t i = 0; i < e->count; ++i)
    {
        if (e->parts[i].facts->collects.length)
        {
            *stated = false;
            return LITRYN_OK;
        }
        TRY(item_sources(w, e->parts + i, e->story));
    }
    TRY(replaced(all, from, gone, placed, w->order.length));
    /* The bodies its footnotes had among the story's, and theirs now. */
    placed = w->order.length;
    TRY(w->feet.length ? litryn_vector_append(&w->order, w->feet.data, w->feet.length) : LITRYN_OK);
    TRY(replaced(all, feet + before[COUNT_FEET] - story[COUNT_FEET],
                 after[COUNT_FEET] - before[COUNT_FEET], placed, w->order.length));
    /* Its endnotes' among those the next \\endnotes collects, all since the one before. */
    if (after[COUNT_COLLECTORS] == last[COUNT_COLLECTORS])
    {
        return LITRYN_OK; /* None does. */
    }
    size_t waiting = story[COUNT_ENDS];
    if (before[COUNT_COLLECTORS] > story[COUNT_COLLECTORS])
    {
        bases collected;
        const size_t previous =
            litryn_driver_sequence_find(was, COUNT_COLLECTORS, before[COUNT_COLLECTORS] - 1);
        (void)litryn_driver_sequence_bases(was, previous + 1, collected);
        waiting = collected[COUNT_ENDS];
    }
    placed = w->order.length;
    TRY(w->ends.length ? litryn_vector_append(&w->order, w->ends.data, w->ends.length) : LITRYN_OK);
    return replaced(all,
                    litryn_driver_sequence_find(was, COUNT_COLLECTORS, after[COUNT_COLLECTORS]) +
                        1 + before[COUNT_ENDS] - waiting,
                    after[COUNT_ENDS] - before[COUNT_ENDS], placed, w->order.length);
}

/* A walk of the last index's pieces: `all`, in order, are what the edit replaced, and `ranges`
 * where it made pieces again, for comparing. */
typedef struct pieces_walk
{
    work *w;
    const litryn_driver_sequence *was;
    litryn_driver_reader reader;
    const replacement *all;
    size_t count, next, covered;
    litryn_vector ranges;
} pieces_walk;

/* Pieces [first, end) of the last index became `made`. */
typedef struct remade
{
    size_t first, end, made;
} remade;

static litryn_result pieces_make(void *user, litryn_driver_build *b, size_t at, size_t *end,
                                 unsigned why, const void *prefix, const size_t *before, bool *made)
{
    (void)why;
    (void)before;
    pieces_walk *k = user;
    work *w = k->w;
    const source *sources = w->order.data;
    remade range = {.first = at, .end = *end};
    *made = false;
    litryn_semantic_work_handed(w, prefix);
    for (size_t i = at; i < *end; ++i)
    {
        for (; k->next < k->count && k->all[k->next].first <= i; ++k->next)
        {
            const replacement *r = k->all + k->next;
            for (size_t n = r->from; n < r->to; ++n, ++range.made)
            {
                TRY(litryn_semantic_piece_make(w, sources + n, b));
            }
            k->covered = r->first + r->was > k->covered ? r->first + r->was : k->covered;
        }
        if (i < k->covered)
        {
            continue;
        }
        const piece *p = piece_at(k->was, &k->reader, i);
        if (!p || p->from.split)
        {
            return LITRYN_OK; /* It reads what the part before it does. */
        }
        TRY(litryn_semantic_piece_make(w, &p->from, b));
        ++range.made;
    }
    if (w->unknown_kind)
    {
        return LITRYN_OK;
    }
    *made = true;
    return litryn_vector_append(&k->ranges, &range, 1);
}

static litryn_result pieces_read(void *user, litryn_u64 name, const unsigned char **value,
                                 size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false; /* A piece reads no name. */
    return LITRYN_OK;
}

static bool origin_same(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.role == b.role && a.source_entry == b.source_entry && a.start == b.start &&
           a.length == b.length && a.occurrence == b.occurrence;
}

/* Whether an item's value may show: its list is numbered, or gives a numbering. */
static bool value_shows(const litryn_semantic_entry *e)
{
    return e->numbered || e->numbering.style || e->numbering.length;
}

/* Whether what readers read of two entries is the same: all but where they are written, the value
 * of an item no reader is shown it of, a bullet's, and which of its piece's records an item's
 * parent is, whose own number its number shows. */
static bool reading_same(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return a->kind == b->kind && a->story == b->story && a->level == b->level &&
           a->numbered == b->numbered && a->reading == b->reading && a->listed == b->listed &&
           a->non_printing == b->non_printing && a->pictureless == b->pictureless &&
           a->number_start == b->number_start && a->number_end == b->number_end &&
           a->start == b->start && a->unmarked == b->unmarked &&
           (a->value == b->value || !(value_shows(a) || value_shows(b))) &&
           litryn_semantic_same_numbering(&a->numbering, &b->numbering) &&
           same_name(a->label, b->label) && same_name(a->number, b->number) &&
           same_name(a->style, b->style) && same_name(a->title, b->title) &&
           same_name(a->figure_kind, b->figure_kind);
}

static bool reference_same(const litryn_semantic_reference *a, const litryn_semantic_reference *b)
{
    return a->story == b->story && a->generated == b->generated && a->link == b->link &&
           a->url == b->url && a->numbered == b->numbered && a->titled == b->titled &&
           same_name(a->label, b->label);
}

static bool issue_same(const litryn_semantic_issue *a, const litryn_semantic_issue *b)
{
    return a->kind == b->kind && a->code == b->code && same_name(a->label, b->label);
}

/* Two pieces of the same records, each at the same place in its item. */
static bool piece_same(const piece *a, const piece *b)
{
    bool same = a->from.identity == b->from.identity && a->from.story == b->from.story &&
                a->from.feet == b->from.feet && a->from.ends == b->from.ends &&
                a->flags == b->flags && a->entry_count == b->entry_count &&
                a->issue_count == b->issue_count && a->reference_count == b->reference_count &&
                a->empty_count == b->empty_count && a->byline_count == b->byline_count &&
                !mark_any(a->from.from, b->from.from) && !mark_any(a->from.to, b->from.to);
    for (size_t i = 0; same && i < a->entry_count; ++i)
    {
        const litryn_semantic_entry *e = a->entries + i;
        const litryn_semantic_entry *o = b->entries + i;
        same = e->node.index == o->node.index && e->item.index == o->item.index &&
               e->generated == o->generated && e->occurrence == o->occurrence &&
               e->value == o->value && e->parent == o->parent &&
               origin_same(e->in_item, o->in_item) &&
               origin_same(e->label_in_item, o->label_in_item) &&
               origin_same(e->text_in_item, o->text_in_item) && reading_same(e, o);
    }
    for (size_t i = 0; same && i < a->issue_count; ++i)
    {
        same = issue_same(a->issues + i, b->issues + i) &&
               origin_same(a->issues[i].origin, b->issues[i].origin);
    }
    for (size_t i = 0; same && i < a->reference_count; ++i)
    {
        same = reference_same(a->references + i, b->references + i) &&
               origin_same(a->references[i].in_item, b->references[i].in_item) &&
               origin_same(a->references[i].target_in_item, b->references[i].target_in_item);
    }
    for (size_t i = 0; same && i < a->empty_count; ++i)
    {
        same = origin_same(a->empty_bodies[i], b->empty_bodies[i]);
    }
    for (size_t i = 0; same && i < a->byline_count; ++i)
    {
        same = a->bylines[i].author == b->bylines[i].author &&
               same_name(a->bylines[i].text, b->bylines[i].text);
    }
    return same;
}

static void piece_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    *shape = chunk->identity;
}

/* A piece made again as it was stands for the one held, but for one whose facts differ outside
 * its own records (a call's name): a later remake reads those. */
static litryn_result piece_equal(void *user, const litryn_driver_chunk *made,
                                 const litryn_driver_chunk *candidate, bool *equal)
{
    (void)user;
    const piece *a = made->record;
    const piece *b = candidate->record;
    *equal =
        piece_same(a, b) && (a->from.facts == b->from.facts || !a->from.facts || !b->from.facts ||
                             litryn_semantic_facts_equal(a->from.facts, b->from.facts));
    return LITRYN_OK;
}

/* Whether the last pieces' calls were read by the names there are now. */
static bool names_stand(const work *w, const litryn_semantic_numbers *last)
{
    return w->names.length == last->names.length &&
           (!w->names.length || !memcmp(w->names.data, last->names.data, w->names.length));
}

static bool stories_stand(const litryn_semantic_request *q, const litryn_semantic_numbers *last)
{
    const story_row *rows = last->stories.data;
    bool same = last->stories.length == q->count;
    for (size_t s = 0; same && s < q->count; ++s)
    {
        same = rows[s].story == q->stories[s].story && rows[s].reading == q->stories[s].reading &&
               rows[s].non_printing == q->stories[s].non_printing;
    }
    return same;
}

/* The last index's pieces with those the request's splices replaced made again, and each a counter
 * they moved reaches: *out, and in `ranges` where. NULL when they do not follow from it. */
static litryn_result derived_pieces(work *w, const litryn_semantic_index *x,
                                    litryn_driver_sequence **out, litryn_vector *ranges)
{
    const litryn_semantic_request *q = w->request;
    const litryn_semantic_numbers *last = q->last;
    *out = NULL;
    if (!last || !q->spliced || !stories_stand(q, last) ||
        !litryn_semantic_rules_stand(last->rules, &x->styles) || !names_stand(w, last))
    {
        return LITRYN_OK;
    }
    litryn_vector all;
    litryn_vector positions;
    litryn_vector kept;
    TRY(litryn_vector_init(&all, w->allocator, sizeof(replacement), _Alignof(replacement)));
    TRY(litryn_vector_init(&positions, w->allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&kept, w->allocator, sizeof(litryn_semantic_part),
                           _Alignof(litryn_semantic_part)));
    litryn_result r = litryn_semantic_work_rules(w, last->rules);
    bool stated = true;
    w->order.length = 0;
    for (size_t i = 0; r == LITRYN_OK && stated && i < q->splice_count; ++i)
    {
        litryn_semantic_splice e = q->splices[i];
        const size_t had = kept.length;
        if (e.whole)
        {
            litryn_vector parts;
            r = story_parts(q, w->allocator, e.story, &parts);
            if (r != LITRYN_OK)
            {
                break;
            }
            r = parts.length ? litryn_vector_append(&kept, parts.data, parts.length) : LITRYN_OK;
            if (r != LITRYN_OK)
            {
                parts_drop(&parts);
                break;
            }
            litryn_vector_destroy(&parts); /* `kept` has their holds. */
            e.first = 0;
            e.count = kept.length - had;
            e.parts = e.count ? (const litryn_semantic_part *)kept.data + had : NULL;
        }
        r = splice_sources(w, last->pieces, &e, &all, &stated);
    }
    if (all.length > 1)
    {
        qsort(all.data, all.length, sizeof(replacement), by_place);
    }
    /* Each replaced piece, or for pieces only added the one after them. */
    const replacement *each = all.data;
    size_t from = 0;
    for (size_t i = 0; r == LITRYN_OK && stated && i < all.length; ++i)
    {
        const size_t end = each[i].first + (each[i].was ? each[i].was : 1);
        for (size_t at = each[i].first > from ? each[i].first : from; r == LITRYN_OK && at < end;
             ++at)
        {
            r = litryn_vector_append(&positions, &at, 1);
        }
        from = end > from ? end : from;
    }
    pieces_walk walk = {.w = w, .was = last->pieces, .all = all.data, .count = all.length};
    r = r == LITRYN_OK
            ? litryn_vector_init(&walk.ranges, w->allocator, sizeof(remade), _Alignof(remade))
            : r;
    if (r == LITRYN_OK && stated)
    {
        const litryn_driver_stage stage = {.user = &walk,
                                           .read = pieces_read,
                                           .make = pieces_make,
                                           .shape = piece_shape,
                                           .equal = piece_equal};
        const litryn_driver_change change = {.positions = positions.data,
                                             .position_count = positions.length};
        litryn_driver_report report = {0};
        r = litryn_driver_walk(w->allocator, last->pieces, &change, &stage, &report, out);
        w->compared = litryn_stage_sum(w->compared, report.equal_calls);
        w->unknown_kind = false; /* Then nothing was made: every piece is made again. */
        if (r == LITRYN_OK && *out && !report.held && walk.ranges.length)
        {
            r = litryn_vector_append(ranges, walk.ranges.data, walk.ranges.length);
        }
        if (r != LITRYN_OK && *out)
        {
            litryn_driver_sequence_drop(*out);
            *out = NULL;
        }
    }
    litryn_vector_destroy(&walk.ranges);
    parts_drop(&kept);
    litryn_vector_destroy(&positions);
    litryn_vector_destroy(&all);
    return r;
}

/* An entry of one of two indexes being compared, and its place there. */
typedef struct compared
{
    const litryn_semantic_entry *entry;
    size_t place;
} compared;

static bool compared_before(const void *context, size_t a, size_t b)
{
    const compared *c = context;
    return c[a].entry->node.index != c[b].entry->node.index
               ? c[a].entry->node.index < c[b].entry->node.index
               : a < b;
}

/* The entries of pieces [first, end), and in `order` their places here by node. */
static litryn_result compared_entries(const litryn_driver_sequence *pieces, size_t first,
                                      size_t end, litryn_vector *out, litryn_vector *order)
{
    litryn_driver_reader reader = {0};
    bases before;
    (void)litryn_driver_sequence_bases(pieces, first, before);
    size_t place = before[COUNT_ENTRIES];
    out->length = order->length = 0;
    for (size_t i = first; i < end; ++i)
    {
        const piece *p = piece_at(pieces, &reader, i);
        for (size_t k = 0; k < p->entry_count; ++k)
        {
            const compared c = {p->entries + k, place++};
            TRY(litryn_vector_append(order, &out->length, 1));
            TRY(litryn_vector_append(out, &c, 1));
        }
    }
    litryn_semantic_sort_places(order->data, order->length, out->data, compared_before);
    return LITRYN_OK;
}

/* The entries whose page is told by their place (LITRYN_SEMANTIC_PAGE_ENTRY). */
#define HAS_PAGE \
    (HAS(LITRYN_SEMANTIC_HEADING) | HAS(LITRYN_SEMANTIC_FIGURE) | HAS(LITRYN_SEMANTIC_TABLE))

/* What a listing of its kind reads of two entries is the same. */
static bool listing_same(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return a->node.index == b->node.index && a->level == b->level && a->reading == b->reading &&
           a->listed == b->listed && a->numbered == b->numbered &&
           !named(a->number) == !named(b->number) && !named(a->title) == !named(b->title) &&
           same_name(a->figure_kind, b->figure_kind);
}

/* The kinds whose entries differ, in their order, in what a listing reads. */
static unsigned listings_changed(const litryn_vector *was, const litryn_vector *now)
{
    const compared *a = was->data;
    const compared *b = now->data;
    unsigned changed = 0;
    for (unsigned kind = 0; kind <= LITRYN_SEMANTIC_EQUATION; ++kind)
    {
        size_t i = 0;
        size_t j = 0;
        for (;; ++i, ++j)
        {
            while (i < was->length && a[i].entry->kind != kind)
            {
                ++i;
            }
            while (j < now->length && b[j].entry->kind != kind)
            {
                ++j;
            }
            if (i == was->length || j == now->length || !listing_same(a[i].entry, b[j].entry))
            {
                break;
            }
        }
        changed |= i < was->length || j < now->length ? 1u << kind : 0;
    }
    return changed;
}

/* Whether what is wrong with pieces is found the same: their entries' labels and what they have,
 * their references and their own problems, wherever each stands. */
static bool face_same(const piece *a, const piece *b)
{
    bool same = a->from.identity == b->from.identity && a->entry_count == b->entry_count &&
                a->issue_count == b->issue_count && a->reference_count == b->reference_count;
    for (size_t i = 0; same && i < a->entry_count; ++i)
    {
        const litryn_semantic_entry *e = a->entries + i;
        const litryn_semantic_entry *o = b->entries + i;
        same = e->kind == o->kind && e->level == o->level && e->unmarked == o->unmarked &&
               e->non_printing == o->non_printing && !named(e->number) == !named(o->number) &&
               !named(e->title) == !named(o->title) && same_name(e->label, o->label);
    }
    for (size_t i = 0; same && i < a->issue_count; ++i)
    {
        same = issue_same(a->issues + i, b->issues + i);
    }
    for (size_t i = 0; same && i < a->reference_count; ++i)
    {
        same = reference_same(a->references + i, b->references + i);
    }
    return same;
}

static int by_node_index(const void *a, const void *b)
{
    const litryn_u32 x = *(const litryn_u32 *)a;
    const litryn_u32 y = *(const litryn_u32 *)b;
    return (x > y) - (x < y);
}

static int by_key(const void *a, const void *b)
{
    const litryn_u64 x = *(const litryn_u64 *)a;
    const litryn_u64 y = *(const litryn_u64 *)b;
    return (x > y) - (x < y);
}

/* An entry's id, stated as one that may name another entry; nothing for one without. */
static litryn_result state_id(litryn_semantic_numbers *n, const litryn_semantic_entry *e)
{
    const litryn_u64 key = e && named(e->label) ? label_key(e->label) : 0;
    return key ? litryn_vector_append(&n->ids, &key, 1) : LITRYN_OK;
}

/* States in `n` what changed since `last` where `ranges` made pieces again: each node whose entry
 * readers read otherwise, or whose page is told by another place, the ids given, taken or moved
 * among the entries sharing them, and the listings that differ.
 * *faces: whether what is wrong with either is found the same. */
static litryn_result state_changes(work *w, litryn_semantic_numbers *n,
                                   const litryn_semantic_numbers *last, const litryn_vector *ranges,
                                   bool *faces)
{
    litryn_vector lists[4];
    size_t begun = 0;
    litryn_result r = LITRYN_OK;
    for (; r == LITRYN_OK && begun < 4; ++begun)
    {
        r = begun < 2
                ? litryn_vector_init(&lists[begun], w->allocator, sizeof(compared),
                                     _Alignof(compared))
                : litryn_vector_init(&lists[begun], w->allocator, sizeof(size_t), _Alignof(size_t));
    }
    const remade *each = ranges->data;
    const size_t total = litryn_driver_sequence_count(n->pieces);
    litryn_driver_reader old = {0};
    litryn_driver_reader now = {0};
    size_t shift = 0; /* Of the pieces after a range, modulo SIZE_MAX + 1. */
    *faces = true;
    for (size_t k = 0; r == LITRYN_OK && k < ranges->length; ++k)
    {
        const size_t first = each[k].first + shift;
        const size_t end = first + each[k].made;
        *faces = *faces && each[k].made == each[k].end - each[k].first;
        for (size_t i = 0; *faces && i < each[k].made; ++i)
        {
            *faces = face_same(piece_at(last->pieces, &old, each[k].first + i),
                               piece_at(n->pieces, &now, first + i));
        }
        r = compared_entries(last->pieces, each[k].first, each[k].end, &lists[0], &lists[2]);
        r = r == LITRYN_OK ? compared_entries(n->pieces, first, end, &lists[1], &lists[3]) : r;
        const compared *a = lists[0].data;
        const compared *b = lists[1].data;
        const size_t *p = lists[2].data;
        const size_t *q = lists[3].data;
        w->compared = litryn_stage_sum(w->compared, lists[1].length);
        for (size_t i = 0, j = 0; r == LITRYN_OK && (i < lists[0].length || j < lists[1].length);)
        {
            const litryn_semantic_entry *e = i < lists[0].length ? a[p[i]].entry : NULL;
            const litryn_semantic_entry *o = j < lists[1].length ? b[q[j]].entry : NULL;
            const bool both = e && o && e->node.index == o->node.index;
            const bool only_old = !both && e && (!o || e->node.index < o->node.index);
            if (!both || !reading_same(e, o) ||
                (HAS(o->kind) & HAS_PAGE && a[p[i]].place != b[q[j]].place))
            {
                r = litryn_vector_append(&n->changed, only_old ? &e->node.index : &o->node.index,
                                         1);
            }
            if (!both || !same_name(e->label, o->label) || a[p[i]].place != b[q[j]].place)
            {
                r = r == LITRYN_OK && (both || only_old) ? state_id(n, e) : r;
                r = r == LITRYN_OK && (both || !only_old) ? state_id(n, o) : r;
            }
            i += both || only_old;
            j += both || !only_old;
        }
        n->listings |= r == LITRYN_OK ? listings_changed(&lists[0], &lists[1]) : 0;
        shift += each[k].made - (each[k].end - each[k].first);
        /* The entries after it that a page is told of by place, until another range. */
        const size_t next = k + 1 < ranges->length ? each[k + 1].first : SIZE_MAX;
        const size_t until = next == SIZE_MAX ? total : next + shift;
        bases was;
        bases is;
        (void)litryn_driver_sequence_bases(last->pieces, each[k].end, was);
        (void)litryn_driver_sequence_bases(n->pieces, end, is);
        for (size_t i = was[COUNT_ENTRIES] == is[COUNT_ENTRIES]
                            ? total
                            : litryn_driver_sequence_find_flagged(n->pieces, end, HAS_PAGE);
             r == LITRYN_OK && i < until;
             i = litryn_driver_sequence_find_flagged(n->pieces, i + 1, HAS_PAGE))
        {
            const piece *moved = piece_at(n->pieces, &now, i);
            for (size_t m = 0; r == LITRYN_OK && m < moved->entry_count; ++m)
            {
                r = HAS(moved->entries[m].kind) & HAS_PAGE
                        ? litryn_vector_append(&n->changed, &moved->entries[m].node.index, 1)
                        : LITRYN_OK;
            }
        }
    }
    for (size_t i = 0; i < begun; ++i)
    {
        litryn_vector_destroy(&lists[i]);
    }
    if (r == LITRYN_OK && n->changed.length > 1)
    {
        litryn_u32 *nodes = n->changed.data;
        qsort(nodes, n->changed.length, sizeof(*nodes), by_node_index);
        size_t kept = 1;
        for (size_t i = 1; i < n->changed.length; ++i)
        {
            if (nodes[i] != nodes[kept - 1])
            {
                nodes[kept++] = nodes[i];
            }
        }
        n->changed.length = kept;
    }
    if (r == LITRYN_OK && n->ids.length > 1)
    {
        litryn_u64 *ids = n->ids.data;
        qsort(ids, n->ids.length, sizeof(*ids), by_key);
        size_t kept = 1;
        for (size_t i = 1; i < n->ids.length; ++i)
        {
            if (ids[i] != ids[kept - 1])
            {
                ids[kept++] = ids[i];
            }
        }
        n->ids.length = kept;
    }
    return r;
}

void litryn_semantic_numbers_hold(const litryn_semantic_numbers *n)
{
    if (n)
    {
        ++((litryn_semantic_numbers *)n)->holders;
    }
}

void litryn_semantic_numbers_drop(const litryn_semantic_numbers *held)
{
    litryn_semantic_numbers *n = (litryn_semantic_numbers *)held;
    if (!n || --n->holders)
    {
        return;
    }
    const litryn_allocator a = n->allocator;
    if (n->line && !--n->line->holders)
    {
        litryn_deallocate(a, n->line, sizeof(lineage), _Alignof(lineage));
    }
    litryn_driver_sequence_drop(n->pieces);
    litryn_semantic_rules_drop(n->rules);
    litryn_semantic_diagnosis_drop(n->found);
    litryn_vector_destroy(&n->stories);
    litryn_vector_destroy(&n->names);
    litryn_vector_destroy(&n->changed);
    litryn_vector_destroy(&n->ids);
    litryn_held_text_destroy(&n->text);
    litryn_deallocate(a, n, sizeof(*n), _Alignof(litryn_semantic_numbers));
}

/* Numbers with nothing in them yet, of `line` when given, held once. */
static litryn_result numbers_make(litryn_allocator a, lineage *line, litryn_semantic_numbers **out)
{
    void *memory = NULL;
    TRY(litryn_allocate(a, sizeof(litryn_semantic_numbers), _Alignof(litryn_semantic_numbers),
                        &memory));
    litryn_semantic_numbers *n = memory;
    *n = (litryn_semantic_numbers){.allocator = a, .holders = 1};
    litryn_held_text_init(&n->text, a);
    litryn_result r = litryn_vector_init(&n->stories, a, sizeof(story_row), _Alignof(story_row));
    r = r == LITRYN_OK ? litryn_vector_init(&n->names, a, 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&n->changed, a, sizeof(litryn_u32), _Alignof(litryn_u32))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&n->ids, a, sizeof(litryn_u64), _Alignof(litryn_u64))
                       : r;
    if (r == LITRYN_OK && line)
    {
        n->line = line;
        ++line->holders;
    }
    else if (r == LITRYN_OK)
    {
        memory = NULL;
        r = litryn_allocate(a, sizeof(lineage), _Alignof(lineage), &memory);
        if (r == LITRYN_OK)
        {
            n->line = memory;
            *n->line = (lineage){.holders = 1};
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_semantic_numbers_drop(n);
        return r;
    }
    n->id = ++n->line->next;
    *out = n;
    return LITRYN_OK;
}

/* The first \\title read is the document's, and the authors are joined with ", " (LANGUAGE
 * "\\title, \\author"). */
static litryn_result add_byline(litryn_semantic_index *x, const litryn_semantic_byline *line)
{
    const char **now = line->author ? &x->authors : &x->title;
    if (!(*now)[0])
    {
        return litryn_held_text_copy(&x->text, line->text, now);
    }
    if (!line->author)
    {
        return LITRYN_OK;
    }
    const size_t had = strlen(*now);
    const size_t more = strlen(line->text);
    char *joined = NULL;
    TRY(more > SIZE_MAX - 2 - had ? LITRYN_ERROR_OVERFLOW : LITRYN_OK);
    TRY(litryn_held_text_make(&x->text, had + 2 + more, &joined));
    memcpy(joined, *now, had);
    memcpy(joined + had, ", ", 2);
    memcpy(joined + had + 2, line->text, more);
    *now = joined;
    return LITRYN_OK;
}

/* What the index says of itself, from its pieces' flags and those with a title or an author. */
static litryn_result summarize(litryn_semantic_index *x, const litryn_semantic_request *q)
{
    const litryn_driver_sequence *pieces = x->numbers->pieces;
    const size_t count = litryn_driver_sequence_count(pieces);
    const litryn_u64 flags = litryn_driver_sequence_flags(pieces);
    x->pictureless = (flags & HAS_PICTURELESS) != 0;
    x->calls = (flags & HAS_OPEN) != 0;
    x->title = x->authors = "";
    litryn_driver_reader reader = {0};
    for (size_t i = litryn_driver_sequence_find_flagged(pieces, 0, HAS_BYLINE); i < count;
         i = litryn_driver_sequence_find_flagged(pieces, i + 1, HAS_BYLINE))
    {
        const piece *p = piece_at(pieces, &reader, i);
        for (size_t k = 0; k < p->byline_count; ++k)
        {
            TRY(add_byline(x, p->bylines + k));
        }
    }
    x->stories.length = 0;
    for (size_t s = 0; q && s < q->count; ++s)
    {
        litryn_semantic_story story = q->stories[s];
        size_t first = 0;
        size_t end = 0;
        const bool any = litryn_semantic_story_pieces(pieces, s, &first, &end);
        story.calls = any && (flags & HAS_OPEN) &&
                      litryn_driver_sequence_find_flagged(pieces, first, HAS_OPEN) < end;
        story.names = any && (flags & HAS_NAME) &&
                      litryn_driver_sequence_find_flagged(pieces, first, HAS_NAME) < end;
        TRY(litryn_vector_append(&x->stories, &story, 1));
    }
    return LITRYN_OK;
}

/* What the pieces of `n` were read by: the stories and the names. */
static litryn_result state_read(const work *w, litryn_semantic_numbers *n)
{
    const litryn_semantic_request *q = w->request;
    for (size_t s = 0; s < q->count; ++s)
    {
        const story_row row = {q->stories[s].story, q->stories[s].reading,
                               q->stories[s].non_printing};
        TRY(litryn_vector_append(&n->stories, &row, 1));
    }
    return w->names.length ? litryn_vector_append(&n->names, w->names.data, w->names.length)
                           : LITRYN_OK;
}

/* The numbers whose pieces are `*pieces`, taken, each range of `ranges` (none stated: every one)
 * made since the last. */
static litryn_result numbers_state(work *w, litryn_semantic_index *x, rules *by,
                                   litryn_driver_sequence **pieces, litryn_vector *ranges)
{
    const litryn_semantic_request *q = w->request;
    litryn_semantic_numbers *n = NULL;
    TRY(numbers_make(x->allocator, q->last ? q->last->line : NULL, &n));
    x->numbers = n;
    n->pieces = *pieces;
    *pieces = NULL;
    n->rules = by;
    ++by->holders;
    TRY(state_read(w, n));
    bool faces = false;
    if (q->last)
    {
        n->base = q->last->id;
        const remade every = {0, litryn_driver_sequence_count(q->last->pieces),
                              litryn_driver_sequence_count(n->pieces)};
        TRY(ranges->length ? LITRYN_OK : litryn_vector_append(ranges, &every, 1));
        TRY(state_changes(w, n, q->last, ranges, &faces));
    }
    TRY(summarize(x, q));
    return litryn_semantic_diagnose(x, n, q->last ? q->last->found : NULL, faces, x->calls,
                                    q->elements);
}

/* The last numbers again, or a like set where only the graph's elements changed. */
static litryn_result numbers_again(const work *w, litryn_semantic_index *x)
{
    const litryn_semantic_request *q = w->request;
    x->numbers = q->last;
    litryn_semantic_numbers_hold(q->last);
    TRY(summarize(x, q));
    litryn_semantic_numbers found = {.allocator = x->allocator, .pieces = q->last->pieces};
    TRY(litryn_semantic_diagnose(x, &found, q->last->found, true, x->calls, q->elements));
    if (found.found == q->last->found)
    {
        litryn_semantic_diagnosis_drop(found.found);
        return LITRYN_OK;
    }
    litryn_semantic_numbers *n = NULL;
    litryn_result r = numbers_make(x->allocator, q->last->line, &n);
    if (r != LITRYN_OK)
    {
        litryn_semantic_diagnosis_drop(found.found);
        return r;
    }
    /* Its entries are the last's: what changed since any other set stands with them. */
    n->id = q->last->id;
    n->base = q->last->base;
    n->listings = q->last->listings;
    n->found = found.found;
    n->pieces = q->last->pieces;
    litryn_driver_sequence_hold(n->pieces);
    n->rules = q->last->rules;
    ++n->rules->holders;
    litryn_semantic_numbers_drop(x->numbers);
    x->numbers = n;
    TRY(q->last->changed.length
            ? litryn_vector_append(&n->changed, q->last->changed.data, q->last->changed.length)
            : LITRYN_OK);
    TRY(q->last->ids.length ? litryn_vector_append(&n->ids, q->last->ids.data, q->last->ids.length)
                            : LITRYN_OK);
    return state_read(w, n);
}

/* Whether every entry is found where it stands, by its node and by its place. */
static bool found_all(const litryn_semantic_index *x)
{
    litryn_semantic_cursor at = litryn_semantic_from(x, 0, 0);
    size_t place = 0;
    for (const litryn_semantic_entry *e; (e = litryn_semantic_next(&at)) != NULL; ++place)
    {
        if (at.place != place || litryn_semantic_at(x, place) != e ||
            litryn_semantic_place(x, e) != place ||
            (!e->generated && litryn_semantic_find_node(x, e->node) != e) ||
            (e->label[0] && !litryn_semantic_find_label(x, e->label)))
        {
            return false;
        }
    }
    return place == litryn_semantic_count(x);
}

/* The oracle: the pieces and problems made from nothing are the index's, and its entries are
 * found. */
static litryn_result verify(work *w, const litryn_semantic_index *x)
{
    const litryn_semantic_request *q = w->request;
    litryn_driver_sequence *cold = NULL;
    rules *by = x->numbers->rules;
    TRY(whole_pieces(w, x, &by, &cold));
    bool same = litryn_driver_sequence_equal(cold, x->numbers->pieces) && found_all(x);
    litryn_driver_reader fresh = {0};
    litryn_driver_reader held = {0};
    for (size_t i = 0; same && i < litryn_driver_sequence_count(cold); ++i)
    {
        same = piece_same(piece_at(cold, &fresh, i), piece_at(x->numbers->pieces, &held, i));
    }
    litryn_semantic_numbers alone = {
        .allocator = x->allocator, .pieces = cold, .stories = x->numbers->stories};
    litryn_semantic_index whole = *x;
    whole.numbers = &alone;
    litryn_result r =
        same ? litryn_semantic_diagnose(&whole, &alone, NULL, false, x->calls, q->elements)
             : LITRYN_OK;
    if (r == LITRYN_OK && same)
    {
        const finding *a = alone.found->findings.data;
        const finding *b = x->numbers->found->findings.data;
        same = alone.found->findings.length == x->numbers->found->findings.length;
        for (size_t i = 0; same && i < alone.found->findings.length; ++i)
        {
            same = a[i].identity == b[i].identity && a[i].at == b[i].at && a[i].of == b[i].of &&
                   issue_same(&a[i].issue, &b[i].issue);
        }
    }
    litryn_semantic_diagnosis_drop(alone.found);
    litryn_driver_sequence_drop(cold);
    return r != LITRYN_OK ? r : same ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_semantic_index_build(litryn_semantic_index *x,
                                          const litryn_semantic_request *q)
{
    if (!x || x->numbers || !q || !q->from.source || !q->from.authored || (q->count && !q->stories))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    x->authored = q->from.authored;
    work w;
    litryn_vector ranges;
    TRY(litryn_vector_init(&ranges, x->allocator, sizeof(remade), _Alignof(remade)));
    litryn_result r = litryn_semantic_work_init(&w, x->allocator);
    w.request = q;
    litryn_driver_sequence *pieces = NULL;
    r = r == LITRYN_OK && q->names.all ? q->names.all(q->names.context, &w.names) : r;
    r = r == LITRYN_OK ? derived_pieces(&w, x, &pieces, &ranges) : r;
    if (r == LITRYN_OK && pieces && pieces == q->last->pieces)
    {
        litryn_driver_sequence_drop(pieces);
        pieces = NULL;
        r = numbers_again(&w, x);
    }
    else if (r == LITRYN_OK)
    {
        rules *by = pieces ? q->last->rules : NULL;
        const bool made = !by;
        r = made ? whole_pieces(&w, x, &by, &pieces) : LITRYN_OK;
        r = r == LITRYN_OK ? numbers_state(&w, x, by, &pieces, &ranges) : r;
        if (made)
        {
            litryn_semantic_rules_drop(by);
        }
    }
    if (pieces)
    {
        litryn_driver_sequence_drop(pieces);
    }
    x->made = w.made;
    x->compared = w.compared;
    if (r == LITRYN_OK && q->verify)
    {
        r = verify(&w, x);
    }
    litryn_semantic_work_destroy(&w);
    litryn_vector_destroy(&ranges);
    return r;
}

/* How many of the entries from `first` on make one piece: no entry past it has its parent, or a
 * caption its figure, within, and a story's end ends it. */
static size_t stretch(const litryn_semantic_entry *e, const size_t *reach, size_t first,
                      size_t count)
{
    size_t end = first + 1;
    while (end < count && e[end].story == e[first].story && (end - first < 16 || reach[end] < end))
    {
        ++end;
    }
    return end;
}

/* Of each entry, the least place an entry from it on reads: a parent's, or a caption's figure's. */
static void reaches(const litryn_semantic_entry *e, size_t *reach, size_t count)
{
    size_t figure = SIZE_MAX;
    for (size_t i = 0; i < count; ++i)
    {
        figure =
            e[i].kind == LITRYN_SEMANTIC_FIGURE || e[i].kind == LITRYN_SEMANTIC_TABLE ? i : figure;
        reach[i] = e[i].kind == LITRYN_SEMANTIC_CAPTION                   ? figure
                   : e[i].kind == LITRYN_SEMANTIC_ITEM && e[i].parent < i ? e[i].parent
                                                                          : SIZE_MAX;
    }
    for (size_t i = count; i-- > 1;)
    {
        reach[i - 1] = reach[i] < reach[i - 1] ? reach[i] : reach[i - 1];
    }
}

/* The entries collected, in order, as pieces: a story's end after each story's, then what was
 * collected of references and problems in one of its own. */
static litryn_result collected_pieces(work *w, litryn_semantic_index *x, litryn_semantic_numbers *n,
                                      litryn_driver_build *b)
{
    const litryn_semantic_entry *e = x->collected.entries.data;
    const size_t count = x->collected.entries.length;
    TRY(litryn_vector_reserve(&w->order, 1));
    litryn_vector reach;
    TRY(litryn_vector_init(&reach, w->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result r = litryn_vector_reserve(&reach, count);
    if (r == LITRYN_OK && count)
    {
        reaches(e, reach.data, count);
    }
    litryn_u64 identity = 0;
    for (size_t i = 0; r == LITRYN_OK && i < count;)
    {
        const size_t end = stretch(e, reach.data, i, count);
        litryn_semantic_piece_clear(w);
        w->numbered_figure = false;
        w->figure.length = 0;
        r = litryn_vector_append(&w->entries, e + i, end - i);
        litryn_semantic_entry *own = w->entries.data;
        for (size_t k = 0; r == LITRYN_OK && k < w->entries.length; ++k)
        {
            own[k].parent = own[k].kind == LITRYN_SEMANTIC_ITEM && own[k].parent < i + k
                                ? own[k].parent - i
                                : SIZE_MAX;
        }
        const source from = {.item = litryn_authored_handle_null(),
                             .identity = ++identity,
                             .story = n->stories.length};
        r = r == LITRYN_OK ? litryn_semantic_piece_place(w, &from, b) : r;
        if (r == LITRYN_OK && (end == count || e[end].story != e[i].story))
        {
            const story_row row = {e[i].story, e[i].reading, e[i].non_printing};
            const source last = story_end(n->stories.length);
            r = litryn_vector_append(&n->stories, &row, 1);
            litryn_semantic_piece_clear(w);
            r = r == LITRYN_OK ? litryn_semantic_piece_place(w, &last, b) : r;
        }
        i = end;
    }
    litryn_vector_destroy(&reach);
    litryn_semantic_piece_clear(w);
    const litryn_vector *references = &x->collected.references;
    const litryn_vector *issues = &x->collected.issues;
    r = r == LITRYN_OK && references->length
            ? litryn_vector_append(&w->references, references->data, references->length)
            : r;
    r = r == LITRYN_OK && issues->length
            ? litryn_vector_append(&w->issues, issues->data, issues->length)
            : r;
    const source rest = {
        .item = litryn_authored_handle_null(), .identity = ++identity, .story = n->stories.length};
    return r == LITRYN_OK ? litryn_semantic_piece_place(w, &rest, b) : r;
}

litryn_result litryn_semantic_index_finish(litryn_semantic_index *x, bool deferred,
                                           litryn_semantic_elements elements)
{
    if (!x || x->numbers)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    rules *by = NULL;
    TRY(litryn_semantic_rules_make(x->allocator, &x->styles, &by));
    const litryn_semantic_entry *e = x->collected.entries.data;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < x->collected.entries.length; ++i)
    {
        r = e[i].kind == LITRYN_SEMANTIC_FIGURE ? litryn_semantic_rules_kind(by, e[i].figure_kind)
                                                : LITRYN_OK;
    }
    litryn_semantic_numbers *n = NULL;
    r = r == LITRYN_OK ? numbers_make(x->allocator, NULL, &n) : r;
    if (r != LITRYN_OK)
    {
        litryn_semantic_rules_drop(by);
        return r;
    }
    n->rules = by;
    x->numbers = n;
    work w;
    r = litryn_semantic_work_init(&w, x->allocator);
    r = r == LITRYN_OK ? litryn_semantic_work_rules(&w, by) : r;
    if (r == LITRYN_OK)
    {
        litryn_driver_build b;
        litryn_driver_sequence *pieces = NULL;
        r = build_begin(&w, &b);
        r = r == LITRYN_OK ? collected_pieces(&w, x, n, &b) : r;
        r = r == LITRYN_OK ? litryn_driver_build_commit(&b, &pieces) : r;
        litryn_driver_build_destroy(&b);
        n->pieces = pieces;
    }
    litryn_semantic_work_destroy(&w);
    r = r == LITRYN_OK ? summarize(x, NULL) : r;
    r = r == LITRYN_OK ? litryn_semantic_diagnose(x, n, NULL, false, deferred, elements) : r;
    /* Its names are the pieces', wherever they are held. */
    n->text = x->text;
    litryn_held_text_init(&x->text, x->allocator);
    litryn_vector_clear(&x->collected.entries);
    litryn_vector_clear(&x->collected.references);
    litryn_vector_clear(&x->collected.issues);
    return r;
}
